#pragma once

#include "ModelData/ImportedScene.h"
#include "Rendering/Assets/HlodProxySchema.h"
#include "RenderDef.h"

#include <filesystem>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace NLS::Render
{
struct ParsedMeshData;
}

namespace NLS::Render
{
NLS_RENDER_API std::vector<GeneratedSceneSubAsset> GenerateSceneSubAssets(const ImportedScene& scene);
// Overload for importers that already planned HLOD clusters. Passing the plans
// avoids recomputing the hierarchy walk a second time for the same import.
NLS_RENDER_API std::vector<GeneratedSceneSubAsset> GenerateSceneSubAssets(
    const ImportedScene& scene,
    const std::vector<HlodProxyClusterPlan>& hlodProxyPlans);
// Proxy sub-asset records for a precomputed cluster plan. Kept separate because
// clustering needs mesh access that GenerateSceneSubAssets does not have.
NLS_RENDER_API std::vector<GeneratedSceneSubAsset> GenerateHlodProxySubAssets(
    const std::vector<HlodProxyClusterPlan>& plans);
NLS_RENDER_API const char* ToSubAssetPrefix(ImportedSceneSubAssetType type);
/**
 * @brief Determine whether deformation data requires individual primitive assets.
 * @param scene Imported source hierarchy.
 * @param mesh Source geometry record.
 * @return True for multi-primitive geometry with independent deformation streams.
 */
NLS_RENDER_API bool RequiresPrimitiveMeshAssets(const ImportedScene& scene, const ImportedSceneNamedRecord& mesh);

NLS_RENDER_API std::string BuildPrimitiveMeshSourceKey(const std::string& meshKey, size_t primitiveIndex);
NLS_RENDER_API std::optional<std::pair<std::string, size_t>> ParsePrimitiveMeshSourceKey(const std::string& meshKey);
NLS_RENDER_API void RecordModelGeometryFingerprints(ImportedScene& scene, const std::vector<ParsedMeshData>& meshes);
NLS_RENDER_API bool StabilizeModelSubAssetIdentities(
    ImportedScene& scene,
    const NLS::Core::ArtifactManifest* previous,
    std::string& error,
    std::unordered_map<std::string, std::string>* parserMeshKeys = nullptr,
    uint32_t sourceImporterVersion = UINT32_MAX);
}
