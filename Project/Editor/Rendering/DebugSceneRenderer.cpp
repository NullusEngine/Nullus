#include <Components/CameraComponent.h>
#include <Components/LightComponent.h>
#include <Components/TransformComponent.h>
#include <Rendering/Debug/DebugDrawPass.h>
#include <Rendering/Debug/DebugDrawGeometry.h>
#include <Rendering/Debug/DebugDrawService.h>
#include <Rendering/Buffers/Framebuffer.h>
#include <Rendering/Buffers/UniformBuffer.h>
#include <Rendering/EngineDrawableDescriptor.h>
#include <Rendering/FrameGraph/ExternalResourceBridge.h>
#include <Rendering/FrameGraph/FrameGraphExecutionPlan.h>
#include <Rendering/Geometry/BoundingSphereUtils.h>
#include <Rendering/FrameGraph/SceneRenderGraphBuilder.h>
#include <Rendering/Resources/Shader.h>
#include <Profiling/Profiler.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <Rendering/Settings/GraphicsBackendUtils.h>

#include <Debug/Assertion.h>

#include "Rendering/DebugGameObjectSelectionCollector.h"
#include "Rendering/DebugModelRenderer.h"
#include "Rendering/DebugSceneRenderer.h"
#include "Rendering/SceneGizmoIcons.h"
#include "Rendering/EditorHelperLifecycle.h"
#include "Rendering/EditorIconCommandCache.h"
#include "Rendering/EditorDefaultResources.h"
#include "Rendering/EditorPipelineStatePresets.h"
#include "Rendering/GridRenderPass.h"
#include "Rendering/OutlineRenderer.h"
#include "Rendering/PickingRenderPass.h"
#include "Rendering/SelectionOutlineMaskRenderer.h"
#include "Core/EditorResources.h"
#include "Icons/Generated/IconIds.generated.h"
//#include "Panels/AView.h"
//#include "Panels/GameView.h"
#include "Settings/EditorSettings.h"

#include <Rendering/Context/RenderingThreadSystem.h>

#include "Core/EditorActions.h"
using namespace NLS;
using namespace NLS::Editor;
using namespace Maths;
using namespace NLS::Render;

const Maths::Vector3 kDebugBoundsColor		= { 1.0f, 0.0f, 0.0f };
const Maths::Vector3 kLightVolumeColor		= { 1.0f, 1.0f, 0.0f };
const Maths::Vector3 kColliderColor			= { 0.0f, 1.0f, 0.0f };
const Maths::Vector3 kFrustumColor			= { 1.0f, 1.0f, 1.0f };

const Maths::Vector4 kDefaultOutlineColor{ 0.25f, 0.55f, 1.0f, 1.0f };
const Maths::Vector4 kSelectedOutlineColor{ 1.0f, 0.6f, 0.0f, 1.0f };

constexpr float kDefaultOutlineWidth = 2.5f;
constexpr float kSelectedOutlineWidth = 5.0f;

namespace
{
const EditorDebugDrawSettingsObject& GetViewDebugDrawSettings(const Render::CompositeRenderer& renderer)
{
    using Descriptor = DebugSceneRenderer::DebugSceneDescriptor;
    if (renderer.HasDescriptor<Descriptor>())
        if (const auto& settings = renderer.GetDescriptor<Descriptor>().debugDrawSettings; settings.has_value())
            return *settings;
    return EditorSettings::GetDebugDrawSettingsObject();
}
}

const NLS::Editor::EditorDebugDrawSettingsObject& NLS::Editor::GetSceneViewDebugDrawSettings(
    const Render::CompositeRenderer& renderer)
{
    return GetViewDebugDrawSettings(renderer);
}

bool NLS::Editor::IsSceneObjectHidden(const Render::CompositeRenderer& renderer, NLS::InstanceID id)
{
    using Descriptor = Engine::BaseSceneRenderer::SceneDescriptor;
    return renderer.HasDescriptor<Descriptor>() && renderer.GetDescriptor<Descriptor>().viewOptions.IsObjectHidden(id);
}

uint32_t NLS::Editor::SubmitPrefabDragProxyDebugPrimitives(
    NLS::Render::DebugDrawService& debugDrawService,
    const DebugSceneRenderer::PrefabDragProxyDescriptor& descriptor)
{
    debugDrawService.SetEnabled(true);
    debugDrawService.SetCategoryEnabled(NLS::Render::DebugDrawCategory::General, true);

    const float size = std::max(0.1f, descriptor.size);
    const float halfSize = size * 0.5f;
    uint32_t submitted = 0u;

    NLS::Render::DebugDrawSubmitOptions boxOptions;
    boxOptions.category = NLS::Render::DebugDrawCategory::General;
    boxOptions.style.color = { 0.1f, 0.85f, 1.0f };
    boxOptions.style.lineWidth = 2.0f;
    boxOptions.style.depthMode = NLS::Render::DebugDrawDepthMode::AlwaysOnTop;

    if (NLS::Render::SubmitBox(
            debugDrawService,
            descriptor.position,
            Maths::Quaternion::Identity,
            { size, size, size },
            boxOptions))
    {
        ++submitted;
    }

    NLS::Render::DebugDrawSubmitOptions axisOptions = boxOptions;
    axisOptions.style.lineWidth = 1.5f;
    const auto& center = descriptor.position;
    if (debugDrawService.SubmitLine(
            center + Maths::Vector3 { -halfSize, 0.0f, 0.0f },
            center + Maths::Vector3 { halfSize, 0.0f, 0.0f },
            axisOptions))
    {
        ++submitted;
    }
    if (debugDrawService.SubmitLine(
            center + Maths::Vector3 { 0.0f, -halfSize, 0.0f },
            center + Maths::Vector3 { 0.0f, halfSize, 0.0f },
            axisOptions))
    {
        ++submitted;
    }
    if (debugDrawService.SubmitLine(
            center + Maths::Vector3 { 0.0f, 0.0f, -halfSize },
            center + Maths::Vector3 { 0.0f, 0.0f, halfSize },
            axisOptions))
    {
        ++submitted;
    }

    return submitted;
}

namespace
{
    NLS::Engine::DeferredSceneRenderer::ConstructionOptions MakeEditorDeferredRendererConstructionOptions()
    {
        NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
        return options;
    }

    bool ShouldLogEditorHelperDiagnostics(const NLS::Render::Driver& driver)
    {
        return NLS::Render::DriverRendererAccess::GetDiagnosticsSettings(driver).logRenderDrawPath;
    }

    bool IsDeferredThreadedFramePublishSkipped(const NLS::Render::CompositeRenderer& renderer)
    {
        const auto* deferredRenderer =
            dynamic_cast<const NLS::Engine::DeferredSceneRenderer*>(&renderer);
        return deferredRenderer != nullptr &&
            deferredRenderer->IsThreadedFramePublishSkippedForCurrentFrame();
    }

    std::shared_ptr<NLS::Render::RHITextureView> ResolveDeferredSelectionOutlineDepthView(
        const NLS::Render::CompositeRenderer& renderer)
    {
        const auto* deferredRenderer =
            dynamic_cast<const NLS::Engine::DeferredSceneRenderer*>(&renderer);
        return deferredRenderer != nullptr
            ? deferredRenderer->GetDeferredPreparedSceneDepthViewForEditorHelpers()
            : nullptr;
    }

	std::vector<NLS::Render::ThreadedRenderScenePassMetadata> BuildDebugDeferredThreadedPassMetadata(
		const uint64_t helperVisibleCount,
        const bool includeGridPass,
        const bool includeCameraPass,
        const bool includeLightPass,
        const std::vector<NLS::Render::ThreadedRenderScenePassMetadata>& selectionOutlineMetadata,
        const bool includePickingPass)
	{
		std::vector<NLS::Render::ThreadedRenderScenePassMetadata> metadata;
		metadata.reserve(
            (includeGridPass ? 1u : 0u) +
            (includeCameraPass ? 1u : 0u) +
            (includeLightPass ? 1u : 0u) +
            selectionOutlineMetadata.size() +
            1u +
            (includePickingPass ? 1u : 0u));

        if (includeGridPass)
        {
            NLS::Render::ThreadedRenderScenePassMetadata gridMetadata;
            gridMetadata.commandKind = NLS::Render::RenderPassCommandKind::Helper;
            gridMetadata.role = NLS::Render::ThreadedRenderScenePassRole::Helper;
            gridMetadata.queueType = NLS::Render::QueueType::Graphics;
            gridMetadata.queueDependencyPolicy = NLS::Render::QueueDependencyPolicy::Previous;
            gridMetadata.visibleDrawCountContribution = 1u;
            NLS::Render::SetThreadedRenderScenePassGraphPassName(
                gridMetadata,
                "EditorGridPass");
            metadata.push_back(std::move(gridMetadata));
        }

        if (includeCameraPass)
        {
            NLS::Render::ThreadedRenderScenePassMetadata cameraMetadata;
            cameraMetadata.commandKind = NLS::Render::RenderPassCommandKind::Helper;
            cameraMetadata.role = NLS::Render::ThreadedRenderScenePassRole::Helper;
            cameraMetadata.queueType = NLS::Render::QueueType::Graphics;
            cameraMetadata.queueDependencyPolicy = NLS::Render::QueueDependencyPolicy::Previous;
            cameraMetadata.visibleDrawCountContribution = 1u;
            NLS::Render::SetThreadedRenderScenePassGraphPassName(
                cameraMetadata,
                "EditorDebugCamerasPass");
            metadata.push_back(std::move(cameraMetadata));
        }

        if (includeLightPass)
        {
            NLS::Render::ThreadedRenderScenePassMetadata lightMetadata;
            lightMetadata.commandKind = NLS::Render::RenderPassCommandKind::Helper;
            lightMetadata.role = NLS::Render::ThreadedRenderScenePassRole::Helper;
            lightMetadata.queueType = NLS::Render::QueueType::Graphics;
            lightMetadata.queueDependencyPolicy = NLS::Render::QueueDependencyPolicy::Previous;
            lightMetadata.visibleDrawCountContribution = 1u;
            NLS::Render::SetThreadedRenderScenePassGraphPassName(
                lightMetadata,
                "EditorDebugLightsPass");
            metadata.push_back(std::move(lightMetadata));
        }

        metadata.insert(
            metadata.end(),
            selectionOutlineMetadata.begin(),
            selectionOutlineMetadata.end());

		NLS::Render::ThreadedRenderScenePassMetadata helperMetadata;
		helperMetadata.commandKind = NLS::Render::RenderPassCommandKind::Helper;
		helperMetadata.role = NLS::Render::ThreadedRenderScenePassRole::Helper;
		helperMetadata.queueType = NLS::Render::QueueType::Graphics;
		helperMetadata.queueDependencyPolicy = NLS::Render::QueueDependencyPolicy::Previous;
		helperMetadata.visibleDrawCountContribution = helperVisibleCount;
		NLS::Render::SetThreadedRenderScenePassGraphPassName(
			helperMetadata,
			"EditorHelperPass");
		metadata.push_back(std::move(helperMetadata));

        if (includePickingPass)
        {
            NLS::Render::ThreadedRenderScenePassMetadata pickingMetadata;
            pickingMetadata.commandKind = NLS::Render::RenderPassCommandKind::Helper;
            pickingMetadata.role = NLS::Render::ThreadedRenderScenePassRole::Auxiliary;
            pickingMetadata.executionMode = NLS::Render::ThreadedRenderScenePassExecutionMode::Recorded;
            pickingMetadata.queueType = NLS::Render::QueueType::Graphics;
            pickingMetadata.queueDependencyPolicy = NLS::Render::QueueDependencyPolicy::Previous;
            pickingMetadata.visibleDrawCountContribution = 0u;
            pickingMetadata.propagatesColorOutput = false;
            pickingMetadata.propagatesDepthOutput = false;
            NLS::Render::SetThreadedRenderScenePassGraphPassName(
                pickingMetadata,
                "EditorPickingPass");
            metadata.push_back(std::move(pickingMetadata));
        }

		return metadata;
	}

