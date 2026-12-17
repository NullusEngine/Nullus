#include "Panels/ProfilerPanel.h"
#include "Panels/EditorPanelPrimitives.h"

#include "Debug/Logger.h"
#include "Panels/ProfilerModuleRegistry.h"
#include "Profiling/ProfilerCaptureIO.h"
#include "Profiling/TracyProfiler.h"
#include "Settings/EditorPrefs.h"
#include "UI/RetainedEditorForm.h"
#include <UI/Controls/ControlGeometry.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/TextField.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/Scroller.h>
#include <UI/Controls/DisclosureArrow.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Documents/UITreeReconciler.h>

#include <algorithm>
#include <array>
#include <format>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>

namespace NLS::Editor
{
namespace
{
constexpr size_t kRetainedFrames = 120u;
constexpr size_t kRetainedSpans = 4096u;
constexpr size_t kMaxDetailRows = 200u;
constexpr size_t kMaxTimelineThreads = 16u;
constexpr size_t kMaxTimelineBlocks = 2000u;
constexpr float kLaneHeight = 18.0f;


int64_t NowMicroseconds()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

const char* AvailabilityName(const NLS::Base::ProfilerAvailability availability)
{
    switch (availability)
    {
    case NLS::Base::ProfilerAvailability::Available: return "Available";
    case NLS::Base::ProfilerAvailability::Disabled: return "Disabled";
    case NLS::Base::ProfilerAvailability::Unavailable: return "Unavailable";
    case NLS::Base::ProfilerAvailability::Unsupported: return "Unsupported";
    }
    return "Unknown";
}

std::string Milliseconds(const int64_t microseconds)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2f ms", static_cast<double>(microseconds) / 1000.0);
    return buffer;
}

// Display order for the GPU event list: by start time, then depth, then
// name. Shared by the GPU Usage view rendering and SelectGpuEvent so the
// display indices stored in the selection always resolve identically.
template<class SpanRange>
std::vector<size_t> SortedGpuEventOrder(const SpanRange& spans)
{
    std::vector<size_t> order(spans.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::sort(order.begin(), order.end(), [&spans](const size_t left, const size_t right) {
        const auto& a = spans[left];
        const auto& b = spans[right];
        if (a.startUs != b.startUs)
            return a.startUs < b.startUs;
        if (a.depth != b.depth)
            return a.depth < b.depth;
        return a.name < b.name;
    });
    return order;
}

std::string Percent(const double value)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.1f%%", value);
    return buffer;
}

std::string EscapeJson(const std::string& value)
{
    std::string escaped;
    escaped.reserve(value.size());
    for (const char c : value)
    {
        switch (c)
        {
        case '"': escaped += "\\\""; break;
        case '\\': escaped += "\\\\"; break;
        case '\n': escaped += "\\n"; break;
        case '\r': escaped += "\\r"; break;
        case '\t': escaped += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20u)
            {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned int>(static_cast<unsigned char>(c)));
                escaped += buffer;
            }
            else
            {
                escaped += c;
            }
            break;
        }
    }
    return escaped;
}

// Stable per-name colors for timeline blocks: same marker, same hue, every frame.
Maths::Color BlockColor(const std::string& name, const bool selected)
{
    static constexpr std::array<std::array<float, 4>, 8> kPalette{{
        {0.36f, 0.62f, 0.96f, 0.95f},
        {0.95f, 0.65f, 0.25f, 0.95f},
        {0.45f, 0.80f, 0.45f, 0.95f},
        {0.85f, 0.45f, 0.75f, 0.95f},
        {0.55f, 0.75f, 0.95f, 0.95f},
        {0.95f, 0.45f, 0.45f, 0.95f},
        {0.65f, 0.55f, 0.95f, 0.95f},
        {0.95f, 0.85f, 0.40f, 0.95f},
    }};
    if (selected)
        return {0.98f, 0.55f, 0.20f, 1.0f};
    const auto& color = kPalette[std::hash<std::string>{}(name) % kPalette.size()];
    return {color[0], color[1], color[2], color[3]};
}

void ApplyBlockColor(UI::UIElement& element, const std::string& name, const bool selected)
{
    UI::UIStyle style = element.GetStyle();
    style.backgroundColor = BlockColor(name, selected);
    style.borderWidth = 1.0f;
    style.borderColor = {0.05f, 0.05f, 0.08f, 0.8f};
    element.SetStyle(style);
}

Maths::Rect PanelBounds(const UI::UIElement& element)
{
    auto bounds = element.GetLayoutRect();
    const auto origin = UI::GetSurfaceOrigin(element);
    bounds.x = origin.x;
    bounds.y = origin.y;
    return bounds;
}

void PlaceBlock(UI::UIElement& element, const float x, const float y, const float width, const float height)
{
    UI::UILayoutParams layout;
    layout.offsetMin = {x, y};
    layout.size = {width, height};
    layout.clipChildren = true;
    element.SetLayout(layout);
}

void AddBand(UI::Shape& plot, float x0, float x1, float top0, float top1, float bottom0, float bottom1, Maths::Color color)
{
    plot.AddShapeTriangle({x0, bottom0}, {x0, top0}, {x1, top1}, color);
    plot.AddShapeTriangle({x0, bottom0}, {x1, top1}, {x1, bottom1}, color);
}

void AddBar(UI::Shape& plot, float x, float width, float height, Maths::Color color)
{
    AddBand(plot, x, x + width, 0, 0, height, height, color);
}

template<typename Describe, typename Select>
void BindHistoryPlot(UI::Shape& plot, size_t count, Describe describe, Select select)
{
    plot.SetInteractive(count != 0);
    if (!count)
        return;
    const auto column = [count](const UI::UIEvent& event)
    {
        const auto bounds = PanelBounds(*event.currentTarget);
        const float fraction = bounds.width > 0 ? (event.position.x - bounds.x) / bounds.width : 0;
        return (std::min)(count - 1, static_cast<size_t>(std::clamp(fraction, 0.0f, 1.0f) * static_cast<float>(count)));
    };
    const auto hover = [column, describe = std::move(describe)](UI::UIEvent& event)
    {
        event.currentTarget->SetTooltip(describe(column(event)));
    };
    plot.AddEventListener(UI::UIEventType::HoverEnter, hover);
    plot.AddEventListener(UI::UIEventType::PointerMove, hover);
    plot.AddEventListener(UI::UIEventType::Click, [column, select = std::move(select)](UI::UIEvent& event)
                          { select(column(event), (event.modifiers & UI::UIInputModifierShift) != 0u); });
}

constexpr std::array kTargetRates{30, 60, 72, 90, 120};
constexpr float kHighlightsHeight = 41.0f;
constexpr float kLegendWidth = 180.0f;
constexpr auto kDirectoryScanInterval = std::chrono::seconds(2);

Maths::Color ThreadColor(const Base::ProfilerThreadRole role)
{
    constexpr std::array<std::array<float, 3>, 7> colors{{{0.65f, 0.66f, 0.70f}, {0.45f, 0.73f, 0.32f}, {0.33f, 0.65f, 0.91f}, {0.95f, 0.65f, 0.22f}, {0.42f, 0.80f, 0.79f}, {0.78f, 0.54f, 0.83f}, {0.65f, 0.66f, 0.70f}}};
    const auto& color = colors.at(static_cast<size_t>(role));
    return {color[0], color[1], color[2], 1};
}

using CpuStack = std::map<Base::ProfilerThreadRole, std::vector<double>>;

CpuStack BuildCpuStack(std::span<const ProfilerChartReference> frames)
{
    CpuStack layers;
    for (size_t i = 0; i < frames.size(); ++i)
    {
        for (const auto& [role, duration] : frames[i].get().threadTimeMs)
        {
            auto [layer, inserted] = layers.try_emplace(role, frames.size());
            layer->second[i] = duration;
        }
    }
    return layers;
}

struct TimelineHit
{
    float left;
    float right;
    size_t index;
};

void AddTimelineBand(UI::Shape& surface, std::vector<TimelineHit>& hits, float x, float width, size_t index, Maths::Color color)
{
    const float height = kLaneHeight - 2;
    const float border = (std::min)(1.0f, width * 0.25f);
    AddBar(surface, x, width, height, {0.05f, 0.05f, 0.08f, 0.8f});
    AddBand(surface, x + border, x + width - border, 1, 1, height - 1, height - 1, color);
    hits.push_back({x, x + width, index});
}

void AddFrameMarker(UI::UIElement& row, const std::string& id, float x, float height)
{
    auto marker = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "chart/cursor/" + id);
    PlaceBlock(*marker, x - 0.75f, 0, 1.5f, height);
    marker->SetBackgroundColor({0.98f, 0.98f, 0.98f, 0.96f});
    marker->SetInteractive(false);
    row.AddChild(std::move(marker));
}

void AddChartGrid(UI::UIElement& row, const std::string& id, float width, float height, size_t frames)
{
    auto grid = std::make_unique<UI::Shape>("chart/grid/" + id);
    PlaceBlock(*grid, kLegendWidth, 0, width, height);
    grid->SetInteractive(false);
    const Maths::Color line{0.65f, 0.65f, 0.65f, 0.20f};
    for (int division = 1; division < 4; ++division)
    {
        const float y = height * static_cast<float>(division) * 0.25f;
        grid->AddShapeLine({0, y}, {width, y}, 1, line);
    }
    const size_t step = (std::max)(size_t{1}, (frames + 7) / 8);
    for (size_t i = step; i < frames; i += step)
    {
        const float x = width * static_cast<float>(i) / static_cast<float>(frames);
        grid->AddShapeLine({x, 0}, {x, height}, 1, line);
    }
    row.AddChild(std::move(grid));
}

// Container for timeline lanes. The input router walks ancestors looking for a
// wheel handler before falling back to the enclosing ScrollView, so owning
// HandleWheel here gives the timeline wheel-zoom precedence over scrolling
// the details form (the timeline zooms under the cursor).
class TimelineViewportElement final : public UI::UIElement
{
public:
    explicit TimelineViewportElement(std::string name)
        : UI::UIElement(UI::UIElementType::Panel, std::move(name))
    {
    }

    std::function<bool(double)> wheelHandler;

    bool HandleWheel(const double delta) override
    {
        return wheelHandler != nullptr && wheelHandler(delta);
    }
};
}

ProfilerPanel::ProfilerPanel(const std::string& title, bool opened)
    : AnalysisPanel({.name = title, .identity = "profiler", .dock = UI::EPanelDock::Right, .opened = opened, .minSize = {900.0f, 216.0f}})
{
    RefreshStatus();
}

ProfilerPanel::~ProfilerPanel()
{
    CloseTraceExport();
}

void ProfilerPanel::RefreshStatus()
{
    const auto state = GetState();
    m_statusLine = std::string("TimelineProfiler: ") + AvailabilityName(state.availability);
    m_detailLine = state.lastError.empty() ? (state.enabled ? "Recording scopes." : "Recording is off.")
                                           : state.lastError;
}

void ProfilerPanel::PrepareContent()
{
    PollSaveDialog();
    PollLoadDialog();
    if (m_capturesOpen)
        RefreshCapturesCache();
    if (GetViewMode() == ViewMode::Screenshots)
        RefreshScreenshotsCache();

    if (m_modulesRevision != ProfilerModuleRegistry::Instance().GetRevision())
        m_chartsChanged = true;
    ObserveContent(IsDeepProfileEnabled());
}

void ProfilerPanel::RefreshScreenshotsCache()
{
    const auto now = std::chrono::steady_clock::now();
    if (m_screenshotsScannedAt != std::chrono::steady_clock::time_point{} &&
        now - m_screenshotsScannedAt < kDirectoryScanInterval)
        return;
    m_screenshotsScannedAt = now;
    if (m_captureDirectory.empty())
        return;
    auto previous = std::exchange(m_screenshotsCache, {});
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(m_captureDirectory, ec))
    {
        if (ec || !entry.is_regular_file(ec) || entry.path().extension() != ".png")
            continue;
        m_screenshotsCache.emplace_back(entry.last_write_time(ec), entry.path());
    }
    std::sort(m_screenshotsCache.begin(), m_screenshotsCache.end(),
        [](const auto& left, const auto& right) { return left.first > right.first; });
    if (previous != m_screenshotsCache)
        m_detailsChanged = true;
}

ProfilerPanel::Presentation ProfilerPanel::ReadPresentation(const bool initial)
{
    std::lock_guard lock(m_mutex);
    Presentation data;
    data.initial = initial;
    data.charts = initial || m_chartsChanged;
    data.details = initial || m_detailsChanged;
    if (!data.charts && !data.details)
        return data;

    data.frames.assign(m_frames.begin(), m_frames.end());
    data.position = ResolveSelectedFramePositionLocked();
    data.selection = m_selection;
    data.following = m_followLatest;
    data.mode = m_viewMode;
    data.recording = m_recording;
    data.clearOnPlay = m_clearOnPlay;
    data.hasFrameRange = m_hasFrameRange;
    data.rangeStart = m_rangeStartFrame;
    data.rangeEnd = m_rangeEndFrame;
    m_chartsChanged = false;
    m_detailsChanged = false;
    return data;
}

void ProfilerPanel::RefreshFrameControls(UI::UIElement& toolbar, const Presentation& data)
{
    const bool hasFrame = !data.frames.empty();
    const auto last = hasFrame ? data.frames.back()->index : -1;
    const auto selected = data.SelectedIndex();
    const auto step = [&toolbar](const char* id, bool enabled)
    {
        auto* button = toolbar.FindByName(id);
        button->SetEnabled(enabled);
        button->FindByName("step")->SetOpacity(enabled ? 1.0f : 0.32f);
    };
    step("toolbar/prev-frame", hasFrame && data.position > 0);
    step("toolbar/next-frame", selected < last);
    auto& current = static_cast<UI::Button&>(*toolbar.FindByName("toolbar/current-frame"));
    current.SetEnabled(hasFrame);
    ApplyPanelControl(current, data.following && hasFrame);
    toolbar.FindByName("toolbar/clear")->SetEnabled(hasFrame);
    toolbar.FindByName("toolbar/save-capture")->SetEnabled(hasFrame);

    auto* frame = toolbar.FindByName("toolbar/frame");
    const auto text = hasFrame ? std::format("{} / {}", selected, last) : "- / -";
    const auto caption = frame->GetAuthoredLayout().size.x < 134 ? text : "Frame: " + text + (data.following ? " (latest)" : "");
    frame->SetText(caption);
    frame->SetAccessibilityLabel(caption);
    frame->SetTooltip("Frame: " + text);
}

void ProfilerPanel::RefreshStatusLabel(UI::UIElement& root, const bool initial)
{
    const auto stats = GetSessionStats();
    const bool connected = NLS::Base::TracyProfiler::IsConnected();
    std::string prefix;
    {
        std::lock_guard lock(m_mutex);
        if (!initial && !m_statusChanged && stats.acceptedEventCount == m_statusStats.acceptedEventCount && stats.droppedEventCount == m_statusStats.droppedEventCount && connected == m_statusTracyConnected)
            return;
        m_statusChanged = false;
        m_statusStats = stats;
        m_statusTracyConnected = connected;
        if (m_traceOpen)
            prefix = std::format("{}   {} frames", m_tracePath.filename().string(), m_exportedFrames);
    }
    RefreshStatus();
    auto* label = root.FindByName("status");
    const auto text = std::format("{}   Scopes {}   Dropped {}   Tracy {}", prefix.empty() ? m_statusLine : prefix, stats.acceptedEventCount, stats.droppedEventCount, connected ? "Connected" : "Disconnected");
    label->SetText(text);
    label->SetAccessibilityLabel(text);
    label->SetTooltip(m_detailLine + "\n" + text);
}

void ProfilerPanel::UpdateContent(UI::UIElement& root, float, float height)
{
    RefreshStatusLabel(root, false);
    const auto offset = [&root](const char* name)
    {
        const auto* view = root.FindByName(name);
        return view ? view->GetScrollOffset().y : 0.0f;
    };
    const auto chartOffset = offset("frame-chart");
    const auto pinnedOffset = offset("pinned-charts");
    const auto detailsOffset = offset("profiler");
    if (chartOffset != m_chartScroll || pinnedOffset != m_pinnedScroll)
        m_chartsChanged = true;
    if (detailsOffset != m_detailsScroll && m_viewMode == ViewMode::Timeline)
        m_detailsChanged = true;
    m_chartScroll = chartOffset;
    m_pinnedScroll = pinnedOffset;
    m_detailsScroll = detailsOffset;
    auto data = ReadPresentation(false);
    if (!data.charts && !data.details)
        return;

    UI::IdentityScopeGuard identity(GetContentIdentity());
    UI::UITreeReconciler reconciler;
    auto* charts = root.FindByName("profiler-charts");
    const auto layout = charts->GetAuthoredLayout();
    const float contentX = layout.offsetMin.x;
    const float contentW = layout.size.x;
    if (data.charts)
    {
        RefreshFrameControls(*root.FindByName("profiler-toolbar"), data);
        auto next = BuildCharts(data, contentX, contentW, height);
        if (m_modulesRevision != ProfilerModuleRegistry::Instance().GetRevision())
        {
            m_modulesRevision = ProfilerModuleRegistry::Instance().GetRevision();
            data.details = true;
            if (m_moduleMenu != ModuleMenu::Closed)
                MarkContentDirty();
        }
        if (next->GetAuthoredLayout().size.y != layout.size.y)
            data.details = true;
        reconciler.Reconcile(*charts, std::move(next), true);
    }
    if (data.details)
    {
        auto* search = static_cast<UI::TextField*>(root.FindByName("toolbar/search"));
        if (search->GetEditBuffer() != m_search)
            search->Synchronize(m_search, search->GetOptions());
        auto next = BuildDetails(data, contentX, contentW, height, charts->GetAuthoredLayout().size.y + 24.0f);
        reconciler.Reconcile(*root.FindByName("profiler-details"), std::move(next), true);
    }
}

void ProfilerPanel::BeginProfilerFrame()
{
    bool exportFrame = false;
    {
        std::lock_guard lock(m_mutex);
        if (!m_currentFrame.spans.empty() || !m_currentFrame.counters.empty() || !m_currentFrame.flows.empty() ||
            !m_currentGpuSpans.empty() || !m_currentResolvedGpuSpans.empty())
        {
            Frame completed;
            completed.index = m_nextFrameIndex++;
            completed.sample = std::move(m_currentFrame);
            completed.gpuSpans = std::move(m_currentGpuSpans);
            completed.resolvedGpuSpans = std::move(m_currentResolvedGpuSpans);
            if (!completed.sample.spans.empty() && !completed.resolvedGpuSpans.empty())
            {
                // Resolved spans are read back under a fence pipeline; under
                // threaded recording a batch can occasionally be read before
                // its resolve executed, yielding stale ticks. Drop spans whose
                // converted timestamps fall far outside this frame's CPU range.
                int64_t cpuStart = completed.sample.spans.front().startUs;
                int64_t cpuEnd = completed.sample.spans.front().endUs;
                for (const auto& span : completed.sample.spans)
                {
                    cpuStart = (std::min)(cpuStart, span.startUs);
                    cpuEnd = (std::max)(cpuEnd, span.endUs);
                }
                auto& resolved = completed.resolvedGpuSpans;
                resolved.erase(std::remove_if(resolved.begin(), resolved.end(),
                    [&](const NLS::Base::ProfilerSpanSample& span) {
                        return span.startUs < cpuStart - 1000000 || span.startUs > cpuEnd + 1000000;
                    }), resolved.end());
            }
            m_currentFrame = {};
            m_currentGpuSpans = {};
            m_currentResolvedGpuSpans = {};
            size_t managedCalls = 0;
            for (const auto& span : completed.sample.spans)
                managedCalls += span.sourceFunction == "Managed" ? 1u : 0u;
            if (managedCalls)
                completed.sample.counters.push_back({"Instrumented calls", "Managed", static_cast<double>(managedCalls)});
            completed.chart = ProfilerChartSample::Measure(completed.index, completed.sample, completed.resolvedGpuSpans, &completed.threadBusyUs);
            const bool rangeView = m_viewMode == ViewMode::Bottlenecks || m_viewMode == ViewMode::DynamicCounters;
            const bool inRange = !m_hasFrameRange || (completed.index >= m_rangeStartFrame && completed.index <= m_rangeEndFrame);
            const bool neighbors = m_viewMode == ViewMode::Timeline && m_timelineZoom < 1.0f;
            m_detailsChanged |= m_followLatest || m_frames.empty() || (rangeView && inRange);
            if (m_frames.size() >= kRetainedFrames)
            {
                const auto removed = m_frames.front()->index;
                m_frames.pop_front();
                // A pinned selection can lose its own frame or the adjacent lane visible when zoomed out.
                m_detailsChanged |= m_selectedFrameIndex <= removed || (neighbors && m_selectedFrameIndex == m_frames.front()->index);
                if (m_hasFrameRange && m_rangeStartFrame <= removed)
                {
                    m_detailsChanged |= rangeView;
                    if (m_rangeEndFrame < m_frames.front()->index)
                        ResetFrameRangeLocked();
                    else
                        m_rangeStartFrame = m_frames.front()->index;
                }
            }
            // UI and trace export can hold a sealed sample past ring eviction.
            m_frames.push_back(std::make_shared<const Frame>(std::move(completed)));
            m_chartsChanged = true;
            exportFrame = m_traceOpen;
            if (exportFrame)
                m_exportFrames.push_back(m_frames.back());
        }
    }
    if (exportFrame)
        UpdateTraceExport(8u);
}

bool ProfilerPanel::IsRecordingEnabled() const
{
    std::lock_guard lock(m_mutex);
    return m_recording;
}

void ProfilerPanel::SetRecordingEnabled(const bool enabled)
{
    std::lock_guard lock(m_mutex);
    if (m_recording == enabled)
        return;
    m_recording = enabled;
    MarkContentDirty();
    if (!enabled)
    {
        m_openScopes.clear();
        m_openGpuScopes.clear();
    }
}

bool ProfilerPanel::IsTraceExportOpen() const
{
    std::lock_guard lock(m_mutex);
    return m_traceOpen;
}

