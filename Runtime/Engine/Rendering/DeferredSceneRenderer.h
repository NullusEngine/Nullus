#pragma once

#include "Threading/AtomicSharedPtr.h"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <Rendering/Buffers/MultiFramebuffer.h>
#include <Rendering/FrameGraph/SceneRenderGraphBuilder.h>
#include <Rendering/RHI/Utils/PipelineCache/PipelineCache.h>

#include "Rendering/BaseSceneRenderer.h"

namespace NLS::Render
{
	struct MaterialPipelineStateOverrides;
	class Material;
	class Mesh;
	class Shader;
	class Texture2D;
	class TextureCube;
}

namespace NLS::Render
{
	class RHIBindingLayout;
	class RHIBindingSet;
	class RHIBuffer;
	class RHICompletionToken;
	class RHIComputePipeline;
	class RHIPipelineLayout;
	class RHITexture;
	class RHITextureView;
}

namespace NLS::Engine
{
	struct SceneOcclusionPrimitivePacket;
	struct DeferredSceneRendererTestAccess;

	class NLS_ENGINE_API DeferredSceneRenderer : public BaseSceneRenderer
	{
		friend struct DeferredSceneRendererTestAccess;

	public:
			struct ConstructionOptions
			{
				// Allows contract tests to validate factory selection without compiling renderer-owned shaders.
				bool loadPipelineResources = true;
				bool deferPipelineResourcesUntilFirstFrame = false;
				};

			/**
			 * Per-pass draw counts the deferred scene is expected to queue this frame.
			 *
			 * These come from cheap drawable resolvability checks and create no
			 * pipelines, binding sets, or object-data uploads, so the game thread can
			 * take them before publishing. That keeps the frame's pass counts knowable
			 * at publish time once the heavy capture moves to the render thread.
			 */
				struct DeferredThreadedDrawCounts
				{
					uint64_t gBufferDrawCount = 0u;
					uint64_t decalDrawCount = 0u;
					uint64_t lightingDrawCount = 0u;
					uint64_t transparentDrawCount = 0u;
					uint64_t unresolvedDecalDrawCount = 0u;

				[[nodiscard]] bool operator==(const DeferredThreadedDrawCounts& other) const noexcept = default;
			};

			struct DeferredThreadedCaptureResult
			{
				DeferredThreadedDrawCounts drawCounts;
				uint64_t unresolvedDecalDrawCount = 0u;
					uint64_t wireOverlayDrawCount = 0u;
				bool lightingCaptureSucceeded = true;
                    std::vector<NLS::Render::RecordedDrawCommandInput> forwardOpaqueDepth,forwardOpaqueColor;
			};

			DeferredThreadedDrawCounts EstimateThreadedDeferredDrawCounts(const AllDrawables& drawables);

		explicit DeferredSceneRenderer(NLS::Render::Driver& p_driver);
		DeferredSceneRenderer(
			NLS::Render::Driver& p_driver,
			ConstructionOptions options);
		~DeferredSceneRenderer() override;

		void BeginFrame(const NLS::Render::FrameDescriptor& p_frameDescriptor) override;
		void DrawFrame() override;
		bool IsThreadedFramePublishSkippedForCurrentFrame() const;
		std::shared_ptr<NLS::Render::RHITextureView> GetDeferredPreparedSceneDepthViewForEditorHelpers() const;

		struct GBufferMaterialSyncStamp
		{
			uint64_t sourceMaterialInstanceId = 0u;
			uint64_t parameterRevision = 0u;
			uint64_t renderStateRevision = 0u;
			uint64_t bindingRevision = 0u;
			uint64_t shaderInstanceId = 0u;
			uint64_t shaderGeneration = 0u;
			friend bool operator==(const GBufferMaterialSyncStamp&, const GBufferMaterialSyncStamp&) = default;
		};
		struct GBufferMaterialCacheEntry
		{
			std::unique_ptr<NLS::Render::Material> material;
			GBufferMaterialSyncStamp syncedStamp;
			uint64_t syncCount = 0u;
		};
		struct GBufferMaterialResolveEntry
		{
			GBufferMaterialSyncStamp sourceStamp;
			NLS::Render::Material* material = nullptr;
		};
		using DeferredDecalMaterialSyncStamp = GBufferMaterialSyncStamp;
		struct DeferredDecalMaterialCacheEntry
		{
			std::unique_ptr<NLS::Render::Material> material;
			DeferredDecalMaterialSyncStamp syncedStamp;
			uint64_t syncCount = 0u;
		};
		struct DeferredDecalMaterialResolveEntry
		{
			DeferredDecalMaterialSyncStamp sourceStamp;
			NLS::Render::Material* material = nullptr;
		};

