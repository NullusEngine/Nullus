#include "UI/Core/UIModalState.h"
#include "UI/Panels/DockArea.h"
#include "UI/Panels/DockWindow.h"
#include "UI/Panels/GUIView.h"
#include "UI/Panels/Panel.h"
#include "UI/Panels/PanelView.h"
#include "UI/Panels/SplitView.h"

#include <gtest/gtest.h>

#include <chrono>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>

namespace
{
using namespace NLS::UI;

TEST(DockAreaTests, TabStripSelectsThePaneUnderThePoint)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    UIDrawSnapshot strip;
    EXPECT_TRUE(dock.BuildTabStrip(strip));
    EXPECT_EQ(strip.textRuns.size(), 2u);
    EXPECT_EQ(strip.textRuns[0].text, "One");
    EXPECT_EQ(strip.textRuns[1].text, "Two");

    const auto secondTab = dock.GetTabRect(1u);
    EXPECT_GT(secondTab.width, 0.0f);
    EXPECT_EQ(dock.HitTestTab({secondTab.x + 4.0f, secondTab.y + 4.0f}), 1u);
    EXPECT_TRUE(dock.SelectAt({secondTab.x + 4.0f, secondTab.y + 4.0f}));
    EXPECT_EQ(dock.GetSelectedIndex(), 1u);
    EXPECT_EQ(dock.HitTestTab({4.0f, 100.0f}), static_cast<std::size_t>(-1));
}

TEST(DockAreaTests, CompositeIncludesTabsAndSelectedPane)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    auto one = std::make_unique<GUIView>("one", "One");
    one->SetRoot(std::make_unique<UIElement>(UIElementType::Panel, "root"));
    auto two = std::make_unique<GUIView>("two", "Two");
    two->SetRoot(std::make_unique<UIElement>(UIElementType::Panel, "root"));
    dock.AddPane(std::move(one));
    dock.AddPane(std::move(two));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    UIDrawSnapshot snapshot;
    EXPECT_TRUE(dock.BuildComposite(snapshot, 1u));
    EXPECT_EQ(snapshot.textRuns.size(), 2u);
    EXPECT_FALSE(snapshot.batches.empty());
}

TEST(DockAreaTests, DispatchOnATabSelectsItsPane)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    UIInputEvent input;
    input.type = UIEventType::PointerDown;
    const auto secondTab = dock.GetTabRect(1u);
    input.position = {secondTab.x + 4.0f, 8.0f};
    EXPECT_TRUE(dock.Dispatch(input));
    EXPECT_EQ(dock.GetSelectedIndex(), 1u);
}

namespace
{
void ExpectExternalDrop(DockArea& dock, const GUIView& view, const NLS::Maths::Vector2 expected)
{
    DockArea::ExternalDropRequest request;
    ASSERT_TRUE(dock.ConsumeExternalDrop(request));
    EXPECT_EQ(request.view, &view);
    EXPECT_FLOAT_EQ(request.point.x, expected.x);
    EXPECT_FLOAT_EQ(request.point.y, expected.y);
    EXPECT_FALSE(dock.ConsumeExternalDrop(request));
}
} // namespace

TEST(DockAreaTests, TabPressArmsButDoesNotStartADrag)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 300.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    ASSERT_TRUE(dock.BeginTabDrag({10.0f, 8.0f}));
    EXPECT_FALSE(dock.IsDraggingTab());
    EXPECT_TRUE(dock.UpdateTabDrag({12.0f, 9.0f}));
    EXPECT_FALSE(dock.IsDraggingTab());
    EXPECT_FALSE(dock.EndTabDrag({12.0f, 9.0f}));
    EXPECT_EQ(dock.GetPane(0)->GetIdentity(), "one");
    EXPECT_EQ(dock.GetPane(1)->GetIdentity(), "two");
}

TEST(DockAreaTests, TabDragStartsAfterTheDragThresholdAndPreviewsTheDrop)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 300.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    ASSERT_TRUE(dock.BeginTabDrag({10.0f, 8.0f}));
    ASSERT_TRUE(dock.UpdateTabDrag({30.0f, 8.0f}));
    EXPECT_TRUE(dock.IsDraggingTab());

    ASSERT_TRUE(dock.UpdateTabDrag({20.0f, 120.0f}));
    EXPECT_EQ(dock.GetDragPreviewZone(), DockDropZone::Left);
    EXPECT_FLOAT_EQ(dock.GetDragPreviewRect().x, 0.0f);
    // SplitView previews a third of the pane, with a 100 point floor for a 300 point dock.
    EXPECT_FLOAT_EQ(dock.GetDragPreviewRect().width, 100.0f);

    // The centre of a pane is not a split target. A Window drop is reported there, so the dock
    // itself exposes no pane preview.
    ASSERT_TRUE(dock.UpdateTabDrag({160.0f, 120.0f}));
    EXPECT_EQ(dock.GetDragPreviewZone(), DockDropZone::None);

    ASSERT_TRUE(dock.UpdateTabDrag({250.0f, 8.0f}));
    EXPECT_TRUE(dock.HasDragPreviewTab());
}

TEST(DockAreaTests, ReleasingOutsideTheDockRequestsAnExternalDrop)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 300.0f, 200.0f});
    auto one = std::make_unique<GUIView>("one", "One");
    auto* oneRaw = one.get();
    dock.AddPane(std::move(one));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    ASSERT_TRUE(dock.BeginTabDrag({10.0f, 8.0f}));
    ASSERT_TRUE(dock.UpdateTabDrag({60.0f, 120.0f}));
    EXPECT_TRUE(dock.IsDraggingTab());
    ASSERT_TRUE(dock.EndTabDrag({600.0f, 300.0f}));

    ExpectExternalDrop(dock, *oneRaw, {600.0f, 300.0f});
    EXPECT_TRUE(dock.ContainsPane(*oneRaw));
}

TEST(DockAreaTests, PaneOwnershipMovesBetweenDocks)
{
    GUIView first("one", "One");
    GUIView second("two", "Two");
    GUIView targetPane("target", "Target");

    DockWindow source("source");
    auto sourceArea = std::make_unique<DockArea>("source-area");
    DockArea* sourcePointer = sourceArea.get();
    sourceArea->AddPane(first);
    sourceArea->AddPane(second);
    source.SetRoot(std::move(sourceArea));
    source.SetRect({0.0f, 0.0f, 300.0f, 200.0f});

    DockWindow target("target");
    auto targetArea = std::make_unique<DockArea>("target-area");
    DockArea* targetPointer = targetArea.get();
    targetArea->AddPane(targetPane);
    target.SetRoot(std::move(targetArea));
    target.SetRect({300.0f, 0.0f, 400.0f, 200.0f});

    ASSERT_TRUE(sourcePointer->DetachPane(first));
    EXPECT_FALSE(sourcePointer->ContainsPane(first));
    // A host moves a borrowed pane with the window; AddPaneOwned is for panes the area itself owns.
    ASSERT_TRUE(target.DockPane(first, DockDropZone::Right, targetPointer));
    EXPECT_TRUE(target.ContainsPane(first));
    EXPECT_FALSE(source.ContainsPane(first));
    EXPECT_EQ(target.GetRoot()->IsSplitView(), true);
}

