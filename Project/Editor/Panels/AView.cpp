#include "Panels/AView.h"
#include "UI/EditorUiScale.h"
#include "Panels/EditorPanelPrimitives.h"
#include "Panels/ViewFrameLifecycle.h"
#include "Core/EditorActions.h"
#include "Core/EditorCameraPerformanceBenchmark.h"
#include "Debug/Logger.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/Core/RendererStats.h"
#include "Rendering/FrameGraph/ExternalResourceBridge.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "Settings/EditorSettings.h"
#include "Profiling/Profiler.h"
#include "ServiceLocator.h"
#include <UI/Controls/Image.h>
#include <UI/Controls/Label.h>
#include <Rendering/RHI/Core/RHIRenderSurfaceConvention.h>
#include <Windowing/Window.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>
#include <cmath>

#if defined(__APPLE__)
#include "Rendering/MetalViewportRenderer.h"
#endif

using namespace NLS;
using namespace NLS::Editor;

namespace
{
    void HashCombine(uint64_t& seed, const uint64_t value)
    {
        seed ^= value + 0x9E3779B97F4A7C15ull + (seed << 6u) + (seed >> 2u);
    }

    void HashCombineFloat(uint64_t& seed, const float value)
    {
        uint32_t bits = 0u;
        static_assert(sizeof(bits) == sizeof(value));
        std::memcpy(&bits, &value, sizeof(value));
        HashCombine(seed, static_cast<uint64_t>(bits));
    }

    void HashCombineVector3(uint64_t& seed, const Maths::Vector3& value)
    {
        HashCombineFloat(seed, value.x);
        HashCombineFloat(seed, value.y);
        HashCombineFloat(seed, value.z);
    }

    void HashCombineQuaternion(uint64_t& seed, const Maths::Quaternion& value)
    {
        HashCombineFloat(seed, value.x);
        HashCombineFloat(seed, value.y);
        HashCombineFloat(seed, value.z);
        HashCombineFloat(seed, value.w);
    }

    const char* ToStaticFrameCacheReasonScope(
        const StaticFrameCacheDecisionReason reason)
    {
        switch (reason)
        {
        case StaticFrameCacheDecisionReason::Hit:
            return "AView::StaticCacheHit";
        case StaticFrameCacheDecisionReason::Disabled:
            return "AView::StaticCacheMiss::Disabled";
        case StaticFrameCacheDecisionReason::Invalid:
            return "AView::StaticCacheMiss::Invalid";
        case StaticFrameCacheDecisionReason::MissingImage:
            return "AView::StaticCacheMiss::MissingImage";
        case StaticFrameCacheDecisionReason::MissingTextureView:
            return "AView::StaticCacheMiss::MissingTextureView";
        case StaticFrameCacheDecisionReason::MissingKey:
            return "AView::StaticCacheMiss::MissingKey";
        case StaticFrameCacheDecisionReason::KeyChanged:
            return "AView::StaticCacheMiss::KeyChanged";
        case StaticFrameCacheDecisionReason::Resized:
            return "AView::StaticCacheMiss::Resized";
        case StaticFrameCacheDecisionReason::ImmediateReadback:
            return "AView::StaticCacheMiss::ImmediateReadback";
        case StaticFrameCacheDecisionReason::ForcedRender:
            return "AView::StaticCacheMiss::ForcedRender";
        case StaticFrameCacheDecisionReason::None:
        default:
            return "AView::StaticCacheMiss::None";
        }
    }

    std::optional<Render::ThreadedFrameTelemetry> TryGetAvailableThreadedFrameTelemetry(
        Render::Driver* driver)
    {
        if (driver == nullptr ||
            !Render::DriverRendererAccess::IsThreadedRenderingEnabled(*driver))
        {
            return std::nullopt;
        }

        return Render::DriverRendererAccess::TryGetThreadedFrameTelemetry(*driver);
    }

}

AView::AView(UI::PanelSpec spec) : UI::Panel(std::move(spec))
{
}

AView::~AView()
{
    SetOutputTextureView({});
}

void AView::SetOutputTextureView(std::shared_ptr<Render::RHITextureView> view)
{
    if (m_outputTextureView == view) return;
    if (m_outputTextureId.IsValid())
        if (auto* driver = Render::TryGetLocatedDriver())
            Render::DriverUIAccess::ReleaseUiTextureView(*driver, m_outputTextureView);
    m_outputTextureId = {};
    m_outputTextureView = std::move(view);
}

void AView::Update(float deltaTime)
{
    m_frameDeltaSeconds = deltaTime;
}

void AView::OnOpenChanged(bool opened)
{
    if (!opened)
    {
        m_viewportImageAvailableForInput = false;
        m_imageWindowRect = {};
    }
}

Maths::Rect AView::ResolveViewportRect(float width, float height) const
{
    return {0, 0, width, height};
}

Maths::Rect AView::ResolveContentRect(Maths::Rect viewportRect)
{
    return viewportRect;
}

