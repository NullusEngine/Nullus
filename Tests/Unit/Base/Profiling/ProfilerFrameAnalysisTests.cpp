#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "Panels/ProfilerPanel.h"
#include "Panels/ProfilerModuleRegistry.h"
#include "Profiling/Profiler.h"
#include "Profiling/ProfilerCaptureIO.h"
#include "Profiling/ProfilerFrameAnalysis.h"
#include "Settings/EditorPrefs.h"
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/ControlGeometry.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/VisualPanel.h>

namespace
{
using namespace NLS::Base;

ProfilerSpanSample Span(std::string name, std::string thread, const uint32_t depth,
    const int64_t startUs, const int64_t endUs)
{
    ProfilerSpanSample span;
    span.name = std::move(name);
    span.sourceFunction = span.name;
    span.threadName = std::move(thread);
    span.depth = depth;
    span.startUs = startUs;
    span.endUs = endUs;
    return span;
}

ProfilerFrameSample SampleFrame()
{
    ProfilerFrameSample frame;
    // Main Thread: Outer { InnerA, InnerB{Leaf} }
    frame.spans.push_back(Span("Outer", "Main Thread", 0u, 0, 100000));
    frame.spans.push_back(Span("InnerA", "Main Thread", 1u, 10000, 40000));
    frame.spans.push_back(Span("InnerB", "Main Thread", 1u, 50000, 90000));
    frame.spans.push_back(Span("Leaf", "Main Thread", 2u, 60000, 70000));
    // A second thread reuses the Outer name so name-only aggregates must merge
    // across threads while hierarchy rows stay per-thread.
    frame.spans.push_back(Span("Outer", "Worker", 0u, 200000, 260000));
    frame.spans.push_back(Span("InnerA", "Worker", 1u, 210000, 230000));
    return frame;
}

const ProfilerHierarchyEntry* FindRow(const std::vector<ProfilerHierarchyEntry>& rows, const std::string& path)
{
    for (const auto& row : rows)
    {
        if (row.path == path)
            return &row;
    }
    return nullptr;
}

void RecordPanelScope(NLS::Editor::ProfilerPanel& panel, const char* name, const char* thread, const uint32_t depth)
{
    NLS::Base::ProfilerScopeEvent event;
    event.name = name;
    event.sourceFunction = name;
    event.threadName = thread;
    event.depth = depth;
    event.active = true;
    panel.BeginScope(event);
    panel.EndScope(event);
}

// Reconciliation can keep the parent address while removing children absent from the new declaration.
std::string ReadPlotTooltip(NLS::UI::UIElement& plot, float fraction)
{
    NLS::UI::UIEvent event;
    event.type = NLS::UI::UIEventType::PointerMove;
    event.target = event.currentTarget = &plot;
    event.position = NLS::UI::GetSurfaceOrigin(plot) + NLS::Maths::Vector2{fraction * plot.GetLayoutRect().width, 2.0f};
    plot.InvokeEventListeners(event, false);
    return plot.GetTooltip();
}

void AddRetentionMarker(NLS::UI::UIElement& element, const char* name)
{
    element.AddChild(std::make_unique<NLS::UI::UIElement>(NLS::UI::UIElementType::Panel, name));
}
}

TEST(ProfilerFrameAnalysisTest, FrameDurationIsWallClockAcrossThreads)
{
    EXPECT_EQ(ProfilerFrameDurationUs({}), 0);
    // Main ends at 100ms, Worker ends at 260ms: the frame wall is 260ms.
    EXPECT_EQ(ProfilerFrameDurationUs(SampleFrame()), 260000);
}

TEST(ProfilerFrameAnalysisTest, InstanceSelfTimeSubtractsDirectChildrenOnly)
{
    const auto frame = SampleFrame();
    const auto instances = BuildProfilerSpanInstances(frame);

    ASSERT_EQ(instances.size(), frame.spans.size());
    // Outer (Main): 100ms total, children 30ms + 40ms -> self 30ms.
    EXPECT_EQ(instances[0].parentIndex, -1);
    EXPECT_EQ(instances[0].selfUs, 30000);
    // InnerB keeps Leaf's 10ms out of its self: 40 - 10 = 30ms.
    EXPECT_EQ(instances[2].parentIndex, 0);
    EXPECT_EQ(instances[2].selfUs, 30000);
    EXPECT_EQ(instances[3].parentIndex, 2);
    EXPECT_EQ(instances[3].selfUs, 10000);
    // The worker copy of Outer nests independently of the main-thread spans.
    EXPECT_EQ(instances[4].parentIndex, -1);
    EXPECT_EQ(instances[4].selfUs, 40000);
}

TEST(ProfilerFrameAnalysisTest, RecursiveSameNameScopesKeepSeparateSelfTimes)
{
    ProfilerFrameSample frame;
    frame.spans.push_back(Span("Func", "Main Thread", 0u, 0, 100000));
    frame.spans.push_back(Span("Func", "Main Thread", 1u, 10000, 50000));

    const auto instances = BuildProfilerSpanInstances(frame);
    ASSERT_EQ(instances.size(), 2u);
    EXPECT_EQ(instances[1].parentIndex, 0);
    EXPECT_EQ(instances[1].selfUs, 40000);
    EXPECT_EQ(instances[0].selfUs, 60000);
}

TEST(ProfilerFrameAnalysisTest, AggregateByNameMergesThreadsAndSortsByTotal)
{
    const auto entries = AggregateProfilerSpansByName(SampleFrame());

    ASSERT_FALSE(entries.empty());
    EXPECT_EQ(entries[0].name, "Outer");
    EXPECT_EQ(entries[0].totalUs, 160000);
    EXPECT_EQ(entries[0].selfUs, 70000);
    EXPECT_EQ(entries[0].calls, 2u);
    EXPECT_EQ(entries[0].threadCount, 2u);
    EXPECT_EQ(entries[0].maxUs, 100000);

    const ProfilerAggregatedEntry* innerA = nullptr;
    for (const auto& entry : entries)
    {
        if (entry.name == "InnerA")
            innerA = &entry;
    }
    ASSERT_NE(innerA, nullptr);
    EXPECT_EQ(innerA->totalUs, 50000);
    EXPECT_EQ(innerA->calls, 2u);
}