TEST(DockAreaTests, TabDragReordersPanes)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 300.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.AddPane(std::make_unique<GUIView>("three", "Three"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    EXPECT_TRUE(dock.BeginTabDrag({10.0f, 8.0f}));
    const auto thirdTab = dock.GetTabRect(2u);
    const NLS::Maths::Vector2 drop{thirdTab.x + 4.0f, 8.0f};
    EXPECT_TRUE(dock.UpdateTabDrag(drop));
    EXPECT_TRUE(dock.EndTabDrag(drop));
    EXPECT_EQ(dock.GetPane(0)->GetIdentity(), "two");
    EXPECT_EQ(dock.GetPane(1)->GetIdentity(), "three");
    EXPECT_EQ(dock.GetPane(2)->GetIdentity(), "one");
    EXPECT_EQ(dock.GetSelectedIndex(), 2u);

    const auto last = dock.GetTabRect(2u);
    ASSERT_TRUE(dock.BeginTabDrag({last.x + 4.0f, 8.0f}));
    ASSERT_TRUE(dock.UpdateTabDrag({10.0f, 8.0f}));
    const auto middle = dock.GetTabRect(1u);
    ASSERT_TRUE(dock.EndTabDrag({middle.x + middle.width - 1.0f, 8.0f}));
    EXPECT_EQ(dock.GetPane(1u)->GetIdentity(), "one");
    EXPECT_EQ(dock.GetSelectedIndex(), 1u);
}

TEST(DockAreaTests, ClosingTheSelectedTabRestoresTheLastSelectedTab)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.AddPane(std::make_unique<GUIView>("three", "Three"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

        // Select "three", then "two": "three" is remembered as m_LastSelected.
    ASSERT_TRUE(dock.Select(2u));
    ASSERT_TRUE(dock.Select(1u));
    EXPECT_EQ(dock.GetSelectedIndex(), 1u);

    auto* two = dock.GetPane(1u);
    ASSERT_TRUE(dock.DetachPane(*two));
    // Removing the selected tab restores the previously selected one, not just a clamped index.
    EXPECT_EQ(dock.GetSelectedIndex(), 1u);
    EXPECT_EQ(dock.GetSelected()->GetIdentity(), "three");
}

TEST(DockAreaTests, RootDropsTakeSpaceFromNearestChildrenUntilTheirMinimum)
{
    for (auto edge : {DockDropZone::Left, DockDropZone::Right, DockDropZone::Top, DockDropZone::Bottom})
    {
        const bool horizontal = edge == DockDropZone::Left || edge == DockDropZone::Right;
        const bool before = edge == DockDropZone::Left || edge == DockDropZone::Top;
        GUIView incoming("new");
        SplitView root(horizontal ? DockSplitOrientation::Horizontal : DockSplitOrientation::Vertical);
        for (const auto* name : {"a", "b", "c"})
        {
            auto area = std::make_unique<DockArea>(name);
            area->AddPane(std::make_unique<GUIView>(name));
            area->SetMinSize({180.0f, 180.0f});
            root.AddChild(std::move(area));
        }
        root.SetRect({0.0f, 0.0f, 900.0f, 900.0f});
        ASSERT_NE(root.InsertRootDock(incoming, edge, 200.0f), nullptr);
        ASSERT_EQ(root.GetChildCount(), 4u);
        const float expected[] = {200.0f, 180.0f, 220.0f, 300.0f};
        for (std::size_t i = 0u; i < 4u; ++i)
        {
            const auto rect = root.GetChild(before ? i : 3u - i)->GetRect();
            EXPECT_FLOAT_EQ(horizontal ? rect.width : rect.height, expected[i]);
        }
    }
}

TEST(DockAreaTests, HeaderSpaceBelowTabsAppendsAndThePreviewFollowsThePointer)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 480.0f, 240.0f});
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    const auto first = dock.GetTabRect(0u);
    const float x = first.x + first.width * 0.75f;
    std::size_t insert = 0u;
    NLS::Maths::Rect slot{};
    ASSERT_TRUE(dock.GetTabInsertionAt({x, 10.0f}, insert, slot));
    EXPECT_EQ(insert, 0u);
    const NLS::Maths::Vector2 drop{x, 38.0f};
    ASSERT_TRUE(dock.GetTabInsertionAt(drop, insert, slot));
    EXPECT_EQ(insert, 2u);
    EXPECT_FALSE(dock.GetTabInsertionAt({x, 39.0f}, insert, slot));
    ASSERT_TRUE(dock.BeginTabDrag({first.x + 4.0f, 8.0f}));
    ASSERT_TRUE(dock.UpdateTabDrag(drop));
    ASSERT_TRUE(dock.GetDragFeedbackRect(slot));
    EXPECT_FLOAT_EQ(slot.x + slot.width * 0.25f, x);
    ASSERT_TRUE(dock.EndTabDrag(drop));
    EXPECT_EQ(dock.GetPane(1u)->GetIdentity(), "one");
}

TEST(DockAreaTests, ClosingATabBeforeThePreviousSelectionKeepsItsIdentity)
{
    DockArea area("dock");
    for (const auto* name : {"A", "B", "C", "D"})
        area.AddPane(std::make_unique<GUIView>(name, name));
    ASSERT_TRUE(area.Select(2u));
    ASSERT_TRUE(area.Select(0u));
    ASSERT_TRUE(area.DetachPane(*area.GetSelected()));
    ASSERT_NE(area.GetSelected(), nullptr);
    EXPECT_EQ(area.GetSelected()->GetIdentity(), "C");
}

