#include "Rendering/PickingRenderPass.h"
#include "Rendering/SceneGizmoIcons.h"
#include "Rendering/EditorDefaultResources.h"
#include "Rendering/EditorHelperLifecycle.h"
#include "Core/EditorActions.h"
#include "Panels/SceneViewPickingPolicy.h"
#include "Settings/EditorSettings.h"
#include "Rendering/DebugSceneRenderer.h"
#include "Rendering/EditorPipelineStatePresets.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Buffers/UniformBuffer.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Profiling/Profiler.h"
#include <ServiceLocator.h>
#include <Debug/Logger.h>
#include <Components/MeshFilter.h>
#include <Components/MeshRenderer.h>
#include <Components/TransformComponent.h>
#include <Components/SpriteRendererComponent.h>
#include <Assets/SpriteProjectSettings.h>
#include <Rendering/RHI/BindingPointMap.h>
#include <Rendering/EngineDrawableDescriptor.h>
#include <iterator>
#include <cstring>
using namespace NLS;
using namespace NLS::Editor;

namespace
{
    void HashCombine(uint64_t& seed, const uint64_t value)
    {
        seed ^= value + 0x9E3779B97F4A7C15ull + (seed << 6u) + (seed >> 2u);
    }

    void HashPointer(uint64_t& seed, const void* value)
    {
        HashCombine(seed, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(value)));
    }

    void HashFloat(uint64_t& seed, const float value)
    {
        uint32_t bits = 0u;
        static_assert(sizeof(bits) == sizeof(value));
        std::memcpy(&bits, &value, sizeof(value));
        HashCombine(seed, bits);
    }

    void HashMatrix(uint64_t& seed, const Maths::Matrix4& matrix)
    {
        for (const float value : matrix.data)
            HashFloat(seed, value);
    }

    void HashPickableSource(
        uint64_t& seed,
        const Engine::ScenePickablePrimitiveDrawSource& source)
    {
        HashCombine(seed, source.ownerInstanceId);
        HashPointer(seed, source.mesh);
        HashCombine(seed, source.mesh != nullptr ? source.mesh->GetContentRevision() : 0u);
        HashCombine(seed, source.stateMask.mask);
        HashMatrix(seed, source.worldMatrix);
        HashPointer(seed,source.material);
        if(source.material){HashCombine(seed,source.material->GetParameterBlock().GetRevision());
            HashCombine(seed,source.material->GetRenderStateRevision());}
    }

    void HashPickableActor(
        uint64_t& seed,
        const Engine::GameObject& actor)
    {
        HashPointer(seed, &actor);
        HashCombine(seed, actor.GetInstanceID());
        HashCombine(seed, actor.IsAlive() ? 1u : 0u);
        HashCombine(seed, actor.IsActive() ? 1u : 0u);
        if (actor.GetTransform() != nullptr)
            HashMatrix(seed, actor.GetTransform()->GetWorldMatrix());
    }

    uint64_t PackPickingCoordinate(const uint32_t x, const uint32_t y)
    {
        return (static_cast<uint64_t>(y) << 32u) | static_cast<uint64_t>(x);
    }

    bool HasCompletedPickingReadback(
        const NLS::Render::Driver& driver,
        const PickingReadbackLifecycle<Engine::Scene>::Frame& frame)
    {
        if (frame.readbackTexture == nullptr)
            return false;
        if (frame.readbackGeneration != 0u)
        {
            return NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(
                driver,
                frame.readbackTexture,
                frame.readbackGeneration);
        }

        return NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(
            driver,
            frame.readbackTexture);
    }
}

PickingRenderPass::PickingRenderPass(NLS::Render::CompositeRenderer& p_renderer) :
	NLS::Render::ARenderPass(p_renderer),
	m_debugModelRenderer(p_renderer)
{
	/* Light Material */
	m_lightMaterial.SetShader(EDITOR_CONTEXT(editorResources)->GetShader("Billboard"));
	m_lightMaterial.Set("u_TextureTiling", Maths::Vector2(1.0f, 1.0f));
	m_lightMaterial.Set("u_TextureOffset", Maths::Vector2(0.0f, 0.0f));

	/* Picking Material */
	m_gameObjectPickingMaterial.SetShader(EDITOR_CONTEXT(shaderManager)[":Shaders/Unlit.hlsl"]);
	m_gameObjectPickingMaterial.Set("u_Diffuse", Maths::Vector4(1.f, 1.f, 1.f, 1.0f));
	m_gameObjectPickingMaterial.Set<NLS::Render::Texture2D*>("u_DiffuseMap", GetEditorDefaultWhiteTexture());
	m_gameObjectPickingMaterial.Set("u_TextureTiling", Maths::Vector2(1.0f, 1.0f));
	m_gameObjectPickingMaterial.Set("u_TextureOffset", Maths::Vector2(0.0f, 0.0f));
}

Engine::GameObject* PickingRenderPass::DecodePickingPickId(
    const PickingReadbackLifecycle<Engine::Scene>::Frame& frame, const uint32_t pickId) const
{
    if (pickId == 0u || pickId > frame.pickRegistry.size())
        return nullptr;

    const auto instance = frame.pickRegistry[pickId - 1u];
    auto* object = instance != NLS::InstanceID_None ? NLS::Object::IDToPointer<Engine::GameObject>(instance) : nullptr;
    return object && object->IsAlive() ? object : nullptr;
}

void PickingRenderPass::ResetPixelReadback()
{
    m_pendingPixelReadback.reset();
    m_readbackLifecycle.EndPixelReadback();
}

std::optional<PickingRenderPass::PickingSample> PickingRenderPass::TryPickAtRenderCoordinate(
    PickingPoint position, HitProxyPickingRequestKind kind)
{
    NLS_PROFILE_NAMED_SCOPE("PickingRenderPass::TryPickAtRenderCoordinate");
    PromotePendingFrameIfReadbackAvailable();
    const auto* frame = m_readbackLifecycle.GetReadableFrame();
    auto& driver = m_renderer.GetDriver();
    if (!SupportsPickingReadback() || !frame || !HasCompletedPickingReadback(driver, *frame))
        return std::nullopt;

    if (m_pendingPixelReadback)
    {
        const auto& pending = *m_pendingPixelReadback;
        const auto center = pending.region.points.front();
        const bool changedClick = kind == HitProxyPickingRequestKind::Click && (center.x != position.x || center.y != position.y);
        if (pending.serial != frame->serial || pending.kind != kind || changedClick)
            ResetPixelReadback();
    }

    const auto region = PickingRegion::Around(position, {frame->width, frame->height}, kind);
    if (region.count == 0u || frame->pickRegistry.empty())
        return PickingSample{position};

    if (m_pendingPixelReadback)
    {
        NLS_PROFILE_NAMED_SCOPE("EditorPicking::PollPixels");
        const auto& pending = *m_pendingPixelReadback;
        Render::RHIReadbackResult result;
        {
            std::lock_guard lock(pending.state->mutex);
            if (!pending.state->beginAttempted)
                return std::nullopt;
            result = {pending.state->resultCode, pending.state->resultMessage, pending.state->completion};
        }
        result = Render::DriverRendererAccess::PollReadbackCompletion(driver, result);
        if (result.completion)
            return std::nullopt;
        if (result.Succeeded())
        {
            PickingSample sample{pending.region.points.front()};
            for (uint32_t i = 0; i < pending.region.count; ++i)
            {
                const auto point = pending.region.points[i];
                const auto id = pending.region.Decode(*pending.pixels, point);
                StoreCachedPickingPixel(*frame, PackPickingCoordinate(point.x, point.y), id);
                if (!sample.object)
                    sample.object = DecodePickingPickId(*frame, id);
            }
            ResetPixelReadback();
            return sample;
        }
        ResetPixelReadback();
        if (result.code == Render::RHIReadbackStatusCode::DeviceLost)
            return std::nullopt;
    }

    for (uint32_t i = 0; i < region.count; ++i)
    {
        const auto point = region.points[i];
        Engine::GameObject* object = nullptr;
        if (!TryReuseCachedPickingPixel(*frame, PackPickingCoordinate(point.x, point.y), object))
            break;
        if (object || i + 1u == region.count)
            return PickingSample{position, object};
    }

    if (!m_readbackLifecycle.TryBeginPixelReadback())
        return std::nullopt;
    NLS_PROFILE_NAMED_SCOPE("EditorPicking::QueuePixels");
    auto pixels = std::make_shared<PickingRegion::Pixels>();
    Render::PostSubmitTextureReadbackRequest request;
    request.texture = frame->readbackTexture;
    request.x = region.left;
    request.y = region.top;
    request.width = region.width;
    request.height = region.height;
    request.format = Render::EPixelDataFormat::RGB;
    request.destination = pixels->data();
    request.destinationKeepAlive = pixels;
    request.state = std::make_shared<Render::PostSubmitTextureReadbackState>();
    m_pendingPixelReadback = PendingPixelReadback{frame->serial, kind, region, std::move(pixels), request.state};
    m_renderer.SetNextFramePostSubmitTextureReadback(std::move(request));
    return std::nullopt;
}