Maths::Rect AView::ResolvePresentedImage(Maths::Rect viewportRect)
{
    return viewportRect;
}

std::unique_ptr<UI::UIElement> AView::BuildContent(float width, float height)
{
    if (m_pendingSurface)
        return std::move(m_pendingSurface);
    Maths::Rect viewport;
    auto root = BuildViewportSurface(width, height, viewport);
    if (viewport.width > 0.0f && viewport.height > 0.0f)
        UpdateViewportLayers(*root, viewport, nullptr);
    return root;
}

void AView::UpdateContent(UI::UIElement& root, float width, float height)
{
    Maths::Rect viewport;
    auto next = BuildViewportSurface(width, height, viewport);
    if (viewport.width > 0 && viewport.height > 0 && UpdateViewportLayers(*next, viewport, &root))
        return;

    m_pendingSurface = std::move(next);
    MarkContentDirty();
}

std::unique_ptr<UI::UIElement> AView::BuildViewportSurface(float width, float height, Maths::Rect& viewport)
{
    m_imageWindowRect = {};
    viewport = ResolveViewportRect(width, height);
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "viewport-root");
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = {width, height};
    layout.clipChildren = true;
    root->SetLayout(layout);
    ApplyPanelSurface(*root);
    if (viewport.width <= 0.0f || viewport.height <= 0.0f) return root;

    const auto rect = GetRect();
    m_viewportWindowRect = {rect.x + viewport.x, rect.y + viewport.y,
        viewport.width, viewport.height};
    // Displacement shrinks the rendered content while the overlay viewport stays full.
    const auto content = ResolveContentRect(viewport);
    m_imageWindowRect = {rect.x + content.x, rect.y + content.y, content.width, content.height};

    SyncViewToCurrentContentRegion({content.width, content.height});
    UpdatePreRenderOverlayCameraMatrices();
    BeforeRenderViewport();
    auto* driver = Render::TryGetLocatedDriver();
#if defined(__APPLE__)
    if (!IsSceneRendererAvailable() && driver && driver->GetActiveGraphicsBackend() == Render::EGraphicsBackend::METAL)
    {
        if (!m_metalViewportRenderer)
            m_metalViewportRenderer = CreateMetalViewportRenderer(*driver, GetName());
        if (m_metalViewportRenderer && m_metalViewportRenderer->Render(
                m_lastResolvedViewSize.first, m_lastResolvedViewSize.second, GetCamera(), GetScene()))
        {
            SetOutputTextureView(m_metalViewportRenderer->GetOutputTextureView());
            AfterRenderFrame();
        }
    }
    else
#endif
    {
        if (!std::exchange(m_skipNextRenderFrame, false) && !ShouldDeferRenderFrame())
            Render(m_lastResolvedViewSize.first, m_lastResolvedViewSize.second);
    }

    m_viewportImageAvailableForInput = false;
    const auto imageRect = ResolvePresentedImage(content);
    m_imageWindowRect = {rect.x + imageRect.x, rect.y + imageRect.y,
        imageRect.width, imageRect.height};
    if (m_outputTextureView && driver)
    {
        if (!m_outputTextureId.IsValid())
            m_outputTextureId = Render::DriverUIAccess::RegisterUiTextureView(*driver, m_outputTextureView,
                RequiresRetiredFrameConsumption() ? UI::UiTextureSynchronizationScope::PreviousFrameOrStatic
                                                  : UI::UiTextureSynchronizationScope::SameFrameProducer);
        if (m_outputTextureId.IsValid())
        {
            auto image = std::make_unique<UI::Image>("framebuffer");
            UI::ImageOptions options;
            options.textureId = m_outputTextureId.value;
            options.textureGeneration = m_outputTextureId.generation;
            options.textureWidth = m_lastResolvedViewSize.first;
            options.textureHeight = m_lastResolvedViewSize.second;
            const auto convention = Render::GetRenderSurfaceConvention(driver->GetNativeDeviceInfo().backend);
            if (convention.RequiresPresentedTextureVerticalFlip())
            {
                options.hasTextureUv = true;
                options.uvTopLeft = {0, 1};
                options.uvBottomRight = {1, 0};
            }
            (void)image->Synchronize(options);
            auto clip = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "viewport-image-clip");
            layout.offsetMin = {viewport.x, viewport.y};
            layout.size = {viewport.width, viewport.height};
            clip->SetLayout(layout);
            layout.offsetMin = {imageRect.x - viewport.x, imageRect.y - viewport.y};
            layout.size = {imageRect.width, imageRect.height};
            image->SetLayout(layout);
            clip->AddChild(std::move(image));
            root->AddChild(std::move(clip));
            m_viewportImageAvailableForInput = true;
        }
    }
    else if (!IsSceneRendererAvailable())
    {
        auto label = std::make_unique<UI::Label>("scene-renderer-unavailable");
        label->SetText("Viewport rendering is unavailable on this backend.");
        layout.size = {width, 24};
        label->SetLayout(layout);
        root->AddChild(std::move(label));
    }
    return root;
}