TEST(ProfilerFrameAnalysisTest, HierarchyAggregatesByParentPathPerThread)
{
    const auto rows = BuildProfilerHierarchy(SampleFrame());

    ASSERT_EQ(rows.size(), 6u);
    const auto* outer = FindRow(rows, "Outer");
    ASSERT_NE(outer, nullptr);
    EXPECT_EQ(outer->threadName, "Main Thread");
    EXPECT_EQ(outer->totalUs, 100000);
    EXPECT_EQ(outer->selfUs, 30000);
    EXPECT_DOUBLE_EQ(outer->totalPercent, 100.0);
    EXPECT_DOUBLE_EQ(outer->selfPercent, 30.0);

    const auto* leaf = FindRow(rows, "Outer/InnerB/Leaf");
    ASSERT_NE(leaf, nullptr);
    EXPECT_EQ(leaf->depth, 2u);
    EXPECT_EQ(leaf->threadName, "Main Thread");

    // The worker thread's Outer is its own root row with its own percents.
    int outerRoots = 0;
    for (const auto& row : rows)
    {
        if (row.path == "Outer" && row.depth == 0u)
            ++outerRoots;
    }
    EXPECT_EQ(outerRoots, 2);
}

TEST(ProfilerFrameAnalysisTest, HierarchyChildrenOrderByTotalTime)
{
    const auto rows = BuildProfilerHierarchy(SampleFrame());
    size_t innerBAt = rows.size();
    size_t innerAAt = rows.size();
    for (size_t index = 0u; index < rows.size(); ++index)
    {
        if (rows[index].path == "Outer/InnerB")
            innerBAt = index;
        if (rows[index].path == "Outer/InnerA" && rows[index].threadName == "Main Thread")
            innerAAt = index;
    }
    ASSERT_NE(innerBAt, rows.size());
    ASSERT_NE(innerAAt, rows.size());
    // InnerB (40ms) sorts ahead of InnerA (30ms) and Leaf follows its parent.
    EXPECT_LT(innerBAt, innerAAt);
}

TEST(ProfilerFrameAnalysisTest, SearchMatchingIsCaseInsensitiveSubstring)
{
    EXPECT_TRUE(ProfilerNameMatchesSearch("RenderScene", ""));
    EXPECT_TRUE(ProfilerNameMatchesSearch("RenderScene", "render"));
    EXPECT_TRUE(ProfilerNameMatchesSearch("RenderScene", "SCENE"));
    EXPECT_FALSE(ProfilerNameMatchesSearch("RenderScene", "physics"));
}

TEST(ProfilerFrameAnalysisTest, SelectionDetailsReportThreadAndFrameTotals)
{
    const auto frame = SampleFrame();
    // Instance 3 is Leaf on Main Thread; InnerA instances are 1 (Main) and 5 (Worker).
    const auto leaf = GetProfilerSpanSelectionDetails(frame, 3u);
    ASSERT_TRUE(leaf.valid);
    EXPECT_EQ(leaf.name, "Leaf");
    EXPECT_EQ(leaf.startOffsetUs, 60000);
    EXPECT_EQ(leaf.durationUs, 10000);
    EXPECT_EQ(leaf.selfUs, 10000);
    EXPECT_EQ(leaf.totalOnThreadUs, 10000);
    EXPECT_EQ(leaf.instancesOnThread, 1u);
    EXPECT_EQ(leaf.totalInFrameUs, 10000);
    EXPECT_EQ(leaf.frameDurationUs, 260000);

    const auto innerA = GetProfilerSpanSelectionDetails(frame, 5u);
    ASSERT_TRUE(innerA.valid);
    EXPECT_EQ(innerA.threadName, "Worker");
    EXPECT_EQ(innerA.totalOnThreadUs, 20000);
    EXPECT_EQ(innerA.instancesOnThread, 1u);
    EXPECT_EQ(innerA.totalInFrameUs, 50000);
    EXPECT_EQ(innerA.instancesInFrame, 2u);

    EXPECT_FALSE(GetProfilerSpanSelectionDetails(frame, 99u).valid);
}

TEST(ProfilerFrameAnalysisTest, RawHierarchyListsEveryInstanceInStartOrder)
{
    const auto rows = BuildProfilerRawHierarchy(SampleFrame());

    ASSERT_EQ(rows.size(), 6u);
    EXPECT_EQ(rows[0].name, "Outer");
    EXPECT_EQ(rows[0].depth, 0u);
    // Start order: Outer(0) InnerA(10) InnerB(50) Leaf(60) then the worker thread.
    EXPECT_EQ(rows[1].name, "InnerA");
    EXPECT_EQ(rows[2].name, "InnerB");
    ASSERT_EQ(rows.size() > 3u ? rows[3].name : "", "Leaf");
    EXPECT_EQ(rows[3].depth, 2u);
    EXPECT_EQ(rows[3].path, "Outer/InnerB/Leaf");
    EXPECT_EQ(rows[3].startOffsetUs, 60000);
    EXPECT_EQ(rows[3].selfUs, 10000);
    EXPECT_EQ(rows[4].threadName, "Worker");
}

TEST(ProfilerFrameAnalysisTest, InvertedHierarchyRootsAtLeavesWithCallerChildren)
{
    const auto rows = BuildInvertedHierarchy(SampleFrame());

    // Leaf is a root; its chain is Leaf <- InnerB <- Outer.
    const auto* leaf = FindRow(rows, "Leaf");
    ASSERT_NE(leaf, nullptr);
    EXPECT_EQ(leaf->depth, 0u);
    EXPECT_EQ(leaf->totalUs, 10000);
    EXPECT_EQ(leaf->calls, 1u);

    const auto* innerB = FindRow(rows, "Leaf/InnerB");
    ASSERT_NE(innerB, nullptr);
    EXPECT_EQ(innerB->depth, 1u);
    EXPECT_EQ(innerB->totalUs, 10000);

    const auto* outer = FindRow(rows, "Leaf/InnerB/Outer");
    ASSERT_NE(outer, nullptr);
    EXPECT_EQ(outer->depth, 2u);
    // Deepest node carries the instance self time (Leaf itself, 10ms).
    EXPECT_EQ(outer->selfUs, 10000);

    // InnerA appears as its own root on both threads.
    size_t innerARoots = 0u;
    for (const auto& row : rows)
    {
        if (row.path == "InnerA" && row.depth == 0u)
            ++innerARoots;
    }
    EXPECT_EQ(innerARoots, 2u);
}

