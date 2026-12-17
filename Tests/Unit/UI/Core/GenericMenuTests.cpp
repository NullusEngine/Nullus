#include "UI/Controls/GenericMenu.h"
#include "UI/Controls/GenericMenuElement.h"
#include "UI/Core/VisualPanel.h"
#include "UI/Events/UIInputRouter.h"

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <thread>
#include <vector>

namespace NLS::UI
{
namespace
{
using NLS::Maths::Rect;
using NLS::Maths::Vector2;

UIInputEvent Key(const uint32_t keyCode)
{
    UIInputEvent input;
    input.type = UIEventType::KeyDown;
    input.keyCode = keyCode;
    return input;
}

UIInputEvent Pointer(const UIEventType type, const Vector2 position)
{
    UIInputEvent input;
    input.type = type;
    input.position = position;
    return input;
}

Vector2 Centre(const Rect& rect)
{
    return { rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f };
}
} // namespace

TEST(GenericMenuTests, LayoutKeepsSeparatorsDisabledAndCheckedRows)
{
    GenericMenu menu;
    menu.AddItem("Enabled", [] {});
    menu.AddSeparator();
    menu.AddDisabledItem("Disabled");
    menu.AddItem("Checked", [] {}, true);
    menu.ShowAt({ 10.0f, 10.0f }, { 0.0f, 0.0f, 400.0f, 300.0f });

    ASSERT_EQ(menu.GetItemCount(), 4u);
    const auto rects = menu.GetItemRects();
    ASSERT_EQ(rects.size(), 4u);
    EXPECT_LT(rects[1].height, rects[0].height);
    EXPECT_TRUE(menu.IsItemEnabled(0u));
    EXPECT_FALSE(menu.IsItemEnabled(2u));
    EXPECT_TRUE(menu.IsItemChecked(3u));

    UIDrawSnapshot snapshot;
    menu.Draw(snapshot);
    bool sawDisabled = false;
    bool sawChecked = false;
    for (const auto& run : snapshot.textRuns)
    {
        sawDisabled = sawDisabled || run.text == "Disabled";
        sawChecked = sawChecked || run.text == "Checked";
    }
    EXPECT_TRUE(sawDisabled);
    EXPECT_TRUE(sawChecked);
}

TEST(GenericMenuTests, KeyboardSkipsDisabledRowsAndActivatesTheHighlightedItem)
{
    GenericMenu menu;
    int activated = 0;
    menu.AddItem("First", [] {});
    menu.AddSeparator();
    menu.AddDisabledItem("Disabled");
    menu.AddItem("Second", [&activated] { ++activated; });
    menu.ShowAt({ 10.0f, 10.0f }, { 0.0f, 0.0f, 400.0f, 300.0f });

    EXPECT_TRUE(menu.Dispatch(Key(40u)));
    EXPECT_EQ(menu.GetHighlightedIndex(), 0);
    EXPECT_TRUE(menu.Dispatch(Key(40u)));
    EXPECT_EQ(menu.GetHighlightedIndex(), 3);
    EXPECT_TRUE(menu.Dispatch(Key(13u)));
    EXPECT_EQ(activated, 1);
    EXPECT_FALSE(menu.IsOpen());
}

TEST(GenericMenuTests, HoveringASubmenuOpensItAfterTheDelay)
{
    GenericMenu menu;
    int chosen = 0;
    std::vector<GenericMenuItem> children;
    GenericMenuItem console;
    console.label = "Console";
    console.action = [&chosen] { ++chosen; };
    children.push_back(std::move(console));
    menu.AddSubmenu("Add Tab", std::move(children));
    menu.ShowAt({ 10.0f, 10.0f }, { 0.0f, 0.0f, 400.0f, 300.0f });

    const auto root = menu.GetItemRects();
    ASSERT_EQ(root.size(), 1u);
    ASSERT_TRUE(menu.Dispatch(Pointer(UIEventType::PointerMove, Centre(root[0]))));
    EXPECT_EQ(menu.GetHighlightedIndex(), 0);
    EXPECT_EQ(menu.GetPendingSubmenuIndex(), 0u);
    EXPECT_EQ(menu.GetOpenSubmenuCount(), 0u);
    menu.Tick();
    EXPECT_EQ(menu.GetOpenSubmenuCount(), 0u);
    EXPECT_EQ(menu.GetPendingSubmenuIndex(), 0u);

    std::this_thread::sleep_for(std::chrono::milliseconds(170));
    menu.Tick();
    EXPECT_EQ(menu.GetPendingSubmenuIndex(), static_cast<std::size_t>(-1));
    ASSERT_EQ(menu.GetOpenSubmenuCount(), 1u);
    const auto submenu = menu.GetSubmenuItemRects();
    ASSERT_EQ(submenu.size(), 1u);
    ASSERT_TRUE(menu.Dispatch(Pointer(UIEventType::PointerDown, Centre(submenu[0]))));
    EXPECT_EQ(chosen, 1);
    EXPECT_FALSE(menu.IsOpen());
}

TEST(GenericMenuTests, ScrollingClampsToTheMenuContent)
{
    GenericMenu menu;
    for (int index = 0; index < 20; ++index)
        menu.AddItem("Item " + std::to_string(index), [] {});
    menu.SetMaxHeight(90.0f);
    menu.ShowAt({ 10.0f, 10.0f }, { 0.0f, 0.0f, 400.0f, 300.0f });
    EXPECT_LE(menu.GetRect().height, 90.0f);
    EXPECT_FLOAT_EQ(menu.GetScrollOffset(), 0.0f);

    UIInputEvent wheel = Pointer(UIEventType::Scroll, Centre(menu.GetRect()));
    wheel.wheel = -1.0f;
    ASSERT_TRUE(menu.Dispatch(wheel));
    EXPECT_GT(menu.GetScrollOffset(), 0.0f);

    wheel.wheel = -1000.0f;
    ASSERT_TRUE(menu.Dispatch(wheel));
    const float contentHeight = 20.0f * 22.0f + 8.0f;
    EXPECT_LE(menu.GetScrollOffset(), contentHeight - menu.GetRect().height + 0.01f);
}

TEST(GenericMenuTests, KeyboardFocusMovesIntoAndOutOfSubmenus)
{
    GenericMenu menu;
    int copied = 0;
    int deep = 0;
    std::vector<GenericMenuItem> moreChildren;
    GenericMenuItem deepItem;
    deepItem.label = "Deep";
    deepItem.action = [&deep] { ++deep; };
    moreChildren.push_back(std::move(deepItem));
    GenericMenuItem more;
    more.label = "More";
    more.submenu = std::move(moreChildren);

    std::vector<GenericMenuItem> children;
    GenericMenuItem copy;
    copy.label = "Copy";
    copy.action = [&copied] { ++copied; };
    children.push_back(std::move(copy));
    children.push_back(std::move(more));
    menu.AddSubmenu("Edit", std::move(children));
    menu.AddItem("View", [] {});
    menu.ShowAt({ 10.0f, 10.0f }, { 0.0f, 0.0f, 400.0f, 300.0f });

    EXPECT_TRUE(menu.Dispatch(Key(40u)));
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 0);
    EXPECT_TRUE(menu.Dispatch(Key(39u)));
    EXPECT_EQ(menu.GetActiveLevelIndex(), 1u);
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 0);
    EXPECT_EQ(menu.GetHighlightedIndex(), 0); // the parent stays highlighted

    EXPECT_TRUE(menu.Dispatch(Key(40u)));
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 1);
    EXPECT_TRUE(menu.Dispatch(Key(39u)));
    EXPECT_EQ(menu.GetActiveLevelIndex(), 2u);
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 0);

    EXPECT_TRUE(menu.Dispatch(Key(37u)));
    EXPECT_EQ(menu.GetActiveLevelIndex(), 1u);
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 1);
    EXPECT_TRUE(menu.Dispatch(Key(37u)));
    EXPECT_EQ(menu.GetActiveLevelIndex(), 0u);
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 0);

    EXPECT_TRUE(menu.Dispatch(Key(39u)));
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 0);
    EXPECT_TRUE(menu.Dispatch(Key(13u)));
    EXPECT_EQ(copied, 1);
    EXPECT_FALSE(menu.IsOpen());
}