bool PickingRenderPass::SupportsPickingReadback() const
{
	return m_renderer.SupportsEditorPickingReadback();
}

bool PickingRenderPass::HasReadablePickingFrame() const
{
    PromotePendingFrameIfReadbackAvailable();
    const auto* readableFrame = m_readbackLifecycle.GetReadableFrame();
    return readableFrame != nullptr &&
        HasCompletedPickingReadback(m_renderer.GetDriver(), *readableFrame);
}

uint64_t PickingRenderPass::GetReadablePickingFrameSerial() const
{
    PromotePendingFrameIfReadbackAvailable();
    const auto* readableFrame = m_readbackLifecycle.GetReadableFrame();
    return readableFrame != nullptr &&
        HasCompletedPickingReadback(m_renderer.GetDriver(), *readableFrame)
        ? readableFrame->serial
        : 0u;
}

uint64_t PickingRenderPass::GetSubmittedPickingFrameSerial() const
{
    if (const auto* pending = m_readbackLifecycle.GetPendingFrame(); pending != nullptr)
        return pending->serial;
    if (const auto* readable = m_readbackLifecycle.GetReadableFrame(); readable != nullptr)
        return readable->serial;
    return 0u;
}

std::optional<NLS::Editor::HitProxyPickingSignature>
PickingRenderPass::GetReadablePickingFrameSignature() const
{
    PromotePendingFrameIfReadbackAvailable();
    const auto* readableFrame = m_readbackLifecycle.GetReadableFrame();
    if (readableFrame == nullptr ||
        !HasCompletedPickingReadback(m_renderer.GetDriver(), *readableFrame))
    {
        return std::nullopt;
    }

    return readableFrame->signature;
}

std::optional<NLS::Editor::HitProxyPickingSignature>
PickingRenderPass::GetSubmittedPickingFrameSignature() const
{
    if (const auto* pendingFrame = m_readbackLifecycle.GetPendingFrame(); pendingFrame != nullptr)
        return pendingFrame->signature;
    if (const auto* readableFrame = m_readbackLifecycle.GetReadableFrame(); readableFrame != nullptr)
        return readableFrame->signature;
    return std::nullopt;
}

bool PickingRenderPass::CanResolvePickingRequest(
    const NLS::Editor::HitProxyPickingRequestKind requestKind,
    const uint64_t minimumReadablePickingFrameSerial,
    const NLS::Editor::HitProxyPickingSignature& requestSignature) const
{
    PromotePendingFrameIfReadbackAvailable();
    const auto* readableFrame = m_readbackLifecycle.GetReadableFrame();
    return readableFrame != nullptr &&
        HasCompletedPickingReadback(m_renderer.GetDriver(), *readableFrame) &&
        NLS::Editor::ShouldResolveHitProxyPickingRequest(
            requestKind,
            true,
            readableFrame->serial,
            minimumReadablePickingFrameSerial,
            requestSignature,
            readableFrame->signature);
}

const std::optional<NLS::Render::RenderPassCommandInput>& PickingRenderPass::GetPreparedThreadedPassInput() const
{
    return m_preparedThreadedPassInput;
}

std::optional<NLS::Render::RenderPassCommandInput> PickingRenderPass::ConsumePreparedThreadedPassInput()
{
    auto passInput = std::move(m_preparedThreadedPassInput);
    m_preparedThreadedPassInput.reset();
    return passInput;
}

void PickingRenderPass::OnBeginFrame(const NLS::Render::FrameDescriptor&)
{
    PromotePendingFrameIfReadbackAvailable();
    m_preparedThreadedPassInput.reset();
    m_queuedPickingFrameSerial = 0u;

    const auto device =
        NLS::Render::DriverRendererAccess::GetExplicitDevice(m_renderer.GetDriver());
    const uint64_t deviceIdentity = device != nullptr ? device->GetCacheIdentity() : 0u;
    if (!m_capturedPickingDrawCommands.drawCommands.empty() &&
        m_capturedPickingDrawCommands.guards.deviceIdentity != deviceIdentity)
    {
        m_capturedPickingDrawCommands = {};
        m_cachedPickingPixels = {};
    }
}

void PickingRenderPass::PromotePendingFrameIfReadbackAvailable() const
{
    const auto* pendingFrame = m_readbackLifecycle.GetPendingFrame();
    m_readbackLifecycle.PromotePendingFrameIfReadbackAvailable(
        pendingFrame != nullptr &&
        HasCompletedPickingReadback(m_renderer.GetDriver(), *pendingFrame));
}

void PickingRenderPass::ResetPickingFrameState()
{
    ResetPixelReadback();
    m_readbackLifecycle.ResetSubmittedFrame();
}

void PickingRenderPass::DiscardUnpublishedPickingFrame()
{
    ResetPixelReadback();
    if (m_queuedPickingFrameSerial != 0u)
        (void)m_readbackLifecycle.CancelPendingFrame(m_queuedPickingFrameSerial);
    m_queuedPickingFrameSerial = 0u;
    m_preparedThreadedPassInput.reset();
}

PickingReadbackLifecycle<Engine::Scene>::Frame
PickingRenderPass::BuildSubmittedReadbackFrame(
    Engine::Scene& scene,
    const uint64_t serial,
    const uint64_t readbackGeneration,
    const NLS::Editor::HitProxyPickingSignature& signature) const
{
    const auto& frameDescriptor = m_renderer.GetFrameDescriptor();
    return {
        &scene,
        frameDescriptor.renderWidth,
        frameDescriptor.renderHeight,
        serial,
        m_gameObjectPickingFramebuffer.GetExplicitTextureHandle(),
        readbackGeneration,
        m_submittedPickRegistry,
        signature
    };
}