	std::vector<NLS::Render::RenderPassCommandInput> BuildDebugDeferredAppendedPassInputs(
        std::optional<NLS::Render::RenderPassCommandInput> gridPassInput,
        std::optional<NLS::Render::RenderPassCommandInput> cameraPassInput,
        std::optional<NLS::Render::RenderPassCommandInput> lightPassInput,
        std::vector<NLS::Render::RenderPassCommandInput> selectionOutlinePassInputs,
        std::optional<NLS::Render::RenderPassCommandInput> pickingPassInput)
	{
		std::vector<NLS::Render::RenderPassCommandInput> passInputs;
		passInputs.reserve(
            (gridPassInput.has_value() ? 1u : 0u) +
            (cameraPassInput.has_value() ? 1u : 0u) +
            (lightPassInput.has_value() ? 1u : 0u) +
            selectionOutlinePassInputs.size() +
            (pickingPassInput.has_value() ? 1u : 0u));

        if (gridPassInput.has_value())
            passInputs.push_back(std::move(*gridPassInput));

        if (cameraPassInput.has_value())
            passInputs.push_back(std::move(*cameraPassInput));

        if (lightPassInput.has_value())
            passInputs.push_back(std::move(*lightPassInput));

        for (auto& selectionPassInput : selectionOutlinePassInputs)
            passInputs.push_back(std::move(selectionPassInput));

        if (pickingPassInput.has_value())
            passInputs.push_back(std::move(*pickingPassInput));

		return passInputs;
	}

	bool IsEditorDebugPassEnabled(const char* /*name*/)
	{
		// Debug passes are controlled via EditorSettings, not command-line diagnostics
		// This function is kept for potential future use
		return true;
	}

	bool ShouldDisableEditorGridPass()
	{
		return NLS::Render::GetThreadDiagnosticsSettings().editorDisableGridPass;
	}

	bool ShouldDisableDebugCamerasPass()
	{
		return NLS::Render::GetThreadDiagnosticsSettings().editorDisableDebugCamerasPass;
	}

	bool ShouldDisableDebugLightsPass()
	{
		return NLS::Render::GetThreadDiagnosticsSettings().editorDisableDebugLightsPass;
	}

	bool ShouldDisableDebugGameObjectPass()
	{
		return NLS::Render::GetThreadDiagnosticsSettings().editorDisableDebugGameObjectPass;
	}

	bool ShouldDisableDebugDrawPass()
	{
		return NLS::Render::GetThreadDiagnosticsSettings().editorDisableDebugDrawPass;
	}

	bool ShouldDisablePickingPass()
	{
		return NLS::Render::GetThreadDiagnosticsSettings().editorDisablePickingPass;
	}

    constexpr const char* kLegacyEditorSelectionPassName = "EditorSelectionPass";
}

Maths::Matrix4 CalculateCameraModelMatrix(Engine::GameObject& p_actor)
{
	auto translation = Matrix4::Translation(p_actor.GetTransform()->GetWorldPosition());
    auto rotation = Quaternion::ToMatrix4(p_actor.GetTransform()->GetWorldRotation());
	return translation * rotation;
}

void CaptureEditorIcon(
    DebugModelRenderer& renderer,
    const Render::PipelineState& pso,
    Render::Mesh& mesh,
    Render::Material& material,
    const Maths::Matrix4& model,
    std::vector<Render::RecordedDrawCommandInput>& commands,
    bool immutable)
{
    const auto count = commands.size();
    renderer.CaptureMeshDrawCommandsWithSingleMaterial(pso, mesh, material, model, commands, immutable);
    // Allocation pressure must preserve the draw even when an immutable snapshot
    // cannot be made. Store() rejects the ordinary frame-slot binding.
    if (immutable && commands.size() == count)
        renderer.CaptureMeshDrawCommandsWithSingleMaterial(pso, mesh, material, model, commands);
}

std::optional<std::string> GetLightTypeTextureName(Render::ELightType type)
{

	switch (type)
	{
	case ELightType::POINT: return std::string(SceneLightPoint.value);
	case ELightType::SPOT: return std::string(SceneLightSpot.value);
	case ELightType::DIRECTIONAL: return std::string(SceneLightDirectional.value);
	case ELightType::AMBIENT_BOX: return std::string(SceneLightAmbientBox.value);
	case ELightType::AMBIENT_SPHERE: return std::string(SceneLightAmbientSphere.value);
	}

	return std::nullopt;
}

class DebugCamerasRenderPass : public Render::ARenderPass
{
public:
	DebugCamerasRenderPass(Render::CompositeRenderer& p_renderer)
        : Render::ARenderPass(p_renderer)
        , m_debugModelRenderer(p_renderer)
	{
		m_cameraMaterial.SetShader(EDITOR_CONTEXT(editorResources)->GetShader("DebugLitColor"));
		m_cameraMaterial.Set("u_Diffuse", Vector4(0.0f, 0.3f, 0.7f, 1.0f));
	}

    bool ManagesOwnRenderPass() const override { return true; }

    const std::optional<NLS::Render::RenderPassCommandInput>& GetPreparedThreadedPassInput() const
    {
        return m_preparedThreadedPassInput;
    }

    std::optional<NLS::Render::RenderPassCommandInput> ConsumePreparedThreadedPassInput()
    {
        auto passInput = std::move(m_preparedThreadedPassInput);
        m_preparedThreadedPassInput.reset();
        return passInput;
    }

protected:
    void OnBeginFrame(const NLS::Render::FrameDescriptor&) override
    {
        m_preparedThreadedPassInput.reset();
    }