TEST(DockAreaTests, SplittingALeafPreservesBothPreviewSizeAndUnrelatedSiblings)
{
    GUIView first("first", "First");
    GUIView second("second", "Second");
    GUIView third("third", "Third");
    GUIView fourth("fourth", "Fourth");
    DockWindow window("main");
    auto root = std::make_unique<SplitView>(DockSplitOrientation::Horizontal);
    auto left = std::make_unique<DockArea>("left");
    auto right = std::make_unique<DockArea>("right");
    left->AddPane(first);
    right->AddPane(second);
    root->AddChild(std::move(left), 0u, 1.0f);
    root->AddChild(std::move(right), 1u, 3.0f);
    window.SetRoot(std::move(root));
    window.SetRect({0.0f, 0.0f, 1200.0f, 600.0f});
    auto* target = window.FindAreaContaining(second);
    ASSERT_NE(target, nullptr);
    const auto preview = target->GetPaneDropPreviewRect(DockDropZone::Right);
    ASSERT_TRUE(window.DockPane(third, DockDropZone::Right, target));
    EXPECT_FLOAT_EQ(window.FindAreaContaining(third)->GetRect().width, preview.width);
    EXPECT_FLOAT_EQ(window.FindAreaContaining(first)->GetRect().width, 300.0f);
    ASSERT_TRUE(window.DockPane(fourth, DockDropZone::Bottom, target));
    EXPECT_FLOAT_EQ(window.FindAreaContaining(first)->GetRect().width, 300.0f);
    EXPECT_FLOAT_EQ(window.FindAreaContaining(fourth)->GetRect().height, 200.0f);
    EXPECT_FLOAT_EQ(window.GetRoot()->GetMinSize().y, 112.0f);
    window.SetRect({0.0f, 0.0f, 150.0f, 80.0f});
    EXPECT_FLOAT_EQ(window.FindAreaContaining(first)->GetRect().width, 50.0f);
    EXPECT_FLOAT_EQ(window.FindAreaContaining(third)->GetRect().width, 50.0f);
    EXPECT_FLOAT_EQ(window.FindAreaContaining(fourth)->GetRect().height, 40.0f);
}

TEST(DockAreaTests, SelectingATabScrollsItIntoView)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 120.0f, 200.0f});
    for (int index = 0; index < 6; ++index)
        dock.AddPane(std::make_unique<GUIView>("pane" + std::to_string(index),
                                               "Pane " + std::to_string(index)));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    ASSERT_TRUE(dock.Select(5u));
    EXPECT_GT(dock.GetTabScrollOffset(), 0.0f);
    const auto last = dock.GetTabRect(5u);
    EXPECT_LE(last.x + last.width, 120.0f);
    const NLS::Maths::Vector2 point{last.x + last.width * 0.5f, 8.0f};
    EXPECT_EQ(dock.HitTestTab(point), 5u);
    EXPECT_EQ(dock.HitTestTab({-1.0f, 8.0f}), static_cast<std::size_t>(-1));
    std::size_t insert = 0u;
    NLS::Maths::Rect slot{};
    ASSERT_TRUE(dock.GetTabInsertionAt(point, insert, slot));
    EXPECT_EQ(insert, 5u);
    EXPECT_FLOAT_EQ(slot.x, last.x);

    ASSERT_TRUE(dock.Select(0u));
    EXPECT_FLOAT_EQ(dock.GetTabScrollOffset(), 0.0f) << "selecting the first tab scrolls back";
}

TEST(DockAreaTests, EscapeCancelsAnArmedTabDrag)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 300.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    ASSERT_TRUE(dock.BeginTabDrag({10.0f, 8.0f}));
    ASSERT_TRUE(dock.UpdateTabDrag({60.0f, 8.0f}));
    EXPECT_TRUE(dock.IsDraggingTab());

    UIInputEvent escape;
    escape.type = UIEventType::KeyDown;
    escape.keyCode = 27u;
    EXPECT_TRUE(dock.Dispatch(escape));
    EXPECT_FALSE(dock.IsDraggingTab());
}

TEST(DockAreaTests, PaneDropZonesStartBelowTheDockHeader)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 300.0f, 300.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    // kDockHeight is 39: the 24..39 band belongs to the header, not to the pane edges.
    EXPECT_EQ(dock.HitTestPaneDropZone({150.0f, 30.0f}), DockDropZone::None);
    EXPECT_EQ(dock.HitTestPaneDropZone({150.0f, 60.0f}), DockDropZone::Top);
}

TEST(DockAreaTests, PaneDropPreviewUsesAThirdOfTheTarget)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 900.0f, 600.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    const auto left = dock.GetPaneDropPreviewRect(DockDropZone::Left);
    EXPECT_FLOAT_EQ(left.width, 300.0f);
    const auto top = dock.GetPaneDropPreviewRect(DockDropZone::Top);
    EXPECT_FLOAT_EQ(top.height, 200.0f);
}

TEST(DockAreaTests, ContextMenuBelowTheTabStripReachesTheSelectedPaneOnce)
{
    struct ContentView final : GUIView
    {
        using GUIView::GUIView;
        int requests = 0;
        bool Dispatch(const UIInputEvent& input) override
        {
            if (input.type != UIEventType::ContextMenu)
                return false;
            ++requests;
            return true;
        }
    };
    DockArea dock("dock");
    dock.SetRect({20.0f, 30.0f, 320.0f, 200.0f});
    auto view = std::make_unique<ContentView>("one", "One");
    auto* content = view.get();
    dock.AddPane(std::move(view));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);
    UIInputEvent event;
    event.type = UIEventType::ContextMenu;
    event.position = {30.0f, 54.0f};
    EXPECT_TRUE(dock.Dispatch(event));
    EXPECT_EQ(content->requests, 1);
    EXPECT_FALSE(dock.IsTabMenuOpen());
}