NLS::Editor::HitProxyPickingSignature
PickingRenderPass::BuildCurrentPickingSignature(
    Engine::Scene& scene) const
{
    const auto& frameDescriptor = m_renderer.GetFrameDescriptor();
    NLS::Editor::HitProxyPickingSignature signature;
    signature.renderWidth = frameDescriptor.renderWidth;
    signature.renderHeight = frameDescriptor.renderHeight;
    signature.viewId = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&m_renderer));

    uint64_t cameraHash = 0xCAFE51CEBEEFu;
    if (frameDescriptor.camera != nullptr)
    {
        HashPointer(cameraHash, frameDescriptor.camera);
        HashMatrix(cameraHash, frameDescriptor.camera->GetViewMatrix());
        HashMatrix(cameraHash, frameDescriptor.camera->GetProjectionMatrix());
    }
    signature.cameraViewHash = cameraHash;

    uint64_t sceneRevision = 0x51CE0001u;
    HashPointer(sceneRevision, &scene);
    if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
    {
        const auto token = EDITOR_EXEC(CaptureSceneMutationToken());
        HashCombine(sceneRevision, token.mainSceneGeneration);
        HashCombine(sceneRevision, token.prefabStageGeneration);
    }
    signature.pickableSceneRevision = sceneRevision;

    uint64_t drawSourceHash = 0xD2A7500Du;
    if (const auto* sceneRenderer = dynamic_cast<Engine::BaseSceneRenderer*>(&m_renderer);
        sceneRenderer != nullptr && sceneRenderer->HasLastVisiblePickablePrimitiveDrawSources())
    {
        const auto sources = sceneRenderer->GetLastVisiblePickablePrimitiveDrawSources();
        HashCombine(drawSourceHash, static_cast<uint64_t>(sources->size()));
        for (const auto& source : *sources)
            HashPickableSource(drawSourceHash, source);
    }
    else
    {
        const auto& fastAccess = scene.GetFastAccessComponents();
        HashCombine(drawSourceHash, static_cast<uint64_t>(fastAccess.modelRenderers.size()));
        for (auto* modelRenderer : fastAccess.modelRenderers)
        {
            if (modelRenderer == nullptr || modelRenderer->gameobject() == nullptr)
                continue;

            auto& actor = *modelRenderer->gameobject();
            HashPickableActor(drawSourceHash, actor);
            if (auto* meshFilter = actor.GetComponent<Engine::MeshFilter>())
            {
                auto* mesh = meshFilter->ResolveMesh();
                HashPointer(drawSourceHash, mesh);
                HashCombine(drawSourceHash, mesh != nullptr ? mesh->GetContentRevision() : 0u);
            }
        }
    }
    const auto& fastAccess = scene.GetFastAccessComponents();
    HashCombine(drawSourceHash, fastAccess.sprites.size());
    for(auto* component:fastAccess.sprites)
    {
        if(!component||!component->gameobject())continue;
        HashPickableActor(drawSourceHash,*component->gameobject());
        component->CaptureSprite();
        HashCombine(drawSourceHash,component->GetRenderRevision());
        HashCombine(drawSourceHash,component->IsActiveAndEnabled());
    }
    HashCombine(drawSourceHash,std::hash<std::string>{}(Engine::CaptureSpriteSortingLayers()->Serialize()));
    HashCombine(drawSourceHash, static_cast<uint64_t>(fastAccess.cameras.size()));
    for (auto* cameraComponent : fastAccess.cameras)
    {
        if (cameraComponent == nullptr || cameraComponent->gameobject() == nullptr)
            continue;
        HashPickableActor(drawSourceHash, *cameraComponent->gameobject());
    }
    HashCombine(drawSourceHash, static_cast<uint64_t>(fastAccess.lights.size()));
    for (auto* lightComponent : fastAccess.lights)
    {
        if (lightComponent == nullptr || lightComponent->gameobject() == nullptr)
            continue;
        HashPickableActor(drawSourceHash, *lightComponent->gameobject());
        const auto* lightData = lightComponent->GetData();
        HashPointer(drawSourceHash, lightData);
        HashCombine(drawSourceHash, lightData != nullptr ? static_cast<uint64_t>(lightData->type) : 0u);
    }
    const auto& helpers = GetSceneViewDebugDrawSettings(m_renderer);
    HashCombine(drawSourceHash, helpers.debugDrawCameraIcons && helpers.debugDrawEnabled);
    HashCombine(drawSourceHash, helpers.debugDrawLightIcons && helpers.debugDrawEnabled);
    HashFloat(drawSourceHash, helpers.lightBillboardScale);
    HashCombine(drawSourceHash, helpers.icons3D);
    HashCombine(drawSourceHash, helpers.fadeGizmos);
    HashFloat(drawSourceHash, helpers.gizmoFadeSize);
    if (m_renderer.HasDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>())
        for (const auto id : m_renderer.GetDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>().viewOptions.hiddenObjectIds)
            HashCombine(drawSourceHash, static_cast<uint64_t>(id));
    signature.pickableDrawSourceHash = drawSourceHash;
    return signature;
}

bool PickingRenderPass::CanReuseReadablePickingFrameForSignature(
    const NLS::Editor::HitProxyPickingSignature& signature) const
{
    PromotePendingFrameIfReadbackAvailable();
    if(const auto* sceneRenderer=dynamic_cast<Engine::BaseSceneRenderer*>(&m_renderer);
        sceneRenderer && sceneRenderer->HasLastVisiblePickablePrimitiveDrawSources())
        for(const auto& source:*sceneRenderer->GetLastVisiblePickablePrimitiveDrawSources())
            if(source.material && source.material->GetShader() && source.material->GetShader()->GetMaterialInterface()->usesWorldPositionOffset)return false;
    const auto* readableFrame = m_readbackLifecycle.GetReadableFrame();
    return readableFrame != nullptr &&
        HasCompletedPickingReadback(m_renderer.GetDriver(), *readableFrame) &&
        NLS::Editor::ShouldReuseHitProxyPickingFrame(
            true,
            signature,
            readableFrame->signature);
}

