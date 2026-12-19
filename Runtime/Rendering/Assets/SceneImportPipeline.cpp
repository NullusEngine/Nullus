#include "Rendering/Assets/SceneImportPipeline.h"

#include "Assets/AssetMeta.h"
#include "Rendering/Assets/HlodProxySchema.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace
{
std::string StableSceneKey(const NLS::Render::ImportedScene& scene)
{
    if (!scene.sceneKey.empty())
        return scene.sceneKey;
    if (scene.sourceAssetId.IsValid())
        return scene.sourceAssetId.ToString();
    return "scene";
}

std::string BuildSubAssetKey(
    const NLS::Render::ImportedSceneSubAssetType type,
    const std::string& sourceKey)
{
    return std::string(NLS::Render::ToSubAssetPrefix(type)) + ":" + sourceKey;
}

void AddSubAssets(
    std::vector<NLS::Render::GeneratedSceneSubAsset>& outRecords,
    const NLS::Render::ImportedSceneSubAssetType type,
    const std::vector<NLS::Render::ImportedSceneNamedRecord>& sourceRecords)
{
    for (const auto& sourceRecord : sourceRecords)
    {
        const auto sourceKey = sourceRecord.sourceKey.empty() ? sourceRecord.name : sourceRecord.sourceKey;
        if (sourceKey.empty())
            continue;

        outRecords.push_back({
            type,
            BuildSubAssetKey(type, sourceKey),
            sourceKey,
            sourceRecord.name
        });
    }
}

void AddSubAsset(
    std::vector<NLS::Render::GeneratedSceneSubAsset>& outRecords,
    const NLS::Render::ImportedSceneSubAssetType type,
    const std::string& sourceKey,
    std::string name)
{
    if (sourceKey.empty())
        return;

    outRecords.push_back({
        type,
        BuildSubAssetKey(type, sourceKey),
        sourceKey,
        std::move(name)
    });
}

void AddMeshSubAssets(
    std::vector<NLS::Render::GeneratedSceneSubAsset>& outRecords,
    const NLS::Render::ImportedScene& scene)
{
    std::unordered_set<std::string_view> skinned;
    for (const auto& node : scene.nodes)
        if (!node.skinKey.empty())
            skinned.emplace(node.meshKey);
    for (const auto& mesh : scene.meshes)
    {
        const auto sourceKey = mesh.sourceKey.empty() ? mesh.name : mesh.sourceKey;
        if (sourceKey.empty())
            continue;

        const bool deformed = mesh.morphTargetCount || !mesh.skinKey.empty() || skinned.contains(sourceKey);
        if (mesh.primitives.size() <= 1 || !deformed)
        {
            AddSubAsset(outRecords, NLS::Render::ImportedSceneSubAssetType::Mesh, sourceKey, mesh.name);
            continue;
        }

        for (size_t index = 0u; index < mesh.primitives.size(); ++index)
        {
            AddSubAsset(
                outRecords,
                NLS::Render::ImportedSceneSubAssetType::Mesh,
                NLS::Render::BuildPrimitiveMeshSourceKey(sourceKey, index),
                mesh.name + " Primitive " + std::to_string(index));
            outRecords.back().section = NLS::Render::ImportedMeshSection{sourceKey, static_cast<uint32_t>(index)};
        }
    }
}

}

