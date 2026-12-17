#include <gtest/gtest.h>

#include "Panels/FrameDebuggerPanel.h"
#include "Panels/ProfilerModuleRegistry.h"
#include "Panels/ProfilerPanel.h"
#include <UI/Controls/ControlGeometry.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/Scroller.h>
#include <UI/Controls/Toggle.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/Slider.h>
#include <UI/Core/VisualPanel.h>
#include <UI/Controls/TextField.h>
#include <UI/Documents/UITreeReconciler.h>
#include <UI/Text/UIClipboard.h>

#include <array>
#include <limits>
#include <latch>
#include <thread>

namespace
{
using namespace NLS;

void SendControlEvent(UI::UIElement& target, const UI::UIEventType type, bool shift = false)
{
    UI::UIEvent event;
    event.type = type;
    event.target = event.currentTarget = &target;
    if (shift)
        event.modifiers = UI::UIInputModifierShift;
    target.InvokeEventListeners(event, false);
}

void ClickHistory(UI::UIElement& plot, float fraction, bool extend = false)
{
    UI::UIEvent click;
    click.type = UI::UIEventType::Click;
    click.target = click.currentTarget = &plot;
    click.position = UI::GetSurfaceOrigin(plot) + Maths::Vector2{fraction * plot.GetLayoutRect().width, 5.0f};
    if (extend)
        click.modifiers = UI::UIInputModifierShift;
    plot.InvokeEventListeners(click, false);
}

class FrameBrowserTest : public testing::Test
{
protected:
    Render::FrameDebugCaptureStore& store = Render::FrameDebugCaptureStore::Instance();
    Editor::FrameDebuggerPanel panel{"Frame Debugger", true};

    void SetUp() override { store.ResetForTesting(); }
    void TearDown() override { store.ResetForTesting(); }

    void RecordDraws(size_t count)
    {
        panel.CaptureNextFrame();
        store.BeginFrameCapture(this);
        for (size_t index = 0; index < count; ++index)
        {
            Render::FrameDebugEvent draw;
            draw.type = Render::FrameDebugEventType::Draw;
            if (index == 575)
                draw.boundTextureNames = {"TerrainAlbedo"};
            store.RecordEvent(std::move(draw));
        }
        store.EndFrameCapture(this);
    }
};

TEST_F(FrameBrowserTest, EmptyRecordingClearsPreviousSelection)
{
    RecordDraws(3);
    auto content = panel.BuildContent(900, 600);
    panel.SelectEvent(2);
    RecordDraws(0);
    content = panel.BuildContent(420, 300);
    EXPECT_FALSE(panel.HasCapture());
    EXPECT_EQ(panel.GetSelectedEventIndex(), 0u);
    EXPECT_NE(content->FindByName("frame-debug-empty"), nullptr);
    EXPECT_EQ(content->FindByName("frame-debug-details"), nullptr);
}

TEST_F(FrameBrowserTest, SliderRevealsDrawBeyondOldLimitAndSearchKeepsAbsoluteIndices)
{
    RecordDraws(800);
    auto content = panel.BuildContent(900, 600);
    auto* slider = dynamic_cast<UI::Slider*>(content->FindByName("frame-debug-limit"));
    ASSERT_NE(slider, nullptr);
    auto options = slider->GetOptions();
    options.value = 576;
    slider->Synchronize(options);
    SendControlEvent(*slider, UI::UIEventType::ValueChanged);
    EXPECT_EQ(panel.GetSelectedEventIndex(), 575u);
    UI::UITreeReconciler reconciler;
    reconciler.Reconcile(*content, panel.BuildContent(900, 600), true);
    auto* scrolled = content->FindByName("frame-debug-tree");
    ASSERT_NE(scrolled, nullptr);
    EXPECT_GT(scrolled->GetScrollOffset().y, 0.0f);
    ASSERT_NE(content->FindByName("frame-debug-event/575"), nullptr);
    EXPECT_EQ(content->FindByName("frame-debug-event/0"), nullptr);
    auto* search = dynamic_cast<UI::TextField*>(content->FindByName("frame-debug-search"));
    ASSERT_NE(search, nullptr);
    search->SetText("ALBEDO");
    SendControlEvent(*search, UI::UIEventType::ValueChanged);
    content = panel.BuildContent(900, 600);
    auto* tree = content->FindByName("frame-debug-tree");
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->GetChildren().size(), 1u);
    EXPECT_EQ(tree->GetChildren().front()->GetName(), "frame-debug-event/575");
    auto* next = content->FindByName("frame-debug-next");
    ASSERT_NE(next, nullptr);
    SendControlEvent(*next, UI::UIEventType::Click);
    EXPECT_EQ(panel.GetSelectedEventIndex(), 576u);
    reconciler.Reconcile(*content, panel.BuildContent(900, 600), true);
    slider = dynamic_cast<UI::Slider*>(content->FindByName("frame-debug-limit"));
    ASSERT_NE(slider, nullptr);
    EXPECT_EQ(slider->GetValue(), 577.0);
}

TEST_F(FrameBrowserTest, ClosingDisarmsContinuousCapture)
{
    panel.SetContinuousCaptureEnabled(true);
    panel.SetOpened(false);
    EXPECT_FALSE(store.IsContinuousEnabled());
    EXPECT_FALSE(store.IsArmed());
}

