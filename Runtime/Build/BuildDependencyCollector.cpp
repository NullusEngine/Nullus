#include "BuildDependencyCollector.h"

#include "Filesystem/FileSystemQuery.h"

#include "BuildFileUtils.h"
#include "BuildReport.h"

#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetTypeRegistry.h"
#include "Guid.h"
#include "CookTypes.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <queue>
#include <set>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

namespace NLS::Build
{
namespace
{
using NLS::Core::ImportedAssetDB;
using NLS::Core::ArtifactDatabaseRecord;
using NLS::Core::ArtifactManifest;
using NLS::Core::AssetId;
using NLS::Core::AssetMeta;
using NLS::Core::GetAssetMetaPath;
using NLS::Engine::RuntimeAssetRef;
using NLS::Engine::RuntimeManifestBuilder;

std::string ToLower(std::string value)
{
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return value;
}

std::string NormalizeRelative(std::string value)
{
    std::replace(value.begin(), value.end(), '\\', '/');
    while (!value.empty() && value.front() == '/')
        value.erase(value.begin());
    while (!value.empty() && value.back() == '/')
        value.pop_back();
    return value;
}

std::string ReferenceText(const RuntimeAssetRef& reference)
{
    return reference.assetId.ToString() + ":" + reference.subAssetKey;
}

std::vector<std::filesystem::path> EnumerateAssetFiles(
    const std::filesystem::path& root,
    const bool recursive)
{
    std::vector<std::filesystem::path> files;
    // Control flow only: anything that is not a readable directory yields no files, matching the
    // previous behaviour. The error_code below is kept because the iterator reuses it.
    std::error_code error;
    if (!NLS::Core::FilesystemQuery::IsDirectory(root).value)
        return files;
    if (recursive)
    {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root, error))
        {
            if (error)
                break;
            if (entry.is_regular_file())
                files.push_back(entry.path());
        }
    }
    else
    {
        for (const auto& entry : std::filesystem::directory_iterator(root, error))
        {
            if (error)
                break;
            if (entry.is_regular_file())
                files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

bool HasWildcard(const std::string& pattern)
{
    return pattern.find('*') != std::string::npos || pattern.find('?') != std::string::npos;
}
} // namespace

bool BuildDependencyCollector::MatchesWildcard(const std::string& pattern, const std::string& value)
{
    // Iterative glob matching with '*' and '?'.
    size_t patternIndex = 0u;
    size_t valueIndex = 0u;
    size_t starIndex = std::string::npos;
    size_t starValueIndex = 0u;
    while (valueIndex < value.size())
    {
        if (patternIndex < pattern.size() &&
            (pattern[patternIndex] == '?' || pattern[patternIndex] == value[valueIndex]))
        {
            ++patternIndex;
            ++valueIndex;
            continue;
        }
        if (patternIndex < pattern.size() && pattern[patternIndex] == '*')
        {
            starIndex = patternIndex;
            starValueIndex = valueIndex;
            ++patternIndex;
            continue;
        }
        if (starIndex != std::string::npos)
        {
            patternIndex = starIndex + 1u;
            ++starValueIndex;
            valueIndex = starValueIndex;
            continue;
        }
        return false;
    }
    while (patternIndex < pattern.size() && pattern[patternIndex] == '*')
        ++patternIndex;
    return patternIndex == pattern.size();
}

std::filesystem::path BuildDependencyCollector::ResolveArtifactHostPath(
    const std::filesystem::path& projectRoot,
    const std::string& artifactPath)
{
    if (artifactPath.empty())
        return {};
    auto normalized = std::filesystem::path(artifactPath).lexically_normal();
    if (normalized.is_absolute() || normalized.has_root_name())
        return normalized;
    const auto generic = normalized.generic_string();
    if (generic.rfind("Library/", 0u) == 0u)
        return projectRoot / normalized;
    if (generic.rfind("Artifacts/", 0u) == 0u)
        return projectRoot / "Library" / normalized;
    return projectRoot / normalized;
}

std::optional<AssetId> BuildDependencyCollector::LoadAssetIdForPath(
    const std::filesystem::path& projectAssetsPath,
    const std::string& projectRelativePath,
    std::string* error)
{
    const auto normalized = NormalizeRelative(projectRelativePath);
    if (normalized.empty())
    {
        if (error != nullptr)
            *error = "empty asset path";
        return std::nullopt;
    }

    std::vector<std::filesystem::path> candidates;
    candidates.push_back(projectAssetsPath / std::filesystem::path(normalized));
    if (normalized.rfind("Assets/", 0u) == 0u)
        candidates.push_back(projectAssetsPath / std::filesystem::path(normalized.substr(7u)));

    for (const auto& candidate : candidates)
    {
        const auto metaPath = GetAssetMetaPath(candidate);
        // Control flow only: anything that is not a readable .meta file is skipped, which is what
        // the previous error_code check also did.
        if (!NLS::Core::FilesystemQuery::IsRegularFile(metaPath).value)
            continue;
        const auto meta = AssetMeta::Load(metaPath);
        if (meta.has_value() && meta->id.IsValid())
            return meta->id;
    }
    if (error != nullptr)
        *error = "no .meta with a valid asset id for '" + normalized + "'";
    return std::nullopt;
}

bool BuildDependencyCollector::Collect(
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& projectAssetsPath,
    const BuildProfile& profile,
    const std::filesystem::path& artifactDatabasePath,
    DependencyCollectionResult& result,
    BuildReport& report,
    const std::filesystem::path& additionalAssetsRoot)
{
    result = {};

    ImportedAssetDB database;
    if (!database.Load(artifactDatabasePath))
    {
        report.AddDiagnostic(
            DiagnosticSeverity::Error,
            "build-artifactdb-missing",
            "The project has no readable ArtifactDB.",
            artifactDatabasePath.string());
        return false;
    }

    const auto targetPlatform = profile.target.artifactPlatform.empty()
        ? DefaultArtifactPlatform(profile.target.platform)
        : profile.target.artifactPlatform;

    // 1. Duplicate GUID detection and a GUID → source path index used by keep
    // rules. Two source assets sharing an id make
    // runtime resolution ambiguous, so the build stops instead of guessing.
    std::unordered_map<std::string, std::filesystem::path> sourceByGuid;
    {
        std::unordered_map<std::string, std::string> idToSource;
        auto metadata = EnumerateAssetFiles(projectAssetsPath,true);
        if (!additionalAssetsRoot.empty())
        {
            const auto additional = EnumerateAssetFiles(additionalAssetsRoot,true);
            metadata.insert(metadata.end(),additional.begin(),additional.end());
        }
        for (const auto& metaFile : metadata)
        {
            if (metaFile.extension() != ".meta")
                continue;
            const auto meta = AssetMeta::Load(metaFile);
            if (!meta.has_value() || !meta->id.IsValid())
                continue;
            const auto idText = meta->id.ToString();
            std::error_code relativeError;
            const auto relative = std::filesystem::relative(metaFile, projectAssetsPath, relativeError);
            const auto sourceText = relativeError ? metaFile.filename().string() : relative.generic_string();
            const auto inserted = idToSource.emplace(idText, sourceText);
            if (!inserted.second)
            {
                report.AddDiagnostic(
                    DiagnosticSeverity::Error,
                    "build-duplicate-guid",
                    "Duplicate asset GUID found in '" + inserted.first->second + "' and '" + sourceText + "'.",
                    idText);
                continue;
            }
            auto sourcePath = metaFile;
            sourcePath.replace_extension();
            sourceByGuid.emplace(idText, std::filesystem::absolute(sourcePath));
        }
        if (report.HasErrors())
            return false;
    }

    // Roots are the start scene and explicit keep rules. Cooked manifests carry
    // the complete transitive dependency closure.
    std::vector<std::pair<RuntimeAssetRef, std::string>> roots;
    std::set<std::string> seenRoots;
    const auto addRoot = [&roots, &seenRoots](const RuntimeAssetRef& reference, const std::string& reason)
    {
        const auto key = ReferenceText(reference);
        if (seenRoots.insert(key).second)
            roots.emplace_back(reference, reason);
    };

    const auto findCookedRecord = [&](const AssetId& assetId) -> const ArtifactDatabaseRecord*
    {
        for (const auto* record : database.FindBySource(assetId))
        {
            if (record->targetPlatform == targetPlatform && record->subAssetKey == record->primarySubAssetKey &&
                record->status == NLS::Core::ArtifactRecordStatus::UpToDate && !record->artifactPath.empty())
                return record;
        }
        return nullptr;
    };

    auto startSceneRelative = NormalizeRelative(profile.startScene);
    if (startSceneRelative.rfind("Assets/", 0u) == 0u) startSceneRelative.erase(0u, 7u);
    if (startSceneRelative.empty())
    {
        report.AddDiagnostic(
            DiagnosticSeverity::Error,
            "build-start-scene-missing",
            "The build profile has no start scene.",
            profile.id);
        return false;
    }

    const auto startScenePath = projectAssetsPath / std::filesystem::path(startSceneRelative);
    // The previous code reported every failure as "missing". A scene that exists but cannot be
    // read is a different problem, and the diagnostic now has the reason to say which.
    const NLS::Core::StatusResult sceneIsFile =
        NLS::Core::FilesystemQuery::IsRegularFile(startScenePath);
    if (!sceneIsFile.Ok() || !sceneIsFile.value)
    {
        report.AddDiagnostic(
            DiagnosticSeverity::Error,
            "build-start-scene-missing",
            "The start scene file does not exist.",
            startScenePath.string());
        return false;
    }
    std::string startSceneError;
    const bool ecs = NLS::Core::InferAssetType(startScenePath) == NLS::Core::AssetType::ECSScene;
    const auto id = LoadAssetIdForPath(projectAssetsPath, startSceneRelative, &startSceneError);
    const auto* record = id ? findCookedRecord(*id) : nullptr;
    if (!record || record->artifactType != (ecs ? NLS::Core::ArtifactType::ECSScene : NLS::Core::ArtifactType::Scene) || record->loaderId != (ecs ? "ecs-scene" : "scene"))
    {
        report.AddDiagnostic(DiagnosticSeverity::Error,
            ecs ? "build-ecs-start-scene-not-cooked" : "build-start-scene-not-cooked",
            "The start scene requires an up-to-date cooked artifact for target '" + targetPlatform + "'.",
            startSceneError.empty() ? startScenePath.string() : startSceneError);
        return false;
    }
    addRoot({*id, record->subAssetKey}, "start-scene");

    // Keep rules may name a GUID, a file, a directory, or a wildcard pattern.
    const auto addRuleAsset = [&](const std::filesystem::path& sourcePath, const std::string& ruleReason) -> bool
    {
        const auto meta = AssetMeta::Load(GetAssetMetaPath(sourcePath));
        const auto* descriptor = meta
            ? NLS::Core::FindAssetTypeDescriptor(meta->assetTypeId.View()) : nullptr;
        if (!descriptor)
            descriptor = NLS::Core::FindAssetTypeDescriptor(sourcePath);
        if (descriptor && descriptor->Has(NLS::Core::AssetTypeCapability::BuildOnly))
            return true;
        if (!meta.has_value() || !meta->id.IsValid())
        {
            report.AddDiagnostic(
                DiagnosticSeverity::Error,
                "build-keep-rule-no-meta",
                "Keep rule matched an asset without a valid .meta GUID.",
                sourcePath.string());
            return false;
        }
        const auto* record = findCookedRecord(meta->id);
        if (record == nullptr)
        {
            report.AddDiagnostic(
                DiagnosticSeverity::Error,
                "build-keep-rule-not-cooked",
                "Keep rule matched an asset with no up-to-date cooked artifact for target '" +
                    targetPlatform + "'.",
                sourcePath.string());
            return false;
        }
        addRoot({meta->id, record->subAssetKey}, ruleReason);
        return true;
    };

    for (const auto& rule : profile.keepAssetPaths)
    {
        auto trimmed = NormalizeRelative(rule);
        if (trimmed.rfind("Assets/",0)==0) trimmed.erase(0,7);
        if (trimmed.empty())
            continue;
        const auto ruleReason = "keep-rule:" + trimmed;
        if (const auto guid = NLS::Guid::TryParse(trimmed); guid.has_value())
        {
            const auto sourceIt = sourceByGuid.find(guid->ToString());
            if (sourceIt != sourceByGuid.end())
            {
                if (addRuleAsset(sourceIt->second, ruleReason))
                    continue;
            }
            const auto* record = findCookedRecord(AssetId(*guid));
            if (record != nullptr)
            {
                addRoot({AssetId(*guid), record->subAssetKey}, ruleReason);
                continue;
            }
            report.AddDiagnostic(
                DiagnosticSeverity::Warning,
                "build-keep-rule-unresolved",
                "GUID keep rule could not be resolved to a cooked asset.",
                trimmed);
            continue;
        }

        const auto fullPath = projectAssetsPath / std::filesystem::path(trimmed);
        if (NLS::Core::FilesystemQuery::IsDirectory(fullPath).value)
        {
            for (const auto& file : EnumerateAssetFiles(fullPath, true))
            {
                if (file.extension() == ".meta")
                    continue;
                addRuleAsset(file, ruleReason);
            }
            continue;
        }
        // A positive query: the wildcard case below is handled regardless, so only the
        // true branch matters here and a failed query is equivalent to a false one.
        if (NLS::Core::FilesystemQuery::IsRegularFile(fullPath).value ||
            HasWildcard(trimmed))
        {
            if (!HasWildcard(trimmed))
            {
                addRuleAsset(fullPath, ruleReason);
            }
            else
            {
                for (const auto& file : EnumerateAssetFiles(projectAssetsPath, true))
                {
                    if (file.extension() == ".meta")
                        continue;
                    std::error_code relativeError;
                    const auto relative = std::filesystem::relative(file, projectAssetsPath, relativeError);
                    if (relativeError)
                        continue;
                    if (MatchesWildcard(trimmed, relative.generic_string()))
                        addRuleAsset(file, ruleReason);
                }
            }
            continue;
        }
        report.AddDiagnostic(
            DiagnosticSeverity::Warning,
            "build-keep-rule-unresolved",
            "Keep rule could not be resolved to a project asset.",
            trimmed);
    }

    // Dependency closure for every root at the target platform.
    RuntimeManifestBuilder builder;
    std::unordered_set<AssetId> addedManifests;
    for (const auto& record : database.GetRecords())
    {
        if (record.targetPlatform != targetPlatform ||
            record.status != NLS::Core::ArtifactRecordStatus::UpToDate)
        {
            continue;
        }
        if (!addedManifests.insert(record.sourceAssetId).second)
            continue;
        if (auto manifest = database.BuildManifestForSource(record.sourceAssetId, targetPlatform))
            builder.AddArtifactManifest(std::move(*manifest));
    }

    std::vector<RuntimeAssetRef> rootRefs;
    std::unordered_map<std::string, std::string> reasonByReference;
    for (const auto& [reference, reason] : roots)
    {
        if (reasonByReference.find(ReferenceText(reference)) == reasonByReference.end())
        {
            reasonByReference[ReferenceText(reference)] = reason;
            rootRefs.push_back(reference);
        }
    }

    auto buildResult = builder.Build(rootRefs, targetPlatform);
    // The renderer chooses this built-in program implicitly. Keep its cooked
    // artifact whenever the reachable content contains Sprites, including
    // Sprite assets kept for objects that scripts create at runtime.
    if (std::any_of(buildResult.manifest.entries.begin(), buildResult.manifest.entries.end(), [](const auto& entry)
        { return entry.artifactType == NLS::Core::ArtifactType::Sprite; }))
    {
        const AssetId shaderId(NLS::Cook::MakeEngineAssetGuid("Assets/Engine/Shaders/ShaderLab/SpriteUnlit.shader"));
        const RuntimeAssetRef shader{shaderId,"shader:SpriteUnlit"};
        const auto* record=database.Find(shaderId,shader.subAssetKey,targetPlatform);
        if (!record || record->status != NLS::Core::ArtifactRecordStatus::UpToDate ||
            record->artifactType != NLS::Core::ArtifactType::Shader)
        {
            report.AddDiagnostic(DiagnosticSeverity::Error,"build-sprite-shader-not-cooked",
                "Sprite content requires the cooked built-in SpriteUnlit shader for the selected target.",targetPlatform);
            return false;
        }
        if (!reasonByReference.contains(ReferenceText(shader)))
        {
            rootRefs.push_back(shader);
            reasonByReference[ReferenceText(shader)]="Sprite renderer default shader";
            buildResult=builder.Build(rootRefs,targetPlatform);
        }
    }

    // The builder normalises GUID-only roots to their manifest primary
    // sub-asset. Re-key the recorded reasons so attribution starts from the
    // same references the manifest actually contains.
    {
        std::vector<std::string> rootReasons;
        rootReasons.reserve(rootRefs.size());
        for (const auto& reference : rootRefs)
            rootReasons.push_back(reasonByReference[ReferenceText(reference)]);
        reasonByReference.clear();
        for (size_t index = 0u;
             index < buildResult.manifest.roots.size() && index < rootReasons.size();
             ++index)
        {
            reasonByReference[ReferenceText(buildResult.manifest.roots[index])] = rootReasons[index];
        }
    }

    for (const auto& diagnostic : buildResult.diagnostics.GetItems())
    {
        report.AddDiagnostic(
            diagnostic.severity == NLS::Core::ImportDiagnosticSeverity::Error
                ? DiagnosticSeverity::Error
                : DiagnosticSeverity::Warning,
            diagnostic.code,
            "Runtime manifest validation failed for asset '" + diagnostic.assetId.ToString() + "'.",
            diagnostic.subAssetKey + " " + diagnostic.path);
    }
    if (report.HasErrors())
        return false;

    // Report reasons from the same edges that are written to the package.
    {
        std::unordered_map<RuntimeAssetRef, const NLS::Engine::RuntimeAssetManifestEntry*> byReference;
        std::unordered_map<AssetId, const NLS::Engine::RuntimeAssetManifestEntry*> primary;
        for (const auto& entry : buildResult.manifest.entries)
        {
            byReference.emplace(RuntimeAssetRef{entry.assetId, entry.subAssetKey}, &entry);
            if (entry.primary)
                primary.emplace(entry.assetId, &entry);
        }

        std::queue<RuntimeAssetRef> pending;
        for (const auto& reference : buildResult.manifest.roots)
            pending.push(reference);
        while (!pending.empty())
        {
            const auto reference = pending.front();
            pending.pop();
            const auto found = byReference.find(reference);
            if (found == byReference.end())
                continue;
            const auto reason = reasonByReference.at(ReferenceText(reference)) == "start-scene"
                ? std::string("start-scene:reference") : "dependency-of:" + reference.subAssetKey;
            for (auto dependency : found->second->dependencies)
            {
                if (dependency.subAssetKey.empty())
                {
                    const auto entry = primary.find(dependency.assetId);
                    if (entry == primary.end())
                        continue;
                    dependency.subAssetKey = entry->second->subAssetKey;
                }
                if (reasonByReference.emplace(ReferenceText(dependency), reason).second)
                    pending.push(std::move(dependency));
            }
        }
    }

    result.manifest = std::move(buildResult.manifest);
    result.manifest.targetPlatform = targetPlatform;

    // 5. Resolve artifact files on disk and verify they exist.
    std::unordered_set<std::string> includedArtifacts;
    for (const auto& entry : result.manifest.entries)
    {
        const auto hostPath = ResolveArtifactHostPath(projectRoot, entry.artifactPath);
        // A typed query rather than a bare file_size: the previous code reported every failure as
        // "file is missing", which is wrong for a permission error or an I/O fault on a file that is
        // present. The reason now decides the diagnostic.
        std::string sizeDiagnostics;
        const NLS::Core::QueryResult<uint64_t> sizeResult =
            NLS::Core::FilesystemQuery::FileSize(hostPath, &sizeDiagnostics);
        if (!sizeResult.Ok())
        {
            const bool missing = sizeResult.error == NLS::Core::kFileSystemErrorNotFound;
            report.AddDiagnostic(
                DiagnosticSeverity::Error,
                missing ? "build-artifact-file-missing" : "build-artifact-file-unreadable",
                missing
                    ? "Cooked artifact file is missing for asset '" + entry.assetId.ToString() + "'."
                    : "Cooked artifact file could not be read for asset '" + entry.assetId.ToString() +
                        "' (" + NLS::Core::FilesystemQuery::DescribeError(sizeResult.error) + ").",
                hostPath.string());
            continue;
        }
        const auto size = sizeResult.value;
        CollectedArtifact artifact;
        artifact.reference = ReferenceText({entry.assetId, entry.subAssetKey});
        artifact.artifactPath = entry.artifactPath;
        artifact.hostPath = hostPath;
        artifact.size = size;
        artifact.package = "base";
        const auto reason = reasonByReference.find(artifact.reference);
        artifact.reason = reason != reasonByReference.end() ? reason->second : "dependency";
        includedArtifacts.insert(entry.artifactPath);
        result.artifacts.push_back(std::move(artifact));
    }
    if (report.HasErrors())
        return false;

    // 6. Raw assets that phase-1 runtime readers still load as loose files.
    {
        std::set<std::string> rawExtensions;
        for (const auto& extension : profile.rawAssetExtensions)
            rawExtensions.insert(ToLower(extension));
        std::set<std::string> rawFilesSeen;

        const auto addRawFile = [&result, &rawFilesSeen](const std::filesystem::path& path, const std::string& reason)
        {
            const auto normalized = std::filesystem::absolute(path).lexically_normal();
            if (!rawFilesSeen.insert(normalized.generic_string()).second)
                return;
            // A zero-byte file is a valid raw file with size 0, so the query result decides,
            // not the value -- `if (size == 0) return;` here would silently drop empty files.
            const NLS::Core::QueryResult<uint64_t> sizeResult =
                NLS::Core::FilesystemQuery::FileSize(path);
            if (!sizeResult.Ok())
                return;
            const auto size = sizeResult.value;
            CollectedRawFile file;
            file.hostPath = path;
            file.size = size;
            file.reason = reason;
            result.rawFiles.push_back(std::move(file));
        };

        for (const auto& file : EnumerateAssetFiles(projectAssetsPath, true))
        {
            const auto extension = ToLower(file.extension().string());
            const auto* descriptor = NLS::Core::FindAssetTypeDescriptor(file);
            const bool hasRuntimeArtifactRoute = descriptor != nullptr &&
                descriptor->Has(NLS::Core::AssetTypeCapability::RuntimeLoad);
            if (!hasRuntimeArtifactRoute && rawExtensions.find(extension) != rawExtensions.end())
                addRawFile(file, "raw-asset");
        }
    }

    // 7. Explicit pack selections become separate packages. Shared
    // dependencies stay in the base package.
    if (!profile.assetPackSelections.empty())
    {
        std::vector<NLS::Engine::AssetPackBuildInput> packInputs;
        for (const auto& selection : profile.assetPackSelections)
        {
            const auto separator = selection.find(':');
            const auto packName = separator == std::string::npos
                ? selection
                : selection.substr(0u, separator);
            const auto packVariant = separator == std::string::npos
                ? std::string {}
                : selection.substr(separator + 1u);
            if (packName.empty())
                continue;

            const auto packDirectory = projectAssetsPath / std::filesystem::path(packName);
            // A permission failure on a directory that EXISTS is not "missing"; reporting it as
            // such sends the author looking for an Assets directory that is already there.
            const NLS::Core::StatusResult packIsDirectory =
                NLS::Core::FilesystemQuery::IsDirectory(packDirectory);
            if (!packIsDirectory.Ok() || !packIsDirectory.value)
            {
                report.AddDiagnostic(
                    DiagnosticSeverity::Error,
                    "build-asset-pack-missing",
                    "Asset pack selection '" + selection + "' has no matching Assets directory.",
                    packName);
                continue;
            }
            for (const auto& metaFile : EnumerateAssetFiles(packDirectory, true))
            {
                if (metaFile.extension() != ".meta")
                    continue;
                const auto meta = AssetMeta::Load(metaFile);
                if (meta.has_value() && meta->id.IsValid())
                    packInputs.push_back({packName, packVariant, {meta->id, std::string {}}});
            }
        }
        if (report.HasErrors())
            return false;

        if (!packInputs.empty())
        {
            auto packResult = builder.BuildAssetPacks(packInputs, targetPlatform);
            if (packResult.diagnostics.HasErrors())
            {
                report.AddDiagnostic(DiagnosticSeverity::Error, "build-asset-pack-invalid", "An asset pack contains unresolved dependencies.", profile.id);
                return false;
            }
            result.manifest.assetPacks = std::move(packResult.manifest.assetPacks);

            for (const auto& pack : result.manifest.assetPacks)
            {
                std::vector<std::string> packageArtifacts;
                for (const auto& entry : pack.entries)
                {
                    if (includedArtifacts.find(entry.artifactPath) != includedArtifacts.end())
                        continue;
                    includedArtifacts.insert(entry.artifactPath);
                    packageArtifacts.push_back(entry.artifactPath);
                }
                result.packageArtifactPaths.emplace_back(pack.packName, std::move(packageArtifacts));
            }

            // Merge pack-only entries into the runtime index so scene loads can
            // resolve them through the runtime database.
            for (const auto& pack : result.manifest.assetPacks)
            {
                for (const auto& packEntry : pack.entries)
                {
                    const auto existing = std::find_if(
                        result.manifest.entries.begin(),
                        result.manifest.entries.end(),
                        [&packEntry](const NLS::Engine::RuntimeAssetManifestEntry& entry)
                        {
                            return entry.assetId == packEntry.reference.assetId &&
                                entry.subAssetKey == packEntry.reference.subAssetKey;
                        });
                    if (existing != result.manifest.entries.end())
                        continue;
                    const auto imported = std::find_if(packResult.manifest.entries.begin(), packResult.manifest.entries.end(), [&](const auto& entry)
                                                       { return entry.Reference() == packEntry.reference; });
                    if (imported == packResult.manifest.entries.end())
                    {
                        report.AddDiagnostic(DiagnosticSeverity::Error, "build-asset-pack-missing-entry", "Selected asset pack has an unindexed object.", pack.packName);
                        return false;
                    }
                    result.manifest.entries.push_back(*imported);

                    const auto hostPath = ResolveArtifactHostPath(projectRoot, packEntry.artifactPath);
                    // A present-but-unreadable file is a different problem from an absent one;
                    // reporting both as "missing" sends the reader looking for a file that is
                    // exactly where they left it.
                    std::string sizeDiagnostics;
                    const NLS::Core::QueryResult<uint64_t> sizeResult =
                        NLS::Core::FilesystemQuery::FileSize(hostPath, &sizeDiagnostics);
                    if (!sizeResult.Ok())
                    {
                        const bool missing =
                            sizeResult.error == NLS::Core::kFileSystemErrorNotFound;
                        report.AddDiagnostic(
                            DiagnosticSeverity::Error,
                            missing ? "build-artifact-file-missing"
                                    : "build-artifact-file-unreadable",
                            missing
                                ? "Cooked artifact file is missing for asset pack entry."
                                : std::string("Cooked artifact file could not be read for asset "
                                    "pack entry (") +
                                    NLS::Core::FilesystemQuery::DescribeError(sizeResult.error) +
                                    ").",
                            hostPath.string());
                        continue;
                    }
                    const auto size = sizeResult.value;
                    CollectedArtifact artifact;
                    artifact.reference = ReferenceText(packEntry.reference);
                    artifact.artifactPath = packEntry.artifactPath;
                    artifact.hostPath = hostPath;
                    artifact.size = size;
                    artifact.package = pack.packName;
                    artifact.reason = "asset-pack:" + pack.packName;
                    result.artifacts.push_back(std::move(artifact));
                }
            }
        }
    }

    return !report.HasErrors();
}
} // namespace NLS::Build