void PickingRenderPass::Draw(NLS::Render::PipelineState p_pso)
{
    NLS_PROFILE_NAMED_SCOPE("PickingRenderPass::Draw");
	if (!SupportsPickingReadback())
	{
        ResetPickingFrameState();
		return;
	}

	auto& frameDescriptor = m_renderer.GetFrameDescriptor();
    if (frameDescriptor.renderWidth == 0u || frameDescriptor.renderHeight == 0u)
    {
        ResetPickingFrameState();
        return;
    }

    if (!m_renderer.HasDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>() ||
        !m_renderer.HasDescriptor<DebugSceneRenderer::DebugSceneDescriptor>())
    {
        ResetPickingFrameState();
        return;
    }

	auto& sceneDescriptor = m_renderer.GetDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>();
    auto& debugSceneDescriptor = m_renderer.GetDescriptor<DebugSceneRenderer::DebugSceneDescriptor>();
    if (!debugSceneDescriptor.requestPickingFrame)
        return;

    uint64_t visiblePickableDrawCount = 0u;
    const auto* sceneRenderer = dynamic_cast<Engine::BaseSceneRenderer*>(&m_renderer);
    if (sceneRenderer != nullptr && sceneRenderer->HasLastVisiblePickablePrimitiveDrawSources())
    {
        const auto sources = sceneRenderer->GetLastVisiblePickablePrimitiveDrawSources();
        visiblePickableDrawCount =
            static_cast<uint64_t>(sources != nullptr ? sources->size() : 0u);
    }

    const auto recordPickingDiagnostics =
        [&](const uint64_t rebuiltFrames, const uint64_t reusedFrames, const uint64_t hoverBudgetSkips)
        {
            NLS::Render::PickingDiagnostics diagnostics;
            diagnostics.rebuiltFrames = rebuiltFrames;
            diagnostics.reusedFrames = reusedFrames;
            diagnostics.hoverBudgetSkips = hoverBudgetSkips;
            diagnostics.pendingReadback = m_readbackLifecycle.GetPendingFrame() != nullptr;
            diagnostics.submittedSerial = m_submittedPickingFrameSerial;
            diagnostics.readableSerial = GetReadablePickingFrameSerial();
            diagnostics.clickMinimumSerial = debugSceneDescriptor.clickMinimumPickingFrameSerial;
            diagnostics.visiblePickableDrawCount = visiblePickableDrawCount;
            m_renderer.RecordPickingDiagnostics(diagnostics);
        };

    if (sceneRenderer != nullptr &&
        sceneRenderer->HasLastVisiblePickablePrimitiveDrawSources() &&
        ShouldSkipSceneHoverPickingForVisibleDrawBudget(
            debugSceneDescriptor.requestPickingFrameForClick,
            visiblePickableDrawCount,
            debugSceneDescriptor.hoverPickingVisibleDrawBudget))
    {
        NLS_PROFILE_NAMED_SCOPE("EditorPicking::SkipHoverBudget");
        recordPickingDiagnostics(0u, 0u, 1u);
        return;
    }

    const auto pickingSignature = BuildCurrentPickingSignature(sceneDescriptor.scene);

    // Keep an in-flight hover readback until it can be consumed, even under CPU/GPU latency.
    if (const auto* pending = m_readbackLifecycle.GetPendingFrame();
        !debugSceneDescriptor.requestPickingFrameForClick && pending != nullptr &&
        HitProxyPickingSignaturesMatch(pending->signature, pickingSignature))
    {
        NLS_PROFILE_NAMED_SCOPE("EditorPicking::ReusePending");
        return;
    }

    if (!debugSceneDescriptor.requestPickingFrameForClick &&
        CanReuseReadablePickingFrameForSignature(pickingSignature))
    {
        NLS_PROFILE_NAMED_SCOPE("EditorPicking::Reuse");
        recordPickingDiagnostics(0u, 1u, 0u);
        return;
    }

    NLS_PROFILE_NAMED_SCOPE("EditorPicking::Rebuild");
    const uint64_t submittedSerial = ++m_submittedPickingFrameSerial;
    m_submittedPickRegistry.clear();
    m_submittedPickIds.clear();
	m_gameObjectPickingFramebuffer.Resize(frameDescriptor.renderWidth, frameDescriptor.renderHeight);
    const auto readbackTexture = m_gameObjectPickingFramebuffer.GetExplicitTextureHandle();
    NLS::Render::DriverRendererAccess::InvalidateCompletedReadbackTexture(
        m_renderer.GetDriver(),
        readbackTexture);
    if (NLS::Render::DriverRendererAccess::IsThreadedRenderingEnabled(m_renderer.GetDriver()))
    {
        m_preparedThreadedPassInput = BuildThreadedPassInput(p_pso, 0u, pickingSignature);
        if (!m_preparedThreadedPassInput.has_value())
        {
            ResetPickingFrameState();
            return;
        }
        const uint64_t readbackGeneration =
            NLS::Render::DriverRendererAccess::BeginReadbackTextureSubmission(
                m_renderer.GetDriver(),
                readbackTexture);
        m_preparedThreadedPassInput->readbackTextureGeneration = readbackGeneration;
        m_queuedPickingFrameSerial = submittedSerial;
        m_readbackLifecycle.QueueSubmittedFrame(BuildSubmittedReadbackFrame(
            sceneDescriptor.scene,
            submittedSerial,
            readbackGeneration,
            pickingSignature));
        recordPickingDiagnostics(1u, 0u, 0u);
    }
    else if (!RenderPickingScene(p_pso))
    {
        ResetPickingFrameState();
        return;
    }
    else if (NLS::Render::DriverRendererAccess::HasExplicitRHI(m_renderer.GetDriver()))
    {
        const uint64_t readbackGeneration =
            NLS::Render::DriverRendererAccess::BeginReadbackTextureSubmission(
                m_renderer.GetDriver(),
                readbackTexture);
        if (readbackGeneration == 0u ||
            !NLS::Render::DriverRendererAccess::SetActiveReadbackTexture(
                m_renderer.GetDriver(),
                readbackTexture,
                readbackGeneration))
        {
            ResetPickingFrameState();
            return;
        }

        m_readbackLifecycle.QueueSubmittedFrame(BuildSubmittedReadbackFrame(
            sceneDescriptor.scene,
            submittedSerial,
            readbackGeneration,
            pickingSignature));
        recordPickingDiagnostics(1u, 0u, 0u);
    }
    else
    {
        m_readbackLifecycle.MarkSubmittedFrameImmediatelyReadable(
            BuildSubmittedReadbackFrame(sceneDescriptor.scene, submittedSerial, 0u, pickingSignature));
        recordPickingDiagnostics(1u, 0u, 0u);
    }
}

bool PickingRenderPass::RenderPickingScene(NLS::Render::PipelineState p_pso)
{
    NLS_PROFILE_NAMED_SCOPE("PickingRenderPass::RenderPickingScene");
    p_pso.rasterizationMode = NLS::Render::ERasterizationMode::FILL;
	// TODO: Make sure we only render when the view is hovered and not being resized.
	if (!SupportsPickingReadback())
		return false;

	using namespace NLS::Engine;

	NLS_ASSERT(m_renderer.HasDescriptor<BaseSceneRenderer::SceneDescriptor>(), "Cannot find SceneDescriptor attached to this renderer");
	NLS_ASSERT(m_renderer.HasDescriptor<DebugSceneRenderer::DebugSceneDescriptor>(), "Cannot find DebugSceneDescriptor attached to this renderer");

	auto& sceneDescriptor = m_renderer.GetDescriptor<BaseSceneRenderer::SceneDescriptor>();
	auto& scene = sceneDescriptor.scene;

	const auto& frameDescriptor = m_renderer.GetFrameDescriptor();
	const bool startedPickingPass = m_renderer.BeginRecordedRenderPass(
		&m_gameObjectPickingFramebuffer,
		frameDescriptor.renderWidth,
		frameDescriptor.renderHeight,
		true,
		true,
		true);

	if (!startedPickingPass)
		return false;

    if (const auto* sceneRenderer = dynamic_cast<Engine::BaseSceneRenderer*>(&m_renderer);
        sceneRenderer != nullptr && sceneRenderer->HasLastVisiblePickablePrimitiveDrawSources())
    {
        DrawPickableModelSources(*sceneRenderer->GetLastVisiblePickablePrimitiveDrawSources());
    }
    else
    {
	    DrawPickableModels(p_pso, scene);
    }
	DrawPickableCameras(p_pso, scene);
	DrawPickableLights(p_pso, scene);

    NLS::Render::RenderPassCommandInput spriteInput;
    spriteInput.renderWidth=frameDescriptor.renderWidth;spriteInput.renderHeight=frameDescriptor.renderHeight;
    spriteInput.colorAttachmentViews={m_gameObjectPickingFramebuffer.GetOrCreateExplicitColorView("EditorPickingColorView")};
    spriteInput.depthStencilAttachmentView=m_gameObjectPickingFramebuffer.GetOrCreateExplicitDepthStencilView("EditorPickingDepthView");
    AppendPickableSprites(scene,spriteInput);
    if(auto commands=NLS::Render::DriverRendererAccess::GetActiveExplicitCommandBuffer(m_renderer.GetDriver()))
        for(const auto& draw:spriteInput.recordedDrawCommands)
        {
            commands->BindGraphicsPipeline(draw.pipeline);
            commands->BindBindingSet(NLS::Render::BindingPointMap::kPassDescriptorSet,draw.passBindingSet);
            commands->BindBindingSet(NLS::Render::BindingPointMap::kMaterialDescriptorSet,draw.materialBindingSet);
            commands->Draw(draw.vertexCount,draw.instanceCount,draw.vertexStart,0);
        }

	m_renderer.EndRecordedRenderPass();
	return true;
}