TEST_F(FrameBrowserTest, ContinuousCaptureStartsAtLastEventAndKeepsSubsequentSelection)
{
    panel.SetContinuousCaptureEnabled(true);
    RecordDraws(5);
    auto content = panel.BuildContent(1024, 720);
    EXPECT_EQ(panel.GetSelectedEventIndex(), 4u);
    auto* divider = content->FindByName("frame-debug-splitter");
    ASSERT_NE(divider, nullptr);
    EXPECT_NEAR(divider->GetLayout().offsetMin.x, 337.92f, 0.01f);
    EXPECT_EQ(divider->GetLayout().size.x, 5);
    panel.SelectEvent(1);
    RecordDraws(8);
    content = panel.BuildContent(1024, 720);
    EXPECT_EQ(panel.GetSelectedEventIndex(), 1u);
    EXPECT_NE(content->FindByName("frame-debug-event/1"), nullptr);
    panel.SetContinuousCaptureEnabled(false);
}

TEST_F(FrameBrowserTest, CopyUsesAllPropertiesEvenWhenDetailsAreCollapsed)
{
    struct ScopedClipboard
    {
        UI::UIClipboard* prior = UI::UIClipboardSystem::Get();
        UI::UIInMemoryClipboard clipboard;
        ScopedClipboard() { UI::UIClipboardSystem::Set(&clipboard); }
        ~ScopedClipboard() { UI::UIClipboardSystem::Set(prior); }
    } clipboard;
    RecordDraws(600);
    auto content = panel.BuildContent(1024, 720);
    panel.SelectEvent(575);
    content = panel.BuildContent(1024, 720);
    auto* fold = content->FindByName("frame-debug-foldout/Details");
    ASSERT_NE(fold, nullptr);
    SendControlEvent(*fold, UI::UIEventType::Click);
    content = panel.BuildContent(1024, 720);
    EXPECT_EQ(content->FindByName("frame-debug-detail-type"), nullptr);
    auto* copy = content->FindByName("frame-debug-copy-event");
    ASSERT_NE(copy, nullptr);
    SendControlEvent(*copy, UI::UIEventType::Click);
    const auto event = clipboard.clipboard.GetText();
    EXPECT_NE(event.find("Event 576"), std::string::npos);
    EXPECT_NE(event.find("Event type\tDraw"), std::string::npos);
    EXPECT_NE(event.find("TerrainAlbedo"), std::string::npos);
    auto* property = content->FindByName("property/textures");
    ASSERT_NE(property, nullptr);
    SendControlEvent(*property, UI::UIEventType::Click);
    EXPECT_EQ(clipboard.clipboard.GetText(), "TerrainAlbedo");
    fold = content->FindByName("frame-debug-foldout/Details");
    ASSERT_NE(fold, nullptr);
    SendControlEvent(*fold, UI::UIEventType::Click);
    content = panel.BuildContent(420, 300);
    EXPECT_NE(content->FindByName("frame-debug-detail-type"), nullptr);
    auto* details = content->FindByName("frame-debug-details");
    ASSERT_NE(details, nullptr);
    EXPECT_GE(details->GetLayout().size.x, 200);
}

TEST(AnalysisPanelTest, FourPinnedModulesRetainOrderAcrossDisableAndReenable)
{
    auto& registry = Editor::ProfilerModuleRegistry::Instance();
    registry.ResetForTesting();
    Editor::ProfilerPanel panel("Profiler", false);
    auto content = panel.BuildContent(1024, 720);
    for (const std::string id : {"memory", "gpu", "rendering", "cpu"})
    {
        auto* pin = content->FindByName("chart/pin/" + id);
        ASSERT_NE(pin, nullptr);
        SendControlEvent(*pin, UI::UIEventType::Click);
        content = panel.BuildContent(1024, 720);
    }
    auto* fixed = content->FindByName("pinned-charts");
    ASSERT_NE(fixed, nullptr);
    ASSERT_EQ(fixed->GetChildren().size(), 4u);
    EXPECT_EQ(fixed->GetChildren().front()->GetName(), "chart/row/memory");
    auto* extra = content->FindByName("chart/pin/fileio");
    ASSERT_NE(extra, nullptr);
    EXPECT_FALSE(extra->GetStyle().enabled);
    registry.SetEnabled("gpu", false);
    content = panel.BuildContent(1024, 720);
    EXPECT_EQ(content->FindByName("chart/row/gpu"), nullptr);
    registry.SetEnabled("gpu", true);
    content = panel.BuildContent(1024, 720);
    fixed = content->FindByName("pinned-charts");
    ASSERT_NE(fixed, nullptr);
    ASSERT_EQ(fixed->GetChildren().size(), 4u);
    EXPECT_EQ(fixed->GetChildren()[1]->GetName(), "chart/row/gpu");
    auto* unpin = content->FindByName("chart/pin/gpu");
    ASSERT_NE(unpin, nullptr);
    SendControlEvent(*unpin, UI::UIEventType::Click);
    content = panel.BuildContent(1024, 720);
    extra = content->FindByName("chart/pin/fileio");
    ASSERT_NE(extra, nullptr);
    EXPECT_TRUE(extra->GetStyle().enabled);
}