TEST(ProfilerFrameAnalysisTest, HierarchySortByCallsAndName)
{
    ProfilerFrameSample frame;
    frame.spans.push_back(Span("Root", "Main Thread", 0u, 0, 100000));
    frame.spans.push_back(Span("Beta", "Main Thread", 1u, 1000, 9000));
    frame.spans.push_back(Span("Beta", "Main Thread", 1u, 10000, 18000));
    frame.spans.push_back(Span("Alpha", "Main Thread", 1u, 20000, 60000));

    const auto byCalls = BuildProfilerHierarchy(frame, ProfilerHierarchySort::Calls, false);
    ASSERT_GE(byCalls.size(), 3u);
    EXPECT_EQ(byCalls[1].name, "Beta");
    EXPECT_EQ(byCalls[1].calls, 2u);
    EXPECT_EQ(byCalls[2].name, "Alpha");

    const auto byName = BuildProfilerHierarchy(frame, ProfilerHierarchySort::Name, true);
    ASSERT_GE(byName.size(), 3u);
    EXPECT_EQ(byName[1].name, "Alpha");
    EXPECT_EQ(byName[2].name, "Beta");

    const auto bySelfAsc = BuildProfilerHierarchy(frame, ProfilerHierarchySort::Self, true);
    ASSERT_GE(bySelfAsc.size(), 3u);
    EXPECT_EQ(bySelfAsc[1].name, "Beta");
}

TEST(ProfilerFrameAnalysisTest, BottleneckAndRangeSummaries)
{
    const auto frame = SampleFrame();
    const auto bottleneck = ComputeProfilerFrameBottleneck(frame);
    EXPECT_EQ(bottleneck.frameDurationUs, 260000);
    // Main-thread roots: Outer only (100ms); worker Outer is not Main role.
    EXPECT_EQ(bottleneck.mainThreadBusyUs, 100000);
    EXPECT_DOUBLE_EQ(bottleneck.mainThreadUtilization, 100000.0 / 260000.0);
    EXPECT_EQ(bottleneck.slowestSpanUs, 100000);
    EXPECT_EQ(bottleneck.slowestSpanName, "Outer");

    ProfilerFrameSample second;
    second.spans.push_back(Span("Outer", "Main Thread", 0u, 0, 50000));
    const std::vector<ProfilerFrameSample> frames{frame, second};
    const auto summary = ComputeProfilerRangeSummary(frames);
    EXPECT_EQ(summary.frameCount, 2u);
    EXPECT_EQ(summary.averageUs, 155000);
    EXPECT_EQ(summary.maxUs, 260000);
    EXPECT_EQ(summary.slowestFrameOrdinal, 0u);

    const auto top = AggregateProfilerSpansByNameRange(frames);
    ASSERT_FALSE(top.empty());
    EXPECT_EQ(top[0].name, "Outer");
    EXPECT_EQ(top[0].totalUs, 210000);
    EXPECT_EQ(top[0].calls, 3u);
}

TEST(ProfilerFrameAnalysisTest, BoxPlotQuartilesInterpolate)
{
    const auto stats = ComputeProfilerBoxPlotStats({1000, 2000, 3000, 4000, 5000, 6000, 7000, 8000});
    EXPECT_EQ(stats.count, 8u);
    EXPECT_EQ(stats.minUs, 1000);
    EXPECT_EQ(stats.maxUs, 8000);
    EXPECT_EQ(stats.medianUs, 4500);
    EXPECT_EQ(stats.q1Us, 2750);
    EXPECT_EQ(stats.q3Us, 6250);
    EXPECT_DOUBLE_EQ(stats.meanUs, 4500.0);

    const auto empty = ComputeProfilerBoxPlotStats({});
    EXPECT_EQ(empty.count, 0u);
    EXPECT_EQ(empty.medianUs, 0);
}

TEST(ProfilerPanelTest, RetainedFramesTrackAbsoluteIndicesAndNavigation)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);

    for (int frame = 0; frame < 3; ++frame)
    {
        RecordPanelScope(panel, "Outer", "Main Thread", 0u);
        RecordPanelScope(panel, "Inner", "Main Thread", 1u);
        panel.BeginProfilerFrame();
    }

    EXPECT_EQ(panel.GetRetainedFrameCount(), 3u);
    EXPECT_EQ(panel.GetFirstRetainedFrameIndex(), 0);
    EXPECT_EQ(panel.GetLastRetainedFrameIndex(), 2);
    EXPECT_TRUE(panel.IsFollowingLatestFrame());
    EXPECT_EQ(panel.GetSelectedFrameIndex(), 2);

    panel.SelectPreviousFrame();
    EXPECT_FALSE(panel.IsFollowingLatestFrame());
    EXPECT_EQ(panel.GetSelectedFrameIndex(), 1);

    panel.SelectNextFrame();
    EXPECT_TRUE(panel.IsFollowingLatestFrame());
    EXPECT_EQ(panel.GetSelectedFrameIndex(), 2);

    panel.SelectFrame(0);
    EXPECT_EQ(panel.GetSelectedFrameIndex(), 0);
    panel.SelectFrame(99);
    EXPECT_EQ(panel.GetSelectedFrameIndex(), 2);

    panel.ClearCapturedFrames();
    EXPECT_EQ(panel.GetRetainedFrameCount(), 0u);
    EXPECT_EQ(panel.GetSelectedFrameIndex(), -1);
    EXPECT_EQ(panel.GetFirstRetainedFrameIndex(), -1);
}

TEST(ProfilerPanelTest, ScopesAreIgnoredWhileRecordingIsOff)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    EXPECT_FALSE(panel.IsRecordingEnabled());

    RecordPanelScope(panel, "Outer", "Main Thread", 0u);
    panel.BeginProfilerFrame();
    EXPECT_EQ(panel.GetRetainedFrameCount(), 0u);
}

