#pragma once

#include "Profiling/AllocationTracker.h"
#include "Profiling/Profiler.h"
#include "Profiling/ProfilerFrameAnalysis.h"
#include "Containers/Deque.h"
#include "Containers/Map.h"
#include "Containers/Vector.h"

#include "Panels/AnalysisPanel.h"
#include "Panels/ProfilerChartSeries.h"
#include <Windowing/Dialogs/OpenFileDialog.h>
#include <Windowing/Dialogs/SaveFileDialog.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace NLS::Editor
{
/// @brief Records profiler events and displays the retained history by module.
class ProfilerPanel final : public AnalysisPanel, public NLS::Base::IProfilerDestination
{
public:
    // Order is the details-toolbar dropdown order; do not reorder casually.
    enum class ViewMode
    {
        Timeline = 0,
        Hierarchy,
        RawHierarchy,
        InvertedHierarchy,
        Flat,
        Bottlenecks,
        GpuUsage,
        FileIo,
        Screenshots,
        DynamicCounters,
        // Appended last so persisted view-mode ordinals stay stable; the
        // details dropdown maps it to its own fixed slot (see BuildContent).
        MemorySnapshot
    };

    ProfilerPanel(const std::string& title, bool opened);
    ~ProfilerPanel() override;

    void RefreshStatus();
    void BeginProfilerFrame();
    [[nodiscard]] bool IsRecordingEnabled() const;
    void SetRecordingEnabled(bool enabled);

    [[nodiscard]] bool IsTraceExportOpen() const;
    bool BeginTraceExport(const std::filesystem::path& path);
    void UpdateTraceExport(uint32_t maxFrames);
    void EndTraceExport();
    [[nodiscard]] uint32_t GetTraceExportedFrameCount() const;
    [[nodiscard]] NLS::Base::ProfilerSessionStats GetSessionStats() const;

    // Capture management, mirroring the Profiler window toolbar.
    void ClearCapturedFrames();
    [[nodiscard]] bool IsClearOnPlayEnabled() const;
    void SetClearOnPlayEnabled(bool enabled);

    // Retained-frame history. Frame indices are absolute: the first frame ever
    // completed is 0 and indices keep increasing as old frames leave the ring.
    [[nodiscard]] uint32_t GetRetainedFrameCount() const;
    [[nodiscard]] int64_t GetFirstRetainedFrameIndex() const;
    [[nodiscard]] int64_t GetLastRetainedFrameIndex() const;
    [[nodiscard]] bool IsFollowingLatestFrame() const;
    // Absolute index of the frame on screen, or -1 when nothing is retained.
    [[nodiscard]] int64_t GetSelectedFrameIndex() const;
    void SelectFrame(int64_t frameIndex);
    void SelectPreviousFrame();
    void SelectNextFrame();
    void SelectLatestFrame();

    [[nodiscard]] ViewMode GetViewMode() const;
    void SetViewMode(ViewMode mode);

    // Frame range highlighted by the chart and used by the Bottlenecks view.
    // Absolute frame indices; an unset range means all retained frames.
    void SetFrameRange(int64_t startFrame, int64_t endFrame);
    void ClearFrameRange();
    [[nodiscard]] bool HasFrameRange() const;
    [[nodiscard]] std::pair<int64_t, int64_t> GetFrameRange() const;

    // Display order of the six hierarchy columns (canonical indices):
    // 0 Name, 1 Total %, 2 Self %, 3 Calls, 4 Total ms, 5 Self ms.
    [[nodiscard]] std::array<int, 6> GetHierarchyColumnOrder() const;
    void SetHierarchyColumnOrder(const std::array<int, 6>& order);

    // Hierarchy expand/collapse state, keyed by thread + row path.
    void ToggleHierarchyCollapsed(const std::string& threadName, const std::string& path);
    [[nodiscard]] bool IsHierarchyCollapsed(const std::string& threadName, const std::string& path) const;

    /**
     * @brief Switches the detail view to a registered profiler module.
     * @param moduleId Module identifier stored by the profiler registry.
     */
    void ActivateModule(const std::string& moduleId);
    [[nodiscard]] std::string GetActiveModuleId() const;

    // Timeline rectangle selection (Shift+drag): a time range inside the
    // selected frame, summarized in the details area.
    [[nodiscard]] bool HasTimeRangeSelection() const;
    void ClearTimeRangeSelection();

    // Selects the next span matching the search text in the selected frame.
    bool FindNextSearchMatch();
    void SetSearchText(std::string search);

    // Writes every retained frame as a Chrome trace JSON document (the same
    // format the validation trace export streams). Returns false when the
    // file cannot be opened.
    bool ExportRetainedFrames(const std::filesystem::path& path);
    // Loads a capture saved by ExportRetainedFrames, replacing the retained
    // frames. Returns false (and records the reason) when parsing fails.
    bool LoadCaptureFile(const std::filesystem::path& path);
    void SetCaptureDirectory(std::filesystem::path directory);
    // Loads persisted panel preferences and enables saving future changes.
    // Production creates the panel through Editor::SetupUI, which calls this;
    // isolated uses keep the in-memory defaults.
    void RestorePreferences();
    // Counters sealed into the frame currently on screen (empty when none).
    [[nodiscard]] std::vector<NLS::Base::ProfilerCounterSample> GetSelectedFrameCounters() const;
    [[nodiscard]] const std::filesystem::path& GetCaptureDirectory() const { return m_captureDirectory; }
    // One-shot screenshot request consumed by the editor frame loop.
    void RequestScreenshot();
    bool TakeScreenshotRequest();
    void NotifyScreenshotCaptureResult(bool captured, const std::string& detail);
    [[nodiscard]] size_t GetSelectedFrameGpuSpanCount() const;
    [[nodiscard]] size_t GetSelectedFrameResolvedGpuSpanCount() const;
    [[nodiscard]] size_t GetSelectedFrameFlowCount() const;
    // Selects one GPU event (by display order: start time, depth, name) in
    // the selected frame for the GPU Usage event details.
    void SelectGpuEvent(size_t displayIndex);

    // Memory snapshots: each capture keeps the
    // previous tracked-allocation snapshot so the Memory Snapshot view can
    // diff growth between the last two captures.
    void CaptureMemorySnapshot();
    [[nodiscard]] size_t GetMemorySnapshotCount() const;
    [[nodiscard]] NLS::Base::AllocationSnapshotDiff GetMemorySnapshotDiff() const;
    // Tracked-object captures paired with the allocation snapshots above
    // (each CaptureMemorySnapshot also captures registered objects, kept
    // as the last two captures for diffing and reference inspection).
    [[nodiscard]] size_t GetTrackedObjectCaptureCount() const;
    [[nodiscard]] NLS::Base::TrackedObjectDiff GetTrackedObjectDiff() const;
    [[nodiscard]] std::vector<NLS::Base::TrackedObjectRecord> GetLatestTrackedObjects() const;
    void SelectTrackedObject(void* pointer);
    [[nodiscard]] void* GetSelectedTrackedObject() const;
    // Records (from the latest capture) referenced by the selected object
    // (outgoing=true) or referencing it (outgoing=false), in capture
    // order. Unresolved outgoing targets have no record and are omitted.
    [[nodiscard]] std::vector<NLS::Base::TrackedObjectRecord> GetSelectedObjectReferences(
        bool outgoing) const;
    [[nodiscard]] bool IsDeepProfileEnabled() const;
    void SetDeepProfileEnabled(bool enabled);

    void BeginScope(const NLS::Base::ProfilerScopeEvent& event) override;
    void EndScope(const NLS::Base::ProfilerScopeEvent& event) override;
    void BeginGpuScope(const NLS::Base::ProfilerGpuScopeEvent& event) override;
    void EndGpuScope(const NLS::Base::ProfilerGpuScopeEvent& event) override;
    void OnResolvedGpuSpan(const NLS::Base::ProfilerResolvedGpuSpan& span) override;
    void OnFlowEvent(const NLS::Base::ProfilerFlowSample& flow) override;
    void OnCounters(const std::vector<NLS::Base::ProfilerCounterSample>& counters) override;
    [[nodiscard]] NLS::Base::ProfilerDestinationState GetState() const override;

    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
    /// @brief Poll native dialogs, capture directories and external profiler settings.
    void PrepareContent() override;

    /**
     * @brief Refresh affected profiler regions and the session readout.
     * @param root Current panel content.
     * @param width Available width in points.
     * @param height Available height in points.
     */
    void UpdateContent(UI::UIElement& root, float width, float height) override;

private:
    struct OpenSpan
    {
        std::string name;
        std::string sourceFunction;
        NLS::Base::ProfilerThreadRole threadRole = NLS::Base::ProfilerThreadRole::Unknown;
        uint32_t depth = 0u;
        int64_t startUs = 0;
        std::vector<NLS::Base::ProfilerStackFrame> callStack;
    };
    struct Frame
    {
        int64_t index = -1;
        NLS::Base::ProfilerFrameSample sample;
        ProfilerChartSample chart;
        std::map<std::string, int64_t> threadBusyUs;
        NLS::Vector<NLS::Base::ProfilerSpanSample, NLS::Base::AllocationCategory::Profiler> gpuSpans;
        NLS::Vector<NLS::Base::ProfilerSpanSample, NLS::Base::AllocationCategory::Profiler> resolvedGpuSpans;
    };

    // Selection identity spans reloads of the same frame's rows: a timeline
    // block selects one instance (spanIndex >= 0), hierarchy/flat rows select
    // an aggregate by name, thread, and hierarchy path.
    struct Selection
    {
        int64_t frameIndex = -1;
        int64_t spanIndex = -1;
        std::string name;
        std::string threadName;
        std::string path;
    };

    using FrameHistory = NLS::Deque<std::shared_ptr<const Frame>, NLS::Base::AllocationCategory::Profiler>;

    /// @brief Read-only references to sealed frames shared across the visible regions of one update.
    struct Presentation
    {
        std::vector<std::shared_ptr<const Frame>> frames;
        Selection selection;
        size_t position = 0;
        bool following = true;
        bool recording = false;
        bool clearOnPlay = false;
        bool hasFrameRange = false;
        int64_t rangeStart = -1;
        int64_t rangeEnd = -1;
        ViewMode mode = ViewMode::Timeline;
        bool initial = false;
        bool charts = false;
        bool details = false;

        /// @brief Return the absolute index of the displayed frame, or -1 for an empty history.
        [[nodiscard]] int64_t SelectedIndex() const { return frames.empty() ? -1 : frames[position]->index; }
    };

    /**
     * @brief Consume pending region changes while holding the capture lock.
     * @param initial Include both regions when constructing the shell.
     * @return Frame references and controls for the pending update.
     */
    [[nodiscard]] Presentation ReadPresentation(bool initial);
    /**
     * @brief Synchronize navigation with the retained history.
     * @param toolbar Live navigation controls.
     * @param data Frame indices and selection.
     */
    void RefreshFrameControls(UI::UIElement& toolbar, const Presentation& data);
    /**
     * @brief Publish session counters to the status label and its accessibility text.
     * @param root Profiler shell.
     * @param initial Initialize a newly created label even if the counters are unchanged.
     */
    void RefreshStatusLabel(UI::UIElement& root, bool initial);
    /**
     * @brief Create the chart group for the current history.
     * @param data Sealed frames and selection.
     * @param contentX Left inset in points.
     * @param contentW Chart width in points.
     * @param height Available panel height in points.
     * @return The chart group including its resize handle.
     */
    [[nodiscard]] std::unique_ptr<UI::UIElement> BuildCharts(const Presentation& data, float contentX, float contentW, float height);
    /**
     * @brief Create the current detail view and its local controls.
     * @param data Frames and selection for this update.
     * @param contentX Left inset in points.
     * @param contentW Detail area width in points.
     * @param height Available panel height in points.
     * @param detailsTop Top of the scrollable detail area in points.
     * @return The detail subtree.
     */
    [[nodiscard]] std::unique_ptr<UI::UIElement> BuildDetails(const Presentation& data, float contentX, float contentW, float height, float detailsTop);

    void WriteExportFrame(std::ofstream& stream, const Frame& frame,
        std::map<std::string, uint32_t>& threadIds, std::set<uint32_t>& announcedThreadIds, bool& hasEvent);
    void ResetFrameRangeLocked();
    void SelectChartFrame(int64_t frame, bool extend);
    void ToggleModulePin(const std::string& moduleId);
    void AppendModuleMenu(UI::UIElement& root, float width, float height);
    static constexpr float kScrollWidth = 13.0f;
    static void AttachScrollable(UI::UIElement& parent, std::unique_ptr<UI::UIElement> content, const std::string& id, float right);
    void OnFocusChanged(bool focused) override;
    void OnOpenChanged(bool opened) override;
    static constexpr size_t kMaxPinnedModules = 4u;
    void BindPaneResize(UI::UIElement& divider, float& preference, float value, float minimum, float maximum, bool horizontal);
    void CloseTraceExport();
    void PollSaveDialog();
    void PollLoadDialog();
    void SavePreferences() const;
    void RefreshCapturesCache();
    void RefreshScreenshotsCache();
    // Caller holds m_mutex. Returns the deque position of the selected frame.
    [[nodiscard]] size_t ResolveSelectedFramePositionLocked() const;

    mutable std::mutex m_mutex;
    NLS::Map<std::string, NLS::Vector<OpenSpan, NLS::Base::AllocationCategory::Profiler>, NLS::Base::AllocationCategory::Profiler> m_openScopes;
    NLS::Map<std::string, NLS::Vector<OpenSpan, NLS::Base::AllocationCategory::Profiler>, NLS::Base::AllocationCategory::Profiler> m_openGpuScopes;
    std::set<uint32_t> m_announcedThreadIds;
    std::map<std::string, uint32_t> m_threadIds;
    NLS::Base::ProfilerFrameSample m_currentFrame;
    NLS::Vector<NLS::Base::ProfilerSpanSample, NLS::Base::AllocationCategory::Profiler> m_currentGpuSpans;
    NLS::Vector<NLS::Base::ProfilerSpanSample, NLS::Base::AllocationCategory::Profiler> m_currentResolvedGpuSpans;
    FrameHistory m_frames;
    FrameHistory m_exportFrames;
    int64_t m_nextFrameIndex = 0;
    bool m_recording = false;
    bool m_clearOnPlay = false;
    bool m_followLatest = true;
    int64_t m_selectedFrameIndex = -1;
    Selection m_selection;
    ViewMode m_viewMode = ViewMode::Timeline;
    NLS::Base::ProfilerHierarchySort m_hierarchySort = NLS::Base::ProfilerHierarchySort::Total;
    bool m_hierarchyAscending = false;
    size_t m_hierarchyThreadIndex = 0u;
    // Column width fractions for Name/Total/Self/Calls/Total ms/Self ms.
    std::array<float, 6> m_hierarchyColumnWidths{0.34f, 0.13f, 0.13f, 0.10f, 0.15f, 0.15f};
    std::array<int, 6> m_hierarchyColumnOrder{0, 1, 2, 3, 4, 5};
    int m_columnDragIndex = -1;
    float m_columnDragStartX = 0.0f;
    std::array<float, 6> m_columnDragStartWidths{};
    int m_columnReorderIndex = -1;
    float m_columnReorderStartX = 0.0f;
    bool m_columnDragged = false;
    std::set<std::string> m_collapsedPaths;
    std::vector<std::string> m_pinnedModules;
    enum class ModuleMenu
    {
        Closed,
        Modules,
        Configure,
        ConfirmReset
    };
    ModuleMenu m_moduleMenu = ModuleMenu::Closed;
    bool m_highlightsVisible = true;
    std::string m_newModuleName;
    std::string m_newModuleCategory;
    float m_chartHeight = 108.0f;
    int m_targetFps = 60;
    std::set<Base::ProfilerThreadRole> m_hiddenThreads;
    float m_pinnedHeight = 0.0f;
    float m_captureWidth = 270.0f;
    std::string m_captureSearch;
    float* m_resizingPane = nullptr;
    float m_resizeOrigin = 0.0f;
    bool m_hasFrameRange = false;
    int64_t m_rangeStartFrame = -1;
    int64_t m_rangeEndFrame = -1;
    bool m_timelineDragging = false;
    float m_timelineDragLastX = 0.0f;
    bool m_rectSelecting = false;
    float m_rectStartFrac = 0.0f;
    float m_rectCurrentFrac = 0.0f;
    bool m_hasTimeRange = false;
    int64_t m_timeRangeStartUs = 0;
    int64_t m_timeRangeEndUs = 0;
    int64_t m_timeRangeFrameIndex = -1;
    int m_searchMatchOrdinal = -1;
    std::string m_activeModuleId;
    std::string m_dynamicSeriesName;
    std::string m_search;
    bool m_traceOpen = false;
    bool m_traceHasEvent = false;
    uint32_t m_exportedFrames = 0u;
    float m_timelineZoom = 1.0f;
    int64_t m_timelineOffsetUs = 0;
    std::filesystem::path m_tracePath;
    std::ofstream m_trace;
    std::unique_ptr<Dialogs::SaveFileDialog> m_saveDialog;
    std::unique_ptr<Dialogs::OpenFileDialog> m_loadDialog;
    bool m_capturesOpen = false;
    bool m_screenshotRequested = false;
    bool m_preferencesEnabled = false;
    std::filesystem::path m_captureDirectory;
    NLS::Vector<std::filesystem::path, NLS::Base::AllocationCategory::Profiler> m_capturesCache;
    std::chrono::steady_clock::time_point m_capturesScannedAt{};
    std::string m_statusLine;
    std::string m_detailLine;
    std::string m_messageLine;
    bool m_statusChanged = true;
    NLS::Base::ProfilerSessionStats m_statusStats;
    bool m_statusTracyConnected = false;
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> m_screenshotsCache;
    std::chrono::steady_clock::time_point m_screenshotsScannedAt{};
    float m_chartScroll = 0;
    float m_pinnedScroll = 0;
    float m_detailsScroll = 0;
    int64_t m_lastObservedFrame = -1;
    uint64_t m_modulesRevision = 0;
    bool m_chartsChanged = true;
    bool m_detailsChanged = true;
    // Last two tracked-allocation snapshots (older first) for diffing.
    NLS::Vector<NLS::Base::AllocationSnapshot, NLS::Base::AllocationCategory::Profiler> m_memorySnapshots;
    // Last two tracked-object captures paired with m_memorySnapshots.
    NLS::Vector<NLS::Vector<NLS::Base::TrackedObjectRecord, NLS::Base::AllocationCategory::Profiler>, NLS::Base::AllocationCategory::Profiler> m_memoryObjectCaptures;
    void* m_selectedTrackedObject = nullptr;
};
}
