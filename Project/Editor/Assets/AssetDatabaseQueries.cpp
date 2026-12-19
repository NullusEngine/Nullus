#include "Assets/AssetDatabaseInternal.h"
#include "Assets/AssetDatabase.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <unordered_set>

namespace NLS::Editor
{
namespace
{
std::string ToLower(std::string value)
{
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](const unsigned char character)
        {
            return static_cast<char>(std::tolower(character));
        });
    return value;
}

struct SearchFilter
{
    std::string name;
    std::string type;
    std::string label;
};

SearchFilter ParseSearchFilter(const std::string& filter)
{
    SearchFilter parsed;
    std::stringstream stream(filter);
    std::string token;
    while (stream >> token)
    {
        const auto colon = token.find(':');
        if (colon == std::string::npos)
        {
            parsed.name = ToLower(token);
            continue;
        }

        const auto key = ToLower(token.substr(0u, colon));
        const auto value = ToLower(token.substr(colon + 1u));
        if (key == "name")
            parsed.name = value;
        else if (key == "type")
            parsed.type = value;
        else if (key == "label")
            parsed.label = value;
    }
    return parsed;
}

bool IsPathInSearchFolders(
    const std::string& assetPath,
    const std::vector<std::string>& searchInFolders)
{
    if (searchInFolders.empty())
        return true;

    for (const auto& folder : searchInFolders)
    {
        const auto normalizedFolder = NormalizeEditorAssetPath(folder);
        if (assetPath == normalizedFolder || assetPath.find(normalizedFolder + "/") == 0u)
            return true;
    }
    return false;
}

bool ContainsLower(std::string value, const std::string& needle)
{
    return ToLower(std::move(value)).find(needle) != std::string::npos;
}
} // namespace

bool EditorAssetNamesMatch(const std::string& lhs, const std::string& rhs)
{
    return ToLower(lhs) == ToLower(rhs);
}

std::vector<std::string> SearchEditorAssets(
    const std::vector<EditorAssetRoot>& roots,
    const Core::SourceAssetDBRefreshResult& sources,
    const std::string& filter,
    const std::vector<std::string>& searchInFolders,
    const std::function<std::vector<std::string>(const std::string&)>& readLabels)
{
    const auto parsed = ParseSearchFilter(filter);
    std::vector<std::string> results;

    for (const auto& sourceEntry : sources.records)
    {
        const auto& record = sourceEntry.record;
        const auto editorAssetPath = ToEditorAssetPath(roots, record.absolutePath);
        if (!IsPathInSearchFolders(editorAssetPath, searchInFolders))
            continue;

        if (!parsed.name.empty() && !ContainsLower(std::filesystem::path(editorAssetPath).stem().string(), parsed.name))
        {
            continue;
        }

        if (!parsed.type.empty() && record.assetTypeId.View() != parsed.type)
            continue;

        if (!parsed.label.empty())
        {
            const auto labels = readLabels(editorAssetPath);
            const auto hasLabel = std::any_of(
                labels.begin(),
                labels.end(),
                [&parsed](const std::string& label)
                {
                    return ToLower(label) == parsed.label;
                });
            if (!hasLabel)
                continue;
        }

        results.push_back(editorAssetPath);
    }

    std::sort(results.begin(), results.end());
    return results;
}