	virtual void Draw(Render::PipelineState p_pso) override
	{
        const auto& debugSettings = GetViewDebugDrawSettings(m_renderer);
        if (!debugSettings.debugDrawEnabled || !debugSettings.debugDrawCameraIcons)
            return;

        p_pso = CreateEditorCameraIconPipelineState(p_pso);
		auto& sceneDescriptor = m_renderer.GetDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>();
        if (sceneDescriptor.scene.GetFastAccessComponents().cameras.empty())
            return;
        const auto& frame = m_renderer.GetFrameDescriptor();
        m_cameraDepthFramebuffer.Resize(frame.renderWidth, frame.renderHeight);
        const auto depthView = m_cameraDepthFramebuffer.GetOrCreateExplicitDepthStencilView("EditorCameraIconDepthView");
        if (depthView == nullptr)
            return;
        if (NLS::Render::DriverRendererAccess::IsThreadedRenderingEnabled(m_renderer.GetDriver()))
        {
            m_preparedThreadedPassInput = BuildThreadedPassInput(sceneDescriptor.scene, p_pso, depthView);
            return;
        }

        const bool startedRenderPass = m_renderer.BeginOutputRenderPass(
            frame.renderWidth, frame.renderHeight, false, true, false, depthView, true);
        if (!startedRenderPass)
            return;

		for (auto camera : sceneDescriptor.scene.GetFastAccessComponents().cameras)
		{
            auto actor = camera->gameobject();

			if (actor->IsActive() && !IsSceneObjectHidden(m_renderer, actor->GetInstanceID()))
			{
				auto& mesh = *EDITOR_CONTEXT(editorResources)->GetMesh("Camera");
				auto modelMatrix = CalculateCameraModelMatrix(*actor);
            const auto& iconSettings = GetViewDebugDrawSettings(m_renderer);
            const auto& frame = m_renderer.GetFrameDescriptor();
            const auto icon = ComputeSceneIconPresentation(*frame.camera,
                                                           actor->GetTransform()->GetWorldPosition(),
                                                           frame.renderHeight,
                                                           EDITOR_CONTEXT(editorResources)->GetMesh("Camera")->GetBounds().size.y,
                                                           iconSettings.lightBillboardScale,
                                                           iconSettings.icons3D,
                                                           iconSettings.fadeGizmos,
                                                           2.0f,
                                                           iconSettings.gizmoFadeSize);
            if (icon.opacity <= 0.0f) continue;
            modelMatrix = modelMatrix * Maths::Matrix4::Scaling(Maths::Vector3(icon.scale, icon.scale, icon.scale));

				m_debugModelRenderer.DrawMeshWithSingleMaterial(p_pso, mesh, m_cameraMaterial, modelMatrix);
			}
		}
        m_renderer.EndOutputRenderPass(startedRenderPass);
	}

private:
    std::optional<NLS::Render::RenderPassCommandInput> BuildThreadedPassInput(
        Engine::Scene& scene,
        Render::PipelineState pso,
        const std::shared_ptr<NLS::Render::RHITextureView>& depthView)
    {
        auto* cameraMesh = EDITOR_CONTEXT(editorResources)->GetMesh("Camera");
        if (cameraMesh == nullptr)
        {
            if (ShouldLogEditorHelperDiagnostics(m_renderer.GetDriver()))
                NLS_LOG_INFO("[EditorDebugCamerasPass] threaded input skipped: Camera mesh unavailable");
            return std::nullopt;
        }

        const auto& frameDescriptor = m_renderer.GetFrameDescriptor();
        NLS::Render::RenderPassCommandInput passInput;
        passInput.kind = NLS::Render::RenderPassCommandKind::Helper;
        passInput.debugName = "EditorDebugCamerasPass";
        passInput.queueType = NLS::Render::QueueType::Graphics;
        passInput.queueDependencyPolicy = NLS::Render::QueueDependencyPolicy::Previous;
        passInput.requiresFrameData = true;
        passInput.requiresObjectData = true;
        passInput.targetsSwapchain = NLS::Render::FrameTargetsSwapchain(frameDescriptor);
        passInput.renderWidth = frameDescriptor.renderWidth;
        passInput.renderHeight = frameDescriptor.renderHeight;
        passInput.usesColorAttachment = true;
        passInput.usesDepthStencilAttachment = true;
        passInput.clearDepth = true;
        passInput.writesDepthStencilAttachment = true;
        passInput.depthStencilAttachmentView = depthView;
        NLS::Render::TextureResourceAccess depthAccess;
        depthAccess.texture = depthView->GetTexture();
        depthAccess.subresourceRange = depthView->GetDesc().subresourceRange;
        depthAccess.mode = NLS::Render::ResourceAccessMode::Write;
        depthAccess.state = NLS::Render::ResourceState::DepthWrite;
        depthAccess.stages = NLS::Render::PipelineStageMask::DepthStencil;
        depthAccess.access = NLS::Render::AccessMask::DepthStencilRead |
            NLS::Render::AccessMask::DepthStencilWrite;
        passInput.textureResourceAccesses.push_back(std::move(depthAccess));

        const auto& iconSettings = GetViewDebugDrawSettings(m_renderer);
        const auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(m_renderer.GetDriver());
        const auto makeCacheKey = [&]() -> std::optional<EditorIconCommandCacheKey>
        {
            return BuildEditorIconCommandCacheKey(scene, *cameraMesh, m_cameraMaterial,
                pso, frameDescriptor, device ? device->GetCacheIdentity() : 0u,
                scene.GetFastAccessComponents().cameras.size(), iconSettings.lightBillboardScale,
                iconSettings.icons3D, iconSettings.fadeGizmos,
                m_renderer.GetDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>().viewOptions.hiddenObjectIds);
        };
        const auto cacheKey = makeCacheKey();
        if (!m_commandCache.Replay(cacheKey, m_renderer.GetFrameObjectBindingProvider(), passInput.recordedDrawCommands))
        {
            std::optional<NLS::Render::ScopedUniformBufferSnapshotBatch> snapshots;
            if (cacheKey) snapshots.emplace();
            for (auto camera : scene.GetFastAccessComponents().cameras)
            {
                auto* actor = camera != nullptr ? camera->gameobject() : nullptr;
                if (actor == nullptr || !actor->IsActive() || IsSceneObjectHidden(m_renderer, actor->GetInstanceID()))
                    continue;

                auto modelMatrix = CalculateCameraModelMatrix(*actor);
                const auto& frame = m_renderer.GetFrameDescriptor();
                const auto icon = ComputeSceneIconPresentation(*frame.camera,
                                                               actor->GetTransform()->GetWorldPosition(),
                                                               frame.renderHeight,
                                                               cameraMesh->GetBounds().size.y,
                                                               iconSettings.lightBillboardScale,
                                                               iconSettings.icons3D,
                                                               iconSettings.fadeGizmos,
                                                               2.0f,
                                                               iconSettings.gizmoFadeSize);
                if (icon.opacity <= 0.0f) continue;
                modelMatrix = modelMatrix * Maths::Matrix4::Scaling(Maths::Vector3(icon.scale, icon.scale, icon.scale));
                CaptureEditorIcon(m_debugModelRenderer, pso, *cameraMesh, m_cameraMaterial,
                    modelMatrix, passInput.recordedDrawCommands, cacheKey.has_value());
            }
            m_commandCache.Store(makeCacheKey(), passInput.recordedDrawCommands);
        }

        passInput.drawCount = static_cast<uint64_t>(passInput.recordedDrawCommands.size());
        if (passInput.drawCount == 0u)
        {
            if (ShouldLogEditorHelperDiagnostics(m_renderer.GetDriver()))
            {
                NLS_LOG_INFO(
                    "[EditorDebugCamerasPass] threaded input skipped: captured draw count is zero sceneCameraCount=" +
                    std::to_string(scene.GetFastAccessComponents().cameras.size()));
            }
            return std::nullopt;
        }

        if (ShouldLogEditorHelperDiagnostics(m_renderer.GetDriver()))
        {
            NLS_LOG_INFO(
                "[EditorDebugCamerasPass] threaded input captured drawCount=" +
                std::to_string(passInput.drawCount) +
                " sceneCameraCount=" +
                std::to_string(scene.GetFastAccessComponents().cameras.size()));
        }

        return passInput;
    }

    DebugModelRenderer m_debugModelRenderer;
    NLS::Render::Material m_cameraMaterial;
    NLS::Render::Framebuffer m_cameraDepthFramebuffer;
    std::optional<NLS::Render::RenderPassCommandInput> m_preparedThreadedPassInput;
    EditorIconCommandCache m_commandCache;
};

class DebugLightsRenderPass : public Render::ARenderPass
{
public:
	DebugLightsRenderPass(Render::CompositeRenderer& p_renderer)
        : Render::ARenderPass(p_renderer)
        , m_debugModelRenderer(p_renderer)
	{
		m_lightMaterial.SetShader(EDITOR_CONTEXT(editorResources)->GetShader("Billboard"));
		m_lightMaterial.Set("u_Diffuse", Vector4(1.f, 1.f, 0.5f, 0.5f));
		m_lightMaterial.Set("u_TextureTiling", Vector2(1.0f, 1.0f));
		m_lightMaterial.Set("u_TextureOffset", Vector2(0.0f, 0.0f));
		m_lightMaterial.SetBlendable(true);
	}

    const std::optional<NLS::Render::RenderPassCommandInput>& GetPreparedThreadedPassInput() const
    {
        return m_preparedThreadedPassInput;
    }

    std::optional<NLS::Render::RenderPassCommandInput> ConsumePreparedThreadedPassInput()
    {
        auto passInput = std::move(m_preparedThreadedPassInput);
        m_preparedThreadedPassInput.reset();
        return passInput;
    }

protected:
    void OnBeginFrame(const NLS::Render::FrameDescriptor&) override
    {
        m_preparedThreadedPassInput.reset();
    }

