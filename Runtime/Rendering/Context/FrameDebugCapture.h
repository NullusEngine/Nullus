#pragma once

#include "RenderDef.h"
#include "Rendering/RHI/Core/RHICommand.h"

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace NLS::Render
{
class RHITexture;
class RHITextureView;
struct RHIViewport;
struct RHIRect2D;

// One recorded RHI-level event on a captured frame (the in-engine analogue of a RenderDoc
// or Frame Debugger event browser row).
enum class FrameDebugEventType : uint8_t
{
    Unknown = 0u,
    BeginRenderPass,
    EndRenderPass,
    Draw,
    DrawIndexed,
    DrawIndirect,
    DrawIndexedIndirect,
    Dispatch,
    DispatchIndirect,
    CopyBuffer,
    CopyBufferToTexture,
    CopyTexture,
    Barrier,
    SetViewport,
    SetScissor,
    Count
};

struct NLS_RENDER_API FrameDebugEvent
{
    FrameDebugEventType type = FrameDebugEventType::Unknown;
    uint64_t frameId = 0;
    size_t commandBufferIndex = 0;
    QueueType queue = QueueType::Graphics;
    // Pass debug name for pass events; empty otherwise.
    std::string name;
    // Bound pipeline debug name at draw/dispatch time (may be empty).
    std::string pipelineName;
    // Draw: vertexCount, instanceCount, firstVertex, firstInstance.
    // DrawIndexed: indexCount, instanceCount, firstIndex, baseVertex.
    // Dispatch: groupCountX/Y/Z in countA/countB/countC.
    uint32_t countA = 0u;
    uint32_t countB = 0u;
    uint32_t countC = 0u;
    int32_t countD = 0;
    // CopyBuffer/CopyTexture byte count when statically known.
    uint64_t byteCount = 0u;
    // Last render-pass target texture retained for preview/details.
    std::string renderTargetName;
    uint32_t renderTargetWidth = 0u;
    uint32_t renderTargetHeight = 0u;
    std::shared_ptr<RHITexture> renderTarget;
    // Color attachment view of the pass (registered directly for preview).
    std::shared_ptr<RHITextureView> renderTargetView;
    // Indirect-argument buffer debug name for indirect events.
    std::string resourceName;
    // Resource-level inspection (filled by the executor at draw record time).
    std::string vertexShaderName;
    std::string fragmentShaderName;
    std::string computeShaderName;
    std::string vertexShaderEntryPoint;
    std::string fragmentShaderEntryPoint;
    std::string computeShaderEntryPoint;
    uint64_t vertexShaderBytecodeBytes = 0u;
    uint64_t fragmentShaderBytecodeBytes = 0u;
    uint64_t computeShaderBytecodeBytes = 0u;
    std::string primitiveTopologyName;
    std::string materialName;
    int64_t objectIndex = -1;
    std::string vertexBufferName;
    std::string indexBufferName;
    std::vector<std::string> boundTextureNames;
    std::vector<std::string> boundBufferNames;
    // First bound texture views retained for preview (bounded).
    std::vector<std::shared_ptr<RHITextureView>> boundTextureViews;
};

// Resource annotation applied to the most recently recorded event.
struct NLS_RENDER_API FrameDebugResourceInfo
{
    std::string vertexShaderName;
    std::string fragmentShaderName;
    std::string computeShaderName;
    std::string vertexShaderEntryPoint;
    std::string fragmentShaderEntryPoint;
    std::string computeShaderEntryPoint;
    uint64_t vertexShaderBytecodeBytes = 0u;
    uint64_t fragmentShaderBytecodeBytes = 0u;
    uint64_t computeShaderBytecodeBytes = 0u;
    std::string primitiveTopologyName;
    std::string materialName;
    int64_t objectIndex = -1;
    std::string vertexBufferName;
    std::string indexBufferName;
    std::vector<std::string> boundTextureNames;
    std::vector<std::string> boundBufferNames;
    std::vector<std::shared_ptr<RHITextureView>> boundTextureViews;
};

[[nodiscard]] NLS_RENDER_API const char* FrameDebugEventTypeName(FrameDebugEventType type);

// One serialized RHI command for exact replay (the RHI-level analogue of a
// RenderDoc API stream): recorded by the executor alongside FrameDebugEvents
// (1:1, eventIndex links back to the event row) and re-issued verbatim by
// the replay engine to preview framebuffer state at any event.
enum class FrameReplayKind : uint8_t
{
    PassBegin = 0u,
    PassEnd,
    Draw,
    Dispatch,
    CopyTexture,
    Count
};

enum class FrameReplayDrawVariant : uint8_t
{
    DirectNonIndexed = 0u,
    DirectIndexed,
    ProceduralIndirect,
    IndexedIndirect
};

struct NLS_RENDER_API FrameReplayCommand
{
    FrameReplayKind kind = FrameReplayKind::PassBegin;
    // Index of the FrameDebugEvent this command produced (assigned by the
    // store at append time to the most recent event).
    size_t eventIndex = 0u;

    // PassBegin: the exact render-pass description used live (attachment
    // views reference the original target textures, cloned at replay).
    RHIRenderPassDesc passDesc;
    RHIViewport viewport{};
    bool hasViewport = false;

    // Draw / Dispatch.
    std::shared_ptr<RHIGraphicsPipeline> pipeline;
    std::shared_ptr<RHIComputePipeline> computePipeline;
    std::shared_ptr<RHIBindingSet> frameSet;
    std::shared_ptr<RHIBindingSet> objectSet;
    std::shared_ptr<RHIBindingSet> passSet;
    std::shared_ptr<RHIBindingSet> materialSet;
    std::vector<std::pair<uint32_t, std::shared_ptr<RHIBindingSet>>> computeSets;
    std::shared_ptr<RHIBuffer> vertexBuffer;
    uint64_t vertexBufferOffset = 0u;
    uint32_t vertexStride = 0u;
    std::shared_ptr<RHIBuffer> indexBuffer;
    uint64_t indexOffset = 0u;
    IndexType indexType = IndexType::UInt32;
    std::shared_ptr<RHIBuffer> indirectArguments;
    uint64_t indirectOffset = 0u;
    FrameReplayDrawVariant drawVariant = FrameReplayDrawVariant::DirectNonIndexed;
    bool dispatchIndirect = false;
    // Object push constants captured verbatim (mesh draws only).
    std::array<std::byte, 16> pushConstantBytes{};
    uint32_t pushConstantBytesUsed = 0u;
    uint32_t pushConstantStageMask = 0u;
    // Draw: vertexCount/indexCount, instanceCount, firstVertex/firstIndex,
    // firstInstance/baseVertex. Dispatch: groupCountX/Y/Z in countA/B/C.
    uint32_t countA = 0u;
    uint32_t countB = 0u;
    uint32_t countC = 0u;
    int32_t countD = 0;

    // CopyTexture (source/destination translated through the clone map at
    // replay when they were pass targets).
    RHITextureCopyDesc copyDesc;
};

/// @brief Collects native recordings and publishes the submitted command buffers in execution order.
class NLS_RENDER_API FrameDebugCaptureStore final
{
public:
    static FrameDebugCaptureStore& Instance();

    /**
     * @brief Arms a single capture.
     * @param submittedFrame Wait for the render executor instead of a standalone RHI recording.
     */
    void ArmNextFrame(bool submittedFrame = false);

    /**
     * @brief Claims the next submitted render package.
     * @param frameId Engine frame identifier.
     * @return Unique capture token or zero when no capture was requested.
     */
    [[nodiscard]] uint64_t BeginSubmission(uint64_t frameId);
    /**
     * @brief Appends one successfully submitted native recording to the pending frame.
     * @param token Capture token returned by BeginSubmission.
     * @param owner Native command buffer identity.
     * @param queue Queue used for submission.
     */
    void SubmitRecording(uint64_t token, const void* owner, QueueType queue);
    /**
     * @brief Splices a child at its execution point in the parent recording.
     * @param parent Native parent handle.
     * @param child Native child handle.
     */
    void ExecuteChild(const void* parent, const void* child);
    /**
     * @brief Publishes a complete submission or discards it on failure.
     * @param token Capture token returned by BeginSubmission.
     * @param success True only when all batches were submitted.
     */
    void EndSubmission(uint64_t token, bool success);
    /// @brief Reports whether a submitted frame is being collected.
    /// @return True during submission capture.
    [[nodiscard]] bool IsCollectingSubmission() const;
    /**
     * @brief Re-arms after each completed capture.
     * @param enabled Whether to keep capturing.
     * @param submittedFrame Wait for complete render submissions when enabled.
     */
    void SetContinuousEnabled(bool enabled, bool submittedFrame = false);
    [[nodiscard]] bool IsContinuousEnabled() const;
    [[nodiscard]] bool IsArmed() const;
    [[nodiscard]] bool IsCapturing() const;
    [[nodiscard]] bool HasCapturedFrame() const;

    // Backend hooks. ownerToken identifies the owning command buffer
    // (native handle); mismatched tokens are ignored so child buffers and
    // abandoned recordings cannot finalize another buffer's frame.
    void BeginFrameCapture(const void* ownerToken);
    void RecordEvent(FrameDebugEvent event);
    // Attaches a post-pass snapshot (texture + view) to the most recent
    // BeginRenderPass event of the capturing frame. Called by the executor
    // after a pass ends so step preview shows the pass output as of that
    // pass instead of the target's later final contents.
    void AttachPassSnapshot(
        std::shared_ptr<RHITexture> texture,
        std::shared_ptr<RHITextureView> view);
    // Annotates the most recently recorded event with resource-level info
    // (called by the executor right after recording a draw).
    void AnnotateLastEvent(FrameDebugResourceInfo info);
    // Attaches a per-event snapshot to the most recently recorded event.
    void AttachSnapshotToLastEvent(
        std::shared_ptr<RHITexture> texture,
        std::shared_ptr<RHITextureView> view);
    // Per-event snapshot budget for one capture, in estimated snapshot
    // bytes (bounds snapshot memory); reserves on each successful call
    // while capturing. Returns false once the budget is exhausted, or while
    // the most recently recorded event index is below the focus ordinal
    // (see SetSnapshotFocusEventOrdinal).
    bool TryConsumeEventSnapshotBudget(uint64_t estimatedBytes);
    // Focused re-capture: per-event snapshots only start at this event
    // ordinal (0 = from the first event). Consumed (reset to 0) when a
    // capture ends, so the normal full-frame budget applies afterwards.
    void SetSnapshotFocusEventOrdinal(size_t ordinal);
    [[nodiscard]] size_t GetSnapshotFocusEventOrdinal() const;
    void EndFrameCapture(const void* ownerToken);
    void DiscardCapture(const void* ownerToken);

    /**
     * @brief Consumes one recording and its matching replay commands under the same lock.
     * @param replay Receives the commands when supplied. Unused commands are discarded.
     * @return Recorded events in submission order.
     */
    [[nodiscard]] std::vector<FrameDebugEvent> TakeCapturedFrame(std::vector<FrameReplayCommand>* replay = nullptr);

    // Replay stream (serialized commands aligned 1:1 with events). Appends
    // are no-ops unless capturing; the store stamps each entry with the
    // most recent event index. Bounded per capture.
    void AppendReplayCommand(FrameReplayCommand command);
    void ResetForTesting();

private:
    FrameDebugCaptureStore() = default;
    FrameDebugCaptureStore(const FrameDebugCaptureStore&) = delete;
    FrameDebugCaptureStore& operator=(const FrameDebugCaptureStore&) = delete;

    mutable std::mutex m_mutex;
    bool m_armed = false;
    bool m_continuousEnabled = false;
    struct Recording
    {
        std::vector<FrameDebugEvent> events;
        std::vector<FrameReplayCommand> replay;
        bool complete = false;
    };
    Recording* ActiveLocked();
    static void Merge(Recording& destination, Recording& recording);
    void PublishLocked(Recording& recording);
    std::unordered_map<const void*, Recording> m_recordings;
    Recording m_submission;
    bool m_waitForSubmission = false;
    uint64_t m_generation = 0;
    uint64_t m_submissionToken = 0;
    uint64_t m_frameId = 0;
    size_t m_bufferIndex = 0;
    std::vector<FrameDebugEvent> m_capturedFrame;
    std::vector<FrameReplayCommand> m_capturedReplayStream;
    bool m_hasCapturedFrame = false;
    uint64_t m_eventSnapshotBudgetBytes = 0u;
    size_t m_snapshotFocusOrdinal = 0u;
};

// Total per-capture budget for per-event snapshot textures (bytes,
// estimated as width*height*bytesPerPixel). 256 MiB bounds snapshot memory
// while covering the common case of hundreds of draws at moderate RT sizes.
inline constexpr uint64_t kFrameDebugEventSnapshotBudgetBytes = 256ull * 1024ull * 1024ull;

// Copies a render target's current contents into a freshly allocated
// snapshot texture (with ShaderRead-compatible view) on the recording
// command buffer. Returns false without recording anything when the source
// cannot be copied from. Shared by the executor pass-end snapshots and the
// per-draw snapshots.
NLS_RENDER_API bool CaptureFrameDebugSnapshotCopy(
    class RHICommandBuffer& commandBuffer,
    const std::shared_ptr<RHITexture>& source,
    class RHIDevice& device,
    std::shared_ptr<RHITexture>& outTexture,
    std::shared_ptr<RHITextureView>& outView);
}
