#pragma once

#include <memory>
#include <string_view>

#include "Rendering/Core/ABaseRenderer.h"
#include "Rendering/Core/ARenderPass.h"
#include "Rendering/Core/FrameObjectBindingProvider.h"
#include "Rendering/Core/RendererStats.h"
#include "Rendering/Debug/DebugDrawService.h"
#include "Rendering/Data/Describable.h"
#include "Eventing/Event.h"
#include "RenderDef.h"

namespace NLS::Render
{
/**
 * A renderer relying on composition to define rendering logic.
 */
class NLS_RENDER_API CompositeRenderer : public ABaseRenderer, public Describable
{
public:
    using PipelineState = PipelineState;

    NLS::Event<PipelineState&, const Drawable&> preDrawEntityEvent;
    NLS::Event<const Drawable&> postDrawEntityEvent;

    CompositeRenderer(Driver& p_driver);
    CompositeRenderer(const CompositeRenderer&) = delete;
    CompositeRenderer& operator=(const CompositeRenderer&) = delete;

    virtual void BeginFrame(const FrameDescriptor& p_frameDescriptor);
    void BeginFrameForBackgroundPreview(const FrameDescriptor& p_frameDescriptor) override;
    virtual void DrawFrame();
    virtual void EndFrame() override;
    void AbortFrameForBackgroundPreview() override;

    virtual void DrawEntity(
        PipelineState p_pso,
        const Drawable& p_drawable,
        std::string_view lightMode = "Forward"
    ) override;
    void DrawEntity(
        const Drawable& p_drawable,
        MaterialPipelineStateOverrides pipelineOverrides = {},
        EComparaisonAlgorithm depthCompareOverride = EComparaisonAlgorithm::LESS,
        std::string_view lightMode = "Forward");
    bool CaptureRecordedDrawCommand(
        PipelineState p_pso,
        const Drawable& p_drawable,
        RecordedDrawCommandInput& outDraw,
        std::string_view lightMode = "Forward");
    bool CaptureRecordedDrawCommand(
        const Drawable& p_drawable,
        MaterialPipelineStateOverrides pipelineOverrides,
        EComparaisonAlgorithm depthCompareOverride,
        RecordedDrawCommandInput& outDraw);
    bool CaptureRecordedDrawCommand(
        const Drawable& p_drawable,
        MaterialPipelineStateOverrides pipelineOverrides,
        EComparaisonAlgorithm depthCompareOverride,
        std::string_view lightMode,
        RecordedDrawCommandInput& outDraw);
    void ExecutePass(ARenderPass& pass);
    void ExecutePass(ARenderPass& pass, PipelineState pso);

    template<typename T, typename ... Args>
    T& AddPass(const std::string& p_name, uint32_t p_order, Args&&... p_args);

    template<typename T>
    T& GetPass(const std::string& p_name) const;

    void SetFrameObjectBindingProvider(std::unique_ptr<FrameObjectBindingProvider> provider);
    FrameObjectBindingProvider* GetFrameObjectBindingProvider() const;
    bool HasFrameObjectBindingProvider() const;
    void SetDebugDrawService(std::unique_ptr<DebugDrawService> service);
    DebugDrawService* GetDebugDrawService() const;
    bool HasDebugDrawService() const;

    [[nodiscard]] FrameInfo GetFrameInfo() const;
    [[nodiscard]] FrameInfo GetCumulativeFrameInfo() const;
    bool IsFrameInfoValid() const;
    void ResetFrameStatistics();
    void FinalizeFrameStatistics();
    void RecordPickingDiagnostics(const PickingDiagnostics& diagnostics);
    void RecordObjectDataRevisionReuse(bool hit);
    void RecordObjectDataRevisionFallback(ObjectDataRevisionFallbackReason reason);
    void RecordObjectDataFastPath(bool hit);
    void RecordDrawCommandCopy(uint64_t count);
    void RecordDrawCommandMove(uint64_t count);
    /**
     * Telemetry hook for binding sets that are not built through the uniform-buffer
     * helper. The indexed object-data path creates its per-slot engine object
     * binding set directly on the driver, so the before/after preparation delta
     * cannot observe it and the frame telemetry would report zero for it.
     */
    void RecordRenderBindingSetCreation(uint64_t count = 1u);

protected:
    void DrawEntity(
        const Drawable& p_drawable,
        Material& effectiveMaterial,
        MaterialPipelineStateOverrides pipelineOverrides,
        EComparaisonAlgorithm depthCompareOverride,
        std::string_view lightMode);
    RendererStats* GetMutableRendererStats() const override;
    void OnThreadedFramePublishFailed() override;
    void DrawRegisteredPasses();
    void DrawRegisteredPasses(PipelineState pso);
    std::multimap<uint32_t, std::pair<std::string, std::unique_ptr<ARenderPass>>> m_passes;
    std::unique_ptr<FrameObjectBindingProvider> m_frameObjectBindingProvider;
    std::unique_ptr<DebugDrawService> m_debugDrawService;
    RendererStats m_rendererStats;
    bool m_compositeFrameActive = false;
};
}

#include "Rendering/Core/CompositeRenderer.inl"