TEST(AnalysisPanelTest, ModulesDropdownTogglesPinsAndConfiguresWithoutAnotherPanel)
{
    auto& registry = Editor::ProfilerModuleRegistry::Instance();
    registry.ResetForTesting();
    Editor::ProfilerPanel panel("Profiler", true);
    auto content = panel.BuildContent(900, 480);
    EXPECT_EQ(content->FindByName("details/modules"), nullptr);
    const auto click = [&](const std::string& id)
    {
        auto* button = content->FindByName(id);
        ASSERT_NE(button, nullptr) << id;
        SendControlEvent(*button, UI::UIEventType::Click);
        content = panel.BuildContent(900, 480);
    };
    const auto toggle = [&](const std::string& id)
    {
        auto* item = dynamic_cast<UI::Toggle*>(content->FindByName(id));
        ASSERT_NE(item, nullptr) << id;
        UI::UIEvent event;
        event.type = UI::UIEventType::Click;
        event.currentTarget = event.target = item;
        item->PerformDefaultAction(event);
        content = panel.BuildContent(900, 480);
    };
    click("toolbar/modules");
    ASSERT_NE(content->FindByName("modules/popup"), nullptr);
    EXPECT_FLOAT_EQ(content->FindByName("modules/popup")->GetLayout().size.x, 250);
    toggle("modules/highlights");
    EXPECT_EQ(content->FindByName("chart/highlights"), nullptr);
    toggle("modules/toggle/cpu");
    EXPECT_FALSE(registry.IsEnabled("cpu"));
    EXPECT_EQ(content->FindByName("chart/row/cpu"), nullptr);
    EXPECT_EQ(panel.GetActiveModuleId(), "gpu");
    click("modules/pin/memory");
    auto* pinned = content->FindByName("pinned-charts");
    ASSERT_NE(pinned, nullptr);
    EXPECT_NE(pinned->FindByName("chart/row/memory"), nullptr);
    click("modules/configure");
    click("modules/up/gpu");
    EXPECT_EQ(registry.Modules().front().id, "gpu");
    const auto edit = [&](const std::string& id, const std::string& value)
    {
        auto* field = dynamic_cast<UI::TextField*>(content->FindByName(id));
        ASSERT_NE(field, nullptr);
        field->SetText(value);
        SendControlEvent(*field, UI::UIEventType::ValueChanged);
    };
    edit("modules/name", "Custom stats");
    edit("modules/category", "UI");
    content = panel.BuildContent(900, 480);
    click("modules/add");
    const auto added = panel.GetActiveModuleId();
    ASSERT_NE(registry.Find(added), nullptr);
    EXPECT_TRUE(registry.Find(added)->dynamic);
    click("modules/restore");
    click("modules/cancel");
    ASSERT_NE(registry.Find(added), nullptr);
    click("modules/configure");
    click("modules/remove/" + added);
    EXPECT_EQ(registry.Find(added), nullptr);
    click("modules/done");
    click("modules/restore");
    click("modules/confirm");
    EXPECT_EQ(content->FindByName("modules/popup"), nullptr);
    EXPECT_NE(content->FindByName("chart/highlights"), nullptr);
    EXPECT_TRUE(registry.IsEnabled("cpu"));
    EXPECT_EQ(panel.GetActiveModuleId(), "cpu");
    registry.ResetForTesting();
}

TEST(AnalysisPanelTest, ModulesMenuFitsShortPanelAndDismissesOnEscapeOrOutsidePress)
{
    Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    Editor::ProfilerPanel panel("Profiler", true);
    auto content = panel.BuildContent(900, 216);
    float previousEnd = 0;
    for (const std::string control : {"modules", "captures", "record", "prev-frame", "next-frame", "current-frame", "frame", "clear", "search", "clear-on-play", "load-capture", "save-capture"})
    {
        const auto* element = content->FindByName("toolbar/" + control);
        ASSERT_NE(element, nullptr);
        const auto& bounds = element->GetLayout();
        EXPECT_GE(bounds.offsetMin.x, previousEnd) << control;
        previousEnd = bounds.offsetMin.x + bounds.size.x;
        EXPECT_LE(previousEnd, 900) << control;
    }
    auto* opener = content->FindByName("toolbar/modules");
    ASSERT_NE(opener, nullptr);
    SendControlEvent(*opener, UI::UIEventType::Click);
    content = panel.BuildContent(900, 216);
    auto* bar = dynamic_cast<UI::Scroller*>(content->FindByName("modules/scrollbar"));
    ASSERT_TRUE(bar && bar->IsVisible());
    auto* popup = content->FindByName("modules/popup");
    ASSERT_NE(popup, nullptr);
    EXPECT_LE(popup->GetLayout().offsetMin.y + popup->GetLayout().size.y, 216.0f);
    UI::UIEvent key;
    key.type = UI::UIEventType::KeyDown;
    key.keyCode = 27;
    key.currentTarget = key.target = content.get();
    content->InvokeEventListeners(key, true);
    EXPECT_TRUE(key.defaultPrevented);
    content = panel.BuildContent(900, 216);
    EXPECT_EQ(content->FindByName("modules/popup"), nullptr);
    opener = content->FindByName("toolbar/modules");
    ASSERT_NE(opener, nullptr);
    SendControlEvent(*opener, UI::UIEventType::Click);
    content = panel.BuildContent(900, 216);
    auto* backdrop = content->FindByName("modules/backdrop");
    ASSERT_NE(backdrop, nullptr);
    SendControlEvent(*backdrop, UI::UIEventType::PointerDown);
    content = panel.BuildContent(900, 216);
    EXPECT_EQ(content->FindByName("modules/popup"), nullptr);
}