std::optional<NLS::Render::RenderPassCommandInput> PickingRenderPass::BuildThreadedPassInput(
    NLS::Render::PipelineState p_pso,
    const uint64_t readbackGeneration,
    const NLS::Editor::HitProxyPickingSignature& pickingSignature)
{
    NLS_PROFILE_NAMED_SCOPE("PickingRenderPass::BuildThreadedPassInput");
    p_pso.rasterizationMode = NLS::Render::ERasterizationMode::FILL;
    using namespace NLS::Engine;

    NLS_ASSERT(m_renderer.HasDescriptor<BaseSceneRenderer::SceneDescriptor>(), "Cannot find SceneDescriptor attached to this renderer");
    NLS_ASSERT(m_renderer.HasDescriptor<DebugSceneRenderer::DebugSceneDescriptor>(), "Cannot find DebugSceneDescriptor attached to this renderer");

    auto& sceneDescriptor = m_renderer.GetDescriptor<BaseSceneRenderer::SceneDescriptor>();
    auto& scene = sceneDescriptor.scene;
    const auto& frameDescriptor = m_renderer.GetFrameDescriptor();

    NLS::Render::RenderPassCommandInput passInput;
    passInput.kind = NLS::Render::RenderPassCommandKind::Helper;
    passInput.debugName = "EditorPickingPass";
    passInput.queueType = NLS::Render::QueueType::Graphics;
    passInput.queueDependencyPolicy = NLS::Render::QueueDependencyPolicy::Previous;
    passInput.requiresFrameData = true;
    passInput.requiresObjectData = true;
    passInput.targetsSwapchain = false;
    passInput.renderWidth = frameDescriptor.renderWidth;
    passInput.renderHeight = frameDescriptor.renderHeight;
    passInput.clearColor = true;
    passInput.clearDepth = true;
    passInput.clearStencil = true;
    passInput.usesColorAttachment = true;
    passInput.usesDepthStencilAttachment = true;
    passInput.writesDepthStencilAttachment = true;
    passInput.readbackTextureGeneration = readbackGeneration;
    passInput.colorAttachmentViews = {
        m_gameObjectPickingFramebuffer.GetOrCreateExplicitColorView("EditorPickingColorView")
    };
    passInput.depthStencilAttachmentView =
        m_gameObjectPickingFramebuffer.GetOrCreateExplicitDepthStencilView("EditorPickingDepthView");

    const auto* sceneRenderer = dynamic_cast<Engine::BaseSceneRenderer*>(&m_renderer);
    const bool usesVisibleDrawSources =
        sceneRenderer != nullptr && sceneRenderer->HasLastVisiblePickablePrimitiveDrawSources();
    bool capturedDrawCommandsStale = true;
    NLS::Render::ScopedUniformBufferSnapshotBatch snapshotBatch;

    if (usesVisibleDrawSources)
    {
        const auto sources = sceneRenderer->GetLastVisiblePickablePrimitiveDrawSources();
        passInput.recordedDrawCommands.reserve(
            sources->size() +
            scene.GetFastAccessComponents().cameras.size() +
            scene.GetFastAccessComponents().lights.size());
        capturedDrawCommandsStale = !TryReuseCapturedPickingDrawCommands(
                pickingSignature,
                p_pso,
                usesVisibleDrawSources,
                passInput.recordedDrawCommands);
        if (capturedDrawCommandsStale)
        {
            CapturePickableModelSources(*sources, passInput.recordedDrawCommands);
        }
    }
    else
    {
        passInput.recordedDrawCommands.reserve(
            scene.GetFastAccessComponents().modelRenderers.size() +
            scene.GetFastAccessComponents().cameras.size() +
            scene.GetFastAccessComponents().lights.size());
        capturedDrawCommandsStale = !TryReuseCapturedPickingDrawCommands(
                pickingSignature,
                p_pso,
                usesVisibleDrawSources,
                passInput.recordedDrawCommands);
        if (capturedDrawCommandsStale)
        {
            CapturePickableModels(p_pso, scene, passInput.recordedDrawCommands);
        }
    }

    if (capturedDrawCommandsStale)
    {
        CapturePickableCameras(p_pso, scene, passInput.recordedDrawCommands);
        CapturePickableLights(p_pso, scene, passInput.recordedDrawCommands);
        StoreCapturedPickingDrawCommands(
            pickingSignature,
            p_pso,
            usesVisibleDrawSources,
            passInput.recordedDrawCommands);
    }

    AppendPickableSprites(scene,passInput);
    passInput.drawCount = static_cast<uint64_t>(passInput.recordedDrawCommands.size());
    return passInput;
}

void PickingRenderPass::AppendPickableSprites(Engine::Scene& scene,
    NLS::Render::RenderPassCommandInput& input)
{
    using namespace NLS::Engine;
    std::vector<std::shared_ptr<const SpriteRenderProxy>> sprites;
    const auto& options=m_renderer.GetDescriptor<BaseSceneRenderer::SceneDescriptor>().viewOptions;
    for(auto* component:scene.GetFastAccessComponents().sprites)
    {
        if(!component||!component->IsActiveAndEnabled()||!component->gameobject()||options.IsObjectHidden(component->gameobject()->GetInstanceID()))continue;
        std::string error;const auto source=CaptureSpriteRenderProxy(*component,error);if(!source)continue;
        auto picking=std::make_shared<SpriteRenderProxy>(*source);picking->picking=true;
        const uint32_t id=RegisterPickableGameObject(*component->gameobject());
        picking->color.x=float(id&255)/255;picking->color.y=float((id>>8)&255)/255;picking->color.z=float((id>>16)&255)/255;
        sprites.push_back(std::move(picking));
    }
    if(sprites.empty())return;
    NLS::Render::RenderScenePackage package;
    package.renderWidth=input.renderWidth;package.renderHeight=input.renderHeight;
    package.externalSceneOutputColorView=input.colorAttachmentViews.front();package.externalSceneOutputDepthView=input.depthStencilAttachmentView;
    auto initialized=input;initialized.drawCount=1;initialized.usesColorAttachment=true;initialized.writesDepthStencilAttachment=true;
    package.passCommandInputs.push_back(std::move(initialized));
    const auto frozen=NLS::Render::FreezeFrameDescriptor(m_renderer.GetFrameDescriptor());std::string error;
    if(!m_spritePickingRenderer.AppendPass(NLS::Render::DriverRendererAccess::GetExplicitDevice(m_renderer.GetDriver()),package,frozen,sprites,error))
    {NLS_LOG_ERROR("Sprite picking: "+error);return;}
    if(package.passCommandInputs.size()<2)return;
    auto& pass=package.passCommandInputs.back();
    input.recordedDrawCommands.insert(input.recordedDrawCommands.end(),std::make_move_iterator(pass.recordedDrawCommands.begin()),std::make_move_iterator(pass.recordedDrawCommands.end()));
    input.bufferResourceAccesses.insert(input.bufferResourceAccesses.end(),pass.bufferResourceAccesses.begin(),pass.bufferResourceAccesses.end());
    // The picking pass writes its depth buffer for mesh geometry, so retain that
    // attachment declaration and append only Sprite texture reads.
    for(const auto& access:pass.textureResourceAccesses)
        if(access.mode==NLS::Render::ResourceAccessMode::Read&&access.texture!=input.depthStencilAttachmentView->GetTexture())input.textureResourceAccesses.push_back(access);
}