void AView::InitFrame()
{
	m_renderer->AddDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>(
		CreateSceneDescriptor()
	);
}

void AView::EnsureRenderer()
{
}

void AView::Render()
{
	auto [winWidth, winHeight] = GetSafeSize();
	Render(winWidth, winHeight);
}

void AView::RequestSkipNextRenderFrame()
{
    m_skipNextRenderFrame = true;
}

std::pair<uint16_t, uint16_t> AView::ResolveRenderSize(Maths::Vector2 available) const
{
    const auto scale = EditorUiScale::FromWindow(*EDITOR_CONTEXT(window)).pixelsPerPoint;
    const auto pixels = [scale](float points)
    {
        return static_cast<uint16_t>((std::clamp)(std::round(points * scale), 0.0f, static_cast<float>((std::numeric_limits<uint16_t>::max)())));
    };
    return {pixels(available.x), pixels(available.y)};
}

void AView::SyncViewToCurrentContentRegion(Maths::Vector2 availableContentRegion)
{
    m_resizedViewThisFrame = false;

	const float clampedWidth = std::clamp(
		availableContentRegion.x,
		0.0f,
		static_cast<float>(std::numeric_limits<uint16_t>::max()));
	const float clampedHeight = std::clamp(
		availableContentRegion.y,
		0.0f,
		static_cast<float>(std::numeric_limits<uint16_t>::max()));

	const auto winWidth = static_cast<uint16_t>(clampedWidth);
	const auto winHeight = static_cast<uint16_t>(clampedHeight);

    std::pair<uint16_t, uint16_t> requestedSize = ResolveRenderSize({float(winWidth), float(winHeight)});
    auto* driver = Render::TryGetLocatedDriver();
#if defined(__APPLE__)
    if (!IsSceneRendererAvailable() &&
        driver != nullptr &&
        driver->GetActiveGraphicsBackend() == Render::EGraphicsBackend::METAL)
    {
        m_resizedViewThisFrame = m_lastResolvedViewSize != requestedSize;
        if (m_resizedViewThisFrame)
            InvalidateStaticFrameCache();

        // Metal previews own their output texture and must not resize the legacy framebuffer.
        m_lastResolvedViewSize = requestedSize;
        m_pendingResolvedViewSize.reset();
        return;
    }
#endif
    const bool threadedRendering =
        driver != nullptr &&
        Render::DriverRendererAccess::IsThreadedRenderingEnabled(*driver);
    auto currentTelemetry = TryGetAvailableThreadedFrameTelemetry(driver);

    if (threadedRendering &&
        (ShouldDeferRetirementAwareViewResizeUntilTelemetryAvailable(
                requestedSize,
                m_lastResolvedViewSize,
                RequiresImmediateRetiredFrameReadback(),
                currentTelemetry.has_value()) ||
            (currentTelemetry.has_value() &&
                ShouldDeferRetirementAwareViewResize(
                    requestedSize,
                    m_lastResolvedViewSize,
                    RequiresImmediateRetiredFrameReadback(),
                    currentTelemetry.value()))))
    {
        m_pendingResolvedViewSize = requestedSize;
        return;
    }

    if (!ApplyResolvedViewSize(requestedSize.first, requestedSize.second))
    {
        return;
    }
}