TEST(DockAreaTests, TabContextMenuClosesTheClickedTab)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    auto one = std::make_unique<GUIView>("one", "One");
    dock.AddPane(std::move(one));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    const auto tab = dock.GetTabRect(1u);
    UIInputEvent input;
    input.type = UIEventType::ContextMenu;
    input.position = {tab.x + 8.0f, tab.y + 8.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    ASSERT_TRUE(dock.IsTabMenuOpen());

    const auto labels = dock.GetTabMenuLabels();
    ASSERT_FALSE(labels.empty());
    EXPECT_EQ(labels.front(), "Maximize");
    ASSERT_GE(labels.size(), 2u);
    EXPECT_EQ(labels[1], "Close Tab");

    const auto menu = dock.GetTabMenuRect();
    input.type = UIEventType::Click;
    input.position = {menu.x + 12.0f, menu.y + 4.0f + 22.0f + 11.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    EXPECT_FALSE(dock.IsTabMenuOpen());
    GUIView* closing = nullptr;
    ASSERT_TRUE(dock.ConsumeCloseRequest(closing));
    EXPECT_EQ(closing, dock.GetPane(1u));
}

TEST(DockAreaTests, MiddleClickClosesTheTabUnderThePointer)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    const auto tab = dock.GetTabRect(1u);
    UIInputEvent input;
    input.type = UIEventType::PointerDown;
    input.mouseButton = 2u;
    input.position = {tab.x + 8.0f, tab.y + 8.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    GUIView* closing = nullptr;
    ASSERT_TRUE(dock.ConsumeCloseRequest(closing));
    EXPECT_EQ(closing, dock.GetPane(1u));
}

TEST(DockAreaTests, TabContextMenuOffersHostAddTabEntries)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    std::string reopened;
    dock.SetTabMenuHost([]
                        { return std::vector<std::string>{"Console"}; },
                        [&reopened](const std::string& name)
                        { reopened = name; });

    const auto tab = dock.GetTabRect(0u);
    UIInputEvent input;
    input.type = UIEventType::ContextMenu;
    input.position = {tab.x + 8.0f, tab.y + 8.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    ASSERT_TRUE(dock.IsTabMenuOpen());

    const auto labels = dock.GetTabMenuLabels();
    ASSERT_EQ(labels.size(), 3u);
    EXPECT_EQ(labels[2], "Add Tab");

    // The add-tab entries live in a submenu.
    const auto rects = dock.GetTabMenuItemRects();
    ASSERT_GE(rects.size(), 4u);
    input.type = UIEventType::Click;
    input.position = {rects[3].x + 12.0f, rects[3].y + 11.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    ASSERT_TRUE(dock.IsTabMenuOpen());

    const auto submenu = dock.GetTabMenuSubmenuItemRects();
    ASSERT_EQ(submenu.size(), 1u);
    input.position = {submenu[0].x + 12.0f, submenu[0].y + 11.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    EXPECT_EQ(reopened, "Console");
    EXPECT_FALSE(dock.IsTabMenuOpen());
}

TEST(DockAreaTests, TabActionPolicyDisablesCloseAndDrag)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);
    dock.SetTabActionAllowed([&dock]
                             { return dock.GetPaneCount() > 1u; });

    EXPECT_FALSE(dock.IsTabActionAllowed());
    EXPECT_FALSE(dock.BeginTabDrag({10.0f, 8.0f}));
    EXPECT_FALSE(dock.IsTabDragActive());

    const auto tab = dock.GetTabRect(0u);
    UIInputEvent input;
    input.type = UIEventType::ContextMenu;
    input.position = {tab.x + 8.0f, tab.y + 8.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    ASSERT_TRUE(dock.IsTabMenuOpen());
    // Row 0 is Maximize, row 1 is Close Tab, row 2 is the separator.
    EXPECT_FALSE(dock.IsTabMenuItemEnabled(1u));

    const auto rects = dock.GetTabMenuItemRects();
    ASSERT_GE(rects.size(), 2u);
    input.type = UIEventType::Click;
    input.position = {rects[1].x + 8.0f, rects[1].y + 8.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    GUIView* closing = nullptr;
    EXPECT_FALSE(dock.ConsumeCloseRequest(closing));

    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    EXPECT_TRUE(dock.IsTabActionAllowed());
    EXPECT_TRUE(dock.BeginTabDrag({10.0f, 8.0f}));
}

TEST(DockAreaTests, TabMenuDrawsSeparatorsAndMaximizeCheckmark)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 220.0f});
    auto one = std::make_unique<GUIView>("one", "One");
    one->SetRoot(std::make_unique<UIElement>(UIElementType::Panel, "root"));
    dock.AddPane(std::move(one));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);
    dock.SetTabMenuHost([]
                        { return std::vector<std::string>{"Console"}; },
                        [](const std::string&) {});
    dock.ToggleMaximize(*dock.GetPane(0u));

    const auto tab = dock.GetTabRect(0u);
    UIInputEvent input;
    input.type = UIEventType::ContextMenu;
    input.position = {tab.x + 8.0f, tab.y + 8.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    ASSERT_TRUE(dock.IsTabMenuOpen());

    EXPECT_TRUE(dock.IsTabMenuItemChecked(0u));
    // Maximize, Close Tab, separator, Add Tab, trailing separator.
    EXPECT_EQ(dock.GetTabMenuItemRects().size(), 5u);
    EXPECT_EQ(dock.GetTabMenuLabels().size(), 3u);

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(dock.BuildFrame(snapshot, 1u));
    EXPECT_FALSE(snapshot.batches.empty());
}

TEST(DockAreaTests, TabExtraButtonsReserveWidthAndDispatchClicks)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    int lockClicks = 0;
    DockArea::TabExtraButton lock;
    lock.id = "lock";
    lock.icon.textureId = 42u;
    lock.icon.textureGeneration = 3u;
    lock.icon.uvMin = {0.25f, 0.5f};
    lock.icon.uvMax = {0.5f, 0.75f};
    lock.tooltip = "Lock";
    lock.onClick = [&lockClicks]
    { ++lockClicks; };
    DockArea::TabExtraButton dataMode;
    dataMode.id = "mode";
    dataMode.icon.textureId = 43u;
    dataMode.active = true;
    dock.SetTabExtraButtons({lock, dataMode});
    ASSERT_EQ(dock.GetTabExtraButtonCount(), 2u);

    const auto first = dock.GetTabExtraButtonRect(0u);
    const auto second = dock.GetTabExtraButtonRect(1u);
    EXPECT_FLOAT_EQ(first.width, 16.0f);
    EXPECT_FLOAT_EQ(second.x, first.x + 16.0f);
    EXPECT_FLOAT_EQ(second.x + second.width, 320.0f - 16.0f);
    EXPECT_EQ(dock.HitTestTab({first.x + 4.0f, first.y + 8.0f}), static_cast<std::size_t>(-1));

    UIInputEvent input;
    input.type = UIEventType::PointerDown;
    input.position = {first.x + 4.0f, first.y + 8.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    EXPECT_EQ(lockClicks, 1);

    UIDrawSnapshot strip;
    ASSERT_TRUE(dock.BuildTabStrip(strip));
    ASSERT_EQ(strip.textRuns.size(), 1u);
    EXPECT_EQ(strip.textRuns.front().text, "One");
    const auto findIcon = [](const UIDrawSnapshot& snapshot, uint64_t texture)
    {
        return std::find_if(snapshot.batches.begin(), snapshot.batches.end(), [texture](const auto& batch)
                            { return batch.textureId == texture; });
    };
    const auto drawn = findIcon(strip, 42u);
    ASSERT_NE(drawn, strip.batches.end());
    EXPECT_EQ(drawn->textureGeneration, 3u);
    EXPECT_NE(findIcon(strip, 43u), strip.batches.end());
    lock.icon.textureGeneration = 4u;
    dock.SetTabExtraButtons({lock, dataMode});
    UIDrawSnapshot refreshed;
    ASSERT_TRUE(dock.BuildTabStrip(refreshed));
    const auto updated = findIcon(refreshed, 42u);
    ASSERT_NE(updated, refreshed.batches.end());
    EXPECT_EQ(updated->textureGeneration, 4u);
}