PickingRenderPass::PickingCaptureGuards
PickingRenderPass::BuildPickingCaptureGuards(
    const NLS::Render::PipelineState p_pso) const
{
    PickingCaptureGuards guards;
    const auto device =
        NLS::Render::DriverRendererAccess::GetExplicitDevice(m_renderer.GetDriver());
    guards.deviceIdentity = device != nullptr ? device->GetCacheIdentity() : 0u;
    guards.pipelineStateBits = p_pso.bits.to_ullong();

    const auto* pickingShader = m_gameObjectPickingMaterial.GetShader();
    guards.pickingShader = pickingShader;
    guards.pickingShaderGeneration = pickingShader != nullptr ? pickingShader->GetGeneration() : 0u;

    const auto* helperShader = m_lightMaterial.GetShader();
    guards.helperShader = helperShader;
    guards.helperShaderGeneration = helperShader != nullptr ? helperShader->GetGeneration() : 0u;

    guards.colorAttachmentIdentity = m_gameObjectPickingFramebuffer.GetExplicitTextureHandle().get();
    guards.cameraHelperMesh = EDITOR_CONTEXT(editorResources)->GetMesh("Camera");
    guards.lightHelperMesh = EDITOR_CONTEXT(editorResources)->GetMesh("Vertical_Plane");
    guards.lightBillboardScale =
        GetSceneViewDebugDrawSettings(m_renderer).lightBillboardScale;
    const auto& helpers = GetSceneViewDebugDrawSettings(m_renderer);
    guards.showCameras = helpers.debugDrawEnabled && helpers.debugDrawCameraIcons;
    guards.showLights = helpers.debugDrawEnabled && helpers.debugDrawLightIcons;
    return guards;
}

bool PickingRenderPass::TryReuseCapturedPickingDrawCommands(
    const NLS::Editor::HitProxyPickingSignature& pickingSignature,
    const NLS::Render::PipelineState p_pso,
    const bool usesVisibleDrawSources,
    std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands)
{
    auto& cache = m_capturedPickingDrawCommands;
    if (cache.drawCommands.empty() ||
        cache.usesVisibleDrawSources != usesVisibleDrawSources ||
        !NLS::Editor::HitProxyPickingDrawCommandSignaturesMatch(
            cache.signature,
            pickingSignature) ||
        !(cache.guards == BuildPickingCaptureGuards(p_pso)))
    {
        return false;
    }

    NLS_PROFILE_NAMED_SCOPE("EditorPicking::ReuseDrawCommands");
    // The picked geometry is baked into immutable binding-set snapshots. Only
    // frame constants are per-slot, so refresh that single binding once per hit.
    std::shared_ptr<NLS::Render::RHIBindingSet> currentFrameBindingSet;
    if (auto* provider = m_renderer.GetFrameObjectBindingProvider(); provider != nullptr)
    {
        if (!provider->CaptureFrameBindingSet(currentFrameBindingSet))
            return false;
    }

    outDrawCommands.reserve(outDrawCommands.size() + cache.drawCommands.size());
    for (const auto& cachedDrawCommand : cache.drawCommands)
    {
        outDrawCommands.push_back(cachedDrawCommand);
        if (currentFrameBindingSet != nullptr)
            outDrawCommands.back().frameBindingSet = currentFrameBindingSet;
    }

    m_submittedPickRegistry = cache.pickRegistry;
    m_submittedPickIds = cache.pickIds;
    return true;
}

void PickingRenderPass::StoreCapturedPickingDrawCommands(
    const NLS::Editor::HitProxyPickingSignature& pickingSignature,
    const NLS::Render::PipelineState p_pso,
    const bool usesVisibleDrawSources,
    const std::vector<NLS::Render::RecordedDrawCommandInput>& drawCommands)
{
    auto& cache = m_capturedPickingDrawCommands;
    cache = {};
    // Frame-slot rings and indexed data cannot outlive their producing frame.
    if (!CanCacheEditorDrawCommands(drawCommands))
        return;

    if (m_gameObjectPickingMaterial.GetShader() == nullptr)
        return;

    for (const auto& drawCommand : drawCommands)
    {
        if (drawCommand.pipeline == nullptr ||
            drawCommand.materialBindingSet == nullptr ||
            drawCommand.mesh == nullptr)
        {
            return;
        }
    }

    cache.signature = pickingSignature;
    cache.guards = BuildPickingCaptureGuards(p_pso);
    cache.usesVisibleDrawSources = usesVisibleDrawSources;
    cache.drawCommands = drawCommands;
    cache.pickRegistry = m_submittedPickRegistry;
    cache.pickIds = m_submittedPickIds;
}

bool PickingRenderPass::TryReuseCachedPickingPixel(
    const PickingReadbackLifecycle<Engine::Scene>::Frame& frame,
    const uint64_t coordinateKey,
    Engine::GameObject*& outResult)
{
    auto& cache = m_cachedPickingPixels;
    if (!cache.valid ||
        !NLS::Editor::HitProxyPickingSignaturesMatch(cache.signature, frame.signature) ||
        !(cache.guards == m_capturedPickingDrawCommands.guards) ||
        m_capturedPickingDrawCommands.drawCommands.empty())
    {
        return false;
    }

    const auto found = cache.pickIdsByCoordinate.find(coordinateKey);
    if (found == cache.pickIdsByCoordinate.end())
        return false;

    // Resolve through the readable frame registry so a destroyed object is not
    // resurrected from a stale pointer the way a cached GameObject* would be.
    outResult = DecodePickingPickId(frame, found->second);
    return true;
}

void PickingRenderPass::StoreCachedPickingPixel(
    const PickingReadbackLifecycle<Engine::Scene>::Frame& frame,
    const uint64_t coordinateKey,
    const uint32_t pickId)
{
    auto& cache = m_cachedPickingPixels;
    if (!cache.valid ||
        !NLS::Editor::HitProxyPickingSignaturesMatch(cache.signature, frame.signature) ||
        !(cache.guards == m_capturedPickingDrawCommands.guards))
    {
        cache = {};
        cache.valid = true;
        cache.signature = frame.signature;
        cache.guards = m_capturedPickingDrawCommands.guards;
    }

    constexpr size_t kMaxCachedPickingPixels = 256u;
    if (cache.pickIdsByCoordinate.size() >= kMaxCachedPickingPixels)
        cache.pickIdsByCoordinate.clear();

    cache.pickIdsByCoordinate.insert_or_assign(coordinateKey, pickId);
}

void PreparePickingMaterial(uint32_t pickID, NLS::Render::Material& p_material)
{
	auto bytes = reinterpret_cast<uint8_t*>(&pickID);
	auto color = Maths::Vector4{ bytes[0] / 255.0f, bytes[1] / 255.0f, bytes[2] / 255.0f, 1.0f };

	p_material.Set("u_Diffuse", color);
}

uint32_t PickingRenderPass::RegisterPickableGameObject(Engine::GameObject& actor)
{
    return RegisterPickableInstance(actor.GetInstanceID());
}

uint32_t PickingRenderPass::RegisterPickableInstance(
    const NLS::InstanceID instanceId)
{
    const auto found = m_submittedPickIds.find(instanceId);
    if (found != m_submittedPickIds.end())
        return found->second;

    m_submittedPickRegistry.push_back(instanceId);
    const auto pickId = static_cast<uint32_t>(m_submittedPickRegistry.size());
    m_submittedPickIds.emplace(instanceId, pickId);
    return pickId;
}

