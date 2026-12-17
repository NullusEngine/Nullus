#include "Rendering/ForwardSceneRenderer.h"
#include <algorithm>
#include <fg/Blackboard.hpp>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <cstring>

#include <Rendering/FrameGraph/FrameGraphExecutionContext.h>
#include <Rendering/FrameGraph/RdgParityCheck.h>
#include <Rendering/FrameGraph/FrameGraphExecutionPlan.h>
#include <Rendering/FrameGraph/SceneRenderGraphBuilder.h>
#include <Rendering/FrameGraph/FrameGraphTexture.h>
#include <Rendering/Context/DriverAccess.h>
#include <Rendering/RHI/BindingPointMap.h>
#include <Rendering/Settings/GraphicsBackendUtils.h>
#include <Rendering/Settings/DriverSettings.h>

#include <Profiling/Profiler.h>

#include "Rendering/ScenePipelineStatePresets.h"

namespace
{
	struct CaptureFrameSlotScope
	{
		NLS::Render::FrameObjectBindingProvider* provider = nullptr;

		CaptureFrameSlotScope(
			NLS::Render::FrameObjectBindingProvider* p_provider,
			const size_t slotIndex, const std::function<void(size_t)>& bind)
			: provider(p_provider)
		{
			if (provider != nullptr)
				bind(slotIndex);
		}

		~CaptureFrameSlotScope()
		{
			if (provider != nullptr)
				provider->UnbindCaptureFrameSlot();
		}

		CaptureFrameSlotScope(const CaptureFrameSlotScope&) = delete;
		CaptureFrameSlotScope& operator=(const CaptureFrameSlotScope&) = delete;
	};

	bool ShouldLogSceneRendererDiagnostics(const NLS::Render::Driver& driver)
	{
		return NLS::Render::DriverRendererAccess::GetDiagnosticsSettings(driver).logRenderDrawPath;
	}

	bool ShouldSkipSkyboxDrawForDiagnostics(const NLS::Render::Driver& driver)
	{
		return NLS::Render::DriverRendererAccess::GetDiagnosticsSettings(driver).diagSkipSkyboxDraw;
	}

	NLS::Render::EComparaisonAlgorithm GetForwardDecalDepthCompare()
	{
		return NLS::Render::EComparaisonAlgorithm::LESS_EQUAL;
	}

}

namespace NLS::Engine
{
	ForwardSceneRenderer::ForwardSceneRenderer(NLS::Render::Driver& p_driver)
		: BaseSceneRenderer(p_driver)
	{
	}

	void ForwardSceneRenderer::ExecuteCompiledGraphPass(
		NLS::Render::RenderPassCommandKind kind,
		NLS::Render::PipelineState pipelineState)
	{
		NLS_PROFILE_SCOPE();
		switch (NLS::Render::GetForwardScenePassExecutionKind(kind))
		{
		case NLS::Render::ForwardScenePassExecutionKind::Opaque:
			DrawOpaques(pipelineState);
			break;
		case NLS::Render::ForwardScenePassExecutionKind::Decal:
			DrawDecals(pipelineState);
			break;
		case NLS::Render::ForwardScenePassExecutionKind::Skybox:
			DrawSkyboxes(pipelineState);
			break;
		case NLS::Render::ForwardScenePassExecutionKind::Transparent:
			DrawTransparents(pipelineState);
			break;
		default:
			break;
		}
	}

	void ForwardSceneRenderer::BeginFrame(const NLS::Render::FrameDescriptor& p_frameDescriptor)
	{
		BeginSceneFrame(p_frameDescriptor, false);
	}

	void ForwardSceneRenderer::BeginFrameForBackgroundPreview(const NLS::Render::FrameDescriptor& p_frameDescriptor)
	{
		BeginSceneFrame(p_frameDescriptor, true);
	}