void AView::Render(const uint16_t p_width, const uint16_t p_height)
{
	NLS_PROFILE_NAMED_SCOPE(GetName().c_str());
    const EditorCameraPerformanceStageScope cameraPerformanceStageScope(
        EditorCameraPerformanceStage::SceneRender);
    m_lastRenderFramePublished = false;
    if (!IsSceneRendererAvailable())
    {
        if (!m_loggedSceneRendererUnavailable)
        {
            NLS_LOG_INFO(
                "AView: skipping scene renderer for panel=" +
                GetName() +
                " because the active backend does not provide scene rendering.");
            m_loggedSceneRendererUnavailable = true;
        }
        return;
    }
    const bool logStartupRenderStages = []()
    {
        static bool shouldLog = true;
        const bool result = shouldLog;
        shouldLog = false;
        return result;
    }();
    auto startupStageBegin = std::chrono::steady_clock::now();
    auto logStartupRenderStage =
        [&startupStageBegin, logStartupRenderStages, this](const char* stage)
        {
            if (!logStartupRenderStages)
                return;

            const auto now = std::chrono::steady_clock::now();
            NLS_LOG_INFO(
                std::string("[Startup] AView::Render panel=") +
                GetName() +
                " stage " +
                stage +
                " elapsedMs=" +
                std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(now - startupStageBegin).count()));
            startupStageBegin = now;
        };
	auto camera = GetCamera();
	auto scene = GetScene();
    logStartupRenderStage("ResolveCameraScene");

	if (p_width > 0 && p_height > 0 && camera && scene)
	{
        const auto staticFrameCacheKey = BuildStaticFrameCacheKey(*camera, *scene, p_width, p_height);
        logStartupRenderStage("BuildStaticFrameCacheKey");
        auto* cacheDriver = Render::TryGetLocatedDriver();
        const bool staticFrameCacheRequiresTextureView =
            cacheDriver != nullptr &&
            Render::DriverRendererAccess::HasExplicitRHI(*cacheDriver);
        const bool forceStaticFrameRender =
            ShouldForceStaticFrameRender() ||
            (cacheDriver != nullptr &&
                Render::DriverUIAccess::ShouldForceRenderDocCaptureFrameRender(*cacheDriver));
        logStartupRenderStage("ResolveStaticFrameCacheInputs");

        auto resolveStaticFrameCacheDecision = [&]() {
            if (!ShouldUseStaticFrameCache())
                return StaticFrameCacheDecisionReason::Disabled;
            if (!m_staticFrameCacheValid)
                return StaticFrameCacheDecisionReason::Invalid;
            if (staticFrameCacheRequiresTextureView && m_outputTextureView == nullptr)
                return StaticFrameCacheDecisionReason::MissingTextureView;
            if (!m_lastStaticFrameCacheKey.has_value())
                return StaticFrameCacheDecisionReason::MissingKey;
            if (m_lastStaticFrameCacheKey.value() != staticFrameCacheKey)
            {
                TraceStaticFrameCacheKeyChanged(
                    m_lastStaticFrameCacheKey.value(),
                    staticFrameCacheKey);
                return StaticFrameCacheDecisionReason::KeyChanged;
            }
            if (m_resizedViewThisFrame)
                return StaticFrameCacheDecisionReason::Resized;
            if (RequiresImmediateRetiredFrameReadback())
                return StaticFrameCacheDecisionReason::ImmediateReadback;
            if (forceStaticFrameRender)
                return StaticFrameCacheDecisionReason::ForcedRender;
            return StaticFrameCacheDecisionReason::Hit;
        };

        m_lastStaticFrameCacheDecisionReason = resolveStaticFrameCacheDecision();
        {
            NLS_PROFILE_NAMED_SCOPE(
                ToStaticFrameCacheReasonScope(m_lastStaticFrameCacheDecisionReason));
        }
        logStartupRenderStage("ResolveStaticFrameCacheDecision");
        if (m_lastStaticFrameCacheDecisionReason == StaticFrameCacheDecisionReason::Hit)
        {
            NLS_PROFILE_NAMED_SCOPE("AView::RenderSkippedStaticCache");
            return;
        }

        {
            NLS_PROFILE_NAMED_SCOPE("AView::EnsureRenderer");
            EnsureRenderer();
        }
        logStartupRenderStage("EnsureRenderer");
        if (m_renderer == nullptr)
            return;

        auto* driver = Render::TryGetLocatedDriver();
        const bool threadedRendering =
            driver != nullptr &&
            Render::DriverRendererAccess::IsThreadedRenderingEnabled(*driver);
        const bool delayMatrices = ShouldDelayRetirementAwareViewOverlayMatrices(
            RequiresRetiredFrameConsumption(), RequiresImmediateRetiredFrameReadback(), threadedRendering);
        const auto beforeTelemetrySnapshot = delayMatrices ? TryGetAvailableThreadedFrameTelemetry(driver) : std::nullopt;
        logStartupRenderStage("ResolveBeforeTelemetry");
        {
            NLS_PROFILE_NAMED_SCOPE("AView::InitFrame");
		    InitFrame();
        }
        logStartupRenderStage("InitFrame");

		Render::FrameDescriptor frameDescriptor;
		frameDescriptor.renderWidth = p_width;
		frameDescriptor.renderHeight = p_height;
		frameDescriptor.camera = camera;
			ConfigureFrameDescriptor(frameDescriptor);
		const auto& clearColor = camera->GetClearColor();
			// Multiple camera passes share this output. Changing the optimized
			// clear color recreates its texture and would discard earlier cameras.
			if (!frameDescriptor.outputViewport)
				m_fbo.SetOptimizedColorClearValue(clearColor.x, clearColor.y, clearColor.z, 1.0f);
		SetOutputTextureView(m_fbo.GetOrCreateExplicitColorView("Editor.AView.Output"));
        NLS::Render::SetExternalSceneOutputFramebuffer(frameDescriptor, &m_fbo);
        logStartupRenderStage("PrepareFrameDescriptor");

        bool rendererFrameActive = false;
        {
            NLS_PROFILE_NAMED_SCOPE("AView::RendererBeginFrame");
            const EditorCameraPerformanceStageScope stageScope(
                EditorCameraPerformanceStage::SceneRenderBeginFrame);
            m_renderer->SetLargeSceneSettings(EditorSettings::BuildLargeSceneSettings());
		    m_renderer->BeginFrame(frameDescriptor);
            rendererFrameActive = m_renderer->IsFrameActive();
            // One gather per view per frame drives the dithered LOD fade timers.
            if (auto* sceneDescriptor = m_renderer->TryGetDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>())
                sceneDescriptor->lodTransitionDeltaSeconds = m_frameDeltaSeconds;
        }
        logStartupRenderStage("RendererBeginFrame");
        ViewOverlayCameraMatrices submittedOverlayMatrices;
        submittedOverlayMatrices.view = camera->GetViewMatrix();
        submittedOverlayMatrices.projection = camera->GetProjectionMatrix();
		{
			NLS_PROFILE_NAMED_SCOPE("AView::DrawFrame");
			const EditorCameraPerformanceStageScope stageScope(
			    EditorCameraPerformanceStage::SceneRenderDrawFrame);
			DrawFrame();
		}
        logStartupRenderStage("DrawFrame");
        {
            NLS_PROFILE_NAMED_SCOPE("AView::RendererEndFrame");
		    const EditorCameraPerformanceStageScope stageScope(
		        EditorCameraPerformanceStage::SceneRenderEndFrame);
		    m_renderer->EndFrame();
        }
        logStartupRenderStage("RendererEndFrame");
        if (m_renderer->IsFrameInfoValid())
        {
            m_lastRenderedFrameInfo = m_renderer->GetFrameInfo();
        }
        std::optional<Render::ThreadedFrameTelemetry> postRenderDrainTelemetry;
        const bool hadInFlightFrameBeforeRender =
            beforeTelemetrySnapshot.has_value() &&
            beforeTelemetrySnapshot->inFlightFrameCount > 0u;
        if (ShouldDrainAfterRetirementAwareViewRender(
            RequiresRetiredFrameConsumption(),
            RequiresImmediateRetiredFrameReadback(),
            m_resizedViewThisFrame,
            RequiresSynchronizedRetiredFramePresentation(),
            hadInFlightFrameBeforeRender))
        {
            if (auto* driver = Render::TryGetLocatedDriver();
                driver != nullptr && Render::DriverRendererAccess::IsThreadedRenderingEnabled(*driver))
            {
                // Immediate readback consumers need the just-submitted offscreen frame retired.
                // Texture-only consumers can present the latest available texture without a CPU drain.
                {
                    NLS_PROFILE_NAMED_SCOPE("AView::DrainThreadedRendering");
	                const EditorCameraPerformanceStageScope stageScope(
	                    EditorCameraPerformanceStage::SceneRenderDrain);
                    if (Render::DriverRendererAccess::TryDrainThreadedRendering(*driver))
                    {
                        postRenderDrainTelemetry = TryGetAvailableThreadedFrameTelemetry(driver);
                        if (postRenderDrainTelemetry.has_value() && m_lastRenderedFrameInfo.has_value())
                        {
                            Render::RendererStats::ApplyThreadedFrameTelemetry(
                                postRenderDrainTelemetry.value(),
                                m_lastRenderedFrameInfo.value());
                        }
                    }
                }
                logStartupRenderStage("DrainThreadedRendering");
            }
        }
        const auto latestPublishedFrameId = threadedRendering && rendererFrameActive ? m_renderer->GetLastThreadedFrameId() : 0u;
        const bool framePublished = threadedRendering ? latestPublishedFrameId != 0u : rendererFrameActive;
        uint64_t latestRetiredFrameId = 0u;
        if (delayMatrices)
        {
            const auto afterTelemetrySnapshot = postRenderDrainTelemetry ? postRenderDrainTelemetry : TryGetAvailableThreadedFrameTelemetry(driver);
            if (afterTelemetrySnapshot)
                latestRetiredFrameId = afterTelemetrySnapshot->latestRetiredFrameId;
            else if (beforeTelemetrySnapshot)
                latestRetiredFrameId = beforeTelemetrySnapshot->latestRetiredFrameId;
        }
        m_lastRenderFramePublished = framePublished;
        logStartupRenderStage("ResolveAfterTelemetry");
        // The dock checks for unchanged UI before the render thread retires this frame.
        // Invalidate its presentation on publication. GPU ordering still belongs to the driver.
        if (framePublished && driver != nullptr && m_outputTextureView != nullptr)
        {
            Render::DriverUIAccess::NotifyUiTextureContentChanged(
                *driver,
                m_outputTextureView);
        }
        {
            NLS_PROFILE_NAMED_SCOPE("AView::UpdateSubmittedOverlayCameraMatrices");
            UpdateSubmittedOverlayCameraMatrices(
                submittedOverlayMatrices,
                threadedRendering,
                framePublished,
                latestPublishedFrameId,
                latestRetiredFrameId);
        }
        logStartupRenderStage("UpdateSubmittedOverlayCameraMatrices");
        {
            NLS_PROFILE_NAMED_SCOPE("AView::AfterRenderFrame");
		    AfterRenderFrame();
        }
        logStartupRenderStage("AfterRenderFrame");
        CommitStaticFrameCacheKey(staticFrameCacheKey);
        m_staticFrameCacheValid = ShouldUseStaticFrameCache();
        logStartupRenderStage("CommitStaticFrameCache");
	}
}