	protected:
		struct DeferredSceneDescriptor
		{
			// Shared with the pending prepared-render-scene builder so a frame's
			// capture input can outlive BeginFrame without being deep-copied.
			std::shared_ptr<AllDrawables> drawables;
			NLS::Render::RenderScenePackage scenePackage;
			bool hasSkyboxTexture = false;
		};

		/**
		 * Everything the deferred threaded capture needs besides the renderer-owned
		 * pipeline resources. The game thread fills this in and the prepared builder
		 * keeps it alive until capture runs.
		 */
			struct DeferredThreadedCaptureInput
			{
				struct HZBReadbackHandoff
				{
					mutable std::mutex mutex;
					std::optional<NLS::Render::PostSubmitBufferReadbackRequest> request;
					bool ready = false;
					bool cancelled = false;
					bool observationStarted = false;
				};

				std::shared_ptr<AllDrawables> drawables;
				std::shared_ptr<SceneParseInput> sceneParseInput;
				SceneParseCaptureDropper sceneParseDropper;
				bool suppressLightGridCompute = false;
				NLS::Render::TextureCube* skyboxTexture = nullptr;
				NLS::Render::Material* skyboxMaterial = nullptr;
				bool logPreparedDrawResults = false;
				bool hzbFrameInputEnabled = false;
				std::shared_ptr<HZBReadbackHandoff> hzbReadbackHandoff;
			// Recorded draws produced by this frame's threaded capture. The builder
			// injects them into the package, so they no longer have to travel through
			// shared renderer scratch state and the snapshot.
			std::shared_ptr<std::vector<NLS::Render::RecordedDrawCommandInput>>
				recordedDrawCommands;
		};

			DeferredThreadedCaptureInput BuildThreadedCaptureInputForPreparedBuilder();
			bool ResolveThreadedSceneCapture(
				NLS::Render::RenderSceneBuildData& snapshot,
				DeferredThreadedCaptureInput& captureInput,
				const NLS::Render::FrozenFrameDescriptor& frame);
			void ConsumeThreadedHZBReadbackHandoffs();
			void CancelCurrentThreadedHZBReadbackHandoff();

		static void SynchronizeThreadedDeferredSnapshot(
			NLS::Render::RenderSceneBuildData& snapshot,
			uint64_t queuedGBufferDrawCount,
			uint64_t queuedDecalDrawCount,
			uint64_t queuedLightingDrawCount,
			uint64_t queuedTransparentDrawCount);
			NLS::Render::DeferredPreparedSceneResourceRequest BuildDeferredPreparedSceneResourceRequest() const;
			DeferredThreadedCaptureResult CaptureThreadedDeferredDraws(
				const AllDrawables& drawables,
				NLS::Render::TextureCube* skyboxTexture,
				NLS::Render::Material* skyboxMaterial,
				bool logPreparedDrawResults,
					std::vector<NLS::Render::RecordedDrawCommandInput>& outCommands,
					const NLS::Render::FrameDescriptor* capturedFrame = nullptr);

		void LogPreparedDrawResult(
			const char* stage,
			bool captured,
			bool queued,
			const PreparedRecordedDraw& preparedDraw) const;
		NLS::Render::RenderSceneBuildCommand BuildDeferredRenderSceneCommand(
			NLS::Render::RenderFramePacket packet,
			std::vector<NLS::Render::RecordedDrawCommandInput> helperDrawCommands,
			uint64_t helperPassCount,
			bool hasSkyboxTexture,
			DeferredThreadedCaptureInput captureInput,
			std::vector<NLS::Render::RenderPassCommandInput> appendedPassInputs = {},
					std::vector<NLS::Render::ThreadedRenderScenePassMetadata> appendedPassMetadata = {},
						std::shared_ptr<NLS::Render::RHITexture> preferredReadbackTexture = nullptr,
						uint64_t preferredReadbackTextureGeneration = 0u,
						uint64_t additionalRenderTargetUseCount = 0u,
						bool includeDeferredSceneExecution = true);
		NLS::Render::RenderSceneBuildCommand BuildRenderSceneCommand(
			const NLS::Render::RenderFramePacket& packet) override;
			bool TryPublishThreadedFrame() override;
			void OnThreadedFramePublishFailed() override;