bool ProfilerPanel::BeginTraceExport(const std::filesystem::path& path)
{
    std::lock_guard lock(m_mutex);
    if (m_traceOpen) return false;
    m_trace.open(path, std::ios::trunc);
    if (!m_trace.is_open()) return false;
    m_tracePath = path;
    m_traceHasEvent = false;
    m_announcedThreadIds.clear();
    m_exportedFrames = 0u;
    m_exportFrames.clear();
    m_trace << R"({"traceEvents":[)";
    m_traceOpen = true;
    m_recording = true;
    MarkContentDirty();
    return true;
}

void ProfilerPanel::UpdateTraceExport(const uint32_t maxFrames)
{
    std::lock_guard lock(m_mutex);
    if (!m_traceOpen) return;
    for (uint32_t written = 0u; written < maxFrames && !m_exportFrames.empty(); ++written)
    {
        WriteExportFrame(m_trace, *m_exportFrames.front(), m_threadIds, m_announcedThreadIds, m_traceHasEvent);
        ++m_exportedFrames;
        m_statusChanged = true;
        m_exportFrames.pop_front();
    }
    m_trace.flush();
}

void ProfilerPanel::EndTraceExport()
{
    CloseTraceExport();
}

uint32_t ProfilerPanel::GetTraceExportedFrameCount() const
{
    std::lock_guard lock(m_mutex);
    return m_exportedFrames;
}

NLS::Base::ProfilerSessionStats ProfilerPanel::GetSessionStats() const
{
    return NLS::Base::Profiler::GetSessionStats();
}

void ProfilerPanel::ClearCapturedFrames()
{
    std::lock_guard lock(m_mutex);
    m_frames.clear();
    m_chartsChanged = m_detailsChanged = true;
    ResetFrameRangeLocked();
    m_hasTimeRange = false;
    m_selectedFrameIndex = -1;
    m_followLatest = true;
    m_selection = {};
}

bool ProfilerPanel::IsClearOnPlayEnabled() const
{
    std::lock_guard lock(m_mutex);
    return m_clearOnPlay;
}

void ProfilerPanel::SetClearOnPlayEnabled(const bool enabled)
{
    {
        std::lock_guard lock(m_mutex);
        if (m_clearOnPlay == enabled)
            return;
        m_clearOnPlay = enabled;
        MarkContentDirty();
    }
    SavePreferences();
}

uint32_t ProfilerPanel::GetRetainedFrameCount() const
{
    std::lock_guard lock(m_mutex);
    return static_cast<uint32_t>(m_frames.size());
}

int64_t ProfilerPanel::GetFirstRetainedFrameIndex() const
{
    std::lock_guard lock(m_mutex);
    return m_frames.empty() ? -1 : m_frames.front()->index;
}

int64_t ProfilerPanel::GetLastRetainedFrameIndex() const
{
    std::lock_guard lock(m_mutex);
    return m_frames.empty() ? -1 : m_frames.back()->index;
}

bool ProfilerPanel::IsFollowingLatestFrame() const
{
    std::lock_guard lock(m_mutex);
    return m_followLatest;
}

size_t ProfilerPanel::ResolveSelectedFramePositionLocked() const
{
    if (m_frames.empty())
        return 0u;
    if (m_followLatest)
        return m_frames.size() - 1u;
    if (m_selectedFrameIndex < m_frames.front()->index)
        return 0u;
    if (m_selectedFrameIndex >= m_frames.back()->index)
        return m_frames.size() - 1u;
    for (size_t position = 0u; position < m_frames.size(); ++position)
    {
        if (m_frames[position]->index == m_selectedFrameIndex)
            return position;
    }
    return 0u;
}

int64_t ProfilerPanel::GetSelectedFrameIndex() const
{
    std::lock_guard lock(m_mutex);
    if (m_frames.empty())
        return -1;
    return m_frames[ResolveSelectedFramePositionLocked()]->index;
}

void ProfilerPanel::SelectFrame(const int64_t frameIndex)
{
    std::lock_guard lock(m_mutex);
    m_chartsChanged = m_detailsChanged = true;
    if (m_frames.empty())
    {
        m_followLatest = true;
        m_selectedFrameIndex = -1;
        m_selection = {};
        return;
    }
    const int64_t first = m_frames.front()->index;
    const int64_t last = m_frames.back()->index;
    m_selectedFrameIndex = (std::max)(first, (std::min)(frameIndex, last));
    m_followLatest = m_selectedFrameIndex == last;
    m_selection = {};
}

void ProfilerPanel::SelectPreviousFrame()
{
    std::lock_guard lock(m_mutex);
    if (m_frames.empty())
        return;
    m_chartsChanged = m_detailsChanged = true;
    const size_t position = ResolveSelectedFramePositionLocked();
    if (position > 0u)
    {
        m_selectedFrameIndex = m_frames[position - 1u]->index;
        m_followLatest = false;
    }
    m_selection = {};
}

void ProfilerPanel::SelectNextFrame()
{
    std::lock_guard lock(m_mutex);
    if (m_frames.empty())
        return;
    m_chartsChanged = m_detailsChanged = true;
    const size_t position = ResolveSelectedFramePositionLocked();
    if (position + 1u < m_frames.size())
    {
        m_selectedFrameIndex = m_frames[position + 1u]->index;
        // Stepping onto the newest retained frame re-enters follow mode.
        m_followLatest = position + 2u >= m_frames.size();
    }
    else
    {
        m_followLatest = true;
    }
    m_selection = {};
}

void ProfilerPanel::SelectLatestFrame()
{
    std::lock_guard lock(m_mutex);
    m_chartsChanged = m_detailsChanged = true;
    m_followLatest = true;
    ResetFrameRangeLocked();
    m_selection = {};
}

ProfilerPanel::ViewMode ProfilerPanel::GetViewMode() const
{
    std::lock_guard lock(m_mutex);
    return m_viewMode;
}

void ProfilerPanel::SetViewMode(const ViewMode mode)
{
    {
        std::lock_guard lock(m_mutex);
        if (m_viewMode == mode)
            return;
        m_viewMode = mode;
        m_chartsChanged = m_detailsChanged = true;
    }
    SavePreferences();
}

void ProfilerPanel::ToggleModulePin(const std::string& moduleId)
{
    const auto found = std::find(m_pinnedModules.begin(), m_pinnedModules.end(), moduleId);
    if (found != m_pinnedModules.end())
        m_pinnedModules.erase(found);
    else if (m_pinnedModules.size() < kMaxPinnedModules && ProfilerModuleRegistry::Instance().Find(moduleId))
        m_pinnedModules.push_back(moduleId);
    else
        return;
    MarkContentDirty();
    SavePreferences();
}

void ProfilerPanel::BindPaneResize(UI::UIElement& divider, float& preference, const float value,
                                   const float minimum, const float maximum, const bool horizontal)
{
    auto* pane = &preference;
    divider.AddEventListener(UI::UIEventType::PointerDown, [this, pane, value, horizontal](UI::UIEvent& e)
                             {
        m_resizingPane = pane;
        m_resizeOrigin = (horizontal ? e.position.x : e.position.y) - value;
        e.requestPointerCapture = true; });
    divider.AddEventListener(UI::UIEventType::PointerMove, [this, pane, minimum, maximum, horizontal](UI::UIEvent& e)
                             {
        if (m_resizingPane == pane)
        {
            *pane = (std::clamp)((horizontal ? e.position.x : e.position.y) - m_resizeOrigin, minimum, maximum);
            MarkContentDirty();
        } });
    const auto finish = [this, pane](UI::UIEvent&)
    {
        if (m_resizingPane == pane)
        {
            m_resizingPane = nullptr;
            SavePreferences();
        }
    };
    divider.AddEventListener(UI::UIEventType::PointerUp, finish);
    divider.AddEventListener(UI::UIEventType::PointerCancel, finish);
}

void ProfilerPanel::SelectChartFrame(const int64_t frame, const bool extend)
{
    const auto anchor = GetSelectedFrameIndex();
    SelectFrame(frame);
    if (!extend)
    {
        ClearFrameRange();
        return;
    }
    if (!HasFrameRange())
    {
        SetFrameRange(anchor, frame);
        return;
    }
    const auto [start, end] = GetFrameRange();
    SetFrameRange((std::min)(start, frame), (std::max)(end, frame));
}

void ProfilerPanel::SetFrameRange(const int64_t startFrame, const int64_t endFrame)
{
    std::lock_guard lock(m_mutex);
    m_chartsChanged = m_detailsChanged = true;
    m_rangeStartFrame = (std::min)(startFrame, endFrame);
    m_rangeEndFrame = (std::max)(startFrame, endFrame);
    m_hasFrameRange = true;
}

void ProfilerPanel::ClearFrameRange()
{
    std::lock_guard lock(m_mutex);
    m_chartsChanged = m_detailsChanged = true;
    ResetFrameRangeLocked();
}

void ProfilerPanel::ResetFrameRangeLocked()
{
    m_hasFrameRange = false;
    m_rangeStartFrame = -1;
    m_rangeEndFrame = -1;
}

bool ProfilerPanel::HasFrameRange() const
{
    std::lock_guard lock(m_mutex);
    return m_hasFrameRange;
}

std::pair<int64_t, int64_t> ProfilerPanel::GetFrameRange() const
{
    std::lock_guard lock(m_mutex);
    return {m_rangeStartFrame, m_rangeEndFrame};
}

void ProfilerPanel::ToggleHierarchyCollapsed(const std::string& threadName, const std::string& path)
{
    {
        std::lock_guard lock(m_mutex);
        m_detailsChanged = true;
        const std::string key = threadName + '\x1f' + path;
        if (m_collapsedPaths.contains(key))
            m_collapsedPaths.erase(key);
        else
            m_collapsedPaths.insert(key);
    }
    SavePreferences();
}

bool ProfilerPanel::IsHierarchyCollapsed(const std::string& threadName, const std::string& path) const
{
    std::lock_guard lock(m_mutex);
    return m_collapsedPaths.contains(threadName + '\x1f' + path);
}

void ProfilerPanel::ActivateModule(const std::string& moduleId)
{
    if (ProfilerModuleRegistry::Instance().Find(moduleId) == nullptr)
        return;
    {
        std::lock_guard lock(m_mutex);
        m_chartsChanged = m_detailsChanged = true;
        static const std::map<std::string, ViewMode> modes{
            {"cpu", ViewMode::Timeline}, {"gpu", ViewMode::GpuUsage}, {"bottlenecks", ViewMode::Bottlenecks}, {"fileio", ViewMode::FileIo}};
        if (m_activeModuleId != moduleId)
            m_dynamicSeriesName.clear();
        m_activeModuleId = moduleId;
        const auto known = modes.find(moduleId);
        m_viewMode = known == modes.end() ? ViewMode::DynamicCounters : known->second;
    }
    SavePreferences();
}

std::string ProfilerPanel::GetActiveModuleId() const
{
    std::lock_guard lock(m_mutex);
    switch (m_viewMode)
    {
        case ViewMode::GpuUsage:
            return "gpu";
        case ViewMode::Bottlenecks:
            return "bottlenecks";
        case ViewMode::FileIo:
            return "fileio";
        case ViewMode::DynamicCounters:
            return m_activeModuleId;
        case ViewMode::Screenshots:
        case ViewMode::MemorySnapshot:
            return {};
        default:
            return "cpu";
    }
}

bool ProfilerPanel::HasTimeRangeSelection() const
{
    std::lock_guard lock(m_mutex);
    return m_hasTimeRange;
}

void ProfilerPanel::ClearTimeRangeSelection()
{
    std::lock_guard lock(m_mutex);
    m_detailsChanged = true;
    m_hasTimeRange = false;
    m_rectSelecting = false;
}

void ProfilerPanel::SetSearchText(std::string search)
{
    if (m_search != search)
    {
        m_detailsChanged = true;
        m_search = std::move(search);
        m_searchMatchOrdinal = -1;
    }
}

bool ProfilerPanel::FindNextSearchMatch()
{
    std::lock_guard lock(m_mutex);
    if (m_search.empty() || m_frames.empty())
        return false;
    const Frame& frame = *m_frames[ResolveSelectedFramePositionLocked()];
    std::vector<size_t> matches;
    for (size_t index = 0u; index < frame.sample.spans.size(); ++index)
    {
        if (NLS::Base::ProfilerNameMatchesSearch(frame.sample.spans[index].name, m_search))
            matches.push_back(index);
    }
    if (matches.empty())
        return false;
    std::stable_sort(matches.begin(), matches.end(), [&frame](size_t left, size_t right) {
        return frame.sample.spans[left].startUs < frame.sample.spans[right].startUs;
    });
    m_detailsChanged = true;
    m_searchMatchOrdinal = (m_searchMatchOrdinal + 1) % static_cast<int>(matches.size());
    const size_t spanIndex = matches[static_cast<size_t>(m_searchMatchOrdinal)];
    const auto& span = frame.sample.spans[spanIndex];
    m_selection = {frame.index, static_cast<int64_t>(spanIndex), span.name, span.threadName, {}};
    return true;
}

std::array<int, 6> ProfilerPanel::GetHierarchyColumnOrder() const
{
    return m_hierarchyColumnOrder;
}

void ProfilerPanel::SetHierarchyColumnOrder(const std::array<int, 6>& order)
{
    std::array<bool, 6> seen{};
    for (const int column : order)
    {
        if (column < 0 || column >= 6 || seen[static_cast<size_t>(column)])
            return;
        seen[static_cast<size_t>(column)] = true;
    }
    m_detailsChanged = true;
    m_hierarchyColumnOrder = order;
    SavePreferences();
}

void ProfilerPanel::RequestScreenshot()
{
    std::lock_guard lock(m_mutex);
    m_screenshotRequested = true;
}

bool ProfilerPanel::TakeScreenshotRequest()
{
    std::lock_guard lock(m_mutex);
    const bool requested = m_screenshotRequested;
    m_screenshotRequested = false;
    return requested;
}

void ProfilerPanel::CaptureMemorySnapshot()
{
    auto snapshot = NLS::Base::AllocationTracker::CaptureSnapshot();
    auto objects = NLS::Base::AllocationTracker::CaptureTrackedObjects();
    std::lock_guard lock(m_mutex);
    m_memorySnapshots.push_back(std::move(snapshot));
    if (m_memorySnapshots.size() > 2u)
        m_memorySnapshots.erase(m_memorySnapshots.begin());
    m_memoryObjectCaptures.emplace_back();
    m_memoryObjectCaptures.back().assign(objects.begin(), objects.end());
    if (m_memoryObjectCaptures.size() > 2u)
        m_memoryObjectCaptures.erase(m_memoryObjectCaptures.begin());
    m_detailsChanged = true;
}

size_t ProfilerPanel::GetTrackedObjectCaptureCount() const
{
    std::lock_guard lock(m_mutex);
    return m_memoryObjectCaptures.size();
}

NLS::Base::TrackedObjectDiff ProfilerPanel::GetTrackedObjectDiff() const
{
    std::lock_guard lock(m_mutex);
    if (m_memoryObjectCaptures.empty())
        return {};
    const auto asSpan = [](const NLS::Vector<NLS::Base::TrackedObjectRecord, NLS::Base::AllocationCategory::Profiler>& records) {
        return std::span<const NLS::Base::TrackedObjectRecord>(records.data(), records.size());
    };
    if (m_memoryObjectCaptures.size() == 1u)
        return NLS::Base::AllocationTracker::DiffTrackedObjects(
            std::span<const NLS::Base::TrackedObjectRecord>{}, asSpan(m_memoryObjectCaptures.front()));
    return NLS::Base::AllocationTracker::DiffTrackedObjects(
        asSpan(m_memoryObjectCaptures.front()), asSpan(m_memoryObjectCaptures.back()));
}

std::vector<NLS::Base::TrackedObjectRecord> ProfilerPanel::GetLatestTrackedObjects() const
{
    std::lock_guard lock(m_mutex);
    if (m_memoryObjectCaptures.empty())
        return {};
    const auto& latest = m_memoryObjectCaptures.back();
    return {latest.begin(), latest.end()};
}

void ProfilerPanel::SelectTrackedObject(void* pointer)
{
    std::lock_guard lock(m_mutex);
    m_detailsChanged = true;
    m_selectedTrackedObject = pointer;
}

void* ProfilerPanel::GetSelectedTrackedObject() const
{
    std::lock_guard lock(m_mutex);
    return m_selectedTrackedObject;
}

std::vector<NLS::Base::TrackedObjectRecord> ProfilerPanel::GetSelectedObjectReferences(
    const bool outgoing) const
{
    std::lock_guard lock(m_mutex);
    std::vector<NLS::Base::TrackedObjectRecord> result;
    if (m_memoryObjectCaptures.empty() || m_selectedTrackedObject == nullptr)
        return result;
    const auto& latest = m_memoryObjectCaptures.back();
    if (outgoing)
    {
        const NLS::Base::TrackedObjectRecord* selected = nullptr;
        for (const auto& record : latest)
        {
            if (record.pointer == m_selectedTrackedObject)
            {
                selected = &record;
                break;
            }
        }
        if (selected == nullptr)
            return result;
        for (const void* reference : selected->references)
        {
            for (const auto& record : latest)
            {
                if (record.pointer == reference)
                {
                    result.push_back(record);
                    break;
                }
            }
        }
        return result;
    }
    for (const auto& record : latest)
    {
        if (std::find(record.references.begin(), record.references.end(),
                m_selectedTrackedObject) != record.references.end())
            result.push_back(record);
    }
    return result;
}

size_t ProfilerPanel::GetMemorySnapshotCount() const
{
    std::lock_guard lock(m_mutex);
    return m_memorySnapshots.size();
}

NLS::Base::AllocationSnapshotDiff ProfilerPanel::GetMemorySnapshotDiff() const
{
    std::lock_guard lock(m_mutex);
    if (m_memorySnapshots.empty())
        return {};
    if (m_memorySnapshots.size() == 1u)
        return NLS::Base::AllocationTracker::DiffSnapshots({}, m_memorySnapshots.front());
    return NLS::Base::AllocationTracker::DiffSnapshots(m_memorySnapshots.front(), m_memorySnapshots.back());
}

bool ProfilerPanel::IsDeepProfileEnabled() const
{
    return NLS::Base::Profiler::IsDeepProfileEnabled();
}

void ProfilerPanel::SetDeepProfileEnabled(const bool enabled)
{
    NLS::Base::Profiler::SetDeepProfileEnabled(enabled);
}

void ProfilerPanel::NotifyScreenshotCaptureResult(const bool captured, const std::string& detail)
{
    m_messageLine = captured ? "Saved screenshot: " + detail : "Screenshot failed: " + detail;
    m_capturesCache.clear();
    m_capturesScannedAt = {};
    m_screenshotsCache.clear();
    m_screenshotsScannedAt = {};
    MarkContentDirty();
}

void ProfilerPanel::SetCaptureDirectory(std::filesystem::path directory)
{
    m_captureDirectory = std::move(directory);
    m_capturesCache.clear();
    m_capturesScannedAt = {};
    m_screenshotsCache.clear();
    m_screenshotsScannedAt = {};
    MarkContentDirty();
}

void ProfilerPanel::RestorePreferences()
{
    auto& prefs = EditorPrefs::Instance();
    ProfilerModuleRegistry::Instance().Load();
    m_chartHeight = static_cast<float>(prefs.GetFloat("ProfilerPanel.ChartHeight", 108.0));
    const auto fps = prefs.GetInt("ProfilerPanel.TargetFPS", 60);
    m_targetFps = std::find(kTargetRates.begin(), kTargetRates.end(), fps) == kTargetRates.end() ? 60 : fps;
    m_pinnedHeight = static_cast<float>(prefs.GetFloat("ProfilerPanel.PinnedHeight", 0.0));
    m_captureWidth = static_cast<float>(prefs.GetFloat("ProfilerPanel.CaptureWidth", 270.0));
    m_pinnedModules.clear();
    std::istringstream pinned(prefs.GetString("ProfilerPanel.PinnedModules", ""));
    for (std::string id; m_pinnedModules.size() < kMaxPinnedModules && std::getline(pinned, id);)
    {
        if (ProfilerModuleRegistry::Instance().Find(id) && std::find(m_pinnedModules.begin(), m_pinnedModules.end(), id) == m_pinnedModules.end())
            m_pinnedModules.push_back(id);
    }
    const int mode = prefs.GetInt("ProfilerPanel.ViewMode", static_cast<int>(ViewMode::Timeline));
    if (mode >= static_cast<int>(ViewMode::Timeline) && mode <= static_cast<int>(ViewMode::MemorySnapshot))
        m_viewMode = static_cast<ViewMode>(mode);
    m_activeModuleId = prefs.GetString("ProfilerPanel.ActiveModule", "");
    if (m_viewMode == ViewMode::DynamicCounters && !ProfilerModuleRegistry::Instance().Find(m_activeModuleId))
        m_viewMode = ViewMode::Timeline;
    m_clearOnPlay = prefs.GetBool("ProfilerPanel.ClearOnPlay", false);
    const int sort = prefs.GetInt("ProfilerPanel.HierarchySort", static_cast<int>(NLS::Base::ProfilerHierarchySort::Total));
    if (sort >= 0 && sort <= 3)
        m_hierarchySort = static_cast<NLS::Base::ProfilerHierarchySort>(sort);
    m_hierarchyAscending = prefs.GetBool("ProfilerPanel.HierarchyAscending", false);
    m_capturesOpen = prefs.GetBool("ProfilerPanel.CapturesOpen", false);
    m_highlightsVisible = prefs.GetBool("ProfilerPanel.Highlights", true);
    {
        m_collapsedPaths.clear();
        const std::string collapsed = prefs.GetString("ProfilerPanel.HierarchyCollapsed", "");
        size_t begin = 0u;
        while (begin < collapsed.size())
        {
            const size_t end = collapsed.find('\n', begin);
            const std::string key = collapsed.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
            if (!key.empty())
                m_collapsedPaths.insert(key);
            if (end == std::string::npos)
                break;
            begin = end + 1u;
        }
    }
    {
        const std::string columns = prefs.GetString("ProfilerPanel.HierarchyColumns", "");
        size_t begin = 0u;
        size_t column = 0u;
        while (begin < columns.size() && column < m_hierarchyColumnWidths.size())
        {
            const size_t end = columns.find(',', begin);
            try
            {
                const float value = std::stof(columns.substr(begin, end == std::string::npos ? std::string::npos : end - begin));
                if (value > 0.02f)
                    m_hierarchyColumnWidths[column] = value;
            }
            catch (...)
            {
            }
            ++column;
            if (end == std::string::npos)
                break;
            begin = end + 1u;
        }
    }
    {
        const std::string orderText = prefs.GetString("ProfilerPanel.HierarchyColumnOrder", "");
        std::array<int, 6> parsed{};
        size_t begin = 0u;
        size_t column = 0u;
        bool valid = !orderText.empty();
        while (valid && begin < orderText.size() && column < 6u)
        {
            const size_t end = orderText.find(',', begin);
            try
            {
                parsed[column] = std::stoi(orderText.substr(begin, end == std::string::npos ? std::string::npos : end - begin));
            }
            catch (...)
            {
                valid = false;
                break;
            }
            ++column;
            if (end == std::string::npos)
                break;
            begin = end + 1u;
        }
        if (valid && column == 6u)
        {
            std::array<bool, 6> seen{};
            bool permutation = true;
            for (const int entry : parsed)
            {
                if (entry < 0 || entry >= 6 || seen[static_cast<size_t>(entry)])
                    permutation = false;
                else
                    seen[static_cast<size_t>(entry)] = true;
            }
            if (permutation)
                m_hierarchyColumnOrder = parsed;
        }
    }
    MarkContentDirty();
    m_preferencesEnabled = true;
    RefreshStatus();
}