bool AView::WasLastRenderFramePublished() const
{
    return m_lastRenderFramePublished;
}

void AView::ConfigureFrameDescriptor(Render::FrameDescriptor& descriptor)
{
    if (!NLS::Core::ServiceLocator::Contains<EditorActions>())
        return;
    auto& play=EDITOR_EXEC(GetRuntimePlaySession());
    if(play.IsActive() && GetScene()==EDITOR_CONTEXT(sceneManager).GetCurrentScene())
    {
        descriptor.gameTime=play.GetFrame().time;
        descriptor.playSessionId=play.GetSessionId();
        descriptor.simulationFrame=play.GetFrame().frameIndex;
    }
}

void AView::DrawFrame()
{
	m_renderer->DrawFrame();
}

void AView::AfterRenderFrame()
{
}

void AView::BeforeRenderViewport()
{
}

bool AView::UpdateViewportLayers(UI::UIElement& next, Maths::Rect, UI::UIElement* live)
{
    if (!live)
        return false;
    auto* image = dynamic_cast<UI::Image*>(live->FindByName("framebuffer"));
    const auto* nextImage = dynamic_cast<UI::Image*>(next.FindByName("framebuffer"));
    if (!image || !nextImage)
        return !image && !nextImage && live->GetChildren().size() == next.GetChildren().size();
    auto* clip = live->FindByName("viewport-image-clip");
    auto* nextClip = next.FindByName("viewport-image-clip");
    if (!clip || !nextClip)
        return false;
    clip->SetLayout(nextClip->GetAuthoredLayout());
    image->SetLayout(nextImage->GetAuthoredLayout());
    (void)image->Synchronize(nextImage->GetOptions());
    return true;
}