	BaseSceneRenderer::BackgroundPreviewDrawPrewarmResult
	ForwardSceneRenderer::PrewarmBackgroundPreviewDraws(
		const NLS::Render::FrameDescriptor& frameDescriptor,
		const size_t firstDrawIndex,
		const size_t maxDraws,
		const std::chrono::microseconds timeBudget)
	{
		BackgroundPreviewDrawPrewarmResult result;
		result.supported = true;
		BaseSceneRenderer::BeginFrameForBackgroundPreview(frameDescriptor);
		if (!IsFrameActive())
			return result;

		auto drawables = ParseScene(
			NLS::Render::FreezeFrameDescriptor(frameDescriptor));
		result.totalDrawCount =
			drawables.opaques.size() +
			drawables.decals.size() +
			drawables.skyboxes.size() +
			drawables.transparents.size();
		const auto boundedFirstDrawIndex = (std::min)(firstDrawIndex, result.totalDrawCount);
		const auto boundedMaxDraws = (std::max)(size_t {1u}, maxDraws);
		const auto prewarmDeadline =
			std::chrono::steady_clock::now() + timeBudget;
		size_t drawIndex = 0u;
		size_t processedDrawCount = 0u;
		auto shouldProcessDraw = [&]()
		{
			const bool selected =
				drawIndex >= boundedFirstDrawIndex &&
				processedDrawCount < boundedMaxDraws &&
				(processedDrawCount == 0u || std::chrono::steady_clock::now() < prewarmDeadline);
			++drawIndex;
			if (selected)
				++processedDrawCount;
			return selected;
		};

		SetActivePreparedPassBindingSet(BaseSceneRenderer::GetPreparedPassBindingSetPlaceholder());
		const auto opaquePso = CreateSceneDefaultPipelineState(*this);
		const auto skyboxPso = CreateSceneSkyboxPipelineState(*this);
		for (const auto& entry : drawables.opaques)
		{
			if (!shouldProcessDraw())
				continue;
			PreparedRecordedDraw preparedDraw;
			(void)CaptureThreadedPreparedDraw(opaquePso, entry.second, preparedDraw);
		}

		auto decalOverrides = NLS::Render::MaterialPipelineStateOverrides {};
		decalOverrides.depthWrite = false;
		for (const auto& entry : drawables.decals)
		{
			if (!shouldProcessDraw())
				continue;
			PreparedRecordedDraw preparedDraw;
			(void)CaptureThreadedPreparedDraw(
				entry.second,
				decalOverrides,
				GetForwardDecalDepthCompare(),
				"Forward",
				preparedDraw);
		}

		for (const auto& entry : drawables.skyboxes)
		{
			if (!shouldProcessDraw())
				continue;
			PreparedRecordedDraw preparedDraw;
			(void)CaptureThreadedPreparedDraw(skyboxPso, entry.second, preparedDraw);
		}

		auto transparentOverrides = NLS::Render::MaterialPipelineStateOverrides {};
		transparentOverrides.depthWrite = false;
		for (const auto& entry : drawables.transparents)
		{
			if (!shouldProcessDraw())
				continue;
			PreparedRecordedDraw preparedDraw;
			(void)CaptureThreadedPreparedDraw(
				entry.second,
				transparentOverrides,
				opaquePso.depthFunc,
				"Forward",
				preparedDraw);
		}
		SetActivePreparedPassBindingSet(nullptr);

		result.nextDrawIndex = (std::min)(
			boundedFirstDrawIndex + processedDrawCount,
			result.totalDrawCount);
		result.complete = result.nextDrawIndex >= result.totalDrawCount;
		AbortFrameForBackgroundPreview();
		return result;
	}

	bool ForwardSceneRenderer::TryPublishThreadedFrame()
	{
		if (m_skipThreadedFramePublish)
		{
			// No prepared builder was published for this frame, so there is nothing
			// for the render thread to resolve. Reporting the failure keeps the
			// lifecycle from holding a slot for a frame that will never be drawn.
			return false;
		}

		return BaseSceneRenderer::TryPublishThreadedFrame();
	}