TEST(DockAreaTests, TitleBarInteractiveRectsCoverTabsAndTrailingControls)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    DockArea::TabExtraButton extra;
    extra.id = "extra";
    extra.glyph = "E";
    dock.SetTabExtraButtons({extra});

    std::vector<NLS::Maths::Rect> rects;
    dock.CollectTitleBarInteractiveRects(rects);
    // Two tabs, the extra button, and the trailing window-menu button.
    ASSERT_EQ(rects.size(), 4u);

    const auto firstTab = dock.GetTabRect(0u);
    EXPECT_FLOAT_EQ(rects[0].x, firstTab.x);
    EXPECT_FLOAT_EQ(rects[0].width, firstTab.width);
    EXPECT_FLOAT_EQ(rects[0].height, 24.0f);

    // The last rect reaches the strip's right edge; the gap before it stays a drag handle.
    const auto& bounds = dock.GetRect();
    EXPECT_FLOAT_EQ(rects.back().x + rects.back().width, bounds.x + bounds.width);
}

TEST(DockAreaTests, WindowControlsReserveWidthAndDispatch)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);
    dock.SetWindowControlsVisible(true);
    ASSERT_TRUE(dock.AreWindowControlsVisible());

    int calls[3] = {0, 0, 0};
    dock.SetWindowControlHandler([&calls](const DockArea::WindowControl control)
                                 { ++calls[static_cast<int>(control)]; });

    const auto close = dock.GetWindowControlRect(DockArea::WindowControl::Close);
    EXPECT_FLOAT_EQ(close.width, 18.0f);
    EXPECT_FLOAT_EQ(close.x + close.width, 320.0f);
    // Controls are not tabs: clicking one must not select or start a tab drag.
    EXPECT_EQ(dock.HitTestTab({close.x + 4.0f, 8.0f}), static_cast<std::size_t>(-1));

    std::vector<NLS::Maths::Rect> rects;
    dock.CollectTitleBarInteractiveRects(rects);
    // One tab, the window menu, and the three caption buttons.
    ASSERT_EQ(rects.size(), 5u);
    EXPECT_FLOAT_EQ(rects.back().x + rects.back().width, 320.0f);

    UIInputEvent input;
    input.type = UIEventType::PointerDown;
    const auto press = [&dock, &input](const DockArea::WindowControl control)
    {
        const auto rect = dock.GetWindowControlRect(control);
        input.position = {rect.x + 4.0f, rect.y + 8.0f};
        return dock.Dispatch(input);
    };
    ASSERT_TRUE(press(DockArea::WindowControl::Minimize));
    ASSERT_TRUE(press(DockArea::WindowControl::Maximize));
    ASSERT_TRUE(press(DockArea::WindowControl::Close));
    EXPECT_EQ(calls[0], 1);
    EXPECT_EQ(calls[1], 1);
    EXPECT_EQ(calls[2], 1);
    EXPECT_EQ(dock.GetSelectedIndex(), 0u);
}

TEST(DockAreaTests, ExternalTabHoverSelectsAfterTheHoverDelay)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);
    ASSERT_TRUE(dock.Select(0u));
    ASSERT_EQ(dock.GetSelectedIndex(), 0u);

    const auto second = dock.GetTabRect(1u);
    const NLS::Maths::Vector2 point{second.x + 8.0f, second.y + 8.0f};
    dock.UpdateExternalTabHover(point, true);
    EXPECT_EQ(dock.GetPendingExternalTab(), 1u);
    EXPECT_EQ(dock.GetSelectedIndex(), 0u);

    std::this_thread::sleep_for(std::chrono::milliseconds(280));
    dock.UpdateExternalTabHover(point, true);
    EXPECT_EQ(dock.GetSelectedIndex(), 1u);
    EXPECT_EQ(dock.GetPendingExternalTab(), static_cast<std::size_t>(-1));

    dock.UpdateExternalTabHover(point, false);
    EXPECT_EQ(dock.GetPendingExternalTab(), static_cast<std::size_t>(-1));
}

TEST(DockAreaTests, TabIconWidensTheTabAndIsDrawn)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    auto view = std::make_unique<GUIView>("one", "Document");
    auto* raw = view.get();
    dock.AddPane(std::move(view));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    const float withoutIcon = dock.GetTabRect(0u).width;
    GUIView::TabIcon icon;
    icon.textureId = 42u;
    // Exceed the minimum tab width even when the font atlas has no glyphs.
    icon.width = 32.0f;
    icon.height = 14.0f;
    raw->SetTabIcon(icon);
    EXPECT_TRUE(raw->HasTabIcon());
    EXPECT_GT(dock.GetTabRect(0u).width, withoutIcon);

    UIDrawSnapshot strip;
    ASSERT_TRUE(dock.BuildTabStrip(strip));
    bool sawIcon = false;
    for (const auto& batch : strip.batches)
        sawIcon = sawIcon || batch.textureId == 42u;
    EXPECT_TRUE(sawIcon);
    ASSERT_FALSE(strip.textRuns.empty());
    EXPECT_GT(strip.textRuns.front().x, dock.GetTabRect(0u).x + icon.width);
    raw->ClearTabIcon();
    EXPECT_FLOAT_EQ(dock.GetTabRect(0u).width, withoutIcon);
}

TEST(DockAreaTests, OnlyTheVisibleStripAcceptsTabClicksAndOnlyLeftPressesArmDrags)
{
    DockArea dock("dock");
    dock.SetRect({10.0f, 20.0f, 320.0f, 200.0f});
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    ASSERT_TRUE(dock.Select(0u));
    const auto second = dock.GetTabRect(1u);
    UIInputEvent input;
    input.type = UIEventType::PointerDown;
    input.position = {second.x + 4.0f, second.y + 8.0f};
    input.mouseButton = 1u;
    (void)dock.Dispatch(input);
    EXPECT_FALSE(dock.IsTabDragActive());
    EXPECT_EQ(dock.GetSelectedIndex(), 0u);

    input.mouseButton = 0u;
    input.clickCount = 2u;
    input.position.y = second.y + second.height;
    (void)dock.Dispatch(input);
    EXPECT_FALSE(dock.IsMaximized());
    EXPECT_FALSE(dock.IsTabDragActive());
    EXPECT_EQ(dock.GetSelectedIndex(), 0u);
}