TEST(AnalysisPanelTest, ScrollbarsFollowLiveContentAndKeepTimelinePanAcrossRebuilds)
{
    Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    Editor::ProfilerPanel panel("Profiler", true);
    panel.SetRecordingEnabled(true);
    Base::ProfilerScopeEvent scope;
    scope.active = true;
    scope.timestampUs = 1;
    scope.name = "Scene";
    for (int i = 0; i < 12; ++i)
    {
        scope.threadName = "Worker " + std::to_string(i);
        panel.BeginScope(scope);
        panel.EndScope(scope);
    }
    panel.BeginProfilerFrame();
    UI::VisualPanel view;
    view.SetStyleSheet(Editor::GetEditorNSSTheme());
    UI::UIDrawSnapshot snapshot;
    const auto paint = [&](uint64_t serial)
    {
        view.SetRoot(panel.BuildContent(980, 430), true);
        view.SetSettings({980, 430, 1, serial});
        ASSERT_TRUE(view.BuildFrame(snapshot));
    };
    paint(1);
    const auto findBar = [&](const char* id)
    { return dynamic_cast<UI::Scroller*>(view.GetRoot()->FindByName(id)); };
    auto* charts = findBar("chart/scrollbar");
    auto* details = findBar("details/scrollbar");
    ASSERT_TRUE(charts && charts->IsVisible() && details && details->IsVisible());
    EXPECT_LT(charts->GetPageSize(), 1);
    EXPECT_EQ(findBar("timeline/scrollbar"), nullptr);
    auto* chartView = charts->GetBoundScrollView();
    ASSERT_NE(chartView, nullptr);
    EXPECT_TRUE(chartView->OnWheel(12).changed);
    EXPECT_GT(charts->GetValue(), 0);
    const float chartPosition = charts->GetValue();
    UI::UIEvent event;
    event.type = UI::UIEventType::PointerDown;
    event.position = UI::GetSurfaceOrigin(*details) + Maths::Vector2{5, 20};
    details->OnDefaultAction(event);
    EXPECT_TRUE(event.requestPointerCapture);
    event.type = UI::UIEventType::PointerMove;
    event.position.y += 64;
    details->OnDefaultAction(event);
    event.type = UI::UIEventType::PointerUp;
    details->OnDefaultAction(event);
    const float detailPosition = details->GetValue();
    EXPECT_GT(detailPosition, 0);
    EXPECT_GT(details->GetBoundScrollView()->GetScrollOffset().y, 0);
    paint(2);
    ASSERT_EQ(charts, findBar("chart/scrollbar"));
    ASSERT_EQ(details, findBar("details/scrollbar"));
    EXPECT_FLOAT_EQ(charts->GetValue(), chartPosition);
    EXPECT_FLOAT_EQ(details->GetValue(), detailPosition);
    auto* zoom = view.GetRoot()->FindByName("details/zoom-in");
    ASSERT_NE(zoom, nullptr);
    SendControlEvent(*zoom, UI::UIEventType::Click);
    paint(3);
    auto* horizontal = findBar("timeline/scrollbar");
    ASSERT_TRUE(horizontal && horizontal->IsVisible());
    EXPECT_EQ(horizontal->GetDirection(), UI::UISliderDirection::Horizontal);
    EXPECT_NEAR(horizontal->GetPageSize(), 0.8f, 0.01f);
    horizontal->SetFieldValue(0.75f);
    paint(4);
    ASSERT_EQ(horizontal, findBar("timeline/scrollbar"));
    EXPECT_NEAR(horizontal->GetValue(), 0.75f, 0.001f);
    auto* reset = view.GetRoot()->FindByName("details/timeline-reset");
    ASSERT_NE(reset, nullptr);
    SendControlEvent(*reset, UI::UIEventType::Click);
    panel.ClearCapturedFrames();
    paint(5);
    EXPECT_EQ(findBar("timeline/scrollbar"), nullptr);
    EXPECT_FALSE(findBar("details/scrollbar")->IsVisible());
    EXPECT_TRUE(findBar("chart/scrollbar")->IsVisible());
}

TEST(AnalysisPanelTest, CapturePaneKeepsTimelineControlsWithinNarrowToolbar)
{
    Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    panel.OnCounters({{"Batches Count", "Render", 3.0}});
    panel.BeginProfilerFrame();
    auto content = panel.BuildContent(900, 400);
    auto* toggle = content->FindByName("toolbar/captures");
    ASSERT_NE(toggle, nullptr);
    SendControlEvent(*toggle, UI::UIEventType::Click);
    content = panel.BuildContent(900, 400);
    ASSERT_NE(content->FindByName("captures/search"), nullptr);
    auto* pane = content->FindByName("captures-pane");
    ASSERT_NE(pane, nullptr);
    EXPECT_EQ(pane->GetLayout().size.x, 270);
    float end = 0;
    for (const std::string control : {"view-type", "zoom-in", "zoom-out", "timeline-reset", "pan-left", "pan-right", "deep-profile"})
    {
        auto* item = content->FindByName("details/" + control);
        ASSERT_NE(item, nullptr);
        EXPECT_GE(item->GetLayout().offsetMin.x, end);
        end = item->GetLayout().offsetMin.x + item->GetLayout().size.x;
    }
}