		NLS::Render::RenderSceneBuildCommand ForwardSceneRenderer::BuildRenderSceneCommand(
			const NLS::Render::RenderFramePacket& packet)
		{
			if (m_pendingSceneFrameInput != nullptr)
			{
				*m_pendingSceneFrameInput = packet;
				*m_pendingHelperDrawCommands = std::move(m_threadedRecordedDrawCommands);
			}
                auto build=BaseSceneRenderer::BuildRenderSceneCommand(packet);
                const auto view=packet.view;
                return [build=std::move(build),view](size_t slot) mutable
                {
                    auto package=build(slot);
                    if (!view) return package;
                    const auto& frame=view->descriptor;
                    if (frame.outputViewport)
                    {
                        auto apply=[&](NLS::Render::RenderPassCommandInput& pass)
                        {
                            if (pass.kind!=NLS::Render::RenderPassCommandKind::Compute &&
                                (pass.usesColorAttachment || pass.usesDepthStencilAttachment)) pass.outputViewport=frame.outputViewport;
                        };
                        for(auto& pass:package.passCommandInputs) apply(pass);
                        for(auto& unit:package.parallelCommandWorkUnits) apply(unit.commandInput);
                    }
                    if (frame.gameUiSnapshot)
                    {
                        // UI always covers the whole game output after the last camera.
                        if (package.externalSceneOutputColorView)
                        {
                            const auto size=package.externalSceneOutputColorView->GetTexture()->GetDesc().extent;
                            package.renderWidth=size.width;package.renderHeight=size.height;
                        }
                        NLS::Render::AttachUiOverlaySnapshotToRenderScenePackage(package,frame.gameUiSnapshot);
                    }
                    return package;
                };
		}

