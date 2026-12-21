#include "Assets/SourceAssetDB.h"

#include "Assets/AssetMeta.h"
#include "Assets/GuidDB.h"
#include "Assets/HashDB.h"
#include "Assets/VersionTracker.h"
#include "Assets/PluginAssetPath.h"
#include "Filesystem/FileSystemQuery.h"

#include <lmdb.h>

#include <algorithm>
#include <mutex>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace NLS::Core
{
namespace
{

constexpr const char* kSourceDbVersion = "1";
constexpr size_t kLmdbMapSize = 512ull * 1024ull * 1024ull;

struct LmdbEnv
{
    MDB_env* env = nullptr;
    ~LmdbEnv()
    {
        if (env != nullptr)
            mdb_env_close(env);
    }
};

struct LmdbTxn
{
    MDB_txn* txn = nullptr;
    int Commit()
    {
        // LMDB releases the transaction even when commit fails.
        return mdb_txn_commit(std::exchange(txn, nullptr));
    }

    ~LmdbTxn()
    {
        if (txn != nullptr)
            mdb_txn_abort(txn);
    }
};

std::string LmdbError(const std::string& operation, const int result)
{
    return operation + " failed (" + std::to_string(result) + "): " + mdb_strerror(result);
}

MDB_val ToVal(const std::string& value)
{
    return MDB_val { value.size(), const_cast<char*>(value.data()) };
}

std::string FromVal(const MDB_val& value)
{
    return std::string(static_cast<const char*>(value.mv_data), static_cast<size_t>(value.mv_size));
}

bool DbGet(MDB_txn* txn, MDB_dbi dbi, const std::string& key, std::string& out)
{
    MDB_val k = ToVal(key);
    MDB_val v {};
    if (mdb_get(txn, dbi, &k, &v) == MDB_SUCCESS)
    {
        out = FromVal(v);
        return true;
    }
    return false;
}

bool DbPut(MDB_txn* txn, MDB_dbi dbi, const std::string& key, const std::string& value, std::string& error)
{
    MDB_val k = ToVal(key);
    MDB_val v = ToVal(value);
    const int result = mdb_put(txn, dbi, &k, &v, 0);
    if (result != MDB_SUCCESS)
    {
        error = LmdbError("mdb_put", result);
        return false;
    }
    return true;
}

bool DbDel(MDB_txn* txn, MDB_dbi dbi, const std::string& key, std::string& error)
{
    MDB_val k = ToVal(key);
    const int result = mdb_del(txn, dbi, &k, nullptr);
    if (result != MDB_SUCCESS && result != MDB_NOTFOUND)
    {
        error = LmdbError("mdb_del", result);
        return false;
    }
    return true;
}

std::string PathKey(const std::filesystem::path& path)
{
    return NormalizeAssetPath(path).generic_string();
}

bool IsReservedCacheDirectoryName(const std::filesystem::path& path)
{
    const auto filename = path.filename().generic_string();
    return filename == "Artifacts" || filename == "ArtifactStaging" || filename == "ArtifactDB" ||
        filename == "ShaderCache" || filename == "BuiltinArtifacts";
}

bool ShouldSkipReservedDirectory(const std::filesystem::path& normalizedRoot, const std::filesystem::path& directory)
{
    const auto rootName = normalizedRoot.filename().generic_string();
    const auto directoryName = directory.filename().generic_string();
    if (rootName == "Library")
        return true;
    if (rootName == "Assets")
        return false;
    const auto relative = directory.lexically_relative(normalizedRoot);
    if (relative.empty() || relative.is_absolute())
        return false;
    auto begin = relative.begin();
    if (begin == relative.end())
        return false;
    return begin->generic_string() == "Library" &&
        (directoryName == "Library" || IsReservedCacheDirectoryName(directory));
}

bool PathEscapesRoot(const std::filesystem::path& candidate, const std::filesystem::path& root)
{
    const auto relative = candidate.lexically_relative(root);
    if (relative.empty() || relative.is_absolute())
        return true;
    for (const auto& part : relative)
    {
        if (part == "..")
            return true;
    }
    return false;
}

bool IsInsideOtherMountedRoot(
    const std::filesystem::path& candidate,
    const std::filesystem::path& normalizedRoot,
    const std::span<const SourceAssetRoot>& mountedRoots)
{
    for (const auto& mountedRoot : mountedRoots)
    {
        const auto normalizedMounted = NormalizeAssetPath(mountedRoot.path);
        if (normalizedMounted == normalizedRoot)
            continue;
        if (PathEscapesRoot(normalizedMounted, normalizedRoot))
            continue;
        if (!PathEscapesRoot(candidate, normalizedMounted))
            return true;
    }
    return false;
}

struct Dbs
{
    MDB_dbi hash = 0;
    MDB_dbi pathToGuid = 0;
    MDB_dbi guidToPath = 0;
    MDB_dbi guidToChildren = 0;
    MDB_dbi guidToIsDir = 0;
    MDB_dbi deletedPathToGuid = 0;
    MDB_dbi deletedGuidToPath = 0;
    MDB_dbi guidProperty = 0;
    MDB_dbi misc = 0;
    MDB_dbi propertyTypes = 0;
};

bool OpenDb(MDB_txn* txn, const char* name, MDB_dbi& out, std::string& error, const bool create = true)
{
    const int result = mdb_dbi_open(txn, name, create ? MDB_CREATE : 0, &out);
    if (result != MDB_SUCCESS)
    {
        error = LmdbError(std::string("mdb_dbi_open(") + name + ")", result);
        return false;
    }
    return true;
}

bool OpenAllDbs(MDB_txn* txn, Dbs& dbs, std::string& error, bool create = true)
{
    const std::pair<const char*, MDB_dbi*> tables[] = {
        {"hash", &dbs.hash},
        {"PathToGuid", &dbs.pathToGuid},
        {"GuidToPath", &dbs.guidToPath},
        {"GuidToChildren", &dbs.guidToChildren},
        {"GuidToIsDir", &dbs.guidToIsDir},
        {"DeletedPathToGuid", &dbs.deletedPathToGuid},
        {"DeletedGuidToPath", &dbs.deletedGuidToPath},
        {"GuidPropertyIDToProperty", &dbs.guidProperty},
        {"Misc", &dbs.misc},
        {"PropertyIDToType", &dbs.propertyTypes},
    };
    for (const auto& [name, handle] : tables)
        if (!OpenDb(txn, name, *handle, error, create))
            return false;
    return true;
}

bool BeginTxn(MDB_env* env, const unsigned int flags, LmdbTxn& txn, std::string& error)
{
    const int result = mdb_txn_begin(env, nullptr, flags, &txn.txn);
    if (result != MDB_SUCCESS)
    {
        error = LmdbError("mdb_txn_begin", result);
        txn.txn = nullptr;
        return false;
    }
    return true;
}

}

struct SourceAssetDB::Impl
{
    LmdbEnv env;
    bool closed = false;
    bool userClosed = false;
    bool readOnly = false;
    std::filesystem::path directory;
    std::mutex writeMutex;
    HashDB hashes;
    AssetDiagnostics diagnostics;
};

bool SourceAssetDB::EnsureEnvOpen(Impl& impl)
{
    if (impl.env.env != nullptr)
        return true;
    if (impl.userClosed || impl.directory.empty())
        return false;
    MDB_env* env = nullptr;
    if (mdb_env_create(&env) != MDB_SUCCESS)
        return false;
    impl.env.env = env;
    if (mdb_env_set_mapsize(env, kLmdbMapSize) != MDB_SUCCESS || mdb_env_set_maxdbs(env, 16) != MDB_SUCCESS || mdb_env_open(env, impl.directory.generic_string().c_str(), MDB_NOTLS | (impl.readOnly ? MDB_RDONLY : 0u), 0664) != MDB_SUCCESS)
    {
        mdb_env_close(env);
        impl.env.env = nullptr;
        return false;
    }
    return true;
}

void SourceAssetDB::CloseEnvHandle(Impl& impl)
{
    if (impl.env.env != nullptr)
    {
        mdb_env_close(impl.env.env);
        impl.env.env = nullptr;
    }
}

SourceAssetDB::SourceAssetDB()
    : m_impl(std::make_unique<Impl>())
{
}

SourceAssetDB::~SourceAssetDB() = default;

bool SourceAssetDB::Open(const std::filesystem::path& environmentDirectory, std::string* error, bool readOnly)
{
    // A fresh Impl per Open: the previous one (and its environment) stays
    // alive as long as outstanding read transactions reference it.
    m_impl = std::make_shared<Impl>();
    m_impl->directory = environmentDirectory;
    m_impl->readOnly = readOnly;
    std::string localError;
    auto fail = [this, &error](const std::string& message)
    {
        if (error != nullptr)
            *error = message;
        m_impl->userClosed = true;
        m_impl->closed = true;
        return false;
    };

    std::error_code ec;
    if (!readOnly)
        std::filesystem::create_directories(environmentDirectory, ec);
    if (ec)
        return fail("cannot create SourceAssetDB directory: " + environmentDirectory.generic_string());

    MDB_env* env = nullptr;
    int result = mdb_env_create(&env);
    if (result != MDB_SUCCESS)
        return fail(LmdbError("mdb_env_create", result));
    m_impl->env.env = env;

    result = mdb_env_set_mapsize(env, kLmdbMapSize);
    if (result != MDB_SUCCESS)
        return fail(LmdbError("mdb_env_set_mapsize", result));
    result = mdb_env_set_maxdbs(env, 16);
    if (result != MDB_SUCCESS)
        return fail(LmdbError("mdb_env_set_maxdbs", result));

    const auto pathString = environmentDirectory.generic_string();
    result = mdb_env_open(env, pathString.c_str(), MDB_NOTLS | (readOnly ? MDB_RDONLY : 0u), 0664);
    if (result != MDB_SUCCESS)
        return fail(LmdbError("mdb_env_open", result));

    m_impl->directory = environmentDirectory;

    LmdbTxn txn;
    if (!BeginTxn(env, readOnly ? MDB_RDONLY : 0u, txn, localError))
        return fail(localError);
    Dbs dbs;
    if (!OpenAllDbs(txn.txn, dbs, localError, !readOnly))
        return fail(localError);

    std::string version;
    if (DbGet(txn.txn, dbs.misc, "version", version))
    {
        if (version != kSourceDbVersion)
            return fail("unsupported SourceAssetDB version: " + version);
    }
    else
    {
        if (readOnly)
            return fail("SourceAssetDB version is missing.");
        if (!DbPut(txn.txn, dbs.misc, "version", kSourceDbVersion, localError) || !DbPut(txn.txn, dbs.misc, VersionTracker::Key, "0", localError))
            return fail(localError);
    }
    result = txn.Commit();
    if (result != MDB_SUCCESS)
        return fail(LmdbError("mdb_txn_commit", result));
    return true;
}

void SourceAssetDB::Close()
{
    if (m_impl == nullptr)
        return;
    // Outstanding ReadTxn objects keep the Impl (and thus the LMDB
    // environment) alive; the environment closes when the last one dies.
    // With no transaction outstanding, close it right away.
    m_impl->closed = true;
    m_impl->userClosed = true;
    if (m_impl.use_count() == 1 && m_impl->env.env != nullptr)
    {
        mdb_env_close(m_impl->env.env);
        m_impl->env.env = nullptr;
    }
}

void SourceAssetDB::CloseEnvironment()
{
    if (!m_impl)
        return;
    const std::lock_guard lock(m_impl->writeMutex);
    if (m_impl.use_count() == 1)
        CloseEnvHandle(*m_impl);
}

bool SourceAssetDB::IsOpen() const
{
    return m_impl != nullptr && !m_impl->closed && m_impl->env.env != nullptr;
}

bool SourceAssetDB::IsAvailable() const
{
    return m_impl != nullptr && !m_impl->userClosed && !m_impl->directory.empty();
}

SourceAssetDB::ReadTxn SourceAssetDB::Read() const
{
    return ReadTxn(this);
}

uint64_t SourceAssetDB::RefreshVersion()
{
    if (!IsAvailable())
        return 0;
    const std::lock_guard lock(m_impl->writeMutex);
    if (!EnsureEnvOpen(*m_impl))
        return 0;
    LmdbTxn raw;
    std::string error;
    if (!BeginTxn(m_impl->env.env, MDB_RDONLY, raw, error))
        return 0;
    Dbs dbs;
    std::string err2;
    if (!OpenDb(raw.txn, "Misc", dbs.misc, err2, false))
        return 0;
    std::string stored;
    if (!DbGet(raw.txn, dbs.misc, VersionTracker::Key, stored))
        return 0;
    return VersionTracker::Read(stored).value_or(0);
}

const AssetDiagnostics& SourceAssetDB::GetDiagnostics() const
{
    return m_impl->diagnostics;
}

size_t SourceAssetDB::HashCalculationsForTesting() const
{
    return m_impl->hashes.Calculations();
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void SourceAssetDB::SetAfterHashForTesting(std::function<void(const std::filesystem::path&)> callback)
{
    const std::lock_guard lock(m_impl->writeMutex);
    m_impl->hashes.SetAfterHash(std::move(callback));
}
#endif

SourceAssetDB::ReadTxn::ReadTxn(const SourceAssetDB* database)
{
    if (database == nullptr || !database->IsAvailable())
        return;
    const std::lock_guard lock(database->m_impl->writeMutex);
    if (!EnsureEnvOpen(*database->m_impl))
        return;
    m_impl = database->m_impl;
    std::string error;
    LmdbTxn holder;
    if (!BeginTxn(m_impl->env.env, MDB_RDONLY, holder, error))
    {
        m_impl.reset();
        return;
    }
    m_txn = holder.txn;
    holder.txn = nullptr;
}

SourceAssetDB::ReadTxn::~ReadTxn()
{
    if (m_txn != nullptr)
        mdb_txn_abort(m_txn);
}

namespace
{

bool ReadRowAt(MDB_txn* txn, MDB_dbi dbi, const std::string& key, GuidDB::Row& row)
{
    std::string value;
    if (!DbGet(txn, dbi, key, value))
        return false;
    auto parsed = GuidDB::Parse(value);
    if (!parsed)
        return false;
    row = std::move(*parsed);
    return true;
}

}

std::optional<AssetId> SourceAssetDB::ReadTxn::GetGUID(const std::filesystem::path& path) const
{
    if (m_txn == nullptr)
        return std::nullopt;
    Dbs dbs;
    std::string error;
    if (!OpenDb(m_txn, "PathToGuid", dbs.pathToGuid, error, false))
        return std::nullopt;
    GuidDB::Row row;
    if (!ReadRowAt(m_txn, dbs.pathToGuid, PathKey(path), row))
        return std::nullopt;
    return row.guid;
}

std::optional<std::filesystem::path> SourceAssetDB::ReadTxn::GetPath(const AssetId& guid) const
{
    if (m_txn == nullptr)
        return std::nullopt;
    Dbs dbs;
    std::string error;
    if (!OpenDb(m_txn, "GuidToPath", dbs.guidToPath, error, false))
        return std::nullopt;
    std::string value;
    if (!DbGet(m_txn, dbs.guidToPath, guid.ToString(), value))
        return std::nullopt;
    return std::filesystem::path(value);
}

std::optional<SourceAssetDBRecord> SourceAssetDB::ReadTxn::GetRecord(const std::filesystem::path& path) const
{
    if (m_txn == nullptr)
        return std::nullopt;
    Dbs dbs;
    std::string error;
    if (!OpenDb(m_txn, "PathToGuid", dbs.pathToGuid, error, false))
        return std::nullopt;
    const auto key = PathKey(path);
    GuidDB::Row row;
    if (!ReadRowAt(m_txn, dbs.pathToGuid, key, row))
        return std::nullopt;
    SourceAssetDBRecord out;
    out.record = GuidDB::ToRecord(key, row);
    out.assetHash = row.assetHash;
    out.metaFileHash = row.metaHash;
    return out;
}

std::optional<SourceAssetDBRecord> SourceAssetDB::ReadTxn::GetRecordByGUID(const AssetId& guid) const
{
    const auto path = GetPath(guid);
    if (!path)
        return std::nullopt;
    return GetRecord(*path);
}

std::optional<std::string> SourceAssetDB::ReadTxn::GetAssetHash(const std::filesystem::path& path) const
{
    const auto record = GetRecord(path);
    return record ? std::optional<std::string>(record->assetHash) : std::nullopt;
}

std::optional<std::string> SourceAssetDB::ReadTxn::GetCurrentFileHash(const std::filesystem::path& path) const
{
    if (!m_txn)
        return std::nullopt;
    MDB_dbi hashes{};
    std::string error;
    std::string value;
    if (!OpenDb(m_txn, "hash", hashes, error, false) || !DbGet(m_txn, hashes, PathKey(path), value))
        return std::nullopt;
    auto row = HashDB::Row::Parse(value);
    if (!row || row->mtime != HashDB::FileMtimeTicks(path))
        return std::nullopt;
    return std::move(row->hash);
}

std::optional<std::string> SourceAssetDB::ReadTxn::GetMetaFileHash(const std::filesystem::path& path) const
{
    const auto record = GetRecord(path);
    return record ? std::optional<std::string>(record->metaFileHash) : std::nullopt;
}

std::optional<std::filesystem::path> SourceAssetDB::ReadTxn::GetPathForDeleted(const AssetId& guid) const
{
    if (m_txn == nullptr)
        return std::nullopt;
    Dbs dbs;
    std::string error;
    if (!OpenDb(m_txn, "DeletedGuidToPath", dbs.deletedGuidToPath, error, false))
        return std::nullopt;
    std::string value;
    if (!DbGet(m_txn, dbs.deletedGuidToPath, guid.ToString(), value))
        return std::nullopt;
    return std::filesystem::path(value);
}

std::optional<AssetId> SourceAssetDB::ReadTxn::GetGUIDForDeleted(const std::filesystem::path& path) const
{
    if (m_txn == nullptr)
        return std::nullopt;
    Dbs dbs;
    std::string error;
    if (!OpenDb(m_txn, "DeletedPathToGuid", dbs.deletedPathToGuid, error, false))
        return std::nullopt;
    std::string value;
    if (!DbGet(m_txn, dbs.deletedPathToGuid, PathKey(path), value))
        return std::nullopt;
    const auto guid = NLS::Guid::TryParse(value);
    return guid ? std::optional<AssetId>(AssetId(*guid)) : std::nullopt;
}

bool SourceAssetDB::ReadTxn::FileExists(const std::filesystem::path& path) const
{
    return GetGUID(path).has_value();
}

namespace
{
std::vector<SourceAssetDBRecord> ReadAllRecords(MDB_txn* txn)
{
    std::vector<SourceAssetDBRecord> out;
    if (txn == nullptr)
        return out;
    Dbs dbs;
    std::string error;
    if (!OpenDb(txn, "PathToGuid", dbs.pathToGuid, error, false))
        return out;
    MDB_cursor* cursor = nullptr;
    if (mdb_cursor_open(txn, dbs.pathToGuid, &cursor) != MDB_SUCCESS)
        return out;
    MDB_val key {};
    MDB_val value {};
    while (mdb_cursor_get(cursor, &key, &value, MDB_NEXT) == MDB_SUCCESS)
    {
        auto parsed = GuidDB::Parse(FromVal(value));
        if (!parsed)
            continue;
        SourceAssetDBRecord record;
        record.record = GuidDB::ToRecord(FromVal(key), *parsed);
        record.assetHash = parsed->assetHash;
        record.metaFileHash = parsed->metaHash;
        out.push_back(std::move(record));
    }
    mdb_cursor_close(cursor);
    return out;
}
} // namespace

std::vector<SourceAssetDBRecord> SourceAssetDB::ReadTxn::GetAllRecords() const
{
    return ReadAllRecords(m_txn);
}

const SourceAssetRecord* SourceAssetDBRefreshResult::FindById(AssetId id) const
{
    const auto found = m_indexById.find(id);
    return found == m_indexById.end() ? nullptr : &records[found->second].record;
}

const SourceAssetRecord* SourceAssetDBRefreshResult::FindByPath(const std::filesystem::path& path) const
{
    const auto found = m_indexByPath.find(PathKey(path));
    return found == m_indexByPath.end() ? nullptr : &records[found->second].record;
}

void SourceAssetDBRefreshResult::RebuildIndexes()
{
    m_indexById.clear();
    m_indexByPath.clear();
    for (size_t index = 0; index < records.size(); ++index)
    {
        const auto& record = records[index].record;
        m_indexById.emplace(record.id, index);
        m_indexByPath.emplace(PathKey(record.absolutePath), index);
    }
}

void SourceAssetDBRefreshResult::SelectRefreshedPaths(
    const SourceAssetDBRefreshResult& previous,
    std::span<const std::filesystem::path> paths)
{
    std::unordered_set<std::string> selected;
    selected.reserve(paths.size());
    for (const auto& path : paths)
        selected.insert(PathKey(path));
    const auto outsideSelection = [&](const SourceAssetDBRecord& entry)
    {
        const auto key = PathKey(entry.record.absolutePath);
        return !selected.contains(key) && !previous.m_indexByPath.contains(key);
    };
    if (std::erase_if(records, outsideSelection) != 0u)
        RebuildIndexes();
}

SourceAssetDBRefreshResult SourceAssetDB::Refresh(std::span<const std::filesystem::path> roots, bool readOnly)
{
    std::vector<SourceAssetRoot> mounted;
    mounted.reserve(roots.size());
    for (const auto& root : roots)
        mounted.push_back({ root, readOnly, "" });
    return Refresh(mounted);
}

SourceAssetDBRefreshResult SourceAssetDB::Refresh(
    std::span<const SourceAssetRoot> roots,
    std::span<const std::filesystem::path> paths,
    const SourceAssetScanProgressCallback& progress)
{
    SourceAssetDBRefreshResult result;
    AssetDiagnostics& diagnostics = result.diagnostics;
    auto addDiagnostic = [&diagnostics](
                             AssetDiagnosticSeverity severity, const std::string& code, const AssetId& id,
                             const std::filesystem::path& path, const std::string& message) {
        diagnostics.push_back({ severity, code, id, path, message });
    };

    if (!IsAvailable())
    {
        addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-not-open", AssetId(), {}, "SourceAssetDB is not open.");
        m_impl->diagnostics = diagnostics;
        return result;
    }

    if (m_impl->readOnly)
    {
        addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-read-only", {}, m_impl->directory, "Cannot refresh a read-only source catalog.");
        m_impl->diagnostics = diagnostics;
        return result;
    }

    const std::lock_guard writeLock(m_impl->writeMutex);
    if (!EnsureEnvOpen(*m_impl))
    {
        addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-not-open", AssetId(), {},
            "SourceAssetDB environment could not be opened.");
        m_impl->diagnostics = diagnostics;
        return result;
    }
    // The environment is transient: close it when Refresh returns so no
    // handle (or file lock) outlives the call. Reads reopen lazily.
    struct EnvGuard
    {
        const std::shared_ptr<Impl>& impl;
        ~EnvGuard()
        {
            if (impl.use_count() == 1)
                CloseEnvHandle(*impl);
        }
    } envGuard{m_impl};

    std::vector<SourceAssetRoot> uniqueRoots;
    for (const auto& root : roots)
    {
        const auto key = PathKey(root.path);
        bool duplicate = false;
        for (const auto& existing : uniqueRoots)
        {
            if (PathKey(existing.path) == key)
            {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
            uniqueRoots.push_back(root);
    }

    using EnumEntry = HashDB::DirEntry;
    std::vector<EnumEntry> entries;
    std::vector<std::filesystem::path> orphanMetas;
    bool rootsOk = !uniqueRoots.empty();
    std::unordered_set<std::string> requested;
    const auto collect = [&](const std::filesystem::path& path, const SourceAssetRoot& root, const std::filesystem::path& normalizedRoot)
    {
        if (IsInsideOtherMountedRoot(path, normalizedRoot, uniqueRoots))
            return;
        std::error_code ec;
        const auto physicalRoot = std::filesystem::weakly_canonical(normalizedRoot, ec);
        if (ec)
        {
            rootsOk = false;
            addDiagnostic(AssetDiagnosticSeverity::Error, "asset-root-unreadable", {}, normalizedRoot, ec.message());
            return;
        }
        const auto outside = [&](const std::filesystem::path& file)
        {
            const auto resolved = std::filesystem::weakly_canonical(file, ec);
            return ec || PathEscapesRoot(resolved, physicalRoot);
        };
        if (outside(path) || outside(GetAssetMetaPath(path)))
        {
            addDiagnostic(AssetDiagnosticSeverity::Warning, "asset-scan-entry-outside-root", {}, path, "Asset entry resolves outside its mounted source root and was skipped.");
            return;
        }
        EnumEntry item;
        item.absolutePath = NormalizeAssetPath(path);
        item.key = PathKey(path);
        item.mtime = HashDB::FileMtimeTicks(item.absolutePath);
        item.metaPath = GetAssetMetaPath(item.absolutePath);
        item.metaExists = FilesystemQuery::Exists(item.metaPath).value;
        item.metaMtime = item.metaExists ? HashDB::FileMtimeTicks(item.metaPath) : 0;
        item.root = normalizedRoot;
        item.readOnly = root.readOnly;
        item.identityNamespace = root.identityNamespace;
        entries.push_back(std::move(item));
    };

    for (const auto& root : uniqueRoots)
    {
        const auto normalizedRoot = NormalizeAssetPath(root.path);
        std::error_code error;
        if (root.path.empty() || normalizedRoot.empty() || normalizedRoot == normalizedRoot.root_path() ||
            !FilesystemQuery::Exists(normalizedRoot).value || !FilesystemQuery::IsDirectory(normalizedRoot).value)
        {
            addDiagnostic(AssetDiagnosticSeverity::Error, "asset-root-invalid", AssetId(), root.path,
                "Asset root does not exist or is not a directory.");
            rootsOk = false;
            continue;
        }

        if (!paths.empty())
        {
            for (const auto& input : paths)
            {
                const auto path = NormalizeAssetPath(input);
                if (IsMetaFilePath(path) || PathEscapesRoot(path, normalizedRoot) || IsInsideOtherMountedRoot(path, normalizedRoot, uniqueRoots) || !requested.insert(PathKey(path)).second)
                    continue;
                const auto status = FilesystemQuery::IsRegularFile(path);
                if (status.value)
                    collect(path, root, normalizedRoot);
                else if (!status.Ok() && status.error != kFileSystemErrorNotFound)
                {
                    rootsOk = false;
                    addDiagnostic(AssetDiagnosticSeverity::Warning, "asset-scan-entry-skipped", {}, path, "Known-source refresh could not read an asset entry.");
                }
            }
            continue;
        }
        std::filesystem::recursive_directory_iterator iterator(normalizedRoot, error);
        if (error)
        {
            addDiagnostic(AssetDiagnosticSeverity::Error, "asset-root-unreadable", AssetId(), normalizedRoot,
                "Asset root could not be enumerated.");
            rootsOk = false;
            continue;
        }
        const std::filesystem::recursive_directory_iterator end;
        for (; iterator != end; iterator.increment(error))
        {
            if (error)
            {
                addDiagnostic(AssetDiagnosticSeverity::Warning, "asset-scan-entry-skipped", AssetId(),
                    normalizedRoot, "An asset entry could not be read during scan.");
                error.clear();
                continue;
            }
            const auto& entry = *iterator;
            if (entry.is_directory(error))
            {
                if (ShouldSkipReservedDirectory(normalizedRoot, entry.path().lexically_normal()))
                    iterator.disable_recursion_pending();
                error.clear();
                continue;
            }
            if (error || !entry.is_regular_file(error) || error)
            {
                error.clear();
                continue;
            }
            const auto path = entry.path().lexically_normal();
            if (IsMetaFilePath(path))
            {
                orphanMetas.push_back(path);
                continue;
            }
            collect(path, root, normalizedRoot);
        }
        if (error)
            error.clear();
    }

    if (!paths.empty() && requested.empty())
    {
        addDiagnostic(AssetDiagnosticSeverity::Error, "asset-root-invalid", {}, {}, "No requested sources belong to the mounted roots.");
        rootsOk = false;
    }
    if (!rootsOk)
    {
        m_impl->diagnostics = diagnostics;
        return result;
    }

    std::string error;
    LmdbTxn txn;
    if (!BeginTxn(m_impl->env.env, 0, txn, error))
    {
        addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-txn-failed", AssetId(), {}, error);
        m_impl->diagnostics = diagnostics;
        return result;
    }
    Dbs dbs;
    if (!OpenAllDbs(txn.txn, dbs, error))
    {
        addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-open-failed", AssetId(), {}, error);
        m_impl->diagnostics = diagnostics;
        return result;
    }

    // Load existing hash rows.
    HashDB::Rows hashRows;
    {
        MDB_cursor* cursor = nullptr;
        if (mdb_cursor_open(txn.txn, dbs.hash, &cursor) == MDB_SUCCESS)
        {
            MDB_val k {};
            MDB_val v {};
            while (mdb_cursor_get(cursor, &k, &v, MDB_NEXT) == MDB_SUCCESS)
            {
                if (auto row = HashDB::Row::Parse(FromVal(v)))
                    hashRows.emplace(FromVal(k), std::move(*row));
            }
            mdb_cursor_close(cursor);
        }
    }
    // Load existing guid rows.
    GuidDB::Rows guidRows;
    {
        MDB_cursor* cursor = nullptr;
        if (mdb_cursor_open(txn.txn, dbs.pathToGuid, &cursor) == MDB_SUCCESS)
        {
            MDB_val k {};
            MDB_val v {};
            while (mdb_cursor_get(cursor, &k, &v, MDB_NEXT) == MDB_SUCCESS)
            {
                if (auto parsed = GuidDB::Parse(FromVal(v)))
                    guidRows[FromVal(k)] = *parsed;
            }
            mdb_cursor_close(cursor);
        }
    }

    m_impl->hashes.HashEntries(hashRows, entries, progress);

    std::unordered_set<std::string> dirtyHashKeys;
    const auto cacheHash = [&](const std::string& key, const HashDB::Row& row)
    {
        const auto found = hashRows.find(key);
        if (found != hashRows.end() && found->second.mtime == row.mtime)
            return;
        hashRows.insert_or_assign(key, row);
        dirtyHashKeys.insert(key);
    };
    for (auto& entry : entries)
    {
        if (entry.sourceHash)
        {
            const auto current = HashDB::FileMtimeTicks(entry.absolutePath);
            if (current != entry.sourceHash->mtime)
                entry.sourceHash = m_impl->hashes.StableHash(hashRows, entry.absolutePath, current);
        }
        if (entry.metaExists && entry.metaHash)
        {
            entry.loadedMeta = AssetMeta::Load(entry.metaPath);
            if (HashDB::FileMtimeTicks(entry.metaPath) != entry.metaHash->mtime)
                entry.metaHash.reset();
        }
        if (!entry.sourceHash || (entry.metaExists && !entry.metaHash) || entry.metaExists != FilesystemQuery::Exists(entry.metaPath).value)
        {
            addDiagnostic(AssetDiagnosticSeverity::Error, "asset-hash-failed", {}, entry.absolutePath, "Source or metadata changed during the scan or could not be read. Previous catalog entries were retained.");
            m_impl->diagnostics = diagnostics;
            return result;
        }
        cacheHash(entry.key, *entry.sourceHash);
        if (entry.metaHash)
            cacheHash(PathKey(entry.metaPath), *entry.metaHash);
    }
    // Only a one-to-one move inside the same writable mount can inherit an orphan's settings.
    std::unordered_map<std::string, AssetMeta> recovered;
    if (paths.empty() && !orphanMetas.empty())
    {
        std::unordered_map<std::string, const EnumEntry*> destinations;
        std::unordered_set<std::string> explicitOwners;
        for (const auto& entry : entries)
        {
            if (entry.loadedMeta)
                explicitOwners.insert(entry.loadedMeta->id.ToString());
            if (entry.readOnly || entry.metaExists || guidRows.contains(entry.key))
                continue;
            const auto [candidate, inserted] = destinations.emplace(entry.sourceHash->hash, &entry);
            if (!inserted)
                candidate->second = nullptr;
        }

        std::unordered_set<std::string> ambiguous;
        for (const auto& metaPath : orphanMetas)
        {
            if (destinations.empty())
                break;
            const auto oldPath = metaPath.parent_path() / metaPath.stem();
            const auto row = guidRows.find(PathKey(oldPath));
            if (row == guidRows.end() || row->second.readOnly || explicitOwners.contains(row->second.guid.ToString()))
                continue;
            const auto destination = destinations.find(row->second.assetHash);
            if (destination == destinations.end() || !destination->second)
                continue;
            const auto& entry = *destination->second;
            if (PathEscapesRoot(oldPath, entry.root) || IsInsideOtherMountedRoot(oldPath, entry.root, uniqueRoots))
                continue;
            if (oldPath.extension() != entry.absolutePath.extension() || FilesystemQuery::Exists(oldPath).value)
                continue;

            std::error_code ec;
            if (std::filesystem::is_symlink(metaPath, ec) || ec)
                continue;
            auto meta = AssetMeta::Load(metaPath);
            if (!meta || meta->id != row->second.guid)
                continue;
            if (!recovered.emplace(entry.key, std::move(*meta)).second)
                ambiguous.insert(entry.key);
        }
        for (const auto& key : ambiguous)
            recovered.erase(key);
    }

    GuidDB::OrderClaims(entries, guidRows);
    GuidDB identities;
    auto& claimedGuidToPath = identities.claimedPaths;
    std::unordered_set<std::string> enumeratedKeys;
    struct PendingMetaWrite
    {
        std::filesystem::path metaPath;
        AssetMeta meta;
        std::string pathKey;
    };
    std::vector<PendingMetaWrite> pendingMetaWrites;
    bool ok = true;
    if (!requested.empty())
    {
        for (const auto& [key, row] : guidRows)
        {
            if (!requested.contains(key))
                claimedGuidToPath.emplace(row.guid.ToString(), key);
        }
    }

    for (const auto& item : entries)
    {
        const auto& loadedMeta = item.loadedMeta;
        AssetMeta meta = loadedMeta.value_or(AssetMeta::CreateForAsset(item.absolutePath));
        const auto relativePath = std::filesystem::relative(item.absolutePath, item.root);
        if (item.readOnly && !loadedMeta.has_value())
        {
            const auto relativeUtf8 = relativePath.generic_u8string();
            const auto relativeText =
                std::string(reinterpret_cast<const char*>(relativeUtf8.data()), relativeUtf8.size());
            const auto normalizedRelative = NormalizePluginAssetPath(relativeText);
            const auto identity = item.identityNamespace.empty()
                ? "readonly-asset:" + relativePath.lexically_normal().generic_string()
                : item.identityNamespace.ends_with('/')
                    ? item.identityNamespace + normalizedRelative
                    : item.identityNamespace + ":" + normalizedRelative;
            meta.id = AssetId(NLS::Guid::NewDeterministic(identity));
        }

        const auto inferredType = InferAssetType(item.absolutePath);
        const auto inferredTypeId = InferAssetTypeId(item.absolutePath);
        if (inferredType != AssetType::Unknown && meta.assetType != inferredType)
        {
            meta.assetType = inferredType;
            meta.importerId = InferImporterId(meta.assetType);
        }
        else if (meta.assetType == AssetType::Unknown)
        {
            meta.assetType = inferredType;
        }
        if (!inferredTypeId.Empty())
            meta.assetTypeId = inferredTypeId;
        if (meta.assetTypeId.Empty())
            meta.assetTypeId = AssetTypeIdFor(meta.assetType);
        if (meta.importerId.empty() || meta.importerId == "unknown")
            meta.importerId = InferImporterId(meta.assetType);
        meta.importerVersion = std::max(meta.importerVersion, GetCurrentImporterVersion(meta.assetType));

        const auto existingIt = guidRows.find(item.key);
        const GuidDB::Row* existing = existingIt != guidRows.end() ? &existingIt->second : nullptr;

        std::string deleted;
        if (!existing && !item.readOnly && !loadedMeta)
            DbGet(txn.txn, dbs.deletedPathToGuid, item.key, deleted);
        const auto moved = recovered.find(item.key);
        if (!identities.Claim(item, meta, existing, moved == recovered.end() ? nullptr : &moved->second, deleted, diagnostics))
            continue;
        const auto candidate = meta.id;
        enumeratedKeys.insert(item.key);

        const bool pendingWrite = !item.readOnly && (!loadedMeta.has_value() || *loadedMeta != meta);
        if (pendingWrite)
            pendingMetaWrites.push_back({ item.metaPath, meta, item.key });

        GuidDB::Row row;
        row.guid = candidate;
        if (item.metaHash)
            row.metaHash = item.metaHash->hash;
        row.assetHash = item.sourceHash->hash;
        row.importerId = meta.importerId;
        row.importerVersion = meta.importerVersion;
        row.assetType = static_cast<int>(meta.assetType);
        row.assetTypeId = meta.assetTypeId.value;
        row.readOnly = item.readOnly;
        row.relativePath = relativePath.lexically_normal().generic_string();

        const bool changed = !existing || *existing != row || pendingWrite;

        if (existing == nullptr)
            result.changes.added.push_back(item.absolutePath);
        else if (changed)
            result.changes.changed.push_back(item.absolutePath);

        if (changed)
        {
            if (!DbPut(txn.txn, dbs.pathToGuid, item.key, GuidDB::Encode(row), error))
            {
                addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-write-failed", candidate, item.absolutePath, error);
                ok = false;
                break;
            }
        }
    }

    // Persist recomputed hash rows.
    if (ok)
    {
        for (const auto& key : dirtyHashKeys)
        {
            const auto& row = hashRows[key];
            if (!DbPut(txn.txn, dbs.hash, key, row.Encode(), error))
            {
                addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-write-failed", AssetId(), {}, error);
                ok = false;
                break;
            }
        }
    }

    // Resolve reverse mappings after every claim is known, including swaps and case-only renames.
    if (ok)
    {
        for (const auto& [key, row] : guidRows)
        {
            if (!requested.empty() && !requested.contains(key))
                continue;
            const auto guid = row.guid.ToString();
            const bool retired = !claimedGuidToPath.contains(guid);
            if (retired && !DbDel(txn.txn, dbs.guidToPath, guid, error))
            {
                addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-write-failed", row.guid, key, error);
                ok = false;
                break;
            }
            if (enumeratedKeys.contains(key))
                continue;
            result.changes.removed.push_back(std::filesystem::path(key));
            const bool retained = !retired || (DbPut(txn.txn, dbs.deletedPathToGuid, key, guid, error) && DbPut(txn.txn, dbs.deletedGuidToPath, guid, key, error));
            const bool removed = DbDel(txn.txn, dbs.pathToGuid, key, error) && DbDel(txn.txn, dbs.hash, key, error);
            if (!retained || !removed || !DbDel(txn.txn, dbs.hash, PathKey(GetAssetMetaPath(key)), error))
            {
                addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-write-failed", row.guid, {}, error);
                ok = false;
                break;
            }
        }
    }

    if (ok)
    {
        for (const auto& [guid, key] : claimedGuidToPath)
        {
            if (!requested.empty() && !requested.contains(key))
                continue;
            std::string mapped;
            std::string deletedKey;
            std::string deletedGuid;
            const bool restored = DbGet(txn.txn, dbs.deletedGuidToPath, guid, deletedKey);
            const bool reused = DbGet(txn.txn, dbs.deletedPathToGuid, key, deletedGuid);
            const bool current = DbGet(txn.txn, dbs.guidToPath, guid, mapped) && mapped == key;
            const auto removeDeleted = [&](const std::string& path, const std::string& id)
            {
                return DbDel(txn.txn, dbs.deletedPathToGuid, path, error) && DbDel(txn.txn, dbs.deletedGuidToPath, id, error);
            };
            const bool indexed = current || DbPut(txn.txn, dbs.guidToPath, guid, key, error);
            const bool cleared = (!restored || removeDeleted(deletedKey, guid)) && (!reused || removeDeleted(key, deletedGuid));
            if (!indexed || !cleared)
            {
                addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-write-failed", AssetId(), key, error);
                ok = false;
                break;
            }
        }
    }

    uint64_t newVersion = 0;
    if (ok)
    {
        std::string stored;
        const auto next = DbGet(txn.txn, dbs.misc, VersionTracker::Key, stored) ?
                              VersionTracker::Next(stored) :
                              std::nullopt;
        if (!next)
        {
            addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-version-invalid", {}, m_impl->directory, "The source refresh generation is missing, invalid or exhausted.");
            ok = false;
        }
        else if (!DbPut(txn.txn, dbs.misc, VersionTracker::Key, std::to_string(*next), error))
        {
            addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-write-failed", {}, {}, error);
            ok = false;
        }
        else
            newVersion = *next;
    }

    if (ok)
    {
        const int commitResult = txn.Commit();
        if (commitResult != MDB_SUCCESS)
        {
            addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-commit-failed", AssetId(), {},
                LmdbError("mdb_txn_commit", commitResult));
            ok = false;
        }
    }

    result.ok = ok;
    result.refreshVersion = ok ? newVersion : 0;
    m_impl->diagnostics = diagnostics;
    if (!ok)
        return result;

    // Meta sidecars are written only after a successful commit. Their new
    // hashes are patched back into the guid/hash rows in a follow-up txn.
    HashDB::Rows patchedMetaHashes;
    for (const auto& pending : pendingMetaWrites)
    {
        if (!pending.meta.Save(pending.metaPath))
        {
            result.ok = false;
            addDiagnostic(AssetDiagnosticSeverity::Error, "asset-meta-write-failed", pending.meta.id, pending.metaPath, "Failed to write asset metadata sidecar.");
            continue;
        }
        if (auto row = m_impl->hashes.StableHash(hashRows, pending.metaPath, HashDB::FileMtimeTicks(pending.metaPath)))
            patchedMetaHashes.emplace(pending.pathKey, std::move(*row));
        else
        {
            result.ok = false;
            addDiagnostic(AssetDiagnosticSeverity::Error, "asset-meta-write-failed", pending.meta.id, pending.metaPath, "Asset metadata sidecar could not be hashed after writing it.");
        }
    }
    if (!patchedMetaHashes.empty())
    {
        LmdbTxn patch;
        std::string patchError;
        if (BeginTxn(m_impl->env.env, 0, patch, patchError) && OpenAllDbs(patch.txn, dbs, patchError))
        {
            bool patchOk = true;
            for (const auto& [pathKey, hashRow] : patchedMetaHashes)
            {
                GuidDB::Row row;
                if (!ReadRowAt(patch.txn, dbs.pathToGuid, pathKey, row))
                    continue;
                row.metaHash = hashRow.hash;
                const auto metaKey = PathKey(GetAssetMetaPath(std::filesystem::path(pathKey)));
                patchOk = DbPut(patch.txn, dbs.pathToGuid, pathKey, GuidDB::Encode(row), patchError) && DbPut(patch.txn, dbs.hash, metaKey, hashRow.Encode(), patchError);
                if (!patchOk)
                    break;
            }
            if (!patchOk || patch.Commit() != MDB_SUCCESS)
            {
                addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-meta-patch-failed", AssetId(), {}, "Failed to publish metadata hashes.");
                result.ok = false;
            }
        }
        else
        {
            addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-meta-patch-failed", AssetId(), {}, patchError);
            result.ok = false;
        }
    }

    if (!result.ok)
    {
        m_impl->diagnostics = diagnostics;
        return result;
    }

    for (const auto& metaPath : orphanMetas)
    {
        bool insideWritable = false;
        bool insideReadOnly = false;
        for (const auto& root : uniqueRoots)
        {
            if (!PathEscapesRoot(metaPath, NormalizeAssetPath(root.path)))
            {
                if (root.readOnly)
                    insideReadOnly = true;
                else
                    insideWritable = true;
            }
        }
        if (!insideWritable || insideReadOnly)
            continue;
        const auto sourcePath = metaPath.parent_path() / metaPath.stem();
        if (enumeratedKeys.contains(PathKey(sourcePath)) || FilesystemQuery::Exists(sourcePath).value)
            continue;
        std::error_code removeError;
        std::filesystem::remove(metaPath, removeError);
        if (removeError)
        {
            addDiagnostic(AssetDiagnosticSeverity::Warning, "asset-meta-orphan-delete-failed", AssetId(), metaPath,
                "Stale asset metadata could not be deleted.");
        }
    }

    LmdbTxn snapshot;
    if (!BeginTxn(m_impl->env.env, MDB_RDONLY, snapshot, error))
    {
        result.ok = false;
        addDiagnostic(AssetDiagnosticSeverity::Error, "source-db-read-failed", {}, {}, error);
    }
    else
    {
        result.records = ReadAllRecords(snapshot.txn);
        result.RebuildIndexes();
    }
    m_impl->diagnostics = diagnostics;
    return result;
}

}
