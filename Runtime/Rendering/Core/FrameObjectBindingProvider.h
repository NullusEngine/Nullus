#pragma once

#include <cstdint>
#include <cstddef>
#include <memory>
#include <mutex>
#include <functional>

#include "Rendering/Data/FrameDescriptor.h"
#include "Rendering/Data/DrawableObjectDescriptor.h"
#include "Rendering/Data/PipelineState.h"
#include "Rendering/Entities/Drawable.h"
#include "RenderDef.h"

namespace NLS::Render
{
    class RHICommandBuffer;
    class RHIBindingSet;
}

namespace NLS::Render
{
    class Material;
    class Shader;
}

namespace NLS::Render
{
class CompositeRenderer;

class NLS_RENDER_API FrameObjectBindingProvider
{
public:
    using PipelineState = PipelineState;
    struct PreparedBindingSets
    {
        std::shared_ptr<RHIBindingSet> frameBindingSet;
        std::shared_ptr<RHIBindingSet> objectBindingSet;
        ObjectDrawConstants objectConstants;
        bool usesObjectIndex = false;
        // Only bindings backed by an immutable buffer may be cached across frames.
        bool objectBindingImmutable = false;
    };

    explicit FrameObjectBindingProvider(CompositeRenderer& renderer);
    virtual ~FrameObjectBindingProvider() = default;

    void BeginFrame(const FrameDescriptor& frameDescriptor);
    void EndFrame();
    bool TryReservePreparedFrameResources();
    void ReleaseReservedPreparedFrameResources();
    bool HasReservedPreparedFrameResources() const;
    virtual void BindCaptureFrameSlot(size_t slotIndex);
    virtual void UnbindCaptureFrameSlot();
    // Called by the producing thread; invoke on the capture thread, then unbind.
    // The provider must outlive the returned callback and its capture scope.
    virtual std::function<void(size_t)> FreezeCaptureFrame();
    bool PrepareDraw(PipelineState& pso, const Drawable& drawable);
    bool PrepareDraw(
        PipelineState& pso,
        const Drawable& drawable,
        const Material& effectiveMaterial);
    bool PrepareDraw(
        PipelineState& pso,
        const Drawable& drawable,
        const Material& effectiveMaterial,
        const Shader& effectiveShader);
    void PrepareExplicitDraw(RHICommandBuffer& commandBuffer, PipelineState& pso, const Drawable& drawable);
    // Captures only the current frame constants binding; no drawable/object state is prepared.
    bool CaptureFrameBindingSet(std::shared_ptr<RHIBindingSet>& outBindingSet);
    // Captures the current drawable/object state without refreshing frame-constant bindings.
    // Legacy providers may also return a frame binding through PreparedBindingSets.
    bool CapturePreparedObjectBindingSet(
        PipelineState& pso,
        const Drawable& drawable,
        PreparedBindingSets& outBindings);
    bool CapturePreparedBindingSets(PipelineState& pso, const Drawable& drawable, PreparedBindingSets& outBindings);

    bool IsFramePrepared() const;
    bool IsObjectPrepared() const;
    uint64_t GetPreparedDrawCount() const;
    // Object-constant ring diagnostics. A provider without a ring reports zero.
    virtual uint64_t GetLegacyObjectConstantsRingHitCount() const { return 0u; }
    virtual uint64_t GetLegacyObjectConstantsRingFallbackCount() const { return 0u; }

protected:
    struct PreparationState
    {
        bool framePrepared = false;
        bool objectPrepared = false;
        uint64_t preparedDrawCount = 0u;
        const Material* preparedMaterial = nullptr;
        const Shader* preparedShader = nullptr;
    };
    virtual PreparationState& ActivePreparationState() const;
    // Public operations protect shared device/cache state. Slot retirement waits
    // must release this lock so pending captures can finish.
    mutable std::recursive_mutex m_stateMutex;
    mutable PreparationState m_preparationState;
    virtual void OnBeginFrame(const FrameDescriptor& frameDescriptor);
    virtual void OnEndFrame();
    virtual bool OnTryReservePreparedFrameResources();
    virtual void OnReleaseReservedPreparedFrameResources();
    virtual bool OnHasReservedPreparedFrameResources() const;
    virtual bool OnPrepareDraw(PipelineState& pso, const Drawable& drawable);
    virtual void OnPrepareExplicitDraw(RHICommandBuffer& commandBuffer, PipelineState& pso, const Drawable& drawable);
    virtual bool OnCaptureFrameBindingSet(std::shared_ptr<RHIBindingSet>& outBindingSet);
    virtual bool OnCapturePreparedObjectBindingSet(
        PipelineState& pso,
        const Drawable& drawable,
        PreparedBindingSets& outBindings);
    virtual bool OnCapturePreparedBindingSets(PipelineState& pso, const Drawable& drawable, PreparedBindingSets& outBindings);

    const Material* GetPreparedMaterial() const;
    const Shader* GetPreparedShader() const;

    CompositeRenderer& m_renderer;

};
}