TEST(ProfilerPanelTest, ExportRetainedFramesWritesChromeTraceWithEscapedNames)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    RecordPanelScope(panel, "Odd \"Quoted\" Scope", "Main Thread", 0u);
    panel.BeginProfilerFrame();

    const auto path = std::filesystem::temp_directory_path() / "nls_profiler_panel_test_trace.json";
    ASSERT_TRUE(panel.ExportRetainedFrames(path));

    std::ifstream input(path);
    ASSERT_TRUE(input.is_open());
    std::ostringstream content;
    content << input.rdbuf();
    input.close();
    std::filesystem::remove(path);

    EXPECT_NE(content.str().find("Odd \\\"Quoted\\\" Scope"), std::string::npos);
    EXPECT_NE(content.str().find("\"displayTimeUnit\":\"ms\""), std::string::npos);
}

TEST(ProfilerPanelTest, FollowingLatestUpdatesChartAndDetailsWithoutRebuildingSearch)
{
    NLS::Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    NLS::Editor::ProfilerPanel panel("Profiler", true);
    panel.SetRecordingEnabled(true);
    RecordPanelScope(panel, "Outer", "Main Thread", 0u);
    panel.BeginProfilerFrame();

    NLS::UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.RepaintAt(1024.0f, 720.0f, 1u, snapshot));
    ASSERT_TRUE(panel.RepaintAt(1024.0f, 720.0f, 2u, snapshot));
    auto* visual = panel.GetVisualPanel();
    EXPECT_EQ(visual->GetLastFrameStats().layoutPassCount, 0u);
    auto* search = visual->GetRoot()->FindByName("toolbar/search");
    ASSERT_NE(search, nullptr);
    AddRetentionMarker(*search, "search-marker");
    auto* plot = visual->GetRoot()->FindByName("chart/measure/cpu");
    ASSERT_NE(plot, nullptr);
    EXPECT_TRUE(ReadPlotTooltip(*plot, 0.9f).starts_with("Frame 0 "));

    RecordPanelScope(panel, "Second", "Main Thread", 0u);
    panel.BeginProfilerFrame();
    ASSERT_TRUE(panel.RepaintAt(1024.0f, 720.0f, 3u, snapshot));
    auto* root = visual->GetRoot();
    EXPECT_NE(root->FindByName("search-marker"), nullptr);
    const auto* frame = root->FindByName("toolbar/frame");
    ASSERT_NE(frame, nullptr);
    EXPECT_EQ(frame->GetText(), "Frame: 1 / 1 (latest)");
    ASSERT_EQ(root->FindByName("chart/measure/cpu"), plot);
    EXPECT_TRUE(ReadPlotTooltip(*plot, 0.9f).starts_with("Frame 1 "));
    const auto* summary = root->FindByName("frame-summary");
    ASSERT_NE(summary, nullptr);
    EXPECT_TRUE(summary->GetText().starts_with("Frame 1 | scopes: 1 "));
    ASSERT_NE(root->FindByName("details/timeline-reset"), nullptr);

    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::Flat);
    ASSERT_TRUE(panel.RepaintAt(1024.0f, 720.0f, 4u, snapshot));
    EXPECT_EQ(visual->GetRoot()->FindByName("details/timeline-reset"), nullptr);
    const auto* flat = visual->GetRoot()->FindByName("flat/0");
    ASSERT_NE(flat, nullptr);
    EXPECT_TRUE(flat->GetText().starts_with("Second "));
}

TEST(ProfilerPanelTest, NewFramesExtendChartsWhilePreservingSelectedHistoryAndFlatRows)
{
    NLS::Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    NLS::Editor::ProfilerPanel panel("Profiler", true);
    panel.SetRecordingEnabled(true);
    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::Flat);
    RecordPanelScope(panel, "Pinned", "Main Thread", 0u);
    panel.BeginProfilerFrame();
    RecordPanelScope(panel, "Next", "Main Thread", 0u);
    panel.BeginProfilerFrame();
    panel.SelectFrame(0);

    NLS::UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.RepaintAt(1024.0f, 720.0f, 1u, snapshot));
    auto* root = panel.GetVisualPanel()->GetRoot();
    auto* search = root->FindByName("toolbar/search");
    auto* row = root->FindByName("flat/0");
    ASSERT_NE(search, nullptr);
    ASSERT_NE(row, nullptr);
    ASSERT_TRUE(row->GetText().starts_with("Pinned "));
    AddRetentionMarker(*search, "search-marker");
    AddRetentionMarker(*row, "flat-marker");

    RecordPanelScope(panel, "New", "Main Thread", 0u);
    panel.BeginProfilerFrame();
    ASSERT_TRUE(panel.RepaintAt(1024.0f, 720.0f, 2u, snapshot));
    root = panel.GetVisualPanel()->GetRoot();
    EXPECT_NE(root->FindByName("search-marker"), nullptr);
    row = root->FindByName("flat/0");
    ASSERT_NE(row, nullptr);
    EXPECT_NE(row->FindByName("flat-marker"), nullptr);
    EXPECT_TRUE(row->GetText().starts_with("Pinned "));
    const auto* frame = root->FindByName("toolbar/frame");
    ASSERT_NE(frame, nullptr);
    EXPECT_EQ(frame->GetText(), "Frame: 0 / 2");
    auto* plot = root->FindByName("chart/measure/cpu");
    ASSERT_NE(plot, nullptr);
    EXPECT_TRUE(ReadPlotTooltip(*plot, 0.9f).starts_with("Frame 2 "));

    panel.ClearCapturedFrames();
    ASSERT_TRUE(panel.RepaintAt(1024.0f, 720.0f, 3u, snapshot));
    root = panel.GetVisualPanel()->GetRoot();
    EXPECT_EQ(root->FindByName("flat/0"), nullptr);
    auto* cleared = dynamic_cast<NLS::UI::Shape*>(root->FindByName("chart/measure/cpu"));
    ASSERT_NE(cleared, nullptr);
    EXPECT_FALSE(cleared->HasShapes());
    EXPECT_TRUE(cleared->GetTooltip().empty());
    EXPECT_NE(root->FindByName("empty"), nullptr);
}

