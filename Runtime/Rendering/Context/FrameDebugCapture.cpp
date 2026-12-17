#include "Rendering/Context/FrameDebugCapture.h"

#include "Rendering/RHI/Core/RHICommand.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIResource.h"

#include <iterator>
#include <utility>

namespace NLS::Render
{
namespace
{
thread_local const void* currentRecording = nullptr;
}

const char* FrameDebugEventTypeName(FrameDebugEventType type)
{
    switch (type)
    {
    case FrameDebugEventType::BeginRenderPass: return "BeginRenderPass";
    case FrameDebugEventType::EndRenderPass: return "EndRenderPass";
    case FrameDebugEventType::Draw: return "Draw";
    case FrameDebugEventType::DrawIndexed: return "DrawIndexed";
    case FrameDebugEventType::DrawIndirect: return "DrawIndirect";
    case FrameDebugEventType::DrawIndexedIndirect: return "DrawIndexedIndirect";
    case FrameDebugEventType::Dispatch: return "Dispatch";
    case FrameDebugEventType::DispatchIndirect: return "DispatchIndirect";
    case FrameDebugEventType::CopyBuffer: return "CopyBuffer";
    case FrameDebugEventType::CopyBufferToTexture: return "CopyBufferToTexture";
    case FrameDebugEventType::CopyTexture: return "CopyTexture";
    case FrameDebugEventType::Barrier: return "Barrier";
    case FrameDebugEventType::SetViewport: return "SetViewport";
    case FrameDebugEventType::SetScissor: return "SetScissor";
    case FrameDebugEventType::Unknown:
    case FrameDebugEventType::Count:
    default: return "Unknown";
    }
}

FrameDebugCaptureStore& FrameDebugCaptureStore::Instance()
{
    static FrameDebugCaptureStore store;
    return store;
}

void FrameDebugCaptureStore::ArmNextFrame(const bool submittedFrame)
{
    std::lock_guard lock(m_mutex);
    m_waitForSubmission = submittedFrame;
    m_armed = true;
}

void FrameDebugCaptureStore::SetContinuousEnabled(const bool enabled, const bool submittedFrame)
{
    std::lock_guard lock(m_mutex);
    if (enabled || m_continuousEnabled)
        m_armed = enabled;
    m_continuousEnabled = enabled;
    if (enabled)
        m_waitForSubmission = submittedFrame;
}

bool FrameDebugCaptureStore::IsContinuousEnabled() const
{
    std::lock_guard lock(m_mutex);
    return m_continuousEnabled;
}

bool FrameDebugCaptureStore::IsArmed() const
{
    std::lock_guard lock(m_mutex);
    return m_armed;
}

bool FrameDebugCaptureStore::IsCapturing() const
{
    std::lock_guard lock(m_mutex);
    return m_submissionToken != 0 || !m_recordings.empty();
}

bool FrameDebugCaptureStore::HasCapturedFrame() const
{
    std::lock_guard lock(m_mutex);
    return m_hasCapturedFrame;
}

FrameDebugCaptureStore::Recording* FrameDebugCaptureStore::ActiveLocked()
{
    const auto found = m_recordings.find(currentRecording);
    return found == m_recordings.end() || found->second.complete ? nullptr : &found->second;
}

void FrameDebugCaptureStore::Merge(Recording& destination, Recording& recording)
{
    const size_t offset = destination.events.size();
    for (auto& command : recording.replay)
        command.eventIndex += offset;
    destination.events.insert(destination.events.end(), std::make_move_iterator(recording.events.begin()), std::make_move_iterator(recording.events.end()));
    destination.replay.insert(destination.replay.end(), std::make_move_iterator(recording.replay.begin()), std::make_move_iterator(recording.replay.end()));
}

void FrameDebugCaptureStore::PublishLocked(Recording& recording)
{
    m_capturedFrame = std::move(recording.events);
    m_capturedReplayStream = std::move(recording.replay);
    m_hasCapturedFrame = true;
    m_armed = m_continuousEnabled;
    m_snapshotFocusOrdinal = 0;
}

uint64_t FrameDebugCaptureStore::BeginSubmission(const uint64_t frameId)
{
    std::lock_guard lock(m_mutex);
    if (!m_armed || m_submissionToken || !m_recordings.empty())
        return 0;
    m_submissionToken = ++m_generation;
    m_frameId = frameId;
    m_bufferIndex = 0;
    m_submission = {};
    m_eventSnapshotBudgetBytes = kFrameDebugEventSnapshotBudgetBytes;
    return m_submissionToken;
}

bool FrameDebugCaptureStore::IsCollectingSubmission() const
{
    std::lock_guard lock(m_mutex);
    return m_submissionToken != 0;
}

void FrameDebugCaptureStore::SubmitRecording(const uint64_t token, const void* owner, const QueueType queue)
{
    std::lock_guard lock(m_mutex);
    if (!token || token != m_submissionToken)
        return;
    const auto found = m_recordings.find(owner);
    if (found == m_recordings.end() || !found->second.complete)
        return;
    for (auto& event : found->second.events)
    {
        event.frameId = m_frameId;
        event.commandBufferIndex = m_bufferIndex;
        event.queue = queue;
    }
    ++m_bufferIndex;
    Merge(m_submission, found->second);
    m_recordings.erase(found);
}

void FrameDebugCaptureStore::ExecuteChild(const void* parent, const void* child)
{
    std::lock_guard lock(m_mutex);
    auto destination = m_recordings.find(parent);
    auto source = m_recordings.find(child);
    if (destination == m_recordings.end() || source == m_recordings.end() || !source->second.complete || destination->second.complete)
        return;
    Merge(destination->second, source->second);
    m_recordings.erase(source);
    currentRecording = parent;
}

void FrameDebugCaptureStore::EndSubmission(const uint64_t token, const bool success)
{
    std::lock_guard lock(m_mutex);
    if (!token || token != m_submissionToken)
        return;
    if (success && !m_submission.events.empty())
        PublishLocked(m_submission);
    m_submission = {};
    m_recordings.clear();
    m_submissionToken = 0;
}

void FrameDebugCaptureStore::BeginFrameCapture(const void* ownerToken)
{
    std::lock_guard lock(m_mutex);
    if (!m_armed || !ownerToken)
        return;
    if (!m_submissionToken)
    {
        if (m_waitForSubmission || !m_recordings.empty())
            return;
        m_eventSnapshotBudgetBytes = kFrameDebugEventSnapshotBudgetBytes;
    }
    m_recordings[ownerToken] = {};
    currentRecording = ownerToken;
}

void FrameDebugCaptureStore::RecordEvent(FrameDebugEvent event)
{
    std::lock_guard lock(m_mutex);
    auto* active = ActiveLocked();
    if (!active)
        return;
    active->events.push_back(std::move(event));
}

void FrameDebugCaptureStore::AttachPassSnapshot(
    std::shared_ptr<RHITexture> texture,
    std::shared_ptr<RHITextureView> view)
{
    std::lock_guard lock(m_mutex);
    auto* active = ActiveLocked();
    if (!active)
        return;
    for (size_t index = active->events.size(); index-- > 0u;)
    {
        FrameDebugEvent& event = active->events[index];
        if (event.type == FrameDebugEventType::BeginRenderPass)
        {
            event.renderTarget = texture;
            event.renderTargetView = std::move(view);
            return;
        }
    }
}

void FrameDebugCaptureStore::AnnotateLastEvent(FrameDebugResourceInfo info)
{
    std::lock_guard lock(m_mutex);
    auto* active = ActiveLocked();
    if (!active || active->events.empty())
        return;
    FrameDebugEvent& event = active->events.back();
    event.vertexShaderName = std::move(info.vertexShaderName);
    event.fragmentShaderName = std::move(info.fragmentShaderName);
    event.computeShaderName = std::move(info.computeShaderName);
    event.vertexShaderEntryPoint = std::move(info.vertexShaderEntryPoint);
    event.fragmentShaderEntryPoint = std::move(info.fragmentShaderEntryPoint);
    event.computeShaderEntryPoint = std::move(info.computeShaderEntryPoint);
    event.vertexShaderBytecodeBytes = info.vertexShaderBytecodeBytes;
    event.fragmentShaderBytecodeBytes = info.fragmentShaderBytecodeBytes;
    event.computeShaderBytecodeBytes = info.computeShaderBytecodeBytes;
    event.primitiveTopologyName = std::move(info.primitiveTopologyName);
    event.materialName = std::move(info.materialName);
    event.objectIndex = info.objectIndex;
    event.vertexBufferName = std::move(info.vertexBufferName);
    event.indexBufferName = std::move(info.indexBufferName);
    event.boundTextureNames = std::move(info.boundTextureNames);
    event.boundBufferNames = std::move(info.boundBufferNames);
    event.boundTextureViews = std::move(info.boundTextureViews);
}

void FrameDebugCaptureStore::AttachSnapshotToLastEvent(
    std::shared_ptr<RHITexture> texture,
    std::shared_ptr<RHITextureView> view)
{
    std::lock_guard lock(m_mutex);
    auto* active = ActiveLocked();
    if (!active || active->events.empty())
        return;
    FrameDebugEvent& event = active->events.back();
    event.renderTarget = std::move(texture);
    event.renderTargetView = std::move(view);
}

bool FrameDebugCaptureStore::TryConsumeEventSnapshotBudget(const uint64_t estimatedBytes)
{
    std::lock_guard lock(m_mutex);
    auto* active = ActiveLocked();
    if (!active || estimatedBytes > m_eventSnapshotBudgetBytes)
        return false;
    const size_t lastEventOrdinal = active->events.empty() ? 0u : active->events.size() - 1u;
    if (lastEventOrdinal < m_snapshotFocusOrdinal)
        return false;
    m_eventSnapshotBudgetBytes -= estimatedBytes;
    return true;
}

void FrameDebugCaptureStore::SetSnapshotFocusEventOrdinal(const size_t ordinal)
{
    std::lock_guard lock(m_mutex);
    m_snapshotFocusOrdinal = ordinal;
}

size_t FrameDebugCaptureStore::GetSnapshotFocusEventOrdinal() const
{
    std::lock_guard lock(m_mutex);
    return m_snapshotFocusOrdinal;
}

bool CaptureFrameDebugSnapshotCopy(
    RHICommandBuffer& commandBuffer,
    const std::shared_ptr<RHITexture>& source,
    RHIDevice& device,
    std::shared_ptr<RHITexture>& outTexture,
    std::shared_ptr<RHITextureView>& outView)
{
    if (source == nullptr)
        return false;
    const auto sourceDesc = source->GetDesc();
    if ((static_cast<uint32_t>(sourceDesc.usage) & static_cast<uint32_t>(TextureUsageFlags::CopySrc)) == 0u)
        return false;

    auto snapshotDesc = sourceDesc;
    snapshotDesc.usage = snapshotDesc.usage | TextureUsageFlags::CopyDst | TextureUsageFlags::Sampled;
    snapshotDesc.debugName += "_FrameDebugSnapshot";
    auto snapshot = device.CreateTexture(snapshotDesc);
    if (snapshot == nullptr)
        return false;
    RHITextureViewDesc viewDesc;
    viewDesc.format = snapshotDesc.format;
    viewDesc.colorSpace = snapshotDesc.colorSpace;
    viewDesc.subresourceRange = {0u, 1u, 0u, 1u};
    auto snapshotView = device.CreateTextureView(snapshot, viewDesc);
    if (snapshotView == nullptr)
        return false;

    RHIBarrierDesc toCopy;
    toCopy.textureBarriers.push_back({source, ResourceState::Unknown, ResourceState::CopySrc});
    toCopy.textureBarriers.push_back({snapshot, ResourceState::Unknown, ResourceState::CopyDst});
    commandBuffer.Barrier(toCopy);

    RHITextureCopyDesc copy;
    copy.source = source;
    copy.destination = snapshot;
    copy.extent = {snapshotDesc.extent.width, snapshotDesc.extent.height, 1u};
    commandBuffer.CopyTexture(copy);

    RHIBarrierDesc back;
    back.textureBarriers.push_back({source, ResourceState::Unknown, ResourceState::ShaderRead});
    back.textureBarriers.push_back({snapshot, ResourceState::Unknown, ResourceState::ShaderRead});
    commandBuffer.Barrier(back);

    outTexture = std::move(snapshot);
    outView = std::move(snapshotView);
    return true;
}

void FrameDebugCaptureStore::AppendReplayCommand(FrameReplayCommand command)
{
    constexpr size_t kMaxReplayCommands = 262144u;
    std::lock_guard lock(m_mutex);
    auto* active = ActiveLocked();
    if (!active || active->replay.size() >= kMaxReplayCommands)
        return;
    if (active->events.empty())
        return;
    command.eventIndex = active->events.size() - 1u;
    if (command.kind == FrameReplayKind::PassBegin)
    {
        while (command.eventIndex > 0 && active->events[command.eventIndex].type != FrameDebugEventType::BeginRenderPass)
            --command.eventIndex;
    }
    active->replay.push_back(std::move(command));
}

void FrameDebugCaptureStore::EndFrameCapture(const void* ownerToken)
{
    std::lock_guard lock(m_mutex);
    const auto found = m_recordings.find(ownerToken);
    if (found == m_recordings.end())
        return;
    found->second.complete = true;
    if (!m_submissionToken)
    {
        PublishLocked(found->second);
        m_recordings.erase(found);
    }
    if (currentRecording == ownerToken)
        currentRecording = nullptr;
}

void FrameDebugCaptureStore::DiscardCapture(const void* ownerToken)
{
    std::lock_guard lock(m_mutex);
    m_recordings.erase(ownerToken);
    if (currentRecording == ownerToken)
        currentRecording = nullptr;
}

std::vector<FrameDebugEvent> FrameDebugCaptureStore::TakeCapturedFrame(std::vector<FrameReplayCommand>* replay)
{
    std::lock_guard lock(m_mutex);
    std::vector<FrameDebugEvent> taken = std::move(m_capturedFrame);
    m_capturedFrame.clear();
    if (replay != nullptr)
        *replay = std::move(m_capturedReplayStream);
    m_capturedReplayStream.clear();
    m_hasCapturedFrame = false;
    return taken;
}

void FrameDebugCaptureStore::ResetForTesting()
{
    std::lock_guard lock(m_mutex);
    m_armed = false;
    m_continuousEnabled = false;
    m_submissionToken = 0;
    m_waitForSubmission = false;
    m_recordings.clear();
    m_submission = {};
    currentRecording = nullptr;
    m_capturedFrame.clear();
    m_capturedReplayStream.clear();
    m_hasCapturedFrame = false;
    m_eventSnapshotBudgetBytes = 0u;
    m_snapshotFocusOrdinal = 0u;
}
}
