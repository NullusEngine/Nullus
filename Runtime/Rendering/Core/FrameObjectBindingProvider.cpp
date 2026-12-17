#include "Rendering/Core/FrameObjectBindingProvider.h"

#include "Rendering/Core/CompositeRenderer.h"
#include "Rendering/Resources/Material.h"

namespace NLS::Render
{
FrameObjectBindingProvider::FrameObjectBindingProvider(CompositeRenderer& renderer)
    : m_renderer(renderer)
{
}

FrameObjectBindingProvider::PreparationState& FrameObjectBindingProvider::ActivePreparationState() const
{
    return m_preparationState;
}

void FrameObjectBindingProvider::BeginFrame(const FrameDescriptor& frameDescriptor)
{
    std::lock_guard lock(m_stateMutex);
    m_preparationState = {};
    m_preparationState.framePrepared = true;
    OnBeginFrame(frameDescriptor);
}

void FrameObjectBindingProvider::EndFrame()
{
    std::lock_guard lock(m_stateMutex);
    OnEndFrame();
    ActivePreparationState() = {};
}

bool FrameObjectBindingProvider::TryReservePreparedFrameResources()
{
    return OnTryReservePreparedFrameResources();
}

void FrameObjectBindingProvider::ReleaseReservedPreparedFrameResources()
{
    std::lock_guard lock(m_stateMutex);
    OnReleaseReservedPreparedFrameResources();
}

bool FrameObjectBindingProvider::HasReservedPreparedFrameResources() const
{
    std::lock_guard lock(m_stateMutex);
    return OnHasReservedPreparedFrameResources();
}

void FrameObjectBindingProvider::BindCaptureFrameSlot(const size_t)
{
    std::lock_guard lock(m_stateMutex);
}

void FrameObjectBindingProvider::UnbindCaptureFrameSlot()
{
    std::lock_guard lock(m_stateMutex);
}

std::function<void(size_t)> FrameObjectBindingProvider::FreezeCaptureFrame()
{
    return [this](size_t slotIndex) { BindCaptureFrameSlot(slotIndex); };
}

bool FrameObjectBindingProvider::PrepareDraw(PipelineState& pso, const Drawable& drawable)
{
    std::lock_guard lock(m_stateMutex);
    if (drawable.material != nullptr)
        return PrepareDraw(pso, drawable, *drawable.material);

    auto& state = ActivePreparationState();
    state.preparedMaterial = nullptr;
    state.preparedShader = nullptr;
    state.objectPrepared = OnPrepareDraw(pso, drawable);
    return state.objectPrepared;
}

bool FrameObjectBindingProvider::PrepareDraw(
    PipelineState& pso,
    const Drawable& drawable,
    const Material& effectiveMaterial)
{
    std::lock_guard lock(m_stateMutex);
    const auto* effectiveShader = effectiveMaterial.GetShader();
    auto& state = ActivePreparationState();
    state.preparedMaterial = &effectiveMaterial;
    state.preparedShader = effectiveShader;
    state.objectPrepared = OnPrepareDraw(pso, drawable);
    return state.objectPrepared;
}

bool FrameObjectBindingProvider::PrepareDraw(
    PipelineState& pso,
    const Drawable& drawable,
    const Material& effectiveMaterial,
    const Shader& effectiveShader)
{
    std::lock_guard lock(m_stateMutex);
    auto& state = ActivePreparationState();
    state.preparedMaterial = &effectiveMaterial;
    state.preparedShader = &effectiveShader;
    state.objectPrepared = OnPrepareDraw(pso, drawable);
    return state.objectPrepared;
}

void FrameObjectBindingProvider::PrepareExplicitDraw(
    RHICommandBuffer& commandBuffer,
    PipelineState& pso,
    const Drawable& drawable)
{
    std::lock_guard lock(m_stateMutex);
    OnPrepareExplicitDraw(commandBuffer, pso, drawable);
    ++ActivePreparationState().preparedDrawCount;
}

bool FrameObjectBindingProvider::CaptureFrameBindingSet(
    std::shared_ptr<RHIBindingSet>& outBindingSet)
{
    std::lock_guard lock(m_stateMutex);
    outBindingSet.reset();
    if (!ActivePreparationState().framePrepared)
        return false;

    return OnCaptureFrameBindingSet(outBindingSet) && outBindingSet != nullptr;
}

bool FrameObjectBindingProvider::CapturePreparedBindingSets(
    PipelineState& pso,
    const Drawable& drawable,
    PreparedBindingSets& outBindings)
{
    std::lock_guard lock(m_stateMutex);
    return OnCapturePreparedBindingSets(pso, drawable, outBindings);
}

bool FrameObjectBindingProvider::CapturePreparedObjectBindingSet(
    PipelineState& pso,
    const Drawable& drawable,
    PreparedBindingSets& outBindings)
{
    std::lock_guard lock(m_stateMutex);
    outBindings.frameBindingSet.reset();
    return OnCapturePreparedObjectBindingSet(pso, drawable, outBindings);
}

bool FrameObjectBindingProvider::IsFramePrepared() const
{
    std::lock_guard lock(m_stateMutex);
    return ActivePreparationState().framePrepared;
}

bool FrameObjectBindingProvider::IsObjectPrepared() const
{
    std::lock_guard lock(m_stateMutex);
    return ActivePreparationState().objectPrepared;
}

uint64_t FrameObjectBindingProvider::GetPreparedDrawCount() const
{
    std::lock_guard lock(m_stateMutex);
    return ActivePreparationState().preparedDrawCount;
}

const Material* FrameObjectBindingProvider::GetPreparedMaterial() const
{
    std::lock_guard lock(m_stateMutex);
    return ActivePreparationState().preparedMaterial;
}

const Shader* FrameObjectBindingProvider::GetPreparedShader() const
{
    std::lock_guard lock(m_stateMutex);
    return ActivePreparationState().preparedShader;
}

void FrameObjectBindingProvider::OnBeginFrame(const FrameDescriptor&)
{
}

void FrameObjectBindingProvider::OnEndFrame()
{
}

bool FrameObjectBindingProvider::OnTryReservePreparedFrameResources()
{
    return true;
}

void FrameObjectBindingProvider::OnReleaseReservedPreparedFrameResources()
{
}

bool FrameObjectBindingProvider::OnHasReservedPreparedFrameResources() const
{
    return false;
}

bool FrameObjectBindingProvider::OnPrepareDraw(PipelineState&, const Drawable&)
{
    return true;
}

void FrameObjectBindingProvider::OnPrepareExplicitDraw(RHICommandBuffer&, PipelineState&, const Drawable&)
{
}

bool FrameObjectBindingProvider::OnCaptureFrameBindingSet(std::shared_ptr<RHIBindingSet>&)
{
    return false;
}

bool FrameObjectBindingProvider::OnCapturePreparedObjectBindingSet(
    PipelineState& pso,
    const Drawable& drawable,
    PreparedBindingSets& outBindings)
{
    return OnCapturePreparedBindingSets(pso, drawable, outBindings);
}

bool FrameObjectBindingProvider::OnCapturePreparedBindingSets(
    PipelineState&,
    const Drawable&,
    PreparedBindingSets&)
{
    return false;
}
}