std::shared_ptr<const EditorAssetSnapshotIndex> BuildValidatedEditorAssetSnapshotIndex(
    std::vector<EditorAssetSnapshot> assets)
{
    auto snapshotIndex = std::make_shared<EditorAssetSnapshotIndex>();
    snapshotIndex->assets.reserve(assets.size());
    snapshotIndex->assetIndexByCanonicalSourcePath.reserve(assets.size());

    std::vector<std::string> canonicalPaths;
    canonicalPaths.reserve(assets.size());
    std::unordered_map<std::string, size_t> canonicalPathCounts;
    canonicalPathCounts.reserve(assets.size());
    for (const auto& snapshot : assets)
    {
        const auto canonicalPath = NormalizeEditorProjectAssetPath(snapshot.sourceAssetPath);
        canonicalPaths.push_back(canonicalPath);
        if (!canonicalPath.empty())
            ++canonicalPathCounts[canonicalPath];
    }

    bool rejectedSource = false;
    const auto rejectSource = [&](std::string code, std::string context, std::string message)
    {
        rejectedSource = true;
        if (snapshotIndex->diagnostic.code.empty())
        {
            snapshotIndex->diagnostic = {
                std::move(code),
                std::move(context),
                std::move(message)};
        }
    };

    for (size_t inputIndex = 0u; inputIndex < assets.size(); ++inputIndex)
    {
        auto& snapshot = assets[inputIndex];
        const auto& canonicalPath = canonicalPaths[inputIndex];
        if (canonicalPath.empty())
        {
            rejectSource(
                "asset-snapshot-invalid-source-path",
                snapshot.sourceAssetPath,
                "Snapshot source path is not a canonical Assets path.");
            continue;
        }

        if (!snapshot.assetId.IsValid())
        {
            rejectSource(
                "asset-snapshot-invalid-asset-id",
                canonicalPath,
                "Snapshot source asset has an invalid authoritative AssetId.");
            continue;
        }

        std::unordered_set<std::string> subAssetKeys;
        subAssetKeys.reserve(snapshot.subAssets.size());
        bool invalidSubAsset = false;
        for (const auto& subAsset : snapshot.subAssets)
        {
            if (subAsset.subAssetKey.empty())
            {
                rejectSource(
                    "asset-snapshot-empty-sub-asset-key",
                    canonicalPath,
                    "Snapshot source contains a sub-asset with an empty key.");
                invalidSubAsset = true;
                break;
            }
            if (!subAssetKeys.emplace(subAsset.subAssetKey).second)
            {
                rejectSource(
                    "asset-snapshot-duplicate-sub-asset-key",
                    canonicalPath + "#" + subAsset.subAssetKey,
                    "Snapshot source contains a duplicate sub-asset key.");
                invalidSubAsset = true;
                break;
            }
        }
        if (invalidSubAsset)
            continue;

        if (canonicalPathCounts[canonicalPath] > 1u)
        {
            rejectSource(
                "asset-snapshot-duplicate-source-path",
                canonicalPath,
                "Snapshot index contains a duplicate canonical source path.");
            continue;
        }

        snapshot.sourceAssetPath = canonicalPath;
        snapshotIndex->assetIndexByCanonicalSourcePath.emplace(
            canonicalPath,
            snapshotIndex->assets.size());
        snapshotIndex->assets.push_back(std::move(snapshot));
    }

    if (rejectedSource && snapshotIndex->assets.empty())
        snapshotIndex->status = EditorAssetSnapshotStatus::Error;

    return snapshotIndex;
}

const NLS::Core::ArtifactManifest* AssetDatabase::FindPublishedManifest(
    const AssetDatabasePublishedState& state,
    const std::string& assetPath,
    NLS::Core::AssetId assetId)
{
    if (!state.importedAssets)
        return nullptr;
    if (state.sourceAliases && state.sources)
    {
        const auto alias = state.sourceAliases->find(NormalizeEditorAssetPath(assetPath));
        if (alias != state.sourceAliases->end())
        {
            if (const auto* source = state.sources->FindByPath(alias->second))
                assetId = source->id;
        }
    }
    if (state.snapshotIndex)
    {
        const auto& index = *state.snapshotIndex;
        const auto found = index.assetIndexByCanonicalSourcePath.find(NormalizeEditorProjectAssetPath(assetPath));
        if (found != index.assetIndexByCanonicalSourcePath.end() && found->second < index.assets.size())
            assetId = index.assets[found->second].assetId;
    }
    const auto manifest = state.importedAssets->find(assetId);
    if (manifest == state.importedAssets->end())
        return nullptr;
    return &manifest->second.manifest;
}

std::optional<NLS::Core::ArtifactManifest> AssetDatabase::GetPublishedManifest(
    const AssetDatabasePublishedState& state,
    const std::string& assetPath,
    NLS::Core::AssetId assetId)
{
    if (const auto* manifest = FindPublishedManifest(state, assetPath, assetId))
        return *manifest;
    return std::nullopt;
}
} // namespace NLS::Editor