	void ForwardSceneRenderer::BeginSceneFrame(
		const NLS::Render::FrameDescriptor& p_frameDescriptor,
		bool backgroundPreview)
	{
		NLS_PROFILE_SCOPE();
		NLS_ASSERT(HasFrameObjectBindingProvider(), "ForwardSceneRenderer requires a renderer-owned frame/object binding provider.");
		if (backgroundPreview)
			BaseSceneRenderer::BeginFrameForBackgroundPreview(p_frameDescriptor);
		else
			BaseSceneRenderer::BeginFrame(p_frameDescriptor);
		if (!IsFrameActive())
			return;
		// Cleared per frame: a refusal on one frame must not suppress the next.
		m_skipThreadedFramePublish = false;
			m_pendingSceneFrameInput.reset();
		m_pendingHelperDrawCommands.reset();
		auto threadedCaptureOutput =
			std::make_shared<std::vector<NLS::Render::RecordedDrawCommandInput>>();

		// Owns its camera. CaptureExternalSceneOutputSnapshot keeps the live camera
		// pointer, which work running on the render thread would then read while the
		// game thread advances the next frame.
		auto frozenFrame =
				NLS::Render::FreezeFrameDescriptor(GetFrameDescriptor());

		// Game-thread half of the parse: it captures which scenes this frame renders
		// and collects each one's proxy update batch. The resolve half - apply,
		// rebuild, gather, sort - is the expensive part, and in threaded mode it runs
		// on the render thread inside the prepared builder so it shares that thread
		// with the frame it produces.
		// Shared, not a local: the dropper below keeps a reference so a dropped frame
		// can still release its claims after this scope ends.
		auto parseInput = std::make_shared<SceneParseInput>(BeginSceneParse(frozenFrame));
		// Built through the renderer so the dropper observes this renderer's
		// liveness token: a builder the driver retains past renderer destruction
		// must not call back through a dangling pointer.
		SceneParseCaptureDropper parseDropper = MakeSceneParseCaptureDropper(parseInput);

		if (parseInput->captureRefused)
		{
			// The game thread is at least one frame ahead of the render thread and
			// the render scene refused the new capture, so this frame describes no
			// scene. Publishing it would present an empty frame; dropping it keeps
			// the last good frame on screen. The dropper below releases the claims
			// this frame did obtain.
			m_skipThreadedFramePublish = true;
			if (ShouldLogSceneRendererDiagnostics(m_driver))
			{
				NLS_LOG_WARNING(
					"[ForwardSceneRenderer] Dropping threaded frame: the render scene "
					"refused a new capture because the previous one is still outstanding.");
			}
			return;
		}

			auto pendingPacket = BuildRenderFramePacket(GetFrameDescriptor());
		if (pendingPacket.has_value())
		{
			SetPendingRenderFramePacket(pendingPacket.value());
		}

		AddDescriptor<ForwardSceneDescriptor>({ nullptr, false });

		if (pendingPacket.has_value())
		{
				m_pendingSceneFrameInput = std::make_shared<NLS::Render::RenderFramePacket>(
					pendingPacket.value());
			m_pendingHelperDrawCommands = std::make_shared<std::vector<NLS::Render::RecordedDrawCommandInput>>();
			SetPendingRenderSceneCommand(
				[this,
				 basePipelineState = CreatePipelineState(),
                     distanceFieldDebug = GetDistanceFieldDebugSettings(),
                     distanceFieldSamplingRequired = IsDistanceFieldSamplingRequired(),
				 bindCaptureFrame = GetFrameObjectBindingProvider()->FreezeCaptureFrame(),
					 frameInput = m_pendingSceneFrameInput,
				 helperCommands = m_pendingHelperDrawCommands,
			 parseInput = std::move(parseInput),
				parseDropper = std::move(parseDropper),
				 recordedDrawCommands = threadedCaptureOutput,
			 frozenFrame = std::move(frozenFrame)](const size_t lifecycleSlotIndex) mutable
				{
					const auto& packet = *frameInput;
					NLS::Render::RenderSceneBuildData snapshot;
					snapshot.visibleHelperDrawCount = static_cast<uint64_t>(helperCommands->size());
					snapshot.recordedDrawCommands = std::move(*helperCommands);
					PreparedFrameScope preparedFrameScope(*this, frozenFrame.descriptor, basePipelineState);
						std::optional<NLS::Render::ScopedFrameResourceContext> frameResources;
						if (NLS::Render::DriverRendererAccess::GetFrameContextSlotCount(m_driver) != 0u)
							frameResources.emplace(m_driver, lifecycleSlotIndex);
					CaptureFrameSlotScope captureFrameSlotScope(GetFrameObjectBindingProvider(), lifecycleSlotIndex, bindCaptureFrame);
					SetActivePreparedPassBindingSet(BaseSceneRenderer::GetPreparedPassBindingSetPlaceholder());

				// Resolve half of the parse, on this thread: apply the captured proxy
				// batches, rebuild the primitive index, gather and sort. Running here
				// means the expensive part of the frame shares a thread with the
				// frame it produces, and the game thread only paid for the capture.
				auto drawables = std::make_shared<AllDrawables>(ResolveSceneParse(*parseInput, frozenFrame));
				// Resolved: the claims are released, so the dropper must not apply the
				// batch a second time when this builder is eventually discarded.
				parseDropper.MarkResolved();
				RefreshFrameBuildMetadata(snapshot);
				const bool hasSkyboxTexture = !drawables->skyboxes.empty();

				// Built here rather than on the game thread: this reads the lighting
				// provider's published snapshot, which the resolve above has just
				// refreshed, so the light grid sees this frame's lighting. It also
				// depends on whether the resolved scene has a skybox, which is only
				// known once the drawables exist.
				const auto lightGridCapture = CaptureLightGridFrameInputs(hasSkyboxTexture);
				const auto lightGridContext =
					BuildLightGridCompileContext(frozenFrame, lightGridCapture);

				if (ShouldLogSceneRendererDiagnostics(m_driver))
				{
					NLS_LOG_INFO(
						"[ForwardSceneRenderer] Resolved scene drawables: opaque=" +
						std::to_string(drawables->opaques.size()) +
						", decal=" + std::to_string(drawables->decals.size()) +
						", transparent=" + std::to_string(drawables->transparents.size()) +
						", skybox=" + std::to_string(drawables->skyboxes.size()));
				}

                auto opaquePso = CreateSceneDefaultPipelineState(*this);
                if (const auto cull = drawables->viewOptions.forwardCullFace)
                {
                    opaquePso.culling = true;
                    opaquePso.cullFace = *cull;
                }

					const auto skyboxPso = CreateSceneSkyboxPipelineState(*this);
					uint64_t opaqueDrawCount = 0u;
					uint64_t decalDrawCount = 0u;
					uint64_t skyboxDrawCount = 0u;
					uint64_t transparentDrawCount = 0u;

					for (const auto& entry : drawables->opaques)
					{
						PreparedRecordedDraw preparedDraw;
						if (CaptureThreadedPreparedDraw(opaquePso, entry.second, preparedDraw) &&
							QueueThreadedRecordedDraw(std::move(preparedDraw), *recordedDrawCommands))
							++opaqueDrawCount;
					}

					auto decalOverrides = NLS::Render::MaterialPipelineStateOverrides{};
					decalOverrides.depthWrite = false;
					for (const auto& entry : drawables->decals)
					{
						PreparedRecordedDraw preparedDraw;
						if (CaptureThreadedPreparedDraw(
								entry.second,
								decalOverrides,
								GetForwardDecalDepthCompare(),
								"Forward",
								preparedDraw) &&
							QueueThreadedRecordedDraw(std::move(preparedDraw), *recordedDrawCommands))
							++decalDrawCount;
					}

					for (const auto& entry : drawables->skyboxes)
					{
						PreparedRecordedDraw preparedDraw;
						if (CaptureThreadedPreparedDraw(skyboxPso, entry.second, preparedDraw) &&
							QueueThreadedRecordedDraw(std::move(preparedDraw), *recordedDrawCommands))
							++skyboxDrawCount;
					}

					auto transparentOverrides = NLS::Render::MaterialPipelineStateOverrides{};
					transparentOverrides.depthWrite = false;
					for (const auto& entry : drawables->transparents)
					{
						PreparedRecordedDraw preparedDraw;
						if (CaptureThreadedPreparedDraw(
								entry.second,
								transparentOverrides,
								opaquePso.depthFunc,
								"Forward",
								preparedDraw) &&
							QueueThreadedRecordedDraw(std::move(preparedDraw), *recordedDrawCommands))
                            {
                                recordedDrawCommands->back().transparentSortKey = CaptureTransparentSortKey(entry.second, frozenFrame, drawables->defaultSortingLayerRank);
								++transparentDrawCount;
                            }
					}

                    if (const auto& wire = drawables->viewOptions.forwardWireMaterial)
                    {
                        auto overrides = BuildSceneWireframeOverlayOverrides();
                        overrides.culling = false;
                        overrides.blending = wire->IsBlendable();
                        for (const auto& entry : drawables->opaques)
                        {
                            PreparedRecordedDraw overlay;
                            const auto depth = Render::EComparaisonAlgorithm::LESS_EQUAL;
                            if (!CaptureThreadedPreparedDraw(entry.second, *wire, overrides, depth, "Forward", overlay))
                                continue;
                            if (QueueThreadedRecordedDraw(std::move(overlay), *recordedDrawCommands))
                                ++transparentDrawCount;
                        }
                    }

					SetActivePreparedPassBindingSet(nullptr);

					snapshot.visibleOpaqueDrawCount = opaqueDrawCount;
					snapshot.visibleDecalDrawCount = decalDrawCount;
					snapshot.visibleSkyboxDrawCount = skyboxDrawCount;
					snapshot.visibleTransparentDrawCount = transparentDrawCount;
                for (const auto& readback : packet.postSubmitTextureReadbacks)
                {
                    if (!readback.state)
                        continue;
                    std::lock_guard lock(readback.state->mutex);
                    if (auto& stats = readback.state->sceneDrawStats)
                    {
                        *stats = GetLastDrawCallOptimizationStats();
                        stats->submittedSceneDrawCount = opaqueDrawCount + decalDrawCount + skyboxDrawCount + transparentDrawCount;
                    }
                }
					// The rendered draw list is this frame's largest payload and the
					// builder holds its only remaining owner, so both hops move instead
					// of copying the whole command vector twice.
						auto helperDrawCommands = std::move(snapshot.recordedDrawCommands);
						snapshot.recordedDrawCommands = std::move(*recordedDrawCommands);
						for (auto& command : helperDrawCommands)
							snapshot.recordedDrawCommands.push_back(std::move(command));
					recordedDrawCommands->clear();

					auto package = NLS::Render::BuildRenderScenePackage(
						packet,
						std::move(snapshot),
						NLS::Render::RenderScenePackageBuildMode::SkipDefaultPassInputs);
					NLS::Render::CompileAndApplyPreparedForwardLightGridSceneExecution(
						package,
						lightGridContext);
					NLS::Render::FinalizePreparedForwardScenePackage(
						package,
						frozenFrame.descriptor);
						AppendParticleScenePass(package,frozenFrame,drawables->particles);
						AppendSpriteScenePass(package,frozenFrame,drawables->sprites);
                        AppendDistanceFieldScenePass(package,frozenFrame,distanceFieldDebug,packet.frameId,distanceFieldSamplingRequired);
						NLS::Render::DriverRendererAccess::PrepareSwapchainSceneOutput(m_driver, package);
					// RDG parity probe: same seam as the deferred path. The
					// forward plan is complete here, so this is the only point
					// that sees the finished pass list. It allocates nothing and
					// never changes the frame.
					NLS::Render::ReportRdgParityForPackage(package);
					return package;
				});
		}
	}