		private:
			void LoadPipelineResources();
			void EnsureDeferredPipelineResourceAssets();
			bool SelectDeferredLightingVariant();
			void ReleaseDeferredDecalPipelineResources();
			void EnsureGBufferTargets(uint16_t width, uint16_t height);
			std::shared_ptr<NLS::Render::RHITextureView> LoadPublishedGBufferDepthView() const;
			void StorePublishedGBufferDepthView(std::shared_ptr<NLS::Render::RHITextureView> view);
		bool HasDeferredThreadedPipelineResources() const;
		bool EnsureHZBTargets(uint16_t width, uint16_t height);
		bool PrepareHZBOcclusionPrimitiveBuffers(std::span<const SceneOcclusionPrimitivePacket> packets);
		bool PollHZBOcclusionResultReadback();
		bool BeginHZBOcclusionResultReadback();
		std::optional<NLS::Render::PostSubmitBufferReadbackRequest> BuildHZBPostSubmitReadbackRequest(
			bool waitForLastComputeQueueCompletion = true);
		void AdoptHZBPostSubmitReadbackRequest(
			const NLS::Render::PostSubmitBufferReadbackRequest& request);
		void ClearHZBPendingResultReadback(bool clearObservationPrimitiveCount = true);
		void DiscardHZBObservationIfNoReadbackWasPublished();
		bool IsHZBOcclusionSupported() const;
		void BeginHZBOcclusionObservationFrame(
			const SceneOcclusionFrameInput& frame,
			std::span<const SceneOcclusionPrimitiveInput> primitiveInputs);
		SceneOcclusionObservationStats CompleteHZBOcclusionObservationFrame(
			std::span<const uint32_t> primitiveResultFlags);
		bool EnsureHZBPipelines();
		bool PrepareHZBFrameResources(const NLS::Render::DeferredPreparedSceneResourceRequest& deferredResources);
		NLS::Render::HZBFrameResourceRequest BuildHZBFrameResourceRequest() const;
		std::unique_ptr<NLS::Render::Material> CreateGBufferMaterial() const;
		NLS::Render::Material& GetOrCreateGBufferMaterial(NLS::Render::Material& sourceMaterial);
		NLS::Render::Material& ResolveFrameGBufferMaterial(NLS::Render::Material& sourceMaterial);
		NLS::Render::Material& ResolveGBufferDrawableMaterial(NLS::Render::Material& sourceMaterial);
		void ClearFrameGBufferMaterialResolveCache();
		void ResetFrameGBufferMaterialResolveStats();
		void SyncGBufferMaterial(NLS::Render::Material& target, const NLS::Render::Material& sourceMaterial) const;
		std::unique_ptr<NLS::Render::Material> CreateDeferredDecalMaterial() const;
		NLS::Render::Material* GetOrCreateDeferredDecalMaterial(NLS::Render::Material& sourceMaterial);
		NLS::Render::Material* ResolveFrameDeferredDecalMaterial(NLS::Render::Material& sourceMaterial);
		NLS::Render::Material* ResolveDeferredDecalDrawableMaterial(NLS::Render::Material& sourceMaterial);
		void ClearFrameDeferredDecalMaterialResolveCache();
		void ResetFrameDeferredDecalMaterialResolveStats();
		void SyncDeferredDecalMaterial(NLS::Render::Material& target, const NLS::Render::Material& sourceMaterial) const;
		void DrawGBufferOpaques(NLS::Render::PipelineState pso);
		void DrawDecals(NLS::Render::PipelineState pso);
		void DrawLightingPass(NLS::Render::PipelineState pso);
		void DrawTransparents(NLS::Render::PipelineState pso);
            NLS::Render::Material& GetSceneWireframeMaterial();