	virtual void Draw(Render::PipelineState p_pso) override
	{
        const auto& debugSettings = GetViewDebugDrawSettings(m_renderer);
        if (!debugSettings.debugDrawEnabled || !debugSettings.debugDrawLightIcons)
            return;

		auto& sceneDescriptor = m_renderer.GetDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>();
		p_pso = CreateEditorTransparentOverlayPipelineState(p_pso);

		m_lightMaterial.Set<float>("u_Scale", debugSettings.lightBillboardScale * 0.1f);
        if (NLS::Render::DriverRendererAccess::IsThreadedRenderingEnabled(m_renderer.GetDriver()))
        {
            m_preparedThreadedPassInput = BuildThreadedPassInput(sceneDescriptor.scene, p_pso);
            return;
        }

		for (auto light : sceneDescriptor.scene.GetFastAccessComponents().lights)
		{
			auto actor = light->gameobject();

			if (actor->IsActive() && !IsSceneObjectHidden(m_renderer, actor->GetInstanceID()))
			{
				auto& mesh = *EDITOR_CONTEXT(editorResources)->GetMesh("Vertical_Plane");
                auto modelMatrix = Maths::Matrix4::Translation(actor->GetTransform()->GetWorldPosition());

				auto lightTypeTextureName = GetLightTypeTextureName(light->GetData()->type);

				auto lightTexture =
					lightTypeTextureName ?
					EDITOR_CONTEXT(editorResources)->GetTexture(lightTypeTextureName.value()) :
					nullptr;

				const auto& iconSettings = GetViewDebugDrawSettings(m_renderer);
                const auto& frame = m_renderer.GetFrameDescriptor();
                const auto icon = ComputeSceneIconPresentation(*frame.camera,
                                                               actor->GetTransform()->GetWorldPosition(),
                                                               frame.renderHeight,
                                                               EDITOR_CONTEXT(editorResources)->GetMesh("Vertical_Plane")->GetBounds().size.y,
                                                               iconSettings.lightBillboardScale,
                                                               iconSettings.icons3D,
                                                               iconSettings.fadeGizmos,
                                                               0.1f,
                                                               iconSettings.gizmoFadeSize);
                if (icon.opacity <= 0.0f) continue;
                m_lightMaterial.Set<float>("u_Scale", ComputeLightBillboardShaderScale(
                    *frame.camera, actor->GetTransform()->GetWorldPosition(), icon, iconSettings.icons3D));
                const auto& lightColor = light->GetColor();
				m_lightMaterial.Set<Render::Texture2D*>("u_DiffuseMap", lightTexture);
				m_lightMaterial.Set<Maths::Vector4>("u_Diffuse", Maths::Vector4(lightColor.x, lightColor.y, lightColor.z, 0.75f * icon.opacity));

				m_debugModelRenderer.DrawMeshWithSingleMaterial(p_pso, mesh, m_lightMaterial, modelMatrix);
			}
		}
	}

private:
    std::optional<NLS::Render::RenderPassCommandInput> BuildThreadedPassInput(
        Engine::Scene& scene,
        Render::PipelineState pso)
    {
        auto* lightMesh = EDITOR_CONTEXT(editorResources)->GetMesh("Vertical_Plane");
        if (lightMesh == nullptr)
        {
            if (ShouldLogEditorHelperDiagnostics(m_renderer.GetDriver()))
                NLS_LOG_INFO("[EditorDebugLightsPass] threaded input skipped: Vertical_Plane mesh unavailable");
            return std::nullopt;
        }

        const auto& frameDescriptor = m_renderer.GetFrameDescriptor();
        NLS::Render::RenderPassCommandInput passInput;
        passInput.kind = NLS::Render::RenderPassCommandKind::Helper;
        passInput.debugName = "EditorDebugLightsPass";
        passInput.queueType = NLS::Render::QueueType::Graphics;
        passInput.queueDependencyPolicy = NLS::Render::QueueDependencyPolicy::Previous;
        passInput.requiresFrameData = true;
        passInput.requiresObjectData = true;
        passInput.targetsSwapchain = NLS::Render::FrameTargetsSwapchain(frameDescriptor);
        passInput.renderWidth = frameDescriptor.renderWidth;
        passInput.renderHeight = frameDescriptor.renderHeight;
        passInput.usesColorAttachment = true;
        passInput.usesDepthStencilAttachment = true;

        const auto& iconSettings = GetViewDebugDrawSettings(m_renderer);
        const auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(m_renderer.GetDriver());
        const auto makeCacheKey = [&]() -> std::optional<EditorIconCommandCacheKey>
        {
            // Built-in icon textures can be reloaded without a scene mutation.
            // Stamp every light-icon resource, including types absent last frame.
            if (!iconSettings.icons3D || iconSettings.fadeGizmos ||
                scene.GetFastAccessComponents().lights.size() > kMaxCachedEditorIconCommands)
                return std::nullopt;
            std::array<Render::Texture2D*, 5u> iconTextures{};
            const std::array types { Render::ELightType::POINT, Render::ELightType::SPOT,
                Render::ELightType::DIRECTIONAL, Render::ELightType::AMBIENT_BOX,
                Render::ELightType::AMBIENT_SPHERE };
            for (size_t i = 0u; i < types.size(); ++i)
                iconTextures[i] = EDITOR_CONTEXT(editorResources)->GetTexture(*GetLightTypeTextureName(types[i]));
            return BuildEditorIconCommandCacheKey(scene, *lightMesh, m_lightMaterial,
                pso, frameDescriptor, device ? device->GetCacheIdentity() : 0u,
                scene.GetFastAccessComponents().lights.size(), iconSettings.lightBillboardScale,
                iconSettings.icons3D, iconSettings.fadeGizmos,
                m_renderer.GetDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>().viewOptions.hiddenObjectIds,
                iconTextures);
        };
        const auto cacheKey = makeCacheKey();
        if (!m_commandCache.Replay(cacheKey, m_renderer.GetFrameObjectBindingProvider(), passInput.recordedDrawCommands))
        {
            std::optional<NLS::Render::ScopedUniformBufferSnapshotBatch> snapshots;
            if (cacheKey) snapshots.emplace();
            for (auto light : scene.GetFastAccessComponents().lights)
            {
                auto* actor = light != nullptr ? light->gameobject() : nullptr;
                if (actor == nullptr || !actor->IsActive() || IsSceneObjectHidden(m_renderer, actor->GetInstanceID()))
                    continue;

                auto lightTypeTextureName = GetLightTypeTextureName(light->GetData()->type);
                auto lightTexture =
                    lightTypeTextureName ?
                    EDITOR_CONTEXT(editorResources)->GetTexture(lightTypeTextureName.value()) :
                    nullptr;
                const auto& iconSettings = GetViewDebugDrawSettings(m_renderer);
                const auto& frame = m_renderer.GetFrameDescriptor();
                const auto icon = ComputeSceneIconPresentation(*frame.camera,
                                                               actor->GetTransform()->GetWorldPosition(),
                                                               frame.renderHeight,
                                                               EDITOR_CONTEXT(editorResources)->GetMesh("Vertical_Plane")->GetBounds().size.y,
                                                               iconSettings.lightBillboardScale,
                                                               iconSettings.icons3D,
                                                               iconSettings.fadeGizmos,
                                                               0.1f,
                                                               iconSettings.gizmoFadeSize);
                if (icon.opacity <= 0.0f) continue;
                m_lightMaterial.Set<float>("u_Scale", ComputeLightBillboardShaderScale(
                    *frame.camera, actor->GetTransform()->GetWorldPosition(), icon, iconSettings.icons3D));
                const auto& lightColor = light->GetColor();
                m_lightMaterial.Set<Render::Texture2D*>("u_DiffuseMap", lightTexture);
                m_lightMaterial.Set<Maths::Vector4>("u_Diffuse", Maths::Vector4(lightColor.x, lightColor.y, lightColor.z, 0.75f * icon.opacity));

                auto modelMatrix = Maths::Matrix4::Translation(actor->GetTransform()->GetWorldPosition());
                CaptureEditorIcon(m_debugModelRenderer, pso, *lightMesh, m_lightMaterial,
                    modelMatrix, passInput.recordedDrawCommands, cacheKey.has_value());
            }

            m_commandCache.Store(makeCacheKey(), passInput.recordedDrawCommands);
        }

        passInput.drawCount = static_cast<uint64_t>(passInput.recordedDrawCommands.size());
        if (passInput.drawCount == 0u)
        {
            if (ShouldLogEditorHelperDiagnostics(m_renderer.GetDriver()))
            {
                NLS_LOG_INFO(
                    "[EditorDebugLightsPass] threaded input skipped: captured draw count is zero sceneLightCount=" +
                    std::to_string(scene.GetFastAccessComponents().lights.size()));
            }
            return std::nullopt;
        }

        if (ShouldLogEditorHelperDiagnostics(m_renderer.GetDriver()))
        {
            NLS_LOG_INFO(
                "[EditorDebugLightsPass] threaded input captured drawCount=" +
                std::to_string(passInput.drawCount) +
                " sceneLightCount=" +
                std::to_string(scene.GetFastAccessComponents().lights.size()));
        }

        return passInput;
    }

    DebugModelRenderer m_debugModelRenderer;
    NLS::Render::Material m_lightMaterial;
    std::optional<NLS::Render::RenderPassCommandInput> m_preparedThreadedPassInput;
    EditorIconCommandCache m_commandCache;
};

class DebugGameObjectRenderPass : public Render::ARenderPass
{
public:
	DebugGameObjectRenderPass(Render::CompositeRenderer& p_renderer)
        : Render::ARenderPass(p_renderer)
        , m_debugModelRenderer(p_renderer)
	{
	}

    const std::vector<NLS::Render::RenderPassCommandInput>& GetPreparedThreadedPassInputs() const
    {
        return m_preparedThreadedPassInputs;
    }

    const std::vector<NLS::Render::ThreadedRenderScenePassMetadata>& GetPreparedThreadedPassMetadata() const
    {
        return m_preparedThreadedPassMetadata;
    }

    std::vector<NLS::Render::RenderPassCommandInput> ConsumePreparedThreadedPassInputs()
    {
        auto passInputs = std::move(m_preparedThreadedPassInputs);
        m_preparedThreadedPassInputs.clear();
        m_preparedThreadedPassMetadata.clear();
        return passInputs;
    }

    void CommitPendingSelectionOutlineMaskCache(uint64_t publishedFrameId)
    {
        if (m_selectionOutlineMaskRenderer != nullptr)
            m_selectionOutlineMaskRenderer->CommitPendingCachedMask(publishedFrameId);
    }

    void DiscardPendingSelectionOutlineMaskCache()
    {
        if (m_selectionOutlineMaskRenderer != nullptr)
            m_selectionOutlineMaskRenderer->DiscardPendingCachedMask();
    }

    bool ManagesOwnRenderPass() const override { return true; }

protected:
    void OnBeginFrame(const NLS::Render::FrameDescriptor&) override
    {
        m_preparedThreadedPassInputs.clear();
        m_preparedThreadedPassMetadata.clear();
    }