TEST(ProfilerPanelTest, FirstFrameEnablesNavigationAndNewCategoriesKeepTheSearchControl)
{
    auto& registry = NLS::Editor::ProfilerModuleRegistry::Instance();
    registry.ResetForTesting();
    NLS::Editor::ProfilerPanel panel("Profiler", true);
    panel.SetRecordingEnabled(true);
    NLS::UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.RepaintAt(980, 430, 1, snapshot));
    auto* root = panel.GetVisualPanel()->GetRoot();
    auto* search = dynamic_cast<NLS::UI::TextField*>(root->FindByName("toolbar/search"));
    ASSERT_NE(search, nullptr);
    AddRetentionMarker(*search, "search-marker");
    ASSERT_FALSE(root->FindByName("toolbar/save-capture")->GetStyle().enabled);

    panel.OnCounters({{"Requests", "StreamingTest", 5}});
    panel.BeginProfilerFrame();
    ASSERT_TRUE(panel.RepaintAt(980, 430, 2, snapshot));
    EXPECT_TRUE(root->FindByName("toolbar/save-capture")->GetStyle().enabled);
    ASSERT_NE(registry.Find("counter:StreamingTest"), nullptr);
    auto* charts = dynamic_cast<NLS::UI::ScrollView*>(root->FindByName("frame-chart"));
    ASSERT_NE(charts, nullptr);
    ASSERT_GT(charts->GetMaxOffset().y, 0.0f);
    charts->SetOffset(charts->GetMaxOffset());
    ASSERT_TRUE(panel.RepaintAt(980, 430, 3, snapshot));
    auto* counter = root->FindByName("chart/measure/counter:StreamingTest");
    ASSERT_NE(counter, nullptr);
    EXPECT_NE(ReadPlotTooltip(*counter, 0.5f).find("Requests"), std::string::npos);
    EXPECT_FALSE(root->FindByName("toolbar/prev-frame")->GetStyle().enabled);

    panel.SetSearchText("Requests");
    RecordPanelScope(panel, "Requests", "Main Thread", 0u);
    panel.BeginProfilerFrame();
    ASSERT_TRUE(panel.RepaintAt(980, 430, 4, snapshot));
    EXPECT_NE(root->FindByName("search-marker"), nullptr);
    EXPECT_EQ(search->GetEditBuffer(), "Requests");
    EXPECT_TRUE(root->FindByName("toolbar/prev-frame")->GetStyle().enabled);
    EXPECT_NE(root->FindByName("find-next"), nullptr);
    counter = root->FindByName("chart/measure/counter:StreamingTest");
    ASSERT_NE(counter, nullptr);
    EXPECT_TRUE(ReadPlotTooltip(*counter, 0.9f).starts_with("Frame 1 "));
    registry.ResetForTesting();
}

TEST(ProfilerPanelTest, PausedHistoryRevealsTheLatestSampleWhenScrolled)
{
    NLS::Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    NLS::Editor::ProfilerPanel panel("Profiler", true);
    panel.SetRecordingEnabled(true);
    panel.OnCounters({{"Bytes", "Memory", 3.0}});
    panel.BeginProfilerFrame();
    NLS::UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.RepaintAt(1024, 430, 1, snapshot));
    panel.OnCounters({{"Bytes", "Memory", 17.0}});
    panel.BeginProfilerFrame();
    ASSERT_TRUE(panel.RepaintAt(1024, 430, 2, snapshot));
    panel.SetRecordingEnabled(false);
    ASSERT_TRUE(panel.RepaintAt(1024, 430, 3, snapshot));
    auto* root = panel.GetVisualPanel()->GetRoot();
    auto* view = dynamic_cast<NLS::UI::ScrollView*>(root->FindByName("frame-chart"));
    ASSERT_NE(view, nullptr);
    ASSERT_GT(view->GetMaxOffset().y, 0.0f);
    view->SetOffset(view->GetMaxOffset());
    ASSERT_TRUE(panel.RepaintAt(1024, 430, 4, snapshot));
    auto* plot = root->FindByName("chart/measure/memory");
    ASSERT_NE(plot, nullptr);
    const auto tooltip = ReadPlotTooltip(*plot, 0.9f);
    EXPECT_TRUE(tooltip.starts_with("Frame 1 "));
    EXPECT_NE(tooltip.find("17"), std::string::npos);
    EXPECT_EQ(panel.GetRetainedFrameCount(), 2u);
    view->SetOffset({});
    ASSERT_TRUE(panel.RepaintAt(1024, 430, 5, snapshot));
    auto* cpu = root->FindByName("chart/measure/cpu");
    ASSERT_NE(cpu, nullptr);
    EXPECT_TRUE(ReadPlotTooltip(*cpu, 0.9f).starts_with("Frame 1 "));
}

TEST(ProfilerPanelTest, EvictedSelectionRefreshesTheOldestVisibleDetail)
{
    NLS::Editor::ProfilerPanel panel("Profiler", true);
    panel.SetRecordingEnabled(true);
    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::Flat);
    RecordPanelScope(panel, "Expired", "Main Thread", 0u);
    panel.BeginProfilerFrame();
    RecordPanelScope(panel, "Retained", "Main Thread", 0u);
    panel.BeginProfilerFrame();
    panel.SelectFrame(0);
    NLS::UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.RepaintAt(1024, 480, 1, snapshot));
    auto* root = panel.GetVisualPanel()->GetRoot();
    ASSERT_TRUE(root->FindByName("flat/0")->GetText().starts_with("Expired "));
    AddRetentionMarker(*root->FindByName("toolbar/search"), "search-marker");
    for (int i = 2; i <= 120; ++i)
    {
        RecordPanelScope(panel, "Later", "Main Thread", 0u);
        panel.BeginProfilerFrame();
    }
    ASSERT_TRUE(panel.RepaintAt(1024, 480, 2, snapshot));
    EXPECT_EQ(panel.GetSelectedFrameIndex(), 1);
    EXPECT_TRUE(root->FindByName("flat/0")->GetText().starts_with("Retained "));
    auto* oldest = root->FindByName("chart/measure/cpu");
    ASSERT_NE(oldest, nullptr);
    EXPECT_TRUE(ReadPlotTooltip(*oldest, 0.001f).starts_with("Frame 1 "));
    EXPECT_NE(root->FindByName("search-marker"), nullptr);
}