void ProfilerPanel::SavePreferences() const
{
    if (!m_preferencesEnabled)
        return;
    auto& prefs = EditorPrefs::Instance();
    prefs.SetInt("ProfilerPanel.ViewMode", static_cast<int>(m_viewMode));
    prefs.SetString("ProfilerPanel.ActiveModule", m_activeModuleId);
    prefs.SetFloat("ProfilerPanel.ChartHeight", m_chartHeight);
    prefs.SetInt("ProfilerPanel.TargetFPS", m_targetFps);
    prefs.SetFloat("ProfilerPanel.PinnedHeight", m_pinnedHeight);
    prefs.SetFloat("ProfilerPanel.CaptureWidth", m_captureWidth);
    std::string pinned;
    for (const auto& id : m_pinnedModules)
        pinned += id + '\n';
    prefs.SetString("ProfilerPanel.PinnedModules", pinned);
    prefs.SetBool("ProfilerPanel.ClearOnPlay", m_clearOnPlay);
    prefs.SetInt("ProfilerPanel.HierarchySort", static_cast<int>(m_hierarchySort));
    prefs.SetBool("ProfilerPanel.HierarchyAscending", m_hierarchyAscending);
    prefs.SetBool("ProfilerPanel.CapturesOpen", m_capturesOpen);
    prefs.SetBool("ProfilerPanel.Highlights", m_highlightsVisible);
    {
        std::string collapsed;
        for (const auto& key : m_collapsedPaths)
        {
            if (!collapsed.empty())
                collapsed += '\n';
            collapsed += key;
        }
        prefs.SetString("ProfilerPanel.HierarchyCollapsed", collapsed);
    }
    {
        std::string columns;
        for (const float width : m_hierarchyColumnWidths)
        {
            if (!columns.empty())
                columns += ',';
            char buffer[32];
            std::snprintf(buffer, sizeof(buffer), "%g", static_cast<double>(width));
            columns += buffer;
        }
        prefs.SetString("ProfilerPanel.HierarchyColumns", columns);
    }
    {
        std::string orderText;
        for (const int column : m_hierarchyColumnOrder)
        {
            if (!orderText.empty())
                orderText += ',';
            orderText += std::to_string(column);
        }
        prefs.SetString("ProfilerPanel.HierarchyColumnOrder", orderText);
    }
}

bool ProfilerPanel::LoadCaptureFile(const std::filesystem::path& path)
{
    m_detailsChanged = true;
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open())
    {
        m_messageLine = "Failed to load capture: cannot open " + path.filename().string();
        return false;
    }
    const std::string content{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    auto parsed = NLS::Base::ParseChromeTraceCapture(content);
    if (!parsed.ok)
    {
        m_messageLine = "Failed to load capture: " + parsed.error;
        return false;
    }

    const uint32_t loadedFrames = static_cast<uint32_t>(parsed.frames.size());
    {
        std::lock_guard lock(m_mutex);
        m_frames.clear();
        m_chartsChanged = m_detailsChanged = true;
        ResetFrameRangeLocked();
        m_hasTimeRange = false;
        for (auto& sample : parsed.frames)
        {
            Frame frame;
            frame.index = m_nextFrameIndex++;
            frame.sample = std::move(sample);
            frame.chart = ProfilerChartSample::Measure(frame.index, frame.sample, {}, &frame.threadBusyUs);
            m_frames.push_back(std::make_shared<const Frame>(std::move(frame)));
            while (m_frames.size() > kRetainedFrames)
                m_frames.pop_front();
        }
        for (const auto& frame : m_frames)
        {
            for (const auto& span : frame->sample.spans)
                m_threadIds.try_emplace(span.threadName, static_cast<uint32_t>(m_threadIds.size() + 1u));
        }
        m_selectedFrameIndex = -1;
        m_followLatest = true;
        m_selection = {};
    }
    m_messageLine = "Loaded capture: " + path.filename().string() +
        " (" + std::to_string(loadedFrames) + " frames)";
    return true;
}

void ProfilerPanel::RefreshCapturesCache()
{
    const auto now = std::chrono::steady_clock::now();
    if (m_capturesScannedAt != std::chrono::steady_clock::time_point{} &&
        now - m_capturesScannedAt < kDirectoryScanInterval)
        return;
    m_capturesScannedAt = now;
    auto previous = std::exchange(m_capturesCache, {});
    if (!m_captureDirectory.empty())
    {
        std::error_code error;
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> entries;
        for (const auto& entry : std::filesystem::directory_iterator(m_captureDirectory, error))
        {
            if (error || !entry.is_regular_file(error) || entry.path().extension() != ".json")
                continue;
            entries.emplace_back(entry.last_write_time(error), entry.path());
        }
        std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
            return left.first > right.first;
        });
        for (auto& [time, path] : entries)
        {
            m_capturesCache.push_back(std::move(path));
        }
    }
    if (previous != m_capturesCache)
        MarkContentDirty();
}

bool ProfilerPanel::ExportRetainedFrames(const std::filesystem::path& path)
{
    FrameHistory snapshot;
    {
        std::lock_guard lock(m_mutex);
        snapshot = m_frames;
    }
    std::ofstream stream(path, std::ios::trunc);
    if (!stream.is_open())
        return false;
    std::map<std::string, uint32_t> threadIds;
    std::set<uint32_t> announcedThreadIds;
    bool hasEvent = false;
    stream << R"({"traceEvents":[)";
    for (const auto& frame : snapshot)
        WriteExportFrame(stream, *frame, threadIds, announcedThreadIds, hasEvent);
    stream << "],\"displayTimeUnit\":\"ms\"}";
    const bool written = stream.good();
    stream.close();
    return written;
}

void ProfilerPanel::CloseTraceExport()
{
    std::lock_guard lock(m_mutex);
    if (m_trace.is_open())
    {
        m_trace << "],\"displayTimeUnit\":\"ms\"}";
        m_trace.close();
    }
    m_traceOpen = false;
    m_statusChanged = true;
    m_exportFrames.clear();
}

void ProfilerPanel::PollSaveDialog()
{
    if (!m_saveDialog || !m_saveDialog->Ready(0))
        return;
    auto path = std::filesystem::path(m_saveDialog->Result());
    m_saveDialog.reset();
    if (path.empty())
        return;
    if (path.extension() != ".json")
        path += ".json";
    const bool saved = ExportRetainedFrames(path);
    if (saved && path.has_parent_path())
        SetCaptureDirectory(path.parent_path());
    m_detailsChanged = true;
    m_messageLine = saved
        ? "Saved profiler capture: " + path.filename().string()
        : "Failed to save profiler capture: " + path.filename().string();
}

void ProfilerPanel::PollLoadDialog()
{
    if (!m_loadDialog || !m_loadDialog->Ready(0))
        return;
    const auto results = m_loadDialog->Result();
    m_loadDialog.reset();
    if (!results.empty())
        (void)LoadCaptureFile(std::filesystem::path(results.front()));
}

void ProfilerPanel::WriteExportFrame(std::ofstream& stream, const Frame& frame,
    std::map<std::string, uint32_t>& threadIds, std::set<uint32_t>& announcedThreadIds, bool& hasEvent)
{
    const auto writeEvent = [&stream, &hasEvent](const std::string& json) {
        if (hasEvent) stream << ",\n";
        hasEvent = true;
        stream << json;
    };

    int64_t frameStart = 0;
    if (!frame.sample.spans.empty())
    {
        frameStart = frame.sample.spans.front().startUs;
        for (const auto& span : frame.sample.spans)
            frameStart = (std::min)(frameStart, span.startUs);
    }
    writeEvent("{\"name\":\"ProfilerFrame\",\"cat\":\"frame\",\"ph\":\"M\",\"ts\":" +
        std::to_string(frameStart) + ",\"pid\":1,\"tid\":0,\"args\":{\"index\":" +
        std::to_string(frame.index) + "}}");

    for (const auto& span : frame.sample.spans)
    {
        const auto inserted = threadIds.try_emplace(span.threadName,
            static_cast<uint32_t>(threadIds.size() + 1u));
        const uint32_t thread = inserted.first->second;
        if (announcedThreadIds.insert(thread).second)
        {
            writeEvent("{\"name\":\"thread_name\",\"cat\":\"__metadata\",\"ph\":\"M\",\"ts\":0,\"pid\":1,\"tid\":" +
                std::to_string(thread) + ",\"args\":{\"name\":\"" + EscapeJson(span.threadName) + "\"}}");
        }
        writeEvent("{\"name\":\"" + EscapeJson(span.name) +
            "\",\"cat\":\"scope\",\"ph\":\"X\",\"ts\":" + std::to_string(span.startUs) +
            ",\"dur\":" + std::to_string(span.DurationUs()) +
            ",\"pid\":1,\"tid\":" + std::to_string(thread) + "}");
    }
    for (const auto& span : frame.resolvedGpuSpans)
    {
        const auto inserted = threadIds.try_emplace(span.threadName,
            static_cast<uint32_t>(threadIds.size() + 1u));
        const uint32_t thread = inserted.first->second;
        if (announcedThreadIds.insert(thread).second)
        {
            writeEvent("{\"name\":\"thread_name\",\"cat\":\"__metadata\",\"ph\":\"M\",\"ts\":0,\"pid\":1,\"tid\":" +
                std::to_string(thread) + ",\"args\":{\"name\":\"" + EscapeJson(span.threadName) + "\"}}");
        }
        writeEvent("{\"name\":\"" + EscapeJson(span.name) +
            "\",\"cat\":\"gpu-resolved\",\"ph\":\"X\",\"ts\":" + std::to_string(span.startUs) +
            ",\"dur\":" + std::to_string(span.DurationUs()) +
            ",\"pid\":1,\"tid\":" + std::to_string(thread) + "}");
    }
}

void ProfilerPanel::BeginScope(const NLS::Base::ProfilerScopeEvent& event)
{
    std::lock_guard lock(m_mutex);
    if (!m_recording) return;
    auto& stack = m_openScopes[event.threadName];
    const int64_t startUs = event.timestampUs != 0 ? event.timestampUs : NowMicroseconds();
    stack.push_back({event.name, event.sourceFunction, event.threadRole, event.depth, startUs, event.callStack});
    m_threadIds.try_emplace(event.threadName, static_cast<uint32_t>(m_threadIds.size() + 1u));
}

void ProfilerPanel::EndScope(const NLS::Base::ProfilerScopeEvent& event)
{
    std::lock_guard lock(m_mutex);
    if (!m_recording) return;
    auto found = m_openScopes.find(event.threadName);
    if (found == m_openScopes.end() || found->second.empty()) return;
    OpenSpan open = std::move(found->second.back());
    found->second.pop_back();
    if (m_currentFrame.spans.size() >= kRetainedSpans) return;
    const auto role = open.threadRole != NLS::Base::ProfilerThreadRole::Unknown
        ? open.threadRole
        : event.threadRole;
    m_currentFrame.spans.push_back({std::move(open.name), std::move(open.sourceFunction), event.threadName, role, open.depth, open.startUs, NowMicroseconds(), std::move(open.callStack)});
}

void ProfilerPanel::BeginGpuScope(const NLS::Base::ProfilerGpuScopeEvent& event)
{
    std::lock_guard lock(m_mutex);
    if (!m_recording) return;
    auto& stack = m_openGpuScopes[event.threadName];
    const int64_t startUs = event.timestampUs != 0 ? event.timestampUs : NowMicroseconds();
    stack.push_back({event.name, event.sourceFunction, event.threadRole, event.depth, startUs});
}

void ProfilerPanel::EndGpuScope(const NLS::Base::ProfilerGpuScopeEvent& event)
{
    std::lock_guard lock(m_mutex);
    if (!m_recording) return;
    auto found = m_openGpuScopes.find(event.threadName);
    if (found == m_openGpuScopes.end() || found->second.empty()) return;
    OpenSpan open = std::move(found->second.back());
    found->second.pop_back();
    if (m_currentGpuSpans.size() >= kRetainedSpans) return;
    const auto role = open.threadRole != NLS::Base::ProfilerThreadRole::Unknown
        ? open.threadRole
        : event.threadRole;
    m_currentGpuSpans.push_back({std::move(open.name), std::move(open.sourceFunction), event.threadName, role, open.depth, open.startUs, NowMicroseconds()});
}

size_t ProfilerPanel::GetSelectedFrameGpuSpanCount() const
{
    std::lock_guard lock(m_mutex);
    if (m_frames.empty())
        return 0u;
    return m_frames[ResolveSelectedFramePositionLocked()]->gpuSpans.size();
}

void ProfilerPanel::OnResolvedGpuSpan(const NLS::Base::ProfilerResolvedGpuSpan& span)
{
    std::lock_guard lock(m_mutex);
    if (!m_recording) return;
    if (m_currentResolvedGpuSpans.size() >= kRetainedSpans) return;
    m_currentResolvedGpuSpans.push_back({span.name, "gpu-resolved", span.threadName,
        NLS::Base::ProfilerThreadRole::Render, span.depth, span.startUs,
        span.endUs > span.startUs ? span.endUs : span.startUs});
}

size_t ProfilerPanel::GetSelectedFrameResolvedGpuSpanCount() const
{
    std::lock_guard lock(m_mutex);
    if (m_frames.empty())
        return 0u;
    return m_frames[ResolveSelectedFramePositionLocked()]->resolvedGpuSpans.size();
}

void ProfilerPanel::SelectGpuEvent(const size_t displayIndex)
{
    std::lock_guard lock(m_mutex);
    if (m_frames.empty())
        return;
    const auto& frame = *m_frames[ResolveSelectedFramePositionLocked()];
    const auto& spans = !frame.resolvedGpuSpans.empty() ? frame.resolvedGpuSpans : frame.gpuSpans;
    const auto order = SortedGpuEventOrder(spans);
    if (displayIndex >= order.size())
        return;
    const auto& span = spans[order[displayIndex]];
    m_detailsChanged = true;
    m_selection = {frame.index, -1, span.name, span.threadName,
        "gpu-event:" + std::to_string(displayIndex)};
}

void ProfilerPanel::OnFlowEvent(const NLS::Base::ProfilerFlowSample& flow)
{
    std::lock_guard lock(m_mutex);
    if (!m_recording) return;
    if (m_currentFrame.flows.size() >= 1024u) return;
    m_currentFrame.flows.push_back(flow);
}

size_t ProfilerPanel::GetSelectedFrameFlowCount() const
{
    std::lock_guard lock(m_mutex);
    if (m_frames.empty())
        return 0u;
    return m_frames[ResolveSelectedFramePositionLocked()]->sample.flows.size();
}

void ProfilerPanel::OnCounters(const std::vector<NLS::Base::ProfilerCounterSample>& counters)
{
    std::lock_guard lock(m_mutex);
    if (!m_recording) return;
    for (const auto& sample : counters)
    {
        const auto existing = std::find_if(m_currentFrame.counters.begin(), m_currentFrame.counters.end(),
            [&sample](const NLS::Base::ProfilerCounterSample& candidate) {
                return candidate.name == sample.name && candidate.category == sample.category;
            });
        if (existing != m_currentFrame.counters.end())
            existing->value = sample.value;
        else
            m_currentFrame.counters.push_back(sample);
    }
}

std::vector<NLS::Base::ProfilerCounterSample> ProfilerPanel::GetSelectedFrameCounters() const
{
    std::lock_guard lock(m_mutex);
    if (m_frames.empty())
        return {};
    return m_frames[ResolveSelectedFramePositionLocked()]->sample.counters;
}

NLS::Base::ProfilerDestinationState ProfilerPanel::GetState() const
{
    NLS::Base::ProfilerDestinationState state;
    state.id = NLS::Base::ProfilerDestinationId::Timeline;
    {
        std::lock_guard lock(m_mutex);
        state.enabled = m_recording;
    }
    state.availability = state.enabled ? NLS::Base::ProfilerAvailability::Available :
        NLS::Base::ProfilerAvailability::Disabled;
    state.capabilities = NLS::Base::ProfilerCapability_CPUScopes | NLS::Base::ProfilerCapability_GPUScopes |
        NLS::Base::ProfilerCapability_EditorTimeline | NLS::Base::ProfilerCapability_Counters |
        NLS::Base::ProfilerCapability_CallStacks;
    return state;
}