    virtual void Draw(Render::PipelineState p_pso) override
    {
        if (!m_renderer.HasDescriptor<DebugSceneRenderer::DebugSceneDescriptor>())
            return;

        auto& debugSceneDescriptor = m_renderer.GetDescriptor<DebugSceneRenderer::DebugSceneDescriptor>();
        auto selectedGameObjects = debugSceneDescriptor.selectedGameObjects;
        if (selectedGameObjects.empty() && debugSceneDescriptor.selectedGameObject)
            selectedGameObjects.push_back(debugSceneDescriptor.selectedGameObject);
        std::erase_if(selectedGameObjects, [this](const auto* object) { return !object || IsSceneObjectHidden(m_renderer, object->GetInstanceID()); });
        auto* selectedGameObject = selectedGameObjects.empty() ? nullptr : selectedGameObjects.front();
        const auto* prefabDragProxy = debugSceneDescriptor.prefabDragProxy.has_value()
            ? &*debugSceneDescriptor.prefabDragProxy
            : nullptr;

        if (selectedGameObject == nullptr)
        {
            if (prefabDragProxy != nullptr)
            {
                SubmitPrefabDragProxyDebugPrimitives(
                    GetDebugDrawService(),
                    *prefabDragProxy);
            }
            return;
        }

        const bool usesThreadedRendering =
            NLS::Render::DriverRendererAccess::IsThreadedRenderingEnabled(m_renderer.GetDriver());
        if (usesThreadedRendering && IsDeferredThreadedFramePublishSkipped(m_renderer))
        {
            if (ShouldLogEditorHelperDiagnostics(m_renderer.GetDriver()))
            {
                NLS_LOG_INFO(
                    "[DebugSceneRenderer] selected-object debug skipped: deferred threaded frame publish unavailable");
            }
            return;
        }

		if (OutlineRenderer::ShouldIncludeInThreadedFrame(true, selectedGameObject))
		{
            const auto& debugSettings = GetViewDebugDrawSettings(m_renderer);
            const auto& debugDrawItems = PrepareDebugGameObjectDebugDrawItems(selectedGameObjects, debugSettings);
            ApplyDebugDrawSettings(debugSettings);
            if (prefabDragProxy != nullptr)
            {
                SubmitPrefabDragProxyDebugPrimitives(
                    GetDebugDrawService(),
                    *prefabDragProxy);
            }
            if (ShouldSubmitDebugGameObjectElements(debugSettings))
            {
                NLS_PROFILE_NAMED_SCOPE("DebugGameObject::DrawDebugElements");
                DrawGameObjectDebugElements(debugDrawItems, debugSettings);
            }

            if (!debugSceneDescriptor.showSelectionOutline) return;

            if (usesThreadedRendering)
            {
                auto selectionOutlineOutput = BuildThreadedPassInput(
                    *selectedGameObject,
                    debugSceneDescriptor,
                    p_pso,
                    debugDrawItems);
                m_preparedThreadedPassMetadata = std::move(selectionOutlineOutput.metadata);
                m_preparedThreadedPassInputs = std::move(selectionOutlineOutput.passInputs);
                return;
            }

            if (!GetOutlineRenderer().PrepareOutlineDrawItems(debugDrawItems))
                return;

            const auto& frameDescriptor = m_renderer.GetFrameDescriptor();
            const bool startedRenderPass = m_renderer.BeginOutputRenderPass(
                frameDescriptor.renderWidth,
                frameDescriptor.renderHeight,
                false,
                false,
                false);
            if (!startedRenderPass)
                return;

            GetOutlineRenderer().DrawPreparedOutline(kSelectedOutlineColor, kSelectedOutlineWidth);
            m_renderer.EndOutputRenderPass(startedRenderPass);
			}
		}

    static bool ShouldSubmitDebugGameObjectElements(
        const EditorDebugDrawSettingsObject& debugSettings)
    {
        return debugSettings.debugDrawEnabled &&
            (debugSettings.debugDrawBounds ||
                debugSettings.debugDrawCamera ||
                debugSettings.debugDrawLighting);
    }

	void DrawGameObjectDebugElements(
        const DebugGameObjectDebugDrawItems& debugDrawItems,
        const EditorDebugDrawSettingsObject& debugSettings)
	{
        /* Render selected mesh bounds */
        if (debugSettings.debugDrawBounds)
        {
            for (const auto& item : debugDrawItems.selectionMeshItems)
                DrawMeshBounds(item);
        }

        /* Render camera component outline */
        if (debugSettings.debugDrawCamera)
        {
            for (const auto& cameraItem : debugDrawItems.cameras)
            {
                auto* cameraComponent = cameraItem.cameraComponent;
                if (cameraComponent != nullptr)
                    DrawCameraFrustum(*cameraComponent);
            }
        }

// 			/* Render the actor collider */
// 			if (p_actor.GetComponent<Engine::CPhysicalObject>())
// 			{
// 				DrawGameObjectCollider(p_actor);
// 			}

        /* Render the actor ambient light */
        if (debugSettings.debugDrawLighting)
        {
            for (auto* light : debugDrawItems.lights)
            {
                if (light != nullptr)
                    DrawLightVolume(*light);
            }
        }
	}

	void DrawFrustumLines(
		const Maths::Vector3& pos,
		const Maths::Vector3& forward,
		const float nearPlane,
		const float farPlane,
		const Maths::Vector3& a,
		const Maths::Vector3& b,
		const Maths::Vector3& c,
		const Maths::Vector3& d,
		const Maths::Vector3& e,
		const Maths::Vector3& f,
		const Maths::Vector3& g,
		const Maths::Vector3& h
	)
	{
		Render::DebugDrawSubmitOptions options;
		options.category = Render::DebugDrawCategory::Camera;
		options.style.color = kFrustumColor;
		options.style.lineWidth = 1.0f;
		options.style.depthMode = Render::DebugDrawDepthMode::AlwaysOnTop;

		const std::array<Vector3, 8u> corners = {
			pos + forward * nearPlane + a,
			pos + forward * nearPlane + b,
			pos + forward * nearPlane + c,
			pos + forward * nearPlane + d,
			pos + forward * farPlane + e,
			pos + forward * farPlane + f,
			pos + forward * farPlane + g,
			pos + forward * farPlane + h
		};

		Render::SubmitFrustum(GetDebugDrawService(), corners, options);
	}

	void DrawCameraPerspectiveFrustum(std::pair<uint16_t, uint16_t>& p_size, Engine::CameraComponent& p_camera)
	{
		const auto& owner = *p_camera.gameobject();
		auto& camera = *p_camera.GetCamera();

		const auto& cameraPos = owner.GetTransform()->GetWorldPosition();
        const auto& cameraRotation = owner.GetTransform()->GetWorldRotation();
        const auto& cameraForward = owner.GetTransform()->GetWorldForward();

		camera.CacheMatrices(p_size.first, p_size.second); // TODO: We shouldn't cache matrices mid air, we could use another function to get the matrices/calculate
		const auto proj = Matrix4::Transpose(camera.GetProjectionMatrix());
		const auto nearPlane = camera.GetNear();
		const auto farPlane = camera.GetFar();

		const auto nLeft = nearPlane * (proj.data[2] - 1.0f) / proj.data[0];
		const auto nRight = nearPlane * (1.0f + proj.data[2]) / proj.data[0];
		const auto nTop = nearPlane * (1.0f + proj.data[6]) / proj.data[5];
		const auto nBottom = nearPlane * (proj.data[6] - 1.0f) / proj.data[5];

		const auto fLeft = farPlane * (proj.data[2] - 1.0f) / proj.data[0];
		const auto fRight = farPlane * (1.0f + proj.data[2]) / proj.data[0];
		const auto fTop = farPlane * (1.0f + proj.data[6]) / proj.data[5];
		const auto fBottom = farPlane * (proj.data[6] - 1.0f) / proj.data[5];

		auto a = cameraRotation * Vector3{ nLeft, nTop, 0 };
		auto b = cameraRotation * Vector3{ nRight, nTop, 0 };
		auto c = cameraRotation * Vector3{ nLeft, nBottom, 0 };
		auto d = cameraRotation * Vector3{ nRight, nBottom, 0 };
		auto e = cameraRotation * Vector3{ fLeft, fTop, 0 };
		auto f = cameraRotation * Vector3{ fRight, fTop, 0 };
		auto g = cameraRotation * Vector3{ fLeft, fBottom, 0 };
		auto h = cameraRotation * Vector3{ fRight, fBottom, 0 };

		DrawFrustumLines(cameraPos, cameraForward, nearPlane, farPlane, a, b, c, d, e, f, g, h);
	}

	void DrawCameraOrthographicFrustum(std::pair<uint16_t, uint16_t>& p_size, Engine::CameraComponent& p_camera)
	{
		auto& owner = *p_camera.gameobject();
		auto& camera = *p_camera.GetCamera();
		const auto ratio = p_size.first / static_cast<float>(p_size.second);

		const auto& cameraPos = owner.GetTransform()->GetWorldPosition();
        const auto& cameraRotation = owner.GetTransform()->GetWorldRotation();
        const auto& cameraForward = owner.GetTransform()->GetWorldForward();

		const auto nearPlane = camera.GetNear();
		const auto farPlane = camera.GetFar();
		const auto size = p_camera.GetSize();

		const auto right = ratio * size;
		const auto left = -right;
		const auto top = size;
		const auto bottom = -top;

		const auto a = cameraRotation * Vector3{ left, top, 0 };
		const auto b = cameraRotation * Vector3{ right, top, 0 };
		const auto c = cameraRotation * Vector3{ left, bottom, 0 };
		const auto d = cameraRotation * Vector3{ right, bottom, 0 };

		DrawFrustumLines(cameraPos, cameraForward, nearPlane, farPlane, a, b, c, d, a, b, c, d);
	}

	void DrawCameraFrustum(Engine::CameraComponent& p_camera)
	{
		const auto& frameDescriptor = m_renderer.GetFrameDescriptor();
		std::pair<uint16_t, uint16_t> viewSize = {
			frameDescriptor.renderWidth != 0 ? frameDescriptor.renderWidth : 16,
			frameDescriptor.renderHeight != 0 ? frameDescriptor.renderHeight : 9
		};

		switch (p_camera.GetProjectionMode())
		{
		case Render::EProjectionMode::ORTHOGRAPHIC:
			DrawCameraOrthographicFrustum(viewSize, p_camera);
			break;

		case Render::EProjectionMode::PERSPECTIVE:
			DrawCameraPerspectiveFrustum(viewSize, p_camera);
			break;
		}
	}