	void ForwardSceneRenderer::DrawFrame()
	{
		NLS_PROFILE_SCOPE();
		DrawRegisteredPasses();
	}

	void ForwardSceneRenderer::DrawOpaques(NLS::Render::PipelineState pso)
	{
		NLS_PROFILE_SCOPE();
		const auto& scene = GetDescriptor<ForwardSceneDescriptor>();

		for (const auto& entry : scene.drawables->opaques)
		{
			const auto& drawable = entry.second;
			if (drawable.material == nullptr || drawable.mesh == nullptr)
				continue;
			DrawEntity(pso, drawable);
		}
	}

	void ForwardSceneRenderer::DrawSkyboxes(NLS::Render::PipelineState pso)
	{
		NLS_PROFILE_SCOPE();
		const auto& scene = GetDescriptor<ForwardSceneDescriptor>();

		if (ShouldSkipSkyboxDrawForDiagnostics(m_driver))
		{
			static bool loggedSkip = false;
			if (!loggedSkip)
			{
				loggedSkip = true;
				NLS_LOG_WARNING("[ForwardSceneRenderer] Skipping skybox draw because --diag-skip-skybox is enabled");
			}
			return;
		}

		for (const auto& entry : scene.drawables->skyboxes)
		{
			const auto& drawable = entry.second;
			if (drawable.mesh == nullptr || drawable.material == nullptr)
				continue;
			DrawEntity(pso, drawable);
		}
	}

	void ForwardSceneRenderer::DrawDecals(NLS::Render::PipelineState pso)
	{
		NLS_PROFILE_SCOPE();
		const auto& scene = GetDescriptor<ForwardSceneDescriptor>();

		NLS::Render::MaterialPipelineStateOverrides decalOverrides;
		decalOverrides.depthWrite = false;

		for (const auto& entry : scene.drawables->decals)
		{
			const auto& drawable = entry.second;
			if (drawable.material == nullptr || drawable.mesh == nullptr)
				continue;
			DrawEntity(drawable, decalOverrides, GetForwardDecalDepthCompare(), "Forward");
		}
	}

	void ForwardSceneRenderer::DrawTransparents(NLS::Render::PipelineState pso)
	{
		NLS_PROFILE_SCOPE();
		const auto& scene = GetDescriptor<ForwardSceneDescriptor>();

		NLS::Render::MaterialPipelineStateOverrides transparentOverrides;
		transparentOverrides.depthWrite = false;

		for (const auto& entry : scene.drawables->transparents)
		{
			const auto& drawable = entry.second;
			if (drawable.material == nullptr || drawable.mesh == nullptr)
				continue;
			DrawEntity(drawable, transparentOverrides, pso.depthFunc, "Forward");
		}
	}
}