std::unique_ptr<UI::UIElement> ProfilerPanel::BuildContent(const float width, const float height)
{
    UI::IdentityScopeGuard identity(GetContentIdentity());
    m_chartScroll = m_pinnedScroll = m_detailsScroll = 0;
    const auto data = ReadPresentation(true);
    const bool recording = data.recording;
    const bool clearOnPlay = data.clearOnPlay;
    const float captureLimit = (std::max)(160.0f, width - 565.0f);
    const float captureWidth = (std::clamp)(m_captureWidth, 160.0f, captureLimit);
    const float contentX = m_capturesOpen ? captureWidth + 5.0f : 0.0f;
    const float contentW = (std::max)(200.0f, width - contentX);

    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "profiler-shell");
    PlaceBlock(*root, 0, 0, width, height);
    ApplyPanelSurface(*root);
    root->AddClass("analysis-window");

    auto& toolbar = AddPanelToolbar(*root, "profiler-toolbar", 0, 0, width, 23);
    auto& modulesButton = AddShellButton(toolbar, "toolbar/modules", "Profiler Modules", 4, 136, [this]
                                         { m_moduleMenu = m_moduleMenu == ModuleMenu::Closed ? ModuleMenu::Modules : ModuleMenu::Closed;
        MarkContentDirty(); },
                                         m_moduleMenu != ModuleMenu::Closed);
    modulesButton.SetTooltip("Profiler Modules");
    modulesButton.SetExpanded(m_moduleMenu != ModuleMenu::Closed);
    modulesButton.SetFocusable(true);
    auto arrow = std::make_unique<UI::DisclosureArrow>("modules/arrow", UI::DisclosureArrowDirection::Down);
    PlaceBlock(*arrow, 119, 4, 12, 12);
    modulesButton.AddChild(std::move(arrow));
    float tx = 142.0f;
    AddShellButton(toolbar, "toolbar/captures", "Captures", tx, 78, [this] {
        m_capturesOpen = !m_capturesOpen;
        MarkContentDirty();
        SavePreferences();
    }, m_capturesOpen).SetTooltip("Show/Hide Captures List");
    tx += 82.0f;
    auto& recordButton = AddShellButton(toolbar, "toolbar/record", recording ? "Stop" : "Record", tx, 80, [this]
                                        { SetRecordingEnabled(!IsRecordingEnabled()); },
                                        recording);
    recordButton.SetTooltip(recording ? "Stop recording profiler scopes" : "Start recording profiler scopes");
    recordButton.AddClass("analysis-record");
    auto recordIcon = std::make_unique<UI::Shape>("record-indicator");
    recordIcon->SetInteractive(false);
    recordIcon->AddShapeCircle({5, 5}, 4.5f, {0.94f, 0.26f, 0.23f, recording ? 1.0f : 0.78f});
    PlaceBlock(*recordIcon, 8, 4, 10, 10);
    recordButton.AddChild(std::move(recordIcon));
    tx += 84.0f;
    AddStepButton(toolbar, "toolbar/prev-frame", "Previous frame", tx, false, true, [this]
                  { SelectPreviousFrame(); });
    tx += 26;
    AddStepButton(toolbar, "toolbar/next-frame", "Next frame", tx, true, true, [this]
                  { SelectNextFrame(); });
    tx += 26;
    AddShellButton(toolbar, "toolbar/current-frame", "Current", tx, 68, [this]
                   { SelectLatestFrame(); })
        .SetTooltip("Current frame (follow latest)");
    tx += 72.0f;
    const float frameWidth = (std::clamp)(width - 832.0f, 76.0f, 156.0f);
    AddShellLabel(toolbar, "toolbar/frame", {}, tx, frameWidth);
    tx += frameWidth + 4;
    AddShellButton(toolbar, "toolbar/clear", "Clear", tx, 54, [this]
                   { ClearCapturedFrames(); })
        .SetTooltip("Clear the captured data");
    tx += 58.0f;
    const float fileButtonWidth = width < 1024 ? 46.0f : 64.0f;
    const float playButtonWidth = width < 1024 ? 92.0f : 112.0f;
    const float saveX = width - 4 - fileButtonWidth;
    const float loadX = saveX - 4 - fileButtonWidth;
    const float clearOnPlayX = loadX - 4 - playButtonWidth;
    {
        auto search = std::make_unique<UI::TextField>("toolbar/search");
        UI::TextFieldOptions searchOptions;
        searchOptions.placeholder = "Search samples";
        searchOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
        searchOptions.filter.maxLengthBytes = 511;
        search->Synchronize(m_search, searchOptions);
        ApplyPanelSearchField(*search);
        const float searchWidth = (std::max)(70.0f, (std::min)(220.0f, clearOnPlayX - 4.0f - tx));
        PlaceBlock(*search, tx, kToolbarButtonY, searchWidth, kToolbarButtonHeight);
        search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
            SetSearchText(static_cast<const UI::TextField&>(*event.target).GetEditBuffer());
        });
        toolbar.AddChild(std::move(search));
    }
    AddShellButton(toolbar, "toolbar/clear-on-play", "Clear on Play", clearOnPlayX, playButtonWidth, [this, clearOnPlay]
                   { SetClearOnPlayEnabled(!clearOnPlay); },
                   clearOnPlay)
        .SetTooltip("Clear the captured data on entering Play Mode");
    AddShellButton(toolbar, "toolbar/save-capture", "Save", saveX, fileButtonWidth, [this]
                   {
        if (!m_saveDialog)
        {
            const std::string initial = m_captureDirectory.empty()
                ? std::string("ProfilerCapture.json")
                : (m_captureDirectory / "ProfilerCapture.json").string();
            m_saveDialog = std::make_unique<Dialogs::SaveFileDialog>("Save Profiler Capture",
                initial,
                std::vector<std::string>{"Profiler Capture (Chrome Trace JSON)", "*.json"}, true);
        } })
        .SetTooltip("Save current profiling information to a file");
    AddShellButton(toolbar, "toolbar/load-capture", "Load", loadX, fileButtonWidth, [this]
                   {
        if (!m_loadDialog)
            m_loadDialog = std::make_unique<Dialogs::OpenFileDialog>("Load Profiler Capture",
                m_captureDirectory.string(),
                std::vector<std::string>{"Profiler Capture (Chrome Trace JSON)", "*.json"}, false); })
        .SetTooltip("Load profiling information from a file");

    RefreshFrameControls(toolbar, data);
    auto& status = AddPanelToolbar(*root, "profiler-status", contentX, height - 20, contentW, 20);
    auto& statusLabel = AddShellLabel(status, "status", {}, 4, contentW - 8);
    PlaceBlock(statusLabel, 4, 1, contentW - 8, 18);
    RefreshStatusLabel(*root, true);
    auto charts = BuildCharts(data, contentX, contentW, height);
    m_modulesRevision = ProfilerModuleRegistry::Instance().GetRevision();
    const float detailsTop = charts->GetAuthoredLayout().size.y + 24.0f;
    root->AddChild(std::move(charts));

    if (m_capturesOpen)
    {
        RefreshCapturesCache();
        auto& split = AddPanelSplitter(*root, "captures/resizer", captureWidth, 24, 5, height - 24);
        BindPaneResize(split, m_captureWidth, captureWidth, 160, captureLimit, true);
        auto& pane = AddPanelToolbar(*root, "captures-pane", 0, 24, captureWidth, height - 24);
        AddShellLabel(pane, "captures/title", "Captures", 4, captureWidth - 8);
        auto search = std::make_unique<UI::TextField>("captures/search");
        UI::TextFieldOptions searchOptions;
        searchOptions.placeholder = "Search captures";
        searchOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
        search->Synchronize(m_captureSearch, searchOptions);
        ApplyPanelSearchField(*search);
        PlaceBlock(*search, 4, 26, captureWidth - 8, 18);
        search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& e)
                                 { m_captureSearch = static_cast<const UI::TextField&>(*e.target).GetEditBuffer();
            MarkContentDirty(); });
        pane.AddChild(std::move(search));
        auto list = std::make_unique<UI::ScrollView>("captures/list");
        UI::ScrollViewOptions scroll;
        scroll.region.offset = {0, 49};
        scroll.region.size = {captureWidth - kScrollWidth, (std::max)(1.0f, height - 73)};
        scroll.region.border = false;
        list->Synchronize(scroll);
        float cy = 0.0f;
        for (const auto& file : m_capturesCache)
        {
            if (!NLS::Base::ProfilerNameMatchesSearch(file.filename().string(), m_captureSearch))
                continue;
            auto button = std::make_unique<UI::Button>("captures/file/" + file.filename().string());
            button->SetText(file.filename().string());
            ApplyPanelControl(*button, false);
            button->SetTooltip(file.string());
            PlaceBlock(*button, 4, cy, captureWidth - kScrollWidth - 8, 22);
            button->AddEventListener(UI::UIEventType::Click, [this, file](UI::UIEvent&)
                                     { (void)LoadCaptureFile(file); });
            list->AddChild(std::move(button));
            cy += 23.0f;
        }
        if (cy == 0)
            AddPanelEmptyState(*list, "captures/empty", m_captureSearch.empty() ? "No captures" : "No matches", 4, 0, captureWidth - 8);
        list->SetContentExtent({captureWidth - kScrollWidth, cy});
        AttachScrollable(pane, std::move(list), "captures/scrollbar", captureWidth);
    }

    root->AddChild(BuildDetails(data, contentX, contentW, height, detailsTop));
    if (m_moduleMenu != ModuleMenu::Closed)
        AppendModuleMenu(*root, width, height);
    return root;
}

std::unique_ptr<UI::UIElement> ProfilerPanel::BuildCharts(const Presentation& data, float contentX, float contentW, float height)
{
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "profiler-charts");
    root->SetInteractive(false);
    const bool hasFrame = !data.frames.empty();
    const auto selectedIndex = data.SelectedIndex();
    const auto firstIndex = hasFrame ? data.frames.front()->index : -1;
    const auto mode = data.mode;
    const bool hasFrameRange = data.hasFrameRange;
    const auto rangeStartSnap = data.rangeStart;
    const auto rangeEndSnap = data.rangeEnd;
    std::vector<ProfilerChartReference> chartData;
    chartData.reserve(data.frames.size());
    for (const auto& frame : data.frames)
        chartData.emplace_back(frame->chart);

    auto& registry = ProfilerModuleRegistry::Instance();
    if (m_modulesRevision != registry.GetRevision())
        m_lastObservedFrame = -1;
    for (const auto& frame : data.frames)
    {
        if (frame->index <= m_lastObservedFrame)
            continue;
        for (const auto& [category, samples] : frame->chart.counters)
            registry.ObserveCategory(category);
        m_lastObservedFrame = frame->index;
    }
    float chartAreaH = 0.0f;
    if (!chartData.empty() || height >= 300.0f)
    {
        const auto& modules = registry.Modules();
        std::erase_if(m_pinnedModules, [&registry](const auto& id)
                      { return !registry.Find(id); });
        std::vector<const ProfilerModuleEntry*> pinned;
        std::vector<const ProfilerModuleEntry*> regular;
        for (const auto& id : m_pinnedModules)
        {
            if (const auto* item = registry.Find(id); item && item->enabled)
                pinned.push_back(item);
        }
        for (const auto& item : modules)
        {
            if (item.enabled && std::find(pinned.begin(), pinned.end(), &item) == pinned.end())
                regular.push_back(&item);
        }
        const auto cpuStack = BuildCpuStack(chartData);
        const auto heightOf = [&](const ProfilerModuleEntry& item)
        {
            return item.id == "cpu" ? (std::max)(80.0f, 30.0f + 18.0f * static_cast<float>(cpuStack.size())) : 80.0f;
        };
        const auto groupHeight = [&](const auto& group)
        {
            float sum = 0;
            for (const auto* item : group)
                sum += heightOf(*item);
            return sum;
        };
        constexpr float legendWidth = kLegendWidth;
        const float plotWidth = (std::max)(1.0f, contentW - legendWidth - 12);
        const float stride = plotWidth / static_cast<float>((std::max)(size_t{1}, chartData.size()));
        const float selectedX = legendWidth + (static_cast<float>(selectedIndex - firstIndex) + 0.5f) * stride;
        const float highlights = m_highlightsVisible ? kHighlightsHeight : 0.0f;
        const float available = (std::max)(48.0f, height - 134.0f - highlights);
        const float pinMax = (std::min)(available * 0.75f, available - (regular.empty() ? 0.0f : 29.0f));
        const float pinMin = (std::min)(50.0f, pinMax);
        const float pinCap = (std::clamp)(m_pinnedHeight > 0 ? m_pinnedHeight : available * 0.4f, pinMin, pinMax);
        const float pinHeight = (std::min)(pinCap, groupHeight(pinned));
        const float pinDivider = pinHeight > 0 && !regular.empty() ? 5.0f : 0.0f;
        const float chartMax = (std::max)(24.0f, available - pinHeight - pinDivider);
        const float viewHeight = regular.empty() ? 0.0f : (std::clamp)(m_chartHeight, 24.0f, chartMax);
        chartAreaH = 24.0f + highlights + pinHeight + pinDivider + viewHeight;
        auto& area = AddPanelToolbar(*root, "frame-chart-area", 0, 0, contentW, chartAreaH);
        double sum = 0;
        double peak = 0;
        size_t measured = 0;
        for (const ProfilerChartSample& sample : chartData)
        {
            if (!sample.cpuMs)
                continue;
            sum += *sample.cpuMs;
            peak = (std::max)(peak, *sample.cpuMs);
            ++measured;
        }
        const double average = measured ? sum / measured : 0.0;
        const auto summary = measured ? std::format("CPU avg {:.2f} ms   max {:.2f} ms   {:.1f} fps", average, peak, average > 0 ? 1000.0 / average : 0.0) : std::string("No CPU samples");
        if (m_highlightsVisible)
        {
            auto& highlightBar = AddPanelToolbar(area, "chart/highlights", 0, 0, contentW, highlights);
            auto& title = AddShellButton(highlightBar, "highlights/title", "Highlights", 2, legendWidth - 4, [this]
                                         { ActivateModule("bottlenecks"); },
                                         mode == ViewMode::Bottlenecks);
            title.SetTooltip("CPU and GPU scope windows compared to the target frame time");
            auto target = std::make_unique<UI::Dropdown>("highlights/target");
            UI::DropdownOptions rates;
            for (int fps : kTargetRates)
                rates.items.push_back(std::format("Target  {} FPS  ({:.2f} ms)", fps, 1000.0 / fps));
            rates.selected = static_cast<int32_t>(std::distance(kTargetRates.begin(), std::find(kTargetRates.begin(), kTargetRates.end(), m_targetFps)));
            rates.visibleRowCount = static_cast<int32_t>(kTargetRates.size());
            (void)target->Synchronize(rates);
            PlaceBlock(*target, 2, 21, legendWidth - 4, 19);
            target->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event)
                                     {
            const int index = static_cast<const UI::Dropdown&>(*event.target).GetSelected();
            if (index >= 0 && static_cast<size_t>(index) < kTargetRates.size())
            {
                m_targetFps = kTargetRates[index];
                m_chartsChanged = true;
                SavePreferences();
            } });
            highlightBar.AddChild(std::move(target));
            const double budget = 1000.0 / m_targetFps;
            const auto addTrack = [&](std::string name, float y, std::optional<double> ProfilerChartSample::* metric, Maths::Color over)
            {
                auto& track = AddPanelToolbar(highlightBar, "highlights/" + name, legendWidth, y, plotWidth, 19);
                auto plot = std::make_unique<UI::Shape>("highlights/plot/" + name);
                PlaceBlock(*plot, 0, 0, plotWidth, 19);
                std::vector<std::optional<double>> values;
                values.reserve(chartData.size());
                for (const ProfilerChartSample& frame : chartData)
                {
                    const auto value = frame.*metric;
                    const auto color = !value ? Maths::Color{0.078f, 0.078f, 0.078f, 1} :
                                                (*value > budget ? over : Maths::Color{0.20f, 0.20f, 0.20f, 1});
                    AddBar(*plot, static_cast<float>(values.size()) * stride, stride, 19, color);
                    values.push_back(value);
                }
                BindHistoryPlot(*plot, chartData.size(), [values = std::move(values), firstIndex, name, budget](size_t i)
                                {
                        const auto& value = values[i];
                        return std::format("Frame {}  {} window  {}   Target {:.2f} ms", firstIndex + static_cast<int64_t>(i), name, value ? std::format("{:.2f} ms", *value) : "No sample", budget); },
                                [this, firstIndex](size_t i, bool extend)
                                {
                        SelectChartFrame(firstIndex + static_cast<int64_t>(i), extend);
                        ActivateModule("bottlenecks"); });
                track.AddChild(std::move(plot));
                auto& label = AddShellLabel(track, "highlights/label/" + name, name, 2, 36);
                PlaceBlock(label, 2, 2, 36, 15);
                label.SetFont(label.GetFontAssetId(), 11);
                label.SetColor({0.95f, 0.95f, 0.95f, 1});
                label.SetBackgroundColor({0, 0, 0, 0.8f});
                label.SetInteractive(false);
            };
            addTrack("CPU", 1, &ProfilerChartSample::cpuMs, {0.929f, 0.337f, 0.337f, 1});
            addTrack("GPU", 21, &ProfilerChartSample::gpuMs, {0.929f, 0.906f, 0.337f, 1});
            if (hasFrame)
                AddFrameMarker(highlightBar, "highlights", selectedX, highlights);
        }

        auto& summaryBar = AddPanelToolbar(area, "chart/readout", 0, highlights, contentW, 23);
        AddShellLabel(summaryBar, "chart/summary", summary, 4, hasFrameRange ? contentW - 290 : contentW - 8);
        if (hasFrameRange)
        {
            AddShellLabel(summaryBar, "chart/range", std::format("Frames {} - {}", rangeStartSnap, rangeEndSnap), contentW - 278, 172);
            AddShellButton(summaryBar, "chart/clear-range", "Clear Range", contentW - 102, 98, [this]
                           { ClearFrameRange(); });
        }
        const auto addGroup = [&](const auto& group, const bool fixed, const float top, const float viewport)
        {
            if (group.empty())
                return;
            auto charts = std::make_unique<UI::ScrollView>(fixed ? "pinned-charts" : "frame-chart");
            UI::ScrollViewOptions options;
            const float viewWidth = groupHeight(group) > viewport ? contentW - kScrollWidth : contentW;
            options.region.size = {viewWidth, viewport};
            options.region.border = false;
            options.region.offset = {0, top};
            charts->Synchronize(options);
            const auto extent = groupHeight(group);
            charts->SetContentExtent({viewWidth, extent});
            const auto scroll = std::clamp(fixed ? m_pinnedScroll : m_chartScroll, 0.0f, (std::max)(0.0f, extent - viewport));
            float y = 0;
            for (const auto* item : group)
            {
                const auto& module = *item;
                const float rowHeight = heightOf(module);
                if (!data.initial && (y + rowHeight < scroll - 1 || y > scroll + viewport + 1))
                {
                    y += rowHeight;
                    continue;
                }
                auto series = ProfilerChartSeries::Build(chartData, module.id, module.counterCategory, module.id == m_activeModuleId ? m_dynamicSeriesName : std::string{});
                const auto current = chartData.empty() ? std::optional<double>{} : series.values[static_cast<size_t>(selectedIndex - firstIndex)];
                const auto readout = current ? std::format("{:.4g}{}", *current, series.unit) : std::string("-");
                auto& row = AddPanelToolbar(*charts, "chart/row/" + module.id, 0, y, viewWidth, rowHeight - 1);
                const bool active = module.id == GetActiveModuleId();
                auto& title = AddShellButton(row, "chart/module/" + module.id, module.displayName, 2, 130, [this, id = module.id]
                                             {
                if (GetActiveModuleId() != id)
                    ActivateModule(id); },
                                             active);
                title.SetTooltip(module.displayName);
                const bool canPin = fixed || m_pinnedModules.size() < kMaxPinnedModules;
                AddShellButton(row, "chart/pin/" + module.id, fixed ? "Unpin" : "Pin", 133, 45, [this, id = module.id]
                               { ToggleModulePin(id); },
                               fixed,
                               canPin)
                    .SetTooltip(canPin ? (fixed ? "Unpin module" : "Pin module") : "Up to four modules can be pinned");
                const bool stacked = module.id == "cpu" && !cpuStack.empty();
                if (stacked)
                {
                    float lineY = 25;
                    for (const auto& [role, values] : cpuStack)
                    {
                        const bool hidden = m_hiddenThreads.contains(role);
                        const std::string name = Base::ProfilerThreadRoleName(role);
                        const auto id = "chart/thread/" + name;
                        auto toggle = std::make_unique<UI::Button>(id);
                        ApplyPanelRow(*toggle, false);
                        toggle->SetText(name);
                        toggle->AddClass("analysis-row");
                        toggle->AddClass("analysis-thread");
                        toggle->SetTooltip((hidden ? "Show " : "Hide ") + name);
                        toggle->SetSelected(!hidden);
                        auto legendStyle = toggle->GetStyle();
                        legendStyle.textAlign = UI::UITextAlign::Left;
                        legendStyle.textAlignSpecified = true;
                        legendStyle.textIndent = 18;
                        legendStyle.textIndentSpecified = true;
                        toggle->SetStyle(legendStyle);
                        toggle->SetFont(toggle->GetFontAssetId(), 11);
                        PlaceBlock(*toggle, 4, lineY, 116, 18);
                        auto swatch = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "swatch");
                        swatch->SetBackgroundColor(hidden ? Maths::Color{0.4f, 0.4f, 0.4f, 1} : ThreadColor(role));
                        swatch->SetInteractive(false);
                        PlaceBlock(*swatch, 3, 4, 10, 10);
                        toggle->AddChild(std::move(swatch));
                        toggle->AddEventListener(UI::UIEventType::Click, [this, role](UI::UIEvent&)
                                                 {
                            if (!m_hiddenThreads.erase(role))
                                m_hiddenThreads.insert(role);
                        m_chartsChanged = true; });
                        row.AddChild(std::move(toggle));
                        const auto selectedValue = current ? std::format("{:.2f} ms", values[static_cast<size_t>(selectedIndex - firstIndex)]) : "-";
                        auto& value = AddShellLabel(row, id + "/value", selectedValue, 120, 58);
                        value.AddClass("analysis-value");
                        value.SetFont(value.GetFontAssetId(), 11);
                        value.SetTooltip(name + "   " + selectedValue);
                        PlaceBlock(value, 120, lineY, 58, 18);
                        lineY += 18;
                    }
                }
                else
                {
                    auto& metric = AddShellLabel(row, "chart/metric/" + module.id, series.name, 4, legendWidth - 6);
                    PlaceBlock(metric, 8, 28, legendWidth - 12, 18);
                    metric.SetTooltip(series.name);
                    auto& readoutLabel = AddShellLabel(row, "chart/value/" + module.id, readout, 4, legendWidth - 6);
                    PlaceBlock(readoutLabel, 8, 48, legendWidth - 12, 18);
                    readoutLabel.SetTooltip(readout);
                }
                auto background = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "chart/background/" + module.id);
                PlaceBlock(*background, legendWidth, 0, plotWidth, rowHeight - 1);
                auto backgroundStyle = background->GetStyle();
                const float tone = active ? 0.22f : 0.133f;
                backgroundStyle.backgroundColor = {tone, tone, tone, 1};
                background->SetStyle(backgroundStyle);
                background->SetInteractive(false);
                row.AddChild(std::move(background));
                AddChartGrid(row, module.id, plotWidth, rowHeight - 1, chartData.size());
                const float graphHeight = rowHeight - 6;
                double high = series.high;
                if (stacked)
                {
                    high = 0;
                    for (size_t i = 0; i < chartData.size(); ++i)
                    {
                        double total = 0;
                        for (const auto& [role, values] : cpuStack)
                            if (!m_hiddenThreads.contains(role))
                                total += values[i];
                        high = (std::max)(high, total);
                    }
                }
                const double scale = high - series.low;
                const auto graphY = [&](double value)
                {
                    return 1.0f + (scale > 0 ? static_cast<float>((high - value) / scale) * graphHeight : graphHeight);
                };
                auto backgroundPlot = std::make_unique<UI::Shape>("chart/selection/" + module.id);
                PlaceBlock(*backgroundPlot, legendWidth, 1, plotWidth, rowHeight - 3);
                backgroundPlot->SetInteractive(false);
                auto areaPlot = std::make_unique<UI::Shape>("chart/measure/" + module.id);
                PlaceBlock(*areaPlot, legendWidth, 1, plotWidth, rowHeight - 3);
                for (size_t i = 0; i < chartData.size(); ++i)
                {
                    const auto index = chartData[i].get().index;
                    const auto& value = series.values[i];
                    const bool outside = hasFrameRange && (index < rangeStartSnap || index > rangeEndSnap);
                    const bool selectedColumn = index == selectedIndex;
                    const float x = static_cast<float>(i) * stride;
                    if (selectedColumn || outside)
                        AddBar(*backgroundPlot, x, stride, rowHeight - 3, selectedColumn ? Maths::Color{0.72f, 0.86f, 1.0f, 0.24f} : Maths::Color{0.08f, 0.08f, 0.08f, 0.76f});
                    if (value)
                    {
                        const auto previous = i && series.values[i - 1] ? i - 1 : i;
                        const auto next = i + 1 < series.values.size() && series.values[i + 1] ? i + 1 : i;
                        const auto band = [&](double left, double middle, double right, double bottomLeft, double bottom, double bottomRight, Maths::Color color)
                        {
                            if (outside)
                                color.a = 0.30f;
                            const float half = stride * 0.5f;
                            const float a = graphY((left + middle) * 0.5);
                            const float b = graphY(middle);
                            const float c = graphY((right + middle) * 0.5);
                            const float lowerA = graphY((bottomLeft + bottom) * 0.5);
                            const float lowerB = graphY(bottom);
                            const float lowerC = graphY((bottomRight + bottom) * 0.5);
                            AddBand(*areaPlot, x, x + half, a, b, lowerA, lowerB, color);
                            AddBand(*areaPlot, x + half, x + stride, b, c, lowerB, lowerC, color);
                        };
                        if (stacked)
                        {
                            double left = 0;
                            double middle = 0;
                            double right = 0;
                            for (const auto& [role, times] : cpuStack)
                            {
                                if (m_hiddenThreads.contains(role))
                                    continue;
                                band(left + times[previous], middle + times[i], right + times[next], left, middle, right, ThreadColor(role));

                                left += times[previous];
                                middle += times[i];
                                right += times[next];
                            }
                        }
                        else
                        {
                            const double left = *series.values[previous];
                            const double right = *series.values[next];
                            const auto color = module.id == "gpu" ? Maths::Color{0.93f, 0.84f, 0.35f, 1} : Maths::Color{0.36f, 0.72f, 0.93f, 1};
                            band(left, *value, right, 0, 0, 0, {color.r, color.g, color.b, 0.45f});
                            areaPlot->AddShapePolyline({{x, graphY((left + *value) / 2)}, {x + stride * 0.5f, graphY(*value)}, {x + stride, graphY((right + *value) / 2)}},
                                                       1.5f,
                                                       {color.r, color.g, color.b, outside ? 0.35f : 1.0f});
                        }
                    }
                }
                CpuStack visibleThreads;
                if (stacked)
                {
                    for (const auto& [role, times] : cpuStack)
                        if (!m_hiddenThreads.contains(role))
                            visibleThreads.emplace(role, times);
                }
                auto describe = [series = std::move(series), firstIndex, threads = std::move(visibleThreads)](size_t i)
                {
                    const auto& value = series.values[i];
                    auto tip = std::format("Frame {}  {}  {}", firstIndex + static_cast<int64_t>(i), series.name, value ? std::format("{:.5g}{}", *value, series.unit) : "No sample");
                    if (value)
                    {
                        for (const auto& thread : threads)
                            tip += std::format("\n{}  {:.3f} ms", Base::ProfilerThreadRoleName(thread.first), thread.second[i]);
                    }
                    return tip;
                };
                BindHistoryPlot(*areaPlot, chartData.size(), std::move(describe), [this, firstIndex, id = module.id](size_t i, bool extend)
                                {
                    SelectChartFrame(firstIndex + static_cast<int64_t>(i), extend);
                    if (GetActiveModuleId() != id)
                        ActivateModule(id); });
                row.AddChild(std::move(backgroundPlot));
                row.AddChild(std::move(areaPlot));
                if (hasFrame)
                    AddFrameMarker(row, module.id, selectedX, rowHeight - 1);
                y += rowHeight;
            }
            AttachScrollable(area, std::move(charts), fixed ? "chart/pinned-scrollbar" : "chart/scrollbar", contentW);
        };
        addGroup(pinned, true, highlights + 24.0f, pinHeight);
        if (pinDivider > 0)
        {
            auto& split = AddPanelSplitter(area, "chart/pins-resizer", 0, highlights + 24 + pinHeight, contentW, pinDivider);
            BindPaneResize(split, m_pinnedHeight, pinHeight, pinMin, pinMax, false);
        }
        addGroup(regular, false, highlights + 24 + pinHeight + pinDivider, viewHeight);
        if (!regular.empty())
        {
            auto& split = AddPanelSplitter(*root, "chart/main-resizer", 0, chartAreaH, contentW, 5);
            BindPaneResize(split, m_chartHeight, viewHeight, 24, chartMax, false);
        }
    }

    PlaceBlock(*root, contentX, 24, contentW, chartAreaH > 0 ? chartAreaH + 5.0f : 0.0f);
    return root;
}