	void DrawGameObjectCollider(Engine::GameObject& p_actor)
	{
// 		using namespace NLS::Engine;
// 		using namespace OvPhysics::Entities;
// 
// 		auto pso = m_renderer.CreatePipelineState();
// 		pso.depthTest = false;
// 
// 		/* Draw the box collider if any */
// 		if (auto boxColliderComponent = p_actor.GetComponent<Engine::CPhysicalBox>(); boxColliderComponent)
// 		{
// 			SubmitBox(
// 				pso,
// 				p_actor.transform.GetWorldPosition(),
// 				p_actor.transform.GetWorldRotation(),
// 				boxColliderComponent->GetSize() * p_actor.transform.GetWorldScale(),
// 				Maths::Vector3{ 0.f, 1.f, 0.f },
// 				1.0f
// 			);
// 		}
// 
// 		/* Draw the sphere collider if any */
// 		if (auto sphereColliderComponent = p_actor.GetComponent<Engine::CPhysicalSphere>(); sphereColliderComponent)
// 		{
// 			Vector3 actorScale = p_actor.transform.GetWorldScale();
// 			float radius = sphereColliderComponent->GetRadius() * std::max(std::max(std::max(actorScale.x, actorScale.y), actorScale.z), 0.0f);
// 
// 			SubmitSphere(
// 				pso,
// 				p_actor.transform.GetWorldPosition(),
// 				p_actor.transform.GetWorldRotation(),
// 				radius,
// 				Maths::Vector3{ 0.f, 1.f, 0.f },
// 				1.0f
// 			);
// 		}
// 
// 		/* Draw the capsule collider if any */
// 		if (auto capsuleColliderComponent = p_actor.GetComponent<Engine::CPhysicalCapsule>(); capsuleColliderComponent)
// 		{
// 			Vector3 actorScale = p_actor.transform.GetWorldScale();
// 			float radius = abs(capsuleColliderComponent->GetRadius() * std::max(std::max(actorScale.x, actorScale.z), 0.f));
// 			float height = abs(capsuleColliderComponent->GetHeight() * actorScale.y);
// 
// 			SubmitCapsule(
// 				pso,
// 				p_actor.transform.GetWorldPosition(),
// 				p_actor.transform.GetWorldRotation(),
// 				radius,
// 				height,
// 				Maths::Vector3{ 0.f, 1.f, 0.f },
// 				1.0f
// 			);
// 		}
	}

	void DrawLightVolume(Engine::LightComponent& p_light)
	{
		Render::DebugDrawSubmitOptions options;
		options.category = Render::DebugDrawCategory::Lighting;
		options.style.color = kLightVolumeColor;
		options.style.lineWidth = 1.0f;
		options.style.depthMode = Render::DebugDrawDepthMode::AlwaysOnTop;

		Render::SubmitLightVolume(GetDebugDrawService(), *p_light.GetData(), options);
	}

	void DrawMeshBounds(const DebugGameObjectDebugDrawItems::SelectionMeshItem& item)
	{
        if (item.meshRenderer == nullptr || item.mesh == nullptr)
            return;

        const auto& bounds = item.mesh->GetBounds();
        const auto center = Render::TransformPoint(item.worldMatrix, bounds.center);
        const auto halfExtents = Maths::Vector3{
            std::abs(bounds.size.x * item.worldScale.x),
            std::abs(bounds.size.y * item.worldScale.y),
            std::abs(bounds.size.z * item.worldScale.z)
        } * 0.5f;

		SubmitBox(
			center,
			item.worldRotation,
			halfExtents,
			kDebugBoundsColor,
			1.0f,
			Render::DebugDrawCategory::Bounds
		);
	}

private:
    const DebugGameObjectDebugDrawItems& PrepareDebugGameObjectDebugDrawItems(
        std::span<Engine::GameObject* const> selectedGameObjects,
        const EditorDebugDrawSettingsObject& debugSettings)
    {
        NLS_PROFILE_NAMED_SCOPE("DebugGameObject::CollectSelectedItems");
        CollectSelectedDebugGameObjectsDebugDrawItems(
            selectedGameObjects,
            m_debugDrawScratchItems,
            true,
            debugSettings.debugDrawLighting,
            {
                NLS::Engine::LayerMask(0xFFFFFFFFu),
                m_renderer.GetFrameDescriptor().camera != nullptr
                    ? m_renderer.GetFrameDescriptor().camera->GetGeometryFrustum()
                    : nullptr,
                true,
                m_renderer.GetDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>().viewOptions.hiddenObjectIds
            });
        return m_debugDrawScratchItems;
    }

	void ApplyDebugDrawSettings(const EditorDebugDrawSettingsObject& debugSettings)
	{
		auto& debugDrawService = GetDebugDrawService();
		debugDrawService.SetEnabled(debugSettings.debugDrawEnabled);
		debugDrawService.SetCategoryEnabled(Render::DebugDrawCategory::Grid, debugSettings.debugDrawGrid);
		debugDrawService.SetCategoryEnabled(Render::DebugDrawCategory::Bounds, debugSettings.debugDrawBounds);
		debugDrawService.SetCategoryEnabled(Render::DebugDrawCategory::Camera, debugSettings.debugDrawCamera);
		debugDrawService.SetCategoryEnabled(Render::DebugDrawCategory::Lighting, debugSettings.debugDrawLighting);
	}

    Render::DebugDrawService& GetDebugDrawService()
    {
        auto* debugDrawService = m_renderer.GetDebugDrawService();
        NLS_ASSERT(debugDrawService != nullptr, "Cannot find DebugDrawService attached to this renderer");
        return *debugDrawService;
    }

    OutlineRenderer& GetOutlineRenderer()
    {
        if (m_outlineRenderer == nullptr)
            m_outlineRenderer = std::make_unique<OutlineRenderer>(m_renderer, m_debugModelRenderer);
        return *m_outlineRenderer;
    }

    SelectionOutlineMaskRenderer& GetSelectionOutlineMaskRenderer()
    {
        if (m_selectionOutlineMaskRenderer == nullptr)
            m_selectionOutlineMaskRenderer = std::make_unique<SelectionOutlineMaskRenderer>(m_renderer);
        return *m_selectionOutlineMaskRenderer;
    }

    void SubmitLine(
        const Maths::Vector3& start,
        const Maths::Vector3& end,
        const Maths::Vector3& color,
        const float lineWidth = 1.0f,
		const Render::DebugDrawCategory category = Render::DebugDrawCategory::General)
    {
		Render::DebugDrawSubmitOptions options;
		options.category = category;
		options.style.color = color;
		options.style.lineWidth = lineWidth;
        GetDebugDrawService().SubmitLine(start, end, options);
    }

    void SubmitBox(
        const Maths::Vector3& position,
        const Maths::Quaternion& rotation,
        const Maths::Vector3& size,
        const Maths::Vector3& color,
        const float lineWidth = 1.0f,
		const Render::DebugDrawCategory category = Render::DebugDrawCategory::General)
    {
		Render::DebugDrawSubmitOptions options;
		options.category = category;
		options.style.color = color;
		options.style.lineWidth = lineWidth;
        Render::SubmitBox(GetDebugDrawService(), position, rotation, size, options);
    }

    void SubmitSphere(
        const Maths::Vector3& position,
        const Maths::Quaternion& rotation,
        const float radius,
        const Maths::Vector3& color,
        const float lineWidth = 1.0f,
		const Render::DebugDrawCategory category = Render::DebugDrawCategory::General)
    {
		Render::DebugDrawSubmitOptions options;
		options.category = category;
		options.style.color = color;
		options.style.lineWidth = lineWidth;
        Render::SubmitSphere(GetDebugDrawService(), position, rotation, radius, options);
    }

    void SubmitCapsule(
        const Maths::Vector3& position,
        const Maths::Quaternion& rotation,
        const float radius,
        const float height,
        const Maths::Vector3& color,
        const float lineWidth = 1.0f,
		const Render::DebugDrawCategory category = Render::DebugDrawCategory::General)
    {
		Render::DebugDrawSubmitOptions options;
		options.category = category;
		options.style.color = color;
		options.style.lineWidth = lineWidth;
        Render::SubmitCapsule(GetDebugDrawService(), position, rotation, radius, height, options);
    }

