#include "Assets/ImportedAssetDB.h"
#include "Core/Filesystem/FileSystem.h"

#include "Filesystem/FileSystemQuery.h"
#include "Assets/ArtifactDatabasePatch.h"

#include <lmdb.h>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <sys/stat.h>
#endif

#include "Debug/Logger.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <future>
#include <thread>
#include <memory>
#include <mutex>
#include <sstream>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace NLS::Core
{
namespace
{
constexpr const char* kArtifactDatabaseSchema = "Nullus.ArtifactDB.LMDB";
constexpr const char* kArtifactDatabaseVersion = "6";
constexpr const char* kPreviousArtifactDatabaseVersion = "5";
constexpr const char* kArtifactDatabaseIdentityKey = "database-id";
constexpr const char* kMetaDatabaseName = "meta";
constexpr const char* kManifestDatabaseName = "manifest";
constexpr const char* kRecordsDatabaseName = "records";
constexpr const char* kDependenciesDatabaseName = "dependencies";
constexpr size_t kDefaultLmdbMapSize = 64ull * 1024ull * 1024ull;
constexpr size_t kLmdbMapGrowthPadding = 16ull * 1024ull * 1024ull;
constexpr size_t kLmdbRecordOverheadEstimate = 512u;

bool IsSupportedArtifactDatabaseVersion(const std::string_view version)
{
    return version == kArtifactDatabaseVersion || version == kPreviousArtifactDatabaseVersion;
}

// A load returns a private working copy. Cache one committed revision per database,
// with a bounded number of roots for sessions opening many temporary projects.
struct DecodedDatabase
{
    std::string stamp;
    ImportedAssetDB data;
};

constexpr size_t kDecodedDatabaseLimit = 4u;

// Function-local statics: the decoded cache and the observer registry are
// reached from commit notifications that can arrive while the process is
// shutting down, and a namespace-scope mutex may already be destroyed by then.
std::mutex& DecodedDatabaseMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::unordered_map<std::string, DecodedDatabase>& DecodedDatabases()
{
    static std::unordered_map<std::string, DecodedDatabase> databases;
    return databases;
}

std::mutex& ArtifactCommitObserversMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::unordered_map<std::string, std::weak_ptr<std::atomic<uint64_t>>>& ArtifactCommitObservers()
{
    static std::unordered_map<std::string, std::weak_ptr<std::atomic<uint64_t>>> observers;
    return observers;
}

std::string ArtifactCommitObserverKey(const std::filesystem::path& path)
{
    std::error_code error;
    auto absolute = std::filesystem::absolute(path, error);
    auto key = (error ? path : absolute).lexically_normal().generic_string();
#if defined(_WIN32)
    std::transform(key.begin(), key.end(), key.begin(),
        [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
#endif
    return key;
}

void NotifyArtifactDatabaseCommit(const std::filesystem::path& path)
{
    std::shared_ptr<std::atomic<uint64_t>> revision;
    {
        std::lock_guard lock(ArtifactCommitObserversMutex());
        const auto found = ArtifactCommitObservers().find(ArtifactCommitObserverKey(path));
        if (found == ArtifactCommitObservers().end())
            return;
        revision = found->second.lock();
        if (!revision)
            ArtifactCommitObservers().erase(found);
    }
    if (revision)
        revision->fetch_add(1u, std::memory_order_release);
}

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
    bool committed = false;

    ~LmdbTxn()
    {
        if (txn != nullptr && !committed)
            mdb_txn_abort(txn);
    }
};

std::string LmdbErrorMessage(const std::string& operation, const int result)
{
    return operation + " failed (" + std::to_string(result) + "): " + mdb_strerror(result);
}

MDB_val ToMdbVal(const std::string& value)
{
    return MDB_val {
        value.size(),
        const_cast<char*>(value.data())
    };
}

std::string FromMdbVal(const MDB_val& value)
{
    return std::string(
        static_cast<const char*>(value.mv_data),
        static_cast<size_t>(value.mv_size));
}

bool OpenEnvironment(
    const std::filesystem::path& path,
    const bool readOnly,
    LmdbEnv& environment,
    std::string* errorMessage,
    const size_t mapSize = kDefaultLmdbMapSize)
{
    std::error_code error;
    if (readOnly)
    {
        // The message below already says "not a readable directory", which covers absent and
        // unreadable alike, so only the way the answer is obtained changes.
        if (!NLS::Core::FilesystemQuery::IsDirectory(path).value)
        {
            if (errorMessage != nullptr)
                *errorMessage = "Artifact database path is not a readable directory: " + path.string();
            return false;
        }
    }
    else
    {
        // Two steps on purpose: the case being detected is a path that EXISTS as something other
        // than a directory, which collapses if the existence check is folded into the query.
        if (NLS::Core::FilesystemQuery::Exists(path).value &&
            !NLS::Core::FilesystemQuery::IsDirectory(path).value)
        {
            if (errorMessage != nullptr)
                *errorMessage = "Artifact database path exists but is not a directory: " + path.string();
            return false;
        }
        std::string directoryDiagnostics;
        if (!NLS::Core::GetFileSystem().CreatePath(path.string(), &directoryDiagnostics))
        {
            if (errorMessage != nullptr)
                *errorMessage = "Failed to create artifact database directory " + path.string() + ": " +
                    directoryDiagnostics;
            return false;
        }
    }

    int result = mdb_env_create(&environment.env);
    if (result != MDB_SUCCESS)
    {
        if (errorMessage != nullptr)
            *errorMessage = LmdbErrorMessage("mdb_env_create", result);
        return false;
    }

    result = mdb_env_set_maxdbs(environment.env, 8u);
    if (result != MDB_SUCCESS)
    {
        if (errorMessage != nullptr)
            *errorMessage = LmdbErrorMessage("mdb_env_set_maxdbs", result);
        return false;
    }

    result = mdb_env_set_mapsize(environment.env, std::max(mapSize, kDefaultLmdbMapSize));
    if (result != MDB_SUCCESS)
    {
        if (errorMessage != nullptr)
            *errorMessage = LmdbErrorMessage("mdb_env_set_mapsize", result);
        return false;
    }

    const auto pathString = path.string();
    const unsigned int flags = readOnly ? MDB_RDONLY : 0u;
    result = mdb_env_open(environment.env, pathString.c_str(), flags, 0664);
    if (result != MDB_SUCCESS)
    {
        if (errorMessage != nullptr)
            *errorMessage = LmdbErrorMessage("mdb_env_open", result);
        return false;
    }
    return true;
}

bool PutString(MDB_txn* txn, const MDB_dbi database, const std::string& key, const std::string& value)
{
    auto keyValue = ToMdbVal(key);
    auto dataValue = ToMdbVal(value);
    return mdb_put(txn, database, &keyValue, &dataValue, 0u) == MDB_SUCCESS;
}

std::optional<std::string> GetString(MDB_txn* txn, const MDB_dbi database, const std::string& key)
{
    auto keyValue = ToMdbVal(key);
    MDB_val dataValue {};
    const auto result = mdb_get(txn, database, &keyValue, &dataValue);
    if (result != MDB_SUCCESS)
        return std::nullopt;
    return FromMdbVal(dataValue);
}

std::string EscapeField(const std::string& value)
{
    std::string escaped;
    escaped.reserve(value.size());
    for (const char character : value)
    {
        switch (character)
        {
        case '\\': escaped += "\\\\"; break;
        case '\t': escaped += "\\t"; break;
        case '\n': escaped += "\\n"; break;
        case '\r': escaped += "\\r"; break;
        default: escaped.push_back(character); break;
        }
    }
    return escaped;
}

std::string UnescapeField(const std::string& value)
{
    std::string unescaped;
    unescaped.reserve(value.size());
    for (size_t index = 0u; index < value.size(); ++index)
    {
        if (value[index] != '\\' || index + 1u >= value.size())
        {
            unescaped.push_back(value[index]);
            continue;
        }

        const char escaped = value[++index];
        switch (escaped)
        {
        case 't': unescaped.push_back('\t'); break;
        case 'n': unescaped.push_back('\n'); break;
        case 'r': unescaped.push_back('\r'); break;
        case '\\': unescaped.push_back('\\'); break;
        default:
            unescaped.push_back('\\');
            unescaped.push_back(escaped);
            break;
        }
    }
    return unescaped;
}

std::vector<std::string> SplitTabLine(const std::string& line)
{
    std::vector<std::string> fields;
    fields.reserve(static_cast<size_t>(std::count(line.begin(), line.end(), '\t')) + 1u);
    size_t fieldBegin = 0u;
    while (fieldBegin < line.size())
    {
        const size_t separator = line.find('\t', fieldBegin);
        const size_t fieldEnd = separator == std::string::npos ? line.size() : separator;
        const std::string_view rawField(line.data() + fieldBegin, fieldEnd - fieldBegin);
        if (rawField.find('\\') == std::string_view::npos)
            fields.emplace_back(rawField);
        else
            fields.push_back(UnescapeField(std::string(rawField)));
        if (separator == std::string::npos)
            break;
        fieldBegin = separator + 1u;
    }
    if (!line.empty() && line.back() == '\t')
        fields.emplace_back();
    return fields;
}

uint32_t ParseU32(const std::string& value)
{
    uint32_t result = 0u;
    std::from_chars(value.data(), value.data() + value.size(), result);
    return result;
}

size_t ParseSize(const std::string& value)
{
    size_t result = 0u;
    std::from_chars(value.data(), value.data() + value.size(), result);
    return result;
}

std::optional<size_t> TryParseSizeStrict(const std::string& value)
{
    if (value.empty())
        return std::nullopt;

    size_t result = 0u;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc {} || parsed.ptr != value.data() + value.size())
        return std::nullopt;
    return result;
}

int ToInt(const ArtifactType value)
{
    return static_cast<int>(value);
}

ArtifactType ToArtifactType(const std::string& value)
{
    int parsed = 0;
    std::from_chars(value.data(), value.data() + value.size(), parsed);
    return static_cast<ArtifactType>(parsed);
}

int ToInt(const ArtifactRecordStatus value)
{
    return static_cast<int>(value);
}

ArtifactRecordStatus ToStatus(const std::string& value)
{
    int parsed = 0;
    std::from_chars(value.data(), value.data() + value.size(), parsed);
    return static_cast<ArtifactRecordStatus>(parsed);
}

std::vector<std::string> SplitRecordKey(const std::string& key)
{
    std::vector<std::string> fields;
    std::string field;
    std::istringstream stream(key);
    while (std::getline(stream, field, '\n'))
        fields.push_back(std::move(field));
    if (!key.empty() && key.back() == '\n')
        fields.emplace_back();
    return fields;
}

void AppendField(std::ostream& stream, const std::string& field)
{
    stream << EscapeField(field);
}

std::string EncodeRecord(const ArtifactDatabaseRecord& record)
{
    std::ostringstream output;
    AppendField(output, record.sourceAssetId.ToString()); output << '\t';
    AppendField(output, record.artifactSourceAssetId.ToString()); output << '\t';
    AppendField(output, record.sourcePath); output << '\t';
    AppendField(output, record.subAssetKey); output << '\t';
    output << ToInt(record.artifactType) << '\t';
    AppendField(output, record.loaderId); output << '\t';
    AppendField(output, record.targetPlatform); output << '\t';
    AppendField(output, record.artifactPath); output << '\t';
    AppendField(output, record.contentHash); output << '\t';
    AppendField(output, record.displayName); output << '\t';
    AppendField(output, record.importerId); output << '\t';
    output << record.importerVersion << '\t';
    AppendField(output, record.primarySubAssetKey); output << '\t';
    output << record.dependencyCount << '\t';
    output << ToInt(record.status) << '\t';
    AppendField(output, record.codecId);
    output << '\t';
    if (!record.artifactDependencies)
        output << '-';
    else
    {
        output << record.artifactDependencies->size();
        for (const auto& dependency : *record.artifactDependencies)
        {
            output << '\t' << static_cast<int>(dependency.kind) << '\t';
            AppendField(output, dependency.value); output << '\t';
            AppendField(output, dependency.hashOrVersion);
        }
    }
    return output.str();
}

std::optional<ArtifactDatabaseRecord> DecodeRecord(const std::string& value)
{
    const auto fields = SplitTabLine(value);
    if (fields.size() < 15u)
        return std::nullopt;

    const auto sourceGuid = NLS::Guid::TryParse(fields[0]);
    const auto artifactSourceGuid = NLS::Guid::TryParse(fields[1]);
    if (!sourceGuid.has_value() || !artifactSourceGuid.has_value())
        return std::nullopt;
    const auto dependencyCount = TryParseSizeStrict(fields[13]);
    if (!dependencyCount.has_value())
        return std::nullopt;

    ArtifactDatabaseRecord record;
    record.sourceAssetId = AssetId(*sourceGuid);
    record.artifactSourceAssetId = AssetId(*artifactSourceGuid);
    record.sourcePath = fields[2];
    record.subAssetKey = fields[3];
    record.artifactType = ToArtifactType(fields[4]);
    record.loaderId = fields[5];
    record.targetPlatform = fields[6];
    record.artifactPath = fields[7];
    record.contentHash = fields[8];
    record.displayName = fields[9];
    record.importerId = fields[10];
    record.importerVersion = ParseU32(fields[11]);
    record.primarySubAssetKey = fields[12];
    record.dependencyCount = *dependencyCount;
    record.status = ToStatus(fields[14]);
    if (fields.size() >= 16u)
        record.codecId = fields[15];
    record.artifactDependencies.reset();
    if (fields.size() >= 17u)
    {
        if (fields[16] == "-")
        {
            if (fields.size() != 17u)
                return std::nullopt;
        }
        else
        {
            const auto count = TryParseSizeStrict(fields[16]);
            if (!count || *count > (fields.size() - 17u) / 3u || fields.size() != 17u + *count * 3u)
                return std::nullopt;
            record.artifactDependencies.emplace();
            record.artifactDependencies->reserve(*count);
            for (size_t index = 0u; index < *count; ++index)
            {
                const size_t offset = 17u + index * 3u;
                const auto kind = TryParseSizeStrict(fields[offset]);
                if (!kind || *kind > static_cast<size_t>(AssetDependencyKind::LocalArtifactReference))
                    return std::nullopt;
                record.artifactDependencies->push_back({static_cast<AssetDependencyKind>(*kind),
                    fields[offset + 1u], fields[offset + 2u]});
            }
        }
    }
    return record;
}

std::string EncodeManifestHeader(const ImportedAssetDB::ManifestHeader& header)
{
    std::ostringstream output;
    AppendField(output, header.sourceAssetId.ToString()); output << '\t';
    AppendField(output, header.sourcePath); output << '\t';
    AppendField(output, header.importerId); output << '\t';
    output << header.importerVersion << '\t';
    AppendField(output, header.targetPlatform); output << '\t';
    AppendField(output, header.primarySubAssetKey); output << '\t';
    output << header.dependencyCount << '\t';
    output << ToInt(header.status) << '\t';
    output << header.removedSubAssets.size();
    for (const auto& key : header.removedSubAssets)
    {
        output << '\t';
        AppendField(output, key);
    }
    output << '\t' << header.objectIdentities.size();
    for (const auto& object : header.objectIdentities)
    {
        for (const auto* field : {&object.kind, &object.key, &object.sourceId, &object.path, &object.name, &object.fingerprint})
        {
            output << '\t';
            AppendField(output, *field);
        }
        output << '\t' << (object.retired ? '1' : '0');
    }
    return output.str();
}

std::optional<ImportedAssetDB::ManifestHeader> DecodeManifestHeader(const std::string& value)
{
    const auto fields = SplitTabLine(value);
    if (fields.size() < 8u)
        return std::nullopt;

    const auto guid = NLS::Guid::TryParse(fields[0]);
    if (!guid.has_value())
        return std::nullopt;
    const auto dependencyCount = TryParseSizeStrict(fields[6]);
    if (!dependencyCount.has_value())
        return std::nullopt;

    ImportedAssetDB::ManifestHeader header;
    header.sourceAssetId = AssetId(*guid);
    header.sourcePath = fields[1];
    header.importerId = fields[2];
    header.importerVersion = ParseU32(fields[3]);
    header.targetPlatform = fields[4];
    header.primarySubAssetKey = fields[5];
    header.dependencyCount = *dependencyCount;
    header.status = ToStatus(fields[7]);
    if (fields.size() > 8u)
    {
        const auto removedCount = TryParseSizeStrict(fields[8]);
        if (!removedCount || *removedCount > fields.size() - 9u)
            return std::nullopt;
        size_t offset = 9u + *removedCount;
        header.removedSubAssets.assign(fields.begin() + 9, fields.begin() + offset);
        if (offset < fields.size())
        {
            const auto count = TryParseSizeStrict(fields[offset++]);
            if (!count || (fields.size() - offset) % 7u || *count != (fields.size() - offset) / 7u)
                return std::nullopt;
            for (; offset < fields.size(); offset += 7u)
            {
                if (fields[offset].empty() || fields[offset+1].empty() ||
                    (fields[offset+6] != "0" && fields[offset+6] != "1"))
                    return std::nullopt;
                header.objectIdentities.push_back({fields[offset], fields[offset+1], fields[offset+2],
                    fields[offset+3], fields[offset+4], fields[offset+5], fields[offset+6] == "1"});
            }
        }
    }
    return header;
}

std::string EncodeDependency(const AssetDependencyRecord& dependency)
{
    std::ostringstream output;
    output << static_cast<int>(dependency.kind) << '\t';
    AppendField(output, dependency.value); output << '\t';
    AppendField(output, dependency.hashOrVersion);
    return output.str();
}

std::optional<AssetDependencyRecord> DecodeDependency(const std::string& value)
{
    const auto fields = SplitTabLine(value);
    if (fields.size() != 3u)
        return std::nullopt;

    AssetDependencyRecord dependency;
    dependency.kind = static_cast<AssetDependencyKind>(ParseU32(fields[0]));
    dependency.value = fields[1];
    dependency.hashOrVersion = fields[2];
    return dependency;
}

std::string MakeStorageKey(
    const AssetId sourceAssetId,
    const std::string& subAssetKey,
    const std::string& targetPlatform)
{
    return sourceAssetId.ToString() + "\n" + subAssetKey + "\n" + targetPlatform;
}

std::string RecordStorageKey(const ArtifactDatabaseRecord& record)
{
    return MakeStorageKey(record.sourceAssetId, record.subAssetKey, record.targetPlatform);
}

std::string DependencyStorageKey(const std::string& dependencyKey, const size_t index)
{
    return dependencyKey + "\n" + std::to_string(index);
}

std::string DependencyCountKey(const std::string& dependencyKey)
{
    return dependencyKey + "\ncount";
}

bool IsDependencyCountKey(const std::string& key)
{
    constexpr std::string_view suffix = "\ncount";
    return key.size() >= suffix.size() &&
        std::string_view(key).substr(key.size() - suffix.size()) == suffix;
}

std::string_view DependencyCountBaseKey(const std::string& key)
{
    constexpr std::string_view suffix = "\ncount";
    return std::string_view(key).substr(0u, key.size() - suffix.size());
}

size_t EstimateSaveMapSize(
    const NLS::Vector<ArtifactDatabaseRecord, NLS::Base::AllocationCategory::Engine>& records,
    const NLS::Map<std::string, ImportedAssetDB::ManifestHeader, NLS::Base::AllocationCategory::Engine>& manifestHeadersBySourceTarget,
    const NLS::Map<std::string, NLS::Vector<AssetDependencyRecord, NLS::Base::AllocationCategory::Engine>, NLS::Base::AllocationCategory::Engine>& dependenciesBySourceTarget)
{
    size_t bytes = kLmdbMapGrowthPadding;
    bytes += std::string(kArtifactDatabaseSchema).size();
    bytes += std::string(kArtifactDatabaseVersion).size();

    for (const auto& record : records)
    {
        bytes += RecordStorageKey(record).size();
        bytes += EncodeRecord(record).size();
        bytes += kLmdbRecordOverheadEstimate;
    }

    for (const auto& [key, header] : manifestHeadersBySourceTarget)
    {
        bytes += key.size();
        bytes += EncodeManifestHeader(header).size();
        bytes += kLmdbRecordOverheadEstimate;
    }

    for (const auto& [key, dependencies] : dependenciesBySourceTarget)
    {
        bytes += DependencyCountKey(key).size();
        bytes += std::to_string(dependencies.size()).size();
        bytes += kLmdbRecordOverheadEstimate;

        for (size_t index = 0u; index < dependencies.size(); ++index)
        {
            bytes += DependencyStorageKey(key, index).size();
            bytes += EncodeDependency(dependencies[index]).size();
            bytes += kLmdbRecordOverheadEstimate;
        }
    }

    size_t mapSize = std::max(bytes * 2u, kDefaultLmdbMapSize);
    constexpr size_t kAlignment = 64ull * 1024ull * 1024ull;
    const size_t remainder = mapSize % kAlignment;
    if (remainder != 0u)
        mapSize += kAlignment - remainder;
    return mapSize;
}

#if defined(NLS_ENABLE_TEST_HOOKS)
size_t& ArtifactDatabaseSaveAttemptCountForTestingStorage()
{
    static size_t count = 0u;
    return count;
}

bool& ArtifactDatabaseFailNextSaveForTestingStorage()
{
    static bool fail = false;
    return fail;
}

size_t& ArtifactDatabaseFailSaveAttemptForTestingStorage()
{
    static size_t attempt = 0u;
    return attempt;
}

std::function<void()>& ArtifactDatabaseBeforeCommitForTestingStorage()
{
    static thread_local std::function<void()> callback;
    return callback;
}
#endif
}

std::shared_ptr<const std::atomic<uint64_t>> ObserveArtifactDatabaseCommits(
    const std::filesystem::path& path)
{
    std::lock_guard lock(ArtifactCommitObserversMutex());
    auto& entry = ArtifactCommitObservers()[ArtifactCommitObserverKey(path)];
    auto revision = entry.lock();
    if (!revision)
    {
        revision = std::make_shared<std::atomic<uint64_t>>(0u);
        entry = revision;
    }
    return revision;
}

void ImportedAssetDB::Clear()
{
    m_records.clear();
    m_manifestHeadersBySourceTarget.clear();
    m_dependenciesBySourceTarget.clear();
    m_indexByKey.clear();
    m_indicesBySourceAssetId.clear();
    m_snapshotRevision = 0u;
    m_snapshotPath.clear();
    m_snapshotIdentity.clear();
    ClearLastError();
#if defined(NLS_ENABLE_TEST_HOOKS)
    m_indexRebuildCountForTesting = 0u;
#endif
}

void ImportedAssetDB::UpsertManifest(
    const ArtifactManifest& manifest,
    std::string sourcePath,
    const ArtifactRecordStatus status)
{
    RemoveSourceTargetAndUpdateIndex(manifest.sourceAssetId, manifest.targetPlatform);
    const auto sourceTargetKey = MakeKey(manifest.sourceAssetId, {}, manifest.targetPlatform);
    m_manifestHeadersBySourceTarget[sourceTargetKey] = {
        manifest.sourceAssetId,
        std::move(sourcePath),
        manifest.importerId,
        manifest.importerVersion,
        manifest.targetPlatform,
        manifest.primarySubAssetKey,
        manifest.removedSubAssets,
        manifest.objectIdentities,
        manifest.dependencies.size(),
        status,
        true};
    m_dependenciesBySourceTarget[sourceTargetKey].assign(manifest.dependencies.begin(), manifest.dependencies.end());

    for (const auto& artifact : manifest.subAssets)
    {
        if (!IsContentStorageArtifactPath(artifact.artifactPath))
            continue;

        ArtifactDatabaseRecord record;
        record.sourceAssetId = manifest.sourceAssetId;
        record.artifactSourceAssetId = artifact.sourceAssetId.IsValid() ? artifact.sourceAssetId : manifest.sourceAssetId;
        record.sourcePath = m_manifestHeadersBySourceTarget[sourceTargetKey].sourcePath;
        record.subAssetKey = artifact.subAssetKey;
        record.artifactType = artifact.artifactType;
        record.loaderId = artifact.loaderId;
        record.codecId = artifact.codecId;
        record.targetPlatform = artifact.targetPlatform.empty() ? manifest.targetPlatform : artifact.targetPlatform;
        record.artifactPath = artifact.artifactPath;
        record.contentHash = artifact.contentHash;
        record.displayName = artifact.displayName;
        record.artifactDependencies = artifact.dependencies;
        record.importerId = manifest.importerId;
        record.importerVersion = manifest.importerVersion;
        record.primarySubAssetKey = manifest.primarySubAssetKey;
        record.dependencyCount = manifest.dependencies.size();
        record.status = status;
        AddRecord(std::move(record));
    }
}

std::optional<ArtifactManifest> ImportedAssetDB::BuildManifestForSource(const AssetId sourceAssetId) const
{
    for (const auto& [key, header] : m_manifestHeadersBySourceTarget)
    {
        (void)key;
        if (header.sourceAssetId == sourceAssetId)
            return BuildManifestForSource(sourceAssetId, header.targetPlatform);
    }
    return std::nullopt;
}

std::optional<ArtifactManifest> ImportedAssetDB::BuildManifestForSource(
    const AssetId sourceAssetId,
    const std::string& targetPlatform) const
{
    const auto sourceTargetKey = MakeKey(sourceAssetId, {}, targetPlatform);
    const auto header = m_manifestHeadersBySourceTarget.find(sourceTargetKey);
    if (header == m_manifestHeadersBySourceTarget.end())
        return std::nullopt;
    const auto records = FindBySource(sourceAssetId);
    std::vector<const ArtifactDatabaseRecord*> targetRecords;
    targetRecords.reserve(records.size());
    for (const auto* record : records)
    {
        if (record != nullptr && record->targetPlatform == targetPlatform)
            targetRecords.push_back(record);
    }

    ArtifactManifest manifest;
    manifest.sourceAssetId = sourceAssetId;
    manifest.importerId = header->second.importerId;
    manifest.importerVersion = header->second.importerVersion;
    manifest.targetPlatform = header->second.targetPlatform;
    manifest.primarySubAssetKey = header->second.primarySubAssetKey;
    manifest.sourcePath = header->second.sourcePath;
    manifest.removedSubAssets = header->second.removedSubAssets;
    manifest.objectIdentities = header->second.objectIdentities;
    if (const auto dependencies = m_dependenciesBySourceTarget.find(MakeKey(sourceAssetId, {}, manifest.targetPlatform));
        dependencies != m_dependenciesBySourceTarget.end())
    {
        manifest.dependencies.assign(dependencies->second.begin(), dependencies->second.end());
    }

    manifest.subAssets.reserve(targetRecords.size());
    for (const auto* record : targetRecords)
    {
        if (record == nullptr)
            continue;

        ImportedArtifact artifact;
        artifact.sourceAssetId = record->artifactSourceAssetId.IsValid()
            ? record->artifactSourceAssetId
            : record->sourceAssetId;
        artifact.subAssetKey = record->subAssetKey;
        artifact.artifactType = record->artifactType;
        artifact.loaderId = record->loaderId;
        artifact.codecId = record->codecId;
        artifact.targetPlatform = record->targetPlatform;
        artifact.artifactPath = record->artifactPath;
        artifact.contentHash = record->contentHash;
        artifact.displayName = record->displayName;
        artifact.dependencies = record->artifactDependencies;
        manifest.subAssets.push_back(std::move(artifact));
    }
    return manifest;
}

void ImportedAssetDB::MarkStatus(const AssetId sourceAssetId, const ArtifactRecordStatus status)
{
    for (auto& record : m_records)
    {
        if (record.sourceAssetId == sourceAssetId)
            record.status = status;
    }
    for (auto& [key, header] : m_manifestHeadersBySourceTarget)
    {
        (void)key;
        if (header.sourceAssetId == sourceAssetId)
            header.status = status;
    }
}

void ImportedAssetDB::RemoveSource(const AssetId sourceAssetId)
{
    RemoveSourceAndUpdateIndex(sourceAssetId);
}

const ArtifactDatabaseRecord* ImportedAssetDB::Find(
    const AssetId sourceAssetId,
    const std::string& subAssetKey,
    const std::string& targetPlatform) const
{
    const auto found = m_indexByKey.find(MakeKey(sourceAssetId, subAssetKey, targetPlatform));
    if (found == m_indexByKey.end() || found->second >= m_records.size())
        return nullptr;
    return &m_records[found->second];
}

std::vector<const ArtifactDatabaseRecord*> ImportedAssetDB::FindBySource(const AssetId sourceAssetId) const
{
    std::vector<const ArtifactDatabaseRecord*> result;
    const auto found = m_indicesBySourceAssetId.find(sourceAssetId);
    if (found == m_indicesBySourceAssetId.end())
        return result;

    result.reserve(found->second.size());
    for (const auto index : found->second)
    {
        if (index < m_records.size() && m_records[index].sourceAssetId == sourceAssetId)
            result.push_back(&m_records[index]);
    }
    return result;
}

const NLS::Vector<ArtifactDatabaseRecord, NLS::Base::AllocationCategory::Engine>& ImportedAssetDB::GetRecords() const
{
    return m_records;
}

void ImportedAssetDB::VisitRecords(const std::function<void(const ArtifactDatabaseRecord&)>& visitor) const
{
    if (!visitor)
        return;

    for (const auto& record : m_records)
        visitor(record);
}

ArtifactDatabaseStats ImportedAssetDB::GetStats() const
{
    ArtifactDatabaseStats stats;
    stats.totalRecords = m_records.size();
    for (const auto& record : m_records)
    {
        switch (record.status)
        {
        case ArtifactRecordStatus::Importing: ++stats.importingRecords; break;
        case ArtifactRecordStatus::UpToDate: ++stats.upToDateRecords; break;
        case ArtifactRecordStatus::Stale: ++stats.staleRecords; break;
        case ArtifactRecordStatus::Failed: ++stats.failedRecords; break;
        case ArtifactRecordStatus::Unknown:
        default:
            break;
        }
    }
    return stats;
}

#if defined(NLS_ENABLE_TEST_HOOKS)
size_t ImportedAssetDB::GetIndexRebuildCountForTesting() const
{
    return m_indexRebuildCountForTesting;
}

size_t ImportedAssetDB::GetIndexedSourceRecordCountForTesting(const AssetId sourceAssetId) const
{
    const auto found = m_indicesBySourceAssetId.find(sourceAssetId);
    return found != m_indicesBySourceAssetId.end() ? found->second.size() : 0u;
}

bool ImportedAssetDB::MutateRecordForTesting(
    const AssetId sourceAssetId,
    const std::string& subAssetKey,
    const std::string& targetPlatform,
    const std::function<void(ArtifactDatabaseRecord&)>& mutator)
{
    if (!mutator)
        return false;

    const auto found = m_indexByKey.find(MakeKey(sourceAssetId, subAssetKey, targetPlatform));
    if (found == m_indexByKey.end() || found->second >= m_records.size())
        return false;

    mutator(m_records[found->second]);
    RebuildIndex();
    return true;
}

size_t ImportedAssetDB::MutateRecordsForTesting(
    const std::function<bool(ArtifactDatabaseRecord&)>& mutator)
{
    if (!mutator)
        return 0u;

    size_t mutated = 0u;
    for (auto& record : m_records)
    {
        if (mutator(record))
            ++mutated;
    }

    if (mutated > 0u)
        RebuildIndex();
    return mutated;
}
#endif

std::string ImportedAssetDB::GetLastError() const
{
    return m_lastError;
}

ArtifactDatabaseSaveStatus ImportedAssetDB::GetLastSaveStatus() const
{
    return m_lastSaveStatus;
}

void ImportedAssetDB::ClearLastError() const
{
    m_lastError.clear();
}

bool ImportedAssetDB::Fail(std::string message) const
{
    m_lastError = std::move(message);
    return false;
}

bool ImportedAssetDB::FailLmdb(std::string operation, const int result) const
{
    return Fail(LmdbErrorMessage(operation, result));
}

namespace
{
bool ReadSourceManifest(MDB_txn* transaction,MDB_dbi manifests,MDB_dbi records,MDB_dbi dependencies,
    AssetId source,const std::string& target,ArtifactManifest& result,std::vector<std::string>* recordKeys,std::string& error)
{
    const auto base=MakeStorageKey(source,{},target);
    const auto headerText=GetString(transaction,manifests,base);
    const auto header=headerText?DecodeManifestHeader(*headerText):std::nullopt;
    if(!header || header->sourceAssetId!=source || header->targetPlatform!=target)
    {error="Artifact manifest header is missing or invalid";return false;}
    result.sourceAssetId = source;
    result.sourcePath = header->sourcePath;
    result.importerId = header->importerId;
    result.importerVersion = header->importerVersion;
    result.targetPlatform=target;result.primarySubAssetKey=header->primarySubAssetKey;
    result.removedSubAssets=header->removedSubAssets;
    result.objectIdentities=header->objectIdentities;
    const auto count=GetString(transaction,dependencies,DependencyCountKey(base));
    const auto size=count?TryParseSizeStrict(*count):std::nullopt;
    if(!size || *size!=header->dependencyCount){error="Artifact manifest dependency count is invalid";return false;}
    result.dependencies.reserve(*size);
    for(size_t i=0;i<*size;++i)
    {
        const auto text=GetString(transaction,dependencies,DependencyStorageKey(base,i));
        auto dependency=text?DecodeDependency(*text):std::nullopt;
        if(!dependency){error="Artifact manifest dependency is missing or invalid";return false;}
        result.dependencies.push_back(std::move(*dependency));
    }
    MDB_cursor* cursor=nullptr;int code=mdb_cursor_open(transaction,records,&cursor);
    if(code!=MDB_SUCCESS){error=LmdbErrorMessage("mdb_cursor_open(records)",code);return false;}
    const auto prefix=source.ToString()+"\n";MDB_val key=ToMdbVal(prefix),value{};
    for(code=mdb_cursor_get(cursor,&key,&value,MDB_SET_RANGE);code==MDB_SUCCESS;code=mdb_cursor_get(cursor,&key,&value,MDB_NEXT))
    {
        const auto storage=FromMdbVal(key);if(!std::string_view(storage).starts_with(prefix))break;
        const auto fields=SplitRecordKey(storage);if(fields.size()!=3 || fields[2]!=target)continue;
        auto record=DecodeRecord(FromMdbVal(value));
        if(!record || record->sourceAssetId!=source || record->targetPlatform!=target ||
            RecordStorageKey(*record)!=storage || record->dependencyCount!=*size)
        {mdb_cursor_close(cursor);error="Artifact source record is invalid";return false;}
        if(recordKeys)recordKeys->push_back(storage);
        result.subAssets.push_back({record->artifactSourceAssetId,record->subAssetKey,record->artifactType,record->loaderId,
            record->targetPlatform,record->artifactPath,record->contentHash,record->displayName,record->codecId,
            record->artifactDependencies});
    }
    mdb_cursor_close(cursor);
    if(code!=MDB_SUCCESS && code!=MDB_NOTFOUND){error=LmdbErrorMessage("mdb_cursor_get(records)",code);return false;}
    return true;
}
bool SameManifest(const ArtifactManifest& a,const ArtifactManifest& b)
{
    if(a.sourceAssetId!=b.sourceAssetId || a.importerId!=b.importerId || a.importerVersion!=b.importerVersion ||
        a.targetPlatform!=b.targetPlatform || a.primarySubAssetKey!=b.primarySubAssetKey ||
        a.removedSubAssets!=b.removedSubAssets || a.objectIdentities!=b.objectIdentities ||
        a.subAssets.size()!=b.subAssets.size() || a.dependencies.size()!=b.dependencies.size())return false;
    for(const auto& entry:a.subAssets)
    {
        const auto* expected=b.FindSubAsset(entry.subAssetKey);
        if(!expected || entry.sourceAssetId!=expected->sourceAssetId || entry.artifactType!=expected->artifactType ||
            entry.loaderId!=expected->loaderId || entry.codecId!=expected->codecId || entry.targetPlatform!=expected->targetPlatform ||
            entry.artifactPath!=expected->artifactPath || entry.contentHash!=expected->contentHash || entry.displayName!=expected->displayName ||
            entry.dependencies!=expected->dependencies)return false;
    }
    for(size_t i=0;i<a.dependencies.size();++i)
        if(a.dependencies[i].kind!=b.dependencies[i].kind || a.dependencies[i].value!=b.dependencies[i].value ||
            a.dependencies[i].hashOrVersion!=b.dependencies[i].hashOrVersion)return false;
    return true;
}
bool OpenSourceTables(MDB_txn* transaction,MDB_dbi& meta,MDB_dbi& manifests,MDB_dbi& records,MDB_dbi& dependencies,bool create,std::string& error)
{
    for(const auto& [name,table]:std::array<std::pair<const char*,MDB_dbi*>,4>{{{kMetaDatabaseName,&meta},{kManifestDatabaseName,&manifests},
        {kRecordsDatabaseName,&records},{kDependenciesDatabaseName,&dependencies}}})
    {
        const int code=mdb_dbi_open(transaction,name,create?MDB_CREATE:0,table);
        if(code!=MDB_SUCCESS){error=LmdbErrorMessage("mdb_dbi_open",code);return false;}
    }
    const auto schema=GetString(transaction,meta,"schema"),version=GetString(transaction,meta,"version");
    if(schema && (*schema!=kArtifactDatabaseSchema || !version || !IsSupportedArtifactDatabaseVersion(*version)))
    {error="Artifact database schema/version is unsupported";return false;}
    return create || schema.has_value();
}
}


std::vector<std::string> EncodeArtifactManifestRows(const ArtifactManifest& manifest)
{
    if (!manifest.sourceAssetId.IsValid() || !manifest.FindPrimaryArtifact() || manifest.targetPlatform.empty())
        return {};
    ImportedAssetDB delta;
    delta.UpsertManifest(manifest, manifest.sourcePath, ArtifactRecordStatus::UpToDate);
    if (delta.GetRecords().size() != manifest.subAssets.size())
        return {};

    const ImportedAssetDB::ManifestHeader header{
        manifest.sourceAssetId, manifest.sourcePath, manifest.importerId, manifest.importerVersion, manifest.targetPlatform, manifest.primarySubAssetKey, manifest.removedSubAssets, manifest.objectIdentities, manifest.dependencies.size(), ArtifactRecordStatus::UpToDate};
    std::vector<std::string> rows;
    rows.reserve(2u + manifest.dependencies.size() + manifest.subAssets.size());
    rows.push_back(EncodeManifestHeader(header));
    rows.push_back(std::to_string(manifest.subAssets.size()));
    for (const auto& dependency : manifest.dependencies)
        rows.push_back(EncodeDependency(dependency));
    for (const auto& record : delta.GetRecords())
        rows.push_back(EncodeRecord(record));
    return rows;
}

std::optional<ArtifactManifest> DecodeArtifactManifestRows(const std::vector<std::string>& rows)
{
    if (rows.size() < 3u)
        return std::nullopt;
    const auto header = DecodeManifestHeader(rows.front());
    const auto count = TryParseSizeStrict(rows[1]);
    if (!header || !count || *count == 0u || *count > rows.size() - 2u || header->dependencyCount != rows.size() - 2u - *count || !header->sourceAssetId.IsValid() || header->status != ArtifactRecordStatus::UpToDate || header->targetPlatform.empty())
        return std::nullopt;

    ArtifactManifest manifest;
    manifest.sourceAssetId = header->sourceAssetId;
    manifest.sourcePath = header->sourcePath;
    manifest.importerId = header->importerId;
    manifest.importerVersion = header->importerVersion;
    manifest.targetPlatform = header->targetPlatform;
    manifest.primarySubAssetKey = header->primarySubAssetKey;
    manifest.removedSubAssets = header->removedSubAssets;
    manifest.objectIdentities = header->objectIdentities;
    for (size_t i = 0; i < header->dependencyCount; ++i)
    {
        auto dependency = DecodeDependency(rows[i + 2u]);
        if (!dependency)
            return std::nullopt;
        manifest.dependencies.push_back(std::move(*dependency));
    }

    std::unordered_map<std::string, size_t> keys;
    for (size_t i = rows.size() - *count; i < rows.size(); ++i)
    {
        auto record = DecodeRecord(rows[i]);
        if (!record || record->sourceAssetId != manifest.sourceAssetId || !record->artifactSourceAssetId.IsValid() || record->status != header->status || record->targetPlatform != manifest.targetPlatform || record->sourcePath != manifest.sourcePath || record->primarySubAssetKey != manifest.primarySubAssetKey || record->importerId != manifest.importerId || record->importerVersion != manifest.importerVersion || record->dependencyCount != header->dependencyCount || !IsContentStorageArtifactPath(record->artifactPath) || record->subAssetKey.empty() || !keys.try_emplace(record->subAssetKey, i).second)
            return std::nullopt;
        manifest.subAssets.push_back({record->artifactSourceAssetId, std::move(record->subAssetKey), record->artifactType, std::move(record->loaderId), std::move(record->targetPlatform), std::move(record->artifactPath), std::move(record->contentHash), std::move(record->displayName), std::move(record->codecId), std::move(record->artifactDependencies)});
    }
    if (!manifest.FindPrimaryArtifact())
        return std::nullopt;
    return manifest;
}

std::filesystem::path ArtifactDatabasePathForProject(const std::filesystem::path& projectRoot)
{
    return projectRoot / "Library" / "ArtifactDB";
}

std::mutex& ArtifactDatabasePathMutex(const std::filesystem::path& databasePath)
{
    static std::mutex registryMutex;
    static std::unordered_map<std::string, std::unique_ptr<std::mutex>> mutexByPath;

    std::lock_guard registryLock(registryMutex);
    auto& mutex = mutexByPath[databasePath.lexically_normal().generic_string()];
    if (!mutex)
        mutex = std::make_unique<std::mutex>();
    return *mutex;
}

std::string ArtifactDatabaseDataFileStamp(const std::filesystem::path& databasePath)
{
    const auto dataFilePath = databasePath / "data.mdb";
#if defined(_WIN32)
    const HANDLE handle = CreateFileW(
        dataFilePath.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};

    FILE_BASIC_INFO basicInfo {};
    if (!GetFileInformationByHandleEx(handle, FileBasicInfo, &basicInfo, sizeof(basicInfo)))
    {
        CloseHandle(handle);
        return {};
    }

    LARGE_INTEGER fileSize {};
    if (!GetFileSizeEx(handle, &fileSize))
    {
        CloseHandle(handle);
        return {};
    }

    FILE_ID_INFO fileId {};
    if (!GetFileInformationByHandleEx(handle, FileIdInfo, &fileId, sizeof(fileId)))
    {
        CloseHandle(handle);
        return std::to_string(fileSize.QuadPart) + ":" +
            std::to_string(basicInfo.LastWriteTime.QuadPart) + ":" +
            std::to_string(basicInfo.ChangeTime.QuadPart);
    }

    CloseHandle(handle);
    std::ostringstream stamp;
    stamp << "win:"
        << fileId.VolumeSerialNumber << ':';
    for (const auto byte : fileId.FileId.Identifier)
        stamp << static_cast<unsigned int>(byte) << '.';
    stamp << ':' << fileSize.QuadPart
        << ':' << basicInfo.LastWriteTime.QuadPart
        << ':' << basicInfo.ChangeTime.QuadPart;
    return stamp.str();
#else
    struct stat fileStat {};
    if (stat(dataFilePath.string().c_str(), &fileStat) != 0)
        return {};

#if defined(__APPLE__)
    const auto writeSeconds = static_cast<int64_t>(fileStat.st_mtimespec.tv_sec);
    const auto writeNanoseconds = static_cast<int64_t>(fileStat.st_mtimespec.tv_nsec);
    const auto changeSeconds = static_cast<int64_t>(fileStat.st_ctimespec.tv_sec);
    const auto changeNanoseconds = static_cast<int64_t>(fileStat.st_ctimespec.tv_nsec);
#else
    const auto writeSeconds = static_cast<int64_t>(fileStat.st_mtim.tv_sec);
    const auto writeNanoseconds = static_cast<int64_t>(fileStat.st_mtim.tv_nsec);
    const auto changeSeconds = static_cast<int64_t>(fileStat.st_ctim.tv_sec);
    const auto changeNanoseconds = static_cast<int64_t>(fileStat.st_ctim.tv_nsec);
#endif

    std::ostringstream stamp;
    stamp << "posix:"
        << static_cast<uint64_t>(fileStat.st_dev)
        << ':' << static_cast<uint64_t>(fileStat.st_ino)
        << ':' << static_cast<int64_t>(fileStat.st_size)
        << ':' << writeSeconds
        << ':' << writeNanoseconds
        << ':' << changeSeconds
        << ':' << changeNanoseconds;
    return stamp.str();
#endif
}

std::optional<ArtifactManifest> ReadProjectArtifactManifest(
    const std::filesystem::path& projectRoot, AssetId sourceAssetId, const std::string& targetPlatform)
{
    if (!sourceAssetId.IsValid())
        return std::nullopt;

    const auto databasePath = ArtifactDatabasePathForProject(projectRoot);
    std::lock_guard databaseLock(ArtifactDatabasePathMutex(databasePath));

    // LMDB updates data.mdb through a memory mapping, so its mtime/ctime can
    // remain unchanged after a successful write. A timestamp-keyed process
    // cache can therefore return stale artifact hashes immediately after an
    // import or reimport. Load the authoritative snapshot for each query while
    // holding the project database mutex.
    return ReadArtifactDatabaseManifest(databasePath, sourceAssetId, targetPlatform);
}

std::optional<ArtifactManifest> ReadArtifactDatabaseManifest(const std::filesystem::path& path,
    AssetId source,const std::string& target,std::string* outputError)
{
    std::string error;LmdbEnv environment;LmdbTxn transaction;ArtifactManifest result;
    const auto fail=[&]()->std::optional<ArtifactManifest>{if(outputError)*outputError=error;return {};};
    if(!OpenEnvironment(path,true,environment,&error))return fail();
    const int code=mdb_txn_begin(environment.env,nullptr,MDB_RDONLY,&transaction.txn);
    if(code!=MDB_SUCCESS){error=LmdbErrorMessage("mdb_txn_begin",code);return fail();}
    MDB_dbi meta=0,manifests=0,records=0,dependencies=0;
    if(!OpenSourceTables(transaction.txn,meta,manifests,records,dependencies,false,error) ||
        !ReadSourceManifest(transaction.txn,manifests,records,dependencies,source,target,result,nullptr,error))return fail();
    return result;
}

namespace
{
bool ErasePreviousSourceRows(
    MDB_txn* transaction,
    MDB_dbi manifests,
    MDB_dbi records,
    MDB_dbi dependencies,
    AssetId source,
    const std::string& target,
    const ArtifactManifest* expected,
    std::string& error)
{
    const auto base = MakeStorageKey(source, {}, target);
    if (!GetString(transaction, manifests, base))
    {
        if (!expected)
            return true;
        error = "Artifact source was removed before incremental commit";
        return false;
    }

    ArtifactManifest previous;
    std::vector<std::string> oldKeys;
    if (!ReadSourceManifest(transaction, manifests, records, dependencies, source, target, previous, &oldKeys, error))
        return false;
    if (expected && !SameManifest(previous, *expected))
    {
        error = "Artifact source changed before incremental commit";
        return false;
    }

    const auto erase = [&](MDB_dbi table, const std::string& key)
    {
        auto stored = ToMdbVal(key);
        const int code = mdb_del(transaction, table, &stored, nullptr);
        if (code == MDB_SUCCESS)
            return true;
        error = LmdbErrorMessage("mdb_del", code);
        return false;
    };
    for (const auto& key : oldKeys)
    {
        if (!erase(records, key))
            return false;
    }
    for (size_t index = 0; index < previous.dependencies.size(); ++index)
    {
        if (!erase(dependencies, DependencyStorageKey(base, index)))
            return false;
    }
    return true;
}
} // namespace

bool WriteArtifactDatabaseManifest(const std::filesystem::path& path,const ArtifactManifest& manifest,
    const std::string& sourcePath,ArtifactRecordStatus status,const ArtifactManifest* expected,std::string* outputError,
    const std::function<bool(std::string&)>& validate)
{
    std::string error;const auto fail=[&](std::string message){if(outputError)*outputError=std::move(message);return false;};
    if(!manifest.sourceAssetId.IsValid() || manifest.targetPlatform.find('\n')!=std::string::npos)return fail("Artifact source identity is invalid");
#if defined(NLS_ENABLE_TEST_HOOKS)
    ++ArtifactDatabaseSaveAttemptCountForTestingStorage();
    if(ArtifactDatabaseFailNextSaveForTestingStorage())
    {ArtifactDatabaseFailNextSaveForTestingStorage()=false;return fail("Injected ArtifactDB save failure for testing.");}
    if(ArtifactDatabaseFailSaveAttemptForTestingStorage()!=0 && ArtifactDatabaseSaveAttemptCountForTestingStorage()==ArtifactDatabaseFailSaveAttemptForTestingStorage())
    {ArtifactDatabaseFailSaveAttemptForTestingStorage()=0;return fail("Injected ArtifactDB save failure for testing.");}
#endif
    ImportedAssetDB delta;
    delta.UpsertManifest(manifest, sourcePath, status);
    // A failed stat means first run, so the default map size stands; a large existing file still
    // grows the map because the estimate is clamped with max.
    const NLS::Core::QueryResult<uint64_t> existingBytesResult=
        NLS::Core::FilesystemQuery::FileSize(path/"data.mdb");
    size_t estimate=kDefaultLmdbMapSize;
    if(existingBytesResult.Ok())
        estimate=(std::max)(estimate,static_cast<size_t>(existingBytesResult.value)+kLmdbMapGrowthPadding);
    for(const auto& record:delta.GetRecords())estimate+=EncodeRecord(record).size()*3+kLmdbRecordOverheadEstimate;
    LmdbEnv environment;if(!OpenEnvironment(path,false,environment,&error,estimate))return fail(error);
    LmdbTxn transaction;int code=mdb_txn_begin(environment.env,nullptr,0,&transaction.txn);
    if(code!=MDB_SUCCESS)return fail(LmdbErrorMessage("mdb_txn_begin",code));
    MDB_dbi meta=0,manifests=0,records=0,dependencies=0;
    if(!OpenSourceTables(transaction.txn,meta,manifests,records,dependencies,true,error))return fail(error);
    const auto base = MakeStorageKey(manifest.sourceAssetId, {}, manifest.targetPlatform);
    if (!ErasePreviousSourceRows(transaction.txn, manifests, records, dependencies, manifest.sourceAssetId, manifest.targetPlatform, expected, error))
        return fail(error);
    ImportedAssetDB::ManifestHeader header{manifest.sourceAssetId, sourcePath, manifest.importerId, manifest.importerVersion, manifest.targetPlatform, manifest.primarySubAssetKey, manifest.removedSubAssets, manifest.objectIdentities, manifest.dependencies.size(), status};
    auto databaseIdentity = GetString(transaction.txn, meta, kArtifactDatabaseIdentityKey);
    if (!databaseIdentity) databaseIdentity = Guid::New().ToString();
    if(!PutString(transaction.txn,meta,"schema",kArtifactDatabaseSchema) || !PutString(transaction.txn,meta,"version",kArtifactDatabaseVersion) ||
        !PutString(transaction.txn,meta,kArtifactDatabaseIdentityKey,*databaseIdentity) ||
        !PutString(transaction.txn,manifests,base,EncodeManifestHeader(header)) ||
        !PutString(transaction.txn,dependencies,DependencyCountKey(base),std::to_string(manifest.dependencies.size())))return fail("Artifact manifest header write failed");
    for(const auto& record:delta.GetRecords())
        if(!PutString(transaction.txn,records,RecordStorageKey(record),EncodeRecord(record)))return fail("Artifact source record write failed");
    for(size_t i=0;i<manifest.dependencies.size();++i)
        if(!PutString(transaction.txn,dependencies,DependencyStorageKey(base,i),EncodeDependency(manifest.dependencies[i])))return fail("Artifact dependency write failed");
#if defined(NLS_ENABLE_TEST_HOOKS)
    if (validate)
    {
        auto callback = std::exchange(ArtifactDatabaseBeforeCommitForTestingStorage(), {});
        if (callback)
            callback();
    }
#endif
    if (validate)
    {
        std::string validationError;
        try
        {
            if (!validate(validationError))
                return fail(validationError.empty() ? "Artifact inputs changed before commit." : std::move(validationError));
        }
        catch (const std::exception& exception)
        {
            return fail(std::string("Artifact input validation failed: ") + exception.what());
        }
    }
    code=mdb_txn_commit(transaction.txn);transaction.txn=nullptr;transaction.committed=true;
    if(code!=MDB_SUCCESS)return fail(LmdbErrorMessage("mdb_txn_commit",code));
    NotifyArtifactDatabaseCommit(path);
    return true;
}

bool ImportedAssetDB::Save(const std::filesystem::path& path) const
{
    return SaveImpl(path, false, {});
}

bool ImportedAssetDB::SaveIfUnchanged(
    const std::filesystem::path& path, const std::function<bool(std::string&)>& validate) const
{
    return SaveImpl(path, true, validate);
}

bool ImportedAssetDB::SaveUpsertsIfUnchanged(
    const std::filesystem::path& path, const std::function<bool(std::string&)>& validate) const
{
    ImportedAssetDB changes;
    for (const auto& [key, header] : m_manifestHeadersBySourceTarget)
    {
        if (!header.pendingUpsert)
            continue;
        changes.m_manifestHeadersBySourceTarget.emplace(key, header);
        changes.m_dependenciesBySourceTarget.emplace(key, m_dependenciesBySourceTarget.at(key));
        for (const auto* record : FindBySource(header.sourceAssetId))
        {
            if (record->targetPlatform == header.targetPlatform)
                changes.AddRecord(*record);
        }
    }
    return SaveImpl(path, true, validate, &changes);
}

bool ImportedAssetDB::SaveSourcesIfUnchanged(
    const std::filesystem::path& path,
    const std::vector<ArtifactManifest>& manifests,
    const std::function<bool(std::string&)>& validate) const
{
    ClearLastError();
    m_lastSaveStatus = ArtifactDatabaseSaveStatus::ValidationFailed;
    if (manifests.empty())
        return Fail("No pending artifact manifests were selected.");

    ImportedAssetDB changes;
    for (const auto& manifest : manifests)
    {
        const auto key = MakeStorageKey(manifest.sourceAssetId, {}, manifest.targetPlatform);
        const auto found = m_manifestHeadersBySourceTarget.find(key);
        if (found == m_manifestHeadersBySourceTarget.end())
            return Fail("A selected artifact manifest has no staged source header.");
        changes.UpsertManifest(manifest, found->second.sourcePath, found->second.status);
    }
    return SaveImpl(path, true, validate, &changes);
}

bool ImportedAssetDB::IsSnapshotCurrent(const std::filesystem::path& path) const
{
    if (m_snapshotPath.empty())
    {
        std::error_code error;
        // The `!error` term matters: a snapshot must not be treated as fresh when the check itself
        // could not be determined, so "absent" and "unknown" stay distinct here.
        const NLS::Core::StatusResult dataFile =
            NLS::Core::FilesystemQuery::Exists(path / "data.mdb");
        return m_snapshotRevision == 0u && dataFile.Ok() && !dataFile.value;
    }
    if (m_snapshotPath != ArtifactCommitObserverKey(path))
        return false;
    LmdbEnv environment;
    if (!OpenEnvironment(path, true, environment, nullptr))
        return false;
    LmdbTxn transaction;
    if (mdb_txn_begin(environment.env, nullptr, MDB_RDONLY, &transaction.txn) != MDB_SUCCESS)
        return false;
    if (m_snapshotRevision == 0u && m_snapshotIdentity.empty() && mdb_txn_id(transaction.txn) == 0u)
        return true;
    MDB_dbi metaDatabase = 0u;
    if (mdb_dbi_open(transaction.txn, kMetaDatabaseName, 0u, &metaDatabase) != MDB_SUCCESS)
        return false;
    return static_cast<uint64_t>(mdb_txn_id(transaction.txn)) == m_snapshotRevision &&
        GetString(transaction.txn, metaDatabase, kArtifactDatabaseIdentityKey).value_or(std::string {}) == m_snapshotIdentity;
}

bool ImportedAssetDB::SaveImpl(
    const std::filesystem::path& path,
    const bool requireUnchanged,
    const std::function<bool(std::string&)>& validate,
    const ImportedAssetDB* changes) const
{
    ClearLastError();
    m_lastSaveStatus = ArtifactDatabaseSaveStatus::StorageError;
#if defined(NLS_ENABLE_TEST_HOOKS)
    ++ArtifactDatabaseSaveAttemptCountForTestingStorage();
    if (ArtifactDatabaseFailNextSaveForTestingStorage())
    {
        ArtifactDatabaseFailNextSaveForTestingStorage() = false;
        return Fail("Injected ArtifactDB save failure for testing.");
    }
    if (ArtifactDatabaseFailSaveAttemptForTestingStorage() != 0u &&
        ArtifactDatabaseSaveAttemptCountForTestingStorage() == ArtifactDatabaseFailSaveAttemptForTestingStorage())
    {
        ArtifactDatabaseFailSaveAttemptForTestingStorage() = 0u;
        return Fail("Injected ArtifactDB save failure for testing.");
    }
#endif
    LmdbEnv environment;
    std::string errorMessage;
    const auto& rows = changes ? *changes : *this;
    auto estimate = EstimateSaveMapSize(rows.m_records, rows.m_manifestHeadersBySourceTarget, rows.m_dependenciesBySourceTarget);
    if (changes)
    {
        const auto bytes = FilesystemQuery::FileSize(path / "data.mdb");
        if (bytes.Ok())
            estimate += static_cast<size_t>(bytes.value);
    }
    if (!OpenEnvironment(path, false, environment, &errorMessage, estimate))
        return Fail(errorMessage);

    int result = MDB_SUCCESS;
    LmdbTxn transaction;
    result = mdb_txn_begin(environment.env, nullptr, 0u, &transaction.txn);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_txn_begin", result);

    const auto transactionRevision = static_cast<uint64_t>(mdb_txn_id(transaction.txn));
    const auto databasePath = ArtifactCommitObserverKey(path);
    if (requireUnchanged &&
        ((!m_snapshotPath.empty() && m_snapshotPath != databasePath) ||
         transactionRevision == 0u || transactionRevision - 1u != m_snapshotRevision))
    {
        m_lastSaveStatus = ArtifactDatabaseSaveStatus::Conflict;
        return Fail("ArtifactDB changed since its snapshot was read; retry the operation.");
    }

    MDB_dbi metaDatabase = 0u;
    MDB_dbi manifestDatabase = 0u;
    MDB_dbi recordsDatabase = 0u;
    MDB_dbi dependenciesDatabase = 0u;
    result = mdb_dbi_open(transaction.txn, kMetaDatabaseName, MDB_CREATE, &metaDatabase);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_dbi_open(meta)", result);
    result = mdb_dbi_open(transaction.txn, kManifestDatabaseName, MDB_CREATE, &manifestDatabase);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_dbi_open(manifest)", result);
    result = mdb_dbi_open(transaction.txn, kRecordsDatabaseName, MDB_CREATE, &recordsDatabase);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_dbi_open(records)", result);
    result = mdb_dbi_open(transaction.txn, kDependenciesDatabaseName, MDB_CREATE, &dependenciesDatabase);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_dbi_open(dependencies)", result);

    const auto persistedIdentity = GetString(transaction.txn, metaDatabase, kArtifactDatabaseIdentityKey);
    if (requireUnchanged && persistedIdentity.value_or(std::string {}) != m_snapshotIdentity)
    {
        m_lastSaveStatus = ArtifactDatabaseSaveStatus::Conflict;
        return Fail("ArtifactDB identity changed since its snapshot was read; retry the operation.");
    }
    const auto databaseIdentity = persistedIdentity ? *persistedIdentity : Guid::New().ToString();

    if (changes)
    {
        for (const auto& [key, header] : rows.m_manifestHeadersBySourceTarget)
        {
            if (!ErasePreviousSourceRows(transaction.txn, manifestDatabase, recordsDatabase, dependenciesDatabase, header.sourceAssetId, header.targetPlatform, nullptr, errorMessage))
                return Fail(errorMessage);
        }
    }
    else
    {
        for (const auto table : {metaDatabase, manifestDatabase, recordsDatabase, dependenciesDatabase})
        {
            result = mdb_drop(transaction.txn, table, 0);
            if (result != MDB_SUCCESS)
                return FailLmdb("mdb_drop", result);
        }
    }

    if (!PutString(transaction.txn, metaDatabase, "schema", kArtifactDatabaseSchema) ||
        !PutString(transaction.txn, metaDatabase, "version", kArtifactDatabaseVersion) ||
        !PutString(transaction.txn, metaDatabase, kArtifactDatabaseIdentityKey, databaseIdentity))
    {
        return Fail("Failed to write artifact database metadata.");
    }

    for (const auto& [key, header] : rows.m_manifestHeadersBySourceTarget)
    {
        if (!PutString(transaction.txn, manifestDatabase, key, EncodeManifestHeader(header)))
            return Fail("Failed to write artifact manifest header.");
    }

    for (const auto& record : rows.m_records)
    {
        if (!PutString(transaction.txn, recordsDatabase, RecordStorageKey(record), EncodeRecord(record)))
            return Fail("Failed to write artifact database record.");
    }

    for (const auto& [key, dependencies] : rows.m_dependenciesBySourceTarget)
    {
        if (!PutString(transaction.txn, dependenciesDatabase, DependencyCountKey(key), std::to_string(dependencies.size())))
            return Fail("Failed to write artifact dependency count.");

        for (size_t index = 0u; index < dependencies.size(); ++index)
        {
            if (!PutString(transaction.txn, dependenciesDatabase, DependencyStorageKey(key, index), EncodeDependency(dependencies[index])))
                return Fail("Failed to write artifact dependency record.");
        }
    }

#if defined(NLS_ENABLE_TEST_HOOKS)
    if (requireUnchanged)
    {
        auto callback = std::exchange(ArtifactDatabaseBeforeCommitForTestingStorage(), {});
        if (callback)
            callback();
    }
#endif
    if (validate)
    {
        std::string validationError;
        try
        {
            if (!validate(validationError))
            {
                m_lastSaveStatus = ArtifactDatabaseSaveStatus::ValidationFailed;
                return Fail(validationError.empty() ? "Artifact inputs changed before commit." : std::move(validationError));
            }
        }
        catch (const std::exception& exception)
        {
            m_lastSaveStatus = ArtifactDatabaseSaveStatus::ValidationFailed;
            return Fail(std::string("Artifact input validation failed: ") + exception.what());
        }
    }

    auto* commitTransaction = transaction.txn;
    transaction.txn = nullptr; // LMDB consumes the handle even when commit fails.
    result = mdb_txn_commit(commitTransaction);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_txn_commit", result);
    transaction.committed = true;
    m_snapshotRevision = transactionRevision;
    m_snapshotPath = databasePath;
    m_snapshotIdentity = databaseIdentity;
    for (const auto& [key, header] : rows.m_manifestHeadersBySourceTarget)
    {
        const auto& committed = changes ? m_manifestHeadersBySourceTarget.at(key) : header;
        committed.pendingUpsert = false;
    }
    m_lastSaveStatus = ArtifactDatabaseSaveStatus::Succeeded;
    if (changes)
    {
        // Only rows selected by the committed transaction may become visible to other readers.
        std::lock_guard lock(DecodedDatabaseMutex());
        const auto previous = DecodedDatabases().find(databasePath);
        if (previous != DecodedDatabases().end() && previous->second.data.m_snapshotRevision + 1u == transactionRevision && previous->second.data.m_snapshotIdentity == persistedIdentity.value_or(std::string{}))
        {
            try
            {
                auto& snapshot = previous->second.data;
                for (const auto& [key, header] : rows.m_manifestHeadersBySourceTarget)
                {
                    snapshot.RemoveSourceTargetAndUpdateIndex(header.sourceAssetId, header.targetPlatform);
                    auto& saved = snapshot.m_manifestHeadersBySourceTarget[key];
                    saved = header;
                    saved.pendingUpsert = false;
                    snapshot.m_dependenciesBySourceTarget[key] = rows.m_dependenciesBySourceTarget.at(key);
                }
                for (const auto& record : rows.m_records)
                    snapshot.AddRecord(record);
                snapshot.m_snapshotRevision = transactionRevision;
                snapshot.m_snapshotIdentity = databaseIdentity;
                previous->second.stamp = ArtifactDatabaseDataFileStamp(path);
            }
            catch (...)
            {
                // The disk commit already succeeded. Force a fresh decode after any cache failure.
                DecodedDatabases().erase(previous);
            }
        }
    }
    NotifyArtifactDatabaseCommit(path);
    return true;
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void ResetArtifactDatabaseSaveAttemptCountForTesting()
{
    ArtifactDatabaseSaveAttemptCountForTestingStorage() = 0u;
    ArtifactDatabaseFailSaveAttemptForTestingStorage() = 0u;
}

size_t GetArtifactDatabaseSaveAttemptCountForTesting()
{
    return ArtifactDatabaseSaveAttemptCountForTestingStorage();
}

void SetArtifactDatabaseFailNextSaveForTesting(const bool fail)
{
    ArtifactDatabaseFailNextSaveForTestingStorage() = fail;
}

void SetArtifactDatabaseFailSaveAttemptForTesting(const size_t attempt)
{
    ArtifactDatabaseFailSaveAttemptForTestingStorage() = attempt;
}

void SetArtifactDatabaseBeforeCommitForTesting(std::function<void()> callback)
{
    ArtifactDatabaseBeforeCommitForTestingStorage() = std::move(callback);
}
#endif

bool ImportedAssetDB::Load(const std::filesystem::path& path)
{
    Clear();
    const auto lmdbLoadBegin = std::chrono::steady_clock::now();

    ImportedAssetDB loaded;

    LmdbEnv environment;
    std::string errorMessage;
    if (!OpenEnvironment(path, true, environment, &errorMessage))
        return Fail(errorMessage);

    int result = MDB_SUCCESS;
    LmdbTxn transaction;
    result = mdb_txn_begin(environment.env, nullptr, MDB_RDONLY, &transaction.txn);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_txn_begin", result);

    // A failed first commit can leave an initialized LMDB environment with no
    // committed tables. Treat transaction zero as an empty snapshot so retry
    // does not mistake it for a corrupt previously published database.
    if (mdb_txn_id(transaction.txn) == 0u)
    {
        m_snapshotRevision = 0u;
        m_snapshotPath = ArtifactCommitObserverKey(path);
        m_snapshotIdentity.clear();
        mdb_txn_abort(transaction.txn);
        transaction.txn = nullptr;
        ClearLastError();
        return true;
    }

    MDB_dbi metaDatabase = 0u;
    MDB_dbi manifestDatabase = 0u;
    MDB_dbi recordsDatabase = 0u;
    MDB_dbi dependenciesDatabase = 0u;
    result = mdb_dbi_open(transaction.txn, kMetaDatabaseName, 0u, &metaDatabase);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_dbi_open(meta)", result);
    result = mdb_dbi_open(transaction.txn, kManifestDatabaseName, 0u, &manifestDatabase);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_dbi_open(manifest)", result);
    result = mdb_dbi_open(transaction.txn, kRecordsDatabaseName, 0u, &recordsDatabase);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_dbi_open(records)", result);
    result = mdb_dbi_open(transaction.txn, kDependenciesDatabaseName, 0u, &dependenciesDatabase);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_dbi_open(dependencies)", result);

    if (GetString(transaction.txn, metaDatabase, "schema").value_or(std::string {}) != kArtifactDatabaseSchema ||
        !IsSupportedArtifactDatabaseVersion(GetString(transaction.txn, metaDatabase, "version").value_or(std::string {})))
    {
        return Fail("Artifact database schema or version does not match the supported LMDB format.");
    }
    const auto databaseIdentity = GetString(transaction.txn, metaDatabase, kArtifactDatabaseIdentityKey).value_or(std::string {});
    const auto databasePath = ArtifactCommitObserverKey(path);
    const auto revision = static_cast<uint64_t>(mdb_txn_id(transaction.txn));
    const auto stamp = ArtifactDatabaseDataFileStamp(path);
    if (!stamp.empty())
    {
        std::lock_guard lock(DecodedDatabaseMutex());
        const auto cached = DecodedDatabases().find(databasePath);
        if (cached != DecodedDatabases().end() && cached->second.stamp == stamp && cached->second.data.m_snapshotRevision == revision && cached->second.data.m_snapshotIdentity == databaseIdentity)
        {
            *this = cached->second.data;
            return true;
        }
    }

    MDB_cursor* manifestCursor = nullptr;
    result = mdb_cursor_open(transaction.txn, manifestDatabase, &manifestCursor);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_cursor_open(manifest)", result);

    struct PendingHeaderValue
    {
        std::string storageKey;
        std::string value;
    };
    MDB_val key {};
    MDB_val value {};
    int cursorResult = MDB_SUCCESS;
    std::vector<PendingHeaderValue> pendingHeaderValues;
    cursorResult = mdb_cursor_get(manifestCursor, &key, &value, MDB_FIRST);
    for (;
        cursorResult == MDB_SUCCESS;
        cursorResult = mdb_cursor_get(manifestCursor, &key, &value, MDB_NEXT))
    {
        pendingHeaderValues.push_back({FromMdbVal(key), FromMdbVal(value)});
    }
    mdb_cursor_close(manifestCursor);
    if (cursorResult != MDB_NOTFOUND)
        return FailLmdb("mdb_cursor_get(manifest)", cursorResult);

    std::vector<std::optional<ImportedAssetDB::ManifestHeader>> decodedHeaders(pendingHeaderValues.size());
    {
        const auto decodeRange = [&](const size_t begin, const size_t end)
        {
            for (size_t index = begin; index < end; ++index)
                decodedHeaders[index] = DecodeManifestHeader(pendingHeaderValues[index].value);
        };
        constexpr size_t kParallelDecodeThreshold = 64u;
        if (pendingHeaderValues.size() < kParallelDecodeThreshold)
        {
            decodeRange(0u, pendingHeaderValues.size());
        }
        else
        {
            const size_t workerCount = std::min<size_t>(
                8u,
                std::max<size_t>(1u, std::thread::hardware_concurrency() / 2u));
            const size_t chunkSize = (pendingHeaderValues.size() + workerCount - 1u) / workerCount;
            std::vector<std::future<void>> pending;
            pending.reserve(workerCount);
            for (size_t begin = 0u; begin < pendingHeaderValues.size(); begin += chunkSize)
            {
                const size_t end = std::min(begin + chunkSize, pendingHeaderValues.size());
                pending.push_back(std::async(std::launch::async, decodeRange, begin, end));
            }
            for (auto& task : pending)
                task.get();
        }
    }
    for (size_t index = 0u; index < pendingHeaderValues.size(); ++index)
    {
        auto& header = decodedHeaders[index];
        if (!header.has_value())
        {
            return Fail("Artifact manifest header payload could not be decoded.");
        }
        const std::string& storageKey = pendingHeaderValues[index].storageKey;
        const size_t firstSeparator = storageKey.find('\n');
        const size_t secondSeparator = firstSeparator == std::string::npos
            ? std::string::npos
            : storageKey.find('\n', firstSeparator + 1u);
        const bool storageKeyMatches = secondSeparator != std::string::npos &&
            NLS::Guid::TryParse(std::string_view(storageKey).substr(0u, firstSeparator)) == header->sourceAssetId.GetGuid() &&
            secondSeparator == firstSeparator + 1u &&
            std::string_view(storageKey).substr(secondSeparator + 1u) == header->targetPlatform;
        if (!storageKeyMatches)
        {
            return Fail("Artifact manifest header key does not match its encoded identity.");
        }
        loaded.m_manifestHeadersBySourceTarget.emplace(storageKey, std::move(*header));
    }

    const auto lmdbHeadersDoneAt = std::chrono::steady_clock::now();
    MDB_cursor* recordsCursor = nullptr;
    result = mdb_cursor_open(transaction.txn, recordsDatabase, &recordsCursor);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_cursor_open(records)", result);

    struct PendingRecordValue
    {
        std::string storageKey;
        std::string value;
    };
    std::vector<PendingRecordValue> pendingRecordValues;
    cursorResult = mdb_cursor_get(recordsCursor, &key, &value, MDB_FIRST);
    for (;
        cursorResult == MDB_SUCCESS;
        cursorResult = mdb_cursor_get(recordsCursor, &key, &value, MDB_NEXT))
    {
        pendingRecordValues.push_back({FromMdbVal(key), FromMdbVal(value)});
    }
    mdb_cursor_close(recordsCursor);
    if (cursorResult != MDB_NOTFOUND)
        return FailLmdb("mdb_cursor_get(records)", cursorResult);

    const auto lmdbRecordsCollectedAt = std::chrono::steady_clock::now();
    // Record payloads are independent tab-encoded lines; decode them in
    // parallel chunks, then validate and append serially in cursor order.
    std::vector<std::optional<ArtifactDatabaseRecord>> decodedRecords(pendingRecordValues.size());
    {
        const auto decodeRange = [&](const size_t begin, const size_t end)
        {
            for (size_t index = begin; index < end; ++index)
                decodedRecords[index] = DecodeRecord(pendingRecordValues[index].value);
        };
        constexpr size_t kParallelDecodeThreshold = 256u;
        if (pendingRecordValues.size() < kParallelDecodeThreshold)
        {
            decodeRange(0u, pendingRecordValues.size());
        }
        else
        {
            const size_t workerCount = std::min<size_t>(
                8u,
                std::max<size_t>(1u, std::thread::hardware_concurrency() / 2u));
            const size_t chunkSize = (pendingRecordValues.size() + workerCount - 1u) / workerCount;
            std::vector<std::future<void>> pending;
            pending.reserve(workerCount);
            for (size_t begin = 0u; begin < pendingRecordValues.size(); begin += chunkSize)
            {
                const size_t end = std::min(begin + chunkSize, pendingRecordValues.size());
                pending.push_back(std::async(std::launch::async, decodeRange, begin, end));
            }
            for (auto& task : pending)
                task.get();
        }
    }
    loaded.m_records.reserve(pendingRecordValues.size());
    for (size_t index = 0u; index < pendingRecordValues.size(); ++index)
    {
        auto& record = decodedRecords[index];
        if (!record.has_value())
        {
            return Fail("Artifact database record payload could not be decoded.");
        }
        const std::string& storageKey = pendingRecordValues[index].storageKey;
        const size_t firstSeparator = storageKey.find('\n');
        const size_t secondSeparator = firstSeparator == std::string::npos
            ? std::string::npos
            : storageKey.find('\n', firstSeparator + 1u);
        const bool storageKeyMatches = secondSeparator != std::string::npos &&
            NLS::Guid::TryParse(std::string_view(storageKey).substr(0u, firstSeparator)) == record->sourceAssetId.GetGuid() &&
            std::string_view(storageKey).substr(firstSeparator + 1u, secondSeparator - firstSeparator - 1u) == record->subAssetKey &&
            std::string_view(storageKey).substr(secondSeparator + 1u) == record->targetPlatform;
        if (!storageKeyMatches)
        {
            return Fail("Artifact database record storage key does not match its encoded record identity.");
        }
        if (!IsContentStorageArtifactPath(record->artifactPath))
        {
            return Fail("Artifact database record artifact path must use content-addressed storage.");
        }
        loaded.m_records.push_back(std::move(*record));
    }

    const auto lmdbRecordsValidatedAt = std::chrono::steady_clock::now();
    MDB_cursor* dependenciesCursor = nullptr;
    result = mdb_cursor_open(transaction.txn, dependenciesDatabase, &dependenciesCursor);
    if (result != MDB_SUCCESS)
        return FailLmdb("mdb_cursor_open(dependencies)", result);

    struct PendingDependency
    {
        size_t index = 0u;
        AssetDependencyRecord record;
    };

    struct PendingDependencyValue
    {
        std::string baseKey;
        size_t index = 0u;
        std::string value;
    };
    std::vector<PendingDependencyValue> pendingDependencyValues;

    std::unordered_map<std::string, size_t> dependencyCounts;
    std::unordered_map<std::string, std::vector<PendingDependency>> pendingDependencies;

    cursorResult = mdb_cursor_get(dependenciesCursor, &key, &value, MDB_FIRST);
    for (;
        cursorResult == MDB_SUCCESS;
        cursorResult = mdb_cursor_get(dependenciesCursor, &key, &value, MDB_NEXT))
    {
        const auto dependencyKey = FromMdbVal(key);
        if (IsDependencyCountKey(dependencyKey))
        {
            auto count = TryParseSizeStrict(FromMdbVal(value));
            if (!count.has_value())
            {
                mdb_cursor_close(dependenciesCursor);
                return Fail("Artifact dependency count could not be decoded.");
            }

            dependencyCounts.emplace(std::string(DependencyCountBaseKey(dependencyKey)), *count);
            continue;
        }

        const auto split = dependencyKey.rfind('\n');
        if (split == std::string::npos || split + 1u >= dependencyKey.size())
        {
            mdb_cursor_close(dependenciesCursor);
            return Fail("Artifact dependency key is malformed.");
        }

        auto dependencyIndex = TryParseSizeStrict(dependencyKey.substr(split + 1u));
        if (!dependencyIndex.has_value())
        {
            mdb_cursor_close(dependenciesCursor);
            return Fail("Artifact dependency index could not be decoded.");
        }

        pendingDependencyValues.push_back({dependencyKey.substr(0u, split), *dependencyIndex, FromMdbVal(value)});

    }
    mdb_cursor_close(dependenciesCursor);
    if (cursorResult != MDB_NOTFOUND)
        return FailLmdb("mdb_cursor_get(dependencies)", cursorResult);
    {
        std::vector<std::optional<AssetDependencyRecord>> decodedDependencies(pendingDependencyValues.size());
        const auto decodeRange = [&](const size_t begin, const size_t end)
        {
            for (size_t index = begin; index < end; ++index)
                decodedDependencies[index] = DecodeDependency(pendingDependencyValues[index].value);
        };
        constexpr size_t kParallelDecodeThreshold = 256u;
        if (pendingDependencyValues.size() < kParallelDecodeThreshold)
        {
            decodeRange(0u, pendingDependencyValues.size());
        }
        else
        {
            const size_t workerCount = std::min<size_t>(
                8u,
                std::max<size_t>(1u, std::thread::hardware_concurrency() / 2u));
            const size_t chunkSize = (pendingDependencyValues.size() + workerCount - 1u) / workerCount;
            std::vector<std::future<void>> pending;
            pending.reserve(workerCount);
            for (size_t begin = 0u; begin < pendingDependencyValues.size(); begin += chunkSize)
            {
                const size_t end = std::min(begin + chunkSize, pendingDependencyValues.size());
                pending.push_back(std::async(std::launch::async, decodeRange, begin, end));
            }
            for (auto& task : pending)
                task.get();
        }
        for (size_t index = 0u; index < pendingDependencyValues.size(); ++index)
        {
            if (!decodedDependencies[index].has_value())
                return Fail("Artifact dependency payload could not be decoded.");
            const auto& pendingValue = pendingDependencyValues[index];
            pendingDependencies[pendingValue.baseKey].push_back(
                {pendingValue.index, std::move(*decodedDependencies[index])});
        }
    }

    for (const auto& [dependencyKey, entries] : pendingDependencies)
    {
        if (dependencyCounts.find(dependencyKey) == dependencyCounts.end())
            return Fail("Artifact dependency records are missing their count entry.");
    }

    for (const auto& [dependencyKey, dependencyCount] : dependencyCounts)
    {
        const auto header = loaded.m_manifestHeadersBySourceTarget.find(dependencyKey);
        if (header == loaded.m_manifestHeadersBySourceTarget.end())
            return Fail("Artifact dependency records are missing their manifest header.");
        if (header->second.dependencyCount != dependencyCount)
            return Fail("Artifact manifest header dependency count does not match stored dependency records.");

        std::vector<std::optional<AssetDependencyRecord>> orderedDependencies(dependencyCount);
        if (const auto entries = pendingDependencies.find(dependencyKey); entries != pendingDependencies.end())
        {
            for (const auto& entry : entries->second)
            {
                if (entry.index >= dependencyCount || orderedDependencies[entry.index].has_value())
                    return Fail("Artifact dependency indices are out of range or duplicated.");
                orderedDependencies[entry.index] = entry.record;
            }
        }

        auto& dependencies = loaded.m_dependenciesBySourceTarget[dependencyKey];
        dependencies.reserve(dependencyCount);
        for (auto& dependency : orderedDependencies)
        {
            if (!dependency.has_value())
                return Fail("Artifact dependency indices are not contiguous.");
            dependencies.push_back(std::move(*dependency));
        }
    }

    for (const auto& record : loaded.m_records)
    {
        const auto dependencyKey = MakeKey(record.sourceAssetId, {}, record.targetPlatform);
        const auto header = loaded.m_manifestHeadersBySourceTarget.find(dependencyKey);
        if (header == loaded.m_manifestHeadersBySourceTarget.end())
            return Fail("Artifact record is missing its manifest header.");
        const auto dependencies = loaded.m_dependenciesBySourceTarget.find(dependencyKey);
        if (dependencyCounts.find(dependencyKey) == dependencyCounts.end())
            return Fail("Artifact record is missing its dependency count entry.");
        const auto dependencyCount =
            dependencies != loaded.m_dependenciesBySourceTarget.end() ? dependencies->second.size() : 0u;
        if (dependencyCount != record.dependencyCount)
            return Fail("Artifact record dependency count does not match stored dependency records.");
    }

    const auto lmdbDepsDoneAt = std::chrono::steady_clock::now();
    loaded.RebuildIndex();
    m_records = std::move(loaded.m_records);
    m_manifestHeadersBySourceTarget = std::move(loaded.m_manifestHeadersBySourceTarget);
    m_dependenciesBySourceTarget = std::move(loaded.m_dependenciesBySourceTarget);
    m_indexByKey = std::move(loaded.m_indexByKey);
    m_indicesBySourceAssetId = std::move(loaded.m_indicesBySourceAssetId);
#if defined(NLS_ENABLE_TEST_HOOKS)
    m_indexRebuildCountForTesting = loaded.m_indexRebuildCountForTesting;
#endif
    m_snapshotRevision = revision;
    m_snapshotPath = databasePath;
    m_snapshotIdentity = databaseIdentity;
    if (!stamp.empty())
    {
        std::lock_guard lock(DecodedDatabaseMutex());
        if (DecodedDatabases().size() >= kDecodedDatabaseLimit && !DecodedDatabases().contains(databasePath))
            DecodedDatabases().erase(DecodedDatabases().begin());
        DecodedDatabases().insert_or_assign(databasePath, DecodedDatabase{stamp, *this});
    }
    mdb_txn_abort(transaction.txn);
    transaction.txn = nullptr;
    {
        const auto lmdbTotalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - lmdbLoadBegin).count();
        if (lmdbTotalMs >= 200)
        {
            const auto segmentMs = [&lmdbLoadBegin](const std::chrono::steady_clock::time_point& from,
                const std::chrono::steady_clock::time_point& to)
            {
                (void)lmdbLoadBegin;
                return std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count();
            };
            NLS_LOG_INFO("[ImportedAssetDB] Load segmentsMs headers=" + std::to_string(segmentMs(lmdbLoadBegin, lmdbHeadersDoneAt)) + " recordsCollect=" + std::to_string(segmentMs(lmdbHeadersDoneAt, lmdbRecordsCollectedAt)) + " recordsDecodeValidate=" + std::to_string(segmentMs(lmdbRecordsCollectedAt, lmdbRecordsValidatedAt)) + " depsCollectDecode=" + std::to_string(segmentMs(lmdbRecordsValidatedAt, lmdbDepsDoneAt)) + " total=" + std::to_string(lmdbTotalMs));
        }
    }
    ClearLastError();
    return true;
}

void ImportedAssetDB::RemoveSourceAndUpdateIndex(const AssetId sourceAssetId)
{
    for (size_t index = 0u; index < m_records.size();)
    {
        if (m_records[index].sourceAssetId == sourceAssetId)
        {
            RemoveRecordAt(index);
            continue;
        }

        ++index;
    }
    for (auto it = m_dependenciesBySourceTarget.begin(); it != m_dependenciesBySourceTarget.end();)
    {
        const auto fields = SplitRecordKey(it->first);
        const auto matches = fields.size() == 3u && fields[0] == sourceAssetId.ToString();
        if (matches)
            it = m_dependenciesBySourceTarget.erase(it);
        else
            ++it;
    }
    for (auto it = m_manifestHeadersBySourceTarget.begin(); it != m_manifestHeadersBySourceTarget.end();)
    {
        const auto fields = SplitRecordKey(it->first);
        const auto matches = fields.size() == 3u && fields[0] == sourceAssetId.ToString();
        if (matches)
            it = m_manifestHeadersBySourceTarget.erase(it);
        else
            ++it;
    }
}

void ImportedAssetDB::RemoveSourceTargetAndUpdateIndex(
    const AssetId sourceAssetId,
    const std::string& targetPlatform)
{
    // RemoveRecordAt may move a sibling into the vacated slot, updating the source index.
    for (;;)
    {
        const auto source = m_indicesBySourceAssetId.find(sourceAssetId);
        if (source == m_indicesBySourceAssetId.end())
            break;
        const auto found = std::find_if(source->second.begin(), source->second.end(), [&](size_t index)
                                        { return m_records[index].targetPlatform == targetPlatform; });
        if (found == source->second.end())
            break;
        RemoveRecordAt(*found);
    }

    m_dependenciesBySourceTarget.erase(MakeKey(sourceAssetId, {}, targetPlatform));
    m_manifestHeadersBySourceTarget.erase(MakeKey(sourceAssetId, {}, targetPlatform));
}

void ImportedAssetDB::RemoveRecordAt(const size_t index)
{
    if (index >= m_records.size())
        return;

    const auto removedKey = MakeKey(
        m_records[index].sourceAssetId,
        m_records[index].subAssetKey,
        m_records[index].targetPlatform);
    const auto removedSourceAssetId = m_records[index].sourceAssetId;
    m_indexByKey.erase(removedKey);

    auto removeSourceIndex = [this](const AssetId sourceAssetId, const size_t recordIndex)
    {
        const auto found = m_indicesBySourceAssetId.find(sourceAssetId);
        if (found == m_indicesBySourceAssetId.end())
            return;

        auto& indices = found->second;
        const auto indexIt = std::find(indices.begin(), indices.end(), recordIndex);
        if (indexIt != indices.end())
            indices.erase(indexIt);
        if (indices.empty())
            m_indicesBySourceAssetId.erase(found);
    };

    const auto lastIndex = m_records.size() - 1u;
    removeSourceIndex(removedSourceAssetId, index);
    if (index != lastIndex)
    {
        const auto movedSourceAssetId = m_records[lastIndex].sourceAssetId;
        m_records[index] = std::move(m_records[lastIndex]);
        m_indexByKey[MakeKey(
            m_records[index].sourceAssetId,
            m_records[index].subAssetKey,
            m_records[index].targetPlatform)] = index;
        auto& movedIndices = m_indicesBySourceAssetId[movedSourceAssetId];
        const auto movedIndex = std::find(movedIndices.begin(), movedIndices.end(), lastIndex);
        if (movedIndex != movedIndices.end())
            *movedIndex = index;
        else
            movedIndices.push_back(index);
    }

    m_records.pop_back();
}

void ImportedAssetDB::AddRecord(ArtifactDatabaseRecord record)
{
    const auto index = m_records.size();
    auto key = MakeKey(record.sourceAssetId, record.subAssetKey, record.targetPlatform);
    const auto sourceAssetId = record.sourceAssetId;
    m_records.push_back(std::move(record));
    m_indexByKey[std::move(key)] = index;
    m_indicesBySourceAssetId[sourceAssetId].push_back(index);
}

void ImportedAssetDB::RebuildIndex()
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    ++m_indexRebuildCountForTesting;
#endif
    m_indexByKey.clear();
    m_indicesBySourceAssetId.clear();
    for (size_t index = 0u; index < m_records.size(); ++index)
    {
        const auto& record = m_records[index];
        m_indexByKey[MakeKey(record.sourceAssetId, record.subAssetKey, record.targetPlatform)] = index;
        m_indicesBySourceAssetId[record.sourceAssetId].push_back(index);
    }
}

std::string ImportedAssetDB::MakeKey(
    const AssetId sourceAssetId,
    const std::string& subAssetKey,
    const std::string& targetPlatform)
{
    return sourceAssetId.ToString() + "\n" + subAssetKey + "\n" + targetPlatform;
}
}
