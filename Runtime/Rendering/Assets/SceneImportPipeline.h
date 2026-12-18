#pragma once

#include "Rendering/Assets/ImportedScene.h"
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
class IModelParser;
struct ParsedMeshData;
}

namespace NLS::Render
{
enum class SceneModelSourceFormat
{
    Gltf,
    Fbx,
    Obj
};

struct SceneImporterDescriptor
{
    std::string importerId;
    uint32_t importerVersion = 1u;
    std::vector<std::string> extensions;
};

struct ScriptedSceneImportRequest
{
    std::filesystem::path sourcePath;
    NLS::Core::AssetId sourceAssetId;
    std::string sceneKey;
};

struct ScriptedSceneImporterDescriptor
{
    std::string importerId;
    uint32_t importerVersion = 1u;
    std::vector<std::string> extensions;
    std::function<ImportedScene(const ScriptedSceneImportRequest&)> import;
};

class IImportedSceneParserDataProvider
{
public:
    virtual ~IImportedSceneParserDataProvider() = default;

    virtual bool PopulateImportedSceneData(
        const std::filesystem::path& sourcePath,
        SceneModelSourceFormat sourceFormat,
        ImportedScene& scene) = 0;
};

class NLS_RENDER_API SceneImporterRegistry
{
public:
    static SceneImporterRegistry CreateDefault();

    void Register(SceneImporterDescriptor descriptor);
    void RegisterScripted(ScriptedSceneImporterDescriptor descriptor);
    const SceneImporterDescriptor* FindImporterForPath(const std::filesystem::path& sourcePath) const;
    std::optional<ImportedScene> ImportScripted(const ScriptedSceneImportRequest& request) const;

    const std::vector<SceneImporterDescriptor>& GetImporters() const;

private:
    std::vector<SceneImporterDescriptor> m_importers;
    std::vector<ScriptedSceneImporterDescriptor> m_scriptedImporters;
};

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
NLS_RENDER_API ImportedScene ImportGltfSceneJson(
    const std::string& jsonText,
    NLS::Core::AssetId sourceAssetId,
    std::string sceneKey);
NLS_RENDER_API ImportedScene ImportGltfSceneJson(
    const std::string& jsonText,
    NLS::Core::AssetId sourceAssetId,
    std::string sceneKey,
    const SceneImportSettings& settings);
NLS_RENDER_API ImportedScene ImportGltfSceneBytes(
    const std::vector<uint8_t>& sourceBytes,
    NLS::Core::AssetId sourceAssetId,
    std::string sceneKey);
NLS_RENDER_API ImportedScene ImportGltfSceneBytes(
    const std::vector<uint8_t>& sourceBytes,
    NLS::Core::AssetId sourceAssetId,
    std::string sceneKey,
    const SceneImportSettings& settings);
NLS_RENDER_API void ApplySceneImportSettings(ImportedScene& scene);
NLS_RENDER_API void RecordModelGeometryFingerprints(ImportedScene& scene, const std::vector<ParsedMeshData>& meshes);
NLS_RENDER_API bool StabilizeModelSubAssetIdentities(
    ImportedScene& scene,
    const NLS::Core::ArtifactManifest* previous,
    std::string& error,
    std::unordered_map<std::string, std::string>* parserMeshKeys = nullptr,
    uint32_t sourceImporterVersion = UINT32_MAX);
NLS_RENDER_API ImportedScene ImportParserModelScene(
    IModelParser& parser,
    const std::filesystem::path& sourcePath,
    SceneModelSourceFormat sourceFormat,
    NLS::Core::AssetId sourceAssetId,
    std::string sceneKey);
NLS_RENDER_API ImportedScene ImportParsedModelScene(
    const std::vector<ParsedMeshData>& meshes,
    const std::vector<std::string>& materialNames,
    const std::filesystem::path& sourcePath,
    SceneModelSourceFormat sourceFormat,
    NLS::Core::AssetId sourceAssetId,
    std::string sceneKey);
}