TEST(DockAreaTests, DoubleClickingATabTogglesMaximize)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    auto one = std::make_unique<GUIView>("one", "One");
    auto* oneRaw = one.get();
    one->SetRoot(std::make_unique<UIElement>(UIElementType::Panel, "root"));
    auto two = std::make_unique<GUIView>("two", "Two");
    two->SetRoot(std::make_unique<UIElement>(UIElementType::Panel, "root"));
    dock.AddPane(std::move(one));
    dock.AddPane(std::move(two));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    const auto tab = dock.GetTabRect(0u);
    UIInputEvent input;
    input.type = UIEventType::PointerDown;
    input.clickCount = 1u;
    input.position = {tab.x + 8.0f, tab.y + 8.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    ASSERT_FALSE(dock.IsMaximized());

    input.clickCount = 2u;
    ASSERT_TRUE(dock.Dispatch(input));
    EXPECT_TRUE(dock.IsMaximized());
    EXPECT_EQ(dock.GetMaximizedView(), oneRaw);

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(dock.BuildComposite(snapshot, 2u));
    EXPECT_EQ(snapshot.textRuns.size(), 1u);
    EXPECT_EQ(snapshot.textRuns.front().text, "One");

    input.clickCount = 2u;
    ASSERT_TRUE(dock.Dispatch(input));
    EXPECT_FALSE(dock.IsMaximized());
}

TEST(DockAreaTests, ArmedDragKeepsFollowingThePointerOutsideTheDock)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    ASSERT_TRUE(dock.BeginTabDrag({10.0f, 8.0f}));
    EXPECT_TRUE(dock.IsTabDragActive());
    EXPECT_FALSE(dock.IsDraggingTab());
    ASSERT_TRUE(dock.UpdateTabDrag({400.0f, 300.0f}));
    EXPECT_TRUE(dock.IsDraggingTab());
    EXPECT_TRUE(dock.IsTabDragActive());
    ASSERT_TRUE(dock.EndTabDrag({400.0f, 300.0f}));
    EXPECT_FALSE(dock.IsTabDragActive());
}

TEST(DockAreaTests, OverflowingTabStripScrollsWithItsButtons)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 200.0f, 200.0f});
    for (int index = 0; index < 6; ++index)
        dock.AddPane(std::make_unique<GUIView>("pane" + std::to_string(index), "Pane " + std::to_string(index)));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    EXPECT_FLOAT_EQ(dock.GetTabScrollOffset(), 0.0f);

    UIInputEvent click;
    click.type = UIEventType::Click;
    // The window menu button occupies the far right; the next scroller sits beside it.
    click.position = {176.0f, 8.0f};
    EXPECT_TRUE(dock.Dispatch(click));
    EXPECT_GT(dock.GetTabScrollOffset(), 0.0f);

    // Once scrolled, the previous button appears at the left edge.
    click.position = {8.0f, 8.0f};
    EXPECT_TRUE(dock.Dispatch(click));
    EXPECT_FLOAT_EQ(dock.GetTabScrollOffset(), 0.0f);
}

TEST(DockAreaTests, DropZonesFollowEdgesAndHaveNoCentre)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 300.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.SetTabStripVisible(true);

    EXPECT_EQ(dock.HitTestDropZone({150.0f, 100.0f}), DockDropZone::None);
    EXPECT_EQ(dock.HitTestDropZone({10.0f, 100.0f}), DockDropZone::Left);
    EXPECT_EQ(dock.HitTestDropZone({290.0f, 100.0f}), DockDropZone::Right);
    EXPECT_EQ(dock.HitTestDropZone({150.0f, 10.0f}), DockDropZone::Top);
    EXPECT_EQ(dock.HitTestDropZone({150.0f, 190.0f}), DockDropZone::Bottom);
    EXPECT_EQ(dock.HitTestDropZone({400.0f, 100.0f}), DockDropZone::None);

    const auto left = dock.GetDropPreviewRect(DockDropZone::Left);
    EXPECT_FLOAT_EQ(left.width, 150.0f);
    EXPECT_FLOAT_EQ(left.height, 200.0f);
}

TEST(DockAreaTests, DockingASelectedPaneSplitsTheArea)
{
    GUIView one("one", "One");
    GUIView two("two", "Two");
    GUIView three("three", "Three");

    DockWindow window("dock");
    auto root = std::make_unique<DockArea>("root");
    DockArea* rootPointer = root.get();
    root->AddPane(one);
    root->AddPane(two);
    root->AddPane(three);
    window.SetRoot(std::move(root));
    window.SetRect({0.0f, 0.0f, 400.0f, 200.0f});

    ASSERT_TRUE(window.DockPane(three, DockDropZone::Right, rootPointer));
    const auto* group = window.FindAreaContaining(two);
    ASSERT_NE(group, nullptr);
    EXPECT_EQ(group->GetPaneCount(), 2u);
    EXPECT_NE(window.FindAreaContaining(three), nullptr);
    EXPECT_LT(window.FindAreaContaining(two)->GetRect().width, 400.0f);
}

TEST(DockAreaTests, StartupMinimumDoesNotOverwriteRestoredSplitProportions)
{
    GUIView hierarchy("Hierarchy", "Hierarchy");
    GUIView scene("Scene", "Scene");
    SplitView root(DockSplitOrientation::Horizontal);
    root.SetRect({0.0f, 0.0f, 1600.0f, 900.0f});
    const auto lookup = [&](std::string_view id)
    { return id == "Hierarchy" ? &hierarchy : &scene; };
    std::string error;
    ASSERT_TRUE(root.RestoreLayout("S\tH\t0.09375\nL\t0\tHierarchy\nL\t0\tScene\n", lookup, &error)) << error;
    auto* left = root.FindAreaContaining(hierarchy);
    ASSERT_NE(left, nullptr);
    left->SetMinSize({240.0f, 200.0f});
    root.SetRect({0.0f, 0.0f, 1600.0f, 900.0f});
    EXPECT_FLOAT_EQ(left->GetRect().width, 240.0f);
    EXPECT_FLOAT_EQ(root.GetChildWeight(0u), 0.09375f);
    root.SetRect({0.0f, 0.0f, 2560.0f, 1440.0f});
    EXPECT_FLOAT_EQ(left->GetRect().width, 240.0f);
    ASSERT_TRUE(root.BeginSplitterDrag({240.0f, 500.0f}, 1u));
    ASSERT_TRUE(root.UpdateSplitterDrag({320.0f, 500.0f}));
    ASSERT_TRUE(root.EndSplitterDrag());
    EXPECT_FLOAT_EQ(root.GetChildWeight(0u), 0.125f);
}

