#include "Core/PanelsManager.h"
#include "Icons/Generated/IconIds.generated.h"
#include "UI/EditorFloatingWindowChrome.h"
#include "UI/EditorUiScale.h"
#include "UI/EditorViewHost.h"

#include <UI/Controls/NumericFieldDragger.h>
#include <UI/Core/UIElement.h>
#include <UI/Panels/Panel.h>
#include <UI/Panels/DockLayoutPersistence.h>
#include <UI/Rendering/UIDrawSnapshot.h>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace NLS::Editor
{
namespace
{
class CursorPanel final : public UI::Panel
{
public:
    explicit CursorPanel(const std::string& identity)
        : UI::Panel([&]
                    {
            UI::PanelSpec spec;
            spec.name = identity;
            spec.identity = identity;
            spec.dock = UI::EPanelDock::Center;
            return spec; }())
    {
    }

    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override
    {
        auto field = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "axis");
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.size = {width, height};
        field->SetLayout(layout);
        auto style = field->GetStyle();
        style.cursor = UI::UICursor::NumericDrag;
        field->SetStyle(style);
        drag.Bind(*field, value, {}, [this](const UI::NumericValue& next)
                  { value = std::get<int32_t>(next); });
        auto editor = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "value");
        layout.offsetMin.x = width - 100.0f;
        layout.size.x = 100.0f;
        editor->SetLayout(layout);
        style.cursor = UI::UICursor::Text;
        editor->SetStyle(style);
        editor->SetInteractive(true);
        field->AddChild(std::move(editor));
        return field;
    }

    UI::NumericFieldDragger drag;
    int32_t value = 0;
};

class QuietPanel final : public UI::Panel
{
public:
    explicit QuietPanel(const std::string& identity)
        : UI::Panel(MakeSpec(identity))
    {
    }

private:
    static UI::PanelSpec MakeSpec(const std::string& identity)
    {
        UI::PanelSpec spec;
        spec.name = identity;
        spec.identity = identity;
        spec.dock = UI::EPanelDock::Center;
        return spec;
    }
};

class HookPanel final : public UI::Panel
{
public:
    explicit HookPanel(const std::string& identity)
        : UI::Panel(MakeSpec(identity))
    {
    }

    void OnTabDragging() override { ++dragging; }
    void OnAddedAsTab() override { ++added; }
    void OnBeforeRemovedAsTab() override { ++removed; }
    void OnTabDetached() override { ++detached; }
    void OnTabNewWindow() override { ++newWindows; }

    int dragging = 0;
    int added = 0;
    int removed = 0;
    int detached = 0;
    int newWindows = 0;

private:
    static UI::PanelSpec MakeSpec(const std::string& identity)
    {
        UI::PanelSpec spec;
        spec.name = identity;
        spec.identity = identity;
        spec.dock = UI::EPanelDock::Center;
        return spec;
    }
};

class FixedChromePanel final : public UI::Panel
{
public:
    FixedChromePanel(const std::string& identity, const UI::EPanelDock dock, const float fixedHeight)
        : UI::Panel(MakeSpec(identity, dock, fixedHeight))
    {
    }

private:
    static UI::PanelSpec MakeSpec(const std::string& identity, const UI::EPanelDock dock,
                                  const float fixedHeight)
    {
        UI::PanelSpec spec;
        spec.name = identity;
        spec.identity = identity;
        spec.dock = dock;
        spec.fixedHeight = fixedHeight;
        return spec;
    }
};

class LockableQuietPanel final : public UI::Panel
{
public:
    explicit LockableQuietPanel(const std::string& identity)
        : UI::Panel(MakeSpec(identity))
    {
    }

    [[nodiscard]] bool IsLockable() const override { return true; }
    [[nodiscard]] uint32_t GetDataModeCount() const override { return 3u; }
    [[nodiscard]] std::string GetDataModeName(const uint32_t index) const override
    {
        switch (index)
        {
            case 1u:
                return "Debug";
            case 2u:
                return "Debug Internal";
            default:
                return "Normal";
        }
    }

private:
    static UI::PanelSpec MakeSpec(const std::string& identity)
    {
        UI::PanelSpec spec;
        spec.name = identity;
        spec.identity = identity;
        spec.dock = UI::EPanelDock::Center;
        return spec;
    }
};

class VetoClosePanel final : public UI::Panel
{
public:
    explicit VetoClosePanel(const std::string& identity)
        : UI::Panel(MakeSpec(identity))
    {
    }

    // ContainerWindow.CanClose: a panel may refuse a user close.
    [[nodiscard]] bool CanClose() override { return allowClose; }

    bool allowClose = false;

private:
    static UI::PanelSpec MakeSpec(const std::string& identity)
    {
        UI::PanelSpec spec;
        spec.name = identity;
        spec.identity = identity;
        spec.dock = UI::EPanelDock::Center;
        return spec;
    }
};

class ActionPanel final : public UI::Panel
{
public:
    explicit ActionPanel(const std::string& identity)
        : UI::Panel(MakeSpec(identity))
    {
    }

    // HostView.windowActions: extra tab-strip buttons contributed by the panel.
    [[nodiscard]] std::vector<WindowActionButton> GetWindowActions() const override
    {
        WindowActionButton button;
        button.id = "probe";
        button.glyph = "P";
        button.tooltip = "Probe action";
        button.onClick = [this]
        { ++clicks; };
        return {button};
    }

    mutable int clicks = 0;

private:
    static UI::PanelSpec MakeSpec(const std::string& identity)
    {
        UI::PanelSpec spec;
        spec.name = identity;
        spec.identity = identity;
        spec.dock = UI::EPanelDock::Center;
        return spec;
    }
};

class NonMaximizablePanel final : public UI::Panel
{
public:
    explicit NonMaximizablePanel(const std::string& identity)
        : UI::Panel(MakeSpec(identity))
    {
    }

    [[nodiscard]] bool CanMaximize() const override { return false; }

private:
    static UI::PanelSpec MakeSpec(const std::string& identity)
    {
        UI::PanelSpec spec;
        spec.name = identity;
        spec.identity = identity;
        spec.dock = UI::EPanelDock::Center;
        return spec;
    }
};

UI::GUIView* FindView(EditorViewHost& host, const std::string& title)
{
    auto* area = host.FindDockContaining(title);
    if (area == nullptr)
        return nullptr;
    for (std::size_t index = 0u; index < area->GetPaneCount(); ++index)
        if (auto* pane = area->GetPane(index); pane != nullptr && pane->GetTitle() == title)
            return pane;
    return nullptr;
}

UI::UIInputEvent PointerEvent(const UI::UIEventType type, const NLS::Maths::Vector2 position,
                              const uint32_t pointerId = 9u)
{
    UI::UIInputEvent input;
    input.type = type;
    input.position = position;
    input.pointerId = pointerId;
    return input;
}
} // namespace

TEST(EditorViewHostLayoutTests, SplitterCursorFollowsTheFrontWindowEvenWhenTheLastMoveIsMissing)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Left");
    manager.CreatePanel<QuietPanel>("Right");
    auto& floating = manager.CreatePanel<QuietPanel>("Front");
    floating.SetDock(UI::EPanelDock::Floating);
    floating.SetRect({350.0f, 100.0f, 300.0f, 240.0f});
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tLeft\nL\t0\tRight\n");
    EditorViewHost host;
    host.SetNativeDockAreasEnabled(true);
    UI::UICursor cursor = UI::UICursor::Default;
    host.Sync(manager, {1000.0f, 600.0f}, 1u, [&](const auto next)
              { cursor = next; });
    host.UpdatePointerHover({500.0f, 60.0f});
    EXPECT_EQ(cursor, UI::UICursor::ResizeHorizontal);
    host.UpdatePointerHover({500.0f, 200.0f});
    EXPECT_EQ(cursor, UI::UICursor::Default);
    EXPECT_TRUE(floating.IsHovered());
    host.UpdatePointerHover({500.0f, 500.0f});
    EXPECT_EQ(cursor, UI::UICursor::ResizeHorizontal);
    host.UpdatePointerHover({1200.0f, 700.0f});
    EXPECT_EQ(cursor, UI::UICursor::Default);
    host.UpdatePointerHover({200.0f, 480.0f});
    EXPECT_EQ(cursor, UI::UICursor::Default);
}

TEST(EditorViewHostLayoutTests, MonitorScaleMapsLogicalTabsBackToClientPixels)
{
    for (const float dpi : {1.0f, 1.25f, 1.5f, 2.0f})
    {
        PanelsManager manager;
        manager.CreatePanel<QuietPanel>("Main");
        manager.CreatePanel<QuietPanel>("Side");
        manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tMain\nL\t0\tSide\n");
        const auto scale = EditorUiScale::Resolve(dpi, 2400.0f, 2400.0f);
        EditorViewHost host;
        host.SetDPI(scale.pixelsPerPoint);
        host.Sync(manager, scale.ToPoints({2400.0f, 1500.0f}), 1u);
        auto* area = host.FindDockContaining("Side");
        ASSERT_NE(area, nullptr);
        const Maths::Vector2 origin{-1920.0f, 40.0f};
        const auto tab = scale.ToScreen(area->GetTabRect(0u), origin);
        EXPECT_NEAR(tab.x, origin.x + 1200.0f, 0.5f);
        EXPECT_FLOAT_EQ(tab.height, 24.0f * dpi);
        const auto hit = scale.ToPoints({tab.x - origin.x + tab.width * 0.5f, tab.y - origin.y + tab.height * 0.5f});
        EXPECT_EQ(area->HitTestTab(hit), 0u);
    }
}

TEST(EditorViewHostLayoutTests, LogicalClientDoesNotApplyBackingScaleTwice)
{
    const auto scale = EditorUiScale::Resolve(2.0f, 1280.0f, 2560.0f);
    EXPECT_FLOAT_EQ(scale.clientPerPoint, 1.0f);
    EXPECT_FLOAT_EQ(scale.pixelsPerPoint, 2.0f);
    EXPECT_FLOAT_EQ(EditorUiScale::Resolve(0.0f, 0.0f, 0.0f).clientPerPoint, 1.0f);
}

TEST(EditorViewHostLayoutTests, UnfocusedNativePaneRestoresStationaryCursorWithoutDispatchingInput)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Left");
    auto& panel = manager.CreatePanel<CursorPanel>("Coordinates");
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tLeft\nL\t0\tCoordinates\n");
    EditorViewHost host;
    host.SetNativeDockAreasEnabled(true);
    UI::UIDrawSnapshot snapshot;
    UI::UICursor reported = UI::UICursor::Default;
    const auto report = [&](UI::UICursor cursor)
    { reported = cursor; };
    for (uint64_t frame = 1; frame <= 4; ++frame)
    {
        host.Sync(manager, {1000, 600}, frame, report);
        auto* area = host.FindDockContaining("Coordinates");
        ASSERT_NE(area, nullptr);
        ASSERT_TRUE(area->IsNativeSurface());
        ASSERT_TRUE(area->BuildFrame(snapshot, frame));
        reported = UI::UICursor::Default;
        host.UpdatePointerHover({810, 200});
        EXPECT_TRUE(panel.IsHovered());
        EXPECT_EQ(panel.GetHoveredElement(), nullptr);
        EXPECT_EQ(reported, UI::UICursor::NumericDrag);
    }
    host.UpdatePointerHover({500, 200});
    EXPECT_EQ(reported, UI::UICursor::ResizeHorizontal);
    host.UpdatePointerHover({810, 200});
    EXPECT_EQ(reported, UI::UICursor::NumericDrag);
    host.UpdatePointerHover({150, 200});
    EXPECT_EQ(reported, UI::UICursor::Default);
    host.UpdatePointerHover({810, 200});
    host.UpdatePointerHover({1100, 200});
    EXPECT_EQ(reported, UI::UICursor::Default);
}

