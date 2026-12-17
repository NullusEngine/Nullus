#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include "Assets/ArtifactLoadTelemetry.h"
#include "Rendering/Assets/MaterialAsset.h"
#include "Rendering/Resources/Material.h"

namespace NLS::Core { struct SerializedFileMetadata; }

namespace NLS::Render
{
/**
 * Handle the Texture creation and destruction
 */
class NLS_RENDER_API MaterialLoader
{
public:
    struct LoadOptions
    {
        bool loadMissingTextures = true;
        bool loadMissingShaders = true;
        bool allowSourceAssetNativeContainer = false;
        std::filesystem::path artifactDatabasePath;
        std::string targetPlatform = "editor";
        // Stable runtime-manifest resolutions. When present, loading requires no
        // source ShaderLab file, source .meta or editor ArtifactDB.
        std::vector<std::string> shaderPassArtifactPaths;
        NLS::Core::ArtifactLoadTelemetryStage shaderPassLoadTelemetryStage =
            NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewPumpMaterialShaderPassLoad;
        std::vector<Shader*> resolvedShaderPasses;
        std::unordered_map<std::string, Texture2D*> resolvedTextures;
        std::unordered_map<std::string, std::shared_ptr<TextureCube>> resolvedCubeTextures;
    };

    /**
     * Disabled constructor
     */
    MaterialLoader() = delete;

    /**
     * Instantiate a material from a file
     * @param p_path
     */
    static Material* Create(const std::string& p_path);
    static Material* Create(const std::string& p_path, const LoadOptions& options);
    static std::shared_ptr<MaterialAsset> ReadArtifact(
        const std::string& path, const LoadOptions& options,
        std::string* error = nullptr, size_t* payloadBytes = nullptr);
    static Material* CreateFromDefinition(
        const std::string& path, const MaterialAsset& asset, const LoadOptions& options);
    static Material* CreateFromSerializedPayload(
        const std::string& p_path,
        const std::string& p_xml,
        const LoadOptions& options, const Core::SerializedFileMetadata* metadata = nullptr);
    static Material* CreateFromAsset(
        const std::string& path, const MaterialAsset& asset,
        const ResolvedMaterialAsset& resolved, const LoadOptions& options,
        const Core::SerializedFileMetadata* metadata = nullptr);
    static std::vector<std::string> ResolveShaderLabPassArtifactPaths(
        const std::string& materialPath,
        const std::string& shaderSourcePath,
        const LoadOptions& options);
    static size_t PreloadShaderLabPassArtifacts(
        const std::string& materialPath,
        const std::string& shaderSourcePath,
        const LoadOptions& options);

    // Result-reporting variants used by editor workflows. The existing void
    // entry points remain for callers that do not need to react to failures.
    static bool TryReload(Material& p_material, const std::string& p_path);
    static bool TryReload(Material& p_material, const std::string& p_path, const LoadOptions& options);

    /**
     * Reload the material using the given file path
     * @param p_material
     * @param p_path
     */
    static void Reload(Material& p_material, const std::string& p_path);
    static void Reload(Material& p_material, const std::string& p_path, const LoadOptions& options);

    /**
     * Save the material to the given path
     * @param p_material
     * @param p_path
     */
    static void Save(Material& p_material, const std::string& p_path);
    static bool TrySave(Material& p_material, const std::string& p_path);

    /**
     * Destroy the given material
     * @param p_material
     */
    static bool Destroy(Material*& p_material);
};
} // namespace NLS::Render
