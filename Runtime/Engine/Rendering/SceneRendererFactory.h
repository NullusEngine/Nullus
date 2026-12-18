#pragma once

#include <memory>

#include "Rendering/BaseSceneRenderer.h"
#include "Rendering/DeferredSceneRenderer.h"
#include "Rendering/ForwardSceneRenderer.h"
#include "Rendering/ScenePreviewEffects.h"
#include "EngineDef.h"

namespace NLS::Engine
{
	enum class NLS_ENGINE_API SceneRendererKind : uint8_t
	{
		Forward,
		Deferred
	};

	inline SceneRendererKind GetDefaultSceneRendererKind()
	{
		return SceneRendererKind::Deferred;
	}

    /**
     * @brief Resolves the renderer for a view. Mesh inspection uses the forward wire overlay.
     * @param preview Purpose of the view.
     * @param sceneRenderer Renderer selected for normal shaded scenes.
     * @return Effective renderer for this view.
     */
    inline SceneRendererKind ResolveSceneRendererKind(
        ScenePreviewKind preview, SceneRendererKind sceneRenderer = GetDefaultSceneRendererKind())
    {
        return preview == ScenePreviewKind::Mesh ? SceneRendererKind::Forward : sceneRenderer;
    }

    /**
     * @brief Builds an isolated view with the scene's own preview lights and transparent output.
     * @param scene Preview scene containing only preview objects and lights.
     * @param preview Purpose of the view.
     * @param effects Snapshot captured when the request was keyed. Defaults to the current scene path.
     * @return Scene descriptor for a background render.
     */
    inline BaseSceneRenderer::SceneDescriptor CreatePreviewSceneDescriptor(Scene& scene, ScenePreviewKind preview, std::shared_ptr<const ScenePreviewEffects> effects = {})
    {
        BaseSceneRenderer::SceneDescriptor descriptor{scene, std::nullopt, nullptr};
        descriptor.includeSkyboxes = false;
        descriptor.suppressHZBOcclusion = true;
        descriptor.suppressLightGridCompute = true;
        descriptor.viewOptions.previewKind = preview;
        descriptor.viewOptions.includeParticles = false;
        descriptor.viewOptions.postProcessing = false;
        if (!effects)
            effects = ResolveScenePreviewEffects(preview, ResolveSceneRendererKind(preview));
        effects->Apply(descriptor.viewOptions);
        descriptor.viewOptions.backgroundColor = {0.0f, 0.0f, 0.0f, 0.0f};
        return descriptor;
    }

    /**
     * @brief Creates a scene renderer with a dedicated lifetime for the target view.
     * @param driver Rendering device owner.
     * @param kind Effective render path for the view.
     * @param deferredOptions Deferred pipeline initialization policy.
     * @return A renderer for the selected path.
     */
    inline std::unique_ptr<BaseSceneRenderer> CreateSceneRenderer(
        NLS::Render::Driver& driver,
        const SceneRendererKind kind = GetDefaultSceneRendererKind(),
        const DeferredSceneRenderer::ConstructionOptions deferredOptions = {})
    {
        switch (kind)
        {
            case SceneRendererKind::Deferred:
                return std::make_unique<DeferredSceneRenderer>(driver, deferredOptions);
            case SceneRendererKind::Forward:
            default:
                return std::make_unique<ForwardSceneRenderer>(driver);
        }
    }
}