    SelectionOutlinePreparedOutput BuildThreadedPassInput(
        Engine::GameObject& selectedGameObject,
        const DebugSceneRenderer::DebugSceneDescriptor& debugSceneDescriptor,
        NLS::Render::PipelineState p_pso,
        const DebugGameObjectDebugDrawItems& debugDrawItems)
    {
        NLS_PROFILE_NAMED_SCOPE("DebugGameObject::BuildThreadedPassInput");

        if (IsDeferredThreadedFramePublishSkipped(m_renderer))
            return {};

        auto* frameObjectBindingProvider = m_renderer.GetFrameObjectBindingProvider();
        const bool hadPreparedFrameReservationBeforeSelection =
            frameObjectBindingProvider != nullptr &&
            frameObjectBindingProvider->HasReservedPreparedFrameResources();
        const auto releaseSelectionOwnedPreparedFrameReservation =
            [frameObjectBindingProvider, hadPreparedFrameReservationBeforeSelection]()
        {
            if (frameObjectBindingProvider != nullptr &&
                !hadPreparedFrameReservationBeforeSelection &&
                frameObjectBindingProvider->HasReservedPreparedFrameResources())
            {
                frameObjectBindingProvider->ReleaseReservedPreparedFrameResources();
            }
        };

        const auto selectionOutlineDepthView = ResolveDeferredSelectionOutlineDepthView(m_renderer);
        if (selectionOutlineDepthView == nullptr)
        {
            releaseSelectionOwnedPreparedFrameReservation();

            SelectionOutlinePreparedOutput missingDepthOutput;
            missingDepthOutput.selectedItemCount =
                static_cast<uint64_t>(debugDrawItems.selectionMeshItems.size() + debugDrawItems.cameras.size());
            if (missingDepthOutput.selectedItemCount > 0u)
            {
                missingDepthOutput.fallbackDecision = {
                    SelectionOutlineFallbackReason::MissingSceneDepth,
                    missingDepthOutput.selectedItemCount
                };
            }
            return missingDepthOutput;
        }

        auto maskOutput = GetSelectionOutlineMaskRenderer().BuildPreparedOutput(
            debugDrawItems,
            kDefaultOutlineColor,
            kSelectedOutlineColor,
            p_pso,
            selectionOutlineDepthView);
        if (maskOutput.HasScreenSpacePasses())
            return maskOutput;

        if (!maskOutput.fallbackDecision.has_value())
        {
            releaseSelectionOwnedPreparedFrameReservation();
            return maskOutput;
        }

        if (ShouldLogEditorHelperDiagnostics(m_renderer.GetDriver()))
        {
            NLS_LOG_INFO(
                "[DebugSceneRenderer] Selection outline screen-space fallback reason=" +
                    std::string(SelectionOutlineFallbackReasonToString(maskOutput.fallbackDecision->reason)) +
                " selectedItems=" +
                std::to_string(maskOutput.fallbackDecision->selectedItemCount));
        }
        if (ResolveSelectionOutlineFallbackAction(maskOutput.fallbackDecision->reason) !=
            SelectionOutlineFallbackAction::LegacyShell)
        {
            releaseSelectionOwnedPreparedFrameReservation();
            return maskOutput;
        }
        if (!SelectionOutlineLegacyShellFallbackIsAttachmentCompatible(
                m_renderer.GetFrameDescriptor(),
                selectionOutlineDepthView))
        {
            if (ShouldLogEditorHelperDiagnostics(m_renderer.GetDriver()))
            {
                NLS_LOG_INFO(
                    "[DebugSceneRenderer] Selection outline legacy fallback skipped because current color/depth attachments are not extent/sample-count compatible.");
            }
            releaseSelectionOwnedPreparedFrameReservation();
            return maskOutput;
        }

        NLS::Render::RenderPassCommandInput passInput;
        const auto& frameDescriptor = m_renderer.GetFrameDescriptor();
        passInput.kind = NLS::Render::RenderPassCommandKind::Helper;
        passInput.debugName = kLegacyEditorSelectionPassName;
        passInput.queueType = NLS::Render::QueueType::Graphics;
        passInput.queueDependencyPolicy = NLS::Render::QueueDependencyPolicy::Previous;
        passInput.requiresFrameData = true;
        passInput.requiresObjectData = true;
        passInput.targetsSwapchain = NLS::Render::FrameTargetsSwapchain(frameDescriptor);
        passInput.renderWidth = frameDescriptor.renderWidth;
        passInput.renderHeight = frameDescriptor.renderHeight;
        passInput.usesColorAttachment = true;
        passInput.usesDepthStencilAttachment = true;
        passInput.writesDepthStencilAttachment = true;

        GetOutlineRenderer().CaptureOutlineDrawCommands(
            debugDrawItems,
            kSelectedOutlineColor,
            kSelectedOutlineWidth,
            passInput.recordedDrawCommands);

        passInput.drawCount = static_cast<uint64_t>(passInput.recordedDrawCommands.size());
        if (passInput.drawCount == 0u)
        {
            releaseSelectionOwnedPreparedFrameReservation();
            return maskOutput;
        }

        maskOutput.passInputs.push_back(std::move(passInput));
        maskOutput.metadata.clear();
        maskOutput.metadata.push_back(
            BuildSelectionOutlineLegacyShellMetadata(maskOutput.passInputs.back()));
        return maskOutput;
    }

private:
    DebugModelRenderer m_debugModelRenderer;
    std::unique_ptr<OutlineRenderer> m_outlineRenderer;
    std::unique_ptr<SelectionOutlineMaskRenderer> m_selectionOutlineMaskRenderer;
    DebugGameObjectDebugDrawItems m_debugDrawScratchItems;
    std::vector<NLS::Render::RenderPassCommandInput> m_preparedThreadedPassInputs;
    std::vector<NLS::Render::ThreadedRenderScenePassMetadata> m_preparedThreadedPassMetadata;
};

DebugSceneRenderer::DebugSceneRenderer(NLS::Render::Driver& p_driver) :
		Engine::DeferredSceneRenderer(p_driver, MakeEditorDeferredRendererConstructionOptions())
{
    const auto passBegin = std::chrono::steady_clock::now();
    auto logPassStep = [last = passBegin](const char* stepName) mutable
    {
        const auto now = std::chrono::steady_clock::now();
        NLS_LOG_INFO(
            std::string("[Startup] SceneView pass ") + stepName + " elapsedMs=" +
            std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count()));
        last = now;
    };

    SetDebugDrawService(std::make_unique<NLS::Render::DebugDrawService>());

    auto& gridPass = AddPass<GridRenderPass>("Grid", NLS::Render::ERenderPassOrder::Transparent + 1);
    gridPass.SetEnabled(!ShouldDisableEditorGridPass());
    logPassStep("Grid");

    auto& debugCamerasPass = AddPass<DebugCamerasRenderPass>("Debug Cameras", NLS::Render::ERenderPassOrder::Transparent + 1);
    debugCamerasPass.SetEnabled(!ShouldDisableDebugCamerasPass());
    logPassStep("DebugCameras");

    auto& debugLightsPass = AddPass<DebugLightsRenderPass>("Debug Lights", NLS::Render::ERenderPassOrder::Transparent + 2);
    debugLightsPass.SetEnabled(!ShouldDisableDebugLightsPass());
    logPassStep("DebugLights");

    auto& debugGameObjectPass = AddPass<DebugGameObjectRenderPass>("Debug GameObject", NLS::Render::ERenderPassOrder::Transparent + 3);
    debugGameObjectPass.SetEnabled(!ShouldDisableDebugGameObjectPass());
    logPassStep("DebugGameObject");
    auto& debugDrawPass = AddPass<NLS::Render::DebugDrawPass>("Debug Draw", NLS::Render::ERenderPassOrder::Transparent + 4);
    debugDrawPass.SetEnabled(!ShouldDisableDebugDrawPass());
    logPassStep("DebugDraw");
    auto& pickingPass = AddPass<PickingRenderPass>("Picking", NLS::Render::ERenderPassOrder::PostProcessing + 1);
    pickingPass.SetEnabled(!ShouldDisablePickingPass());
    logPassStep("Picking");
}

void DebugSceneRenderer::OnThreadedFramePublished(const uint64_t publishedFrameId)
{
    Engine::DeferredSceneRenderer::OnThreadedFramePublished(publishedFrameId);
    GetPass<DebugGameObjectRenderPass>("Debug GameObject").CommitPendingSelectionOutlineMaskCache(publishedFrameId);
}

void DebugSceneRenderer::OnThreadedFramePublishFailed()
{
    GetPass<DebugGameObjectRenderPass>("Debug GameObject").DiscardPendingSelectionOutlineMaskCache();
    GetPass<PickingRenderPass>("Picking").DiscardUnpublishedPickingFrame();
    Engine::DeferredSceneRenderer::OnThreadedFramePublishFailed();
}

uint64_t DebugSceneRenderer::CountEditorHelperDraws() const
{
    if (!HasDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>())
        return 0u;

    const auto& scene = GetDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>().scene;
    const bool gridPassEnabled = !ShouldDisableEditorGridPass();
    const bool cameraPassEnabled = !ShouldDisableDebugCamerasPass();
    const bool lightPassEnabled = !ShouldDisableDebugLightsPass();
    const bool gameObjectPassEnabled = !ShouldDisableDebugGameObjectPass();
    const bool debugDrawPassEnabled = !ShouldDisableDebugDrawPass();

    ThreadedEditorHelperState helperState;
    helperState.gridPassEnabled = gridPassEnabled;
    helperState.cameraPassEnabled = cameraPassEnabled;
    helperState.lightPassEnabled = lightPassEnabled;
    helperState.gameObjectPassEnabled = gameObjectPassEnabled;
    helperState.debugDrawPassEnabled = debugDrawPassEnabled;
    const auto& debugSettings = GetViewDebugDrawSettings(*this);
    helperState.debugDrawEnabled = debugSettings.debugDrawEnabled;
    helperState.debugDrawCamera = debugSettings.debugDrawCameraIcons;
    helperState.debugDrawLighting = debugSettings.debugDrawLightIcons;
    helperState.gridEnabled = GridRenderPass::ShouldIncludeInThreadedFrame(
        gridPassEnabled,
        HasDescriptor<GridRenderPass::GridDescriptor>(),
        debugSettings.debugDrawEnabled,
        debugSettings.debugDrawGrid);
    helperState.sceneCameraCount = static_cast<uint64_t>(scene.GetFastAccessComponents().cameras.size());
    helperState.sceneLightCount = static_cast<uint64_t>(scene.GetFastAccessComponents().lights.size());
    if (HasDescriptor<DebugSceneDescriptor>())
    {
        const auto* previewScene = GetDescriptor<DebugSceneDescriptor>().previewScene;
        if (previewScene != nullptr)
        {
            helperState.sceneCameraCount += static_cast<uint64_t>(previewScene->GetFastAccessComponents().cameras.size());
            helperState.sceneLightCount += static_cast<uint64_t>(previewScene->GetFastAccessComponents().lights.size());
        }
        const auto& selection = GetDescriptor<DebugSceneDescriptor>();
        const auto* selectedGameObject = !selection.selectedGameObjects.empty() ? selection.selectedGameObjects.front() : selection.selectedGameObject;
        helperState.hasSelectedGameObject =
            !IsThreadedFramePublishSkippedForCurrentFrame() &&
            GetDescriptor<DebugSceneDescriptor>().showSelectionOutline &&
            OutlineRenderer::ShouldIncludeInThreadedFrame(gameObjectPassEnabled, selectedGameObject);
    }

    if (const auto* debugDrawService = GetDebugDrawService(); debugDrawService != nullptr)
        helperState.hasVisibleDebugDrawPrimitives = debugDrawService->HasVisiblePrimitives();

    return CountThreadedEditorHelperPasses(helperState);
}