void PickingRenderPass::CapturePickableModels(
    NLS::Render::PipelineState p_pso,
    Engine::Scene& p_scene,
    std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands)
{
    NLS_PROFILE_NAMED_SCOPE("PickingRenderPass::CapturePickableModels");
    auto modelPickingPso = CreateEditorUnculledPipelineState(p_pso);

    for (auto modelRenderer : p_scene.GetFastAccessComponents().modelRenderers)
    {
        auto& actor = *modelRenderer->gameobject();
        if (!actor.IsActive() || IsSceneObjectHidden(m_renderer, actor.GetInstanceID()))
            continue;

        auto* meshFilter = actor.GetComponent<Engine::MeshFilter>();
        auto* model = meshFilter != nullptr ? meshFilter->ResolveMesh() : nullptr;
        if (model == nullptr)
            continue;

        const auto& materials = modelRenderer->ResolveMaterials();
        const auto& modelMatrix = actor.GetTransform()->GetWorldMatrix();
        PreparePickingMaterial(RegisterPickableGameObject(actor), m_gameObjectPickingMaterial);

        for (size_t i = 0; i < model->GetSubMeshCount(); ++i)
        {
            const auto section = model->GetSubMeshView(i);
            auto* mesh = section ? section.get() : model;
            const auto slot = mesh->GetMaterialIndex();
            auto* sourceMaterial = slot < materials.size() ? materials[slot] : nullptr;
            auto stateMask = sourceMaterial && sourceMaterial->IsValid() ? sourceMaterial->GenerateStateMask() : m_gameObjectPickingMaterial.GenerateStateMask();
            NLS::Render::Drawable drawable;
            drawable.mesh = mesh;
            auto* shader = sourceMaterial ? sourceMaterial->ResolveShaderForLightMode("Picking") : nullptr;
            auto picking = shader ? sourceMaterial->CreateDynamicCopy() : nullptr;
            if (picking)
            {
                picking->SetShader(shader);
                PreparePickingMaterial(RegisterPickableGameObject(actor), *picking);
            }
            drawable.material = picking ? picking.get() : &m_gameObjectPickingMaterial;
            drawable.stateMask = stateMask;
            Engine::EngineDrawableDescriptor descriptor;
            descriptor.modelMatrix = modelMatrix;
            descriptor.requiresImmutableObjectBinding = true;
            drawable.AddDescriptor(std::move(descriptor));

            NLS::Render::MaterialPipelineStateOverrides unculledOverrides;
            unculledOverrides.culling = false;
            unculledOverrides.wireframe = false;

            NLS::Render::RecordedDrawCommandInput drawCommand;
            if (m_renderer.CaptureRecordedDrawCommand(
                    drawable,
                    unculledOverrides,
                    NLS::Render::EComparaisonAlgorithm::LESS,
                    picking ? "Picking" : "Forward",
                    drawCommand))
            {
                outDrawCommands.push_back(std::move(drawCommand));
            }
        }
    }
}

void PickingRenderPass::CapturePickableModelSources(
    const std::vector<Engine::ScenePickablePrimitiveDrawSource>& sources,
    std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands)
{
    NLS_PROFILE_NAMED_SCOPE("PickingRenderPass::CapturePickableModelSources");

    for (const auto& source : sources)
    {
        if (source.ownerInstanceId == NLS::InstanceID_None || source.mesh == nullptr || IsSceneObjectHidden(m_renderer, source.ownerInstanceId))
            continue;

        PreparePickingMaterial(RegisterPickableInstance(source.ownerInstanceId), m_gameObjectPickingMaterial);

        NLS::Render::Drawable drawable;
        drawable.mesh = source.mesh;
        auto* shader=source.material?source.material->ResolveShaderForLightMode("Picking"):nullptr;
        auto picking=shader?source.material->CreateDynamicCopy():nullptr;
        if(picking){picking->SetShader(shader);PreparePickingMaterial(RegisterPickableInstance(source.ownerInstanceId),*picking);}
        drawable.material = picking?picking.get():&m_gameObjectPickingMaterial;
        drawable.stateMask = source.stateMask;
        Engine::EngineDrawableDescriptor descriptor;
        descriptor.modelMatrix = source.worldMatrix;
        descriptor.requiresImmutableObjectBinding = true;
        drawable.AddDescriptor(std::move(descriptor));

        NLS::Render::MaterialPipelineStateOverrides unculledOverrides;
        unculledOverrides.culling = false;
        unculledOverrides.wireframe = false;

        NLS::Render::RecordedDrawCommandInput drawCommand;
        if (m_renderer.CaptureRecordedDrawCommand(
            drawable,
            unculledOverrides,
            NLS::Render::EComparaisonAlgorithm::LESS,
            picking?"Picking":"Forward",drawCommand))
        {
            outDrawCommands.push_back(std::move(drawCommand));
        }
    }
}

void PickingRenderPass::DrawPickableModels(
	NLS::Render::PipelineState p_pso,
	Engine::Scene& p_scene
)
{
	auto modelPickingPso = CreateEditorUnculledPipelineState(p_pso);

	for (auto modelRenderer : p_scene.GetFastAccessComponents().modelRenderers)
	{
		auto& actor = *modelRenderer->gameobject();

		if (actor.IsActive() && !IsSceneObjectHidden(m_renderer, actor.GetInstanceID()))
		{
            auto* meshFilter = actor.GetComponent<Engine::MeshFilter>();
            if (auto* model = meshFilter != nullptr ? meshFilter->ResolveMesh() : nullptr)
            {
                const auto& materials = modelRenderer->ResolveMaterials();
                const auto& modelMatrix = actor.GetTransform()->GetWorldMatrix();
                PreparePickingMaterial(RegisterPickableGameObject(actor), m_gameObjectPickingMaterial);

                for (size_t i = 0; i < model->GetSubMeshCount(); ++i)
                {
                    const auto section = model->GetSubMeshView(i);
                    auto* mesh = section ? section.get() : model;
                    const auto slot = mesh->GetMaterialIndex();
                    auto* material = slot < materials.size() ? materials[slot] : nullptr;
                    NLS::Render::Drawable drawable;
                    drawable.mesh = mesh;
                    drawable.material = &m_gameObjectPickingMaterial;
                    drawable.stateMask = material && material->IsValid() ? material->GenerateStateMask() : m_gameObjectPickingMaterial.GenerateStateMask();
                    drawable.AddDescriptor<Engine::EngineDrawableDescriptor>({modelMatrix});
                    NLS::Render::MaterialPipelineStateOverrides overrides;
                    overrides.culling = false;
                    m_renderer.DrawEntity(drawable, overrides);
                }
            }
        }
	}
}

void PickingRenderPass::DrawPickableModelSources(
    const std::vector<Engine::ScenePickablePrimitiveDrawSource>& sources)
{
    for (const auto& source : sources)
    {
        if (source.ownerInstanceId == NLS::InstanceID_None || source.mesh == nullptr || IsSceneObjectHidden(m_renderer, source.ownerInstanceId))
            continue;

        PreparePickingMaterial(RegisterPickableInstance(source.ownerInstanceId), m_gameObjectPickingMaterial);

        NLS::Render::Drawable drawable;
        drawable.mesh = source.mesh;
        auto* shader=source.material?source.material->ResolveShaderForLightMode("Picking"):nullptr;
        auto picking=shader?source.material->CreateDynamicCopy():nullptr;
        if(picking){picking->SetShader(shader);PreparePickingMaterial(RegisterPickableInstance(source.ownerInstanceId),*picking);}
        drawable.material = picking?picking.get():&m_gameObjectPickingMaterial;
        drawable.stateMask = source.stateMask;
        drawable.AddDescriptor<Engine::EngineDrawableDescriptor>({
            source.worldMatrix
        });

        NLS::Render::MaterialPipelineStateOverrides unculledOverrides;
        unculledOverrides.culling = false;
        unculledOverrides.wireframe = false;
        m_renderer.DrawEntity(drawable, unculledOverrides,NLS::Render::EComparaisonAlgorithm::LESS,picking?"Picking":"Forward");
    }
}