TEST(EditorViewHostLayoutTests, CapturedAxisKeepsItsCursorAndDeltaOverSplittersAndOtherNativePanes)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Left");
    auto& panel = manager.CreatePanel<CursorPanel>("Coordinates");
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tLeft\nL\t0\tCoordinates\n");
    EditorViewHost host;
    host.SetNativeDockAreasEnabled(true);
    UI::UICursor cursor = UI::UICursor::Default;
    host.Sync(manager, {1000, 600}, 1u, [&](const auto next)
              { cursor = next; });
    auto* area = host.FindDockContaining("Coordinates");
    ASSERT_NE(area, nullptr);
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(area->BuildFrame(snapshot, 1u));
    constexpr uint32_t mouse = 0u;
    ASSERT_TRUE(host.DispatchNativeDockArea(*area, PointerEvent(UI::UIEventType::PointerDown, {810, 200}, mouse)));
    ASSERT_EQ(manager.GetRegistry().GetPointerCapture(), &panel);
    ASSERT_TRUE(panel.WantsPointerWrap());
    host.UpdatePointerHover({500, 200});
    EXPECT_EQ(cursor, UI::UICursor::NumericDrag);
    host.UpdatePointerHover({150, 200});
    EXPECT_EQ(cursor, UI::UICursor::NumericDrag);
    ASSERT_TRUE(host.DispatchNativeDockArea(*area, PointerEvent(UI::UIEventType::PointerMove, {150, 200}, mouse)));
    EXPECT_EQ(panel.value, -660);
    auto jump = PointerEvent(UI::UIEventType::PointerMove, {996, 200}, mouse);
    jump.pointerWarp = true;
    ASSERT_TRUE(host.DispatchNativeDockArea(*area, jump));
    ASSERT_TRUE(host.DispatchNativeDockArea(*area, PointerEvent(UI::UIEventType::PointerMove, {986, 200}, mouse)));
    EXPECT_EQ(panel.value, -670);
    ASSERT_TRUE(host.DispatchNativeDockArea(*area, PointerEvent(UI::UIEventType::PointerUp, {986, 200}, mouse)));
    EXPECT_EQ(manager.GetRegistry().GetPointerCapture(), nullptr);
    host.UpdatePointerHover({986, 200});
    EXPECT_EQ(cursor, UI::UICursor::Text);
}

TEST(EditorViewHostLayoutTests, QueuedPointerMovesDoNotFlashIntermediateCursorsOverAnAxis)
{
    PanelsManager manager;
    auto& panel = manager.CreatePanel<CursorPanel>("Coordinates");
    EditorViewHost host;
    UI::UIDrawSnapshot snapshot;
    std::vector<UI::UICursor> reported;
    host.Sync(manager, {800, 500}, 1u, [&](const auto cursor)
              { reported.push_back(cursor); });
    ASSERT_TRUE(host.BuildFrame(snapshot, 1u));
    const Maths::Vector2 axis{680, 180};
    const Maths::Vector2 value{740, 180};
    const auto move = [&](const Maths::Vector2 position)
    {
        auto event = PointerEvent(UI::UIEventType::PointerMove, position);
        event.device = UI::UIInputDevice::Mouse;
        ASSERT_TRUE(host.Dispatch(event));
    };
    host.UpdatePointerHover(axis, false);
    EXPECT_TRUE(panel.IsHovered());
    move(value);
    EXPECT_EQ(panel.GetHoveredCursor(), UI::UICursor::Text);
    move(axis);
    EXPECT_EQ(panel.GetHoveredCursor(), UI::UICursor::NumericDrag);
    EXPECT_TRUE(reported.empty());
    host.UpdatePointerHover(axis);
    EXPECT_EQ(reported, (std::vector{UI::UICursor::NumericDrag}));
    reported.clear();
    panel.CancelInputAt();
    move(value);
    move(axis);
    host.UpdatePointerHover(axis);
    EXPECT_EQ(reported, (std::vector{UI::UICursor::NumericDrag}));
    reported.clear();
    host.UpdatePointerHover(value);
    EXPECT_EQ(reported, (std::vector{UI::UICursor::Text}));
}

TEST(EditorViewHostLayoutTests, ExistingPanelRoutesItsContentCursorToTheHost)
{
    UI::UICursor reported = UI::UICursor::Default;
    PanelsManager manager;
    manager.CreatePanel<CursorPanel>("Coordinates");
    EditorViewHost host;
    UI::UIDrawSnapshot snapshot;
    host.Sync(manager, {800, 500}, 1u);
    ASSERT_TRUE(host.BuildFrame(snapshot, 1u));
    host.Sync(manager, {800, 500}, 2u, [&](UI::UICursor cursor)
              { reported = cursor; });
    ASSERT_TRUE(host.BuildFrame(snapshot, 2u));
    auto event = PointerEvent(UI::UIEventType::PointerMove, {250, 180});
    event.device = UI::UIInputDevice::Mouse;
    ASSERT_TRUE(host.Dispatch(event));
    host.UpdatePointerHover(event.position);
    EXPECT_EQ(reported, UI::UICursor::NumericDrag);
}

// ResetLayout and the Layout menu presets change the manager's tree between frames. The dock still
// holds the previous tree when the next Sync starts, so capturing it unconditionally would write the
// old tree back over the requested one before the rebuild could apply it. That is the regression that
// made the Layout menu appear to do nothing.
TEST(EditorViewHostLayoutTests, ALayoutAppliedBetweenFramesSurvivesTheNextSync)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");
    manager.CreatePanel<QuietPanel>("Three");

    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    ASSERT_NE(host.GetWorkspaceDock(), nullptr);

    // The tree a preset applies: unlike the initial single tab leaf, One is split off and Two/Three
    // keep their own leaf. The binary preset remains readable after the SplitView became n-ary.
    const std::string preset = "S\tH\t0.3\nL\t0\tOne\nS\tH\t0.4\nL\t0\tTwo\nL\t0\tThree\n";
    manager.SetWorkspaceLayout(preset);
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    ASSERT_NE(host.GetWorkspaceDock(), nullptr);
    EXPECT_EQ(host.GetWorkspaceDock()->CaptureLayout(), preset);
}

// The mirror case: a tree the dock itself changed (split, tab move, close, tab selection) must still
// be captured and persisted, otherwise the fix above would freeze every user edit.
TEST(EditorViewHostLayoutTests, ASplitterDragKeepsWorkingOutsideTheWindow)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");

    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* workspace = host.GetWorkspaceDock();
    ASSERT_NE(workspace, nullptr);
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tOne\nL\t0\tTwo\n");
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    workspace = host.GetWorkspaceDock();
    ASSERT_NE(workspace, nullptr);

    const auto rect = workspace->GetRect();
    const NLS::Maths::Vector2 boundary{rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f};
    UI::UIInputEvent input;
    input.pointerId = 3u;
    input.type = UI::UIEventType::PointerDown;
    input.position = boundary;
    ASSERT_TRUE(host.Dispatch(input));
    EXPECT_TRUE(host.IsSplitterDragging());

    input.type = UI::UIEventType::PointerMove;
    input.position = {boundary.x + 40.0f, boundary.y};
    ASSERT_TRUE(host.Dispatch(input));
    auto* firstPane = workspace->GetPane(0u);
    ASSERT_NE(firstPane, nullptr);
    auto* firstArea = workspace->FindAreaContaining(*firstPane);
    ASSERT_NE(firstArea, nullptr);
    EXPECT_GT(firstArea->GetRect().width, rect.width * 0.5f);
    host.Sync(manager, {1000.0f, 600.0f}, 3u);
    input.position.x += 20.0f;
    ASSERT_TRUE(host.Dispatch(input));
    EXPECT_FLOAT_EQ(firstArea->GetRect().width, 560.0f);

    // Leaving the window must not end the drag: the host routes continuation to the splitter.
    input.position = {rect.x + rect.width + 80.0f, boundary.y};
    ASSERT_TRUE(host.Dispatch(input));
    EXPECT_TRUE(host.IsSplitterDragging());
    EXPECT_LT(firstArea->GetRect().width, rect.width);

    input.type = UI::UIEventType::PointerUp;
    ASSERT_TRUE(host.Dispatch(input));
    EXPECT_FALSE(host.IsSplitterDragging());
}

TEST(EditorViewHostLayoutTests, NativeAreaRoutesSplitterPressAndCrossWindowReleaseToTheSplitTree)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");
    EditorViewHost host;
    host.SetNativeDockAreasEnabled(true);
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tOne\nL\t0\tTwo\n");
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    auto* first = host.FindDockContaining("One");
    auto* second = host.FindDockContaining("Two");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_NE(first, second);
    ASSERT_TRUE(second->IsNativeSurface());
    UI::UIInputEvent event;
    event.pointerId = 3u;
    for (const bool fromChild : {true, false})
    {
        const auto rect = second->GetRect();
        const float width = first->GetRect().width;
        event.position = {rect.x + 1.0f, rect.y + rect.height * 0.5f};
        event.type = UI::UIEventType::PointerDown;
        ASSERT_TRUE(fromChild ? host.DispatchNativeDockArea(*second, event) : host.Dispatch(event));
        ASSERT_TRUE(host.IsSplitterDragging());
        event.type = UI::UIEventType::PointerMove;
        event.position.x += 40.0f;
        ASSERT_TRUE(host.DispatchNativeDockArea(*second, event));
        EXPECT_FLOAT_EQ(first->GetRect().width, width + 40.0f);
        event.type = UI::UIEventType::PointerUp;
        EXPECT_TRUE(host.DispatchNativeDockArea(*second, event));
        EXPECT_FALSE(host.IsSplitterDragging());
    }
}

TEST(EditorViewHostLayoutTests, TabWithinSplitterGrabDistanceTakesPrecedenceInBothHosts)
{
    for (const bool native : {false, true})
    {
        PanelsManager manager;
        manager.CreatePanel<QuietPanel>("One");
        manager.CreatePanel<QuietPanel>("Two");
        manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tOne\nL\t0\tTwo\n");
        EditorViewHost host;
        host.SetNativeDockAreasEnabled(native);
        host.Sync(manager, {1000.0f, 600.0f}, 1u);
        auto* area = host.FindDockContaining("Two");
        ASSERT_NE(area, nullptr);
        const auto tab = area->GetTabRect(0u);
        const auto press = [&](const float y)
        {
            const auto input = PointerEvent(UI::UIEventType::PointerDown, {tab.x + 1.0f, y});
            return native ? host.DispatchNativeDockArea(*area, input) : host.Dispatch(input);
        };
        ASSERT_TRUE(press(tab.y + 8.0f));
        EXPECT_TRUE(host.IsTabDragActive());
        EXPECT_FALSE(host.IsSplitterDragging());
        host.CancelTabDrag();
        ASSERT_TRUE(press(tab.y + tab.height + 8.0f));
        EXPECT_FALSE(host.IsTabDragActive());
        EXPECT_TRUE(host.IsSplitterDragging());
        host.CancelInput();
    }
}

TEST(EditorViewHostLayoutTests, NativeTabPressSurvivesSyncUntilDragOrFocusLoss)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");
    EditorViewHost host;
    host.SetNativeDockAreasEnabled(true);
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* area = host.FindDockContaining("One");
    ASSERT_NE(area, nullptr);
    const auto tab = area->GetTabRect(0u);
    UI::UIInputEvent event;
    event.type = UI::UIEventType::PointerDown;
    event.position = {tab.x + 8.0f, tab.y + 8.0f};
    ASSERT_TRUE(host.DispatchNativeDockArea(*area, event));
    ASSERT_TRUE(host.IsTabDragActive());
    EXPECT_FALSE(host.IsDraggingTab());
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    ASSERT_EQ(area, host.FindDockContaining("One"));
    event.type = UI::UIEventType::PointerMove;
    event.position.x += 60.0f;
    event.position.y += 30.0f;
    ASSERT_TRUE(host.DispatchNativeDockArea(*area, event));
    EXPECT_TRUE(host.IsDraggingTab());
    host.CancelInput();
    EXPECT_FALSE(host.IsTabDragActive());
}