TEST(GenericMenuTests, HomeAndEndSkipDisabledRows)
{
    GenericMenu menu;
    menu.AddDisabledItem("Disabled Top");
    menu.AddItem("First", [] {});
    menu.AddItem("Second", [] {});
    menu.AddDisabledItem("Disabled Bottom");
    menu.ShowAt({ 10.0f, 10.0f }, { 0.0f, 0.0f, 400.0f, 300.0f });

    EXPECT_TRUE(menu.Dispatch(Key(35u))); // End
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 2);
    EXPECT_TRUE(menu.Dispatch(Key(36u))); // Home
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 1);
}

TEST(GenericMenuTests, RehoveringAnOpenSubmenuParentKeepsTheChildLevel)
{
    GenericMenu menu;
    std::vector<GenericMenuItem> children;
    GenericMenuItem first;
    first.label = "First";
    children.push_back(std::move(first));
    GenericMenuItem second;
    second.label = "Second";
    children.push_back(std::move(second));
    menu.AddSubmenu("Parent", std::move(children));
    menu.ShowAt({ 10.0f, 10.0f }, { 0.0f, 0.0f, 400.0f, 300.0f });

    const auto root = menu.GetItemRects();
    ASSERT_TRUE(menu.Dispatch(Pointer(UIEventType::PointerMove, Centre(root[0]))));
    menu.Tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(170));
    menu.Tick();
    ASSERT_EQ(menu.GetOpenSubmenuCount(), 1u);
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), -1);
    ASSERT_TRUE(menu.Dispatch(Key(40u)));
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 0);

    ASSERT_TRUE(menu.Dispatch(Pointer(UIEventType::PointerMove, Centre(root[0]))));
    std::this_thread::sleep_for(std::chrono::milliseconds(170));
    menu.Tick();
    EXPECT_EQ(menu.GetOpenSubmenuCount(), 1u);
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 0);
}