TEST(ProfilerPanelTest, TimelineHitTracksTheCurrentFrameAfterAnUpdate)
{
    NLS::Editor::ProfilerPanel panel("Profiler", true);
    panel.SetRecordingEnabled(true);
    NLS::UI::UIDrawSnapshot snapshot;
    for (const auto* name : {"First", "Second"})
    {
        ProfilerScopeEvent event;
        event.active = true;
        event.timestampUs = 1;
        event.name = name;
        event.threadName = "Main Thread";
        panel.BeginScope(event);
        panel.EndScope(event);
        panel.BeginProfilerFrame();
        ASSERT_TRUE(panel.RepaintAt(1024, 720, panel.GetRetainedFrameCount(), snapshot));
        auto* lane = panel.GetVisualPanel()->GetRoot()->FindByName("lane/Main Thread/0");
        ASSERT_NE(lane, nullptr);
        EXPECT_TRUE(ReadPlotTooltip(*lane, 0.5f).starts_with(name));
    }
    panel.SetRecordingEnabled(false);
    auto* lane = panel.GetVisualPanel()->GetRoot()->FindByName("lane/Main Thread/0");
    NLS::UI::UIEvent click;
    click.type = NLS::UI::UIEventType::Click;
    click.target = click.currentTarget = lane;
    click.position = NLS::UI::GetSurfaceOrigin(*lane) + NLS::Maths::Vector2{5, 5};
    lane->InvokeEventListeners(click, false);
    ASSERT_TRUE(panel.RepaintAt(1024, 720, 3, snapshot));
    auto* result = panel.GetVisualPanel()->GetRoot()->FindByName("selected-span");
    ASSERT_NE(result, nullptr);
    EXPECT_NE(result->GetText().find("Second"), std::string::npos);
}

TEST(ProfilerPanelTest, StatusLineStillUpdatesWhileContentIsCached)
{
    NLS::Editor::ProfilerPanel panel("Profiler", true);
    panel.SetRecordingEnabled(true);
    NLS::UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.RepaintAt(1024.0f, 720.0f, 1u, snapshot));
    auto* root = panel.GetVisualPanel()->GetRoot();
    auto* search = root->FindByName("toolbar/search");
    ASSERT_NE(search, nullptr);
    AddRetentionMarker(*search, "search-marker");
    const auto before = panel.GetSessionStats().acceptedEventCount;

    const bool wasEnabled = Profiler::IsEnabled();
    Profiler::RegisterDestination(panel);
    Profiler::SetEnabled(true);
    const auto scope = Profiler::BeginScope("Pending", __FUNCTION__);
    Profiler::EndScope(scope);
    Profiler::SetEnabled(wasEnabled);
    Profiler::UnregisterDestination(panel);

    ASSERT_EQ(panel.GetSessionStats().acceptedEventCount, before + 1u);
    ASSERT_TRUE(panel.RepaintAt(1024.0f, 720.0f, 2u, snapshot));
    root = panel.GetVisualPanel()->GetRoot();
    EXPECT_EQ(panel.GetRetainedFrameCount(), 0u);
    EXPECT_NE(root->FindByName("search-marker"), nullptr);
    const auto* label = root->FindByName("status");
    ASSERT_NE(label, nullptr);
    const auto counters = "Scopes " + std::to_string(before + 1u) + "   Dropped ";
    EXPECT_NE(label->GetText().find(counters), std::string::npos);
    EXPECT_EQ(label->GetAccessibilityLabel(), label->GetText());
    EXPECT_NE(label->GetTooltip().find(counters), std::string::npos);
}

TEST(ProfilerPanelTest, ShellUsesMinimumSizeAndToolbarLayout)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    EXPECT_FLOAT_EQ(panel.GetSpec().minSize.x, 900.0f);
    EXPECT_FLOAT_EQ(panel.GetSpec().minSize.y, 216.0f);

    panel.SetRecordingEnabled(true);
    RecordPanelScope(panel, "Outer", "Main Thread", 0u);
    panel.BeginProfilerFrame();

    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);

    std::vector<std::string> names;
    const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
        names.push_back(element.GetName());
        for (const auto& child : element.GetChildren())
            collect(*child);
    };
    collect(*content);

    const auto has = [&names](const char* name) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };
    EXPECT_TRUE(has("profiler-shell"));
    EXPECT_TRUE(has("profiler-toolbar"));
    EXPECT_TRUE(has("toolbar/record"));
    EXPECT_TRUE(has("toolbar/prev-frame"));
    EXPECT_TRUE(has("toolbar/next-frame"));
    EXPECT_TRUE(has("toolbar/current-frame"));
    EXPECT_TRUE(has("toolbar/frame"));
    EXPECT_TRUE(has("toolbar/clear"));
    EXPECT_TRUE(has("toolbar/search"));
    EXPECT_TRUE(has("toolbar/clear-on-play"));
    EXPECT_TRUE(has("toolbar/save-capture"));
    EXPECT_TRUE(has("profiler-details-toolbar"));
    EXPECT_TRUE(has("details/view-type"));
    EXPECT_TRUE(has("frame-chart-area"));
}

TEST(ProfilerPanelTest, ViewModeDefaultsToTimelineAndSwitches)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    EXPECT_EQ(panel.GetViewMode(), NLS::Editor::ProfilerPanel::ViewMode::Timeline);
    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::Hierarchy);
    EXPECT_EQ(panel.GetViewMode(), NLS::Editor::ProfilerPanel::ViewMode::Hierarchy);
    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::Flat);
    EXPECT_EQ(panel.GetViewMode(), NLS::Editor::ProfilerPanel::ViewMode::Flat);
}