TEST(EditorViewHostLayoutTests, ADockEditIsStillPersistedByTheNextSync)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");
    manager.CreatePanel<QuietPanel>("Three");

    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* workspace = host.GetWorkspaceDock();
    ASSERT_NE(workspace, nullptr);
    ASSERT_GE(workspace->GetPaneCount(), 3u);
    ASSERT_TRUE(workspace->DockPane(*workspace->GetPane(2), UI::DockDropZone::Right));
    const std::string edited = workspace->CaptureLayout();
    ASSERT_NE(edited.find("S\t"), std::string::npos);

    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    EXPECT_EQ(manager.GetWorkspaceLayout(), edited);
    ASSERT_NE(host.GetWorkspaceDock(), nullptr);
    EXPECT_EQ(host.GetWorkspaceDock()->CaptureLayout(), edited);
}

// Cross-area tab insertion: DockArea.DragOver claims the target tab strip and
// PerformDrop inserts at the placeholder. The dragged pane leaves the source leaf, which is
// destroyed once its last pane is gone.
TEST(EditorViewHostLayoutTests, EscapeCancelsCrossAreaPreviewBeforeTheFocusedPanelHandlesTheKey)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");
    EditorViewHost host;
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tOne\nL\t0\tTwo\n");
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* source = host.FindDockContaining("One");
    auto* target = host.FindDockContaining("Two");
    ASSERT_NE(source, nullptr);
    ASSERT_NE(target, nullptr);
    ASSERT_NE(source, target);
    const auto tab = source->GetTabRect(0u);
    const auto other = target->GetTabRect(0u);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown, {tab.x + 8.0f, tab.y + 8.0f})));
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, {other.x + 8.0f, other.y + 8.0f})));
    ASSERT_TRUE(target->HasExternalDropPreview());
    UI::UIInputEvent escape;
    escape.type = UI::UIEventType::KeyDown;
    escape.keyCode = 27u;
    ASSERT_TRUE(host.Dispatch(escape));
    EXPECT_FALSE(host.IsTabDragActive());
    EXPECT_FALSE(target->HasExternalDropPreview());
    EXPECT_EQ(host.FindDockContaining("One"), source);
    EXPECT_EQ(host.FindDockContaining("Two"), target);
}

TEST(EditorViewHostLayoutTests, ATabDraggedToAnotherTabStripIsInsertedThere)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");

    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tOne\nL\t0\tTwo\n");
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    auto* workspace = host.GetWorkspaceDock();
    ASSERT_NE(workspace, nullptr);

    auto* source = host.FindDockContaining("One");
    auto* target = host.FindDockContaining("Two");
    ASSERT_NE(source, nullptr);
    ASSERT_NE(target, nullptr);
    ASSERT_NE(source, target);

    const auto sourceTab = source->GetTabRect(0u);
    ASSERT_GT(sourceTab.width, 0.0f);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                           {sourceTab.x + sourceTab.width * 0.5f, sourceTab.y + sourceTab.height * 0.5f})));
    ASSERT_TRUE(host.IsTabDragActive());

    const auto targetRect = target->GetRect();
    const NLS::Maths::Vector2 drop{targetRect.x + 8.0f, targetRect.y + 6.0f};
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, drop)));
    ASSERT_TRUE(host.IsDraggingTab());

    NLS::Maths::Vector2 dragPoint{};
    NLS::Maths::Rect dragRect{};
    NLS::Maths::Vector2 paneSize{};
    bool hasTarget = false;
    bool tabSlot = false;
    ASSERT_TRUE(host.GetDragWindowState(dragPoint, hasTarget, dragRect, tabSlot, paneSize));
    EXPECT_TRUE(hasTarget);
    EXPECT_TRUE(tabSlot);
    EXPECT_GT(dragRect.width, 0.0f);
    EXPECT_FLOAT_EQ(dragRect.x + dragRect.width * 0.25f, drop.x);

    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, drop)));
    EXPECT_FALSE(host.IsTabDragActive());
    EXPECT_EQ(target->GetPaneCount(), 2u);
    EXPECT_EQ(host.FindDockContaining("One"), target);
    EXPECT_EQ(host.FindDockContaining("Two"), target);
    EXPECT_EQ(workspace->GetPaneCount(), 2u);
}

// Root drops use the window root split view before any leaf. Dropping a tab near a root edge has
// to split the whole workspace, changing its orientation when needed, while the root object stays
// valid for the host pointer that owns it.
TEST(EditorViewHostLayoutTests, ADropAtTheRootEdgeSplitsTheWholeWorkspace)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");
    manager.CreatePanel<QuietPanel>("Three");

    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    manager.SetWorkspaceLayout("S\tV\t0.5\nL\t0\tOne\nL\t0\tTwo\tThree\n");
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    auto* workspace = host.GetWorkspaceDock();
    ASSERT_NE(workspace, nullptr);
    ASSERT_EQ(workspace->GetOrientation(), UI::DockSplitOrientation::Vertical);

    auto* source = host.FindDockContaining("Two");
    ASSERT_NE(source, nullptr);
    const auto sourceTab = source->GetTabRect(0u);
    ASSERT_GT(sourceTab.width, 0.0f);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                           {sourceTab.x + sourceTab.width * 0.5f, sourceTab.y + sourceTab.height * 0.5f})));
    ASSERT_TRUE(host.IsTabDragActive());

    const auto workspaceRect = workspace->GetRect();
    const NLS::Maths::Vector2 drop{workspaceRect.x + 5.0f, workspaceRect.y + 100.0f};
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, drop)));
    ASSERT_TRUE(host.IsDraggingTab());

    NLS::Maths::Vector2 dragPoint{};
    NLS::Maths::Rect dragRect{};
    NLS::Maths::Vector2 paneSize{};
    bool hasTarget = false;
    bool tabSlot = false;
    ASSERT_TRUE(host.GetDragWindowState(dragPoint, hasTarget, dragRect, tabSlot, paneSize));
    EXPECT_TRUE(hasTarget);
    EXPECT_FALSE(tabSlot);
    EXPECT_FLOAT_EQ(dragRect.width, 200.0f);
    EXPECT_FLOAT_EQ(dragRect.height, workspaceRect.height);

    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, drop)));
    EXPECT_FALSE(host.IsTabDragActive());
    EXPECT_EQ(workspace->GetOrientation(), UI::DockSplitOrientation::Horizontal);
    ASSERT_EQ(workspace->GetChildCount(), 2u);
    auto* left = workspace->GetChild(0u);
    ASSERT_NE(left, nullptr);
    ASSERT_TRUE(left->IsDockArea());
    auto* leftArea = static_cast<UI::DockArea*>(left);
    EXPECT_EQ(leftArea->GetPaneCount(), 1u);
    EXPECT_EQ(leftArea->GetPane(0u)->GetTitle(), "Two");
    auto* rest = workspace->GetChild(1u);
    ASSERT_NE(rest, nullptr);
    EXPECT_FLOAT_EQ(leftArea->GetRect().width, dragRect.width);
    EXPECT_FLOAT_EQ(rest->GetRect().width, workspaceRect.width - dragRect.width);
    ASSERT_TRUE(rest->IsSplitView());
    auto* remaining = static_cast<UI::SplitView*>(rest);
    EXPECT_EQ(remaining->GetOrientation(), UI::DockSplitOrientation::Vertical);
    ASSERT_EQ(remaining->GetChildCount(), 2u);
    EXPECT_EQ(remaining->GetChild(0u), host.FindDockContaining("One"));
    EXPECT_EQ(remaining->GetChild(1u), host.FindDockContaining("Three"));
    EXPECT_FLOAT_EQ(workspace->GetRect().x, workspaceRect.x);
    EXPECT_FLOAT_EQ(workspace->GetRect().y, workspaceRect.y);
}

// The centre of a pane is the Window drop, not a pane drop. The pane is detached from its
// source leaf and becomes floating; the empty source leaf is pruned.
TEST(EditorViewHostLayoutTests, ADropAtAPaneCentreFloatsThePane)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");

    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tOne\nL\t0\tTwo\n");
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    auto* workspace = host.GetWorkspaceDock();
    ASSERT_NE(workspace, nullptr);

    auto* source = host.FindDockContaining("One");
    auto* target = host.FindDockContaining("Two");
    ASSERT_NE(source, nullptr);
    ASSERT_NE(target, nullptr);
    const auto sourceTab = source->GetTabRect(0u);
    ASSERT_GT(sourceTab.width, 0.0f);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                           {sourceTab.x + sourceTab.width * 0.5f, sourceTab.y + sourceTab.height * 0.5f})));

    const auto targetRect = target->GetRect();
    const NLS::Maths::Vector2 drop{targetRect.x + targetRect.width * 0.5f,
                                   targetRect.y + targetRect.height * 0.5f};
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, drop)));
    ASSERT_TRUE(host.IsDraggingTab());

    NLS::Maths::Vector2 dragPoint{};
    NLS::Maths::Rect dragRect{};
    NLS::Maths::Vector2 paneSize{};
    bool hasTarget = true;
    bool tabSlot = true;
    ASSERT_TRUE(host.GetDragWindowState(dragPoint, hasTarget, dragRect, tabSlot, paneSize));
    EXPECT_FALSE(hasTarget);
    EXPECT_FALSE(tabSlot);

    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, drop)));
    EXPECT_FALSE(host.IsTabDragActive());
    EXPECT_EQ(workspace->GetPaneCount(), 1u);
    EXPECT_EQ(host.FindDockContaining("One"), nullptr);
    auto* panel = manager.GetRegistry().Find("One");
    ASSERT_NE(panel, nullptr);
    EXPECT_EQ(panel->GetDock(), UI::EPanelDock::Floating);
}

// The drag controller asks every window, not just the source one, for a drop target. A pane from
// the main workspace hovering over a floating dock must resolve that floating leaf's edge zone, and
// releasing there must keep the pane floating instead of pulling it back on the next Sync.
TEST(EditorViewHostLayoutTests, DragOverResolvesAFloatingWindowTarget)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");
    manager.CreatePanel<QuietPanel>("Float");

    auto* floating = manager.GetRegistry().Find("Float");
    ASSERT_NE(floating, nullptr);
    floating->SetDock(UI::EPanelDock::Floating);
    floating->SetRect({700.0f, 120.0f, 220.0f, 180.0f});

    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tOne\nL\t0\tTwo\n");
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    auto* workspace = host.GetWorkspaceDock();
    ASSERT_NE(workspace, nullptr);

    auto* source = host.FindDockContaining("Two");
    auto* floatingArea = host.FindDockContaining("Float");
    ASSERT_NE(source, nullptr);
    ASSERT_NE(floatingArea, nullptr);
    const auto sourceTab = source->GetTabRect(0u);
    ASSERT_GT(sourceTab.width, 0.0f);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                           {sourceTab.x + sourceTab.width * 0.5f, sourceTab.y + sourceTab.height * 0.5f})));
    ASSERT_TRUE(host.IsTabDragActive());

    const auto floatingRect = floatingArea->GetRect();
    const NLS::Maths::Vector2 over{floatingRect.x + floatingRect.width - 6.0f,
                                   floatingRect.y + floatingRect.height * 0.5f};
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, over)));
    ASSERT_TRUE(host.IsDraggingTab());

    NLS::Maths::Vector2 dragPoint{};
    NLS::Maths::Rect dragRect{};
    NLS::Maths::Vector2 paneSize{};
    bool hasTarget = false;
    bool tabSlot = true;
    ASSERT_TRUE(host.GetDragWindowState(dragPoint, hasTarget, dragRect, tabSlot, paneSize));
    EXPECT_TRUE(hasTarget);
    EXPECT_FALSE(tabSlot);
    EXPECT_GT(dragRect.width, 0.0f);
    EXPECT_GE(dragRect.x, floatingRect.x);
    EXPECT_LE(dragRect.x + dragRect.width, floatingRect.x + floatingRect.width + 0.01f);

    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, over)));
    EXPECT_FALSE(host.IsTabDragActive());
    EXPECT_EQ(workspace->GetPaneCount(), 1u);
    ASSERT_NE(host.FindDockContaining("Two"), nullptr);
    auto* two = manager.GetRegistry().Find("Two");
    ASSERT_NE(two, nullptr);
    EXPECT_EQ(two->GetDock(), UI::EPanelDock::Floating);

    // The floating-window grouping is M5, but the pane must not snap back into the workspace on the
    // next frame either.
    host.Sync(manager, {1000.0f, 600.0f}, 3u);
    ASSERT_NE(host.GetWorkspaceDock(), nullptr);
    EXPECT_EQ(host.GetWorkspaceDock()->GetPaneCount(), 1u);
    EXPECT_NE(host.FindDockContaining("Two"), nullptr);
    EXPECT_EQ(two->GetDock(), UI::EPanelDock::Floating);
    EXPECT_EQ(two->GetFloatingGroup(), floatingArea->GetWindow()->GetIdentity());
}