TEST(GenericMenuTests, OpeningASubmenuFocusesItsFirstEnabledItem)
{
    GenericMenu menu;
    std::vector<GenericMenuItem> children;
    GenericMenuItem disabled;
    disabled.label = "Disabled";
    disabled.enabled = false;
    children.push_back(std::move(disabled));
    GenericMenuItem enabled;
    enabled.label = "Enabled";
    children.push_back(std::move(enabled));
    menu.AddSubmenu("Parent", std::move(children));
    menu.ShowAt({ 10.0f, 10.0f }, { 0.0f, 0.0f, 400.0f, 300.0f });

    EXPECT_TRUE(menu.Dispatch(Key(40u)));
    EXPECT_TRUE(menu.Dispatch(Key(39u)));
    ASSERT_EQ(menu.GetActiveLevelIndex(), 1u);
    EXPECT_EQ(menu.GetActiveHighlightedIndex(), 1);
}

TEST(GenericMenuTests, CrossingPaddingKeepsEachParentOpenAndActivatesTheLeaf)
{
    GenericMenu menu;
    bool executed = false;
    GenericMenuItem preset{.label = "Tall", .action = [&]
                                            { executed = true; }};
    GenericMenuItem layout{.label = "Layout", .submenu = {preset}};
    menu.AddItem("Profiler", [] {});
    menu.AddSubmenu("Window", {layout});
    menu.ShowAt({10.0f, 20.0f}, {0.0f, 0.0f, 800.0f, 400.0f});

    auto row = menu.GetItemRects().back();
    for (std::size_t depth = 1u; depth <= 2u; ++depth)
    {
        ASSERT_TRUE(menu.Dispatch(Pointer(UIEventType::PointerDown, Centre(row))));
        const auto levels = menu.GetLevelRects();
        ASSERT_EQ(levels.size(), depth + 1u);
        const float boundary = levels[depth - 1u].x + levels[depth - 1u].width;
        EXPECT_FLOAT_EQ(levels[depth].x, boundary);
        for (float x : {boundary - 1.0f, boundary, boundary + 1.0f})
        {
            ASSERT_TRUE(menu.Dispatch(Pointer(UIEventType::PointerMove, {x, Centre(row).y})));
            ASSERT_EQ(menu.GetOpenSubmenuCount(), depth);
            EXPECT_EQ(menu.GetHighlightedIndex(), 1);
        }
        ASSERT_EQ(menu.GetSubmenuItemRects().size(), 1u);
        row = menu.GetSubmenuItemRects().front();
    }
    ASSERT_TRUE(menu.Dispatch(Pointer(UIEventType::PointerDown, Centre(row))));
    EXPECT_TRUE(executed);
    EXPECT_FALSE(menu.IsOpen());
}