	private:
		NLS::Render::MultiFramebuffer m_gBuffer;
		std::unique_ptr<NLS::Render::Mesh> m_fullscreenQuad;
			std::unique_ptr<NLS::Render::Material> m_lightingMaterial;
			std::string m_deferredLightingVariantKeyword;
		std::unique_ptr<NLS::Render::Texture2D> m_gBufferAlbedoTexture;
		std::unique_ptr<NLS::Render::Texture2D> m_gBufferNormalTexture;
		std::unique_ptr<NLS::Render::Texture2D> m_gBufferMaterialTexture;
		std::unique_ptr<NLS::Render::Texture2D> m_gBufferDepthTexture;
			// Loads and stores happen a few times per frame; the engine wrapper carries the
			// lock that libc++ forces on us, because it has no std::atomic<std::shared_ptr<T>>.
			mutable NLS::Base::AtomicSharedPtr<NLS::Render::RHITextureView> m_publishedGBufferDepthView;
		std::shared_ptr<NLS::Render::RHITexture> m_hzbTexture;
		std::shared_ptr<NLS::Render::RHIBuffer> m_hzbOcclusionPrimitiveInputBuffer;
		std::shared_ptr<NLS::Render::RHIBuffer> m_hzbOcclusionPrimitiveResultBuffer;
		std::shared_ptr<NLS::Render::RHIBuffer> m_hzbOcclusionConstantsBuffer;
		std::shared_ptr<NLS::Render::RHITexture> m_hzbPreparedDepthTexture;
		std::shared_ptr<NLS::Render::RHITexture> m_hzbPreparedHZBTexture;
		std::shared_ptr<NLS::Render::RHIBuffer> m_hzbPreparedOcclusionPrimitiveInputBuffer;
		std::shared_ptr<NLS::Render::RHIBuffer> m_hzbPreparedOcclusionPrimitiveResultBuffer;
		std::shared_ptr<NLS::Render::RHIBuffer> m_hzbPreparedOcclusionConstantsBuffer;
		std::shared_ptr<NLS::Render::RHICompletionToken> m_hzbOcclusionResultReadbackCompletion;
		std::shared_ptr<std::vector<uint32_t>> m_hzbOcclusionResultReadbackFlags;
		std::shared_ptr<NLS::Render::PostSubmitBufferReadbackState> m_hzbOcclusionResultReadbackState;
			std::shared_ptr<DeferredThreadedCaptureInput::HZBReadbackHandoff> m_currentThreadedHZBReadbackHandoff;
			std::vector<std::shared_ptr<DeferredThreadedCaptureInput::HZBReadbackHandoff>> m_threadedHZBReadbackHandoffs;
		std::shared_ptr<NLS::Render::RHITextureView> m_hzbDepthReadView;
		std::shared_ptr<NLS::Render::RHITextureView> m_hzbReadView;
		std::vector<std::shared_ptr<NLS::Render::RHITextureView>> m_hzbMipReadViews;
		std::vector<std::shared_ptr<NLS::Render::RHITextureView>> m_hzbMipWriteViews;
		std::shared_ptr<NLS::Render::RHIBindingLayout> m_hzbBuildBindingLayout;
		std::shared_ptr<NLS::Render::RHIBindingLayout> m_hzbOcclusionBindingLayout;
		std::shared_ptr<NLS::Render::RHIPipelineLayout> m_hzbBuildPipelineLayout;
		std::shared_ptr<NLS::Render::RHIPipelineLayout> m_hzbOcclusionPipelineLayout;
		std::shared_ptr<NLS::Render::RHIComputePipeline> m_hzbBuildPipeline;
		std::shared_ptr<NLS::Render::RHIComputePipeline> m_hzbOcclusionPipeline;
		std::vector<std::shared_ptr<NLS::Render::RHIBindingSet>> m_hzbBuildBindingSets;
		std::shared_ptr<NLS::Render::RHIBindingSet> m_hzbOcclusionBindingSet;
		std::unordered_map<std::string, GBufferMaterialCacheEntry> m_gBufferMaterialCache;
			struct GBufferBatchCache;
			std::unique_ptr<GBufferBatchCache> m_gBufferBatchCache;
			uint64_t m_gBufferBatchCacheHitCount = 0u;
				std::unordered_map<uint64_t, GBufferMaterialResolveEntry> m_gBufferMaterialResolveCache;
				std::unordered_map<std::string, DeferredDecalMaterialCacheEntry> m_deferredDecalMaterialCache;
				std::unordered_map<uint64_t, DeferredDecalMaterialResolveEntry> m_deferredDecalMaterialResolveCache;
				std::shared_ptr<SceneParseInput> m_pendingThreadedSceneParse;
				SceneParseCaptureDropper m_pendingThreadedSceneParseDropper;
				NLS::Render::Shader* m_gBufferShader = nullptr;
		NLS::Render::Shader* m_deferredDecalShader = nullptr;
		NLS::Render::Shader* m_lightingShader = nullptr;
            NLS::Render::Shader* m_sceneWireframeShader = nullptr;
            std::unique_ptr<NLS::Render::Material> m_sceneWireframeMaterial;
            NLS::Render::Shader* m_sceneDebugShader = nullptr;
            NLS::Render::Shader* m_sceneDebugResolveShader = nullptr;
            struct SceneDebugMaterialCacheEntry
            {
                std::unique_ptr<NLS::Render::Material> material;
                std::array<uint64_t, 7u> sourceStamp {};
                Maths::Vector4 displayOptions {};
                Maths::Vector4 albedoRange {};
                Maths::Vector4 specularRange {};
                Maths::Vector4 wireColor {};
            };
            // Source instance ids are never reused. Each source has independent
            // forward/transparent/wire variants so capture can retain immutable
            // bindings while other passes use the same authored material.
            std::unordered_map<uint64_t, std::array<SceneDebugMaterialCacheEntry, 8u>> m_sceneDebugMaterialCache;
            NLS::Render::Material& ResolveSceneDebugMaterial(
                NLS::Render::Material& source, const SceneRenderOptions& options,
                bool forward, bool transparent, bool wire = false,
                Maths::Vector4 wireColor = {0.8f, 0.8f, 0.8f, 1.0f});
            void AppendSceneDebugPasses(NLS::Render::RenderScenePackage& package,
                const NLS::Render::FrozenFrameDescriptor& frame, const AllDrawables& drawables);
		NLS::Render::Shader* m_hzbBuildShader = nullptr;
		NLS::Render::Shader* m_hzbOcclusionShader = nullptr;
		NLS::Render::PipelineCacheKey m_hzbBuildPipelineKey;
		NLS::Render::PipelineCacheKey m_hzbOcclusionPipelineKey;
		std::vector<std::array<uint32_t, 3u>> m_hzbBuildDispatchGroupsByMip;
		std::array<uint32_t, 3u> m_hzbOcclusionDispatchGroups{ 1u, 1u, 1u };
		uint32_t m_hzbOcclusionPrimitiveCount = 1u;
		uint32_t m_hzbOcclusionObservationPrimitiveCount = 0u;
				// Telemetry validating the game-thread capturable-count estimate against the capture loop.
				uint64_t m_threadedDrawCountEstimateHitCount = 0u;
				uint64_t m_threadedDrawCountEstimateMismatchCount = 0u;
				uint64_t m_threadedDrawCountEstimateGbufferDelta = 0u;
				uint64_t m_threadedDrawCountEstimateDecalDelta = 0u;
				uint64_t m_threadedDrawCountEstimateLightingDelta = 0u;
				uint64_t m_threadedDrawCountEstimateTransparentDelta = 0u;
		uint64_t m_frameGBufferMaterialSyncCount = 0u;
			uint64_t m_frameGBufferMaterialResolveHitCount = 0u;
			uint64_t m_frameGBufferMaterialResolveMissCount = 0u;
			uint64_t m_frameDeferredDecalMaterialResolveHitCount = 0u;
			uint64_t m_frameDeferredDecalMaterialResolveMissCount = 0u;
			mutable uint32_t m_framePreparedDrawDiagnosticLogCount = 0u;
			bool m_skipThreadedFramePublish = false;
			bool m_pipelineResourceAssetsLoaded = false;
			bool m_deferPipelineResourceAssetsUntilFirstFrame = false;