// The host mirrors a panel's unsaved flag into the dock tab and the native floating-window title
// source, so a document marked dirty shows the marker in both places.
TEST(EditorViewHostLayoutTests, AnUnsavedPanelMarksItsDockTab)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Doc");
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);

    auto* panel = manager.GetRegistry().Find("Doc");
    ASSERT_NE(panel, nullptr);
    panel->SetHasUnsavedChanges(true);
    host.Sync(manager, {1000.0f, 600.0f}, 2u);

    auto* area = host.FindDockContaining("Doc");
    ASSERT_NE(area, nullptr);
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(area->BuildTabStrip(snapshot));
    ASSERT_FALSE(snapshot.textRuns.empty());
    EXPECT_EQ(snapshot.textRuns.front().text.back(), '*');
}

// AllowTabAction: a main window with one pane cannot drag or close its tab. The same
// policy disables the Close Tab menu row instead of removing it.
TEST(EditorViewHostLayoutTests, ASingleMainWindowPaneDisablesTabDragAndClose)
{
    PanelsManager manager;
    manager.CreatePanel<FixedChromePanel>("Top", UI::EPanelDock::Top, 26.0f);
    manager.CreatePanel<QuietPanel>("Only");
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);

    auto* area = host.FindDockContaining("Only");
    ASSERT_NE(area, nullptr);
    const auto tab = area->GetTabRect(0u);
    ASSERT_GT(tab.width, 0.0f);
    (void)host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                     {tab.x + tab.width * 0.5f, tab.y + tab.height * 0.5f}));
    EXPECT_FALSE(host.IsTabDragActive());

    UI::UIInputEvent menu = PointerEvent(UI::UIEventType::ContextMenu,
                                         {tab.x + tab.width * 0.5f, tab.y + tab.height * 0.5f});
    ASSERT_TRUE(host.Dispatch(menu));
    ASSERT_TRUE(area->IsTabMenuOpen());
    EXPECT_FALSE(area->IsTabMenuItemEnabled(1u));
    UI::GUIView* closing = nullptr;
    EXPECT_FALSE(area->ConsumeCloseRequest(closing));
}

// OnTabDetached is invoked when a drag re-adds a tab to a dock and OnTabNewWindow when the
// pane becomes its own window. Both hooks run on the panel that owns the dragged view.
TEST(EditorViewHostLayoutTests, TabDetachedRunsBeforeTheDropMovesThePane)
{
    // OnTabDetached is invoked in the MouseUp branch before s_DropInfo.dropArea.PerformDrop.
    PanelsManager manager;
    auto& one = manager.CreatePanel<HookPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");

    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tOne\nL\t0\tTwo\n");
    host.Sync(manager, {1000.0f, 600.0f}, 2u);

    auto* source = host.FindDockContaining("One");
    auto* target = host.FindDockContaining("Two");
    ASSERT_NE(source, nullptr);
    ASSERT_NE(target, nullptr);
    const auto sourceTab = source->GetTabRect(0u);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                           {sourceTab.x + sourceTab.width * 0.5f, sourceTab.y + sourceTab.height * 0.5f})));
    const auto targetRect = target->GetRect();
    const NLS::Maths::Vector2 over{targetRect.x + 8.0f, targetRect.y + 6.0f};
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, over)));
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, over)));

    // The panel was detached exactly once, and it was re-added to the target strip afterwards.
    EXPECT_EQ(one.detached, 1);
    EXPECT_EQ(one.removed, 1);
}

TEST(EditorViewHostLayoutTests, FloatingTreeSurvivesLayoutSaveAndNewHost)
{
    const auto path = std::filesystem::temp_directory_path() / ("NullusDock-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".docklayout");
    const auto populate = [&path](PanelsManager& manager)
    {
        manager.SetSurfaceSize({1200.0f, 800.0f});
        for (const auto* id : {"Main", "A", "B", "C", "D"})
            manager.CreatePanel<QuietPanel>(id);
        manager.InitializeLayout(path);
    };
    {
        PanelsManager manager;
        populate(manager);
        for (const auto* id : {"A", "B", "C", "D"})
        {
            auto& panel = manager.GetPanelAs<QuietPanel>(id);
            panel.SetDock(UI::EPanelDock::Floating);
            panel.SetFloatingGroup("float/shared");
            panel.SetRect({120.0f, 80.0f, 904.0f, 604.0f});
        }
        EditorViewHost host;
        host.Sync(manager, {1200.0f, 800.0f}, 1u);
        auto* tabs = host.FindDockContaining("A");
        ASSERT_NE(tabs, nullptr);
        auto* window = tabs->GetWindow();
        ASSERT_TRUE(window->DockPane(*FindView(host, "C"), UI::DockDropZone::Right, tabs));
        auto* right = host.FindDockContaining("C");
        ASSERT_TRUE(window->DockPane(*FindView(host, "D"), UI::DockDropZone::Bottom, right));
        auto* second = FindView(host, "B");
        ASSERT_NE(second, nullptr);
        ASSERT_TRUE(tabs->DetachPane(*second));
        ASSERT_TRUE(tabs->InsertPane(*second, 0u));
        host.Sync(manager, {1200.0f, 800.0f}, 2u);
        ASSERT_TRUE(manager.SaveLayout());
    }
    PanelsManager restored;
    populate(restored);
    EditorViewHost host;
    host.Sync(restored, {1200.0f, 800.0f}, 1u);
    auto* left = host.FindDockContaining("A");
    auto* top = host.FindDockContaining("C");
    auto* bottom = host.FindDockContaining("D");
    ASSERT_NE(left, nullptr);
    ASSERT_NE(top, nullptr);
    ASSERT_NE(bottom, nullptr);
    ASSERT_EQ(left, host.FindDockContaining("B"));
    ASSERT_EQ(left->GetPaneCount(), 2u);
    EXPECT_EQ(left->GetPane(0u)->GetTitle(), "B");
    EXPECT_EQ(left->GetSelectedIndex(), 0u);
    EXPECT_EQ(left->GetWindow(), bottom->GetWindow());
    EXPECT_NE(left, top);
    EXPECT_NE(top, bottom);
    EXPECT_FLOAT_EQ(left->GetRect().width, 600.0f);
    // Floating window fractions use four decimal places in .docklayout.
    EXPECT_NEAR(top->GetRect().width, 300.0f, 1200.0f * 0.00005f);
    EXPECT_FLOAT_EQ(bottom->GetRect().height, 200.0f);
    EXPECT_EQ(host.GetWorkspaceDock()->GetPaneCount(), 1u);
    std::filesystem::remove(path);
    auto tree = path;
    std::filesystem::remove(tree.replace_extension(".docktree"));
}

TEST(EditorViewHostLayoutTests, OverlapUsesThePresentedWindowEvenInsideTheSourceArea)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Main");
    manager.CreatePanel<QuietPanel>("Other");
    manager.SetWorkspaceLayout("L\t0\tMain\tOther\n");
    for (const auto* id : {"Front", "Behind"})
    {
        auto& panel = manager.CreatePanel<QuietPanel>(id);
        panel.SetDock(UI::EPanelDock::Floating);
        panel.SetRect({210.0f, 80.0f, 400.0f, 350.0f});
    }
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* front = host.FindDockContaining("Front");
    ASSERT_NE(front, nullptr);
    host.SetFloatingWindowPicker([front](const EditorViewHost::FloatingWindowFilter& accepts)
                                 { return accepts(*front->GetWindow()) ? front->GetWindow() : nullptr; });
    const NLS::Maths::Vector2 drop{260.0f, 96.0f};
    auto* source = host.FindDockContaining("Main");
    ASSERT_NE(source, nullptr);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown, {10.0f, 8.0f})));
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, drop)));
    EXPECT_EQ(source->GetDragPreviewZone(), UI::DockDropZone::None);
    EXPECT_TRUE(front->HasDragPreviewTab());
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, drop)));
    EXPECT_EQ(host.FindDockContaining("Main"), front);
    EXPECT_NE(host.FindDockContaining("Behind"), front);
}

TEST(EditorViewHostLayoutTests, MaximizedWorkspaceRejectsRedockingAndDropsOntoHiddenTabs)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Main");
    manager.CreatePanel<QuietPanel>("Side");
    auto& panel = manager.CreatePanel<QuietPanel>("Float");
    panel.SetDock(UI::EPanelDock::Floating);
    panel.SetRect({1100.0f, 100.0f, 400.0f, 300.0f});
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tMain\nL\t0\tSide\n");
    EditorViewHost host;
    host.SetFloatingWindowPresenter([](UI::DockWindow&, const std::string&) {}, [](const std::string&) {});
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    const auto layout = host.GetWorkspaceDock()->CaptureLayout();
    auto* main = host.GetMainWindow();
    auto* selected = FindView(host, "Main");
    ASSERT_NE(selected, nullptr);
    main->ToggleMaximize(*selected);
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    ASSERT_TRUE(main->IsMaximized());
    ASSERT_FALSE(host.DockPanelIntoWorkspace(panel, {550.0f, 10.0f}));
    auto* source = host.FindDockContaining("Float");
    ASSERT_NE(source, nullptr);
    auto* window = source->GetWindow();
    const auto rect = window->GetRect();
    const auto tab = source->GetTabRect(0u);
    ASSERT_TRUE(host.DispatchNativeFloating(*window, PointerEvent(UI::UIEventType::PointerDown, {tab.x + 10.0f - rect.x, tab.y + 8.0f - rect.y})));
    const Maths::Vector2 hiddenTab{550.0f - rect.x, 10.0f - rect.y};
    for (const auto drop : {Maths::Vector2{5.0f - rect.x, 100.0f - rect.y}, hiddenTab})
    {
        ASSERT_TRUE(host.DispatchNativeFloating(*window, PointerEvent(UI::UIEventType::PointerMove, drop)));
        Maths::Vector2 dragPoint{}, paneSize{};
        Maths::Rect preview{};
        bool hit = false;
        bool tabSlot = false;
        ASSERT_TRUE(host.GetDragWindowState(dragPoint, hit, preview, tabSlot, paneSize));
        EXPECT_FALSE(hit);
    }
    ASSERT_TRUE(host.DispatchNativeFloating(*window, PointerEvent(UI::UIEventType::PointerUp, hiddenTab)));
    host.Sync(manager, {1000.0f, 600.0f}, 3u);
    EXPECT_TRUE(main->IsMaximized());
    EXPECT_EQ(panel.GetDock(), UI::EPanelDock::Floating);
    main->ToggleMaximize(*selected);
    EXPECT_EQ(host.GetWorkspaceDock()->CaptureLayout(), layout);
}