TEST(GenericMenuTests, LeftOpeningLevelsKeepTheirDirectionAndDrawLocalTriangles)
{
    GenericMenu menu;
    GenericMenuItem leaf{.label = "Preset"};
    GenericMenuItem layout{.label = "Layout", .submenu = {leaf}};
    menu.AddSubmenu("Window", {layout});
    menu.ShowAt({790.0f, 190.0f}, {10.0f, 20.0f, 800.0f, 200.0f});

    UIDrawSnapshot collapsed;
    menu.Draw(collapsed);
    ASSERT_EQ(collapsed.textRuns.size(), 1u);
    ASSERT_GE(collapsed.vertices.size(), 3u);
    EXPECT_GT(collapsed.vertices.back().position[0], collapsed.vertices[collapsed.vertices.size() - 3u].position[0]);

    ASSERT_TRUE(menu.Dispatch(Key(40u)));
    ASSERT_TRUE(menu.Dispatch(Key(39u)));
    ASSERT_TRUE(menu.Dispatch(Key(39u)));
    const auto levels = menu.GetLevelRects();
    ASSERT_EQ(levels.size(), 3u);
    EXPECT_FLOAT_EQ(levels[2].x + levels[2].width, levels[1].x);
    EXPECT_FLOAT_EQ(levels[1].x + levels[1].width, levels[0].x);

    UIDrawSnapshot expanded;
    menu.Draw(expanded, {levels.back().x, levels.back().y});
    ASSERT_EQ(expanded.textRuns.size(), 3u);
    ASSERT_EQ(expanded.clips.size(), 3u);
    EXPECT_FLOAT_EQ(expanded.clips.back().left, 0.0f);
    EXPECT_FLOAT_EQ(expanded.clips.back().top, 0.0f);
    EXPECT_EQ(expanded.textRuns.back().text, "Preset");
    EXPECT_LT(expanded.textRuns.back().x, levels.back().width);
    EXPECT_GT(expanded.textRuns.front().x, levels.back().width + levels[1].width);

    ASSERT_TRUE(menu.Dispatch(Key(27u)));
    EXPECT_EQ(menu.GetOpenSubmenuCount(), 1u);
    ASSERT_TRUE(menu.Dispatch(Key(27u)));
    EXPECT_EQ(menu.GetOpenSubmenuCount(), 0u);
    EXPECT_TRUE(menu.IsOpen());
}

TEST(GenericMenuTests, KeyboardAndScrollCancelStaleHover)
{
    GenericMenu menu;
    GenericMenuItem preset{.label = "Tall"};
    menu.AddSubmenu("Layout", {preset});
    menu.AddItem("Next", [] {});
    menu.AddSubmenu("Unavailable", {preset}, false);
    menu.SetMaxHeight(52.0f);
    menu.ShowAt({0.0f, 0.0f}, {0.0f, 0.0f, 500.0f, 300.0f});
    const auto point = Centre(menu.GetItemRects().front());
    ASSERT_TRUE(menu.Dispatch(Pointer(UIEventType::PointerMove, point)));
    ASSERT_EQ(menu.GetPendingSubmenuIndex(), 0u);
    ASSERT_TRUE(menu.Dispatch(Key(40u)));
    EXPECT_EQ(menu.GetPendingSubmenuIndex(), static_cast<std::size_t>(-1));
    ASSERT_TRUE(menu.Dispatch(Pointer(UIEventType::PointerDown, point)));
    ASSERT_EQ(menu.GetOpenSubmenuCount(), 1u);
    auto scroll = Pointer(UIEventType::Scroll, point);
    scroll.wheel = -1.0f;
    ASSERT_TRUE(menu.Dispatch(scroll));
    EXPECT_GT(menu.GetScrollOffset(), 0.0f);
    EXPECT_EQ(menu.GetOpenSubmenuCount(), 0u);
    ASSERT_TRUE(menu.Dispatch(Pointer(UIEventType::PointerMove, Centre(menu.GetItemRects().back()))));
    EXPECT_EQ(menu.GetPendingSubmenuIndex(), static_cast<std::size_t>(-1));
}