TEST(AnalysisPanelTest, ChartSplitterResizesWithoutMovingSelectedFrame)
{
    Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    panel.OnCounters({{"Batches Count", "Render", 3.0}});
    panel.BeginProfilerFrame();
    auto content = panel.BuildContent(1024, 720);
    auto* split = content->FindByName("chart/main-resizer");
    ASSERT_NE(split, nullptr);
    UI::UIEvent e;
    e.type = UI::UIEventType::PointerDown;
    e.target = e.currentTarget = split;
    e.position = {100, 200};
    split->InvokeEventListeners(e, false);
    EXPECT_TRUE(e.requestPointerCapture);
    e.type = UI::UIEventType::PointerMove;
    e.position.y += 48;
    split->InvokeEventListeners(e, false);
    e.type = UI::UIEventType::PointerUp;
    split->InvokeEventListeners(e, false);
    content = panel.BuildContent(1024, 720);
    auto* chart = content->FindByName("frame-chart");
    ASSERT_NE(chart, nullptr);
    EXPECT_FLOAT_EQ(chart->GetLayout().size.y, 156);
    EXPECT_EQ(panel.GetSelectedFrameIndex(), 0);
    auto* toolbar = content->FindByName("profiler-toolbar");
    ASSERT_NE(toolbar, nullptr);
    EXPECT_EQ(toolbar->GetLayout().size.y, 23);
    auto* column = content->FindByName("chart/measure/rendering");
    ASSERT_NE(column, nullptr);
    EXPECT_EQ(column->GetLayout().offsetMin.x, 180);
}

TEST(AnalysisPanelTest, FrameCaptureOrdersSubmissionsAndSplicesChildCommands)
{
    using namespace NLS::Render;
    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();
    store.ArmNextFrame(true);
    int parent, child, compute, abandoned;
    store.BeginFrameCapture(&abandoned);
    store.EndFrameCapture(&abandoned);
    EXPECT_FALSE(store.HasCapturedFrame());
    const auto frame = store.BeginSubmission(77);
    ASSERT_NE(frame, 0u);
    const auto record = [&](const void* owner, FrameDebugEventType type, FrameReplayKind kind)
    {
        store.BeginFrameCapture(owner);
        FrameDebugEvent event;
        event.type = type;
        store.RecordEvent(event);
        FrameReplayCommand command;
        command.kind = kind;
        store.AppendReplayCommand(command);
        store.EndFrameCapture(owner);
    };
    record(&abandoned, FrameDebugEventType::CopyTexture, FrameReplayKind::CopyTexture);
    store.DiscardCapture(&abandoned);
    record(&child, FrameDebugEventType::Draw, FrameReplayKind::Draw);
    store.BeginFrameCapture(&parent);
    FrameDebugEvent event;
    event.type = FrameDebugEventType::BeginRenderPass;
    store.RecordEvent(event);
    FrameReplayCommand begin;
    begin.kind = FrameReplayKind::PassBegin;
    store.AppendReplayCommand(begin);
    store.ExecuteChild(&parent, &child);
    event.type = FrameDebugEventType::EndRenderPass;
    store.RecordEvent(event);
    FrameReplayCommand end;
    end.kind = FrameReplayKind::PassEnd;
    store.AppendReplayCommand(end);
    store.EndFrameCapture(&parent);
    record(&compute, FrameDebugEventType::Dispatch, FrameReplayKind::Dispatch);
    store.SubmitRecording(frame, &compute, QueueType::Compute);
    store.SubmitRecording(frame, &parent, QueueType::Graphics);
    EXPECT_FALSE(store.HasCapturedFrame());
    store.EndSubmission(frame, true);
    std::vector<FrameReplayCommand> commands;
    const auto events = store.TakeCapturedFrame(&commands);
    ASSERT_EQ(events.size(), 4u);
    ASSERT_EQ(commands.size(), 4u);
    EXPECT_EQ(events[0].type, FrameDebugEventType::Dispatch);
    EXPECT_EQ(events[0].queue, QueueType::Compute);
    EXPECT_EQ(events[2].type, FrameDebugEventType::Draw);
    EXPECT_EQ(events[2].commandBufferIndex, 1u);
    for (size_t i = 0; i < events.size(); ++i)
    {
        EXPECT_EQ(events[i].frameId, 77u);
        EXPECT_EQ(commands[i].eventIndex, i);
    }
    EXPECT_FALSE(store.IsArmed());
    store.ResetForTesting();
}

