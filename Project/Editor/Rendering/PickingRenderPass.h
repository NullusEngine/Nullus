#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include <Rendering/Context/RenderFramePacket.h>
#include <Rendering/Entities/Camera.h>

#include <GameObject.h>
#include <SceneSystem/SceneManager.h>
#include <Components/MeshRenderer.h>
#include <Resources/Material.h>
#include <Components/LightComponent.h>
#include <Rendering/BaseSceneRenderer.h>

#include "Core/Context.h"
#include "Rendering/DebugModelRenderer.h"
#include "Rendering/PickingReadbackLifecycle.h"

namespace NLS::Editor
{
	/**
	* Draw the scene for GameObject picking
	*/
	class PickingRenderPass : public NLS::Render::ARenderPass
	{
	public:
        /// @brief Completed sample. An empty pixel is distinct from a pending readback.
        struct PickingSample
        {
            PickingPoint position;
            Engine::GameObject* object = nullptr;
        };

        /**
         * Constructor
         * @param p_renderer
         */
        PickingRenderPass(NLS::Render::CompositeRenderer& p_renderer);

        /**
         * @brief Resolves a scene pick, queuing at most one pixel block for the next submission.
         * @param position Requested texture coordinate.
         * @param kind Selects exact hover or tolerant click sampling.
         * @return Completed sample at its original coordinate, or no value while waiting.
         */
        [[nodiscard]] std::optional<PickingSample> TryPickAtRenderCoordinate(
            PickingPoint position, HitProxyPickingRequestKind kind);
        bool SupportsPickingReadback() const;
        bool HasReadablePickingFrame() const;
        uint64_t GetReadablePickingFrameSerial() const;
        uint64_t GetSubmittedPickingFrameSerial() const;
        std::optional<NLS::Editor::HitProxyPickingSignature> GetReadablePickingFrameSignature() const;
        std::optional<NLS::Editor::HitProxyPickingSignature> GetSubmittedPickingFrameSignature() const;
        bool CanResolvePickingRequest(
            NLS::Editor::HitProxyPickingRequestKind requestKind,
            uint64_t minimumReadablePickingFrameSerial,
            const NLS::Editor::HitProxyPickingSignature& requestSignature) const;
        const std::optional<NLS::Render::RenderPassCommandInput>& GetPreparedThreadedPassInput() const;
        std::optional<NLS::Render::RenderPassCommandInput> ConsumePreparedThreadedPassInput();
        void DiscardUnpublishedPickingFrame();

		bool ManagesOwnRenderPass() const override { return true; }

	private:
        void OnBeginFrame(const NLS::Render::FrameDescriptor& p_frameDescriptor) override;
        virtual void Draw(NLS::Render::PipelineState p_pso) override;
        void PromotePendingFrameIfReadbackAvailable() const;
        /// @brief Forgets an outstanding request without invalidating its render-thread destination.
        void ResetPixelReadback();
        /**
         * @brief Looks up a live object in the registry attached to the readable image.
         * @param frame Frame owning the ID mapping.
         * @param pickId ID from the RGB readback.
         * @return Live scene object, or null for background and expired objects.
         */
        Engine::GameObject* DecodePickingPickId(
            const PickingReadbackLifecycle<Engine::Scene>::Frame& frame,
            uint32_t pickId) const;
        void ResetPickingFrameState();
        PickingReadbackLifecycle<Engine::Scene>::Frame BuildSubmittedReadbackFrame(
            Engine::Scene& scene,
            uint64_t serial,
            uint64_t readbackGeneration,
            const NLS::Editor::HitProxyPickingSignature& signature) const;
        NLS::Editor::HitProxyPickingSignature BuildCurrentPickingSignature(
            Engine::Scene& scene) const;
        bool CanReuseReadablePickingFrameForSignature(
            const NLS::Editor::HitProxyPickingSignature& signature) const;
        bool RenderPickingScene(NLS::Render::PipelineState p_pso);
        std::optional<NLS::Render::RenderPassCommandInput> BuildThreadedPassInput(
            NLS::Render::PipelineState p_pso,
            uint64_t readbackGeneration,
            const NLS::Editor::HitProxyPickingSignature& pickingSignature);
        bool TryReuseCapturedPickingDrawCommands(
            const NLS::Editor::HitProxyPickingSignature& pickingSignature,
            NLS::Render::PipelineState p_pso,
            bool usesVisibleDrawSources,
            std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands);
        void StoreCapturedPickingDrawCommands(
            const NLS::Editor::HitProxyPickingSignature& pickingSignature,
            NLS::Render::PipelineState p_pso,
            bool usesVisibleDrawSources,
            const std::vector<NLS::Render::RecordedDrawCommandInput>& drawCommands);
        bool TryReuseCachedPickingPixel(
            const PickingReadbackLifecycle<Engine::Scene>::Frame& frame,
            uint64_t coordinateKey,
            Engine::GameObject*& outResult);
        void StoreCachedPickingPixel(
            const PickingReadbackLifecycle<Engine::Scene>::Frame& frame,
            uint64_t coordinateKey,
            uint32_t pickId);
        void CapturePickableModels(
            NLS::Render::PipelineState p_pso,
            Engine::Scene& p_scene,
            std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands);
        void AppendPickableSprites(Engine::Scene& scene,
            NLS::Render::RenderPassCommandInput& input);
        void CapturePickableModelSources(
            const std::vector<Engine::ScenePickablePrimitiveDrawSource>& sources,
            std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands);
        void CapturePickableCameras(
            NLS::Render::PipelineState p_pso,
            Engine::Scene& p_scene,
            std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands);
        void CapturePickableLights(
            NLS::Render::PipelineState p_pso,
            Engine::Scene& p_scene,
            std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands);
        void DrawPickableModels(NLS::Render::PipelineState p_pso, Engine::Scene& p_scene);
        void DrawPickableModelSources(
            const std::vector<Engine::ScenePickablePrimitiveDrawSource>& sources);
        void DrawPickableCameras(NLS::Render::PipelineState p_pso, Engine::Scene& p_scene);
        void DrawPickableLights(NLS::Render::PipelineState p_pso, Engine::Scene& p_scene);
        uint32_t RegisterPickableGameObject(Engine::GameObject& actor);
        uint32_t RegisterPickableInstance(NLS::InstanceID instanceId);