bool AView::RequiresRetiredFrameConsumption() const
{
    return m_requiresRetiredFrameConsumption;
}

void AView::SetRequiresRetiredFrameConsumption(const bool requiresRetiredFrameConsumption)
{
    m_requiresRetiredFrameConsumption = requiresRetiredFrameConsumption;
}

bool AView::RequiresImmediateRetiredFrameReadback() const
{
    return m_requiresImmediateRetiredFrameReadback;
}

void AView::SetRequiresImmediateRetiredFrameReadback(
    const bool requiresImmediateRetiredFrameReadback)
{
    m_requiresImmediateRetiredFrameReadback = requiresImmediateRetiredFrameReadback;
}

bool AView::IsSceneRendererAvailable() const
{
    auto* driver = Render::TryGetLocatedDriver();
    if (driver == nullptr)
        return false;

    const auto device = Render::DriverRendererAccess::GetExplicitDevice(*driver);
    return device != nullptr && device->GetCapabilities().GetFeature(
        Render::RHIDeviceFeature::CurrentSceneRenderer).supported;
}

bool AView::RequiresSynchronizedRetiredFramePresentation() const
{
    return false;
}

bool AView::ShouldUseStaticFrameCache() const
{
    return m_staticFrameCacheEnabled;
}

uint64_t AView::BuildStaticFrameCacheKey(
    const Render::Camera& camera,
    const Engine::Scene& scene,
    const uint16_t width,
    const uint16_t height) const
{
    uint64_t seed = 0xCACE5EEDBADC0DEull;
    HashCombine(seed, static_cast<uint64_t>(width));
    HashCombine(seed, static_cast<uint64_t>(height));
    HashCombine(seed, scene.GetRenderContentRevision());
    // The renderer reports a scene-scoped revision that advances only when its
    // own synchronization observed a render-affecting change. That signal is
    // strictly narrower than the process-wide material/mesh mutation epochs,
    // which also advance for unrelated resource lifetime events (thumbnail
    // generation, asset reloads) and would otherwise make this cache miss on
    // every frame.
    //
    // This key is built before EnsureRenderer() runs, so the first frame of a
    // view has no renderer yet. That case must contribute the same value the
    // fresh renderer reports (zero) rather than a process-wide epoch: hashing a
    // different component here would make the first frame key unmatchable by the
    // second frame and the cache could never hit.
    HashCombine(seed, m_renderer != nullptr
        ? m_renderer->GetSceneRenderContentRevision()
        : 0u);
    HashCombine(seed, static_cast<uint64_t>(camera.GetProjectionMode()));
    HashCombine(seed, static_cast<uint64_t>(camera.GetVisibleLayerMask()));
    HashCombine(seed, camera.HasFrustumGeometryCulling() ? 1u : 0u);
    HashCombine(seed, camera.HasFrustumLightCulling() ? 1u : 0u);
    HashCombineFloat(seed, camera.GetFov());
    HashCombineFloat(seed, camera.GetSize());
    HashCombineFloat(seed, camera.GetNear());
    HashCombineFloat(seed, camera.GetFar());
    HashCombineVector3(seed, camera.GetPosition());
    HashCombineQuaternion(seed, camera.GetRotation());
    HashCombineVector3(seed, camera.GetClearColor());
    HashCombine(seed, camera.GetClearColorBuffer() ? 1u : 0u);
    HashCombine(seed, camera.GetClearDepthBuffer() ? 1u : 0u);
    HashCombine(seed, camera.GetClearStencilBuffer() ? 1u : 0u);
    return seed;
}