TEST(EditorViewHostLayoutTests, FloatingOuterEdgeAcceptsTabDropsWithAndWithoutANativePresenter)
{
    for (const bool native : {false, true})
    {
        PanelsManager manager;
        manager.CreatePanel<QuietPanel>("Main");
        manager.CreatePanel<QuietPanel>("Side");
        auto& panel = manager.CreatePanel<QuietPanel>("Float");
        panel.SetDock(UI::EPanelDock::Floating);
        panel.SetRect({1100.0f, 100.0f, 400.0f, 480.0f});
        manager.SetWorkspaceLayout("L\t0\tMain\tSide\n");
        EditorViewHost host;
        if (native)
            host.SetFloatingWindowPresenter([](UI::DockWindow&, const std::string&) {}, [](const std::string&) {});
        host.Sync(manager, {1000.0f, 600.0f}, 1u);
        auto* target = host.FindDockContaining("Float");
        ASSERT_NE(target, nullptr);
        auto* window = target->GetWindow();
        if (native)
            host.SetFloatingWindowPicker([window](const EditorViewHost::FloatingWindowFilter& accepts)
                                         { return accepts(*window) ? window : nullptr; });
        const auto rect = window->GetRoot()->GetRect();
        const Maths::Vector2 drop{rect.x + rect.width * 0.5f, rect.y - 10.0f};
        ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown, {12.0f, 10.0f})));
        ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, drop)));
        Maths::Vector2 dragPoint{}, paneSize{};
        Maths::Rect preview{};
        bool hit = false;
        bool tabSlot = false;
        ASSERT_TRUE(host.GetDragWindowState(dragPoint, hit, preview, tabSlot, paneSize));
        ASSERT_TRUE(hit);
        EXPECT_FALSE(tabSlot);
        EXPECT_FLOAT_EQ(preview.height, 200.0f);
        ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, drop)));
        host.Sync(manager, {1000.0f, 600.0f}, 2u);
        auto* inserted = host.FindDockContaining("Main");
        ASSERT_NE(inserted, nullptr);
        EXPECT_EQ(inserted->GetWindow(), window);
        EXPECT_FLOAT_EQ(inserted->GetRect().height, preview.height);
        EXPECT_FLOAT_EQ(inserted->GetRect().y, rect.y);
        EXPECT_FLOAT_EQ(target->GetRect().y, rect.y + preview.height);
    }
}

TEST(EditorViewHostLayoutTests, AddTabCreatesAnInstanceInTheInvokingDock)
{
    PanelsManager manager;
    auto& original = manager.CreatePanel<QuietPanel>("Primary");
    original.SetTabFactory([&manager](const std::string& id) -> UI::Panel&
                           { return manager.CreatePanel<QuietPanel>(id); });
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* area = host.FindDockContaining("Primary");
    ASSERT_NE(area, nullptr);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::ContextMenu, {12.0f, 8.0f})));
    const auto rows = area->GetTabMenuItemRects();
    ASSERT_GE(rows.size(), 4u);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown, {rows[3].x + 10.0f, rows[3].y + 8.0f})));
    const auto submenu = area->GetTabMenuSubmenuItemRects();
    ASSERT_EQ(submenu.size(), 1u);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown, {submenu[0].x + 10.0f, submenu[0].y + 8.0f})));
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    EXPECT_EQ(host.FindDockContaining("Primary (2)"), area);
    ASSERT_NE(area->GetSelected(), nullptr);
    EXPECT_EQ(area->GetSelected()->GetTitle(), "Primary (2)");
    EXPECT_EQ(manager.GetRegistry().GetFocused(), manager.GetRegistry().Find("Primary (2)"));
}

TEST(EditorViewHostLayoutTests, NumberedTabsRestoreBeforeTreeLookupAndKeepTheirOwnFocus)
{
    const auto path = std::filesystem::temp_directory_path() / ("NullusInstances-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".docklayout");
    const auto populate = [&path](PanelsManager& manager)
    {
        auto& primary = manager.CreatePanel<QuietPanel>("Primary");
        primary.SetTabFactory([&manager](const std::string& id) -> UI::Panel&
                              { return manager.CreatePanel<QuietPanel>(id); });
        manager.SetSurfaceSize({1000.0f, 600.0f});
        manager.InitializeLayout(path);
    };
    {
        PanelsManager manager;
        populate(manager);
        auto& primary = manager.GetPanelAs<QuietPanel>("Primary");
        ASSERT_NE(manager.CreateAdditionalTab(primary), nullptr);
        ASSERT_NE(manager.CreateAdditionalTab(primary), nullptr);
        ASSERT_TRUE(manager.RemovePanel("Primary (2)"));
        manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tPrimary\nL\t0\tPrimary (3)\n");
        EditorViewHost host;
        host.Sync(manager, {1000.0f, 600.0f}, 1u);
        ASSERT_TRUE(manager.SaveLayout());
    }
    PanelsManager manager;
    populate(manager);
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* third = manager.GetRegistry().Find("Primary (3)");
    ASSERT_NE(third, nullptr);
    EXPECT_FALSE(manager.HasPanel("Primary (2)"));
    auto& primary = manager.GetPanelAs<QuietPanel>("Primary");
    Maths::Vector2 local{};
    EXPECT_EQ(host.FindPanelContentAt({50.0f, 100.0f}, local), &primary);
    EXPECT_EQ(host.FindPanelContentAt({550.0f, 100.0f}, local), third);
    EXPECT_FLOAT_EQ(local.x, 50.0f);
    EXPECT_EQ(host.FindPanelContentAt({550.0f, 10.0f}, local), nullptr);
    third->Focus();
    EXPECT_EQ(manager.GetRegistry().GetFocused(), third);
    EXPECT_FALSE(primary.IsFocused());
    auto* added = manager.CreateAdditionalTab(primary);
    ASSERT_NE(added, nullptr);
    EXPECT_EQ(added->GetIdentity(), "Primary (2)");
    EXPECT_EQ(manager.GetRegistry().Find("Primary (3)"), third);
    std::filesystem::remove(path);
    auto tree = path;
    std::filesystem::remove(tree.replace_extension(".docktree"));
}

TEST(EditorViewHostLayoutTests, ClosingANumberedTabReturnsFocusAndReleasesTheInstance)
{
    PanelsManager manager;
    auto& primary = manager.CreatePanel<QuietPanel>("Primary");
    primary.SetTabFactory([&manager](const std::string& id) -> UI::Panel&
                          { return manager.CreatePanel<QuietPanel>(id); });
    auto* second = manager.CreateAdditionalTab(primary);
    ASSERT_NE(second, nullptr);
    int closed = 0;
    second->OnClosed() = [&closed]
    { ++closed; };
    second->Focus();
    manager.SetWorkspaceLayout("L\t1\tPrimary\tPrimary (2)\n");
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* area = host.FindDockContaining("Primary (2)");
    ASSERT_NE(area, nullptr);
    ASSERT_EQ(area->GetSelected(), area->GetPane(1u));
    const auto tab = area->GetTabRect(1u);
    auto close = PointerEvent(UI::UIEventType::PointerDown, {tab.x + 8.0f, tab.y + 8.0f});
    close.mouseButton = 2u;
    ASSERT_TRUE(host.Dispatch(close));
    EXPECT_EQ(closed, 1);
    EXPECT_EQ(manager.GetRegistry().GetFocused(), &primary);
    EXPECT_EQ(manager.CaptureLayout().size(), 1u);
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    EXPECT_FALSE(manager.HasPanel("Primary (2)"));
    EXPECT_EQ(manager.GetRegistry().Find("Primary (2)"), nullptr);
    EXPECT_EQ(manager.GetRegistry().GetFocused(), &primary);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::ContextMenu, {10.0f, 10.0f})));
    const auto rows = area->GetTabMenuItemRects();
    ASSERT_GE(rows.size(), 4u);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown, {rows[3].x + 10.0f, rows[3].y + 8.0f})));
    const auto submenu = area->GetTabMenuSubmenuItemRects();
    ASSERT_EQ(submenu.size(), 1u);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown, {submenu[0].x + 10.0f, submenu[0].y + 8.0f})));
    ASSERT_NE(area->GetSelected(), nullptr);
    EXPECT_EQ(area->GetSelected()->GetTitle(), "Primary (2)");
}

TEST(EditorViewHostLayoutTests, SwitchingLayoutsRecreatesOnlyTheirNumberedTabsAndFloatingWindows)
{
    const auto directory = std::filesystem::temp_directory_path() / ("NullusTabLayouts-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    PanelsManager manager;
    auto& primary = manager.CreatePanel<QuietPanel>("Primary");
    primary.SetTabFactory([&manager](const std::string& id) -> UI::Panel&
                          { return manager.CreatePanel<QuietPanel>(id); });
    manager.SetSurfaceSize({1000.0f, 600.0f});
    manager.InitializeLayout(directory / "editor.docklayout");
    manager.SetWorkspaceLayout("L\t0\tPrimary\n");
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    ASSERT_TRUE(manager.SaveCustomLayout("Single"));
    auto* additional = manager.CreateAdditionalTab(primary);
    ASSERT_NE(additional, nullptr);
    additional->SetDock(UI::EPanelDock::Floating);
    additional->SetFloatingGroup("float/test");
    additional->SetRect({160.0f, 80.0f, 350.0f, 220.0f});
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    ASSERT_TRUE(manager.SaveCustomLayout("Multiple"));
    auto& unrelated = manager.CreatePanel<QuietPanel>("Primary (42)");
    ASSERT_TRUE(manager.LoadCustomLayout("Single"));
    host.Sync(manager, {1000.0f, 600.0f}, 3u);
    EXPECT_FALSE(manager.HasPanel("Primary (2)"));
    EXPECT_EQ(host.FindDockContaining("Primary (2)"), nullptr);
    EXPECT_TRUE(unrelated.IsOpened());
    ASSERT_TRUE(manager.LoadCustomLayout("Multiple"));
    host.Sync(manager, {1000.0f, 600.0f}, 4u);
    auto* restored = host.FindDockContaining("Primary (2)");
    ASSERT_NE(restored, nullptr);
    ASSERT_NE(restored->GetWindow(), nullptr);
    EXPECT_EQ(restored->GetWindow()->GetIdentity(), "float/test");
    manager.ResetLayout();
    host.Sync(manager, {1000.0f, 600.0f}, 5u);
    EXPECT_FALSE(manager.HasPanel("Primary (2)"));
    EXPECT_TRUE(unrelated.IsOpened());
    EXPECT_TRUE(manager.DeleteCustomLayout("Single"));
    EXPECT_TRUE(manager.DeleteCustomLayout("Multiple"));
    std::filesystem::remove(directory / "Layouts");
    std::filesystem::remove(directory);
}

TEST(EditorViewHostLayoutTests, NativeFloatingCloseVetoPreservesAllTabsAndCallbacks)
{
    PanelsManager manager;
    auto& primary = manager.CreatePanel<QuietPanel>("Primary");
    primary.SetTabFactory([&manager](const std::string& id) -> UI::Panel&
                          { return manager.CreatePanel<VetoClosePanel>(id); });
    auto* first = manager.CreateAdditionalTab(primary);
    auto* second = manager.CreateAdditionalTab(primary);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    int closed = 0;
    for (auto* panel : {first, second})
    {
        panel->SetDock(UI::EPanelDock::Floating);
        panel->SetFloatingGroup("float/shared");
        panel->SetRect({180.0f, 100.0f, 440.0f, 250.0f});
        panel->OnClosed() = [&closed]
        { ++closed; };
    }
    manager.GetPanelAs<VetoClosePanel>("Primary (2)").allowClose = true;
    EditorViewHost host;
    host.SetFloatingWindowPresenter([](UI::DockWindow&, const std::string&) {}, [](const std::string&) {});
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    EXPECT_FALSE(host.CloseNativeFloating("float/shared"));
    EXPECT_EQ(closed, 0);
    EXPECT_TRUE(first->IsOpened());
    EXPECT_TRUE(second->IsOpened());
    manager.GetPanelAs<VetoClosePanel>("Primary (3)").allowClose = true;
    EXPECT_TRUE(host.CloseNativeFloating("float/shared"));
    EXPECT_EQ(closed, 2);
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    EXPECT_FALSE(manager.HasPanel("Primary (2)"));
    EXPECT_FALSE(manager.HasPanel("Primary (3)"));
    EXPECT_EQ(manager.GetRegistry().GetPanels().size(), 1u);
}

TEST(EditorViewHostLayoutTests, NativeFloatingTabSelectionFocusesTheNewInstance)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Main");
    for (const auto* id : {"Primary", "Primary (2)"})
    {
        auto& panel = manager.CreatePanel<QuietPanel>(id);
        panel.SetDock(UI::EPanelDock::Floating);
        panel.SetFloatingGroup("float/shared");
        panel.SetRect({260.0f, 120.0f, 460.0f, 300.0f});
    }

    EditorViewHost host;
    host.SetFloatingWindowPresenter([](UI::DockWindow&, const std::string&) {}, [](const std::string&) {});
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* area = host.FindDockContaining("Primary");
    ASSERT_NE(area, nullptr);
    ASSERT_EQ(area->GetPaneCount(), 2u);
    auto* window = area->GetWindow();
    ASSERT_NE(window, nullptr);
    const auto rect = window->GetRect();
    for (const auto index : {0u, 1u, 0u})
    {
        const auto tab = area->GetTabRect(index);
        const Maths::Vector2 local{tab.x + 10.0f - rect.x, tab.y + 8.0f - rect.y};
        ASSERT_TRUE(host.DispatchNativeFloating(*window, PointerEvent(UI::UIEventType::PointerDown, local)));
        ASSERT_EQ(area->GetSelected(), area->GetPane(index));
        EXPECT_EQ(manager.GetRegistry().GetFocused(), manager.GetRegistry().Find(area->GetSelected()->GetTitle()));
        host.DispatchNativeFloating(*window, PointerEvent(UI::UIEventType::PointerUp, local));
    }
}