void PickingRenderPass::DrawPickableCameras(
	NLS::Render::PipelineState p_pso,
	Engine::Scene& p_scene
)
{
    const auto& helpers = GetSceneViewDebugDrawSettings(m_renderer);
    if (!helpers.debugDrawEnabled || !helpers.debugDrawCameraIcons) return;
	auto cameraPickingPso = CreateEditorOverlayPipelineState(p_pso);

	for (auto camera : p_scene.GetFastAccessComponents().cameras)
	{
		auto& actor = *camera->gameobject();

		if (actor.IsActive() && !IsSceneObjectHidden(m_renderer, actor.GetInstanceID()))
		{
			PreparePickingMaterial(RegisterPickableGameObject(actor), m_gameObjectPickingMaterial);
			auto& cameraMesh = *EDITOR_CONTEXT(editorResources)->GetMesh("Camera");
            auto translation = Maths::Matrix4::Translation(actor.GetTransform()->GetWorldPosition());
            auto rotation = Maths::Quaternion::ToMatrix4(actor.GetTransform()->GetWorldRotation());
			auto modelMatrix = translation * rotation;
            const auto& frame = m_renderer.GetFrameDescriptor();
            const auto icon = ComputeSceneIconPresentation(*frame.camera, actor.GetTransform()->GetWorldPosition(), frame.renderHeight, EDITOR_CONTEXT(editorResources)->GetMesh("Camera")->GetBounds().size.y, helpers.lightBillboardScale, helpers.icons3D, helpers.fadeGizmos, 2.0f, helpers.gizmoFadeSize);
            if (icon.opacity <= 0.0f) continue;
            modelMatrix = modelMatrix * Maths::Matrix4::Scaling(Maths::Vector3(icon.scale, icon.scale, icon.scale));

			m_debugModelRenderer.DrawMeshWithSingleMaterial(cameraPickingPso, cameraMesh, m_gameObjectPickingMaterial, modelMatrix);
		}
	}
}

void PickingRenderPass::CapturePickableCameras(
    NLS::Render::PipelineState p_pso,
    Engine::Scene& p_scene,
    std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands)
{
    NLS_PROFILE_NAMED_SCOPE("PickingRenderPass::CapturePickableCameras");
    const auto& helpers = GetSceneViewDebugDrawSettings(m_renderer);
    if (!helpers.debugDrawEnabled || !helpers.debugDrawCameraIcons) return;
    auto cameraPickingPso = CreateEditorOverlayPipelineState(p_pso);
    auto* cameraMesh = EDITOR_CONTEXT(editorResources)->GetMesh("Camera");
    if (cameraMesh == nullptr)
        return;

    for (auto camera : p_scene.GetFastAccessComponents().cameras)
    {
        auto& actor = *camera->gameobject();
        if (!actor.IsActive() || IsSceneObjectHidden(m_renderer, actor.GetInstanceID()))
            continue;

        PreparePickingMaterial(RegisterPickableGameObject(actor), m_gameObjectPickingMaterial);
        auto translation = Maths::Matrix4::Translation(actor.GetTransform()->GetWorldPosition());
        auto rotation = Maths::Quaternion::ToMatrix4(actor.GetTransform()->GetWorldRotation());
        auto modelMatrix = translation * rotation;
            const auto& frame = m_renderer.GetFrameDescriptor();
            const auto icon = ComputeSceneIconPresentation(*frame.camera, actor.GetTransform()->GetWorldPosition(), frame.renderHeight, EDITOR_CONTEXT(editorResources)->GetMesh("Camera")->GetBounds().size.y, helpers.lightBillboardScale, helpers.icons3D, helpers.fadeGizmos, 2.0f, helpers.gizmoFadeSize);
            if (icon.opacity <= 0.0f) continue;
            modelMatrix = modelMatrix * Maths::Matrix4::Scaling(Maths::Vector3(icon.scale, icon.scale, icon.scale));
        m_debugModelRenderer.CaptureMeshDrawCommandsWithSingleMaterial(
            cameraPickingPso,
            *cameraMesh,
            m_gameObjectPickingMaterial,
            modelMatrix,
            outDrawCommands,
            true);
    }
}

void PickingRenderPass::DrawPickableLights(
	NLS::Render::PipelineState p_pso,
	Engine::Scene& p_scene
)
{
    const auto& helpers = GetSceneViewDebugDrawSettings(m_renderer);
    if (!helpers.debugDrawEnabled || !helpers.debugDrawLightIcons) return;
    const auto lightBillboardScale = helpers.lightBillboardScale;
	if (lightBillboardScale > 0.001f)
	{
		auto lightPickingPso = CreateEditorOverlayPipelineState(p_pso);

		m_lightMaterial.Set<float>("u_Scale", lightBillboardScale * 0.1f);

		for (auto light : p_scene.GetFastAccessComponents().lights)
		{
			auto& actor = *light->gameobject();

			if (actor.IsActive() && !IsSceneObjectHidden(m_renderer, actor.GetInstanceID()))
			{
				const auto& frame = m_renderer.GetFrameDescriptor();
                const auto icon = ComputeSceneIconPresentation(*frame.camera, actor.GetTransform()->GetWorldPosition(), frame.renderHeight, EDITOR_CONTEXT(editorResources)->GetMesh("Vertical_Plane")->GetBounds().size.y, helpers.lightBillboardScale, helpers.icons3D, helpers.fadeGizmos, 0.1f, helpers.gizmoFadeSize);
                if (icon.opacity <= 0.0f)
                    continue;
                m_lightMaterial.Set<float>("u_Scale", ComputeLightBillboardShaderScale(*frame.camera, actor.GetTransform()->GetWorldPosition(), icon, helpers.icons3D));
                PreparePickingMaterial(RegisterPickableGameObject(actor), m_lightMaterial);
                auto& lightMesh = *EDITOR_CONTEXT(editorResources)->GetMesh("Vertical_Plane");
                auto modelMatrix = Maths::Matrix4::Translation(actor.GetTransform()->GetWorldPosition());

                m_debugModelRenderer.DrawMeshWithSingleMaterial(lightPickingPso, lightMesh, m_lightMaterial, modelMatrix);
            }
        }
    }
}

void PickingRenderPass::CapturePickableLights(
    NLS::Render::PipelineState p_pso,
    Engine::Scene& p_scene,
    std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands)
{
    NLS_PROFILE_NAMED_SCOPE("PickingRenderPass::CapturePickableLights");
    const auto& helpers = GetSceneViewDebugDrawSettings(m_renderer);
    if (!helpers.debugDrawEnabled || !helpers.debugDrawLightIcons) return;
    const auto lightBillboardScale = helpers.lightBillboardScale;
    if (lightBillboardScale <= 0.001f)
        return;

    auto lightPickingPso = CreateEditorOverlayPipelineState(p_pso);
    auto* lightMesh = EDITOR_CONTEXT(editorResources)->GetMesh("Vertical_Plane");
    if (lightMesh == nullptr)
        return;
    m_lightMaterial.Set<float>("u_Scale", lightBillboardScale * 0.1f);

    for (auto light : p_scene.GetFastAccessComponents().lights)
    {
        auto& actor = *light->gameobject();
        if (!actor.IsActive() || IsSceneObjectHidden(m_renderer, actor.GetInstanceID()))
            continue;

        const auto& frame = m_renderer.GetFrameDescriptor();
        const auto icon = ComputeSceneIconPresentation(*frame.camera, actor.GetTransform()->GetWorldPosition(), frame.renderHeight, EDITOR_CONTEXT(editorResources)->GetMesh("Vertical_Plane")->GetBounds().size.y, helpers.lightBillboardScale, helpers.icons3D, helpers.fadeGizmos, 0.1f, helpers.gizmoFadeSize);
        if (icon.opacity <= 0.0f)
            continue;
        m_lightMaterial.Set<float>("u_Scale", ComputeLightBillboardShaderScale(*frame.camera, actor.GetTransform()->GetWorldPosition(), icon, helpers.icons3D));
        PreparePickingMaterial(RegisterPickableGameObject(actor), m_lightMaterial);
        auto modelMatrix = Maths::Matrix4::Translation(actor.GetTransform()->GetWorldPosition());
        m_debugModelRenderer.CaptureMeshDrawCommandsWithSingleMaterial(
            lightPickingPso,
            *lightMesh,
            m_lightMaterial,
            modelMatrix,
            outDrawCommands,
            true);
    }
}
