#pragma once

#include "Assets/AssetThumbnailCache.h"
#include "Engine/Rendering/SceneRendererFactory.h"

namespace NLS::Editor
{
/// @brief Rendering policy shared by thumbnail request identity and offscreen drawing.
struct ThumbnailScenePreview
{
    Engine::ScenePreviewKind purpose = Engine::ScenePreviewKind::None;
    Engine::SceneRendererKind renderer = Engine::SceneRendererKind::Forward;

    /// @brief Configures the surface on a private preview copy.
    /// @param material Material instance owned by the preview.
    void ConfigureMaterialSurface(Render::Material& material) const
    {
        // A standalone decal sphere has no opaque receiver in the G-buffer.
        if (purpose == Engine::ScenePreviewKind::Material && material.IsDecal())
            material.SetSurfaceMode(Render::MaterialSurfaceMode::Transparent);
    }

    /// @brief Checks a submitted thumbnail against the active effects for this view.
    /// @param fingerprint Captured effect fingerprint. Zero denotes other preview types.
    /// @return True if the result still applies.
    [[nodiscard]] bool IsCurrent(uint64_t fingerprint) const
    {
        return fingerprint == 0u || Engine::ResolveScenePreviewEffects(purpose, renderer)->fingerprint == fingerprint;
    }

    /// @brief Identifies the effective path and the version of the preview lighting and output policy.
    /// @param effects Snapshot used for drawing this request.
    /// @return Stable settings suffix for disk and presentation keys.
    [[nodiscard]] std::string Fingerprint(std::shared_ptr<const Engine::ScenePreviewEffects> effects = {}) const
    {
        const auto path = renderer == Engine::SceneRendererKind::Deferred ? "deferred" : "forward";
        if (!effects)
            effects = Engine::ResolveScenePreviewEffects(purpose, renderer);
        return std::string("|scene-preview-v3:") + path + ":transparent:isolated-lights:" + std::to_string(effects->fingerprint);
    }
};

/**
 * @brief Selects the scene path for a thumbnail using the same default as the scene factory.
 * @param kind Requested preview content.
 * @param sceneRenderer Renderer used by shaded scene views.
 * @return View purpose and effective path. Non-scene previews have no scene purpose.
 */
inline ThumbnailScenePreview ResolveThumbnailScenePreview(
    AssetThumbnailKind kind,
    Engine::SceneRendererKind sceneRenderer = Engine::GetDefaultSceneRendererKind())
{
    using Purpose = Engine::ScenePreviewKind;
    Purpose purpose = Purpose::None;
    switch (kind)
    {
        case AssetThumbnailKind::MaterialSphere:
            purpose = Purpose::Material;
            break;
        case AssetThumbnailKind::PrefabPreview:
            purpose = Purpose::Prefab;
            break;
        case AssetThumbnailKind::ModelPreview:
            purpose = Purpose::Mesh;
            break;
        default:
            break;
    }
    return {purpose, Engine::ResolveSceneRendererKind(purpose, sceneRenderer)};
}
} // namespace NLS::Editor