TEST(DockAreaTests, InvalidLayoutDoesNotConsumePanesOrReplaceTheCurrentTree)
{
    GUIView first("first", "First");
    SplitView root(DockSplitOrientation::Horizontal);
    auto area = std::make_unique<DockArea>("dock");
    area->AddPane(first);
    root.AddChild(std::move(area));
    const auto before = root.CaptureLayout();
    for (const auto* invalid : {"S\tV\t0.5\nL\t0\tfirst\n", "S\tX\t0.5\nL\t0\nL\t0\n", "S\tH\tnan\nL\t0\nL\t0\n", "S\tV\t2\tinf\t1\nL\t0\nL\t0\n", "L\t0\tfirst\nL\t0\n", "L\t1x\tfirst\n"})
    {
        int lookups = 0;
        std::string error;
        EXPECT_FALSE(root.RestoreLayout(invalid, [&](std::string_view)
                                        { ++lookups; return &first; },
                                        &error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(lookups, 0);
        EXPECT_EQ(root.CaptureLayout(), before);
    }
}

TEST(DockAreaTests, LayoutRestorePreservesSelectedIdentityAndAttachesEachViewOnce)
{
    GUIView first("first", "First");
    GUIView last("last", "Last");
    SplitView root(DockSplitOrientation::Horizontal);
    const auto lookup = [&](std::string_view id) -> GUIView*
    {
        if (id == "first")
            return &first;
        return id == "last" ? &last : nullptr;
    };
    std::string error;
    ASSERT_TRUE(root.RestoreLayout("S\tH\t0.5\r\nL\t1\tmissing\tfirst\tlast\r\nL\t0\tfirst\r\n", lookup, &error)) << error;
    ASSERT_EQ(root.GetPaneCount(), 2u);
    ASSERT_NE(root.FindAreaContaining(first), nullptr);
    EXPECT_EQ(root.FindAreaContaining(first)->GetSelected(), &first);
}

TEST(DockAreaTests, LayoutRoundTripsThroughPersistence)
{
    GUIView one("one", "One");
    GUIView two("two", "Two");
    GUIView three("three", "Three");

    SplitView source(DockSplitOrientation::Horizontal);
    auto group = std::make_unique<DockArea>("group");
    group->AddPane(one);
    group->AddPane(two);
    source.AddChild(std::move(group), 0u, 0.4f);
    auto separate = std::make_unique<DockArea>("separate");
    separate->AddPane(three);
    source.AddChild(std::move(separate), 1u, 0.6f);
    source.SetRect({0.0f, 0.0f, 400.0f, 200.0f});

    const auto text = source.CaptureLayout();
    ASSERT_FALSE(text.empty());

    SplitView restored(DockSplitOrientation::Horizontal);
    restored.SetRect({0.0f, 0.0f, 400.0f, 200.0f});
    const auto lookup = [&](std::string_view identity) -> GUIView*
    {
        if (identity == one.GetIdentity())
            return &one;
        if (identity == two.GetIdentity())
            return &two;
        if (identity == three.GetIdentity())
            return &three;
        return nullptr;
    };
    std::string error;
    ASSERT_TRUE(restored.RestoreLayout(text, lookup, &error)) << error;
    EXPECT_EQ(restored.GetPaneCount(), 3u);
    EXPECT_TRUE(restored.GetChildCount() >= 2u);
}

TEST(DockAreaTests, UnsavedAndTruncatedTabKeepsItsMarkerAndTooltip)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    auto view = std::make_unique<GUIView>("doc",
                                          "A document title long enough that the tab has to truncate it before drawing");
    view->SetHasUnsavedChanges(true);
    view->SetTooltip("Document.tooltip");
    dock.AddPane(std::move(view));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    UIDrawSnapshot strip;
    ASSERT_TRUE(dock.BuildTabStrip(strip));
    ASSERT_EQ(strip.textRuns.size(), 1u);
    EXPECT_EQ(strip.textRuns.front().text.back(), '*');
    EXPECT_EQ(dock.GetTabTooltip(0u), "Document.tooltip");
}

TEST(DockAreaTests, WindowMenuButtonOpensTheSelectedTabMenu)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);
    ASSERT_TRUE(dock.Select(1u));

    UIInputEvent input;
    input.type = UIEventType::ContextMenu;
    input.position = {312.0f, 8.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    ASSERT_TRUE(dock.IsTabMenuOpen());
    ASSERT_GE(dock.GetTabMenuLabels().size(), 2u);

    const auto menu = dock.GetTabMenuRect();
    input.type = UIEventType::Click;
    input.position = {menu.x + 12.0f, menu.y + 4.0f + 22.0f + 11.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    GUIView* closing = nullptr;
    ASSERT_TRUE(dock.ConsumeCloseRequest(closing));
    EXPECT_EQ(closing, dock.GetPane(1u));
}

TEST(DockAreaTests, HeldScrollerKeepsScrollingAcrossFrames)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 200.0f, 200.0f});
    for (int index = 0; index < 8; ++index)
        dock.AddPane(std::make_unique<GUIView>("pane" + std::to_string(index), "Pane " + std::to_string(index)));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    UIInputEvent press;
    press.type = UIEventType::PointerDown;
    press.position = {176.0f, 8.0f};
    ASSERT_TRUE(dock.Dispatch(press));
    const float afterClick = dock.GetTabScrollOffset();
    ASSERT_GT(afterClick, 0.0f);

    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    UIDrawSnapshot snapshot;
    (void)dock.BuildFrame(snapshot, 1u);
    EXPECT_GT(dock.GetTabScrollOffset(), afterClick);

    UIInputEvent release;
    release.type = UIEventType::PointerUp;
    release.position = {176.0f, 8.0f};
    (void)dock.Dispatch(release);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    const float afterRelease = dock.GetTabScrollOffset();
    (void)dock.BuildFrame(snapshot, 2u);
    EXPECT_FLOAT_EQ(dock.GetTabScrollOffset(), afterRelease);
}

TEST(DockAreaTests, AnEmptyAreaDrawsTheFailedToLoadTab)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(dock.BuildFrame(snapshot, 1u));
    ASSERT_EQ(snapshot.textRuns.size(), 1u);
    EXPECT_EQ(snapshot.textRuns.front().text, "Failed to load");
}