TEST(AnalysisPanelTest, ConcurrentRecordersKeepIndependentMetadataUntilSubmission)
{
    using namespace NLS::Render;
    auto& store = FrameDebugCaptureStore::Instance();
    store.ResetForTesting();
    store.ArmNextFrame(true);
    const auto token = store.BeginSubmission(43);
    int graphics, compute;
    std::latch graphicsOpen(1), computeClosed(1);
    std::thread producer([&]
                         {
        store.BeginFrameCapture(&graphics);
        FrameDebugEvent draw;
        draw.type = FrameDebugEventType::DrawIndexed;
        store.RecordEvent(draw);
        graphicsOpen.count_down();
        computeClosed.wait();
        FrameDebugResourceInfo info;
        info.materialName = "Opaque";
        store.AnnotateLastEvent(info);
        FrameReplayCommand replay;
        replay.kind = FrameReplayKind::Draw;
        store.AppendReplayCommand(replay);
        store.EndFrameCapture(&graphics); });
    graphicsOpen.wait();
    store.BeginFrameCapture(&compute);
    FrameDebugEvent dispatch;
    dispatch.type = FrameDebugEventType::Dispatch;
    store.RecordEvent(dispatch);
    FrameReplayCommand replay;
    replay.kind = FrameReplayKind::Dispatch;
    store.AppendReplayCommand(replay);
    store.EndFrameCapture(&compute);
    computeClosed.count_down();
    producer.join();
    store.SubmitRecording(token, &graphics, QueueType::Graphics);
    store.SubmitRecording(token, &compute, QueueType::Compute);
    store.EndSubmission(token, true);
    std::vector<FrameReplayCommand> stream;
    const auto events = store.TakeCapturedFrame(&stream);
    ASSERT_EQ(events.size(), 2u);
    ASSERT_EQ(stream.size(), 2u);
    EXPECT_EQ(events[0].materialName, "Opaque");
    EXPECT_TRUE(events[1].materialName.empty());
    EXPECT_EQ(events[1].commandBufferIndex, 1u);
    EXPECT_EQ(events[1].queue, QueueType::Compute);
    EXPECT_EQ(stream[0].kind, FrameReplayKind::Draw);
    EXPECT_EQ(stream[1].eventIndex, 1u);
    store.ResetForTesting();
}

TEST(AnalysisPanelTest, FailedFrameNeverPublishesPartialRecordings)
{
    auto& store = Render::FrameDebugCaptureStore::Instance();
    store.ResetForTesting();
    store.ArmNextFrame(true);
    const auto frame = store.BeginSubmission(88);
    store.BeginFrameCapture(&store);
    store.RecordEvent({});
    store.EndFrameCapture(&store);
    store.SubmitRecording(frame, &store, Render::QueueType::Graphics);
    store.EndSubmission(frame, false);
    EXPECT_TRUE(store.IsArmed());
    EXPECT_FALSE(store.HasCapturedFrame());
    const auto next = store.BeginSubmission(89);
    EXPECT_NE(next, frame);
    store.EndSubmission(frame, true);
    EXPECT_TRUE(store.IsCollectingSubmission());
    store.EndSubmission(next, false);
    store.ResetForTesting();
}

TEST(AnalysisPanelTest, ChannelMaskAndLevelsAreAppliedToOriginalSamples)
{
    Editor::FrameDebugPixels pixels;
    pixels.width = 1;
    pixels.height = 1;
    pixels.samples.push_back({0.25f, 0.5f, 0.75f, 0.0f});
    EXPECT_EQ(pixels.Display(7, 0.25f, 0.75f), (std::vector<uint8_t>{0, 128, 255, 255}));
    EXPECT_EQ(pixels.Display(8, 0, 1), (std::vector<uint8_t>{0, 0, 0, 255}));
    EXPECT_EQ(pixels.Display(2, 0, 1), (std::vector<uint8_t>{128, 128, 128, 255}));
    EXPECT_TRUE(pixels.Display(7, 0.5f, 0.5f).empty());
    EXPECT_FLOAT_EQ(pixels.samples.front()[0], 0.25f);
}

TEST(AnalysisPanelTest, ReflectedUniformHonorsOffsetsStridesAndTruncation)
{
    std::array<float, 9> data{0, 1, 2, 3, 0, 4, 5, 6, 0};
    Render::ShaderCBufferMemberDesc field;
    field.type = Render::UniformType::UNIFORM_FLOAT_VEC3;
    field.byteOffset = 4;
    field.byteSize = 28;
    field.arraySize = 2;
    const auto bytes = std::as_bytes(std::span(data));
    EXPECT_EQ(Editor::DecodeFrameDebugUniform(bytes, field), "1, 2, 3 | 4, 5, 6");
    field.byteSize = 24;
    EXPECT_EQ(Editor::DecodeFrameDebugUniform(bytes, field), "Out of range");
    field.byteOffset = UINT32_MAX;
    EXPECT_EQ(Editor::DecodeFrameDebugUniform(bytes, field), "Out of range");
}

TEST(AnalysisPanelTest, MeasuredCategoriesAreDiscoverableWithoutManualRegistration)
{
    auto& registry = Editor::ProfilerModuleRegistry::Instance();
    registry.ResetForTesting();
    Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    panel.OnCounters({{"Voices", "Audio", 3}, {"Bodies", "Physics 2D", 8}});
    panel.BeginProfilerFrame();
    auto content = panel.BuildContent(1024, 720);
    ASSERT_NE(content->FindByName("chart/module/counter:Audio"), nullptr);
    ASSERT_NE(content->FindByName("chart/module/counter:Physics 2D"), nullptr);
    const size_t count = registry.Modules().size();
    content = panel.BuildContent(1024, 720);
    EXPECT_EQ(registry.Modules().size(), count);
    registry.ResetForTesting();
}