TEST(GenericMenuTests, APressOutsideClosesTheMenu)
{
    GenericMenu menu;
    menu.AddItem("Item", [] {});
    menu.ShowAt({ 10.0f, 10.0f }, { 0.0f, 0.0f, 400.0f, 300.0f });
    ASSERT_TRUE(menu.Dispatch(Pointer(UIEventType::PointerDown, { 390.0f, 290.0f })));
    EXPECT_FALSE(menu.IsOpen());
}

TEST(GenericMenuTests, PopupSurfaceContainsBothDirectionsWithoutMovingAnOpenColumn)
{
    for (const float x : {20.0f, 980.0f})
    {
        GenericMenu menu;
        GenericMenuItem child{.label = "More", .submenu = {{.label = "Frame Debugger"}}};
        menu.AddSubmenu("Analysis", {child, {.label = "Profiler"}});
        menu.AddItem("Console", [] {});
        menu.ShowAt({x, 260.0f}, {10.0f, 10.0f, 1000.0f, 280.0f});
        const auto root = menu.GetRect();
        const auto surface = menu.MeasurePopupBounds();
        ASSERT_EQ(menu.GetOpenSubmenuCount(), 0u);
        ASSERT_TRUE(menu.Dispatch(Key(40u)));
        for (std::size_t depth = 1u; depth <= 2u; ++depth)
        {
            ASSERT_TRUE(menu.Dispatch(Key(39u)));
            ASSERT_EQ(menu.GetOpenSubmenuCount(), depth);
            const auto levels = menu.GetLevelRects();
            const auto& current = levels.back();
            EXPECT_GE(current.x, surface.x);
            EXPECT_GE(current.y, surface.y);
            EXPECT_LE(current.x + current.width, surface.x + surface.width);
            EXPECT_LE(current.y + current.height, surface.y + surface.height);
            EXPECT_FLOAT_EQ(menu.GetRect().x, root.x);
            EXPECT_FLOAT_EQ(menu.GetRect().width, root.width);
        }
        ASSERT_TRUE(menu.Dispatch(Key(37u)));
        ASSERT_TRUE(menu.Dispatch(Key(37u)));
        EXPECT_EQ(menu.GetOpenSubmenuCount(), 0u);
        EXPECT_FLOAT_EQ(menu.GetRect().width, root.width);
    }
}