namespace NLS::Render
{
std::vector<GeneratedSceneSubAsset> GenerateHlodProxySubAssets(
    const std::vector<HlodProxyClusterPlan>& plans)
{
    std::vector<GeneratedSceneSubAsset> records;
    records.reserve(plans.size());
    for (const auto& plan : plans)
    {
        const auto key = BuildHlodProxySubAssetKey(plan.clusterKey);
        records.push_back({
            ImportedSceneSubAssetType::HlodProxy,
            key,
            plan.clusterKey,
            "HLOD Proxy " + plan.clusterKey
        });
    }
    return records;
}

const char* ToSubAssetPrefix(const ImportedSceneSubAssetType type)
{
    switch (type)
    {
    case ImportedSceneSubAssetType::Mesh: return "mesh";
    case ImportedSceneSubAssetType::Material: return "material";
    case ImportedSceneSubAssetType::Texture: return "texture";
    case ImportedSceneSubAssetType::Skeleton: return "skeleton";
    case ImportedSceneSubAssetType::Skin: return "skin";
    case ImportedSceneSubAssetType::SkeletalMesh: return "skinned-mesh";
    case ImportedSceneSubAssetType::AnimationClip: return "animation";
    case ImportedSceneSubAssetType::MorphTarget: return "morph-target";
    case ImportedSceneSubAssetType::Model: return "model";
    case ImportedSceneSubAssetType::Prefab: return "prefab";
    case ImportedSceneSubAssetType::HlodProxy: return "hlod-proxy";
    default: return "unknown";
    }
}

std::string BuildPrimitiveMeshSourceKey(const std::string& meshKey, const size_t primitiveIndex)
{
    return meshKey + "/primitive/" + std::to_string(primitiveIndex);
}

std::optional<std::pair<std::string, size_t>> ParsePrimitiveMeshSourceKey(const std::string& meshKey)
{
    constexpr std::string_view marker = "/primitive/";
    const auto markerOffset = meshKey.rfind(marker);
    if (markerOffset == std::string::npos)
        return std::nullopt;

    const auto parentKey = meshKey.substr(0u, markerOffset);
    const auto indexText = meshKey.substr(markerOffset + marker.size());
    if (parentKey.empty() || indexText.empty())
        return std::nullopt;

    size_t primitiveIndex = 0u;
    for (const char character : indexText)
    {
        if (character < '0' || character > '9')
            return std::nullopt;
        const auto digit = static_cast<size_t>(character - '0');
        if (primitiveIndex > (std::numeric_limits<size_t>::max() - digit) / 10u)
            return std::nullopt;
        primitiveIndex = primitiveIndex * 10u + digit;
    }

    return std::make_pair(parentKey, primitiveIndex);
}

std::vector<GeneratedSceneSubAsset> GenerateSceneSubAssets(
    const ImportedScene& scene,
    const std::vector<HlodProxyClusterPlan>& hlodProxyPlans)
{
    std::vector<GeneratedSceneSubAsset> records;
    records.reserve(
        scene.meshes.size() + scene.materials.size() + scene.textures.size() + scene.skeletons.size() + scene.skins.size() + scene.animations.size() + scene.morphTargets.size() + hlodProxyPlans.size() + 1u);

    AddSubAssets(records, ImportedSceneSubAssetType::AnimationClip, scene.animations);
    AddSubAssets(records, ImportedSceneSubAssetType::Material, scene.materials);
    AddMeshSubAssets(records, scene);
    AddSubAssets(records, ImportedSceneSubAssetType::MorphTarget, scene.morphTargets);
    AddSubAssets(records, ImportedSceneSubAssetType::Skeleton, scene.skeletons);
    AddSubAssets(records, ImportedSceneSubAssetType::Skin, scene.skins);
    AddSubAssets(records, ImportedSceneSubAssetType::Texture, scene.textures);
    if (scene.animationData)
        for (const auto& mesh : scene.animationData->meshes)
            records.push_back({ImportedSceneSubAssetType::SkeletalMesh,"skinned-mesh:"+mesh.id,mesh.id,mesh.name});

    // HLOD proxies are planned from the same hierarchy the prefab builder walks,
    // so the generated prefab always finds the artifact the importer wrote.
    const auto hlodRecords = GenerateHlodProxySubAssets(hlodProxyPlans);

    const auto sceneKey = StableSceneKey(scene);
    records.push_back({
        ImportedSceneSubAssetType::Prefab,
        std::string(ToSubAssetPrefix(ImportedSceneSubAssetType::Prefab)) + ":" + sceneKey,
        sceneKey,
        sceneKey
    });
    records.insert(records.end(), hlodRecords.begin(), hlodRecords.end());

    std::sort(
        records.begin(),
        records.end(),
        [](const GeneratedSceneSubAsset& lhs, const GeneratedSceneSubAsset& rhs)
        {
            return lhs.key < rhs.key;
        });

    return records;
}

std::vector<GeneratedSceneSubAsset> GenerateSceneSubAssets(const ImportedScene& scene)
{
    // Standalone entry point (tests, scripted importers): plan only when proxies
    // are enabled so a disabled scene pays nothing for clustering.
    if (scene.importSettings.generateHlodProxies)
        return GenerateSceneSubAssets(scene, BuildImportedHlodProxyClusterPlans(scene));
    return GenerateSceneSubAssets(scene, {});
}

} // namespace NLS::Render