TEST(EditorViewHostLayoutTests, DragContentTargetsOnlyTheVisibleInstanceIncludingMaximizeAndFloatingOverlap)
{
    PanelsManager manager;
    auto& first = manager.CreatePanel<QuietPanel>("First");
    auto& second = manager.CreatePanel<QuietPanel>("Second");
    auto& floating = manager.CreatePanel<QuietPanel>("Floating");
    floating.SetDock(UI::EPanelDock::Floating);
    floating.SetRect({200.0f, 100.0f, 320.0f, 260.0f});
    manager.SetWorkspaceLayout("L\t1\tFirst\tSecond\n");
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    Maths::Vector2 local{};
    EXPECT_EQ(host.FindPanelContentAt({120.0f, 120.0f}, local), &second);
    EXPECT_EQ(host.FindPanelContentAt({210.0f, 105.0f}, local), nullptr);
    EXPECT_EQ(host.FindPanelContentAt({260.0f, 180.0f}, local), &floating);
    auto* view = FindView(host, "Floating");
    ASSERT_NE(view, nullptr);
    EXPECT_FLOAT_EQ(local.x, 260.0f - view->GetRect().x);
    EXPECT_FLOAT_EQ(local.y, 180.0f - view->GetRect().y);
    auto* selected = FindView(host, "First");
    ASSERT_NE(selected, nullptr);
    host.GetMainWindow()->ToggleMaximize(*selected);
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    EXPECT_EQ(host.FindPanelContentAt({120.0f, 120.0f}, local), &first);
    EXPECT_EQ(host.FindPanelContentAt({260.0f, 180.0f}, local), &floating);
}

TEST(EditorViewHostLayoutTests, MaximizedTabRestoresFromTheWindowAfterSync)
{
    PanelsManager manager;
    manager.CreatePanel<FixedChromePanel>("Top", UI::EPanelDock::Top, 26.0f);
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");
    manager.SetWorkspaceLayout("S\tH\t0.4\nL\t0\tOne\nL\t0\tTwo\n");
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    const auto layout = manager.GetWorkspaceLayout();
    auto* second = host.FindDockContaining("Two");
    ASSERT_NE(second, nullptr);
    const auto tab = second->GetTabRect(0u);
    auto press = PointerEvent(UI::UIEventType::PointerDown, {tab.x + 10.0f, tab.y + 8.0f});
    press.clickCount = 2u;
    ASSERT_TRUE(host.Dispatch(press));
    auto* window = host.GetMainWindow();
    ASSERT_TRUE(window->IsMaximized());
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    UI::UIDrawSnapshot frame;
    ASSERT_TRUE(host.BuildFrame(frame, 2u));
    press.position = {10.0f, tab.y + 8.0f};
    EXPECT_EQ(window->GetSelectedAt(press.position), second->GetSelected());
    ASSERT_TRUE(host.Dispatch(press));
    EXPECT_FALSE(window->IsMaximized());
    EXPECT_EQ(host.GetWorkspaceDock()->CaptureLayout(), layout);
    EXPECT_FLOAT_EQ(second->GetSelected()->GetRect().x, tab.x);
}

TEST(EditorViewHostLayoutTests, RootTopDropChangesTheAxisOfASingleLeaf)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");
    manager.SetWorkspaceLayout("L\t0\tOne\tTwo\n");
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* source = host.FindDockContaining("One");
    ASSERT_NE(source, nullptr);
    const auto tab = source->GetTabRect(0u);
    const NLS::Maths::Vector2 drop{500.0f, -10.0f};
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown, {tab.x + 10.0f, tab.y + 8.0f})));
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, drop)));
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, drop)));
    auto* workspace = host.GetWorkspaceDock();
    ASSERT_EQ(workspace->GetOrientation(), UI::DockSplitOrientation::Vertical);
    ASSERT_EQ(workspace->GetChildCount(), 2u);
    EXPECT_FLOAT_EQ(workspace->GetChild(0u)->GetRect().height, 200.0f);
    EXPECT_FLOAT_EQ(workspace->GetChild(1u)->GetRect().height, 400.0f);
}

TEST(EditorViewHostLayoutTests, ReorderingATabRunsRemovalAndAdditionHooks)
{
    PanelsManager manager;
    auto& first = manager.CreatePanel<HookPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");
    manager.SetWorkspaceLayout("L\t0\tOne\tTwo\n");
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* area = host.FindDockContaining("One");
    ASSERT_NE(area, nullptr);
    const auto tab = area->GetTabRect(0u);
    const NLS::Maths::Vector2 drop{tab.x + 35.0f, tab.y + 32.0f};
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown, {tab.x + 10.0f, tab.y + 8.0f})));
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, drop)));
    ASSERT_TRUE(area->HasDragPreviewTab());
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, drop)));
    ASSERT_EQ(area->GetPaneCount(), 2u);
    EXPECT_EQ(area->GetPane(1u)->GetTitle(), "One");
    EXPECT_EQ(first.detached, 1);
    EXPECT_EQ(first.removed, 1);
    EXPECT_EQ(first.added, 1);
}

TEST(EditorViewHostLayoutTests, CanMaximizeDisablesTheMaximizeRow)
{
    PanelsManager manager;
    manager.CreatePanel<NonMaximizablePanel>("Fixed");
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);

    auto* area = host.FindDockContaining("Fixed");
    ASSERT_NE(area, nullptr);
    UI::UIInputEvent context;
    context.type = UI::UIEventType::ContextMenu;
    const auto tab = area->GetTabRect(0u);
    context.position = {tab.x + 4.0f, tab.y + 8.0f};
    ASSERT_TRUE(host.Dispatch(context));
    ASSERT_TRUE(area->IsTabMenuOpen());
    // Maximize is disabled when EditorWindow.CanMaximize() returns false.
    const auto labels = area->GetTabMenuLabels();
    ASSERT_FALSE(labels.empty());
    EXPECT_EQ(labels.front(), "Maximize");
    EXPECT_FALSE(area->IsTabMenuItemEnabled(0u)) << "a non-maximizable pane disables the row";
}

TEST(EditorViewHostLayoutTests, FloatingWindowCaptionButtonsAppearOnTheTopRightPaneOnly)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Main");
    manager.CreatePanel<QuietPanel>("Float");
    auto* floating = manager.GetRegistry().Find("Float");
    ASSERT_NE(floating, nullptr);
    floating->SetDock(UI::EPanelDock::Floating);
    floating->SetFloatingGroup("float/Float");
    floating->SetRect({700.0f, 120.0f, 260.0f, 200.0f});

    EditorViewHost host;
    host.SetFloatingWindowPresenter(
        [](UI::DockWindow&, const std::string&) {},
        [](const std::string&) {});
    host.Sync(manager, {1000.0f, 600.0f}, 1u);

    auto* area = host.FindDockContaining("Float");
    ASSERT_NE(area, nullptr);
    EXPECT_TRUE(area->AreWindowControlsVisible())
        << "a lone floating pane is the top-right pane";
}

TEST(EditorViewHostLayoutTests, TabDetachedAndNewWindowHooksReachThePanel)
{
    PanelsManager manager;
    auto& one = manager.CreatePanel<HookPanel>("One");
    auto& two = manager.CreatePanel<HookPanel>("Two");

    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tOne\nL\t0\tTwo\n");
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    auto* workspace = host.GetWorkspaceDock();
    ASSERT_NE(workspace, nullptr);

    auto* source = host.FindDockContaining("One");
    auto* target = host.FindDockContaining("Two");
    ASSERT_NE(source, nullptr);
    ASSERT_NE(target, nullptr);
    const auto sourceTab = source->GetTabRect(0u);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                           {sourceTab.x + sourceTab.width * 0.5f, sourceTab.y + sourceTab.height * 0.5f})));
    const auto targetRect = target->GetRect();
    const NLS::Maths::Vector2 over{targetRect.x + 8.0f, targetRect.y + 6.0f};
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, over)));
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, over)));
    EXPECT_EQ(one.dragging, 1);
    EXPECT_EQ(one.detached, 1);
    EXPECT_EQ(one.removed, 1);
    // The dragged pane is re-added to the target strip, so OnAddedAsTab fires for it.
    EXPECT_EQ(one.added, 1) << "re-added to the destination strip";

    auto* merged = host.FindDockContaining("Two");
    ASSERT_NE(merged, nullptr);
    const auto mergedTab = merged->GetTabRect(merged->IndexOfPane(*FindView(host, "Two")));
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                           {mergedTab.x + mergedTab.width * 0.5f, mergedTab.y + mergedTab.height * 0.5f})));
    const auto mergedRect = merged->GetRect();
    const NLS::Maths::Vector2 centre{mergedRect.x + mergedRect.width * 0.5f,
                                     mergedRect.y + mergedRect.height * 0.5f};
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, centre)));
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, centre)));
    EXPECT_EQ(two.dragging, 1);
    EXPECT_EQ(two.newWindows, 1);
    EXPECT_EQ(two.removed, 1) << "the pane leaves the target strip for its new window";
}