TEST(ProfilerPanelTest, CaptureExportLoadRoundTripPreservesFramesThreadsAndDepths)
{
    namespace fs = std::filesystem;
    const auto path = fs::temp_directory_path() / "nls_profiler_capture_roundtrip.json";

    {
        NLS::Editor::ProfilerPanel panel("Profiler", false);
        panel.SetRecordingEnabled(true);
        for (int frame = 0; frame < 2; ++frame)
        {
            NLS::Base::ProfilerScopeEvent outer;
            outer.name = "Odd \"Quoted\" Outer";
            outer.sourceFunction = outer.name;
            outer.threadName = "Main Thread";
            outer.threadRole = NLS::Base::ProfilerThreadRole::Main;
            outer.depth = 0u;
            outer.active = true;
            NLS::Base::ProfilerScopeEvent inner = outer;
            inner.name = "Inner";
            inner.depth = 1u;
            panel.BeginScope(outer);
            panel.BeginScope(inner);
            panel.EndScope(inner);
            panel.EndScope(outer);
            RecordPanelScope(panel, "WorkerTick", "Worker", 0u);
            panel.BeginProfilerFrame();
        }
        ASSERT_TRUE(panel.ExportRetainedFrames(path));
    }

    std::ifstream input(path);
    ASSERT_TRUE(input.is_open());
    const std::string content{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    input.close();

    const auto parsed = NLS::Base::ParseChromeTraceCapture(content);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    ASSERT_EQ(parsed.frames.size(), 2u);
    ASSERT_EQ(parsed.frames[0].spans.size(), 3u);
    uint32_t maxDepth = 0u;
    bool sawQuoted = false;
    bool sawWorker = false;
    for (const auto& span : parsed.frames[0].spans)
    {
        maxDepth = (std::max)(maxDepth, span.depth);
        sawQuoted = sawQuoted || span.name == "Odd \"Quoted\" Outer";
        sawWorker = sawWorker || span.threadName == "Worker";
    }
    EXPECT_EQ(maxDepth, 1u);
    EXPECT_TRUE(sawQuoted);
    EXPECT_TRUE(sawWorker);

    NLS::Editor::ProfilerPanel loaded("Profiler", false);
    ASSERT_TRUE(loaded.LoadCaptureFile(path));
    EXPECT_EQ(loaded.GetRetainedFrameCount(), 2u);
    EXPECT_EQ(loaded.GetFirstRetainedFrameIndex(), 0);
    EXPECT_EQ(loaded.GetLastRetainedFrameIndex(), 1);
    EXPECT_TRUE(loaded.IsFollowingLatestFrame());

    std::filesystem::remove(path);
}

TEST(ProfilerPanelTest, PreferencesRestoreRoundTripsViewModeAndClearOnPlay)
{
    namespace fs = std::filesystem;
    auto& prefs = NLS::Editor::EditorPrefs::Instance();
    const auto tempPath = fs::temp_directory_path() / "nls_profiler_prefs_roundtrip.json";
    prefs.SetPath(tempPath);
    prefs.Clear();

    {
        NLS::Editor::ProfilerPanel panel("Profiler", false);
        panel.RestorePreferences();
        panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::Flat);
        panel.SetClearOnPlayEnabled(true);
    }
    {
        NLS::Editor::ProfilerPanel restored("Profiler", false);
        restored.RestorePreferences();
        EXPECT_EQ(restored.GetViewMode(), NLS::Editor::ProfilerPanel::ViewMode::Flat);
        EXPECT_TRUE(restored.IsClearOnPlayEnabled());
    }

    prefs.Clear();
    prefs.SetPath(NLS::Editor::EditorPrefs::DefaultPath());
    std::error_code ec;
    std::filesystem::remove(tempPath, ec);
}

namespace
{
void CollectTexts(const NLS::UI::UIElement& element, std::vector<std::string>& texts, std::vector<std::string>& names)
{
    names.push_back(element.GetName());
    if (const auto* button = dynamic_cast<const NLS::UI::Button*>(&element))
        texts.push_back(button->GetText());
    if (const auto* label = dynamic_cast<const NLS::UI::Label*>(&element))
        texts.push_back(label->GetText());
    for (const auto& child : element.GetChildren())
        CollectTexts(*child, texts, names);
}

bool AnyTextContains(const std::vector<std::string>& texts, const std::string& needle)
{
    return std::any_of(texts.begin(), texts.end(), [&needle](const std::string& text) {
        return text.find(needle) != std::string::npos;
    });
}

/// @brief True when any text belonging to an element named @p prefix contains @p needle.
/// @note The panel renders whole-frame summaries (the slowest scope, for instance) beside
/// the hierarchy rows, and those name a scope regardless of what the tree hides, so a
/// visibility assertion has to look at the rows only.
bool AnyRowTextContains(const NLS::UI::UIElement& element, const std::string& prefix, const std::string& needle)
{
    const std::string& name = element.GetName();
    if (name.rfind(prefix, 0u) == 0u)
    {
        if (const auto* button = dynamic_cast<const NLS::UI::Button*>(&element))
        {
            if (button->GetText().find(needle) != std::string::npos)
                return true;
        }
        if (const auto* label = dynamic_cast<const NLS::UI::Label*>(&element))
        {
            if (label->GetText().find(needle) != std::string::npos)
                return true;
        }
    }
    for (const auto& child : element.GetChildren())
    {
        if (AnyRowTextContains(*child, prefix, needle))
            return true;
    }
    return false;
}

NLS::UI::UIElement* FindByName(NLS::UI::UIElement& element, const std::string& name)
{
    if (element.GetName() == name)
        return &element;
    for (auto& child : element.GetChildren())
    {
        if (auto* found = FindByName(*child, name))
            return found;
    }
    return nullptr;
}
}

TEST(ProfilerPanelTest, TimelineViewportWheelZooms)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    RecordPanelScope(panel, "Outer", "Main Thread", 0u);
    panel.BeginProfilerFrame();

    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    auto* viewport = FindByName(*content, "timeline-viewport");
    ASSERT_NE(viewport, nullptr);
    EXPECT_TRUE(viewport->ApplyWheel(1.0));

    auto rebuilt = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(rebuilt, nullptr);
    std::vector<std::string> texts;
    std::vector<std::string> names;
    CollectTexts(*rebuilt, texts, names);
    EXPECT_TRUE(AnyTextContains(texts, "zoom=1.25"));
}