            /// @brief Captures deferred inputs using the correct global frame ownership.
            /// @param frameDescriptor View being rendered.
            /// @param backgroundPreview True when the preview caller already owns the global frame.
            void BeginSceneFrame(const Render::FrameDescriptor& frameDescriptor, bool backgroundPreview);

        public:
            /// @brief Begins a deferred scene capture inside a caller-owned background frame.
            /// @param frameDescriptor Camera and offscreen target for this view.
            void BeginFrameForBackgroundPreview(const Render::FrameDescriptor& frameDescriptor) override;

            /**
             * @brief Prepares a bounded range of preview draws without publishing a partial frame.
             * @param frameDescriptor Camera and offscreen target for the preview.
             * @param firstDrawIndex First unprepared drawable.
             * @param maxDraws Maximum number of drawables to prepare.
             * @param timeBudget CPU time available after scene capture.
             * @param cache Optional draw list owned by the live preview assembly.
             * @return Next drawable and whether the full scene can be submitted.
             */
            BackgroundPreviewDrawPrewarmResult PrewarmBackgroundPreviewDraws(
                const Render::FrameDescriptor& frameDescriptor,
                size_t firstDrawIndex,
                size_t maxDraws,
                std::chrono::microseconds timeBudget = std::chrono::milliseconds(1),
                BackgroundPreviewDrawCache* cache = nullptr) override;