TEST(GenericMenuTests, RetainedPanelPaintsTheHoveredRowAndOpensDelayedSubmenu)
{
    GenericMenu menu;
    menu.AddSubmenu("Analysis", {{.label = "Profiler"}});
    menu.AddItem("Console", [] {});
    menu.AddDisabledItem("Disabled");
    menu.ShowAt({0.0f, 0.0f}, {0.0f, 0.0f, 600.0f, 300.0f});
    const auto rows = menu.GetItemRects();
    VisualPanel panel;
    auto element = std::make_unique<GenericMenuElement>(menu);
    auto* target = element.get();
    panel.SetSettings({600.0f, 300.0f, 1.0f, 1u});
    panel.SetRoot(std::move(element));
    UIInputRouter router;
    router.SetRoot(panel.GetRoot());
    uint64_t frameId = 0u;
    auto paint = [&]
    {
        panel.SetSettings({600.0f, 300.0f, 1.0f, ++frameId});
        UIDrawSnapshot snapshot;
        EXPECT_TRUE(panel.BuildFrame(snapshot));
        return snapshot;
    };
    const auto highlighted = [](const UIDrawSnapshot& frame, const Rect& row)
    {
        for (const auto& batch : frame.batches)
        {
            if (batch.vertexCount < 4u)
                continue;
            const auto& first = frame.vertices[batch.firstVertex];
            const auto& opposite = frame.vertices[batch.firstVertex + 2u];
            if (first.position[0] == row.x && first.position[1] == row.y
                && opposite.position[0] == row.x + row.width && opposite.position[1] == row.y + row.height)
                return true;
        }
        return false;
    };
    const auto initial = paint();
    ASSERT_EQ(initial.textRuns.size(), 3u);
    EXPECT_FALSE(highlighted(initial, rows[0]));
    ASSERT_TRUE(router.Dispatch(Pointer(UIEventType::PointerMove, Centre(rows[0]))));
    EXPECT_TRUE(highlighted(paint(), rows[0]));
    ASSERT_TRUE(router.Dispatch(Pointer(UIEventType::PointerMove, Centre(rows[1]))));
    const auto second = paint();
    EXPECT_TRUE(highlighted(second, rows[1]));
    EXPECT_FALSE(highlighted(second, rows[0]));
    ASSERT_TRUE(router.Dispatch(Pointer(UIEventType::PointerMove, Centre(rows[2]))));
    const auto disabled = paint();
    EXPECT_FALSE(highlighted(disabled, rows[1]));
    EXPECT_FALSE(highlighted(disabled, rows[2]));

    ASSERT_TRUE(router.Dispatch(Pointer(UIEventType::PointerMove, Centre(rows[0]))));
    EXPECT_TRUE(highlighted(paint(), rows[0]));
    EXPECT_EQ(paint().textRuns.size(), 3u);
    std::this_thread::sleep_for(std::chrono::milliseconds(170));
    target->Tick();
    const auto expanded = paint();
    ASSERT_EQ(expanded.textRuns.size(), 4u);
    EXPECT_EQ(expanded.textRuns.back().text, "Profiler");
    EXPECT_FLOAT_EQ(expanded.textRuns.front().x, initial.textRuns.front().x);
    EXPECT_FLOAT_EQ(expanded.textRuns.front().fontSize, initial.textRuns.front().fontSize);
    ASSERT_TRUE(router.Dispatch(Pointer(UIEventType::PointerMove, Centre(rows[1]))));
    const auto collapsed = paint();
    EXPECT_EQ(collapsed.textRuns.size(), 3u);
    EXPECT_TRUE(highlighted(collapsed, rows[1]));
}

TEST(GenericMenuTests, AReconciledMenuElementStillDispatchesIntoItsMenu)
{
    GenericMenu menu;
    bool clicked = false;
    menu.AddItem("Item", [&clicked] { clicked = true; });
    menu.ShowAt({ 0.0f, 0.0f }, { 0.0f, 0.0f, 400.0f, 300.0f });

    VisualPanel panel;
    PanelSettings settings;
    settings.width = 400.0f;
    settings.height = 300.0f;
    settings.frameId = 1u;
    panel.SetSettings(settings);
    // A Panel hands its rebuilt content over with refreshDeclaredListeners = true, which is the path
    // that moved the declaration's listeners onto the reused element.
    panel.SetRoot(std::make_unique<GenericMenuElement>(menu, "menu-list"), true);
    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    // The second build reconciles the fresh declaration against the tree the panel holds.
    settings.frameId = 2u;
    panel.SetSettings(settings);
    panel.SetRoot(std::make_unique<GenericMenuElement>(menu, "menu-list"), true);
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    // The declaration is destroyed by now. Force the allocator to reuse its block, so a listener that
    // still points at it reads overwritten memory instead of whatever happened to survive.
    for (int churn = 0; churn < 64; ++churn)
    {
        auto filler = std::make_unique<std::vector<uint8_t>>(2048u, 0xDDu);
        filler.reset();
    }

    const auto rects = menu.GetItemRects();
    ASSERT_EQ(rects.size(), 1u);
    UIInputRouter router;
    router.SetRoot(panel.GetRoot());
    const auto row = Centre(rects.front());
    ASSERT_TRUE(router.Dispatch(Pointer(UIEventType::PointerDown, row)));
    ASSERT_TRUE(router.Dispatch(Pointer(UIEventType::PointerUp, row)));

    EXPECT_TRUE(clicked);
    EXPECT_FALSE(menu.IsOpen());
}
} // namespace NLS::UI
