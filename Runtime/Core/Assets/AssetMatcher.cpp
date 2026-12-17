#include "Assets/AssetMatcher.h"

#include "Assets/ImportedAssetDB.h"
#include "Assets/AssetVersionBuilder.h"
#include "Assets/LocalIdentifier.h"
#include "Guid.h"

#include <algorithm>
#include <charconv>
#include <unordered_set>

namespace NLS::Core
{
namespace
{

bool EndsWith(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

AssetState NoMatchState(const AssetVersionInputs& inputs)
{
    return { AssetStateKind::NoMatch, AssetVersionBuilder::BuildTargetHash(inputs), {} };
}

}

AssetMatcher::AssetMatcher(const AssetStateContext& context)
    : m_context(context)
{
}

namespace
{

const SourceAssetDBRecord* FindSourceRecord(const std::vector<SourceAssetDBRecord>& records, const AssetId& guid)
{
    const auto found = std::find_if(records.begin(), records.end(), [&](const auto& entry)
                                    { return entry.record.id == guid; });
    return found == records.end() ? nullptr : &*found;
}
}

AssetState AssetMatcher::MatchAsset(const AssetId& guid, std::vector<AssetId>& dependencyStack) const
{
    if (std::find(dependencyStack.begin(), dependencyStack.end(), guid) != dependencyStack.end())
        return { AssetStateKind::Circular, AssetVersionBuilder::CircularDependencyHash(), {} };

    if ((!m_context.artifactDatabase && !m_context.publishedManifest) || (m_context.sourceDatabase == nullptr && m_context.sourceRecords == nullptr))
        return {};

    if (m_recordsView == nullptr)
    {
        if (m_context.sourceRecords != nullptr)
        {
            m_recordsView = m_context.sourceRecords;
        }
        else
        {
            m_ownedRecords = m_context.sourceDatabase->Read().GetAllRecords();
            m_recordsView = &*m_ownedRecords;
        }
    }
    const auto& sourceRecords = *m_recordsView;
    const auto* source = FindSourceRecord(sourceRecords, guid);
    if (source == nullptr)
        return {};

    AssetStateContext child;
    child.buildTarget = m_context.buildTarget;
    child.dependsOnBuildTarget = m_context.dependsOnBuildTarget;
    if (!dependencyStack.empty() && m_context.configureSource)
        m_context.configureSource(source->record, child);
    const auto& expectedInputs = dependencyStack.empty() ? m_context : child;
    const auto recordAtPath = [&](std::string_view path) -> const SourceAssetDBRecord*
    {
        if (m_context.resolvePath)
        {
            if (const auto* mapped = m_context.resolvePath(path))
                return FindSourceRecord(sourceRecords, mapped->id);
        }
        if (path == expectedInputs.assetName || source->record.relativePath.generic_string() == path)
            return source;
        const SourceAssetDBRecord* result = nullptr;
        for (const auto& entry : sourceRecords)
        {
            if (entry.record.relativePath.generic_string() != path)
                continue;
            if (result)
                return nullptr;
            result = &entry;
        }
        return result;
    };
    const auto manifestFor = [&](const AssetId& id, const std::string& platform) -> std::optional<ArtifactManifest>
    {
        if (m_context.publishedManifest)
        {
            const auto* manifest = m_context.publishedManifest(id);
            if (!manifest || manifest->targetPlatform != platform)
                return std::nullopt;
            return *manifest;
        }
        return m_context.artifactDatabase->BuildManifestForSource(id, platform);
    };
    const auto applyCurrentInputs = [&](AssetVersionInputs& inputs)
    {
        if (expectedInputs.dependsOnBuildTarget)
            inputs.buildTarget = expectedInputs.buildTarget;
        if (!expectedInputs.expectedImporterId.empty())
            inputs.importerId = expectedInputs.expectedImporterId;
        if (expectedInputs.expectedImporterVersion)
            inputs.importerVersion = *expectedInputs.expectedImporterVersion;
        if (!expectedInputs.assetName.empty())
            inputs.assetName = expectedInputs.assetName;
        for (auto& dependency : inputs.dependencies)
        {
            if (dependency.kind != AssetDependencyKind::PostprocessorVersion)
                continue;
            const auto expected = expectedInputs.expectedPostprocessorVersions.find(dependency.value);
            if (expected != expectedInputs.expectedPostprocessorVersions.end())
                dependency.hashOrVersion = expected->second;
        }
    };
    std::vector<std::string> platforms;
    if (m_context.publishedManifest)
    {
        if (const auto* published = m_context.publishedManifest(guid))
            platforms.push_back(published->targetPlatform);
    }
    else
    {
        for (const auto* record : m_context.artifactDatabase->FindBySource(guid))
        {
            if (record->status == ArtifactRecordStatus::UpToDate && std::find(platforms.begin(), platforms.end(), record->targetPlatform) == platforms.end())
                platforms.push_back(record->targetPlatform);
        }
        if (platforms.empty() && manifestFor(guid, expectedInputs.buildTarget) && m_context.artifactDatabase->FindBySource(guid).empty())
            platforms.push_back(expectedInputs.buildTarget);
    }
    if (platforms.empty())
    {
        AssetVersionInputs inputs;
        inputs.assetHash = source->assetHash;
        inputs.metaHash = source->metaFileHash;
        inputs.buildTarget = expectedInputs.buildTarget;
        inputs.dependsOnBuildTarget = expectedInputs.dependsOnBuildTarget;
        inputs.assetName = source->record.relativePath.generic_string();
        inputs.importerId = source->record.importerId;
        inputs.importerVersion = source->record.importerVersion;
        applyCurrentInputs(inputs);
        return NoMatchState(inputs);
    }

    dependencyStack.push_back(guid);
    AssetState circular;
    bool sawCircular = false;
    AssetVersionInputs currentInputs;
    for (const auto& platform : platforms)
    {
        const auto manifest = manifestFor(guid, platform);
        if (!manifest)
            continue;
        currentInputs = AssetVersionBuilder::InputsFromManifest(
            *manifest, source->assetHash, source->metaFileHash, expectedInputs.dependsOnBuildTarget);

        bool matches = manifest->HasCompleteArtifactDependencies() && manifest->sourceAssetId == guid;
        if (matches && expectedInputs.dependsOnBuildTarget && manifest->targetPlatform != expectedInputs.buildTarget)
            matches = false;
        applyCurrentInputs(currentInputs);
        if (manifest->importerId != currentInputs.importerId || manifest->importerVersion != currentInputs.importerVersion)
            matches = false;
        if (manifest->sourcePath != currentInputs.assetName)
            matches = false;

        bool foundCircular = false;
        if (matches)
        {
            for (const auto& dependency : AssetVersionBuilder::CollectDependencies(*manifest))
            {
                const auto matched = [&](bool ok) {
                    matches = matches && ok;
                    return ok;
                };
                switch (dependency.kind)
                {
                case AssetDependencyKind::SourceFileHash:
                {
                    const bool isMeta = EndsWith(dependency.value, ".meta");
                    const std::string_view path(dependency.value);
                    const auto* entry = recordAtPath(isMeta ? path.substr(0, path.size() - 5) : path);
                    matched(entry && dependency.hashOrVersion == (isMeta ? entry->metaFileHash : entry->assetHash));
                    break;
                }
                case AssetDependencyKind::PathToGuidMapping:
                {
                    const auto expected = NLS::Guid::TryParse(dependency.hashOrVersion);
                    const auto* entry = recordAtPath(dependency.value);
                    matched(entry && expected && entry->record.id.GetGuid() == *expected);
                    break;
                }
                case AssetDependencyKind::PostprocessorVersion:
                {
                    const auto expected = expectedInputs.expectedPostprocessorVersions.find(dependency.value);
                    if (expected != expectedInputs.expectedPostprocessorVersions.end())
                        matched(dependency.hashOrVersion == expected->second);
                    break;
                }
                case AssetDependencyKind::ImporterVersion:
                {
                    matched(dependency.hashOrVersion == std::to_string(currentInputs.importerVersion));
                    break;
                }
                case AssetDependencyKind::BuildTarget:
                {
                    if (expectedInputs.dependsOnBuildTarget)
                        matched(dependency.value == expectedInputs.buildTarget);
                    break;
                }
                case AssetDependencyKind::ImportedArtifact:
                case AssetDependencyKind::PrefabBase:
                case AssetDependencyKind::NestedPrefab:
                case AssetDependencyKind::LocalArtifactReference:
                {
                    const auto depGuid = NLS::Guid::TryParse(dependency.value);
                    if (!depGuid || !depGuid->IsValid())
                    {
                        matches = false;
                        break;
                    }
                    const AssetState depState = MatchAsset(AssetId(*depGuid), dependencyStack);
                    if (depState.kind == AssetStateKind::Circular)
                    {
                        foundCircular = true;
                        matches = false;
                        break;
                    }
                    matched(depState.kind == AssetStateKind::UpToDate);
                    if (matches)
                    {
                        const auto depManifest = manifestFor(AssetId(*depGuid), depState.matchedPlatform);
                        matched(depManifest.has_value());
                        if (matches && dependency.kind != AssetDependencyKind::LocalArtifactReference)
                        {
                            matched(dependency.hashOrVersion.empty() || (depManifest->FindSubAsset(dependency.hashOrVersion) && !depManifest->IsRemovedSubAsset(dependency.hashOrVersion)));
                        }
                        else if (matches)
                        {
                            const auto idText = std::string_view(dependency.hashOrVersion);
                            int64_t localId = 0;
                            const auto parsed = std::from_chars(
                                idText.data(), idText.data() + idText.size(), localId);
                            matched(parsed.ec == std::errc{} && parsed.ptr == idText.data() + idText.size() && localId != 0);
                            if (matches)
                            {
                                const auto matchesLocal = [&](std::string_view key) {
                                    return MakeLocalIdentifierInFile(*depGuid, key) == localId;
                                };
                                bool exists = std::any_of(depManifest->subAssets.begin(), depManifest->subAssets.end(),
                                    [&](const ImportedArtifact& candidate) { return matchesLocal(candidate.subAssetKey); });
                                if (std::any_of(depManifest->removedSubAssets.begin(), depManifest->removedSubAssets.end(), [&](const auto& key)
                                                { return matchesLocal(key); }))
                                {
                                    matches = false;
                                    break;
                                }
                                if (!exists)
                                {
                                    const auto* primary = depManifest->FindPrimaryArtifact();
                                    exists = primary != nullptr &&
                                        (localId == MakeLocalIdentifierInFile(*depGuid) ||
                                            primary->artifactType == ArtifactType::Prefab ||
                                            primary->artifactType == ArtifactType::Scene);
                                }
                                matched(exists);
                            }
                        }
                    }
                    break;
                }
                case AssetDependencyKind::ArtifactBuildInput:
                {
                    const auto separator = dependency.value.find('#');
                    if (separator == std::string::npos)
                    {
                        matches = false;
                        break;
                    }
                    const auto depGuid = NLS::Guid::TryParse(
                        std::string_view(dependency.value).substr(0, separator));
                    if (!depGuid || !depGuid->IsValid())
                    {
                        matches = false;
                        break;
                    }
                    const auto subKey = dependency.value.substr(separator + 1);
                    const auto depState = MatchAsset(AssetId(*depGuid), dependencyStack);
                    if (depState.kind != AssetStateKind::UpToDate)
                    {
                        foundCircular = depState.kind == AssetStateKind::Circular;
                        matches = false;
                        break;
                    }
                    const auto depManifest = manifestFor(AssetId(*depGuid), depState.matchedPlatform);
                    matched(depManifest.has_value());
                    if (matches)
                    {
                        const auto* artifact = subKey.empty() ? depManifest->FindPrimaryArtifact()
                                                              : depManifest->FindSubAsset(subKey);
                        matched(artifact != nullptr && artifact->contentHash == dependency.hashOrVersion);
                    }
                    break;
                }
                default:
                    break;
                }
                if (!matches)
                    break;
            }
        }

        if (matches)
        {
            dependencyStack.pop_back();
            return { AssetStateKind::UpToDate, AssetVersionBuilder::BuildTargetHash(currentInputs), platform };
        }
        if (foundCircular)
        {
            sawCircular = true;
            circular = { AssetStateKind::Circular, AssetVersionBuilder::CircularDependencyHash(), platform };
        }
    }

    dependencyStack.pop_back();
    if (sawCircular)
        return circular;
    return NoMatchState(currentInputs);
}

}