void AView::TraceStaticFrameCacheKeyChanged(
    const uint64_t previousKey,
    const uint64_t currentKey) const
{
    (void)previousKey;
    (void)currentKey;
}

void AView::CommitStaticFrameCacheKey(const uint64_t staticFrameCacheKey)
{
    m_lastStaticFrameCacheKey = staticFrameCacheKey;
}

bool AView::ShouldForceStaticFrameRender() const
{
    return false;
}

bool AView::ShouldDeferRenderFrame() const
{
    return false;
}

bool AView::ApplyResolvedViewSize(const uint16_t p_width, const uint16_t p_height)
{
    m_resizedViewThisFrame = m_lastResolvedViewSize.first != p_width ||
        m_lastResolvedViewSize.second != p_height;

    if (m_resizedViewThisFrame)
    {
        auto* driver = Render::TryGetLocatedDriver();
        const bool threadedRendering =
            driver != nullptr &&
            Render::DriverRendererAccess::IsThreadedRenderingEnabled(*driver);
        const auto currentTelemetry = TryGetAvailableThreadedFrameTelemetry(driver);
        if (threadedRendering &&
            (ShouldDeferRetirementAwareViewResizeUntilTelemetryAvailable(
                    { p_width, p_height },
                    m_lastResolvedViewSize,
                    RequiresImmediateRetiredFrameReadback(),
                    currentTelemetry.has_value()) ||
                (currentTelemetry.has_value() &&
                    ShouldDeferRetirementAwareViewResize(
                        { p_width, p_height },
                        m_lastResolvedViewSize,
                        RequiresImmediateRetiredFrameReadback(),
                        currentTelemetry.value()))))
        {
            m_pendingResolvedViewSize = { p_width, p_height };
            m_resizedViewThisFrame = false;
            return false;
        }

        SetOutputTextureView({});
        InvalidateStaticFrameCache();
    }

    m_lastResolvedViewSize = { p_width, p_height };
    m_fbo.Resize(p_width, p_height);
    SetOutputTextureView(m_fbo.GetOrCreateExplicitColorView("Editor.AView.Output"));
    m_pendingResolvedViewSize.reset();
    return true;
}

void AView::SetStaticFrameCacheEnabled(const bool enabled)
{
    m_staticFrameCacheEnabled = enabled;
    if (!enabled)
        InvalidateStaticFrameCache();
}

void AView::InvalidateStaticFrameCache()
{
    m_staticFrameCacheValid = false;
    m_lastStaticFrameCacheKey.reset();
    m_lastStaticFrameCacheDecisionReason = StaticFrameCacheDecisionReason::Invalid;
}

StaticFrameCacheDecisionReason
AView::GetLastStaticFrameCacheDecisionReason() const
{
    return m_lastStaticFrameCacheDecisionReason;
}

void AView::UpdatePreRenderOverlayCameraMatrices()
{
    auto* camera = GetCamera();
    if (camera == nullptr)
        return;

    if (m_lastResolvedViewSize.first > 0u && m_lastResolvedViewSize.second > 0u)
        camera->CacheMatrices(m_lastResolvedViewSize.first, m_lastResolvedViewSize.second);

    auto* driver = Render::TryGetLocatedDriver();
    const bool threadedRendering =
        driver != nullptr &&
        Render::DriverRendererAccess::IsThreadedRenderingEnabled(*driver);
    const bool delayOverlayMatrices = ShouldDelayRetirementAwareViewOverlayMatrices(
        RequiresRetiredFrameConsumption(),
        RequiresImmediateRetiredFrameReadback(),
        threadedRendering);
    if (delayOverlayMatrices && m_overlayCameraMatricesForCurrentDraw.has_value())
        return;

    ViewOverlayCameraMatrices currentMatrices;
    currentMatrices.view = camera->GetViewMatrix();
    currentMatrices.projection = camera->GetProjectionMatrix();
    m_overlayCameraMatricesForCurrentDraw = currentMatrices;
}