std::unique_ptr<UI::UIElement> ProfilerPanel::BuildDetails(const Presentation& data, float contentX, float contentW, float height, float detailsTop)
{
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "profiler-details");
    root->SetInteractive(false);
    const float width = contentX + contentW;
    PlaceBlock(*root, 0, 0, width, height);
    const auto mode = data.mode;
    const bool hasFrame = !data.frames.empty();
    const Frame empty;
    const auto& selected = hasFrame ? *data.frames[data.position] : empty;
    const auto selectedIndex = selected.index;
    const auto& selection = data.selection;
    const bool hasFrameRange = data.hasFrameRange;
    const bool recording = data.recording;
    std::vector<const Frame*> rangeFrames;
    if (mode == ViewMode::Bottlenecks || mode == ViewMode::DynamicCounters)
    {
        for (const auto& frame : data.frames)
            if (!hasFrameRange || (frame->index >= data.rangeStart && frame->index <= data.rangeEnd))
                rangeFrames.push_back(frame.get());
    }

    // Timeline window shared by the details toolbar and the lane renderer.
    const int64_t frameDuration = hasFrame ? NLS::Base::ProfilerFrameDurationUs(selected.sample) : 0;
    int64_t tlFrameStart = 0;
    int64_t tlVisibleDuration = frameDuration;
    int64_t tlMaxOffset = 0;
    int64_t tlPanStep = 1;
    int64_t tlClampedOffset = 0;
    if (mode == ViewMode::Timeline && hasFrame && !selected.sample.spans.empty())
    {
        tlFrameStart = selected.sample.spans.front().startUs;
        for (const auto& span : selected.sample.spans)
            tlFrameStart = (std::min)(tlFrameStart, span.startUs);
        tlVisibleDuration = m_timelineZoom > 0.0f && frameDuration > 0 ? (std::max)(int64_t{1}, static_cast<int64_t>(static_cast<double>(frameDuration) / m_timelineZoom)) : frameDuration;
        tlMaxOffset = (std::max)(int64_t{0}, frameDuration - tlVisibleDuration);
        tlPanStep = (std::max)(int64_t{1}, tlVisibleDuration / 4);
        tlClampedOffset = (std::max)(int64_t{0}, (std::min)(m_timelineOffsetUs, tlMaxOffset));
    }

    auto& detailsToolbar = AddPanelToolbar(*root, "profiler-details-toolbar", contentX, detailsTop - 24, contentW, 23);
    {
        auto viewDropdown = std::make_unique<UI::Dropdown>("details/view-type");
        UI::DropdownOptions viewOptions;
        viewOptions.items = {"Timeline", "Hierarchy", "Raw Hierarchy", "Inverted Hierarchy", "Flat", "Bottlenecks", "GPU Usage", "FileIO", "Screenshots", "Memory Snapshot"};
        std::vector<std::string> counterModuleIds;
        for (const auto& module : ProfilerModuleRegistry::Instance().Modules())
        {
            if (!module.counterCategory.empty())
            {
                counterModuleIds.push_back(module.id);
                viewOptions.items.push_back(module.displayName);
            }
        }
        int32_t dropdownSelected = static_cast<int32_t>(mode);
        if (mode == ViewMode::MemorySnapshot)
        {
            // Enum ordinal (appended last) differs from the dropdown slot.
            dropdownSelected = 9;
        }
        else if (mode == ViewMode::DynamicCounters)
        {
            dropdownSelected = 0;
            for (size_t index = 0u; index < counterModuleIds.size(); ++index)
            {
                if (counterModuleIds[index] == m_activeModuleId)
                    dropdownSelected = static_cast<int32_t>(10u + index);
            }
        }
        viewOptions.selected = dropdownSelected;
        viewOptions.visibleRowCount = static_cast<int32_t>(viewOptions.items.size());
        (void)viewDropdown->Synchronize(viewOptions);
        PlaceBlock(*viewDropdown, 4, kToolbarButtonY, 170, kToolbarButtonHeight);
        viewDropdown->AddEventListener(UI::UIEventType::ValueChanged,
                                       [this, counterModuleIds](UI::UIEvent& event)
                                       {
                                           const int32_t selected = static_cast<const UI::Dropdown&>(*event.target).GetSelected();
                                           if (selected < 0)
                                               return;
                                           if (selected < 9)
                                               SetViewMode(static_cast<ViewMode>(selected));
                                           else if (selected == 9)
                                               SetViewMode(ViewMode::MemorySnapshot);
                                           else if (static_cast<size_t>(selected - 10) < counterModuleIds.size())
                                               ActivateModule(counterModuleIds[static_cast<size_t>(selected - 10)]);
                                       });
        viewDropdown->SetTooltip("Profiler view");
        detailsToolbar.AddChild(std::move(viewDropdown));
    }
    AddShellButton(detailsToolbar, "details/capture", "Capture", contentW - 80.0f, 76, [this]
                   { RequestScreenshot(); })
        .SetTooltip("Capture a screenshot of the Game view to the captures folder");
    AddShellButton(detailsToolbar, "details/deep-profile", IsDeepProfileEnabled() ? "Deep: On" : "Deep: Off", contentW - 164.0f, 80, [this]
                   { SetDeepProfileEnabled(!IsDeepProfileEnabled()); })
        .SetTooltip("Deep Profile: record instrumented managed methods and native call stacks");
    if (mode == ViewMode::MemorySnapshot)
    {
        AddShellButton(detailsToolbar, "details/memory-capture", "Snapshot", contentW - 248.0f, 80, [this]
                       { CaptureMemorySnapshot(); })
            .SetTooltip("Capture a tracked-allocation snapshot; capture again to diff growth");
    }
    const bool compactTimeline = contentW < 905.0f;
    float dx = 178.0f;
    if (mode == ViewMode::Timeline && hasFrame)
    {
        AddShellButton(detailsToolbar, "details/zoom-in", compactTimeline ? "+" : "Zoom In", dx, compactTimeline ? 21 : 72, [this]
                       { m_timelineZoom = (std::min)(16.0f, m_timelineZoom * 1.25f);
            m_detailsChanged = true; })
            .SetTooltip("Zoom In");
        dx += compactTimeline ? 24.0f : 76.0f;
        AddShellButton(detailsToolbar, "details/zoom-out", compactTimeline ? "-" : "Zoom Out", dx, compactTimeline ? 21 : 80, [this]
                       { m_timelineZoom = (std::max)(0.25f, m_timelineZoom / 1.25f);
            m_detailsChanged = true; })
            .SetTooltip("Zoom Out");
        dx += compactTimeline ? 24.0f : 84.0f;
        AddShellButton(detailsToolbar, "details/timeline-reset", compactTimeline ? "1:1" : "Reset Timeline", dx, compactTimeline ? 30 : 104, [this]
                       {
            m_timelineZoom = 1.0f;
            m_timelineOffsetUs = 0;
            std::lock_guard lock(m_mutex);
            m_selection = {};
            m_detailsChanged = true; })
            .SetTooltip("Reset Timeline");
        dx += compactTimeline ? 33.0f : 108.0f;
        AddShellButton(detailsToolbar, "details/pan-left", compactTimeline ? "<" : "Pan Left", dx, compactTimeline ? 21 : 72, [this, step = tlPanStep, limit = tlMaxOffset]
                       {
            std::lock_guard lock(m_mutex);
            m_timelineOffsetUs = (std::max)(int64_t{0}, (std::min)(m_timelineOffsetUs - step, limit));
            m_detailsChanged = true; })
            .SetTooltip("Pan Left");
        dx += compactTimeline ? 24.0f : 76.0f;
        AddShellButton(detailsToolbar, "details/pan-right", compactTimeline ? ">" : "Pan Right", dx, compactTimeline ? 21 : 80, [this, step = tlPanStep, limit = tlMaxOffset]
                       {
            std::lock_guard lock(m_mutex);
            m_timelineOffsetUs = (std::max)(int64_t{0}, (std::min)(m_timelineOffsetUs + step, limit));
            m_detailsChanged = true; })
            .SetTooltip("Pan Right");
        dx += compactTimeline ? 24.0f : 84.0f;
        AddShellLabel(detailsToolbar, "details/timeline-view", std::format("zoom={:.2f}  window={}", m_timelineZoom, Milliseconds(tlVisibleDuration)), dx, (std::max)(0.0f, contentW - 168.0f - dx));
    }

    const bool panVisible = mode == ViewMode::Timeline && tlMaxOffset > 0 && ProfilerModuleRegistry::Instance().IsEnabled("cpu");
    const float detailsHeight = (std::max)(1.0f, height - detailsTop - 20.0f - (panVisible ? kScrollWidth : 0));
    const float detailsWidth = contentW - kScrollWidth;
    RetainedEditorForm form("profiler", detailsWidth, detailsHeight);
    const std::function<std::unique_ptr<UI::UIElement>()> finishContent =
        [&]() -> std::unique_ptr<UI::UIElement> {
        auto content = form.Finish();
        auto layout = content->GetLayout();
        layout.offsetMin = {contentX, detailsTop};
        content->SetLayout(layout);
        AttachScrollable(*root, std::move(content), "details/scrollbar", width);
        if (panVisible)
        {
            auto pan = std::make_unique<UI::Scroller>("timeline/scrollbar");
            pan->SetDirection(UI::UISliderDirection::Horizontal);
            pan->SetVisible(true);
            pan->SetInteractive(true);
            pan->SetAccessibilityLabel("Timeline horizontal scroll");
            pan->SetPageSize(static_cast<float>(tlVisibleDuration) / static_cast<float>(frameDuration));
            pan->SetFieldValue(static_cast<float>(tlClampedOffset) / static_cast<float>(tlMaxOffset));
            pan->OnValueChanged = [this, tlMaxOffset](float value)
            {
                std::lock_guard lock(m_mutex);
                m_timelineOffsetUs = static_cast<int64_t>(std::llround(static_cast<double>(tlMaxOffset) * value));
                m_detailsChanged = true;
            };
            PlaceBlock(*pan, contentX, detailsTop + detailsHeight, detailsWidth, kScrollWidth);
            root->AddChild(std::move(pan));
        }
        return std::move(root);
    };
    if (!m_messageLine.empty())
        form.Label("message", m_messageLine);

    if (!hasFrame && mode != ViewMode::Screenshots && mode != ViewMode::MemorySnapshot)
    {
        form.Label("empty", recording
            ? "Recording... no completed frame yet."
            : "No scopes recorded. Start Recording to capture frames.");
        return finishContent();
    }

    const auto& spans = selected.sample.spans;
    form.Label("frame-summary", "Frame " + std::to_string(selectedIndex) + " | scopes: " +
        std::to_string(spans.size()) + " | wall " + Milliseconds(frameDuration));
    if (!selected.sample.counters.empty())
    {
        std::string counterText = "Counters:";
        size_t shown = 0u;
        for (const auto& counter : selected.sample.counters)
        {
            if (shown >= 8u)
            {
                counterText += " | ...";
                break;
            }
            ++shown;
            char valueBuffer[48];
            std::snprintf(valueBuffer, sizeof(valueBuffer), "%g", counter.value);
            counterText += " " + (counter.category.empty() ? counter.name : counter.category + "/" + counter.name) +
                "=" + valueBuffer;
            counterText += (shown < selected.sample.counters.size() && shown < 8u) ? " |" : "";
        }
        form.Label("frame-counters", counterText);
    }

    if (!m_search.empty())
    {
        size_t matchCount = 0u;
        for (const auto& span : spans)
        {
            if (NLS::Base::ProfilerNameMatchesSearch(span.name, m_search))
                ++matchCount;
        }
        form.Button("find-next", "Find Next Match", [this] { FindNextSearchMatch(); });
        if (m_searchMatchOrdinal >= 0 && matchCount > 0u)
        {
            form.Label("search-match", "Match " + std::to_string(m_searchMatchOrdinal + 1) +
                "/" + std::to_string(matchCount));
        }
    }

    // Resolve the selection against this frame before drawing any view, so the
    // details block below always describes a span in the frame on screen.
    NLS::Base::ProfilerSpanSelectionDetails details;
    if (selection.spanIndex >= 0 && selection.frameIndex == selectedIndex &&
        static_cast<size_t>(selection.spanIndex) < spans.size())
    {
        details = NLS::Base::GetProfilerSpanSelectionDetails(selected.sample, static_cast<size_t>(selection.spanIndex));
    }
    else if (!selection.name.empty() && selection.path.rfind("gpu:", 0) != 0 &&
        selection.path.rfind("gpu-event:", 0) != 0)
    {
        // Hierarchy rows select by full parent path; resolve to an instance on
        // that path so depth/start describe the row the user clicked.
        std::map<size_t, std::string> pathBySpan;
        if (!selection.path.empty())
        {
            const auto instances = NLS::Base::BuildProfilerSpanInstances(selected.sample);
            for (size_t index = 0u; index < spans.size(); ++index)
            {
                std::vector<size_t> chain;
                int32_t current = static_cast<int32_t>(index);
                while (current >= 0)
                {
                    chain.push_back(static_cast<size_t>(current));
                    current = instances[static_cast<size_t>(current)].parentIndex;
                }
                std::string path;
                for (auto it = chain.rbegin(); it != chain.rend(); ++it)
                {
                    if (!path.empty())
                        path += '/';
                    path += spans[*it].name;
                }
                pathBySpan[index] = std::move(path);
            }
        }
        for (size_t index = 0u; index < spans.size(); ++index)
        {
            if (spans[index].name != selection.name ||
                (!selection.threadName.empty() && spans[index].threadName != selection.threadName) ||
                (!selection.path.empty() && pathBySpan[index] != selection.path))
                continue;
            details = NLS::Base::GetProfilerSpanSelectionDetails(selected.sample, index);
            break;
        }
        if (!details.valid && !selection.path.empty())
        {
            for (size_t index = 0u; index < spans.size(); ++index)
            {
                if (spans[index].name == selection.name &&
                    (selection.threadName.empty() || spans[index].threadName == selection.threadName))
                {
                    details = NLS::Base::GetProfilerSpanSelectionDetails(selected.sample, index);
                    break;
                }
            }
        }
    }

    const auto gatedModuleId = GetActiveModuleId();
    if (!gatedModuleId.empty() && mode != ViewMode::DynamicCounters && !ProfilerModuleRegistry::Instance().IsEnabled(gatedModuleId))
    {
        form.Label("module-disabled", "Module disabled in Profiler Modules.");
    }
    else if (mode == ViewMode::Timeline)
    {
        const float viewportW = (std::max)(10.0f, detailsWidth - 8.0f);
        auto viewport = std::make_unique<TimelineViewportElement>("timeline-viewport");
        viewport->wheelHandler = [this](const double delta) -> bool
        {
            if (delta == 0.0)
                return false;
            const double factor = delta > 0.0 ? 1.25 : 1.0 / 1.25;
            std::lock_guard lock(m_mutex);
            if (m_frames.empty())
                return false;
            const auto fd = NLS::Base::ProfilerFrameDurationUs(m_frames[ResolveSelectedFramePositionLocked()]->sample);
            if (fd <= 0)
                return false;
            const float oldZoom = m_timelineZoom;
            const float newZoom = (std::max)(0.25f, (std::min)(16.0f, static_cast<float>(oldZoom * factor)));
            if (newZoom == oldZoom)
                return false;
            const int64_t oldVisible = oldZoom > 0.0f
                ? (std::max)(int64_t{1}, static_cast<int64_t>(static_cast<double>(fd) / oldZoom))
                : fd;
            const int64_t oldMaxOffset = (std::max)(int64_t{0}, fd - oldVisible);
            const int64_t center = (std::max)(int64_t{0}, (std::min)(m_timelineOffsetUs, oldMaxOffset)) + oldVisible / 2;
            const int64_t newVisible = (std::max)(int64_t{1}, static_cast<int64_t>(static_cast<double>(fd) / newZoom));
            const int64_t newMaxOffset = (std::max)(int64_t{0}, fd - newVisible);
            m_timelineZoom = newZoom;
            m_timelineOffsetUs = (std::max)(int64_t{0}, (std::min)(center - newVisible / 2, newMaxOffset));
            m_detailsChanged = true;
            return true;
        };
        viewport->AddEventListener(UI::UIEventType::PointerDown, [this](UI::UIEvent& event) {
            if ((event.modifiers & UI::UIInputModifierShift) != 0u && event.currentTarget != nullptr)
            {
                const Maths::Rect bounds = PanelBounds(*event.currentTarget);
                const float frac = bounds.width > 0.0f
                    ? (std::max)(0.0f, (std::min)(1.0f, (event.position.x - bounds.x) / bounds.width))
                    : 0.0f;
                m_rectSelecting = true;
                m_timelineDragging = false;
                m_rectStartFrac = frac;
                m_detailsChanged = true;
                m_rectCurrentFrac = frac;
                event.requestPointerCapture = true;
                return;
            }
            m_timelineDragging = true;
            m_timelineDragLastX = event.position.x;
            event.requestPointerCapture = true;
        });
        viewport->AddEventListener(UI::UIEventType::PointerMove,
            [this, vis = tlVisibleDuration, full = frameDuration, laneW = viewportW](UI::UIEvent& event) {
                if (m_rectSelecting)
                {
                    if (event.currentTarget != nullptr)
                    {
                        const Maths::Rect bounds = PanelBounds(*event.currentTarget);
                        if (bounds.width > 0.0f)
                        {
                            m_detailsChanged = true;
                            m_rectCurrentFrac = (std::max)(0.0f,
                                (std::min)(1.0f, (event.position.x - bounds.x) / bounds.width));
                            m_timelineDragLastX = event.position.x;
                        }
                    }
                    return;
                }
                if (!m_timelineDragging)
                    return;
                const float dx = event.position.x - m_timelineDragLastX;
                m_timelineDragLastX = event.position.x;
                if (dx == 0.0f || vis <= 0 || laneW <= 0.0f)
                    return;
                const double usPerPixel = static_cast<double>(vis) / laneW;
                const int64_t shift = static_cast<int64_t>(std::llround(static_cast<double>(dx) * usPerPixel));
                std::lock_guard lock(m_mutex);
                const int64_t maxOffset = (std::max)(int64_t{0}, full - vis);
                m_timelineOffsetUs = (std::max)(int64_t{0}, (std::min)(m_timelineOffsetUs - shift, maxOffset));
                m_detailsChanged = true;
            });
        viewport->AddEventListener(UI::UIEventType::PointerUp,
            [this, vis = tlVisibleDuration, clamped = tlClampedOffset, frameIndex = selectedIndex](UI::UIEvent&) {
                if (m_rectSelecting)
                {
                    const float lo = (std::min)(m_rectStartFrac, m_rectCurrentFrac);
                    const float hi = (std::max)(m_rectStartFrac, m_rectCurrentFrac);
                    std::lock_guard lock(m_mutex);
                    m_timeRangeStartUs = clamped + static_cast<int64_t>(static_cast<double>(lo) * static_cast<double>(vis));
                    m_timeRangeEndUs = clamped + static_cast<int64_t>(static_cast<double>(hi) * static_cast<double>(vis));
                    m_timeRangeFrameIndex = frameIndex;
                    m_hasTimeRange = m_timeRangeEndUs > m_timeRangeStartUs;
                    m_detailsChanged = true;
                    m_rectSelecting = false;
                    return;
                }
                m_timelineDragging = false;
            });
        float viewportY = 0;
        if (tlVisibleDuration > 0)
        {
            auto& scale = AddPanelToolbar(*viewport, "timeline-ruler", 0, 0, viewportW, 22);
            const auto divisions = (std::max)(2, static_cast<int>(viewportW / 100));
            const float step = viewportW / static_cast<float>(divisions);
            auto ticks = std::make_unique<UI::Shape>("timeline-ticks");
            ticks->SetInteractive(false);
            PlaceBlock(*ticks, 0, 0, viewportW, 22);
            for (int i = 0; i < divisions; ++i)
            {
                const float x = static_cast<float>(i) * step;
                auto& label = AddShellLabel(scale, "time/" + std::to_string(i), Milliseconds(tlClampedOffset + static_cast<int64_t>(static_cast<double>(tlVisibleDuration) * i / divisions)), x + 4, step - 6);
                label.AddClass("analysis-scale");
                for (int j = 0; j < 5; ++j)
                {
                    const float tick = x + static_cast<float>(j) * step * 0.2f;
                    ticks->AddShapeLine({tick, j ? 18.0f : 10.0f}, {tick, 22.0f}, 1, {0.55f, 0.55f, 0.55f, 0.85f});
                }
            }
            scale.AddChild(std::move(ticks));
            viewportY = 23;
        }
        const auto addViewportLabel = [&viewport, &viewportY, viewportW](const std::string& id, const std::string& text) {
            auto label = std::make_unique<UI::Label>(id);
            label->SetText(text);
            label->SetAccessibilityRole(UI::UIAccessibilityRole::Label);
            label->SetAccessibilityLabel(label->GetText());
            PlaceBlock(*label, 0, viewportY, viewportW, 24);
            viewport->AddChild(std::move(label));
            viewportY += 28.0f;
        };
        const float timelineTop = m_detailsScroll - form.NextRowTop();
        const auto laneVisible = [&](float y, float height)
        {
            return data.initial || (y + height >= timelineTop - kLaneHeight && y <= timelineTop + detailsHeight + kLaneHeight);
        };
        const auto addViewportLane = [&viewport, &viewportY, viewportW](std::unique_ptr<UI::UIElement> lane)
        {
            PlaceBlock(*lane, 0, viewportY, viewportW, kLaneHeight);
            viewport->AddChild(std::move(lane));
            viewportY += kLaneHeight + 1.0f;
        };

        const auto bindLane = [this](UI::Shape& lane, std::vector<TimelineHit> hits, std::shared_ptr<const Frame> frame, bool neighbor)
        {
            lane.SetInteractive(!hits.empty());
            if (hits.empty())
                return;

            auto hit = [hits = std::move(hits)](float x) -> std::optional<size_t>
            {
                // Two-pixel minimum widths can overlap. The last painted span is on top.
                for (auto it = hits.rbegin(); it != hits.rend(); ++it)
                    if (x >= it->left && x < it->right)
                        return it->index;
                return {};
            };
            const auto pick = std::make_shared<const decltype(hit)>(std::move(hit));
            lane.SetLocalPickTest([pick](Maths::Vector2 point)
                                  { return point.y < kLaneHeight - 2 && (*pick)(point.x).has_value(); });
            const auto hover = [pick, frame](UI::UIEvent& event)
            {
                const auto index = (*pick)(event.position.x - PanelBounds(*event.currentTarget).x);
                if (!index)
                    return;
                const auto& span = frame->sample.spans[*index];
                event.currentTarget->SetTooltip(span.name + " (" + span.threadName + "): " + Milliseconds(span.DurationUs()));
            };
            lane.AddEventListener(UI::UIEventType::HoverEnter, hover);
            lane.AddEventListener(UI::UIEventType::PointerMove, hover);
            lane.AddEventListener(UI::UIEventType::Click, [this, pick, frame, neighbor](UI::UIEvent& event)
                                  {
                const auto index = (*pick)(event.position.x - PanelBounds(*event.currentTarget).x);
                if (!index)
                    return;
                if (neighbor)
                    SelectFrame(frame->index);
                std::lock_guard lock(m_mutex);
                const auto& span = frame->sample.spans[*index];
                m_selection = {frame->index, static_cast<int64_t>(*index), span.name, span.threadName, {}};
                m_detailsChanged = true; });
        };

        if (frameDuration > 0 && tlVisibleDuration > frameDuration)
        {
            const auto drawNeighborLanes = [&](const std::shared_ptr<const Frame>& source, const std::string& heading)
            {
                const auto& neighbor = *source;
                const auto& nspans = neighbor.sample.spans;
                if (nspans.empty())
                    return;
                int64_t neighborStart = nspans.front().startUs;
                for (const auto& span : nspans)
                    neighborStart = (std::min)(neighborStart, span.startUs);
                addViewportLabel("neighbor/" + heading, heading + " " + std::to_string(neighbor.index));
                std::map<std::string, std::vector<size_t>> neighborByThread;
                for (size_t index = 0u; index < nspans.size(); ++index)
                    neighborByThread[nspans[index].threadName].push_back(index);
                const float neighborLaneWidth = (std::max)(10.0f, detailsWidth - 8.0f);
                const int64_t neighborWindowStart = tlFrameStart + tlClampedOffset;
                size_t neighborDrawn = 0u;
                for (const auto& [thread, indices] : neighborByThread)
                {
                    if (neighborDrawn >= 400u)
                        break;
                    addViewportLabel("neighbor-thread/" + heading + "/" + thread, thread);
                    uint32_t neighborMaxDepth = 0u;
                    for (const size_t index : indices)
                        neighborMaxDepth = (std::max)(neighborMaxDepth, nspans[index].depth);
                    const uint32_t neighborLanes = (std::min)(neighborMaxDepth + 1u, 12u);
                    for (uint32_t depth = 0u; depth < neighborLanes && neighborDrawn < 400u; ++depth)
                    {
                        auto lane = std::make_unique<UI::Shape>("neighbor-lane/" + heading + "/" + thread + "/" + std::to_string(depth));
                        std::vector<TimelineHit> hits;
                        for (const size_t index : indices)
                        {
                            const auto& span = nspans[index];
                            if (span.depth != depth)
                                continue;
                            const int64_t relStart = tlFrameStart + (span.startUs - neighborStart);
                            const int64_t relEnd = tlFrameStart + (span.endUs - neighborStart);
                            const int64_t visibleStart = (std::max)(relStart, neighborWindowStart);
                            const int64_t visibleEnd = (std::min)(relEnd, neighborWindowStart + tlVisibleDuration);
                            if (visibleEnd <= visibleStart)
                                continue;
                            const float blockX = static_cast<float>(visibleStart - neighborWindowStart) /
                                static_cast<float>(tlVisibleDuration) * neighborLaneWidth;
                            const float blockW = (std::max)(2.0f,
                                static_cast<float>(visibleEnd - visibleStart) /
                                    static_cast<float>(tlVisibleDuration) * neighborLaneWidth);
                            AddTimelineBand(*lane, hits, blockX, blockW, index, {0.42f, 0.44f, 0.50f, 0.55f});
                            ++neighborDrawn;
                        }
                        bindLane(*lane, std::move(hits), source, true);
                        addViewportLane(std::move(lane));
                    }
                }
            };
            if (data.position > 0)
                drawNeighborLanes(data.frames[data.position - 1], "Previous frame");
            if (data.position + 1 < data.frames.size())
                drawNeighborLanes(data.frames[data.position + 1], "Next frame");
        }

        std::map<std::string, std::vector<size_t>> byThread;
        const auto busyTime = [&](const std::string& thread)
        {
            const auto found = selected.threadBusyUs.find(thread);
            return found != selected.threadBusyUs.end() ? found->second : int64_t{0};
        };
        for (size_t index = 0u; index < spans.size(); ++index)
        {
            byThread[spans[index].threadName].push_back(index);
        }
        std::vector<std::string> threadOrder;
        threadOrder.reserve(byThread.size());
        for (const auto& [thread, indices] : byThread)
        {
            (void)indices;
            threadOrder.push_back(thread);
        }
        const auto isMainThread = [](const std::string& thread) {
            std::string lowered = thread;
            std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return lowered.find("main") != std::string::npos;
        };
        std::stable_sort(threadOrder.begin(), threadOrder.end(), [&](const std::string& left, const std::string& right) {
            if (isMainThread(left) != isMainThread(right))
                return isMainThread(left);
            return busyTime(left) > busyTime(right);
        });

        const float laneWidth = (std::max)(10.0f, detailsWidth - 8.0f);
        const int64_t windowStartUs = tlFrameStart + tlClampedOffset;
        std::map<std::string, float> threadFirstLaneY;
        size_t blocksDrawn = 0u;
        bool truncated = false;
        size_t threadsShown = 0u;
        for (const auto& thread : threadOrder)
        {
            if (threadsShown >= kMaxTimelineThreads || truncated)
            {
                truncated = true;
                break;
            }
            ++threadsShown;
            auto& indices = byThread[thread];
            std::sort(indices.begin(), indices.end(), [&spans](size_t left, size_t right)
                      { return spans[left].startUs < spans[right].startUs; });
            uint32_t maxDepth = 0u;
            for (const size_t index : indices)
                maxDepth = (std::max)(maxDepth, spans[index].depth);
            if (laneVisible(viewportY, 20))
            {
                int64_t extentStart = INT64_MAX;
                int64_t extentEnd = INT64_MIN;
                for (const size_t index : indices)
                {
                    extentStart = (std::min)(extentStart, spans[index].startUs);
                    extentEnd = (std::max)(extentEnd, spans[index].endUs);
                }
                const int64_t extentStartRel = extentStart == INT64_MAX ? 0 : extentStart - tlFrameStart;
                const int64_t extentDur = extentEnd > extentStart ? extentEnd - extentStart : 0;
                auto threadButton = std::make_unique<UI::Button>("thread/" + thread);
                threadButton->SetText(thread + "  |  busy " + Milliseconds(busyTime(thread)));
                ApplyPanelControl(*threadButton, false);
                threadButton->AddClass("analysis-row");
                threadButton->AddClass("analysis-foldout");
                PlaceBlock(*threadButton, 0, viewportY, viewportW, 20);
                threadButton->SetTooltip("Double-click to frame this thread");
                threadButton->AddEventListener(UI::UIEventType::Click,
                    [this, extentStartRel, extentDur, fd = frameDuration](UI::UIEvent& event) {
                        if (event.clickCount < 2u || extentDur <= 0 || fd <= 0)
                            return;
                        std::lock_guard lock(m_mutex);
                        m_timelineZoom = (std::max)(0.25f,
                            (std::min)(16.0f, static_cast<float>(static_cast<double>(fd) / static_cast<double>(extentDur))));
                        m_timelineOffsetUs = extentStartRel;
                        m_detailsChanged = true;
                    });
                viewport->AddChild(std::move(threadButton));
            }
            viewportY += 21.0f;

            threadFirstLaneY[thread] = viewportY;
            const uint32_t lanesToDraw = (std::min)(maxDepth + 1u, 24u);
            for (uint32_t depth = 0u; depth < lanesToDraw && !truncated; ++depth)
            {
                if (!laneVisible(viewportY, kLaneHeight))
                {
                    viewportY += kLaneHeight + 1.0f;
                    continue;
                }
                auto lane = std::make_unique<UI::Shape>("lane/" + thread + "/" + std::to_string(depth));
                std::vector<TimelineHit> hits;
                for (const size_t index : indices)
                {
                    const auto& span = spans[index];
                    if (span.depth != depth)
                        continue;
                    if (blocksDrawn >= kMaxTimelineBlocks)
                    {
                        truncated = true;
                        break;
                    }
                    const int64_t visibleStart = (std::max)(span.startUs, windowStartUs);
                    const int64_t visibleEnd = tlVisibleDuration > 0
                        ? (std::min)(span.endUs, windowStartUs + tlVisibleDuration)
                        : span.endUs;
                    if (visibleEnd <= visibleStart || tlVisibleDuration <= 0)
                        continue;
                    const float blockX = static_cast<float>(visibleStart - windowStartUs) /
                        static_cast<float>(tlVisibleDuration) * laneWidth;
                    const float blockW = (std::max)(2.0f,
                        static_cast<float>(visibleEnd - visibleStart) /
                            static_cast<float>(tlVisibleDuration) * laneWidth);
                    const bool blockSelected = details.valid && selection.spanIndex == static_cast<int64_t>(index) &&
                        selection.frameIndex == selectedIndex;
                    AddTimelineBand(*lane, hits, blockX, blockW, index, BlockColor(span.name, blockSelected));
                    if (blockW >= 42)
                    {
                        auto label = std::make_unique<UI::Label>("sample/" + std::to_string(index));
                        label->SetText(blockW > 165 ? span.name + "  " + Milliseconds(span.DurationUs()) : span.name);
                        label->AddClass("analysis-sample");
                        label->SetFont(label->GetFontAssetId(), 11);
                        label->SetColor({0.07f, 0.07f, 0.07f, 1});
                        label->SetInteractive(false);
                        PlaceBlock(*label, blockX + 3, 0, blockW - 6, kLaneHeight - 2);
                        label->SetPickingMode(UI::UIPickingMode::Ignore);
                        lane->AddChild(std::move(label));
                    }
                    ++blocksDrawn;
                }
                bindLane(*lane, std::move(hits), data.frames[data.position], false);
                addViewportLane(std::move(lane));
            }
        }
        if (tlVisibleDuration > 0)
        {
            size_t flowIndex = 0u;
            for (const auto& flow : selected.sample.flows)
            {
                const auto fromLane = threadFirstLaneY.find(flow.fromThread);
                const auto toLane = threadFirstLaneY.find(flow.toThread);
                const int64_t relUs = flow.timestampUs - tlFrameStart;
                if (fromLane != threadFirstLaneY.end() && toLane != threadFirstLaneY.end() &&
                    relUs >= tlClampedOffset && relUs <= tlClampedOffset + tlVisibleDuration)
                {
                    const float flowX = static_cast<float>(relUs - tlClampedOffset) /
                        static_cast<float>(tlVisibleDuration) * laneWidth;
                    const float fromY = fromLane->second + kLaneHeight * 0.5f;
                    const float toY = toLane->second + kLaneHeight * 0.5f;
                    const float topY = (std::min)(fromY, toY);
                    const float spanY = std::abs(toY - fromY);
                    if (!laneVisible(topY - 3.0f, spanY + 6.0f))
                    {
                        ++flowIndex;
                        continue;
                    }
                    if (spanY > 0.0f)
                    {
                        auto line = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                            "flow-line/" + std::to_string(flowIndex));
                        PlaceBlock(*line, flowX - 1.0f, topY, 2.0f, spanY);
                        UI::UIStyle lineStyle = line->GetStyle();
                        lineStyle.backgroundColor = {0.95f, 0.65f, 0.25f, 0.85f};
                        line->SetStyle(lineStyle);
                        line->SetInteractive(false);
                        viewport->AddChild(std::move(line));
                    }
                    const auto addFlowDot = [&viewport, viewportW](const std::string& id, const float x, const float y) {
                        (void)viewportW;
                        auto dot = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
                        PlaceBlock(*dot, x - 3.0f, y - 3.0f, 6.0f, 6.0f);
                        UI::UIStyle dotStyle = dot->GetStyle();
                        dotStyle.backgroundColor = {0.95f, 0.65f, 0.25f, 1.0f};
                        dot->SetStyle(dotStyle);
                        dot->SetInteractive(false);
                        viewport->AddChild(std::move(dot));
                    };
                    addFlowDot("flow-dot-from/" + std::to_string(flowIndex), flowX, fromY);
                    addFlowDot("flow-dot-to/" + std::to_string(flowIndex), flowX, toY);
                }
                ++flowIndex;
            }
        }

        if (tlVisibleDuration > 0)
        {
            float rangeFrac0 = -1.0f;
            float rangeFrac1 = -1.0f;
            if (m_rectSelecting)
            {
                rangeFrac0 = (std::min)(m_rectStartFrac, m_rectCurrentFrac);
                rangeFrac1 = (std::max)(m_rectStartFrac, m_rectCurrentFrac);
            }
            else if (m_hasTimeRange && m_timeRangeFrameIndex == selectedIndex)
            {
                rangeFrac0 = (std::max)(0.0f, static_cast<float>(m_timeRangeStartUs - tlClampedOffset) /
                    static_cast<float>(tlVisibleDuration));
                rangeFrac1 = (std::min)(1.0f, static_cast<float>(m_timeRangeEndUs - tlClampedOffset) /
                    static_cast<float>(tlVisibleDuration));
            }
            if (rangeFrac1 > rangeFrac0)
            {
                auto overlay = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "timeline-range-overlay");
                PlaceBlock(*overlay, rangeFrac0 * viewportW, 0,
                    (std::max)(2.0f, (rangeFrac1 - rangeFrac0) * viewportW), viewportY);
                UI::UIStyle style = overlay->GetStyle();
                style.backgroundColor = {0.36f, 0.62f, 0.96f, 0.28f};
                style.borderWidth = 1.0f;
                style.borderColor = {0.36f, 0.62f, 0.96f, 0.9f};
                overlay->SetStyle(style);
                overlay->SetInteractive(false);
                viewport->AddChild(std::move(overlay));
            }
        }
        form.Add(std::move(viewport), viewportY);
        if (truncated)
            form.Label("timeline-truncated", "Timeline truncated for display (thread/block limit).");
        if (m_hasTimeRange && m_timeRangeFrameIndex == selectedIndex)
        {
            form.Label("time-range-title", "Range " + Milliseconds(m_timeRangeStartUs) + " .. " +
                Milliseconds(m_timeRangeEndUs) + " (from frame start)");
            const auto rangeAgg = NLS::Base::AggregateProfilerSpansInTimeRange(selected.sample,
                tlFrameStart + m_timeRangeStartUs, tlFrameStart + m_timeRangeEndUs);
            const size_t topCount = (std::min)(size_t{5u}, rangeAgg.size());
            for (size_t row = 0u; row < topCount; ++row)
            {
                const auto& entry = rangeAgg[row];
                form.Button("timerange/top/" + std::to_string(row),
                    entry.name + "   " + Milliseconds(entry.totalUs) + "   x" + std::to_string(entry.calls),
                    [this, name = entry.name, selectedIndex] {
                        std::lock_guard lock(m_mutex);
                        m_selection = {selectedIndex, -1, name, {}, {}};
                        m_detailsChanged = true;
                    });
            }
            form.Button("time-range-clear", "Clear Range Selection", [this] { ClearTimeRangeSelection(); });
        }
    }
    else if (mode == ViewMode::Hierarchy || mode == ViewMode::InvertedHierarchy)
    {
        auto rows = mode == ViewMode::Hierarchy
            ? NLS::Base::BuildProfilerHierarchy(selected.sample, m_hierarchySort, m_hierarchyAscending)
            : NLS::Base::BuildInvertedHierarchy(selected.sample);
        std::vector<std::string> threadNames;
        for (const auto& row : rows)
        {
            if (std::find(threadNames.begin(), threadNames.end(), row.threadName) == threadNames.end())
                threadNames.push_back(row.threadName);
        }
        if (m_hierarchyThreadIndex > threadNames.size())
            m_hierarchyThreadIndex = 0u;
        const std::string threadFilter = m_hierarchyThreadIndex > 0u && m_hierarchyThreadIndex <= threadNames.size()
            ? threadNames[m_hierarchyThreadIndex - 1u]
            : std::string{};
        form.Button("hier-thread", threadFilter.empty() ? "Thread: All" : "Thread: " + threadFilter,
            [this, threadCount = threadNames.size()] {
                m_hierarchyThreadIndex = (m_hierarchyThreadIndex + 1u) % (threadCount + 1u);
                m_detailsChanged = true;
            });
        if (!threadFilter.empty())
        {
            rows.erase(std::remove_if(rows.begin(), rows.end(), [&threadFilter](const NLS::Base::ProfilerHierarchyEntry& entry) {
                return entry.threadName != threadFilter;
            }), rows.end());
        }

        const float rowW = (std::max)(10.0f, detailsWidth - 8.0f);
        const auto columnOffsets = [this, rowW]() {
            std::array<float, 7> offsets{};
            float total = 0.0f;
            for (const float width : m_hierarchyColumnWidths)
                total += width;
            if (total <= 0.0f)
                total = 1.0f;
            float cursor = 0.0f;
            for (size_t slot = 0u; slot < 6u; ++slot)
            {
                offsets[slot] = cursor;
                cursor += m_hierarchyColumnWidths[m_hierarchyColumnOrder[slot]] / total * rowW;
            }
            offsets[6] = rowW;
            return offsets;
        };
        const auto displayIndexOf = [this](const int canonical) {
            for (size_t slot = 0u; slot < 6u; ++slot)
            {
                if (m_hierarchyColumnOrder[slot] == canonical)
                    return static_cast<int>(slot);
            }
            return 0;
        };
        if (mode == ViewMode::Hierarchy)
        {
            auto header = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hier-header");
            const auto offsets = columnOffsets();
            const char* titles[] = {"Name", "Total", "Self", "Calls", "Total ms", "Self ms"};
            const auto sortForColumn = [](const size_t column) {
                switch (column)
                {
                case 0: return NLS::Base::ProfilerHierarchySort::Name;
                case 2: case 5: return NLS::Base::ProfilerHierarchySort::Self;
                case 3: return NLS::Base::ProfilerHierarchySort::Calls;
                default: return NLS::Base::ProfilerHierarchySort::Total;
                }
            };
            for (size_t slot = 0u; slot < 6u; ++slot)
            {
                const size_t column = static_cast<size_t>(m_hierarchyColumnOrder[slot]);
                const auto sort = sortForColumn(column);
                const bool active = sort == m_hierarchySort;
                auto button = std::make_unique<UI::Button>("hier-col/" + std::to_string(column));
                button->SetText(std::string(titles[column]) + (active ? (m_hierarchyAscending ? " ▲" : " ▼") : ""));
                ApplyPanelControl(*button, active);
                const float colW = offsets[slot + 1u] - offsets[slot];
                PlaceBlock(*button, offsets[slot] + 1.0f, 0, (std::max)(8.0f, colW - 7.0f), 22);
                button->SetTooltip("Click to sort; drag to reorder columns");
                button->AddEventListener(UI::UIEventType::PointerDown,
                    [this, slot](UI::UIEvent& event) {
                        m_columnReorderIndex = static_cast<int>(slot);
                        m_columnReorderStartX = event.position.x;
                        m_columnDragged = false;
                        event.requestPointerCapture = true;
                    });
                button->AddEventListener(UI::UIEventType::PointerMove,
                    [this, slot, rowW](UI::UIEvent& event) {
                        if (m_columnReorderIndex != static_cast<int>(slot))
                            return;
                        if (std::abs(event.position.x - m_columnReorderStartX) > 4.0f)
                            m_columnDragged = true;
                        if (!m_columnDragged || event.currentTarget == nullptr ||
                            event.currentTarget->GetParent() == nullptr)
                            return;
                        const Maths::Rect bounds = PanelBounds(*event.currentTarget->GetParent());
                        if (bounds.width <= 0.0f)
                            return;
                        const float frac = (event.position.x - bounds.x) / bounds.width;
                        float total = 0.0f;
                        for (const float width : m_hierarchyColumnWidths)
                            total += width;
                        if (total <= 0.0f)
                            return;
                        float cursor = 0.0f;
                        int target = 5;
                        for (size_t candidate = 0u; candidate < 6u; ++candidate)
                        {
                            const float slotW = m_hierarchyColumnWidths[m_hierarchyColumnOrder[candidate]] / total;
                            if (frac < cursor + slotW)
                            {
                                target = static_cast<int>(candidate);
                                break;
                            }
                            cursor += slotW;
                        }
                        (void)rowW;
                        if (target != m_columnReorderIndex)
                        {
                            std::vector<int> order(m_hierarchyColumnOrder.begin(), m_hierarchyColumnOrder.end());
                            const int draggedColumn = order[static_cast<size_t>(m_columnReorderIndex)];
                            order.erase(order.begin() + m_columnReorderIndex);
                            order.insert(order.begin() + target, draggedColumn);
                            std::copy(order.begin(), order.end(), m_hierarchyColumnOrder.begin());
                            m_columnReorderIndex = target;
                            m_detailsChanged = true;
                        }
                    });
                button->AddEventListener(UI::UIEventType::PointerUp,
                    [this, slot](UI::UIEvent&) {
                        if (m_columnReorderIndex == static_cast<int>(slot))
                        {
                            m_columnReorderIndex = -1;
                            if (m_columnDragged)
                                SavePreferences();
                        }
                    });
                button->AddEventListener(UI::UIEventType::Click,
                    [this, sort](UI::UIEvent&) {
                        if (m_columnDragged)
                        {
                            m_columnDragged = false;
                            return;
                        }
                        m_detailsChanged = true;
                        if (sort == m_hierarchySort)
                        {
                            m_hierarchyAscending = !m_hierarchyAscending;
                        }
                        else
                        {
                            m_hierarchySort = sort;
                            m_hierarchyAscending = sort == NLS::Base::ProfilerHierarchySort::Name;
                        }
                        SavePreferences();
                    });
                header->AddChild(std::move(button));
            }
            for (size_t boundary = 0u; boundary < 5u; ++boundary)
            {
                auto splitter = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                    "hier-split/" + std::to_string(boundary));
                PlaceBlock(*splitter, offsets[boundary + 1u] - 3.0f, 0, 6, 24);
                splitter->SetInteractive(true);
                splitter->SetTooltip("Drag to resize columns");
                splitter->AddEventListener(UI::UIEventType::PointerDown,
                    [this, boundary](UI::UIEvent& event) {
                        m_columnDragIndex = static_cast<int>(boundary);
                        m_columnDragStartX = event.position.x;
                        m_columnDragStartWidths = m_hierarchyColumnWidths;
                        event.requestPointerCapture = true;
                    });
                splitter->AddEventListener(UI::UIEventType::PointerMove,
                    [this, boundary, rowW](UI::UIEvent& event) {
                        if (m_columnDragIndex != static_cast<int>(boundary))
                            return;
                        const size_t leftColumn = static_cast<size_t>(m_hierarchyColumnOrder[boundary]);
                        const size_t rightColumn = static_cast<size_t>(m_hierarchyColumnOrder[boundary + 1u]);
                        const float delta = (event.position.x - m_columnDragStartX) / rowW;
                        const float pairSum = m_columnDragStartWidths[leftColumn] + m_columnDragStartWidths[rightColumn];
                        const float newLeft = (std::max)(0.06f,
                            (std::min)(pairSum - 0.06f, m_columnDragStartWidths[leftColumn] + delta));
                        m_hierarchyColumnWidths[leftColumn] = newLeft;
                        m_hierarchyColumnWidths[rightColumn] = pairSum - newLeft;
                        m_detailsChanged = true;
                    });
                splitter->AddEventListener(UI::UIEventType::PointerUp,
                    [this](UI::UIEvent&) {
                        if (m_columnDragIndex >= 0)
                        {
                            m_columnDragIndex = -1;
                            SavePreferences();
                        }
                    });
                header->AddChild(std::move(splitter));
            }
            form.Add(std::move(header), 24.0f);
        }

        std::vector<bool> keep(rows.size(), false);
        for (size_t row = 0u; row < rows.size(); ++row)
        {
            if (NLS::Base::ProfilerNameMatchesSearch(rows[row].name, m_search))
                keep[row] = true;
        }
        // Keep ancestors of matching rows so the tree stays readable while searching.
        for (size_t row = rows.size(); row-- > 0u;)
        {
            if (!keep[row] || rows[row].depth == 0u)
                continue;
            for (size_t parent = row; parent-- > 0u;)
            {
                if (rows[parent].depth < rows[row].depth)
                {
                    keep[parent] = true;
                    break;
                }
            }
        }
        const auto offsets = columnOffsets();
        size_t shown = 0u;
        std::vector<std::pair<uint32_t, bool>> ancestorStack;
        for (size_t row = 0u; row < rows.size(); ++row)
        {
            if (!keep[row])
                continue;
            const auto& entry = rows[row];
            while (!ancestorStack.empty() && ancestorStack.back().first >= entry.depth)
                ancestorStack.pop_back();
            const bool ancestorCollapsed = !ancestorStack.empty() && ancestorStack.back().second;
            const bool collapsedHere = IsHierarchyCollapsed(entry.threadName, entry.path);
            ancestorStack.emplace_back(entry.depth, ancestorCollapsed || collapsedHere);
            if (ancestorCollapsed)
                continue;
            if (shown >= kMaxDetailRows)
            {
                form.Label("hierarchy-truncated", "Hierarchy truncated for display.");
                break;
            }
            ++shown;
            const bool hasChildren = row + 1u < rows.size() && rows[row + 1u].depth > entry.depth;
            const std::string indent(entry.depth * 2u, ' ');
            const std::string threadPrefix = entry.depth == 0u ? ("[" + entry.threadName + "] ") : "";
            const bool rowSelected = !selection.path.empty() && selection.path == entry.path &&
                selection.threadName == entry.threadName;

            auto rowPanel = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                "hier-row/" + std::to_string(row));
            auto nameButton = std::make_unique<UI::Button>("hier/" + std::to_string(row));
            nameButton->SetText(std::string(hasChildren ? (collapsedHere ? "▸ " : "▾ ") : "  ") +
                indent + threadPrefix + entry.name);
            ApplyPanelControl(*nameButton, rowSelected);
            const size_t nameSlot = static_cast<size_t>(displayIndexOf(0));
            PlaceBlock(*nameButton, offsets[nameSlot], 0, offsets[nameSlot + 1u] - offsets[nameSlot], 22);
            nameButton->AddEventListener(UI::UIEventType::Click,
                [this, name = entry.name, thread = entry.threadName, path = entry.path, selectedIndex](UI::UIEvent& event) {
                    if (event.clickCount >= 2u)
                    {
                        ToggleHierarchyCollapsed(thread, path);
                        return;
                    }
                    std::lock_guard lock(m_mutex);
                    m_selection = {selectedIndex, -1, name, thread, path};
                    m_detailsChanged = true;
                });
            rowPanel->AddChild(std::move(nameButton));

            const std::string columnTexts[] = {
                "",
                Percent(entry.totalPercent),
                Percent(entry.selfPercent),
                std::to_string(entry.calls),
                Milliseconds(entry.totalUs),
                Milliseconds(entry.selfUs),
            };
            for (size_t column = 1u; column < 6u; ++column)
            {
                auto label = std::make_unique<UI::Label>(
                    "hier-cell/" + std::to_string(row) + "/" + std::to_string(column));
                label->SetText(columnTexts[column]);
                label->SetAccessibilityRole(UI::UIAccessibilityRole::Label);
                label->SetAccessibilityLabel(label->GetText());
                const size_t slot = static_cast<size_t>(displayIndexOf(static_cast<int>(column)));
                const float colW = offsets[slot + 1u] - offsets[slot];
                PlaceBlock(*label, offsets[slot] + 4.0f, 1, (std::max)(8.0f, colW - 6.0f), 22);
                rowPanel->AddChild(std::move(label));
            }
            form.Add(std::move(rowPanel), 25.0f);
        }
        if (shown == 0u)
            form.Label("hierarchy-empty", "No samples match the search.");
    }
    else if (mode == ViewMode::RawHierarchy)
    {
        const auto rawRows = NLS::Base::BuildProfilerRawHierarchy(selected.sample);
        std::vector<bool> keep(rawRows.size(), false);
        for (size_t row = 0u; row < rawRows.size(); ++row)
        {
            if (NLS::Base::ProfilerNameMatchesSearch(rawRows[row].name, m_search))
                keep[row] = true;
        }
        for (size_t row = rawRows.size(); row-- > 0u;)
        {
            if (!keep[row] || rawRows[row].depth == 0u)
                continue;
            for (size_t parent = row; parent-- > 0u;)
            {
                if (rawRows[parent].depth < rawRows[row].depth)
                {
                    keep[parent] = true;
                    break;
                }
            }
        }
        size_t keptCount = 0u;
        for (const bool kept : keep)
        {
            if (kept)
                ++keptCount;
        }
        size_t shown = 0u;
        for (size_t row = 0u; row < rawRows.size(); ++row)
        {
            if (!keep[row])
                continue;
            if (shown >= kMaxDetailRows)
                break;
            ++shown;
            const auto& entry = rawRows[row];
            const std::string indent(entry.depth * 2u, ' ');
            const bool rowSelected = selection.spanIndex == static_cast<int64_t>(entry.spanIndex) &&
                selection.frameIndex == selectedIndex;
            form.Button("raw/" + std::to_string(entry.spanIndex),
                indent + entry.name +
                "   +" + Milliseconds(entry.startOffsetUs) +
                "   " + Milliseconds(entry.durationUs) +
                "   Self " + Milliseconds(entry.selfUs) +
                "   [" + entry.threadName + "]",
                [this, spanIndex = entry.spanIndex, name = entry.name, thread = entry.threadName,
                    path = entry.path, selectedIndex] {
                    std::lock_guard lock(m_mutex);
                    m_selection = {selectedIndex, static_cast<int64_t>(spanIndex), name, thread, path};
                    m_detailsChanged = true;
                }, rowSelected);
        }
        if (shown == 0u)
            form.Label("raw-empty", "No samples match the search.");
        else if (keptCount > shown)
            form.Label("raw-truncated", "Raw hierarchy truncated for display.");
    }
    else if (mode == ViewMode::Bottlenecks)
    {
        std::vector<NLS::Base::ProfilerFrameSample> samples;
        samples.reserve(rangeFrames.size());
        for (const auto* frame : rangeFrames)
            samples.push_back(frame->sample);
        const auto summary = NLS::Base::ComputeProfilerRangeSummary(samples);
        std::vector<int64_t> durations;
        durations.reserve(samples.size());
        for (const auto& sample : samples)
            durations.push_back(NLS::Base::ProfilerFrameDurationUs(sample));
        const auto box = NLS::Base::ComputeProfilerBoxPlotStats(durations);
        const auto bottleneck = NLS::Base::ComputeProfilerFrameBottleneck(selected.sample);
        const int64_t slowestAbs = !rangeFrames.empty() && summary.slowestFrameOrdinal < rangeFrames.size() ? rangeFrames[summary.slowestFrameOrdinal]->index : selectedIndex;
        form.Label("bottlenecks-summary", "Range: " + std::to_string(summary.frameCount) +
            " frames | avg " + Milliseconds(summary.averageUs) +
            " | max " + Milliseconds(summary.maxUs) + " (frame " + std::to_string(slowestAbs) + ")");
        form.Label("bottlenecks-box", "Frame times min " + Milliseconds(box.minUs) +
            " | Q1 " + Milliseconds(box.q1Us) +
            " | median " + Milliseconds(box.medianUs) +
            " | Q3 " + Milliseconds(box.q3Us) +
            " | max " + Milliseconds(box.maxUs) +
            " | mean " + Milliseconds(static_cast<int64_t>(box.meanUs)));
        form.Label("bottlenecks-selected", "Selected frame: wall " + Milliseconds(frameDuration) +
            " | main thread busy " + Milliseconds(bottleneck.mainThreadBusyUs) +
            " (" + Percent(bottleneck.mainThreadUtilization * 100.0) + ")" +
            " | slowest " + bottleneck.slowestSpanName + " " + Milliseconds(bottleneck.slowestSpanUs));
        if (hasFrameRange)
            form.Button("bottlenecks-clear-range", "Clear Range", [this] { ClearFrameRange(); });
        if (!rangeFrames.empty())
        {
            auto chart = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "bottlenecks-chart");
            const float chartW = (std::max)(10.0f, detailsWidth - 8.0f);
            const float barW = (std::max)(1.0f, std::floor(chartW / static_cast<float>(rangeFrames.size())));
            float bx = 0.0f;
            for (const auto* frame : rangeFrames)
            {
                const auto perFrame = NLS::Base::ComputeProfilerFrameBottleneck(frame->sample);
                const int64_t duration = NLS::Base::ProfilerFrameDurationUs(frame->sample);
                auto bar = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                           "bottlenecks-bar/" + std::to_string(frame->index));
                const float barH = summary.maxUs > 0
                    ? (std::max)(1.0f, static_cast<float>(duration) / static_cast<float>(summary.maxUs) * 50.0f)
                    : 1.0f;
                PlaceBlock(*bar, bx, 54.0f - barH, barW, barH);
                UI::UIStyle style = bar->GetStyle();
                style.backgroundColor = perFrame.mainThreadUtilization >= 0.85
                    ? Maths::Color{0.90f, 0.35f, 0.30f, 0.95f}
                    : (perFrame.mainThreadUtilization >= 0.5
                        ? Maths::Color{0.95f, 0.80f, 0.25f, 0.95f}
                        : Maths::Color{0.35f, 0.75f, 0.40f, 0.95f});
                if (frame->index == selectedIndex)
                    style.borderColor = {1.0f, 1.0f, 1.0f, 1.0f};
                style.borderWidth = frame->index == selectedIndex ? 1.0f : 0.0f;
                bar->SetStyle(style);
                bar->SetInteractive(true);
                char utilBuffer[32];
                std::snprintf(utilBuffer, sizeof(utilBuffer), "%.0f%%", perFrame.mainThreadUtilization * 100.0);
                bar->SetTooltip("Frame " + std::to_string(frame->index) + ": " + Milliseconds(duration) + ", main thread " + utilBuffer);
                bar->AddEventListener(UI::UIEventType::Click, [this, frameIndex = frame->index](UI::UIEvent& event)
                                      { SelectChartFrame(frameIndex, (event.modifiers & UI::UIInputModifierShift) != 0u); });
                chart->AddChild(std::move(bar));
                bx += barW;
            }
            form.Add(std::move(chart), 54.0f);
        }
        form.Label("bottlenecks-top-title", "Top markers (retained range, by total):");
        const auto topMarkers = NLS::Base::AggregateProfilerSpansByNameRange(samples);
        const size_t topShown = (std::min)(size_t{10u}, topMarkers.size());
        for (size_t row = 0u; row < topShown; ++row)
        {
            const auto& entry = topMarkers[row];
            form.Button("bottlenecks/top/" + std::to_string(row),
                entry.name + "   " + Milliseconds(entry.totalUs) +
                "   Self " + Milliseconds(entry.selfUs) +
                "   x" + std::to_string(entry.calls),
                [this, name = entry.name, selectedIndex] {
                    std::lock_guard lock(m_mutex);
                    m_selection = {selectedIndex, -1, name, {}, {}};
                    m_detailsChanged = true;
                }, entry.name == selection.name && selection.spanIndex < 0);
        }
        if (topMarkers.empty())
            form.Label("bottlenecks-empty", "No frames retained yet.");
    }
    else if (mode == ViewMode::GpuUsage)
    {
        const bool hasResolved = !selected.resolvedGpuSpans.empty();
        form.Label("gpu-note", hasResolved
            ? "GPU execution intervals resolved from backend timestamps."
            : "GPU scope intervals recorded on the CPU at submission time; GPU execution timestamps are available in Tracy.");
        NLS::Base::ProfilerFrameSample gpuSample;
        const auto& gpuSource = hasResolved ? selected.resolvedGpuSpans : selected.gpuSpans;
        gpuSample.spans.assign(gpuSource.begin(), gpuSource.end());
        const auto gpuEntries = NLS::Base::AggregateProfilerSpansByName(gpuSample);
        const auto eventOrder = SortedGpuEventOrder(gpuSample.spans);
        if (gpuEntries.empty())
        {
            form.Label("gpu-empty", "No GPU scopes recorded in this frame.");
        }
        else
        {
            // Frame summary: busy time is the union of event intervals (overlaps
            // from parallel queues count once), window is first-start..last-end.
            int64_t minStart = gpuSample.spans[eventOrder.front()].startUs;
            int64_t windowEnd = minStart;
            const NLS::Base::ProfilerSpanSample* longest = nullptr;
            for (const size_t spanIndex : eventOrder)
            {
                const auto& span = gpuSample.spans[spanIndex];
                if (longest == nullptr || span.DurationUs() > longest->DurationUs())
                    longest = &span;
                windowEnd = (std::max)(windowEnd, span.endUs);
            }
            // Busy time is the union of the start-sorted intervals.
            int64_t busyUs = 0;
            {
                int64_t runStart = gpuSample.spans[eventOrder.front()].startUs;
                int64_t runEnd = runStart;
                for (const size_t spanIndex : eventOrder)
                {
                    const auto& span = gpuSample.spans[spanIndex];
                    if (span.startUs > runEnd)
                    {
                        busyUs += runEnd - runStart;
                        runStart = span.startUs;
                        runEnd = span.endUs;
                    }
                    else if (span.endUs > runEnd)
                    {
                        runEnd = span.endUs;
                    }
                }
                busyUs += runEnd - runStart;
            }
            form.Label("gpu-summary",
                "GPU busy " + Milliseconds(busyUs) +
                " | window " + Milliseconds(windowEnd - minStart) +
                " | " + std::to_string(gpuSample.spans.size()) + " events" +
                (longest != nullptr
                    ? " | longest " + longest->name + " " + Milliseconds(longest->DurationUs())
                    : ""));
        }
        for (size_t row = 0u; row < gpuEntries.size() && row < kMaxDetailRows; ++row)
        {
            const auto& entry = gpuEntries[row];
            const bool rowSelected = selection.path == "gpu:" + entry.name;
            form.Button("gpu/" + std::to_string(row),
                entry.name + "   " + Milliseconds(entry.totalUs) +
                "   Self " + Milliseconds(entry.selfUs) +
                "   x" + std::to_string(entry.calls) +
                "   max " + Milliseconds(entry.maxUs),
                [this, name = entry.name, selectedIndex] {
                    std::lock_guard lock(m_mutex);
                    m_selection = {selectedIndex, -1, name, {}, "gpu:" + name};
                    m_detailsChanged = true;
                }, rowSelected);
        }
        if (!eventOrder.empty())
        {
            form.Label("gpu-events-title", "Events:");
            const int64_t eventsMinStart = gpuSample.spans[eventOrder.front()].startUs;
            size_t displayIndex = 0u;
            for (const size_t spanIndex : eventOrder)
            {
                if (displayIndex >= kMaxDetailRows)
                    break;
                const auto& span = gpuSample.spans[spanIndex];
                const std::string eventPath = "gpu-event:" + std::to_string(displayIndex);
                const bool rowSelected = selection.path == eventPath && selection.frameIndex == selectedIndex;
                form.Button("gpu-event/" + std::to_string(displayIndex),
                    "#" + std::to_string(displayIndex) + " " + span.name +
                    "   +" + Milliseconds(span.startUs - eventsMinStart) +
                    "   " + Milliseconds(span.DurationUs()) +
                    "   depth " + std::to_string(span.depth),
                    [this, displayIndex] { SelectGpuEvent(displayIndex); }, rowSelected);
                ++displayIndex;
            }

            // Event details + direct-children drill-down for the selection.
            constexpr const char* kGpuEventPathPrefix = "gpu-event:";
            if (selection.path.rfind(kGpuEventPathPrefix, 0) == 0 && selection.frameIndex == selectedIndex)
            {
                size_t selectedDisplayIndex = 0u;
                bool parsed = false;
                try
                {
                    selectedDisplayIndex = static_cast<size_t>(
                        std::stoull(selection.path.substr(std::strlen(kGpuEventPathPrefix))));
                    parsed = true;
                }
                catch (...)
                {
                    parsed = false;
                }
                if (parsed && selectedDisplayIndex < eventOrder.size())
                {
                    const size_t selectedSpanIndex = eventOrder[selectedDisplayIndex];
                    const auto& span = gpuSample.spans[selectedSpanIndex];
                    const auto instances = NLS::Base::BuildProfilerSpanInstances(gpuSample);
                    form.Label("gpu-event-detail-title",
                        "Event #" + std::to_string(selectedDisplayIndex) + ": " + span.name +
                        " (Thread: " + span.threadName + ")");
                    form.Label("gpu-event-detail-1",
                        "start +" + Milliseconds(span.startUs - eventsMinStart) +
                        " | total " + Milliseconds(span.DurationUs()) +
                        " | self " + Milliseconds(instances[selectedSpanIndex].selfUs) +
                        " | depth " + std::to_string(span.depth));
                    for (const auto& entry : gpuEntries)
                    {
                        if (entry.name == span.name)
                        {
                            form.Label("gpu-event-detail-2",
                                Milliseconds(entry.totalUs) + " total over " +
                                std::to_string(entry.calls) + " calls | max " +
                                Milliseconds(entry.maxUs));
                            break;
                        }
                    }
                    size_t childIndex = 0u;
                    for (const size_t childSpanIndex : eventOrder)
                    {
                        if (instances[childSpanIndex].parentIndex != static_cast<int32_t>(selectedSpanIndex))
                            continue;
                        if (childIndex >= 8u)
                            break;
                        const auto& child = gpuSample.spans[childSpanIndex];
                        form.Label("gpu-event-child/" + std::to_string(childIndex),
                            "child: " + child.name + "   " + Milliseconds(child.DurationUs()));
                        ++childIndex;
                    }
                    if (childIndex == 0u)
                        form.Label("gpu-event-nochildren", "(leaf event: no child events)");
                }
            }
        }
    }
    else if (mode == ViewMode::FileIo)
    {
        form.Label("fileio-note", "Asset pipeline stage time submitted during this frame (ms).");
        bool sawStage = false;
        for (const auto& counter : selected.sample.counters)
        {
            if (counter.category != "FileIO")
                continue;
            sawStage = true;
            char valueBuffer[48];
            std::snprintf(valueBuffer, sizeof(valueBuffer), "%g", counter.value);
            form.Label("fileio/" + counter.name, counter.name + "   " + valueBuffer + " ms");
        }
        if (!sawStage)
            form.Label("fileio-empty", "No asset pipeline stages recorded in this frame.");
    }
    else if (mode == ViewMode::Screenshots)
    {
        RefreshScreenshotsCache();
        form.Label("screenshots-title", "Screenshots (" + m_captureDirectory.string() + ")");
        if (m_captureDirectory.empty())
        {
            form.Label("screenshots-no-dir", "No capture directory configured.");
        }
        else
        {
            if (m_screenshotsCache.empty())
            {
                form.Label("screenshots-empty", "No screenshots yet. Use Capture in the details toolbar.");
            }
            size_t shown = 0u;
            for (const auto& [time, path] : m_screenshotsCache)
            {
                if (shown >= kMaxDetailRows)
                    break;
                ++shown;
                std::error_code sizeError;
                const auto bytes = std::filesystem::file_size(path, sizeError);
                const auto when = std::chrono::clock_cast<std::chrono::system_clock>(time);
                std::string label = path.filename().string() + " · " +
                    std::to_string(sizeError ? 0u : static_cast<unsigned>(bytes / 1024u)) + " KB · " +
                    std::format("{:%Y-%m-%d %H:%M}", when);
                form.Label("screenshot/" + path.filename().string(), label);
            }
        }
    }
    else if (mode == ViewMode::MemorySnapshot)
    {
        const size_t snapshotCount = GetMemorySnapshotCount();
        if (snapshotCount == 0u)
        {
            form.Label("memory-empty", "No memory snapshot captured yet. Use Snapshot in the details toolbar.");
        }
        else
        {
            const auto diff = GetMemorySnapshotDiff();
            const auto signedNumber = [](const int64_t value) {
                return (value >= 0 ? "+" : "") + std::to_string(value);
            };
            form.Label("memory-summary",
                "Tracked allocations delta since " +
                std::string(snapshotCount > 1u ? "previous snapshot" : "tracking start") +
                ": " + signedNumber(diff.liveBytesDelta) + " bytes (" +
                signedNumber(diff.liveAllocationsDelta) + " allocs) | new " +
                std::to_string(diff.newBytes) + " bytes in " + std::to_string(diff.newRecords.size()) +
                " allocs | freed " + std::to_string(diff.freedBytes) + " bytes in " +
                std::to_string(diff.freedRecords.size()) + " allocs");
            for (const auto& category : diff.categories)
            {
                form.Label(
                    "memory-category/" + std::string(NLS::Base::AllocationCategoryName(category.category)),
                    std::string(NLS::Base::AllocationCategoryName(category.category)) + ": " +
                        signedNumber(category.bytesDelta) + " bytes (" +
                        signedNumber(category.countDelta) + " allocs)");
            }
            size_t shown = 0u;
            for (const auto& record : diff.newRecords)
            {
                if (shown >= 8u)
                    break;
                form.Label("memory-new/" + std::to_string(shown),
                    "new: " + record.tag + " · " + std::to_string(record.size) + " bytes · " +
                        NLS::Base::AllocationCategoryName(record.category) + " · " + record.threadName);
                ++shown;
            }
            if (diff.newRecords.empty())
                form.Label("memory-no-new", "No new tracked allocations since the previous snapshot.");
            // Largest live allocations in the latest snapshot.
            if (!m_memorySnapshots.empty())
            {
                auto largest = m_memorySnapshots.back().records;
                std::sort(largest.begin(), largest.end(),
                    [](const NLS::Base::AllocationRecord& left, const NLS::Base::AllocationRecord& right) {
                        return left.size > right.size;
                    });
                form.Label("memory-largest-title", "Largest live allocations:");
                size_t shownLargest = 0u;
                for (const auto& record : largest)
                {
                    if (shownLargest >= 8u)
                        break;
                    form.Label("memory-largest/" + std::to_string(shownLargest),
                        record.tag + " · " + std::to_string(record.size) + " bytes · " +
                            NLS::Base::AllocationCategoryName(record.category) + " · " + record.threadName);
                    ++shownLargest;
                }
            }
            // Unknown-category share of tracked live bytes: explicit Unknown
            // allocations plus, when the CRT hook is installed, merged hook
            // records. This is the migration-coverage gauge.
            {
                NLS::Base::AllocationSnapshot latestSnapshot;
                bool haveLatestSnapshot = false;
                {
                    std::lock_guard lock(m_mutex);
                    if (!m_memorySnapshots.empty())
                    {
                        latestSnapshot = m_memorySnapshots.back();
                        haveLatestSnapshot = true;
                    }
                }
                if (haveLatestSnapshot)
                {
                    if (latestSnapshot.liveBytes > 0u)
                    {
                        const size_t unknownBytes = latestSnapshot.categoryBytes[
                            static_cast<size_t>(NLS::Base::AllocationCategory::Unknown)];
                        const double share = 100.0 *
                            static_cast<double>(unknownBytes) /
                            static_cast<double>(latestSnapshot.liveBytes);
                        form.Label("memory-coverage",
                            "Unknown-category share: " + std::format("{:.1f}%", share) +
                                " of tracked live bytes (explicit Unknown + CRT hook records when enabled)");
                    }
                    else
                    {
                        form.Label("memory-coverage",
                            "Unknown-category share: n/a (no tracked live bytes)");
                    }
                }
            }
            // Tracked objects: type groups, selectable rows, and reference
            // inspection for the selected object in the latest capture.
            {
                const auto objects = GetLatestTrackedObjects();
                if (objects.empty())
                {
                    form.Label("memory-objects-empty",
                        "No tracked objects in the latest capture. Objects appear once owners call RegisterTrackedObject (NLS::Object registry).");
                }
                else
                {
                    uint64_t objectBytes = 0u;
                    std::map<std::string, std::pair<size_t, uint64_t>> groupsByType;
                    for (const auto& record : objects)
                    {
                        objectBytes += record.size;
                        auto& group = groupsByType[record.typeName];
                        group.first += 1u;
                        group.second += record.size;
                    }
                    form.Label("memory-objects-summary",
                        "Tracked objects: " + std::to_string(objects.size()) + " (" +
                            std::to_string(objectBytes) + " registered bytes)");
                    if (GetTrackedObjectCaptureCount() > 1u)
                    {
                        const auto objectDiff = GetTrackedObjectDiff();
                        form.Label("memory-objects-diff",
                            "Objects since previous snapshot: +" +
                                std::to_string(objectDiff.added.size()) + " added, -" +
                                std::to_string(objectDiff.removed.size()) + " removed");
                    }
                    std::vector<std::pair<std::string, std::pair<size_t, uint64_t>>> rankedGroups(
                        groupsByType.begin(), groupsByType.end());
                    std::sort(rankedGroups.begin(), rankedGroups.end(),
                        [](const auto& left, const auto& right) {
                            if (left.second.first != right.second.first)
                                return left.second.first > right.second.first;
                            if (left.second.second != right.second.second)
                                return left.second.second > right.second.second;
                            return left.first < right.first;
                        });
                    form.Label("memory-objects-groups-title", "Object types:");
                    size_t shownGroups = 0u;
                    for (const auto& [typeName, group] : rankedGroups)
                    {
                        if (shownGroups >= 12u)
                            break;
                        form.Label("memory-object-group/" + std::to_string(shownGroups),
                            typeName + ": " + std::to_string(group.first) + " objects, " +
                                std::to_string(group.second) + " bytes");
                        ++shownGroups;
                    }
                    form.Label("memory-objects-title", "Objects (latest capture):");
                    void* selectedPointer = GetSelectedTrackedObject();
                    size_t shownObjects = 0u;
                    for (const auto& record : objects)
                    {
                        if (shownObjects >= 48u)
                            break;
                        form.Button("memory-object/" + std::to_string(shownObjects),
                            record.typeName + " · " + record.name + " · " +
                                std::to_string(record.size) + " bytes · " +
                                NLS::Base::AllocationCategoryName(record.category) +
                                " · refs " + std::to_string(record.references.size()),
                            [this, pointer = record.pointer] { SelectTrackedObject(pointer); },
                            record.pointer == selectedPointer);
                        ++shownObjects;
                    }
                    if (objects.size() > shownObjects)
                    {
                        form.Label("memory-objects-more",
                            "+" + std::to_string(objects.size() - shownObjects) +
                                " more objects not shown");
                    }
                    const NLS::Base::TrackedObjectRecord* selectedRecord = nullptr;
                    for (const auto& record : objects)
                    {
                        if (record.pointer == selectedPointer)
                        {
                            selectedRecord = &record;
                            break;
                        }
                    }
                    if (selectedRecord != nullptr)
                    {
                        form.Label("memory-object-selected",
                            "Selected object: " + selectedRecord->typeName + " · " +
                                selectedRecord->name + " · " +
                                std::format("{:p}", selectedRecord->pointer) + " · " +
                                std::to_string(selectedRecord->size) + " bytes · " +
                                NLS::Base::AllocationCategoryName(selectedRecord->category) +
                                " · " + selectedRecord->threadName + " · seq " +
                                std::to_string(selectedRecord->sequence));
                        size_t shownOutgoing = 0u;
                        for (const void* reference : selectedRecord->references)
                        {
                            if (shownOutgoing >= 8u)
                                break;
                            const NLS::Base::TrackedObjectRecord* target = nullptr;
                            for (const auto& record : objects)
                            {
                                if (record.pointer == reference)
                                {
                                    target = &record;
                                    break;
                                }
                            }
                            form.Label("memory-object-out/" + std::to_string(shownOutgoing),
                                target != nullptr
                                    ? "  -> " + target->typeName + " · " + target->name
                                    : "  -> unresolved " + std::format("{:p}", reference));
                            ++shownOutgoing;
                        }
                        if (selectedRecord->references.size() > shownOutgoing)
                        {
                            form.Label("memory-object-out-more",
                                "  -> +" +
                                    std::to_string(selectedRecord->references.size() - shownOutgoing) +
                                    " more references");
                        }
                        size_t shownIncoming = 0u;
                        size_t totalIncoming = 0u;
                        for (const auto& record : objects)
                        {
                            if (std::find(record.references.begin(), record.references.end(),
                                    selectedPointer) == record.references.end())
                                continue;
                            ++totalIncoming;
                            if (shownIncoming >= 8u)
                                continue;
                            form.Label("memory-object-in/" + std::to_string(shownIncoming),
                                "  <- " + record.typeName + " · " + record.name);
                            ++shownIncoming;
                        }
                        if (totalIncoming > shownIncoming)
                        {
                            form.Label("memory-object-in-more",
                                "  <- +" + std::to_string(totalIncoming - shownIncoming) +
                                    " more referrers");
                        }
                    }
                }
            }
        }
    }
    else if (mode == ViewMode::DynamicCounters)
    {
        const auto* module = ProfilerModuleRegistry::Instance().Find(m_activeModuleId);
        if (module == nullptr || !module->enabled)
        {
            form.Label("dynamic-disabled", "Counter module unavailable.");
        }
        else
        {
            form.Label("dynamic-title", module->displayName + " · category " + module->counterCategory);
            std::vector<std::string> seriesNames;
            for (const auto* frame : rangeFrames)
            {
                for (const auto& counter : frame->sample.counters)
                {
                    if (counter.category == module->counterCategory &&
                        std::find(seriesNames.begin(), seriesNames.end(), counter.name) == seriesNames.end())
                        seriesNames.push_back(counter.name);
                }
            }
            std::sort(seriesNames.begin(), seriesNames.end());
            if (std::find(seriesNames.begin(), seriesNames.end(), m_dynamicSeriesName) == seriesNames.end())
            {
                const auto fallback = seriesNames.empty() ? std::string{} : seriesNames.front();
                if (m_dynamicSeriesName != fallback)
                {
                    m_dynamicSeriesName = fallback;
                    m_chartsChanged = true;
                }
            }
            for (const auto& series : seriesNames)
            {
                form.Button("dynamic/series/" + series, series, [this, series]
                            { m_dynamicSeriesName = series;
                        m_chartsChanged = m_detailsChanged = true; },
                            series == m_dynamicSeriesName);
            }
            if (!rangeFrames.empty() && !m_dynamicSeriesName.empty())
            {
                double peak = 0.0;
                std::vector<double> values;
                values.reserve(rangeFrames.size());
                for (const auto* frame : rangeFrames)
                {
                    double value = 0.0;
                    for (const auto& counter : frame->sample.counters)
                    {
                        if (counter.category == module->counterCategory && counter.name == m_dynamicSeriesName)
                            value += counter.value;
                    }
                    values.push_back(value);
                    peak = (std::max)(peak, value);
                }
                auto chart = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "dynamic-chart");
                const float chartW = (std::max)(10.0f, detailsWidth - 8.0f);
                const float barW = (std::max)(1.0f, std::floor(chartW / static_cast<float>(rangeFrames.size())));
                float bx = 0.0f;
                for (size_t index = 0u; index < rangeFrames.size(); ++index)
                {
                    auto bar = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                               "dynamic-bar/" + std::to_string(rangeFrames[index]->index));
                    const float barH = peak > 0.0
                        ? (std::max)(1.0f, static_cast<float>(values[index] / peak) * 50.0f)
                        : 1.0f;
                    PlaceBlock(*bar, bx, 54.0f - barH, barW, barH);
                    ApplyBlockColor(*bar, m_dynamicSeriesName, rangeFrames[index]->index == selectedIndex);
                    bar->SetInteractive(true);
                    char valueBuffer[48];
                    std::snprintf(valueBuffer, sizeof(valueBuffer), "%g", values[index]);
                    bar->SetTooltip("Frame " + std::to_string(rangeFrames[index]->index) + ": " + valueBuffer);
                    bar->AddEventListener(UI::UIEventType::Click,
                                          [this, frameIndex = rangeFrames[index]->index](UI::UIEvent& event)
                                          { SelectChartFrame(frameIndex, (event.modifiers & UI::UIInputModifierShift) != 0u); });
                    chart->AddChild(std::move(bar));
                    bx += barW;
                }
                form.Add(std::move(chart), 54.0f);
            }
            bool sawCounter = false;
            for (const auto& counter : selected.sample.counters)
            {
                if (counter.category != module->counterCategory)
                    continue;
                sawCounter = true;
                char valueBuffer[48];
                std::snprintf(valueBuffer, sizeof(valueBuffer), "%g", counter.value);
                form.Label("dynamic/counter/" + counter.name, counter.name + "   " + valueBuffer);
            }
            if (!sawCounter)
                form.Label("dynamic-empty", "No counters in this category were recorded in the selected frame.");
        }
    }
    else
    {
        const auto entries = NLS::Base::AggregateProfilerSpansByName(selected.sample);
        const int64_t summedTotal = [&]() {
            int64_t total = 0;
            for (const auto& entry : entries)
                total += entry.totalUs;
            return total;
        }();
        size_t shown = 0u;
        for (size_t row = 0u; row < entries.size(); ++row)
        {
            const auto& entry = entries[row];
            if (!NLS::Base::ProfilerNameMatchesSearch(entry.name, m_search))
                continue;
            if (shown >= kMaxDetailRows)
            {
                form.Label("flat-truncated", "Flat list truncated for display.");
                break;
            }
            ++shown;
            const double share = summedTotal > 0 ? static_cast<double>(entry.totalUs) * 100.0 /
                static_cast<double>(summedTotal) : 0.0;
            const bool rowSelected = entry.name == selection.name && selection.spanIndex < 0;
            form.Button("flat/" + std::to_string(row),
                entry.name + "   " + Milliseconds(entry.totalUs) +
                "   Self " + Milliseconds(entry.selfUs) +
                "   " + Percent(share) +
                "   x" + std::to_string(entry.calls) +
                "   max " + Milliseconds(entry.maxUs) +
                "   threads " + std::to_string(entry.threadCount),
                [this, name = entry.name, selectedIndex] {
                    std::lock_guard lock(m_mutex);
                    m_selection = {selectedIndex, -1, name, {}, {}};
                    m_detailsChanged = true;
                }, rowSelected);
        }
        if (shown == 0u)
            form.Label("flat-empty", "No samples match the search.");
    }

    if (details.valid)
    {
        const bool instanceSelection = selection.spanIndex >= 0 && selection.frameIndex == selectedIndex;
        int64_t displayTotal = details.durationUs;
        int64_t selfTotal = details.selfUs;
        if (!instanceSelection)
        {
            // Aggregate selections describe every matching instance: totals over
            // the selected thread when the row named one, otherwise over the frame.
            const bool threadScoped = !selection.threadName.empty();
            displayTotal = threadScoped ? details.totalOnThreadUs : details.totalInFrameUs;
            const auto instances = NLS::Base::BuildProfilerSpanInstances(selected.sample);
            selfTotal = 0;
            for (size_t index = 0u; index < spans.size(); ++index)
            {
                if (spans[index].name == details.name &&
                    (!threadScoped || spans[index].threadName == selection.threadName))
                    selfTotal += instances[index].selfUs;
            }
        }
        form.Label("selected-span", "Selected: " + details.name +
            (details.threadName.empty() ? "" : " (Thread: " + details.threadName + ")"));
        form.Label("selected-detail-1", "start +" + Milliseconds(details.startOffsetUs) +
            " | total " + Milliseconds(displayTotal) +
            " | self " + Milliseconds(selfTotal) +
            " | depth " + std::to_string(details.depth));
        form.Label("selected-detail-2", Milliseconds(details.totalOnThreadUs) + " for " +
            std::to_string(details.instancesOnThread) + " instances on thread '" + details.threadName + "'" +
            " | " + Milliseconds(details.totalInFrameUs) + " for " +
            std::to_string(details.instancesInFrame) + " instances over frame" +
            (details.sourceFunction.empty() || details.sourceFunction == details.name
                ? ""
                : " | source " + details.sourceFunction));
        // Deep Profile call stack of the selected instance (or the first
        // matching instance carrying one for aggregate selections).
        const NLS::Base::ProfilerSpanSample* stackSpan = nullptr;
        if (instanceSelection && selection.spanIndex >= 0 &&
            static_cast<size_t>(selection.spanIndex) < spans.size())
        {
            stackSpan = &spans[static_cast<size_t>(selection.spanIndex)];
        }
        else
        {
            for (const auto& span : spans)
            {
                if (span.name == details.name && !span.callStack.empty() &&
                    (selection.threadName.empty() || span.threadName == selection.threadName))
                {
                    stackSpan = &span;
                    break;
                }
            }
        }
        if (stackSpan != nullptr && !stackSpan->callStack.empty())
        {
            form.Label("callstack-title", "Call Stack (Deep Profile):");
            size_t frameIndex = 0u;
            for (const auto& stackFrame : stackSpan->callStack)
            {
                if (frameIndex >= 16u)
                    break;
                std::string text = "#" + std::to_string(frameIndex) + " ";
                if (!stackFrame.symbol.empty())
                    text += stackFrame.symbol;
                else
                {
                    char addressBuffer[32];
                    std::snprintf(addressBuffer, sizeof(addressBuffer), "0x%llx",
                        static_cast<unsigned long long>(stackFrame.address));
                    text += addressBuffer;
                }
                if (!stackFrame.file.empty())
                    text += " (" + stackFrame.file + ":" + std::to_string(stackFrame.line) + ")";
                if (!stackFrame.module.empty())
                    text += " [" + stackFrame.module + "]";
                form.Label("callstack-" + std::to_string(frameIndex), text);
                ++frameIndex;
            }
        }
    }
    if (!spans.empty())
    {
        const auto& slowest = *std::max_element(spans.begin(), spans.end(), [](const auto& left, const auto& right)
                                                { return left.DurationUs() < right.DurationUs(); });
        form.Label("slowest", "Slowest scope: " + slowest.name + " on " + slowest.threadName + " - " + Milliseconds(slowest.DurationUs()));
    }
    return finishContent();
}
}