// The host builds the tab-strip lock and data-mode buttons from the selected panel's state model,
// and the buttons call back into that panel.
TEST(EditorViewHostLayoutTests, LockAndDataModeButtonsDriveTheSelectedPanel)
{
    PanelsManager manager;
    manager.CreatePanel<LockableQuietPanel>("Lockable");
    EditorViewHost host;
    host.SetTabIconResolver([](const IconId icon)
                            {
        UI::IconButtonSpec spec;
        spec.textureId = icon == InspectorUnlock ? 101u : icon == InspectorLock ? 102u : icon == InspectorLayer ? 103u : 0u;
        return spec; });
    host.Sync(manager, {1000.0f, 600.0f}, 1u);

    auto* area = host.FindDockContaining("Lockable");
    ASSERT_NE(area, nullptr);
    ASSERT_EQ(area->GetTabExtraButtonCount(), 2u);

    const auto checkIcons = [](UI::DockArea& dock, uint64_t lockTexture)
    {
        UI::UIDrawSnapshot strip;
        ASSERT_TRUE(dock.BuildTabStrip(strip));
        ASSERT_EQ(strip.textRuns.size(), 1u);
        EXPECT_EQ(strip.textRuns.front().text, "Lockable");
        std::vector<uint64_t> textures;
        for (const auto& batch : strip.batches)
            if (batch.textureId)
                textures.push_back(batch.textureId);
        EXPECT_EQ(textures, (std::vector<uint64_t>{lockTexture, 103u}));
    };
    checkIcons(*area, 101u);

    const auto lockRect = area->GetTabExtraButtonRect(0u);
    ASSERT_GT(lockRect.width, 0.0f);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                           {lockRect.x + 4.0f, lockRect.y + 8.0f})));
    auto* panel = manager.GetRegistry().Find("Lockable");
    ASSERT_NE(panel, nullptr);
    EXPECT_TRUE(panel->IsLocked());

    const auto dataRect = area->GetTabExtraButtonRect(1u);
    ASSERT_GT(dataRect.width, 0.0f);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                           {dataRect.x + 4.0f, dataRect.y + 8.0f})));
    EXPECT_EQ(panel->GetDataMode(), 1u);
    EXPECT_EQ(panel->GetDataModeName(panel->GetDataMode()), std::string("Debug"));

    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    area = host.FindDockContaining("Lockable");
    ASSERT_NE(area, nullptr);
    EXPECT_EQ(area->GetTabExtraButtonCount(), 2u);
    EXPECT_TRUE(panel->IsLocked());
    checkIcons(*area, 102u);
}

// ContainerWindow.CanClose lets a panel veto a user close. The tab survives the veto and
// only a later close that the panel allows removes it.
TEST(EditorViewHostLayoutTests, ACloseVetoKeepsTheTab)
{
    PanelsManager manager;
    auto& panel = manager.CreatePanel<VetoClosePanel>("Veto");
    manager.CreatePanel<QuietPanel>("Other");
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    // Two panes keep AllowTabAction true, so the middle-click close reaches CanClose.
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tVeto\nL\t0\tOther\n");
    host.Sync(manager, {1000.0f, 600.0f}, 2u);

    auto* area = host.FindDockContaining("Veto");
    ASSERT_NE(area, nullptr);
    const auto tab = area->GetTabRect(0u);
    UI::UIInputEvent middle = PointerEvent(UI::UIEventType::PointerDown,
                                           {tab.x + tab.width * 0.5f, tab.y + tab.height * 0.5f});
    middle.mouseButton = 2u;
    ASSERT_TRUE(host.Dispatch(middle));
    EXPECT_NE(host.FindDockContaining("Veto"), nullptr);

    panel.allowClose = true;
    area = host.FindDockContaining("Veto");
    ASSERT_NE(area, nullptr);
    const auto closingTab = area->GetTabRect(0u);
    UI::UIInputEvent closing = PointerEvent(UI::UIEventType::PointerDown,
                                            {closingTab.x + closingTab.width * 0.5f, closingTab.y + closingTab.height * 0.5f});
    closing.mouseButton = 2u;
    ASSERT_TRUE(host.Dispatch(closing));
    EXPECT_EQ(host.FindDockContaining("Veto"), nullptr);
}

// HostView.windowActions: a panel contributes buttons that the tab strip shows to the
// right of the standard lock/data-mode buttons, and clicking one runs the panel's action.
TEST(EditorViewHostLayoutTests, PanelWindowActionsBecomeTabButtons)
{
    PanelsManager manager;
    auto& panel = manager.CreatePanel<ActionPanel>("Action");
    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);

    auto* area = host.FindDockContaining("Action");
    ASSERT_NE(area, nullptr);
    ASSERT_EQ(area->GetTabExtraButtonCount(), 1u);

    const auto actionRect = area->GetTabExtraButtonRect(0u);
    ASSERT_GT(actionRect.width, 0.0f);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                           {actionRect.x + 4.0f, actionRect.y + 8.0f})));
    EXPECT_EQ(panel.clicks, 1);

    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    area = host.FindDockContaining("Action");
    ASSERT_NE(area, nullptr);
    EXPECT_EQ(area->GetTabExtraButtonCount(), 1u);
}

// Panels that share a floating group are tabs of one window. The window object survives the next
// Sync, unlike the old rebuild-every-frame path that split every pane into its own window.
TEST(EditorViewHostLayoutTests, FloatingPanelsWithTheSameGroupShareOneWindow)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Main");
    manager.CreatePanel<QuietPanel>("FloatA");
    manager.CreatePanel<QuietPanel>("FloatB");

    const NLS::Maths::Rect rect{640.0f, 120.0f, 260.0f, 200.0f};
    for (const auto* identity : {"FloatA", "FloatB"})
    {
        auto* panel = manager.GetRegistry().Find(identity);
        ASSERT_NE(panel, nullptr);
        panel->SetDock(UI::EPanelDock::Floating);
        panel->SetFloatingGroup("float/shared");
        panel->SetRect(rect);
    }

    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* areaA = host.FindDockContaining("FloatA");
    auto* areaB = host.FindDockContaining("FloatB");
    ASSERT_NE(areaA, nullptr);
    ASSERT_EQ(areaA, areaB);
    EXPECT_EQ(areaA->GetPaneCount(), 2u);
    auto* window = areaA->GetWindow();
    ASSERT_NE(window, nullptr);
    EXPECT_EQ(window->GetIdentity(), std::string("float/shared"));

    const auto a = manager.GetRegistry().Find("FloatA");
    const auto b = manager.GetRegistry().Find("FloatB");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_FLOAT_EQ(a->GetRect().width, window->GetRect().width);
    EXPECT_FLOAT_EQ(b->GetRect().width, window->GetRect().width);
    EXPECT_EQ(a->GetFloatingGroup(), std::string("float/shared"));

    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    auto* afterSync = host.FindDockContaining("FloatA");
    ASSERT_NE(afterSync, nullptr);
    EXPECT_EQ(afterSync->GetWindow(), window);
    EXPECT_EQ(afterSync->GetPaneCount(), 2u);
    EXPECT_EQ(host.FindDockContaining("FloatB"), afterSync);

    // The panel state file carries the shared group and the window rect, and the new ninth field
    // round-trips without losing older eight-field lines.
    const auto saved = manager.CaptureLayout();
    const auto findState = [&saved](const std::string& identity) -> const UI::SavedPanelState*
    {
        for (const auto& state : saved)
            if (state.identity == identity)
                return &state;
        return nullptr;
    };
    const auto* savedA = findState("FloatA");
    const auto* savedB = findState("FloatB");
    ASSERT_NE(savedA, nullptr);
    ASSERT_NE(savedB, nullptr);
    EXPECT_EQ(savedA->floatingGroup, std::string("float/shared"));
    EXPECT_EQ(savedB->floatingGroup, std::string("float/shared"));
    EXPECT_EQ(savedA->dock, UI::EPanelDock::Floating);
    EXPECT_FLOAT_EQ(savedA->floatingFraction.width, window->GetRect().width / 1000.0f);

    const auto text = UI::DockLayoutPersistence::Serialise(saved);
    const auto parsed = UI::DockLayoutPersistence::Deserialise(text);
    EXPECT_EQ(parsed.size(), saved.size());
    for (const auto& state : parsed)
        if (state.identity == "FloatA" || state.identity == "FloatB")
            EXPECT_EQ(state.floatingGroup, std::string("float/shared"));

    const std::string legacy = "old\tfloating\t1\t0.0000\t0.1000\t0.1000\t0.3000\t0.4000\n";
    const auto legacyParsed = UI::DockLayoutPersistence::Deserialise(legacy);
    ASSERT_EQ(legacyParsed.size(), 1u);
    EXPECT_TRUE(legacyParsed[0].floatingGroup.empty());
}

// A production presenter renders host floating groups in native windows. Native input comes back
// through the host, so dragging a tab out of a floating window and releasing it on the workspace
// edge moves the pane into the workspace and closes the now-empty float.
TEST(EditorViewHostLayoutTests, FloatingPlacementPreservesNegativeOriginsAndFitsTheAvailableDisplay)
{
    const Maths::Rect work{-1920.0f, -1080.0f, 1920.0f, 1040.0f};
    const auto oversized = FitFloatingDock({100.0f, -2100.0f, 3000.0f, 1500.0f}, work);
    EXPECT_FLOAT_EQ(oversized.x, work.x);
    EXPECT_FLOAT_EQ(oversized.y, work.y);
    EXPECT_FLOAT_EQ(oversized.width, work.width);
    EXPECT_FLOAT_EQ(oversized.height, work.height);
    const auto restored = FitFloatingDock({-150.0f, -30.0f, 400.0f, 220.0f}, work);
    EXPECT_FLOAT_EQ(restored.x, -400.0f);
    EXPECT_FLOAT_EQ(restored.y, -260.0f);
    const auto preview = DockPreviewPixels({-99.2f, -0.1f, 120.85f, 0.9f});
    EXPECT_FLOAT_EQ(preview.x, -100.0f);
    EXPECT_FLOAT_EQ(preview.y, -1.0f);
    EXPECT_FLOAT_EQ(preview.width, 120.0f);
    EXPECT_FLOAT_EQ(preview.height, 1.0f);
}

TEST(EditorViewHostLayoutTests, HierarchyDragOverItsOwnContentCanCancelFloatAndRedockOverTheSameEdge)
{
    PanelsManager manager;
    auto& panel = manager.CreatePanel<HookPanel>("Hierarchy");
    manager.CreatePanel<QuietPanel>("Scene");
    manager.SetWorkspaceLayout("S\tH\t0.25\nL\t0\tHierarchy\nL\t0\tScene\n");
    EditorViewHost host;
    host.SetNativeDockAreasEnabled(true);
    host.SetFloatingWindowPresenter([](UI::DockWindow&, const std::string&) {}, [](const std::string&) {});
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* area = host.FindDockContaining("Hierarchy");
    ASSERT_NE(area, nullptr);
    const auto layout = host.GetWorkspaceDock()->CaptureLayout();
    const auto dragDown = [&]()
    {
        ASSERT_TRUE(host.DispatchNativeDockArea(*area, PointerEvent(UI::UIEventType::PointerDown, {24.0f, 10.0f})));
        ASSERT_TRUE(host.DispatchNativeDockArea(*area, PointerEvent(UI::UIEventType::PointerMove, {24.0f, 120.0f})));
        EXPECT_TRUE(host.IsDraggingTab());
        EXPECT_EQ(area->GetDragPreviewZone(), UI::DockDropZone::None);
        EXPECT_FALSE(area->HasDragPreviewTab());
    };
    dragDown();
    UI::UIInputEvent escape;
    escape.type = UI::UIEventType::KeyDown;
    escape.keyCode = 27u;
    ASSERT_TRUE(host.DispatchNativeDockArea(*area, escape));
    EXPECT_FALSE(host.IsTabDragActive());
    EXPECT_EQ(host.GetWorkspaceDock()->CaptureLayout(), layout);
    EXPECT_EQ(panel.newWindows, 0);
    dragDown();
    ASSERT_TRUE(host.DispatchNativeDockArea(*area, PointerEvent(UI::UIEventType::PointerUp, {24.0f, 120.0f})));
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    EXPECT_EQ(panel.newWindows, 1);
    EXPECT_EQ(panel.GetDock(), UI::EPanelDock::Floating);
    EXPECT_EQ(host.GetWorkspaceDock()->GetPaneCount(), 1u);
    auto* floating = host.FindDockContaining("Hierarchy");
    ASSERT_NE(floating, nullptr);
    auto* window = floating->GetWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_FALSE(window->IsMainWindow());
    host.SetNativeFloatingRect(window->GetIdentity(), {0.0f, 0.0f, 360.0f, 550.0f});
    ASSERT_TRUE(host.DispatchNativeFloating(*window, PointerEvent(UI::UIEventType::PointerDown, {30.0f, 12.0f})));
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, {5.0f, 300.0f})));
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, {5.0f, 300.0f})));
    host.Sync(manager, {1000.0f, 600.0f}, 3u);
    EXPECT_EQ(panel.GetDock(), UI::EPanelDock::Left);
    ASSERT_NE(host.FindDockContaining("Hierarchy"), nullptr);
    EXPECT_EQ(host.FindDockContaining("Hierarchy")->GetWindow(), host.GetMainWindow());
    EXPECT_FLOAT_EQ(host.FindDockContaining("Hierarchy")->GetRect().width, 200.0f);
}