void AView::UpdateSubmittedOverlayCameraMatrices(
    const ViewOverlayCameraMatrices& submittedMatrices,
    const bool threadedRendering,
    const bool framePublished,
    const uint64_t latestPublishedFrameId,
    const uint64_t latestRetiredFrameId)
{
    const bool delayOverlayMatrices = ShouldDelayRetirementAwareViewOverlayMatrices(
        RequiresRetiredFrameConsumption(),
        RequiresImmediateRetiredFrameReadback(),
        threadedRendering);
    if (framePublished)
    {
        auto storedMatrices = submittedMatrices;
        storedMatrices.frameId = threadedRendering ? latestPublishedFrameId : 0u;
        m_submittedOverlayCameraMatrices.push_back(storedMatrices);
        constexpr size_t kMaxOverlayCameraMatrixHistory = 8u;
        while (m_submittedOverlayCameraMatrices.size() > kMaxOverlayCameraMatrixHistory)
            m_submittedOverlayCameraMatrices.pop_front();
    }

    if (!delayOverlayMatrices)
    {
        if (framePublished && !m_submittedOverlayCameraMatrices.empty())
            m_overlayCameraMatricesForCurrentDraw = m_submittedOverlayCameraMatrices.back();
        return;
    }

    if (m_submittedOverlayCameraMatrices.empty())
    {
        m_overlayCameraMatricesForCurrentDraw = submittedMatrices;
        return;
    }

    auto selectedMatrices = m_submittedOverlayCameraMatrices.front();
    for (const auto& candidateMatrices : m_submittedOverlayCameraMatrices)
    {
        if (candidateMatrices.frameId > latestRetiredFrameId)
            break;
        selectedMatrices = candidateMatrices;
    }
    m_overlayCameraMatricesForCurrentDraw = selectedMatrices;
}

ViewOverlayCameraMatrices AView::GetViewportOverlayCameraMatrices() const
{
    if (m_overlayCameraMatricesForCurrentDraw.has_value())
        return m_overlayCameraMatricesForCurrentDraw.value();

    if (!m_submittedOverlayCameraMatrices.empty())
        return m_submittedOverlayCameraMatrices.back();

    return {};
}

Maths::Vector2 AView::GetCurrentViewportImageMin() const
{
    return {m_imageWindowRect.x, m_imageWindowRect.y};
}

Maths::Vector2 AView::GetCurrentViewportImageMax() const
{
    return {m_imageWindowRect.x + m_imageWindowRect.width, m_imageWindowRect.y + m_imageWindowRect.height};
}

std::pair<uint16_t, uint16_t> AView::GetSafeSize() const
{
    return m_lastResolvedViewSize;
}

const Engine::BaseSceneRenderer& AView::GetRenderer() const
{
	return *m_renderer.get();
}

const std::optional<Render::FrameInfo>& AView::GetLastRenderedFrameInfoSnapshot() const
{
    return m_lastRenderedFrameInfo;
}

bool AView::IsMouseWithinView(const Maths::Vector2& pointer) const
{
    if (!HasViewportImageBounds()) return false;
    const auto min = GetCurrentViewportImageMin();
    const auto max = GetCurrentViewportImageMax();
    return pointer.x >= min.x && pointer.x < max.x && pointer.y >= min.y && pointer.y < max.y &&
        pointer.x >= m_viewportWindowRect.x && pointer.x < m_viewportWindowRect.x + m_viewportWindowRect.width &&
        pointer.y >= m_viewportWindowRect.y && pointer.y < m_viewportWindowRect.y + m_viewportWindowRect.height;
}

bool AView::IsMouseHoveringView(const Maths::Vector2& pointer) const
{
    return IsHovered() && IsMouseWithinView(pointer);
}

bool AView::HasViewportImageInputBounds() const { return HasViewportImageBounds(); }
bool AView::WasViewportImageDrawnThisFrame() const { return HasViewportImageBounds(); }

std::optional<Maths::Vector2> AView::GetLocalViewPosition(const Maths::Vector2& pointer) const
{
    if (!IsMouseWithinView(pointer)) return std::nullopt;
    return Maths::Vector2{(pointer.x - m_imageWindowRect.x) * m_lastResolvedViewSize.first / m_imageWindowRect.width,
        (pointer.y - m_imageWindowRect.y) * m_lastResolvedViewSize.second / m_imageWindowRect.height};
}

bool AView::HasViewportImageBounds() const
{
    return IsOpened() && m_viewportImageAvailableForInput && m_imageWindowRect.width > 0 && m_imageWindowRect.height > 0;
}

Maths::Vector2 AView::GetViewportImageMin() const
{
    return HasViewportImageBounds() ? GetCurrentViewportImageMin() : Maths::Vector2{};
}

Maths::Vector2 AView::GetViewportImageMax() const
{
    return HasViewportImageBounds() ? GetCurrentViewportImageMax() : Maths::Vector2{};
}

Engine::BaseSceneRenderer::SceneDescriptor AView::CreateSceneDescriptor()
{
	auto scene = GetScene();

	NLS_ASSERT(scene, "No scene assigned to this view!");

	return {
		*scene
	};
}