TEST(ProfilerPanelTest, HierarchyCollapseHidesChildren)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    NLS::Base::ProfilerScopeEvent outer;
    outer.name = "Outer";
    outer.sourceFunction = "Outer";
    outer.threadName = "Main Thread";
    outer.depth = 0u;
    outer.active = true;
    NLS::Base::ProfilerScopeEvent inner = outer;
    inner.name = "Inner";
    inner.depth = 1u;
    panel.BeginScope(outer);
    panel.BeginScope(inner);
    panel.EndScope(inner);
    panel.EndScope(outer);
    panel.BeginProfilerFrame();
    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::Hierarchy);

    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    std::vector<std::string> texts;
    std::vector<std::string> names;
    CollectTexts(*content, texts, names);
    ASSERT_TRUE(AnyRowTextContains(*content, "hier/", "Inner"));

    panel.ToggleHierarchyCollapsed("Main Thread", "Outer");
    EXPECT_TRUE(panel.IsHierarchyCollapsed("Main Thread", "Outer"));

    auto collapsed = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(collapsed, nullptr);
    texts.clear();
    CollectTexts(*collapsed, texts, names);
    EXPECT_FALSE(AnyRowTextContains(*collapsed, "hier/", "Inner"));
    EXPECT_TRUE(AnyRowTextContains(*collapsed, "hier/", "Outer"));
}

TEST(ProfilerFrameAnalysisTest, TimeRangeAggregationClipsSpansToRange)
{
    const auto entries = AggregateProfilerSpansInTimeRange(SampleFrame(), 15000, 55000);

    ASSERT_FALSE(entries.empty());
    EXPECT_EQ(entries[0].name, "Outer");
    // Outer (main) clipped to 15000..55000 = 40ms; worker Outer is outside.
    EXPECT_EQ(entries[0].totalUs, 40000);
    ASSERT_GE(entries.size(), 2u);
    EXPECT_EQ(entries[1].name, "InnerA");
    EXPECT_EQ(entries[1].totalUs, 25000);
}

TEST(ProfilerPanelTest, SearchNextCyclesMatchesInSelectedFrame)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    const auto scope = [&panel](const char* name, const uint32_t depth) {
        NLS::Base::ProfilerScopeEvent event;
        event.name = name;
        event.sourceFunction = name;
        event.threadName = "Main Thread";
        event.depth = depth;
        event.active = true;
        panel.BeginScope(event);
        panel.EndScope(event);
    };
    // All three names contain "e"; start order is record order here.
    scope("Outer", 0u);
    scope("Inner", 1u);
    scope("Leaf", 2u);
    panel.BeginProfilerFrame();

    panel.SetSearchText("e");
    ASSERT_TRUE(panel.FindNextSearchMatch());

    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    std::vector<std::string> texts;
    std::vector<std::string> names;
    CollectTexts(*content, texts, names);
    EXPECT_TRUE(AnyTextContains(texts, "Match 1/3"));

    ASSERT_TRUE(panel.FindNextSearchMatch());
    auto rebuilt = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(rebuilt, nullptr);
    texts.clear();
    CollectTexts(*rebuilt, texts, names);
    EXPECT_TRUE(AnyTextContains(texts, "Match 2/3"));
}

TEST(ProfilerPanelTest, HierarchyColumnOrderControlsHeaderSequence)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    RecordPanelScope(panel, "Outer", "Main Thread", 0u);
    panel.BeginProfilerFrame();
    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::Hierarchy);
    panel.SetHierarchyColumnOrder({1, 0, 2, 3, 4, 5});

    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    auto* header = FindByName(*content, "hier-header");
    ASSERT_NE(header, nullptr);
    ASSERT_FALSE(header->GetChildren().empty());
    const auto* firstButton = dynamic_cast<const NLS::UI::Button*>(header->GetChildren().front().get());
    ASSERT_NE(firstButton, nullptr);
    EXPECT_EQ(firstButton->GetText().rfind("Total", 0u), 0u);

    panel.SetHierarchyColumnOrder({0, 0, 2, 3, 4, 5});
    EXPECT_EQ(panel.GetHierarchyColumnOrder()[0], 1);
}

TEST(ProfilerPanelTest, HierarchyColumnOrderPersistsThroughPrefs)
{
    namespace fs = std::filesystem;
    auto& prefs = NLS::Editor::EditorPrefs::Instance();
    const auto tempPath = fs::temp_directory_path() / "nls_profiler_column_order.json";
    prefs.SetPath(tempPath);
    prefs.Clear();

    {
        NLS::Editor::ProfilerPanel panel("Profiler", false);
        panel.RestorePreferences();
        panel.SetHierarchyColumnOrder({5, 4, 3, 2, 1, 0});
    }
    {
        NLS::Editor::ProfilerPanel restored("Profiler", false);
        restored.RestorePreferences();
        EXPECT_EQ(restored.GetHierarchyColumnOrder(), (std::array<int, 6>{5, 4, 3, 2, 1, 0}));
    }

    prefs.Clear();
    prefs.SetPath(NLS::Editor::EditorPrefs::DefaultPath());
    std::error_code ec;
    fs::remove(tempPath, ec);
}

TEST(ProfilerPanelTest, FrameRangeFiltersBottlenecksChart)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    for (int frame = 0; frame < 3; ++frame)
    {
        RecordPanelScope(panel, "Outer", "Main Thread", 0u);
        panel.BeginProfilerFrame();
    }
    panel.SetFrameRange(0, 1);
    const auto range = panel.GetFrameRange();
    EXPECT_EQ(range.first, 0);
    EXPECT_EQ(range.second, 1);

    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::Bottlenecks);
    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    std::vector<std::string> texts;
    std::vector<std::string> names;
    CollectTexts(*content, texts, names);
    size_t bars = 0u;
    for (const auto& name : names)
    {
        if (name.rfind("bottlenecks-bar/", 0) == 0)
            ++bars;
    }
    EXPECT_EQ(bars, 2u);

    panel.ClearFrameRange();
    EXPECT_FALSE(panel.HasFrameRange());
}
