#include "Assets/ImporterRegistry.h"
#include "Assets/ImportedAssetDB.h"
#include "Assets/AssetPath.h"
#include "Assets/AssetVersionBuilder.h"
#include "Assets/SourceAssetDB.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <utility>

namespace NLS::Core
{
namespace
{
std::string Lower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c)
                   { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool AcceptsSource(const RegisteredImporter& entry, const AssetTypeDescriptor& descriptor,
                   const std::filesystem::path& source, const std::string& filename)
{
    if (entry.assetType != AssetType::Unknown && entry.assetType != descriptor.type)
        return false;
    if (!entry.sourceFileType.empty() && !filename.ends_with(entry.sourceFileType))
        return false;
    if (!filename.starts_with(entry.prefix) || !filename.ends_with(entry.suffix))
        return false;
    return !entry.canImport || entry.canImport(descriptor, source);
}

bool SameSelector(const RegisteredImporter& a, const RegisteredImporter& b)
{
    return a.sourceFileType == b.sourceFileType && a.prefix == b.prefix && a.suffix == b.suffix;
}

bool OverlappingSelectors(const RegisteredImporter& a, const RegisteredImporter& b)
{
    const auto suffix = [](const RegisteredImporter& entry) -> const std::string&
    { return entry.suffix.size() > entry.sourceFileType.size() ? entry.suffix : entry.sourceFileType; };
    return (a.prefix.starts_with(b.prefix) || b.prefix.starts_with(a.prefix)) && (suffix(a).ends_with(suffix(b)) || suffix(b).ends_with(suffix(a)));
}
} // namespace

bool RegisteredImporter::MergeDependencyHints(
    const CookOptions& options,
    const ImportedAssetDB& database,
    const std::filesystem::path& source,
    const AssetMeta& meta,
    std::vector<AssetDependencyRecord>& dependencies,
    std::string& error) const
{
    if (!getHashOfImportedAssetDependencyHints)
        return true;

    const auto hints = getHashOfImportedAssetDependencyHints(source, meta);
    AssetVersionInputs inputs;
    inputs.dependsOnBuildTarget = false;
    auto& resolved = inputs.dependencies;
    const auto append = [](auto& records, const AssetDependencyRecord& item)
    {
        if (std::find(records.begin(), records.end(), item) == records.end())
            records.push_back(item);
    };
    const auto root = NormalizeAssetPath(options.projectRoot);
    SourceAssetDB sources;
    for (const auto& hint : hints)
    {
        const auto fail = [&]()
        {
            error = "Cannot resolve importer dependency hint '" + hint.Key() + "' for " + source.generic_string();
            return false;
        };
        auto path = std::filesystem::path(hint.path);
        if (!path.empty())
            path = NormalizeAssetPath(path.is_absolute() ? path : root / path);
        AssetId id;
        if (!hint.guid.empty())
        {
            const auto guid = NLS::Guid::TryParse(hint.guid);
            if (!guid || !guid->IsValid())
                return fail();
            id = AssetId(*guid);
        }
        if (!path.empty())
        {
            const auto relative = path.lexically_relative(root);
            if (relative.empty() || *relative.begin() == "..")
                return fail();
            if (const auto dependency = AssetMeta::Load(GetAssetMetaPath(path)))
            {
                if (id.IsValid() && dependency->id != id)
                    return fail();
                id = dependency->id;
            }
        }
        if (id.IsValid() && id == meta.id)
            return fail();

        const auto records = database.FindBySource(id);
        const auto artifact = std::find_if(records.begin(), records.end(), [&](const ArtifactDatabaseRecord* record)
                                           {
            const auto& key = hint.subAssetKey.empty() ? record->primarySubAssetKey : hint.subAssetKey;
            return record->status == ArtifactRecordStatus::UpToDate && record->subAssetKey == key &&
                record->targetPlatform == options.target.artifactPlatform && !record->contentHash.empty(); });
        if (artifact != records.end())
        {
            AddAssetReferenceDependency(resolved, id, (*artifact)->subAssetKey, (*artifact)->contentHash);
            continue;
        }

        if (path.empty() && id.IsValid())
        {
            const auto catalog = options.artifactDatabasePath.parent_path() / "SourceAssetDB";
            std::error_code ec;
            if (!sources.IsOpen() && (!std::filesystem::exists(catalog, ec) || !sources.Open(catalog, nullptr, true)))
                return fail();
            path = sources.Read().GetPath(id).value_or(std::filesystem::path{});
        }
        const auto relative = path.lexically_relative(root);
        if (path.empty() || relative.empty() || *relative.begin() == "..")
            return fail();
        const auto hash = BuildArtifactStorageFileNameFromFile(path);
        if (hash.empty())
            return fail();
        append(resolved, {AssetDependencyKind::SourceFileHash, relative.generic_string(), hash});
        if (id.IsValid())
            append(resolved, {AssetDependencyKind::PathToGuidMapping, relative.generic_string(), id.ToString()});
    }
    const auto fingerprint = AssetVersionBuilder::BuildTargetHash(inputs);
    for (const auto& item : resolved)
        append(dependencies, item);
    append(dependencies, {AssetDependencyKind::PostprocessorVersion, "nullus-importer-hints", fingerprint});
    return true;
}

ImporterRegistry& ImporterRegistry::Shared()
{
    static ImporterRegistry registry;
    return registry;
}

bool ImporterRegistry::DeclareBuiltin(RegisteredImporter entry)
{
    auto& registry = Shared();
    const std::lock_guard lock(registry.m_declarationMutex);
    registry.m_declarations.push_back(std::move(entry));
    return true;
}

ImporterRegistry& ImporterRegistry::Instance()
{
    auto& registry = Shared();
    const std::lock_guard lock(registry.m_declarationMutex);
    if (!registry.m_declarations.empty())
    {
        const auto& types = AssetTypeRegistry::Get();
        auto declarations = std::exchange(registry.m_declarations, {});
        for (auto& entry : declarations)
        {
            if (const auto* descriptor = types.FindById(entry.stableId))
                entry.hasDependencyOnTargetPlatform = descriptor->Has(AssetTypeCapability::PlatformVariant) || entry.usesShaderToolchain;
            std::string error;
            if (!registry.RegisterImporter(std::move(entry), &error))
                throw std::logic_error(error);
        }
    }
    return registry;
}

bool ImporterRegistry::RegisterImporter(RegisteredImporter entry, std::string* error)
{
    const auto reject = [&](const std::string& reason)
    {
        if (error)
            *error = reason + " '" + entry.stableId + "'.";
        return false;
    };
    if (!entry.compile)
        return reject("Missing compiler for importer");
    const bool scripted = !entry.scriptedImporterClass.empty();
    if (scripted)
        entry.selectionPriority = -1;
    if (entry.requiresWorkerIsolation && (scripted || !entry.pluginId.empty() || entry.importerId.starts_with("plugin:")))
        return reject("Only built-in native importers can use isolated workers for");
    if (entry.stableId.empty())
    {
        if (scripted || !entry.pluginId.empty() || !entry.loaderId.empty() || !entry.codecId.empty() || entry.assetType != AssetType::Unknown || entry.primaryArtifactType != ArtifactType::Unknown)
            return reject("A generic structured importer cannot own a specific descriptor route for");
    }
    else
    {
        const auto* descriptor = AssetTypeRegistry::Get().FindById(entry.stableId);
        if (!descriptor)
            return reject("Missing type descriptor for");
        if (entry.assetType != AssetType::Unknown && descriptor->type != entry.assetType)
            return reject("Importer source type differs from the descriptor for");
        entry.assetType = descriptor->type;
        if (entry.importerId.empty())
            entry.importerId = descriptor->importerId;
        if (!entry.importerVersion)
            entry.importerVersion = descriptor->importerVersion;
        if (!descriptor->Has(AssetTypeCapability::BuildOnly) || !entry.loaderId.empty() || !entry.codecId.empty())
        {
            const auto& routes = descriptor->artifactRoutes;
            const auto found = std::find_if(routes.begin(), routes.end(), [&](const AssetArtifactRoute& route)
                                            { return (entry.primaryArtifactType == ArtifactType::Unknown || entry.primaryArtifactType == route.artifactType) && (entry.loaderId.empty() || entry.loaderId == route.loaderId) && (entry.codecId.empty() || entry.codecId == route.codecId); });
            if (found == routes.end() || (routes.size() > 1u && entry.primaryArtifactType == ArtifactType::Unknown && entry.loaderId.empty() && entry.codecId.empty()))
                return reject("Missing or mismatched primary artifact route for");
            entry.primaryArtifactType = found->artifactType;
            entry.loaderId = found->loaderId;
            entry.codecId = found->codecId;
        }
    }

    entry.prefix = Lower(std::move(entry.prefix));
    entry.suffix = Lower(std::move(entry.suffix));
    entry.sourceFileType = Lower(std::move(entry.sourceFileType));
    if (!entry.sourceFileType.empty() && !entry.sourceFileType.starts_with('.'))
        entry.sourceFileType.insert(0, 1, '.');
    if (!entry.suffix.ends_with(entry.sourceFileType) && !entry.sourceFileType.ends_with(entry.suffix))
        return reject("Incompatible filename suffix and extension for");

    // Callbacks may query the registry. Recheck the candidate count before inserting.
    for (;;)
    {
        const auto candidates = FindByStableId(entry.stableId);
        for (const auto* existing : candidates)
        {
            if (!OverlappingSelectors(*existing, entry))
                continue;
            if ((existing->selectionPriority == entry.selectionPriority && (scripted || !existing->scriptedImporterClass.empty() || SameSelector(*existing, entry))) || (entry.importerCollision && entry.importerCollision(*existing)) || (existing->importerCollision && existing->importerCollision(entry)))
                return reject("Conflicting importer for");
        }
        const std::lock_guard lock(m_mutex);
        const auto count = std::count_if(m_entries.begin(), m_entries.end(), [&](const auto& current)
                                         { return current.stableId == entry.stableId; });
        if (static_cast<size_t>(count) != candidates.size())
            continue;
        m_entries.emplace(std::move(entry));
        return true;
    }
}

std::vector<const RegisteredImporter*> ImporterRegistry::FindByStableId(std::string_view stableId) const
{
    std::vector<const RegisteredImporter*> matches;
    const std::lock_guard lock(m_mutex);
    for (const auto& entry : m_entries)
    {
        if (entry.stableId == stableId)
            matches.push_back(&entry);
    }
    return matches;
}

const RegisteredImporter* ImporterRegistry::SelectImporter(
    const AssetTypeDescriptor& descriptor, const std::filesystem::path& source) const
{
    const bool generic = descriptor.definition && descriptor.definition->genericSerializer;
    const auto filename = Lower(source.filename().generic_string());
    std::vector<const RegisteredImporter*> candidates;
    {
        const std::lock_guard lock(m_mutex);
        for (const auto& entry : m_entries)
        {
            if (entry.stableId == descriptor.stableId || (generic && entry.stableId.empty()))
                candidates.push_back(&entry);
        }
    }
    for (const auto* entry : candidates)
    {
        if (AcceptsSource(*entry, descriptor, source, filename))
            return entry;
    }
    return nullptr;
}
} // namespace NLS::Core