        private:
#if defined(NLS_ENABLE_TEST_HOOKS)
			std::function<void()> m_beforeDeferredDecalShaderDestroyForTesting;
#endif
		};

	struct NLS_ENGINE_API DeferredSceneRendererTestAccess final
	{
		using GBufferMaterialCache = std::unordered_map<std::string, DeferredSceneRenderer::GBufferMaterialCacheEntry>;
		using DeferredDecalMaterialCache = std::unordered_map<std::string, DeferredSceneRenderer::DeferredDecalMaterialCacheEntry>;

		static NLS::Render::Material& GetOrCreateGBufferMaterial(
			DeferredSceneRenderer& renderer,
			NLS::Render::Material& sourceMaterial);
        static NLS::Render::Material& ResolveSceneDebugMaterialForTesting(
            DeferredSceneRenderer& renderer, NLS::Render::Material& source,
            const SceneRenderOptions& options, bool forward, bool transparent, bool wire,
            Maths::Vector4 wireColor = {0.8f, 0.8f, 0.8f, 1.0f});
		static NLS::Render::Material& ResolveFrameGBufferMaterial(
			DeferredSceneRenderer& renderer,
			NLS::Render::Material& sourceMaterial);
		static NLS::Render::Material& ResolveGBufferDrawableMaterialForTesting(
			DeferredSceneRenderer& renderer,
			NLS::Render::Material& sourceMaterial);
		static GBufferMaterialCache& GetGBufferMaterialCache(DeferredSceneRenderer& renderer);
		static const GBufferMaterialCache& GetGBufferMaterialCache(const DeferredSceneRenderer& renderer);
		static void SetGBufferShader(DeferredSceneRenderer& renderer, NLS::Render::Shader* shader);
		static NLS::Render::Shader* GetGBufferShader(const DeferredSceneRenderer& renderer);
		static void ResetFrameGBufferMaterialSyncCount(DeferredSceneRenderer& renderer);
		static uint64_t GetFrameGBufferMaterialSyncCount(const DeferredSceneRenderer& renderer);
		static uint64_t GetGBufferBatchCacheHitCount(const DeferredSceneRenderer& renderer);
		static uint64_t GetThreadedDrawCountEstimateHitCount(const DeferredSceneRenderer& renderer);
		static uint64_t GetThreadedDrawCountEstimateMismatchCount(const DeferredSceneRenderer& renderer);
		static DeferredSceneRenderer::DeferredThreadedDrawCounts EstimateThreadedDeferredDrawCountsForTesting(
			DeferredSceneRenderer& renderer,
			const BaseSceneRenderer::AllDrawables& drawables);
		static void ClearFrameGBufferMaterialResolveCache(DeferredSceneRenderer& renderer);
		static void ResetFrameGBufferMaterialResolveStats(DeferredSceneRenderer& renderer);
		static uint64_t GetFrameGBufferMaterialResolveCacheSize(const DeferredSceneRenderer& renderer);
		static uint64_t GetFrameGBufferMaterialResolveHitCount(const DeferredSceneRenderer& renderer);
		static uint64_t GetFrameGBufferMaterialResolveMissCount(const DeferredSceneRenderer& renderer);
		static NLS::Render::Material* ResolveDeferredDecalDrawableMaterialForTesting(
			DeferredSceneRenderer& renderer,
			NLS::Render::Material& sourceMaterial);
		static DeferredDecalMaterialCache& GetDeferredDecalMaterialCache(DeferredSceneRenderer& renderer);
		static const DeferredDecalMaterialCache& GetDeferredDecalMaterialCache(const DeferredSceneRenderer& renderer);
		static void SetDeferredDecalShader(DeferredSceneRenderer& renderer, NLS::Render::Shader* shader);
		static NLS::Render::Shader* GetDeferredDecalShader(const DeferredSceneRenderer& renderer);
		static void ClearFrameDeferredDecalMaterialResolveCache(DeferredSceneRenderer& renderer);
		static void ResetFrameDeferredDecalMaterialResolveStats(DeferredSceneRenderer& renderer);
		static uint64_t GetFrameDeferredDecalMaterialResolveCacheSize(const DeferredSceneRenderer& renderer);
		static uint64_t GetFrameDeferredDecalMaterialResolveHitCount(const DeferredSceneRenderer& renderer);
		static uint64_t GetFrameDeferredDecalMaterialResolveMissCount(const DeferredSceneRenderer& renderer);
#if defined(NLS_ENABLE_TEST_HOOKS)
		static size_t GetMaterialResolveCacheMaxEntriesForTesting();
#endif
		static bool HasDeferredThreadedPipelineResourcesForTesting(const DeferredSceneRenderer& renderer);
#if defined(NLS_ENABLE_TEST_HOOKS)
		static void SetDeferredDecalShaderDestroyProbe(
			DeferredSceneRenderer& renderer,
			std::function<void()> probe);
		static void ReleaseDeferredDecalPipelineResourcesForTesting(DeferredSceneRenderer& renderer);
#endif
		static NLS::Render::MaterialPipelineStateOverrides BuildDeferredDecalMaterialOverridesForTesting(
			const NLS::Render::Material& sourceMaterial);
		static NLS::Render::MaterialPipelineStateOverrides BuildGBufferMaterialOverridesForTesting(
			const NLS::Render::Material& sourceMaterial);
		static NLS::Render::EComparaisonAlgorithm GetDeferredDecalDepthCompareForTesting();
		static bool ShouldSkipThreadedDeferredFramePublishForTesting(
			const NLS::Render::RenderSceneBuildData& snapshot,
			uint64_t queuedGBufferDrawCount,
			uint64_t queuedDecalDrawCount,
			uint64_t queuedLightingDrawCount,
			uint64_t queuedTransparentDrawCount);
		static void SynchronizeThreadedDeferredSnapshotForTesting(
			NLS::Render::RenderSceneBuildData& snapshot,
			uint64_t queuedGBufferDrawCount,
			uint64_t queuedDecalDrawCount,
			uint64_t queuedLightingDrawCount,
			uint64_t queuedTransparentDrawCount);
		static void EnsureGBufferTargets(DeferredSceneRenderer& renderer, uint16_t width, uint16_t height);
		static bool EnsureHZBTargets(DeferredSceneRenderer& renderer, uint16_t width, uint16_t height);
		static bool PrepareHZBOcclusionPrimitiveBuffers(
			DeferredSceneRenderer& renderer,
			std::span<const SceneOcclusionPrimitivePacket> packets);
		static bool PollHZBOcclusionResultReadback(DeferredSceneRenderer& renderer);
		static bool BeginHZBOcclusionResultReadback(DeferredSceneRenderer& renderer);
		static void BeginHZBOcclusionObservationFrame(
			DeferredSceneRenderer& renderer,
			const SceneOcclusionFrameInput& frame,
			std::span<const SceneOcclusionPrimitiveInput> primitiveInputs);
		static bool HasPendingHZBOcclusionObservationFrame(const DeferredSceneRenderer& renderer);
		static void DiscardPendingHZBOcclusionObservationFrame(DeferredSceneRenderer& renderer);
		static SceneOcclusionObservationStats CompleteHZBOcclusionObservationFrame(
			DeferredSceneRenderer& renderer,
			std::span<const uint32_t> primitiveResultFlags);
		static const SceneOcclusionHistory& GetHZBOcclusionHistory(const DeferredSceneRenderer& renderer);
		static NLS::Render::HZBFrameResourceRequest BuildHZBFrameResourceRequest(
			const DeferredSceneRenderer& renderer);
		static const NLS::Render::Texture2D* GetGBufferAlbedoTexture(const DeferredSceneRenderer& renderer);
		static const NLS::Render::Texture2D* GetGBufferNormalTexture(const DeferredSceneRenderer& renderer);
		static const NLS::Render::Texture2D* GetGBufferMaterialTexture(const DeferredSceneRenderer& renderer);
		static const NLS::Render::Texture2D* GetGBufferDepthTexture(const DeferredSceneRenderer& renderer);
	};
}