TEST(EditorViewHostLayoutTests, FloatingDragFollowsItsPointerThroughChildAndMainWindows)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Main");
    auto& panel = manager.CreatePanel<QuietPanel>("Float");
    panel.SetDock(UI::EPanelDock::Floating);
    panel.SetFloatingGroup("float/Float");
    panel.SetRect({700.0f, 120.0f, 220.0f, 180.0f});
    manager.SetWorkspaceLayout("L\t0\tMain\n");
    EditorViewHost host;
    host.SetNativeDockAreasEnabled(true);
    host.SetFloatingWindowPresenter([](UI::DockWindow&, const std::string&) {}, [](const std::string&) {});
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    auto* source = host.FindDockContaining("Float");
    auto* target = host.FindDockContaining("Main");
    ASSERT_NE(source, nullptr);
    ASSERT_NE(target, nullptr);
    auto& window = *source->GetWindow();
    const auto tab = source->GetTabRect(0u);
    const Maths::Vector2 press{tab.x + 10.0f - window.GetRect().x, tab.y + 10.0f - window.GetRect().y};
    ASSERT_TRUE(host.DispatchNativeFloating(window, PointerEvent(UI::UIEventType::PointerDown, press)));
    const Maths::Vector2 drop{45.0f, 10.0f};
    ASSERT_TRUE(host.DispatchNativeDockArea(*target, PointerEvent(UI::UIEventType::PointerMove, drop)));
    ASSERT_TRUE(host.IsDraggingTab());
    ASSERT_TRUE(target->HasDragPreviewTab());
    auto middle = PointerEvent(UI::UIEventType::PointerUp, drop);
    middle.mouseButton = 2u;
    EXPECT_FALSE(host.Dispatch(middle));
    EXPECT_FALSE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, drop, 0u)));
    EXPECT_FALSE(host.DispatchNativeFloating(window, PointerEvent(UI::UIEventType::PointerCancel, press, 0u)));
    EXPECT_TRUE(target->HasDragPreviewTab());
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, drop)));
    EXPECT_FALSE(host.IsTabDragActive());
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    EXPECT_EQ(host.FindDockContaining("Float"), target);
    EXPECT_TRUE(panel.GetFloatingGroup().empty());
    EXPECT_EQ(target->GetSelected()->GetTitle(), "Float");
}

TEST(EditorViewHostLayoutTests, ANativeFloatingTabCanBeDockedBackIntoTheWorkspace)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Main");
    manager.CreatePanel<QuietPanel>("Side");
    manager.CreatePanel<QuietPanel>("Float");

    auto* floating = manager.GetRegistry().Find("Float");
    ASSERT_NE(floating, nullptr);
    floating->SetDock(UI::EPanelDock::Floating);
    floating->SetFloatingGroup("float/Float");
    floating->SetRect({700.0f, 120.0f, 220.0f, 180.0f});

    EditorViewHost host;
    std::vector<std::string> presented;
    std::vector<std::string> closed;
    host.SetFloatingWindowPresenter(
        [&presented](UI::DockWindow& dock, const std::string&)
        {
            presented.push_back(dock.GetIdentity());
        },
        [&closed](const std::string& identity)
        { closed.push_back(identity); });

    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tMain\nL\t0\tSide\n");
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    auto* workspace = host.GetWorkspaceDock();
    ASSERT_NE(workspace, nullptr);
    auto* floatingArea = host.FindDockContaining("Float");
    ASSERT_NE(floatingArea, nullptr);
    auto* window = floatingArea->GetWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_FALSE(presented.empty());
    EXPECT_EQ(presented.back(), window->GetIdentity());

    const auto windowRect = window->GetRect();
    const auto tabRect = floatingArea->GetTabRect(0u);
    ASSERT_GT(tabRect.width, 0.0f);
    UI::UIInputEvent input;
    input.pointerId = 13u;
    input.type = UI::UIEventType::PointerDown;
    input.position = {tabRect.x + tabRect.width * 0.5f - windowRect.x,
                      tabRect.y + tabRect.height * 0.5f - windowRect.y};
    ASSERT_TRUE(host.DispatchNativeFloating(*window, input));
    ASSERT_TRUE(host.IsTabDragActive());

    const auto workspaceRect = workspace->GetRect();
    input.type = UI::UIEventType::PointerMove;
    input.position = {workspaceRect.x + 5.0f - windowRect.x,
                      workspaceRect.y + 100.0f - windowRect.y};
    ASSERT_TRUE(host.DispatchNativeFloating(*window, input));
    ASSERT_TRUE(host.IsDraggingTab());

    input.type = UI::UIEventType::PointerUp;
    ASSERT_TRUE(host.DispatchNativeFloating(*window, input));
    EXPECT_FALSE(host.IsTabDragActive());
    EXPECT_EQ(workspace->GetPaneCount(), 3u);
    ASSERT_NE(host.FindDockContaining("Float"), nullptr);
    EXPECT_FLOAT_EQ(host.FindDockContaining("Float")->GetRect().width, 200.0f);
    EXPECT_FLOAT_EQ(host.FindDockContaining("Main")->GetRect().width, 300.0f);
    EXPECT_FLOAT_EQ(host.FindDockContaining("Side")->GetRect().width, 500.0f);
    EXPECT_EQ(floating->GetDock(), UI::EPanelDock::Left);
    EXPECT_TRUE(floating->GetFloatingGroup().empty());

    host.Sync(manager, {1000.0f, 600.0f}, 3u);
    EXPECT_NE(std::find(closed.begin(), closed.end(), std::string("float/Float")), closed.end());
}

// Dropping a pane on a floating window's tab strip joins that window's tab group and keeps the group
// through the next Sync.
TEST(EditorViewHostLayoutTests, APaneDroppedOnAFloatingTabStripJoinsItsWindow)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("One");
    manager.CreatePanel<QuietPanel>("Two");
    manager.CreatePanel<QuietPanel>("Float");

    auto* floating = manager.GetRegistry().Find("Float");
    ASSERT_NE(floating, nullptr);
    floating->SetDock(UI::EPanelDock::Floating);
    floating->SetRect({700.0f, 120.0f, 220.0f, 180.0f});

    EditorViewHost host;
    host.Sync(manager, {1000.0f, 600.0f}, 1u);
    manager.SetWorkspaceLayout("S\tH\t0.5\nL\t0\tOne\nL\t0\tTwo\n");
    host.Sync(manager, {1000.0f, 600.0f}, 2u);
    auto* workspace = host.GetWorkspaceDock();
    ASSERT_NE(workspace, nullptr);

    auto* source = host.FindDockContaining("Two");
    auto* floatingArea = host.FindDockContaining("Float");
    ASSERT_NE(source, nullptr);
    ASSERT_NE(floatingArea, nullptr);
    const auto sourceTab = source->GetTabRect(0u);
    ASSERT_GT(sourceTab.width, 0.0f);
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerDown,
                                           {sourceTab.x + sourceTab.width * 0.5f, sourceTab.y + sourceTab.height * 0.5f})));

    const auto floatingRect = floatingArea->GetRect();
    // Stay clear of the left root edge and use the header below the visible tab.
    const NLS::Maths::Vector2 drop{floatingRect.x + 35.0f, floatingRect.y + 30.0f};
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerMove, drop)));
    ASSERT_TRUE(host.IsDraggingTab());
    ASSERT_TRUE(host.Dispatch(PointerEvent(UI::UIEventType::PointerUp, drop)));
    EXPECT_FALSE(host.IsTabDragActive());

    EXPECT_EQ(workspace->GetPaneCount(), 1u);
    auto* target = host.FindDockContaining("Float");
    ASSERT_NE(target, nullptr);
    EXPECT_EQ(target->GetPaneCount(), 2u);
    EXPECT_EQ(host.FindDockContaining("Two"), target);

    host.Sync(manager, {1000.0f, 600.0f}, 3u);
    auto* afterSync = host.FindDockContaining("Two");
    ASSERT_NE(afterSync, nullptr);
    EXPECT_EQ(afterSync, host.FindDockContaining("Float"));
    EXPECT_EQ(afterSync->GetPaneCount(), 2u);
    auto* two = manager.GetRegistry().Find("Two");
    ASSERT_NE(two, nullptr);
    EXPECT_EQ(two->GetDock(), UI::EPanelDock::Floating);
    EXPECT_EQ(two->GetFloatingGroup(), afterSync->GetWindow()->GetIdentity());
}

// The fixed top/bottom chrome owns real space in the vertical root split, so the workspace (and the
// native DockArea child windows backed by it) starts below the menu bar and ends above the status
// bar instead of running under them.
TEST(EditorViewHostLayoutTests, TopAndBottomChromeAreReservedAroundTheWorkspace)
{
    PanelsManager manager;
    manager.CreatePanel<QuietPanel>("Center");
    manager.CreatePanel<FixedChromePanel>("Top", UI::EPanelDock::Top, 28.0f);
    manager.CreatePanel<FixedChromePanel>("Bottom", UI::EPanelDock::Bottom, 22.0f);

    EditorViewHost host;
    for (const float scale : {1.0f, 1.25f, 1.5f, 2.0f})
    {
        host.SetDPI(scale);
        host.Sync(manager, {1000.0f, 600.0f}, 1u);
        auto* workspace = host.GetWorkspaceDock();
        ASSERT_NE(workspace, nullptr);
        // Fixed sizes are rounded to the physical pixel grid, so a fractional-DPI layout can differ
        // from the logical request by less than one pixel. The chrome must still own real space and
        // the workspace must sit between it; a ratio bug (the old 10px overlap) fails these.
        const float tolerance = 1.0f / scale;
        EXPECT_NEAR(workspace->GetRect().y, 28.0f, tolerance) << "scale=" << scale;
        EXPECT_NEAR(workspace->GetRect().height, 600.0f - 28.0f - 22.0f, 2.0f * tolerance)
            << "scale=" << scale;

        auto* top = host.FindDockContaining("Top");
        ASSERT_NE(top, nullptr);
        EXPECT_NEAR(top->GetRect().y, 0.0f, 0.01f) << "scale=" << scale;
        EXPECT_NEAR(top->GetRect().height, 28.0f, tolerance) << "scale=" << scale;

        auto* bottom = host.FindDockContaining("Bottom");
        ASSERT_NE(bottom, nullptr);
        EXPECT_NEAR(bottom->GetRect().y, 600.0f - 22.0f, tolerance) << "scale=" << scale;
        EXPECT_NEAR(bottom->GetRect().height, 22.0f, tolerance) << "scale=" << scale;
        EXPECT_LE(workspace->GetRect().y, top->GetRect().y + top->GetRect().height + tolerance)
            << "scale=" << scale;
        EXPECT_LE(bottom->GetRect().y, workspace->GetRect().y + workspace->GetRect().height + tolerance)
            << "scale=" << scale;
    }
}


} // namespace NLS::Editor