std::vector<DebugSceneRenderer::CullingOverlayItem>
DebugSceneRenderer::BuildCullingOverlayItems(
    const NLS::Render::RenderSceneBuildData& snapshot) const
{
    return BuildDebugSceneCullingOverlayItems(
        snapshot,
        m_cullingOverlayOptions);
}

std::vector<DebugSceneRenderer::CullingOverlayItem>
NLS::Editor::BuildDebugSceneCullingOverlayItems(
    const NLS::Render::RenderSceneBuildData& snapshot,
    const DebugSceneRenderer::CullingOverlayOptions& options)
{
    std::vector<DebugSceneRenderer::CullingOverlayItem> items;
    if (!options.enabled || options.maxItems == 0u)
        return items;

    const auto& cullSnapshot = snapshot.largeSceneCullReasonSnapshot;
    items.reserve(static_cast<size_t>(std::min<uint64_t>(
        cullSnapshot.entries.size(),
        options.maxItems)));
    for (const auto& entry : cullSnapshot.entries)
    {
        if (entry.visible && !options.includeVisiblePrimitives)
            continue;

        items.push_back({
            entry.sceneId,
            entry.primitiveIndex,
            entry.primitiveGeneration,
            entry.reason,
            entry.visible
        });
        if (items.size() >= options.maxItems)
            break;
    }
    return items;
}

void DebugSceneRenderer::SetCullingOverlayOptions(
    const CullingOverlayOptions& options)
{
    m_cullingOverlayOptions = options;
}

const DebugSceneRenderer::CullingOverlayOptions&
DebugSceneRenderer::GetCullingOverlayOptions() const
{
    return m_cullingOverlayOptions;
}

bool DebugSceneRenderer::ShouldPublishCullReasonDebugSnapshots() const
{
    return ShouldPublishDebugSceneCullReasonSnapshots(m_cullingOverlayOptions);
}

uint64_t DebugSceneRenderer::GetCullReasonDebugSnapshotMaxEntries() const
{
    return m_cullingOverlayOptions.enabled ? m_cullingOverlayOptions.maxItems : 0u;
}

std::vector<NLS::InstanceID> DebugSceneRenderer::GetEditorInspectionRoots() const
{
    // Reads the renderer's descriptor map, which the game thread owns: it is
    // rebuilt every frame by the panel's AddDescriptor and by
    // CompositeRenderer::EndFrame's ClearDescriptors. Calling this from the render
    // thread races those rehashes, so the scene parse freezes the result during its
    // game-thread capture half instead.
    NLS_ASSERT(
        !NLS::Render::RenderingThreadSystem::IsInRenderingThread(),
        "GetEditorInspectionRoots reads the game-thread descriptor map and must run on the game thread");

    std::vector<NLS::InstanceID> roots;
    if (!HasDescriptor<DebugSceneDescriptor>())
        return roots;

    const auto& descriptor = GetDescriptor<DebugSceneDescriptor>();
    for (const auto* object : descriptor.selectedGameObjects)
        if (object) roots.push_back(object->GetInstanceID());
    if (descriptor.selectedGameObject != nullptr)
        roots.push_back(descriptor.selectedGameObject->GetInstanceID());
    if (descriptor.highlightedGameObject != nullptr &&
        descriptor.highlightedGameObject != descriptor.selectedGameObject)
    {
        roots.push_back(descriptor.highlightedGameObject->GetInstanceID());
    }
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    return roots;
}

bool NLS::Editor::ShouldPublishDebugSceneCullReasonSnapshots(
    const DebugSceneRenderer::CullingOverlayOptions& options)
{
    return options.enabled && options.maxItems > 0u;
}

NLS::Render::RenderSceneBuildCommand DebugSceneRenderer::BuildRenderSceneCommand(
    const NLS::Render::RenderFramePacket& packet)
{
    const auto helperPassCount = CountEditorHelperDraws();
    const auto& gridPassInput = GetPass<GridRenderPass>("Grid").GetPreparedThreadedPassInput();
    const auto& cameraPassInput = GetPass<DebugCamerasRenderPass>("Debug Cameras").GetPreparedThreadedPassInput();
    const auto& lightPassInput = GetPass<DebugLightsRenderPass>("Debug Lights").GetPreparedThreadedPassInput();
    const auto& selectionOutlinePassInputs = GetPass<DebugGameObjectRenderPass>("Debug GameObject").GetPreparedThreadedPassInputs();
    const auto& selectionOutlineMetadata = GetPass<DebugGameObjectRenderPass>("Debug GameObject").GetPreparedThreadedPassMetadata();
    const auto& pickingPassInput = GetPass<PickingRenderPass>("Picking").GetPreparedThreadedPassInput();
    if (ShouldLogEditorHelperDiagnostics(m_driver))
    {
        uint64_t selectionOutlineDrawCount = 0u;
        for (const auto& input : selectionOutlinePassInputs)
            selectionOutlineDrawCount += input.drawCount;

        NLS_LOG_INFO(
            "[DebugSceneRenderer] prepared helper inputs grid=" +
            std::to_string(gridPassInput.has_value() ? gridPassInput->drawCount : 0u) +
            " cameras=" +
            std::to_string(cameraPassInput.has_value() ? cameraPassInput->drawCount : 0u) +
            " lights=" +
            std::to_string(lightPassInput.has_value() ? lightPassInput->drawCount : 0u) +
            " selection=" +
            std::to_string(selectionOutlineDrawCount) +
            " picking=" +
            std::to_string(pickingPassInput.has_value() ? pickingPassInput->drawCount : 0u) +
            " snapshotVisibleHelpers=" +
            std::to_string(helperPassCount));
    }
    const auto explicitHelperContribution =
        static_cast<uint64_t>(gridPassInput.has_value() ? 1u : 0u) +
        static_cast<uint64_t>(cameraPassInput.has_value() ? 1u : 0u) +
        static_cast<uint64_t>(lightPassInput.has_value() ? 1u : 0u) +
        static_cast<uint64_t>(selectionOutlineMetadata.size());
    const auto aggregateHelperVisibleCount =
        helperPassCount >= explicitHelperContribution
            ? helperPassCount - explicitHelperContribution
            : 0u;
    auto metadata = BuildDebugDeferredThreadedPassMetadata(
        aggregateHelperVisibleCount,
        gridPassInput.has_value(),
        cameraPassInput.has_value(),
        lightPassInput.has_value(),
        selectionOutlineMetadata,
        pickingPassInput.has_value());

    auto consumedGridPassInput = GetPass<GridRenderPass>("Grid").ConsumePreparedThreadedPassInput();
    auto consumedCameraPassInput = GetPass<DebugCamerasRenderPass>("Debug Cameras").ConsumePreparedThreadedPassInput();
    auto consumedLightPassInput = GetPass<DebugLightsRenderPass>("Debug Lights").ConsumePreparedThreadedPassInput();
    auto consumedSelectionOutlinePassInputs =
        GetPass<DebugGameObjectRenderPass>("Debug GameObject").ConsumePreparedThreadedPassInputs();
    auto consumedPickingPassInput = GetPass<PickingRenderPass>("Picking").ConsumePreparedThreadedPassInput();

    std::shared_ptr<NLS::Render::RHITexture> preferredReadbackTexture;
    uint64_t preferredReadbackTextureGeneration = 0u;
    uint64_t additionalRenderTargetUseCount = 0u;
    if (consumedPickingPassInput.has_value())
    {
        preferredReadbackTexture =
            !consumedPickingPassInput->colorAttachmentViews.empty()
                ? consumedPickingPassInput->colorAttachmentViews.front()->GetTexture()
                : nullptr;
        preferredReadbackTextureGeneration = consumedPickingPassInput->readbackTextureGeneration;
        additionalRenderTargetUseCount = 2u;
    }
    auto appendedPassInputs = BuildDebugDeferredAppendedPassInputs(
        std::move(consumedGridPassInput),
        std::move(consumedCameraPassInput),
        std::move(consumedLightPassInput),
        std::move(consumedSelectionOutlinePassInputs),
        std::move(consumedPickingPassInput));

    const bool hasSkyboxTexture =
        HasDescriptor<DeferredSceneDescriptor>() &&
        GetDescriptor<DeferredSceneDescriptor>().hasSkyboxTexture;
    auto captureInput = BuildThreadedCaptureInputForPreparedBuilder();
    const bool includeDeferredSceneExecution =
        !IsThreadedFramePublishSkippedForCurrentFrame() && captureInput.sceneParseInput != nullptr;

    return BuildDeferredRenderSceneCommand(
        packet,
        std::move(m_threadedRecordedDrawCommands),
        helperPassCount,
        hasSkyboxTexture,
        std::move(captureInput),
        std::move(appendedPassInputs),
        std::move(metadata),
        std::move(preferredReadbackTexture),
        preferredReadbackTextureGeneration,
        additionalRenderTargetUseCount,
        includeDeferredSceneExecution);
}