TEST(DockAreaTests, LayoutSavesAndLoadsFromFile)
{
    const auto path = std::filesystem::current_path() / "tmp" / "dock-area-layout-test.txt";
    std::filesystem::create_directories(path.parent_path());
    std::error_code cleanupError;
    std::filesystem::remove(path, cleanupError);
    struct Cleanup
    {
        const std::filesystem::path& path;
        ~Cleanup()
        {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    } cleanup{path};

    GUIView one("one", "One");
    GUIView two("two", "Two");
    GUIView three("three", "Three");

    SplitView source(DockSplitOrientation::Horizontal);
    auto group = std::make_unique<DockArea>("group");
    group->AddPane(one);
    group->AddPane(two);
    source.AddChild(std::move(group), 0u, 0.7f);
    auto separate = std::make_unique<DockArea>("separate");
    separate->AddPane(three);
    source.AddChild(std::move(separate), 1u, 0.3f);
    source.SetRect({0.0f, 0.0f, 400.0f, 200.0f});

    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(file.good());
        file << source.CaptureLayout();
    }

    SplitView restored(DockSplitOrientation::Horizontal);
    restored.SetRect({0.0f, 0.0f, 400.0f, 200.0f});
    std::ifstream file(path, std::ios::binary);
    ASSERT_TRUE(file.good());
    std::string text;
    std::getline(file, text, '\0');
    const auto lookup = [&](std::string_view identity) -> GUIView*
    {
        if (identity == one.GetIdentity())
            return &one;
        if (identity == two.GetIdentity())
            return &two;
        if (identity == three.GetIdentity())
            return &three;
        return nullptr;
    };
    std::string error;
    ASSERT_TRUE(restored.RestoreLayout(text, lookup, &error)) << error;
    EXPECT_EQ(restored.GetPaneCount(), 3u);
    EXPECT_TRUE(restored.GetChildCount() >= 2u);
}

namespace
{
class RectProbePanel final : public NLS::UI::Panel
{
public:
    RectProbePanel()
        : NLS::UI::Panel({.name = "Popup", .dock = NLS::UI::EPanelDock::Floating}) {}

    std::unique_ptr<NLS::UI::UIElement> BuildContent(float width, float height) override
    {
        builtAt.push_back(GetRect());
        auto root = std::make_unique<NLS::UI::UIElement>(NLS::UI::UIElementType::Panel, "probe");
        NLS::UI::UILayoutParams layout;
        layout.mode = NLS::UI::UILayoutMode::Absolute;
        layout.size = {width, height};
        root->SetLayout(layout);
        return root;
    }

    std::vector<NLS::Maths::Rect> builtAt;
};
} // namespace

TEST(DockAreaTests, PaintingAFloatingPaneLeavesItsLayoutRectAlone)
{
    RectProbePanel panel;
    panel.SetRect({10.0f, 40.0f, 320.0f, 80.0f});
    panel.Open();

    DockArea dock("floating");
    dock.SetRect({10.0f, 40.0f, 320.0f, 80.0f});
    dock.AddPane(std::make_unique<PanelView>(panel));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    UIDrawSnapshot first;
    ASSERT_TRUE(dock.BuildComposite(first, 1u));
    ASSERT_FALSE(panel.builtAt.empty());
    EXPECT_FLOAT_EQ(panel.builtAt.back().y, 64.0f);
    EXPECT_FLOAT_EQ(panel.builtAt.back().height, 56.0f);
    EXPECT_FLOAT_EQ(panel.GetRect().y, 40.0f);
    EXPECT_FLOAT_EQ(panel.GetRect().height, 80.0f);

    UIDrawSnapshot second;
    ASSERT_TRUE(dock.BuildComposite(second, 2u));
    EXPECT_FLOAT_EQ(panel.GetRect().y, 40.0f);
    EXPECT_FLOAT_EQ(panel.GetRect().height, 80.0f);
}

namespace
{
// Panels that record the lifecycle hooks and window-menu contributions the dock is expected to
// route. They mirror EditorWindow.OnTabDragging / OnDisplayWindowMenu.
class LifecycleProbePanel final : public NLS::UI::Panel
{
public:
    LifecycleProbePanel()
        : NLS::UI::Panel({.name = "Probe", .identity = "probe", .dock = NLS::UI::EPanelDock::Floating})
    {
    }

    void OnTabDragging() override { ++draggingCalls; }

    void OnDisplayWindowMenu(NLS::UI::GenericMenu& menu) override
    {
        menu.AddItem("Probe Action", [] {});
    }

    int draggingCalls = 0;
};
} // namespace

TEST(DockAreaTests, ModalStateBlocksTabPressesAndDispatches)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 300.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    // Select the first tab first so the modal assertion proves a click on another tab is blocked.
    ASSERT_TRUE(dock.Select(0u));
    const auto secondTab = dock.GetTabRect(1u);
    const NLS::Maths::Vector2 press{secondTab.x + 4.0f, secondTab.y + 8.0f};

    UIInputEvent input;
    input.type = UIEventType::PointerDown;
    input.position = press;

    {
        UIModalScope modal;
        EXPECT_TRUE(UIModalState::IsModal());
        EXPECT_FALSE(dock.BeginTabDrag(press));
        EXPECT_FALSE(dock.Dispatch(input));
        EXPECT_EQ(dock.GetSelectedIndex(), 0u);
    }

    EXPECT_FALSE(UIModalState::IsModal());
    EXPECT_TRUE(dock.Dispatch(input));
    EXPECT_EQ(dock.GetSelectedIndex(), 1u);
    EXPECT_TRUE(dock.BeginTabDrag(press));
}

TEST(DockAreaTests, TabDragNotifiesTheDraggingHandlerOnce)
{
    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 300.0f, 200.0f});
    dock.AddPane(std::make_unique<GUIView>("one", "One"));
    dock.AddPane(std::make_unique<GUIView>("two", "Two"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    int calls = 0;
    dock.SetTabDraggingHandler([&calls](GUIView&)
                               { ++calls; });

    ASSERT_TRUE(dock.BeginTabDrag({10.0f, 8.0f}));
    EXPECT_EQ(calls, 0);
    ASSERT_TRUE(dock.UpdateTabDrag({30.0f, 8.0f}));
    EXPECT_EQ(calls, 1);
    // Later moves are the same drag, so the hook must not fire again.
    ASSERT_TRUE(dock.UpdateTabDrag({40.0f, 8.0f}));
    EXPECT_EQ(calls, 1);
}

TEST(DockAreaTests, WindowMenuAsksTheSelectedPanelToAppendEntries)
{
    LifecycleProbePanel panel;
    panel.SetRect({0.0f, 0.0f, 300.0f, 200.0f});
    panel.Open();

    DockArea dock("dock");
    dock.SetRect({0.0f, 0.0f, 300.0f, 200.0f});
    dock.AddPane(std::make_unique<PanelView>(panel));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    UIInputEvent input;
    input.type = UIEventType::ContextMenu;
    input.position = {10.0f, 8.0f};
    ASSERT_TRUE(dock.Dispatch(input));
    ASSERT_TRUE(dock.IsTabMenuOpen());

    const auto labels = dock.GetTabMenuLabels();
    EXPECT_NE(std::find(labels.begin(), labels.end(), "Probe Action"), labels.end());
}
} // namespace