TEST(AnalysisPanelTest, ModuleClicksAndRangeFollowTheSameFrame)
{
    Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    for (int i = 0; i < 4; ++i)
    {
        panel.OnCounters({{"Batches Count", "Render", static_cast<double>(i)}});
        panel.BeginProfilerFrame();
    }
    UI::VisualPanel surface;
    surface.SetRoot(panel.BuildContent(1000, 650));
    surface.SetSettings({1000, 650, 1, 1});
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(surface.BuildFrame(snapshot));
    auto* content = surface.GetRoot();
    auto* gpu = dynamic_cast<UI::Shape*>(content->FindByName("chart/measure/gpu"));
    ASSERT_NE(gpu, nullptr);
    EXPECT_FALSE(gpu->HasShapes());
    auto* rendering = dynamic_cast<UI::Shape*>(content->FindByName("chart/measure/rendering"));
    ASSERT_NE(rendering, nullptr);
    EXPECT_TRUE(rendering->HasShapes());
    ClickHistory(*rendering, 0.375f);
    EXPECT_EQ(panel.GetSelectedFrameIndex(), 1);
    EXPECT_EQ(panel.GetActiveModuleId(), "rendering");
    EXPECT_FALSE(panel.HasFrameRange());
    auto* cpu = content->FindByName("chart/measure/cpu");
    ASSERT_NE(cpu, nullptr);
    ClickHistory(*cpu, 0.875f, true);
    EXPECT_EQ(panel.GetFrameRange(), std::make_pair(int64_t{1}, int64_t{3}));
    EXPECT_EQ(panel.GetViewMode(), Editor::ProfilerPanel::ViewMode::Timeline);
    for (int i = 0; i < 118; ++i)
    {
        panel.OnCounters({{"Batches Count", "Render", 2.0}});
        panel.BeginProfilerFrame();
    }
    EXPECT_EQ(panel.GetFrameRange().first, panel.GetFirstRetainedFrameIndex());
    panel.ClearCapturedFrames();
    EXPECT_FALSE(panel.HasFrameRange());
}

TEST(AnalysisPanelTest, ThreadStackCombinesParallelWorkWithoutCountingNestedScopesTwice)
{
    using Role = Base::ProfilerThreadRole;
    Base::ProfilerFrameSample frame;
    frame.spans.push_back({"Inner", "", "Main", Role::Main, 1, 3000, 6000});
    frame.spans.push_back({"Outer", "", "Main", Role::Main, 0, 1000, 9000});
    frame.spans.push_back({"Next", "", "Main", Role::Main, 0, 8000, 12000});
    frame.spans.push_back({"Work", "", "Worker A", Role::Job, 0, 1000, 4000});
    frame.spans.push_back({"Work", "", "Worker B", Role::Job, 0, 1000, 5000});
    std::map<std::string, int64_t> busy;
    const auto sample = Editor::ProfilerChartSample::Measure(42, frame, {}, &busy);
    EXPECT_EQ(busy.at("Main"), 11000);
    EXPECT_EQ(busy.at("Worker A"), 3000);
    EXPECT_EQ(busy.at("Worker B"), 4000);
    ASSERT_EQ(sample.threadTimeMs.size(), 2u);
    EXPECT_DOUBLE_EQ(sample.threadTimeMs.at(Role::Main), 11.0);
    EXPECT_DOUBLE_EQ(sample.threadTimeMs.at(Role::Job), 7.0);
    EXPECT_EQ(sample.cpuMs, 11.0);
}

TEST(AnalysisPanelTest, PinnedChartAtMinimumHeightLeavesSpaceForDetails)
{
    Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    panel.OnCounters({{"Batches Count", "Render", 3}});
    panel.BeginProfilerFrame();
    auto content = panel.BuildContent(900, 216);
    auto* pin = content->FindByName("chart/pin/cpu");
    ASSERT_NE(pin, nullptr);
    SendControlEvent(*pin, UI::UIEventType::Click);
    content = panel.BuildContent(900, 216);
    auto* pinned = content->FindByName("pinned-charts");
    auto* chart = content->FindByName("frame-chart");
    auto* toolbar = content->FindByName("profiler-details-toolbar");
    auto* status = content->FindByName("profiler-status");
    ASSERT_TRUE(pinned && chart && toolbar && status);
    EXPECT_GT(pinned->GetLayout().size.y, 0);
    EXPECT_LE(pinned->GetLayout().offsetMin.y + pinned->GetLayout().size.y, chart->GetLayout().offsetMin.y);
    EXPECT_GE(status->GetLayout().offsetMin.y - toolbar->GetLayout().offsetMin.y - toolbar->GetLayout().size.y, 20);
}

