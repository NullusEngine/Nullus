#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
#include <algorithm>
#include <Math/Vector4.h>
#include <Rendering/Resources/Material.h>
#include <Rendering/Debug/SceneDisplayDebug.h>

namespace NLS::Engine
{
/// @brief Selects which scene features a view may include during an isolated preview.
enum class ScenePreviewKind : uint8_t
{
    None,
    Material,
    Prefab,
    Mesh
};

enum class SceneGeometryDrawMode : uint8_t
{
    Shaded,
    Wireframe,
    ShadedWireframe
};

using SceneDisplayDebugMode = Render::SceneDisplayDebugMode;

inline std::string_view GetSceneDebugLightMode(const Render::Material& material)
{
    return material.ResolveShaderForLightMode("SceneDebug") ? std::string_view("SceneDebug") : std::string_view{};
}

struct SceneWireOverlayDescriptor { bool selected = false; };

// Per-view overrides, copied into the frame capture before render-thread work.
// Defaults preserve the normal game and asset-preview rendering paths.
struct SceneRenderOptions
{
    SceneGeometryDrawMode geometryMode = SceneGeometryDrawMode::Shaded;
    SceneDisplayDebugMode debugMode = SceneDisplayDebugMode::None;
    Render::SceneDebugParameters debugParameters;
    bool postProcessing = true;
    // Sorted owner ids, frozen with the view. Never modify the shared scene store.
    std::vector<int32_t> hiddenObjectIds;
    std::vector<int32_t> selectionWireIds;
    bool IsObjectHidden(int32_t id) const
    {
        return std::binary_search(hiddenObjectIds.begin(), hiddenObjectIds.end(), id);
    }
    bool previewLighting = false;
    bool includeParticles = true;
    Maths::Vector4 backgroundColor{0.0f, 0.0f, 0.0f, 0.0f};

    std::optional<Render::ECullFace> forwardCullFace;
    std::shared_ptr<Render::Material> forwardWireMaterial;

    ScenePreviewKind previewKind = ScenePreviewKind::None;

    bool operator==(const SceneRenderOptions&) const = default;
};

inline void ApplySceneGeometryOverrides(const SceneRenderOptions& options,
    Render::MaterialPipelineStateOverrides& overrides)
{
    if (options.geometryMode == SceneGeometryDrawMode::Wireframe) overrides.wireframe = true;
}

inline Render::MaterialPipelineStateOverrides BuildSceneWireframeOverlayOverrides()
{
    Render::MaterialPipelineStateOverrides overrides;
    overrides.wireframe = true;
    overrides.depthTest = true;
    overrides.depthWrite = false;
    overrides.blending = false;
    overrides.depthCompare = Render::EComparaisonAlgorithm::LESS_EQUAL;
    return overrides;
}
}