	private:
        DebugModelRenderer m_debugModelRenderer;
        Engine::SpriteSceneRenderer m_spritePickingRenderer;
		NLS::Render::Framebuffer m_gameObjectPickingFramebuffer;
		NLS::Render::Material m_gameObjectPickingMaterial;
        NLS::Render::Material m_lightMaterial;
        mutable PickingReadbackLifecycle<Engine::Scene> m_readbackLifecycle;

        /// @brief Storage and source identity held until a submitted pixel block completes.
        struct PendingPixelReadback
        {
            uint64_t serial;
            HitProxyPickingRequestKind kind;
            PickingRegion region;
            std::shared_ptr<PickingRegion::Pixels> pixels;
            std::shared_ptr<NLS::Render::PostSubmitTextureReadbackState> state;
        };
        std::optional<PendingPixelReadback> m_pendingPixelReadback;
        std::optional<NLS::Render::RenderPassCommandInput> m_preparedThreadedPassInput;
        mutable std::vector<NLS::InstanceID> m_submittedPickRegistry;
        mutable std::unordered_map<NLS::InstanceID, uint32_t> m_submittedPickIds;
        uint64_t m_submittedPickingFrameSerial = 0u;
        uint64_t m_queuedPickingFrameSerial = 0u;

        /**
         * Everything that can change the picking image without changing the
         * picking signature is captured here so both the cached draw commands
         * and the cached pixel results stay valid together.
         */
        struct PickingCaptureGuards
        {
            uint64_t deviceIdentity = 0u;
            uint64_t pipelineStateBits = 0u;
            const NLS::Render::Shader* pickingShader = nullptr;
            uint64_t pickingShaderGeneration = 0u;
            const NLS::Render::Shader* helperShader = nullptr;
            uint64_t helperShaderGeneration = 0u;
            const void* colorAttachmentIdentity = nullptr;
            const NLS::Render::Mesh* cameraHelperMesh = nullptr;
            const NLS::Render::Mesh* lightHelperMesh = nullptr;
            float lightBillboardScale = 0.0f;
            bool showCameras = true;
            bool showLights = true;

            bool operator==(const PickingCaptureGuards&) const = default;
        };
        PickingCaptureGuards BuildPickingCaptureGuards(
            NLS::Render::PipelineState p_pso) const;

        /**
         * Captured picking commands own immutable uniform-buffer snapshots. They
         * can be reused while the picked scene, draw sources, view, shader, device
         * and pipeline state are unchanged. Camera and viewport data live in the
         * frame binding, which is refreshed for the current slot. Object-indexed
         * commands stay on the capture path because their binding sets reference
         * per-slot GPU data directly.
         */
        struct CapturedPickingDrawCommands
        {
            NLS::Editor::HitProxyPickingSignature signature;
            PickingCaptureGuards guards;
            bool usesVisibleDrawSources = false;
            std::vector<NLS::Render::RecordedDrawCommandInput> drawCommands;
            std::vector<NLS::InstanceID> pickRegistry;
            std::unordered_map<NLS::InstanceID, uint32_t> pickIds;
        };
        CapturedPickingDrawCommands m_capturedPickingDrawCommands;

        /**
         * Pixel results decoded from one readable picking image. The image is
         * immutable for a given signature and capture guards, so repeated hover /
         * click requests for the same coordinate reuse a single GPU readback.
         */
        struct CachedPickingPixels
        {
            NLS::Editor::HitProxyPickingSignature signature;
            PickingCaptureGuards guards;
            bool valid = false;
            std::unordered_map<uint64_t, uint32_t> pickIdsByCoordinate;
        };
        CachedPickingPixels m_cachedPickingPixels;
	};
}