TEST(AnalysisPanelTest, HighlightTrackUsesBudgetAndRetainsColumnAlignment)
{
    Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    panel.OnResolvedGpuSpan({"Opaque", "graphics", 0, 1000, 22000});
    panel.BeginProfilerFrame();
    panel.OnCounters({{"Batches", "Render", 3}});
    panel.BeginProfilerFrame();
    auto content = panel.BuildContent(1024, 720);
    auto* gpu = dynamic_cast<UI::Shape*>(content->FindByName("highlights/plot/GPU"));
    auto* target = dynamic_cast<UI::Dropdown*>(content->FindByName("highlights/target"));
    ASSERT_NE(gpu, nullptr);
    ASSERT_NE(target, nullptr);
    EXPECT_EQ(target->GetItems().size(), 5u);
    EXPECT_EQ(gpu->GetShapePrimitiveCount(), 4u);
    auto* regular = content->FindByName("chart/cursor/gpu");
    auto* summary = content->FindByName("chart/cursor/highlights");
    ASSERT_NE(regular, nullptr);
    ASSERT_NE(summary, nullptr);
    EXPECT_FLOAT_EQ(regular->GetLayout().offsetMin.x, summary->GetLayout().offsetMin.x);
    target->SetDropdownSelected(0);
    SendControlEvent(*target, UI::UIEventType::ValueChanged);
    content = panel.BuildContent(1024, 720);
    UI::VisualPanel surface;
    surface.SetRoot(std::move(content));
    surface.SetSettings({1024, 720, 1, 1});
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(surface.BuildFrame(snapshot));
    gpu = dynamic_cast<UI::Shape*>(surface.GetRoot()->FindByName("highlights/plot/GPU"));
    ASSERT_NE(gpu, nullptr);
    const auto origin = UI::GetSurfaceOrigin(*gpu);
    const auto hasRed = [&](float x, float red)
    {
        return std::any_of(snapshot.vertices.begin(), snapshot.vertices.end(), [&](const auto& vertex)
                           { return std::abs(vertex.position[0] - x) < 0.1f && std::abs(vertex.position[1] - origin.y) < 0.1f && std::abs(vertex.color[0] - red) < 0.002f; });
    };
    EXPECT_TRUE(hasRed(origin.x, 0.20f));
    EXPECT_TRUE(hasRed(origin.x + gpu->GetLayoutRect().width, 0.078f));
    ClickHistory(*gpu, 0.25f);
    EXPECT_EQ(panel.GetSelectedFrameIndex(), 0);
    EXPECT_EQ(panel.GetViewMode(), Editor::ProfilerPanel::ViewMode::Bottlenecks);
}

TEST(AnalysisPanelTest, ThemedPanelPaintsHighlightsGridAndThreadSeries)
{
    Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    Base::ProfilerScopeEvent marker;
    marker.name = "Scene update";
    marker.threadName = "Main Thread";
    marker.threadRole = Base::ProfilerThreadRole::Main;
    marker.timestampUs = 1;
    marker.active = true;
    panel.BeginScope(marker);
    panel.EndScope(marker);
    panel.BeginProfilerFrame();
    UI::VisualPanel view;
    view.SetStyleSheet(Editor::GetEditorNSSTheme());
    view.SetSettings({1024, 720, 1, 1u});
    view.SetRoot(panel.BuildContent(1024, 720), true);
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(view.BuildFrame(snapshot));
    ASSERT_FALSE(snapshot.vertices.empty());
    const auto hasColor = [&](float red, float green)
    {
        return std::any_of(snapshot.vertices.begin(), snapshot.vertices.end(), [&](const auto& v)
                           { return std::abs(v.color[0] - red) < 0.002f && std::abs(v.color[1] - green) < 0.002f && v.color[3] > 0; });
    };
    EXPECT_TRUE(hasColor(0.929f, 0.337f));
    EXPECT_TRUE(hasColor(0.45f, 0.73f));
    auto* layer = dynamic_cast<UI::Shape*>(view.GetRoot()->FindByName("chart/measure/cpu"));
    ASSERT_NE(layer, nullptr);
    EXPECT_GE(layer->GetShapePrimitiveCount(), 4u);
    auto* legend = view.GetRoot()->FindByName("chart/thread/Main Thread");
    ASSERT_NE(legend, nullptr);
    SendControlEvent(*legend, UI::UIEventType::Click);
    view.SetRoot(panel.BuildContent(1024, 720), true);
    view.SetSettings({1024, 720, 1, 2u});
    ASSERT_TRUE(view.BuildFrame(snapshot));
    layer = dynamic_cast<UI::Shape*>(view.GetRoot()->FindByName("chart/measure/cpu"));
    ASSERT_NE(layer, nullptr);
    EXPECT_FALSE(layer->HasShapes());
}

TEST(AnalysisPanelTest, ChartWindowsUseResolvedTimeAndPreserveCounterGaps)
{
    Base::ProfilerFrameSample frame;
    frame.spans.push_back({"A", "", "Main", Base::ProfilerThreadRole::Main, 0, 1000, 4500});
    frame.counters = {{"B", "Render", -5.0}, {"A", "Render", std::numeric_limits<double>::infinity()}};
    const std::array history{
        Editor::ProfilerChartSample::Measure(9, frame, frame.spans),
        Editor::ProfilerChartSample::Measure(10, {}, {})};
    const std::array<Editor::ProfilerChartReference, 2> summaries{history[0], history[1]};
    const auto gpu = Editor::ProfilerChartSeries::Build(summaries, "gpu", "", "");
    ASSERT_EQ(gpu.values.size(), 2u);
    EXPECT_EQ(gpu.values[0], 3.5);
    EXPECT_FALSE(gpu.values[1].has_value());
    const auto series = Editor::ProfilerChartSeries::Build(summaries, "rendering", "Render", "");
    EXPECT_EQ(series.name, "B");
    EXPECT_EQ(series.low, -5.0);
    EXPECT_EQ(series.high, 0.0);
    EXPECT_FALSE(series.values[1].has_value());
}
} // namespace
