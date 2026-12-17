#include "Panels/SceneViewOverlayPopup.h"
#include "Panels/SceneViewOverlayDrag.h"
#include <array>
#include <algorithm>
#include "Panels/SceneViewOverlayResize.h"
#include <gtest/gtest.h>

#include "Panels/SceneViewOverlayLayout.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace NLS;
using namespace NLS::Editor;

namespace
{
constexpr Maths::Rect Viewport{512.0f, 50.0f, 1536.0f, 1017.0f};
const Maths::Vector2 OrientationSize{85.0f, 109.0f};
}

TEST(SceneViewOverlayLayoutTests, RightColumnAnchorsToTheViewportRightEdge)
{
    SceneViewOverlayLayout layout;
    layout.Ensure("Orientation", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 85.0f, 109.0f});
    const auto rect = layout.ResolveRect("Orientation", Viewport, OrientationSize);
    EXPECT_FLOAT_EQ(rect.width, OrientationSize.x);
    EXPECT_FLOAT_EQ(rect.height, OrientationSize.y);
    EXPECT_FLOAT_EQ(rect.x + rect.width, Viewport.x + Viewport.width - 2);
    EXPECT_GE(rect.y, Viewport.y);
}

TEST(SceneViewOverlayLayoutTests, SideContainersReserveOnlyTheirOccupiedWidths)
{
    using Dock = SceneViewOverlayDock;
    SceneViewOverlayLayout layout;
    layout.Ensure("Panel", Dock::RightDynamicPanel, {});
    layout.Ensure("Tools", Dock::RightToolbar, {});
    layout.Ensure("Column", Dock::RightColumn, {});
    layout.SetDynamicPanelWidth(Dock::RightDynamicPanel, 250.0f);
    const auto all = layout.ResolveRects(Viewport, {{"Panel", {120, 100}}, {"Tools", {38, 100}}, {"Column", {92, 80}}});
    EXPECT_LT(all.at("Column").x + all.at("Column").width, all.at("Panel").x);
    EXPECT_LT(all.at("Panel").x + all.at("Panel").width, all.at("Tools").x);
    EXPECT_FLOAT_EQ(all.at("Tools").x + all.at("Tools").width, Viewport.x + Viewport.width);
    EXPECT_FLOAT_EQ(all.at("Panel").width, 250.0f);

    layout.SetVisible("Panel", false);
    layout.SetVisible("Tools", false);
    const auto lone = layout.ResolveRects(Viewport, {{"Column", {92, 80}}});
    EXPECT_FLOAT_EQ(lone.at("Column").x + lone.at("Column").width, Viewport.x + Viewport.width - 2);
}

TEST(SceneViewOverlayLayoutTests, EdgeToolbarsReserveSpaceRegardlessOfPanelDisplacement)
{
    using Dock = SceneViewOverlayDock;
    constexpr Maths::Rect view{100, 60, 1200, 800};
    SceneViewOverlayLayout layout;
    layout.Ensure("tools", Dock::TopToolbar, {});
    const std::unordered_map<std::string, Maths::Vector2> sizes{{"tools", {42, 22}}};
    const auto empty = layout.ResolveDockBounds(view, {}).scene;
    EXPECT_FLOAT_EQ(empty.width, 1200);
    EXPECT_FLOAT_EQ(empty.height, 798);
    for (bool displace : {false, true})
    {
        layout.SetDynamicPanelsDisplace(displace);
        for (const auto dock : {Dock::TopToolbar, Dock::BottomToolbar, Dock::LeftToolbar, Dock::RightToolbar, Dock::LeftColumn, Dock::RightColumn, Dock::Floating})
        {
            SCOPED_TRACE(static_cast<int>(dock));
            layout.SetDock("tools", dock, SceneViewOverlaySection::Before, 0);
            const auto scene = layout.ResolveDockBounds(view, sizes).scene;
            EXPECT_FLOAT_EQ(scene.x, dock == Dock::LeftToolbar ? 143 : 100);
            EXPECT_FLOAT_EQ(scene.y, dock == Dock::TopToolbar ? 83 : 61);
            EXPECT_FLOAT_EQ(scene.width, dock == Dock::LeftToolbar || dock == Dock::RightToolbar ? 1157 : 1200);
            EXPECT_FLOAT_EQ(scene.height, dock == Dock::TopToolbar || dock == Dock::BottomToolbar ? 776 : 798);
        }
    }
}

TEST(SceneViewOverlayLayoutTests, SidePanelsSitInsideTheToolbarsAndOnlyDisplaceWhenRequested)
{
    using Dock = SceneViewOverlayDock;
    SceneViewOverlayLayout layout;
    layout.Ensure("row", Dock::TopToolbar, {});
    layout.Ensure("small", Dock::TopToolbar, {}).section = SceneViewOverlaySection::After;
    layout.Ensure("foot", Dock::BottomToolbar, {});
    layout.Ensure("tools", Dock::LeftToolbar, {});
    layout.Ensure("right", Dock::RightToolbar, {});
    layout.Ensure("panel", Dock::LeftDynamicPanel, {});
    layout.Ensure("preview", Dock::RightDynamicPanel, {});
    constexpr Maths::Rect view{20, 10, 1200, 800};
    const std::unordered_map<std::string, Maths::Vector2> sizes{
        {"row", {260, 32}}, {"small", {60, 22}}, {"foot", {120, 22}}, {"tools", {34, 160}}, {"right", {40, 80}}, {"panel", {210, 150}}, {"preview", {150, 160}}};
    const auto image = layout.ResolveDockBounds(view, sizes).scene;
    EXPECT_FLOAT_EQ(image.x, 55);
    EXPECT_FLOAT_EQ(image.y, 43);
    EXPECT_FLOAT_EQ(image.width, 1124);
    EXPECT_FLOAT_EQ(image.height, 744);
    layout.SetDynamicPanelsDisplace(true);
    const auto resized = layout.ResolveDockBounds(view, sizes).scene;
    EXPECT_FLOAT_EQ(resized.x, image.x + 210);
    EXPECT_FLOAT_EQ(resized.width, image.width - 360);
    EXPECT_FLOAT_EQ(resized.height, image.height);
    const auto rects = layout.ResolveRects(view, sizes);
    EXPECT_FLOAT_EQ(rects.at("panel").x + rects.at("panel").width, resized.x);
    EXPECT_FLOAT_EQ(rects.at("preview").x, resized.x + resized.width);
    EXPECT_FLOAT_EQ(rects.at("tools").y, image.y);
    EXPECT_FLOAT_EQ(rects.at("right").y, image.y);
    layout.SetVisible("row", false);
    EXPECT_FLOAT_EQ(layout.ResolveDockBounds(view, sizes).scene.height, image.height + 10);
    const auto tiny = layout.ResolveDockBounds({20, 10, 25, 18}, sizes).scene;
    EXPECT_LE(tiny.x, 45);
    EXPECT_LE(tiny.y, 28);
    EXPECT_FLOAT_EQ(tiny.width, 0);
    EXPECT_FLOAT_EQ(tiny.height, 0);
}

TEST(SceneViewOverlayLayoutTests, ColumnOrderStacksOverlaysDownTheSameEdge)
{
    SceneViewOverlayLayout layout;
    auto& first = layout.Ensure("Orientation", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 85.0f, 109.0f});
    first.order = 0;
    auto& second = layout.Ensure("Cameras", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 250.0f, 180.0f});
    second.order = 1;
    const auto top = layout.ResolveRect("Orientation", Viewport, OrientationSize);
    const auto below = layout.ResolveRect("Cameras", Viewport, {250.0f, 180.0f});
    EXPECT_FLOAT_EQ(top.x + top.width, Viewport.x + Viewport.width - 2);
    EXPECT_GT(below.y, top.y + top.height - 1.0f);
}

TEST(SceneViewOverlayLayoutTests, CancelledDragRestoresTheDockedPlacement)
{
    SceneViewOverlayLayout layout;
    auto& state = layout.Ensure("Orientation", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 85.0f, 109.0f});
    state.order = 2;
    const auto before = state;
    ASSERT_TRUE(layout.BeginDrag("Orientation", {1200.0f, 300.0f}, Viewport, OrientationSize));
    ASSERT_TRUE(layout.UpdateDrag({900.0f, 600.0f}, Viewport, OrientationSize));
    layout.CancelDrag();
    ASSERT_FALSE(layout.IsDragging());
    EXPECT_EQ(state.dock, before.dock);
    EXPECT_EQ(state.order, before.order);
    EXPECT_EQ(state.zOrder, before.zOrder);
    EXPECT_FLOAT_EQ(state.floatingRect.x, before.floatingRect.x);
    EXPECT_FLOAT_EQ(state.floatingRect.y, before.floatingRect.y);
}

TEST(SceneViewOverlayLayoutTests, DroppingInTheRightToolbarLaneDocksToTheRightToolbar)
{
    SceneViewOverlayLayout layout;
    layout.Ensure("Orientation", SceneViewOverlayDock::Floating, {200.0f, 200.0f, 85.0f, 109.0f});
    ASSERT_TRUE(layout.BeginDrag("Orientation", {209.0f, 209.0f}, Viewport, OrientationSize));
    ASSERT_TRUE(layout.UpdateDrag({Viewport.x + Viewport.width - 3.0f, 500.0f}, Viewport, OrientationSize));
    ASSERT_TRUE(layout.EndDrag({Viewport.x + Viewport.width - 3.0f, 500.0f}, Viewport, OrientationSize));
    const auto* state = layout.Find("Orientation");
    ASSERT_NE(state, nullptr);
    EXPECT_EQ(state->dock, SceneViewOverlayDock::RightToolbar);
    EXPECT_GE(state->order, 0);
}

TEST(SceneViewOverlayLayoutTests, FloatingDropKeepsTheHeaderInsideTheCanvas)
{
    SceneViewOverlayLayout layout;
    auto& state = layout.Ensure("toolbar", SceneViewOverlayDock::Floating, {600.0f, 200.0f, 220.0f, 32.0f});
    state.layout = SceneViewOverlayLayoutMode::HorizontalToolbar;
    ASSERT_TRUE(layout.BeginDrag("toolbar", {609.0f, 209.0f}, Viewport, {220.0f, 32.0f}));
    ASSERT_TRUE(layout.EndDrag({100.0f, 100.0f}, Viewport, {220.0f, 32.0f}, false));
    EXPECT_EQ(state.dock, SceneViewOverlayDock::Floating);
    EXPECT_FLOAT_EQ(state.floatingRect.x, Viewport.x + 0.001f - 9.0f);
    EXPECT_FLOAT_EQ(state.floatingRect.y, 91.0f);
    EXPECT_FLOAT_EQ(state.floatingRect.width, 220.0f);
    EXPECT_FLOAT_EQ(state.floatingRect.height, 32.0f);
}

TEST(SceneViewOverlayLayoutTests, LayoutRoundTripKeepsColumnDockAndLegacyFilesStillLoad)
{
    const auto dir = std::filesystem::current_path() / "tmp" / "overlay-layout-test";
    std::filesystem::create_directories(dir);
    const auto path = dir / "round-trip.layout";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    {
        SceneViewOverlayLayout layout;
        auto& state = layout.Ensure("Orientation", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 85.0f, 109.0f});
        state.collapsed = true;
        state.order = 3;
        ASSERT_TRUE(layout.Save(path));
    }
    SceneViewOverlayLayout restored;
    ASSERT_TRUE(restored.Load(path));
    const auto* state = restored.Find("Orientation");
    ASSERT_NE(state, nullptr);
    EXPECT_EQ(state->dock, SceneViewOverlayDock::RightColumn);
    EXPECT_TRUE(state->collapsed);
    EXPECT_EQ(state->order, 3);
    std::filesystem::remove(path, ignored);

    const auto legacyPath = dir / "legacy.layout";
    {
        std::ofstream legacy(legacyPath, std::ios::trunc);
        ASSERT_TRUE(static_cast<bool>(legacy));
        legacy << "version|1\n";
        legacy << "scene-toolbar-overlay|top|1|0|0|32.0|8.0|820.0|32.0|4\n";
        legacy << "scene-transform-toolbar|left-toolbar|1|0|0|8.0|8.0|42.0|248.0|5\n";
        legacy << "overlay-menu|left-column|1|0|0|8.0|8.0|46.0|24.0|6\n";
        // An id written by an older build that prefixed the built-in overlays.
        legacy << std::string("uni") + "ty-search-toolbar|top|0|0|2|8.0|8.0|220.0|32.0|7\n";
    }
    SceneViewOverlayLayout legacyLayout;
    ASSERT_TRUE(legacyLayout.Load(legacyPath));
    // Pre-rename ids are migrated on load so old layout files keep working.
    const auto* toolbar = legacyLayout.Find("scene-view-toolbar");
    ASSERT_NE(toolbar, nullptr);
    EXPECT_EQ(toolbar->dock, SceneViewOverlayDock::TopToolbar);
    EXPECT_FLOAT_EQ(toolbar->floatingRect.width, 820.0f);
    EXPECT_EQ(legacyLayout.Find("scene-toolbar-overlay"), nullptr);
    ASSERT_NE(legacyLayout.Find("scene-transform-toolbar"), nullptr);
    ASSERT_NE(legacyLayout.Find("Overlays/OverlayMenu"), nullptr);
    ASSERT_NE(legacyLayout.Find("scene-view-search-toolbar"), nullptr);
    std::filesystem::remove(legacyPath, ignored);
}

TEST(SceneViewOverlayLayoutTests, NineZonesPlaceOverlaysOnTheirOwnEdge)
{
    SceneViewOverlayLayout layout;
    layout.Ensure("top", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 200.0f, 30.0f});
    layout.Ensure("bottom", SceneViewOverlayDock::BottomToolbar, {8.0f, 8.0f, 200.0f, 30.0f});
    layout.Ensure("left", SceneViewOverlayDock::LeftToolbar, {8.0f, 8.0f, 40.0f, 120.0f});
    layout.Ensure("right", SceneViewOverlayDock::RightToolbar, {8.0f, 8.0f, 40.0f, 120.0f});
    layout.Ensure("lc", SceneViewOverlayDock::LeftColumn, {8.0f, 8.0f, 85.0f, 109.0f});
    layout.Ensure("rc", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 85.0f, 109.0f});
    layout.Ensure("ldp", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 280.0f, 200.0f});
    layout.Ensure("rdp", SceneViewOverlayDock::RightDynamicPanel, {8.0f, 8.0f, 280.0f, 200.0f});
    layout.Ensure("float", SceneViewOverlayDock::Floating, {700.0f, 400.0f, 200.0f, 120.0f});

    const auto top = layout.ResolveRect("top", Viewport, {200.0f, 30.0f});
    const auto bottom = layout.ResolveRect("bottom", Viewport, {200.0f, 30.0f});
    const auto left = layout.ResolveRect("left", Viewport, {40.0f, 120.0f});
    const auto right = layout.ResolveRect("right", Viewport, {40.0f, 120.0f});
    const auto lc = layout.ResolveRect("lc", Viewport, {85.0f, 109.0f});
    const auto rc = layout.ResolveRect("rc", Viewport, {85.0f, 109.0f});
    const auto ldp = layout.ResolveRect("ldp", Viewport, {280.0f, 200.0f});
    const auto rdp = layout.ResolveRect("rdp", Viewport, {280.0f, 200.0f});
    const auto floating = layout.ResolveRect("float", Viewport, {200.0f, 120.0f});

    EXPECT_FLOAT_EQ(top.x, Viewport.x);
    EXPECT_FLOAT_EQ(top.y, Viewport.y);
    EXPECT_FLOAT_EQ(bottom.y + bottom.height, Viewport.y + Viewport.height);
    EXPECT_FLOAT_EQ(left.x, Viewport.x);
    EXPECT_FLOAT_EQ(right.x + right.width, Viewport.x + Viewport.width);
    EXPECT_FLOAT_EQ(lc.x, Viewport.x + 2);
    EXPECT_FLOAT_EQ(rc.x + rc.width, Viewport.x + Viewport.width - 2);
    EXPECT_FLOAT_EQ(ldp.x, Viewport.x + 8.0f);
    EXPECT_FLOAT_EQ(rdp.x + rdp.width, Viewport.x + Viewport.width - 8.0f);
    EXPECT_FLOAT_EQ(floating.x, 700.0f);
    EXPECT_FLOAT_EQ(floating.y, 400.0f);
}

TEST(SceneViewOverlayLayoutTests, SectionsStackFromTheirOwnEdge)
{
    SceneViewOverlayLayout layout;
    auto& before = layout.Ensure("before", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 160.0f, 28.0f});
    before.section = SceneViewOverlaySection::Before;
    before.order = 0;
    auto& beforeNext = layout.Ensure("before-next", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 160.0f, 28.0f});
    beforeNext.section = SceneViewOverlaySection::Before;
    beforeNext.order = 1;
    auto& after = layout.Ensure("after", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 160.0f, 28.0f});
    after.section = SceneViewOverlaySection::After;
    after.order = 0;

    const auto first = layout.ResolveRect("before", Viewport, {160.0f, 28.0f});
    const auto second = layout.ResolveRect("before-next", Viewport, {160.0f, 28.0f});
    const auto rightSide = layout.ResolveRect("after", Viewport, {160.0f, 28.0f});
    EXPECT_GT(second.x, first.x);
    EXPECT_FLOAT_EQ(rightSide.x + rightSide.width, Viewport.x + Viewport.width);
}

TEST(SceneViewOverlayLayoutTests, SizeOverrideWinsAndClampsToMinMax)
{
    SceneViewOverlayLayout layout;
    auto& state = layout.Ensure("panel", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 250.0f, 180.0f});
    state.minSize = {120.0f, 90.0f};
    state.maxSize = {400.0f, 300.0f};

    const auto declared = layout.ResolveRect("panel", Viewport, {250.0f, 180.0f});
    EXPECT_FLOAT_EQ(declared.width, 250.0f);

    layout.SetSize("panel", {900.0f, 40.0f});
    const auto clamped = layout.ResolveRect("panel", Viewport, {250.0f, 180.0f});
    EXPECT_FLOAT_EQ(clamped.width, 400.0f);
    EXPECT_FLOAT_EQ(clamped.height, 90.0f);

    layout.ResetSize("panel");
    const auto reset = layout.ResolveRect("panel", Viewport, {250.0f, 180.0f});
    EXPECT_FLOAT_EQ(reset.width, 250.0f);
    EXPECT_FLOAT_EQ(reset.height, 180.0f);
}

TEST(SceneViewOverlayLayoutTests, AfterSectionLaysOutIndexOrderWithRealSizes)
{
    SceneViewOverlayLayout layout;
    auto& view = layout.Ensure("view", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 620.0f, 32.0f});
    view.section = SceneViewOverlaySection::After;
    view.order = 0;
    auto& draw = layout.Ensure("draw", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 158.0f, 32.0f});
    draw.section = SceneViewOverlaySection::After;
    draw.order = 1;
    auto& search = layout.Ensure("search", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 220.0f, 32.0f});
    search.section = SceneViewOverlaySection::After;
    search.order = 2;

    const auto rects = layout.ResolveRects(Viewport,
                                           {{"view", {620.0f, 32.0f}}, {"draw", {158.0f, 32.0f}}, {"search", {220.0f, 32.0f}}});
    ASSERT_EQ(rects.size(), 3u);
    const auto& viewRect = rects.at("view");
    const auto& drawRect = rects.at("draw");
    const auto& searchRect = rects.at("search");
    // The top-right cluster reads View Options, Draw Modes, Search from left to right.
    EXPECT_LT(viewRect.x, drawRect.x);
    EXPECT_LT(drawRect.x, searchRect.x);
    EXPECT_LE(viewRect.x + viewRect.width, drawRect.x);
    EXPECT_LE(drawRect.x + drawRect.width, searchRect.x);
    EXPECT_FLOAT_EQ(searchRect.x + searchRect.width, Viewport.x + Viewport.width);
}

TEST(SceneViewOverlayLayoutTests, LegacyTabContainersMigrateToSeparateSlotsOnLoad)
{
    const auto path = std::filesystem::temp_directory_path() / "nullus-overlay-containers.layout";
    SceneViewOverlayLayout layout;
    auto& first = layout.Ensure("first", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 160.0f, 32.0f});
    first.section = SceneViewOverlaySection::Before;
    first.order = 0;
    auto& second = layout.Ensure("second", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 220.0f, 32.0f});
    second.section = SceneViewOverlaySection::Before;
    second.order = 0;
    layout.SetContainer("second", "first");

    const auto legacyRects = layout.ResolveRects(Viewport,
                                                 {{"first", {160.0f, 32.0f}}, {"second", {220.0f, 32.0f}}});
    ASSERT_EQ(legacyRects.size(), 2u);
    EXPECT_FLOAT_EQ(legacyRects.at("first").x, legacyRects.at("second").x);

    ASSERT_TRUE(layout.Save(path));
    SceneViewOverlayLayout loaded;
    ASSERT_TRUE(loaded.Load(path));
    const auto* loadedFirst = loaded.Find("first");
    const auto* loadedSecond = loaded.Find("second");
    ASSERT_NE(loadedFirst, nullptr);
    ASSERT_NE(loadedSecond, nullptr);
    EXPECT_TRUE(loadedFirst->containerId.empty());
    EXPECT_TRUE(loadedSecond->containerId.empty());

    // Containers stack overlays in sections instead of tabs, so legacy members become
    // separate slots in the same section after migration.
    const auto migratedRects = loaded.ResolveRects(Viewport,
                                                   {{"first", {160.0f, 32.0f}}, {"second", {220.0f, 32.0f}}});
    ASSERT_EQ(migratedRects.size(), 2u);
    EXPECT_NE(migratedRects.at("first").x, migratedRects.at("second").x);
    std::filesystem::remove(path);
}

TEST(SceneViewOverlayLayoutTests, DynamicPanelWidthIsSharedAndPersists)
{
    const auto path = std::filesystem::temp_directory_path() / "nullus-dynamic-panel-width.layout";
    SceneViewOverlayLayout layout;
    auto& first = layout.Ensure("panel-a", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 200.0f, 180.0f});
    first.section = SceneViewOverlaySection::Before;
    first.order = 0;
    auto& second = layout.Ensure("panel-b", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 280.0f, 120.0f});
    second.section = SceneViewOverlaySection::Before;
    second.order = 1;
    layout.SetDynamicPanelWidth(SceneViewOverlayDock::LeftDynamicPanel, 300.0f);

    const auto rects = layout.ResolveRects(Viewport,
                                           {{"panel-a", {200.0f, 180.0f}}, {"panel-b", {280.0f, 120.0f}}});
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects.at("panel-a").width, 300.0f);
    EXPECT_FLOAT_EQ(rects.at("panel-b").width, 300.0f);
    EXPECT_FLOAT_EQ(rects.at("panel-a").x, rects.at("panel-b").x);

    ASSERT_TRUE(layout.Save(path));
    SceneViewOverlayLayout loaded;
    ASSERT_TRUE(loaded.Load(path));
    EXPECT_FLOAT_EQ(loaded.ResolveDynamicPanelWidth(SceneViewOverlayDock::LeftDynamicPanel, 0.0f), 300.0f);
    std::filesystem::remove(path);
}

TEST(SceneViewOverlayLayoutTests, DynamicPanelMinimizedFoldsMembersAndUsesMinimumWidth)
{
    SceneViewOverlayLayout layout;
    auto& first = layout.Ensure("panel-a", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 200.0f, 180.0f});
    first.section = SceneViewOverlaySection::Before;
    first.order = 0;
    auto& second = layout.Ensure("panel-b", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 280.0f, 120.0f});
    second.section = SceneViewOverlaySection::Before;
    second.order = 1;
    layout.SetDynamicPanelWidth(SceneViewOverlayDock::LeftDynamicPanel, 300.0f);

    layout.SetDynamicPanelMinimized(SceneViewOverlayDock::LeftDynamicPanel, true);
    EXPECT_TRUE(layout.IsDynamicPanelMinimized(SceneViewOverlayDock::LeftDynamicPanel));
    EXPECT_FLOAT_EQ(layout.ResolveDynamicPanelWidth(SceneViewOverlayDock::LeftDynamicPanel, 500.0f), 120.0f);
    EXPECT_TRUE(first.folded);
    EXPECT_TRUE(second.folded);

    const auto rects = layout.ResolveRects(Viewport,
                                           {{"panel-a", {200.0f, 180.0f}}, {"panel-b", {280.0f, 120.0f}}});
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects.at("panel-a").width, 120.0f);
    EXPECT_FLOAT_EQ(rects.at("panel-b").width, 120.0f);

    layout.SetDynamicPanelMinimized(SceneViewOverlayDock::LeftDynamicPanel, false);
    EXPECT_FALSE(layout.IsDynamicPanelMinimized(SceneViewOverlayDock::LeftDynamicPanel));
    EXPECT_FALSE(first.folded);
    EXPECT_FALSE(second.folded);
    // The panel width the user dragged to survives a trip through another state.
    EXPECT_FLOAT_EQ(layout.ResolveDynamicPanelWidth(SceneViewOverlayDock::LeftDynamicPanel, 500.0f), 300.0f);
}

TEST(SceneViewOverlayLayoutTests, DynamicPanelToolbarCollapsesMembersToTheMinimumStrip)
{
    SceneViewOverlayLayout layout;
    auto& first = layout.Ensure("panel-a", SceneViewOverlayDock::RightDynamicPanel, {8.0f, 8.0f, 200.0f, 180.0f});
    first.section = SceneViewOverlaySection::Before;
    first.order = 0;
    auto& second = layout.Ensure("panel-b", SceneViewOverlayDock::RightDynamicPanel, {8.0f, 8.0f, 280.0f, 120.0f});
    second.section = SceneViewOverlaySection::Before;
    second.order = 1;

    layout.SetDynamicPanelToolbar(SceneViewOverlayDock::RightDynamicPanel, true);
    EXPECT_TRUE(layout.IsDynamicPanelToolbar(SceneViewOverlayDock::RightDynamicPanel));
    EXPECT_FALSE(layout.IsDynamicPanelMinimized(SceneViewOverlayDock::RightDynamicPanel));
    EXPECT_FLOAT_EQ(layout.ResolveDynamicPanelWidth(SceneViewOverlayDock::RightDynamicPanel, 500.0f), SceneViewOverlayLayout::ToolbarPanelWidth);
    EXPECT_TRUE(first.collapsed);
    EXPECT_TRUE(second.collapsed);
    EXPECT_FALSE(first.folded);

    const auto rects = layout.ResolveRects(Viewport,
                                           {{"panel-a", {200.0f, 180.0f}}, {"panel-b", {280.0f, 120.0f}}});
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects.at("panel-a").width, SceneViewOverlayLayout::ToolbarPanelWidth);
    EXPECT_FLOAT_EQ(rects.at("panel-b").width, SceneViewOverlayLayout::ToolbarPanelWidth);

    layout.SetDynamicPanelToolbar(SceneViewOverlayDock::RightDynamicPanel, false);
    EXPECT_FALSE(layout.IsDynamicPanelToolbar(SceneViewOverlayDock::RightDynamicPanel));
    EXPECT_FALSE(first.collapsed);
    EXPECT_FALSE(second.collapsed);
}

TEST(SceneViewOverlayLayoutTests, BothToolbarSectionsScrollToTheirInnerEndsWithoutOverlapping)
{
    SceneViewOverlayLayout layout;
    constexpr auto dock = SceneViewOverlayDock::TopToolbar;
    constexpr auto before = SceneViewOverlaySection::Before;
    constexpr auto after = SceneViewOverlaySection::After;
    layout.Ensure("a", dock, {}).section = before;
    layout.Ensure("b", dock, {}).section = after;
    const Maths::Rect viewport{100, 40, 416, 320};
    const std::unordered_map<std::string, Maths::Vector2> sizes{{"a", {240, 28}}, {"b", {280, 28}}};
    EXPECT_FLOAT_EQ(layout.ToolbarOverflow(dock, before, viewport, sizes), 32.0f);
    EXPECT_FLOAT_EQ(layout.ToolbarOverflow(dock, after, viewport, sizes), 72.0f);
    layout.SetToolbarScrollOffset(dock, before, 500);
    layout.SetToolbarScrollOffset(dock, after, 500);
    const auto rects = layout.ResolveRects(viewport, sizes);
    EXPECT_FLOAT_EQ(rects.at("a").x + rects.at("a").width, 308.0f);
    EXPECT_FLOAT_EQ(rects.at("b").x, 308.0f);
    EXPECT_FLOAT_EQ(layout.ToolbarOverflow(dock, after, viewport, {{"a", {40, 28}}, {"b", {400, 28}}}), 24.0f);
}

TEST(SceneViewOverlayLayoutTests, ToolbarScrollOffsetShiftsOverflowingSection)
{
    SceneViewOverlayLayout layout;
    auto& first = layout.Ensure("tb-a", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 900.0f, 32.0f});
    first.section = SceneViewOverlaySection::Before;
    first.order = 0;
    auto& second = layout.Ensure("tb-b", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 900.0f, 32.0f});
    second.section = SceneViewOverlaySection::Before;
    second.order = 1;

    const std::unordered_map<std::string, Maths::Vector2> sizes{
        {"tb-a", {900.0f, 32.0f}}, {"tb-b", {900.0f, 32.0f}}};
    EXPECT_GT(layout.ToolbarOverflow(SceneViewOverlayDock::TopToolbar,
                                     SceneViewOverlaySection::Before,
                                     Viewport,
                                     sizes),
              0.0f);
    EXPECT_EQ(layout.GetToolbarScrollOffset(SceneViewOverlayDock::TopToolbar,
                                            SceneViewOverlaySection::Before),
              0.0f);

    const auto baseRects = layout.ResolveRects(Viewport, sizes);
    EXPECT_FLOAT_EQ(baseRects.at("tb-a").x, Viewport.x);

    layout.SetToolbarScrollOffset(SceneViewOverlayDock::TopToolbar,
                                  SceneViewOverlaySection::Before,
                                  120.0f);
    const auto shiftedRects = layout.ResolveRects(Viewport, sizes);
    EXPECT_FLOAT_EQ(shiftedRects.at("tb-a").x, Viewport.x - 120.0f);
    EXPECT_FLOAT_EQ(shiftedRects.at("tb-b").x, baseRects.at("tb-b").x - 120.0f);
}

TEST(SceneViewOverlayLayoutTests, DynamicPanelStateMachineSwitchesBetweenPanelMinimizedToolbar)
{
    SceneViewOverlayLayout layout;
    auto& first = layout.Ensure("panel-a", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 200.0f, 180.0f});
    first.section = SceneViewOverlaySection::Before;
    first.order = 0;

    EXPECT_EQ(layout.GetDynamicPanelState(SceneViewOverlayDock::LeftDynamicPanel),
              SceneViewOverlayLayout::DynamicPanelState::Panel);
    EXPECT_FALSE(first.folded);
    EXPECT_FALSE(first.collapsed);

    layout.SetDynamicPanelState(SceneViewOverlayDock::LeftDynamicPanel,
                                SceneViewOverlayLayout::DynamicPanelState::Minimized);
    EXPECT_EQ(layout.GetDynamicPanelState(SceneViewOverlayDock::LeftDynamicPanel),
              SceneViewOverlayLayout::DynamicPanelState::Minimized);
    EXPECT_TRUE(first.folded);
    EXPECT_FALSE(first.collapsed);

    layout.SetDynamicPanelState(SceneViewOverlayDock::LeftDynamicPanel,
                                SceneViewOverlayLayout::DynamicPanelState::Toolbar);
    EXPECT_EQ(layout.GetDynamicPanelState(SceneViewOverlayDock::LeftDynamicPanel),
              SceneViewOverlayLayout::DynamicPanelState::Toolbar);
    EXPECT_TRUE(first.collapsed);
    EXPECT_FALSE(first.folded);
    EXPECT_FLOAT_EQ(layout.ResolveDynamicPanelWidth(SceneViewOverlayDock::LeftDynamicPanel, 500.0f), SceneViewOverlayLayout::ToolbarPanelWidth);

    const auto rects = layout.ResolveRects(Viewport, {{"panel-a", {200.0f, 180.0f}}});
    ASSERT_EQ(rects.size(), 1u);
    EXPECT_FLOAT_EQ(rects.at("panel-a").width, SceneViewOverlayLayout::ToolbarPanelWidth);
    EXPECT_FLOAT_EQ(rects.at("panel-a").height, 180.0f);

    layout.SetDynamicPanelState(SceneViewOverlayDock::LeftDynamicPanel,
                                SceneViewOverlayLayout::DynamicPanelState::Panel);
    EXPECT_EQ(layout.GetDynamicPanelState(SceneViewOverlayDock::LeftDynamicPanel),
              SceneViewOverlayLayout::DynamicPanelState::Panel);
    EXPECT_FALSE(first.collapsed);
    EXPECT_FALSE(first.folded);
}

TEST(SceneViewOverlayLayoutTests, DynamicPanelToolbarChunksRespectMinimumHeight)
{
    SceneViewOverlayLayout layout;
    auto& small = layout.Ensure("small", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 42.0f, 32.0f});
    small.section = SceneViewOverlaySection::Before;
    small.order = 0;
    layout.SetDynamicPanelState(SceneViewOverlayDock::LeftDynamicPanel,
                                SceneViewOverlayLayout::DynamicPanelState::Toolbar);

    const auto rects = layout.ResolveRects(Viewport, {{"small", {42.0f, 32.0f}}});
    ASSERT_EQ(rects.size(), 1u);
    EXPECT_FLOAT_EQ(rects.at("small").height, 44.0f);
}

TEST(SceneViewOverlayLayoutTests, DynamicPanelChunkHeightDragRedistributesAndPersists)
{
    const auto path = std::filesystem::temp_directory_path() / "nullus-dynamic-panel-chunks.layout";
    SceneViewOverlayLayout layout;
    auto& first = layout.Ensure("chunk-a", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 200.0f, 180.0f});
    first.section = SceneViewOverlaySection::Before;
    first.order = 0;
    auto& second = layout.Ensure("chunk-b", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 200.0f, 180.0f});
    second.section = SceneViewOverlaySection::Before;
    second.order = 1;

    const std::unordered_map<std::string, Maths::Vector2> sizes{
        {"chunk-a", {200.0f, 200.0f}}, {"chunk-b", {200.0f, 200.0f}}};

    layout.ResizeDynamicPanelChunk("chunk-a", 50.0f, sizes);
    EXPECT_FLOAT_EQ(layout.ResolveSize("chunk-a", {200.0f, 200.0f}).y, 250.0f);
    EXPECT_FLOAT_EQ(layout.ResolveSize("chunk-b", {200.0f, 200.0f}).y, 150.0f);

    // The last chunk takes the remaining column height, so its edge does not drag.
    layout.ResizeDynamicPanelChunk("chunk-b", 80.0f, sizes);
    EXPECT_FLOAT_EQ(layout.ResolveSize("chunk-a", {200.0f, 200.0f}).y, 250.0f);
    EXPECT_FLOAT_EQ(layout.ResolveSize("chunk-b", {200.0f, 200.0f}).y, 150.0f);

    // Growing beyond the space the chunk below can give up stops at its 44px minimum.
    layout.ResizeDynamicPanelChunk("chunk-a", 1000.0f, sizes);
    EXPECT_FLOAT_EQ(layout.ResolveSize("chunk-b", {200.0f, 200.0f}).y, 44.0f);

    ASSERT_TRUE(layout.Save(path));
    SceneViewOverlayLayout loaded;
    ASSERT_TRUE(loaded.Load(path));
    EXPECT_FLOAT_EQ(loaded.GetChunkHeight("chunk-a"), layout.GetChunkHeight("chunk-a"));
    EXPECT_FLOAT_EQ(loaded.ResolveSize("chunk-b", {200.0f, 200.0f}).y, 44.0f);
    std::filesystem::remove(path);

    layout.SetChunkHeight("chunk-a", 10.0f);
    EXPECT_FLOAT_EQ(layout.GetChunkHeight("chunk-a"), 44.0f);
}

TEST(SceneViewOverlayLayoutTests, DynamicPanelChunkDragUnfoldsAFoldedChunk)
{
    SceneViewOverlayLayout layout;
    auto& first = layout.Ensure("chunk-a", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 200.0f, 180.0f});
    first.section = SceneViewOverlaySection::Before;
    first.order = 0;
    auto& second = layout.Ensure("chunk-b", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 200.0f, 180.0f});
    second.section = SceneViewOverlaySection::Before;
    second.order = 1;
    layout.SetFolded("chunk-a", true);

    layout.ResizeDynamicPanelChunk("chunk-a", 6.0f, {});
    EXPECT_FALSE(layout.IsFolded("chunk-a"));
    EXPECT_FLOAT_EQ(layout.GetChunkHeight("chunk-a"), 44.0f);
}

TEST(SceneViewOverlayLayoutTests, DynamicPanelScrollingShiftsChunksAndClampsToOverflow)
{
    SceneViewOverlayLayout layout;
    auto& first = layout.Ensure("chunk-a", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 200.0f, 600.0f});
    first.section = SceneViewOverlaySection::Before;
    first.order = 0;
    auto& second = layout.Ensure("chunk-b", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 200.0f, 600.0f});
    second.section = SceneViewOverlaySection::After;
    second.order = 0;

    const std::unordered_map<std::string, Maths::Vector2> sizes{
        {"chunk-a", {200.0f, 600.0f}}, {"chunk-b", {200.0f, 600.0f}}};
    const auto rects = layout.ResolveRects(Viewport, sizes);
    // The panel is one top-down chunk list: the legacy After section follows the Before chunk
    // instead of being anchored to the viewport bottom.
    const auto inner = layout.ResolveDockBounds(Viewport, sizes).insideToolbars;
    const float contentTop = inner.y + 24.0f;
    EXPECT_FLOAT_EQ(rects.at("chunk-a").y, contentTop);
    EXPECT_FLOAT_EQ(rects.at("chunk-b").y, contentTop + 600.0f);

    const float available = inner.y + inner.height - contentTop;
    const float overflow = layout.DynamicPanelOverflow(SceneViewOverlayDock::LeftDynamicPanel,
                                                       Viewport,
                                                       sizes);
    EXPECT_FLOAT_EQ(overflow, 1200.0f - available);
    EXPECT_FLOAT_EQ(layout.ClampDynamicPanelScrollOffset(SceneViewOverlayDock::LeftDynamicPanel,
                                                         9999.0f,
                                                         Viewport,
                                                         sizes),
                    overflow);

    layout.SetDynamicPanelScrollOffset(SceneViewOverlayDock::LeftDynamicPanel, overflow);
    const auto scrolled = layout.ResolveRects(Viewport, sizes);
    EXPECT_FLOAT_EQ(scrolled.at("chunk-a").y, contentTop - overflow);
    EXPECT_FLOAT_EQ(scrolled.at("chunk-b").y, contentTop + 600.0f - overflow);
}

TEST(SceneViewOverlayLayoutTests, FloatingOverlaysShareOneContainerButKeepTheirOwnRects)
{
    SceneViewOverlayLayout layout;
    layout.Ensure("float-a", SceneViewOverlayDock::Floating, {600.0f, 200.0f, 200.0f, 120.0f});
    layout.Ensure("float-b", SceneViewOverlayDock::Floating, {900.0f, 500.0f, 200.0f, 120.0f});

    const auto rects = layout.ResolveRects(Viewport, {{"float-a", {200.0f, 120.0f}}, {"float-b", {200.0f, 120.0f}}});
    // FloatingOverlayContainer is one stretch-to-parent section: floating overlays
    // share it but keep their own rects, so they are not stacked or grouped.
    EXPECT_FLOAT_EQ(rects.at("float-a").x, 600.0f);
    EXPECT_FLOAT_EQ(rects.at("float-a").y, 200.0f);
    EXPECT_FLOAT_EQ(rects.at("float-b").x, 900.0f);
    EXPECT_FLOAT_EQ(rects.at("float-b").y, 500.0f);

    layout.BringToFront("float-a");
    const auto* first = layout.Find("float-a");
    const auto* second = layout.Find("float-b");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_GT(first->zOrder, second->zOrder);
}

TEST(SceneViewOverlayLayoutTests, FloatingFramesTrackEachViewportCornerWithoutLosingTheOffsetWhenClamped)
{
    constexpr Maths::Rect start{100, 50, 800, 600};
    constexpr Maths::Rect larger{20, 10, 1000, 700};
    const Maths::Vector2 size{150, 100};
    for (bool right : {false, true})
    {
        for (bool bottom : {false, true})
        {
            SceneViewOverlayLayout layout;
            layout.Ensure("tools", SceneViewOverlayDock::Floating, {});
            layout.SetFloatingRect("tools", {right ? 720.0f : 130.0f, bottom ? 530.0f : 70.0f, 150, 100}, start);
            const auto small = layout.ResolveRect("tools", {15, 20, 100, 80}, size);
            EXPECT_GE(small.x + small.width, 15 + 80);
            EXPECT_LE(small.x, 115 - 80);
            EXPECT_GE(small.y, 20);
            EXPECT_LE(small.y, 100 - 20);
            const auto rect = layout.ResolveRect("tools", larger, size);
            EXPECT_FLOAT_EQ(rect.x, right ? 840.0f : 50.0f);
            EXPECT_FLOAT_EQ(rect.y, bottom ? 590.0f : 30.0f);
            const auto batch = layout.ResolveRects(larger, {{"tools", size}}).at("tools");
            EXPECT_FLOAT_EQ(batch.x, rect.x);
            EXPECT_FLOAT_EQ(batch.y, rect.y);
        }
    }
}

TEST(SceneViewOverlayLayoutTests, FloatingDragReanchorsAndCancelRestoresCornerAcrossSaveAndPreset)
{
    constexpr Maths::Rect viewport{100, 50, 800, 600};
    const Maths::Vector2 size{150, 100};
    SceneViewOverlayLayout layout;
    layout.Ensure("tools", SceneViewOverlayDock::Floating, {120, 70, 150, 100});
    ASSERT_TRUE(layout.BeginDrag("tools", {130, 80}, viewport, size));
    ASSERT_TRUE(layout.EndDrag({730, 540}, viewport, size));
    ASSERT_TRUE(layout.BeginDrag("tools", {730, 540}, viewport, size));
    ASSERT_TRUE(layout.UpdateDrag({250, 160}, viewport, size));
    EXPECT_FLOAT_EQ(layout.ResolveRect("tools", viewport, size).x, 240.0f);
    layout.CancelDrag();
    const auto path = std::filesystem::temp_directory_path() / "nullus-overlay-corners.layout";
    ASSERT_TRUE(layout.Save(path));
    SceneViewOverlayLayout loaded;
    ASSERT_TRUE(loaded.Load(path));
    layout.SetFloatingRect("tools", {120, 70, 150, 100}, viewport);
    layout.ApplyPreset(loaded);
    const auto restored = layout.ResolveRect("tools", {100, 50, 1000, 800}, size);
    EXPECT_FLOAT_EQ(restored.x, 920.0f);
    EXPECT_FLOAT_EQ(restored.y, 730.0f);
    {
        std::ofstream legacy(path);
        legacy << "version|5\ntools|floating|1|0|0|205|120|150|100|1|before|0|0|0|24|22|4096|4096|0|panel|0||-1\n";
    }
    ASSERT_TRUE(loaded.Load(path));
    EXPECT_FALSE(loaded.Find("tools")->floatingAnchor);
    const auto legacy = loaded.ResolveRect("tools", {100, 50, 1000, 800}, size);
    EXPECT_FLOAT_EQ(legacy.x, 205.0f);
    EXPECT_FLOAT_EQ(legacy.y, 120.0f);
    std::filesystem::remove(path);
}

TEST(SceneViewOverlayLayoutTests, Version4LayoutLoadsWithAutoChunkHeight)
{
    const auto path = std::filesystem::temp_directory_path() / "nullus-v4-overlay.layout";
    {
        std::ofstream file(path, std::ios::trunc);
        ASSERT_TRUE(static_cast<bool>(file));
        file << "version|4\n";
        file << "overlays|1\n";
        file << "chunk|left-dynamic-panel|1|0|0|8|8|200|180|1|before|0|0|0|22|22|4096|4096|0|panel|0|\n";
    }
    SceneViewOverlayLayout layout;
    ASSERT_TRUE(layout.Load(path));
    const auto* state = layout.Find("chunk");
    ASSERT_NE(state, nullptr);
    // A pre-v5 file has no chunk-height field, so the preferred height still decides.
    EXPECT_FLOAT_EQ(state->chunkHeight, -1.0f);
    EXPECT_FLOAT_EQ(layout.GetChunkHeight("chunk"), -1.0f);
    std::filesystem::remove(path);
}

TEST(SceneViewOverlayDragTests, DynamicPanelOnlyOffersASpacerInToolbarMode)
{
    using Dock = SceneViewOverlayDock;
    using Section = SceneViewOverlaySection;
    const std::array items{OverlayDropCandidate{"tools", Dock::LeftDynamicPanel, Section::Before, 0, {520, 90, 180, 160}}};
    const auto panel = ResolveOverlayDropTarget({600, 420}, Viewport, items, "drag");
    EXPECT_FALSE(panel.valid);
    const auto toolbar = ResolveOverlayDropTarget({600, 420}, Viewport, items, "drag", {}, true);
    ASSERT_TRUE(toolbar.valid);
    EXPECT_EQ(toolbar.kind, OverlayDropZoneKind::Spacer);
    EXPECT_EQ(toolbar.index, 1);
    const auto inside = ResolveOverlayDropTarget({600, 220}, Viewport, items, "drag", {250, 100});
    EXPECT_EQ(inside.kind, OverlayDropZoneKind::Overlay);
    EXPECT_EQ(inside.index, 1);
    EXPECT_FLOAT_EQ(inside.indicator.width, 250);
    EXPECT_FLOAT_EQ(inside.indicator.y, 249);
}
TEST(SceneViewOverlayLayoutTests, DisplaceFlagRoundTrips)
{
    const auto path = std::filesystem::temp_directory_path() / "nullus-overlay-displace.layout";
    SceneViewOverlayLayout saved;
    saved.SetDynamicPanelsDisplace(true);
    ASSERT_TRUE(saved.Save(path));
    SceneViewOverlayLayout loaded;
    ASSERT_TRUE(loaded.Load(path));
    EXPECT_TRUE(loaded.DynamicPanelsDisplace());
    std::filesystem::remove(path);
}

TEST(SceneViewOverlayLayoutTests, FirstToolChoosesTheInnerStripWithoutChangingItsFloatingPreference)
{
    using Dock = SceneViewOverlayDock;
    using Mode = SceneViewOverlayLayoutMode;
    using Section = SceneViewOverlaySection;
    using State = SceneViewOverlayLayout::DynamicPanelState;
    for (const auto side : {Dock::LeftDynamicPanel, Dock::RightDynamicPanel})
    {
        SceneViewOverlayLayout layout;
        auto& tools = layout.Ensure("tools", Dock::LeftColumn, {});
        layout.Configure("tools", Mode::Panel, false, 21, {24, 22}, {4096, 4096}, Section::Before, 0, true, true, true);
        ASSERT_TRUE(layout.BeginDrag("tools", {540, 64}, Viewport, {308, 43}));
        layout.SetDragTarget(side);
        EXPECT_EQ(layout.ActiveLayout(tools), Mode::VerticalToolbar);
        EXPECT_EQ(layout.GetDynamicPanelState(side), State::Panel);
        layout.CancelDrag();
        EXPECT_EQ(layout.ActiveLayout(tools), Mode::Panel);
        EXPECT_EQ(layout.GetDynamicPanelState(side), State::Panel);

        layout.SetDock("tools", side, Section::Before, 0);
        EXPECT_EQ(layout.GetDynamicPanelState(side), State::Toolbar);
        EXPECT_EQ(layout.ActiveLayout(tools), Mode::VerticalToolbar);
        EXPECT_FALSE(layout.IsCollapsed("tools"));
        EXPECT_FLOAT_EQ(layout.ResolveSize("tools", {31, 139}).x, SceneViewOverlayLayout::ToolbarPanelWidth);
        layout.SetDynamicPanelState(side, State::Panel);
        EXPECT_EQ(layout.ActiveLayout(tools), Mode::Panel);
        layout.SetDock("tools", Dock::Floating, Section::Before, 0);
        EXPECT_EQ(layout.ActiveLayout(tools), Mode::Panel);
    }
}

TEST(SceneViewOverlayLayoutTests, JoiningAnOccupiedSidePreservesItsPanelModeAndWidth)
{
    using Dock = SceneViewOverlayDock;
    using Mode = SceneViewOverlayLayoutMode;
    using Section = SceneViewOverlaySection;
    SceneViewOverlayLayout layout;
    layout.Ensure("camera", Dock::LeftDynamicPanel, {});
    layout.Configure("camera", Mode::Panel, false, 21, {250, 180}, {4000, 4000});
    layout.SetDynamicPanelWidth(Dock::LeftDynamicPanel, 320);
    auto& tools = layout.Ensure("tools", Dock::LeftColumn, {});
    layout.Configure("tools", Mode::Panel, false, 21, {24, 22}, {4096, 4096}, Section::Before, 0, true, true, true);
    layout.SetDock("tools", Dock::LeftDynamicPanel, Section::Before, 1);
    EXPECT_FALSE(layout.IsDynamicPanelToolbar(Dock::LeftDynamicPanel));
    EXPECT_FALSE(layout.IsCollapsed("camera"));
    EXPECT_EQ(layout.ActiveLayout(tools), Mode::Panel);
    EXPECT_FLOAT_EQ(layout.ResolveDynamicPanelWidth(Dock::LeftDynamicPanel, 0), 320);
}

TEST(SceneViewOverlayLayoutTests, VerticalToolPanelDefaultsDoNotReplaceAnExistingPlacement)
{
    using Dock = SceneViewOverlayDock;
    using Mode = SceneViewOverlayLayoutMode;
    using Section = SceneViewOverlaySection;
    const auto registerTools = [](SceneViewOverlayLayout& layout)
    {
        layout.Ensure("tools", Dock::LeftDynamicPanel, {8, 8, 66, 196});
        layout.Configure("tools", Mode::VerticalToolbar, false, 0, {24, 22}, {4096, 4096}, Section::Before, 0, true, true, true);
    };
    SceneViewOverlayLayout fresh;
    registerTools(fresh);
    EXPECT_TRUE(fresh.IsDynamicPanelToolbar(Dock::LeftDynamicPanel));
    EXPECT_FALSE(fresh.IsCollapsed("tools"));
    fresh.Ensure("menu", Dock::LeftColumn, {}).section = Section::After;
    const auto rects = fresh.ResolveRects(Viewport, {{"menu", {284, 32}}, {"tools", {66, 196}}});
    const auto& tools = rects.at("tools");
    EXPECT_GT(rects.at("menu").x, tools.x + tools.width);
    EXPECT_FLOAT_EQ(tools.width, SceneViewOverlayLayout::ToolbarPanelWidth);

    const auto path = std::filesystem::temp_directory_path() / "nullus-tools-placement.layout";
    fresh.SetDynamicPanelState(Dock::LeftDynamicPanel, SceneViewOverlayLayout::DynamicPanelState::Panel);
    fresh.SetDock("tools", Dock::LeftColumn, Section::Before, 0);
    ASSERT_TRUE(fresh.Save(path));
    SceneViewOverlayLayout restored;
    ASSERT_TRUE(restored.Load(path));
    std::filesystem::remove(path);
    registerTools(restored);
    EXPECT_EQ(restored.Find("tools")->dock, Dock::LeftColumn);
    EXPECT_FALSE(restored.IsDynamicPanelToolbar(Dock::LeftDynamicPanel));
    fresh.ApplyPreset(restored);
    EXPECT_EQ(fresh.Find("tools")->dock, Dock::LeftColumn);
}

TEST(SceneViewOverlayLayoutTests, OverlaysEnabledRoundTripsAndLegacyFilesStillLoad)
{
    const auto path = std::filesystem::temp_directory_path() / "nullus-overlay-enabled.layout";
    SceneViewOverlayLayout saved;
    saved.Ensure("panel", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 250.0f, 180.0f});
    saved.SetOverlaysEnabled(false);
    ASSERT_TRUE(saved.Save(path));

    SceneViewOverlayLayout loaded;
    ASSERT_TRUE(loaded.Load(path));
    EXPECT_FALSE(loaded.OverlaysEnabled());

    // A layout written before the switch existed has no "overlays" line.
    std::string text = [](const std::filesystem::path& source)
    {
        std::ifstream input(source);
        std::ostringstream output;
        std::string line;
        while (std::getline(input, line))
            if (line.rfind("overlays|", 0) != 0)
                output << line << '\n';
        return output.str();
    }(path);
    {
        std::ofstream legacy(path, std::ios::trunc);
        legacy << text;
    }
    SceneViewOverlayLayout legacyLayout;
    ASSERT_TRUE(legacyLayout.Load(path));
    EXPECT_TRUE(legacyLayout.OverlaysEnabled());
    std::filesystem::remove(path);
}

TEST(SceneViewOverlayLayoutTests, PresetsRestoreBothDynamicContainersAndDetectChunkEdits)
{
    using Dock = SceneViewOverlayDock;
    using State = SceneViewOverlayLayout::DynamicPanelState;
    SceneViewOverlayLayout preset;
    preset.Ensure("tools", Dock::RightDynamicPanel, {});
    preset.SetDynamicPanelState(Dock::LeftDynamicPanel, State::Toolbar);
    preset.SetDynamicPanelWidth(Dock::RightDynamicPanel, 240.0f);
    preset.SetOverlaysEnabled(false);
    preset.SetDynamicPanelsDisplace(true);
    SceneViewOverlayLayout live;
    live.ApplyPreset(preset);
    EXPECT_TRUE(live.MatchesPreset(preset));
    EXPECT_EQ(live.GetDynamicPanelState(Dock::LeftDynamicPanel), State::Toolbar);
    EXPECT_FLOAT_EQ(live.ResolveDynamicPanelWidth(Dock::RightDynamicPanel, 80), 240);
    EXPECT_FALSE(live.OverlaysEnabled());
    EXPECT_TRUE(live.DynamicPanelsDisplace());
    live.SetChunkHeight("tools", 90);
    EXPECT_FALSE(live.MatchesPreset(preset));
    live.ApplyPreset(preset);
    live.SetDynamicPanelWidth(Dock::RightDynamicPanel, 270);
    EXPECT_FALSE(live.MatchesPreset(preset));
}

TEST(SceneViewOverlayLayoutTests, ToolbarDirectionFollowsTheContainerAndRestoresTheSavedPreference)
{
    using Dock = SceneViewOverlayDock;
    using Mode = SceneViewOverlayLayoutMode;
    SceneViewOverlayLayout layout;
    auto& state = layout.Ensure("tools", Dock::Floating, {});
    const auto configure = [&]
    {
        layout.Configure("tools", Mode::HorizontalToolbar, false, 0, {22, 22}, {1024, 1024}, SceneViewOverlaySection::Before, 0, true, true, true);
    };
    configure();
    layout.ToggleCollapsed("tools");
    layout.SetLayout("tools", Mode::VerticalToolbar);
    EXPECT_FALSE(layout.IsCollapsed("tools"));
    state.dock = Dock::TopToolbar;
    EXPECT_EQ(layout.ActiveLayout(state), Mode::HorizontalToolbar);
    state.dock = Dock::RightDynamicPanel;
    EXPECT_EQ(layout.ActiveLayout(state), Mode::Panel);
    layout.SetDynamicPanelToolbar(state.dock, true);
    EXPECT_EQ(layout.ActiveLayout(state), Mode::VerticalToolbar);
    EXPECT_FALSE(layout.IsCollapsed("tools"));
    layout.SetDynamicPanelToolbar(state.dock, false);
    state.dock = Dock::Floating;
    const auto path = std::filesystem::temp_directory_path() / "nullus-overlay-layout-choice.layout";
    ASSERT_TRUE(layout.Save(path));
    state.layout = Mode::Panel;
    ASSERT_TRUE(layout.Load(path));
    configure();
    EXPECT_EQ(layout.ActiveLayout(state), Mode::VerticalToolbar);
    std::filesystem::remove(path);
}

TEST(SceneViewOverlayLayoutTests, UnsupportedToolbarShowsLauncherWithoutChangingPanelPreference)
{
    using Dock = SceneViewOverlayDock;
    using Mode = SceneViewOverlayLayoutMode;
    SceneViewOverlayLayout layout;
    auto& state = layout.Ensure("camera", Dock::LeftToolbar, {});
    layout.Configure("camera", Mode::Panel, false, 22, {160, 90}, {800, 600});
    EXPECT_TRUE(layout.IsCollapsed("camera"));
    EXPECT_FALSE(state.collapsed);
    EXPECT_FLOAT_EQ(layout.ResolveSize("camera", {320, 180}).x, 22);
    ASSERT_TRUE(layout.BeginDrag("camera", {12, 12}, {0, 0, 900, 650}, {320, 180}, Maths::Rect{8, 8, 22, 22}));
    ASSERT_TRUE(layout.EndDrag({300, 200}, {0, 0, 900, 650}, {320, 180}, false));
    EXPECT_FALSE(layout.IsCollapsed("camera"));
    EXPECT_FLOAT_EQ(layout.ResolveSize("camera", {320, 180}).x, 320);
    layout.SetLayout("camera", Mode::HorizontalToolbar);
    EXPECT_EQ(state.layout, Mode::Panel);
}

TEST(SceneViewOverlayLayoutTests, ApplyingPresetKeepsToolbarAutoSize)
{
    SceneViewOverlayLayout live;
    live.Ensure("toolbar", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 320.0f, 32.0f});
    live.Configure("toolbar", SceneViewOverlayLayoutMode::HorizontalToolbar, false, 0.0f, {24.0f, 22.0f}, {4096.0f, 4096.0f}, SceneViewOverlaySection::Before, 0, true, true);
    live.SetSize("toolbar", {640.0f, 40.0f});

    SceneViewOverlayLayout preset;
    preset.Ensure("toolbar", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 320.0f, 32.0f});
    preset.Configure("toolbar", SceneViewOverlayLayoutMode::HorizontalToolbar, false, 0.0f, {24.0f, 22.0f}, {4096.0f, 4096.0f}, SceneViewOverlaySection::Before, 0, true, false);
    preset.SetSize("toolbar", {500.0f, 32.0f});

    live.ApplyPreset(preset);
    const auto resolved = live.ResolveSize("toolbar", {640.0f, 122.0f});
    EXPECT_FLOAT_EQ(resolved.x, 640.0f);
    EXPECT_FLOAT_EQ(resolved.y, 122.0f);
}

TEST(SceneViewOverlayLayoutTests, AutoSizeOverlaysFollowPreferredSizeAfterResizeAndDrag)
{
    SceneViewOverlayLayout layout;
    layout.Ensure("toolbar", SceneViewOverlayDock::TopToolbar, {8.0f, 8.0f, 320.0f, 32.0f});
    layout.Configure("toolbar", SceneViewOverlayLayoutMode::HorizontalToolbar, false, 0.0f, {24.0f, 22.0f}, {4096.0f, 4096.0f}, SceneViewOverlaySection::Before, 0, true, true);

    // A dragged toolbar must not pin the size it had while the Options popup was closed.
    layout.SetSize("toolbar", {640.0f, 40.0f});
    const auto expanded = layout.ResolveSize("toolbar", {640.0f, 122.0f});
    EXPECT_FLOAT_EQ(expanded.x, 640.0f);
    EXPECT_FLOAT_EQ(expanded.y, 122.0f);

    ASSERT_TRUE(layout.BeginDrag("toolbar", {20.0f, 20.0f}, Viewport, {640.0f, 122.0f}));
    ASSERT_TRUE(layout.EndDrag({Viewport.x + 500.0f, Viewport.y + 20.0f}, Viewport, {640.0f, 122.0f}));
    const auto docked = layout.ResolveSize("toolbar", {640.0f, 32.0f});
    EXPECT_FLOAT_EQ(docked.y, 32.0f);
}

TEST(SceneViewOverlayLayoutTests, CollapsedOverlayUsesTheLauncherSize)
{
    SceneViewOverlayLayout layout;
    layout.Ensure("panel", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 250.0f, 180.0f});
    layout.ToggleCollapsed("panel");
    const auto rect = layout.ResolveRect("panel", Viewport, {250.0f, 180.0f});
    EXPECT_FLOAT_EQ(rect.width, 22.0f);
    EXPECT_FLOAT_EQ(rect.height, 22.0f);
}

TEST(SceneViewOverlayLayoutTests, FoldedOverlayKeepsItsWidthAndTheHeaderHeight)
{
    SceneViewOverlayLayout layout;
    auto& state = layout.Ensure("panel", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 250.0f, 180.0f});
    state.minSize = {24.0f, 18.0f};
    state.foldHeight = 20.0f;
    layout.ToggleFolded("panel");
    const auto rect = layout.ResolveRect("panel", Viewport, {250.0f, 180.0f});
    EXPECT_FALSE(layout.IsCollapsed("panel"));
    EXPECT_TRUE(layout.IsFolded("panel"));
    EXPECT_FLOAT_EQ(rect.width, 250.0f);
    EXPECT_FLOAT_EQ(rect.height, 20.0f);
}

TEST(SceneViewOverlayLayoutTests, DockingAtIndexShiftsTheSectionOrder)
{
    SceneViewOverlayLayout layout;
    auto& first = layout.Ensure("first", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 85.0f, 109.0f});
    first.section = SceneViewOverlaySection::Before;
    first.order = 0;
    auto& second = layout.Ensure("second", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 85.0f, 109.0f});
    second.section = SceneViewOverlaySection::Before;
    second.order = 1;
    auto& third = layout.Ensure("third", SceneViewOverlayDock::RightColumn, {8.0f, 8.0f, 85.0f, 109.0f});
    third.section = SceneViewOverlaySection::Before;
    third.order = 2;

    layout.SetDock("first", SceneViewOverlayDock::RightColumn, SceneViewOverlaySection::Before, 1);
    EXPECT_EQ(layout.Find("first")->order, 1);
    EXPECT_EQ(layout.Find("second")->order, 0);
    EXPECT_EQ(layout.Find("third")->order, 2);
}

TEST(SceneViewOverlayLayoutTests, SavedLayoutKeepsFoldedStateAndLayoutMode)
{
    const auto dir = std::filesystem::current_path() / "tmp" / "overlay-layout-test";
    std::filesystem::create_directories(dir);
    const auto path = dir / "v3.layout";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    {
        SceneViewOverlayLayout layout;
        auto& state = layout.Ensure("panel", SceneViewOverlayDock::LeftColumn, {8.0f, 8.0f, 250.0f, 180.0f});
        state.folded = true;
        state.foldHeight = 22.0f;
        state.layout = SceneViewOverlayLayoutMode::VerticalToolbar;
        ASSERT_TRUE(layout.Save(path));
    }
    SceneViewOverlayLayout restored;
    ASSERT_TRUE(restored.Load(path));
    const auto* state = restored.Find("panel");
    ASSERT_NE(state, nullptr);
    EXPECT_TRUE(state->folded);
    EXPECT_EQ(state->layout, SceneViewOverlayLayoutMode::VerticalToolbar);
    EXPECT_FLOAT_EQ(state->foldHeight, 22.0f);
    std::filesystem::remove(path, ignored);
}

TEST(SceneViewOverlayLayoutTests, SavedLayoutKeepsZoneSectionAndSize)
{
    const auto dir = std::filesystem::current_path() / "tmp" / "overlay-layout-test";
    std::filesystem::create_directories(dir);
    const auto path = dir / "v2.layout";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    {
        SceneViewOverlayLayout layout;
        auto& state = layout.Ensure("panel", SceneViewOverlayDock::LeftDynamicPanel, {8.0f, 8.0f, 250.0f, 180.0f});
        state.section = SceneViewOverlaySection::After;
        state.sizeOverridden = true;
        state.size = {320.0f, 240.0f};
        ASSERT_TRUE(layout.Save(path));
    }
    SceneViewOverlayLayout restored;
    ASSERT_TRUE(restored.Load(path));
    const auto* state = restored.Find("panel");
    ASSERT_NE(state, nullptr);
    EXPECT_EQ(state->dock, SceneViewOverlayDock::LeftDynamicPanel);
    EXPECT_EQ(state->section, SceneViewOverlaySection::After);
    EXPECT_TRUE(state->sizeOverridden);
    EXPECT_FLOAT_EQ(state->size.x, 320.0f);
    EXPECT_FLOAT_EQ(state->size.y, 240.0f);
    std::filesystem::remove(path, ignored);
}

TEST(SceneViewOverlayResizeTests, CornerAndSideHandlesMatchReferenceSizes)
{
    const Maths::Rect rect{10.0f, 10.0f, 200.0f, 150.0f};
    EXPECT_EQ(HitTestOverlayResizeHandle(rect, {10.0f + 2.0f, 10.0f + 2.0f}),
        static_cast<OverlayResizeEdge>(static_cast<uint8_t>(OverlayResizeEdge::Top) | static_cast<uint8_t>(OverlayResizeEdge::Left)));
    EXPECT_EQ(HitTestOverlayResizeHandle(rect, {10.0f + 100.0f, 10.0f + 2.0f}), OverlayResizeEdge::Top);
    EXPECT_EQ(HitTestOverlayResizeHandle(rect, {10.0f + 100.0f, 10.0f + 75.0f}), OverlayResizeEdge::None);
    EXPECT_EQ(HitTestOverlayResizeHandle({10.0f, 10.0f, 6.0f, 6.0f}, {11.0f, 11.0f}), OverlayResizeEdge::None);
}

TEST(SceneViewOverlayResizeTests, DraggingLeftAndTopMovesTheOrigin)
{
    const Maths::Rect rect{100.0f, 100.0f, 200.0f, 120.0f};
    const Maths::Rect viewport{0.0f, 0.0f, 800.0f, 600.0f};
    const auto leftTop = static_cast<OverlayResizeEdge>(static_cast<uint8_t>(OverlayResizeEdge::Left) | static_cast<uint8_t>(OverlayResizeEdge::Top));
    const auto resized = ResizeOverlayRect(rect, leftTop, {-20.0f, -30.0f}, {50.0f, 50.0f}, {4000.0f, 4000.0f}, viewport);
    EXPECT_FLOAT_EQ(resized.x, 80.0f);
    EXPECT_FLOAT_EQ(resized.y, 70.0f);
    EXPECT_FLOAT_EQ(resized.width, 220.0f);
    EXPECT_FLOAT_EQ(resized.height, 150.0f);
    EXPECT_FLOAT_EQ(resized.x + resized.width, rect.x + rect.width);
    EXPECT_FLOAT_EQ(resized.y + resized.height, rect.y + rect.height);
}

TEST(SceneViewOverlayResizeTests, SizeIsClampedToMinAndMax)
{
    const Maths::Rect rect{100.0f, 100.0f, 200.0f, 120.0f};
    const Maths::Rect viewport{0.0f, 0.0f, 800.0f, 600.0f};
    const auto shrunk = ResizeOverlayRect(rect, OverlayResizeEdge::Right, {-500.0f, 0.0f}, {60.0f, 50.0f}, {4000.0f, 4000.0f}, viewport);
    EXPECT_FLOAT_EQ(shrunk.width, 60.0f);
    const auto grown = ResizeOverlayRect(rect, OverlayResizeEdge::Right, {5000.0f, 0.0f}, {60.0f, 50.0f}, {640.0f, 400.0f}, viewport);
    EXPECT_FLOAT_EQ(grown.width, 640.0f);
}

TEST(SceneViewOverlayResizeTests, ResizingStaysInsideTheViewport)
{
    const Maths::Rect viewport{0.0f, 0.0f, 800.0f, 600.0f};
    const Maths::Rect rect{600.0f, 400.0f, 150.0f, 120.0f};
    const auto resized = ResizeOverlayRect(rect, OverlayResizeEdge::Right, {200.0f, 0.0f}, {40.0f, 40.0f}, {4000.0f, 4000.0f}, viewport);
    EXPECT_LE(resized.x + resized.width, 800.0f);
    const auto outside = ResizeOverlayRect({-30.0f, -20.0f, 100.0f, 80.0f}, OverlayResizeEdge::Left, {30.0f, 20.0f}, {40.0f, 40.0f}, {4000.0f, 4000.0f}, viewport);
    EXPECT_GE(outside.x, 0.0f);
    EXPECT_GE(outside.y, 0.0f);
}

TEST(SceneViewOverlayDragTests, FloatingWhenThePointerIsAwayFromAnyEdge)
{
    const auto target = ResolveOverlayDropTarget({Viewport.x + Viewport.width * 0.5f,
        Viewport.y + Viewport.height * 0.5f}, Viewport, {}, "orientation");
    EXPECT_FALSE(target.valid);
}

TEST(SceneViewOverlayDragTests, EmptyEdgesDoNotConsumeTheCentreOfASmallWindow)
{
    constexpr Maths::Rect small{120, 60, 800, 500};
    EXPECT_FALSE(ResolveOverlayDropTarget({520, 310}, small, {}, "tools").valid);
    EXPECT_FALSE(ResolveOverlayDropTarget({100, 80}, small, {}, "tools").valid);
    const auto top = ResolveOverlayDropTarget({520, 63}, small, {}, "tools");
    ASSERT_TRUE(top.valid);
    EXPECT_EQ(top.zone, SceneViewOverlayDock::TopToolbar);
    const std::array candidates{OverlayDropCandidate{"camera", SceneViewOverlayDock::RightColumn, SceneViewOverlaySection::After, 0, {495, 190, 400, 240}}};
    const auto inside = ResolveOverlayDropTarget({520, 245}, small, candidates, "tools");
    ASSERT_TRUE(inside.valid);
    EXPECT_EQ(inside.zone, SceneViewOverlayDock::RightColumn);
    EXPECT_EQ(inside.section, SceneViewOverlaySection::After);
    EXPECT_EQ(inside.targetId, "camera");
}

TEST(SceneViewOverlayDragTests, EmptyEdgesLeaveNearbySpaceFreeEvenOnWideViews)
{
    using Dock = SceneViewOverlayDock;
    for (const float width : {320.0f, 800.0f, 1920.0f, 3840.0f})
    {
        const Maths::Rect view{112, 48, width, 600};
        const auto drop = [&](float x, float y)
        { return ResolveOverlayDropTarget({view.x + x, view.y + y}, view, {}, "tools"); };
        EXPECT_FALSE(drop(31, 300).valid);
        EXPECT_FALSE(drop(width - 31, 300).valid);
        EXPECT_FALSE(drop(width * 0.5f, 7).valid);
        EXPECT_FALSE(drop(width * 0.5f, 593).valid);
        EXPECT_FALSE(drop(100, 100).valid);
        EXPECT_FALSE(drop(width - 100, 500).valid);
        EXPECT_EQ(drop(18, 300).zone, Dock::LeftDynamicPanel);
        EXPECT_EQ(drop(width - 18, 300).zone, Dock::RightDynamicPanel);
        EXPECT_EQ(drop(4, 300).zone, Dock::LeftToolbar);
        EXPECT_EQ(drop(width - 4, 300).zone, Dock::RightToolbar);
        EXPECT_EQ(drop(12, 32).zone, Dock::LeftColumn);
        EXPECT_EQ(drop(width - 12, 568).zone, Dock::RightColumn);
        EXPECT_EQ(drop(width * 0.5f, 4).zone, Dock::TopToolbar);
        EXPECT_EQ(drop(width * 0.5f, 596).zone, Dock::BottomToolbar);
    }
}

TEST(SceneViewOverlayDragTests, VisibleRegionsMatchPickingAndLeaveTheCentreFree)
{
    for (const auto view : {Maths::Rect{112, 48, 1000, 600}, Maths::Rect{45, 35, 90, 54}})
    {
        const auto centre = ResolveOverlayDropTarget({view.x + view.width / 2, view.y + view.height / 2}, view, {}, "drag");
        EXPECT_FALSE(centre.valid);
        ASSERT_EQ(centre.regions.size(), 10u);
        for (const auto& region : centre.regions)
        {
            EXPECT_FALSE(region.hovered);
            const auto& rect = region.bounds;
            EXPECT_GT(rect.width, 0);
            EXPECT_GT(rect.height, 0);
            EXPECT_GE(rect.x, view.x);
            EXPECT_GE(rect.y, view.y);
            EXPECT_LE(rect.x + rect.width, view.x + view.width);
            EXPECT_LE(rect.y + rect.height, view.y + view.height);
            const auto hit = ResolveOverlayDropTarget({rect.x + rect.width / 2, rect.y + rect.height / 2}, view, {}, "drag");
            ASSERT_TRUE(hit.valid);
            EXPECT_EQ(hit.zone, region.zone);
            EXPECT_EQ(std::count_if(hit.regions.begin(), hit.regions.end(), [](const auto& item)
                                    { return item.hovered; }),
                      1);
        }
    }
}

TEST(SceneViewOverlayDragTests, OccupiedStripsClipEdgeHintsAndIgnoreTheDraggedFrame)
{
    using Dock = SceneViewOverlayDock;
    using Section = SceneViewOverlaySection;
    constexpr Maths::Rect view{100, 50, 1000, 600};
    const std::array items{
        OverlayDropCandidate{"top", Dock::TopToolbar, Section::Before, 0, {90, 58, 300, 32}},
        OverlayDropCandidate{"panel", Dock::LeftDynamicPanel, Section::Before, 0, {108, 110, 200, 300}},
        OverlayDropCandidate{"tools", Dock::LeftToolbar, Section::Before, 0, {316, 100, 36, 200}},
        OverlayDropCandidate{"drag", Dock::RightDynamicPanel, Section::Before, 0, {820, 100, 272, 500}},
        OverlayDropCandidate{"other", Dock::Floating, Section::Before, 0, {550, 100, 190, 200}}};
    const auto drop = [&](float x, float y)
    { return ResolveOverlayDropTarget({x, y}, view, items, "drag"); };
    const auto outside = drop(99, 70);
    EXPECT_FALSE(outside.valid);
    EXPECT_FALSE(outside.regions.empty());
    for (const auto& region : outside.regions)
    {
        const auto& r = region.bounds;
        EXPECT_GE(r.x, view.x);
        EXPECT_EQ(drop(r.x + r.width * 0.5f, r.y + r.height * 0.5f).zone, region.zone);
        for (const auto& other : outside.regions)
        {
            if (&region == &other)
                continue;
            const auto& b = other.bounds;
            EXPECT_TRUE(r.x >= b.x + b.width || r.y >= b.y + b.height || b.x >= r.x + r.width || b.y >= r.y + r.height);
        }
    }
    EXPECT_EQ(drop(365, 85).zone, Dock::TopToolbar);
    EXPECT_EQ(drop(365, 120).zone, Dock::LeftColumn);
    EXPECT_EQ(drop(325, 450).zone, Dock::LeftToolbar);
    EXPECT_FALSE(drop(250, 450).valid);
    EXPECT_FALSE(drop(402, 120).valid);
    EXPECT_FALSE(drop(900, 300).valid);
    EXPECT_FALSE(drop(605, 200).valid);
}

TEST(SceneViewOverlayDragTests, OriginWinsOverSiblingsAndAnOccupiedCornerHasNoEmptyTarget)
{
    using Dock = SceneViewOverlayDock;
    using Section = SceneViewOverlaySection;
    const std::array items{
        OverlayDropCandidate{"sibling", Dock::LeftColumn, Section::Before, 0, {520, 58, 180, 100}},
        OverlayDropCandidate{"drag", Dock::LeftColumn, Section::Before, 1, {530, 110, 180, 140}, true}};
    const auto result = ResolveOverlayDropTarget({545, 125}, Viewport, items, "drag");
    ASSERT_EQ(result.kind, OverlayDropZoneKind::Origin);
    EXPECT_FALSE(std::any_of(result.regions.begin(), result.regions.end(), [](const auto& region)
                             { return region.zone == Dock::LeftColumn && region.kind == OverlayDropZoneKind::Column && region.section == Section::Before; }));
    EXPECT_EQ(ResolveOverlayDropTarget({514, 200}, Viewport, items, "drag").kind, OverlayDropZoneKind::Toolbar);
    EXPECT_EQ(ResolveOverlayDropTarget({534, 200}, Viewport, items, "drag").kind, OverlayDropZoneKind::DynamicPanel);
}
TEST(SceneViewOverlayDragTests, LeavingTheSourceSidePanelDoesNotReuseItsOldWidth)
{
    using Dock = SceneViewOverlayDock;
    const std::array candidates{OverlayDropCandidate{"camera", Dock::LeftDynamicPanel, SceneViewOverlaySection::Before, 0, {Viewport.x + 8, Viewport.y + 32, 360, 260}}};
    const auto drop = [&](float x, std::string_view id)
    { return ResolveOverlayDropTarget({Viewport.x + x, Viewport.y + 450}, Viewport, candidates, id); };
    EXPECT_FALSE(drop(45, "camera").valid);
    EXPECT_FALSE(drop(200, "camera").valid);
    EXPECT_FALSE(drop(200, "tools").valid);
    EXPECT_FALSE(drop(400, "tools").valid);
}

TEST(SceneViewOverlayLayoutTests, DraggingToTheEndOfASparseSectionDoesNotJumpBack)
{
    using Dock = SceneViewOverlayDock;
    using Section = SceneViewOverlaySection;
    SceneViewOverlayLayout layout;
    layout.Ensure("a", Dock::TopToolbar, {}).order = 0;
    layout.Ensure("b", Dock::TopToolbar, {}).order = 1;
    layout.Ensure("c", Dock::TopToolbar, {}).order = 4;
    ASSERT_TRUE(layout.BeginDrag("a", {530, 68}, Viewport, {90, 32}));
    ASSERT_TRUE(layout.EndDrag({900, 62}, Viewport, {90, 32}, false));
    layout.SetDock("a", Dock::TopToolbar, Section::Before, 2);
    EXPECT_LT(layout.Find("b")->order, layout.Find("c")->order);
    EXPECT_LT(layout.Find("c")->order, layout.Find("a")->order);
}
TEST(SceneViewOverlayDragTests, InsertionIndexCountsCandidatesBeforeThePointer)
{
    OverlayDropCandidate first{"first", SceneViewOverlayDock::RightColumn, SceneViewOverlaySection::Before, 0,
        {Viewport.x + Viewport.width - 100.0f, Viewport.y + 300.0f, 85.0f, 109.0f}};
    OverlayDropCandidate second{"second", SceneViewOverlayDock::RightColumn, SceneViewOverlaySection::Before, 1,
        {Viewport.x + Viewport.width - 100.0f, Viewport.y + 420.0f, 85.0f, 109.0f}};
    const std::array candidates{first, second};
    const auto above = ResolveOverlayDropTarget({Viewport.x + Viewport.width - 60.0f, Viewport.y + 310.0f},
                                                Viewport,
                                                candidates,
                                                "dragging");
    const auto below = ResolveOverlayDropTarget({Viewport.x + Viewport.width - 60.0f, Viewport.y + 500.0f},
                                                Viewport,
                                                candidates,
                                                "dragging");
    EXPECT_EQ(above.zone, SceneViewOverlayDock::RightColumn);
    EXPECT_EQ(above.section, SceneViewOverlaySection::Before);
    EXPECT_EQ(above.index, 0);
    EXPECT_EQ(below.section, SceneViewOverlaySection::Before);
    EXPECT_EQ(below.index, 2);
}

TEST(SceneViewOverlayDragTests, DraggingOverlayIsIgnoredForItsOwnIndex)
{
    OverlayDropCandidate self{"self", SceneViewOverlayDock::RightColumn, SceneViewOverlaySection::Before, 0,
        {Viewport.x + Viewport.width - 100.0f, 50.0f, 85.0f, 109.0f}};
    const std::array candidates{self};
    const auto target = ResolveOverlayDropTarget({Viewport.x + Viewport.width - 16.0f, 80.0f}, Viewport, candidates, "self");
    ASSERT_TRUE(target.valid);
    EXPECT_EQ(target.index, 0);
}

TEST(SceneViewOverlayDragTests, EmptyToolbarAlwaysStartsBeforeAndOnlyEmptyCornersChooseAfter)
{
    using Section = SceneViewOverlaySection;
    using Dock = SceneViewOverlayDock;
    const auto top = ResolveOverlayDropTarget({2000, 53}, Viewport, {}, "drag");
    EXPECT_EQ(top.kind, OverlayDropZoneKind::Toolbar);
    EXPECT_EQ(top.zone, Dock::TopToolbar);
    EXPECT_EQ(top.section, Section::Before);
    EXPECT_FLOAT_EQ(top.indicator.width, 0);
    const auto corner = ResolveOverlayDropTarget({2020, 1040}, Viewport, {}, "drag");
    EXPECT_EQ(corner.kind, OverlayDropZoneKind::Column);
    EXPECT_EQ(corner.zone, Dock::RightColumn);
    EXPECT_EQ(corner.section, Section::After);
}

TEST(SceneViewOverlayDragTests, SingleSectionUsesTheRemainingToolbarSpaceAndIgnoresTheLastSource)
{
    using Dock = SceneViewOverlayDock;
    using Section = SceneViewOverlaySection;
    std::array items{OverlayDropCandidate{"first", Dock::TopToolbar, Section::Before, 0, {520, 58, 840, 32}}};
    const auto left = ResolveOverlayDropTarget({1450, 72}, Viewport, items, "drag");
    EXPECT_EQ(left.kind, OverlayDropZoneKind::Spacer);
    EXPECT_EQ(left.section, Section::Before);
    EXPECT_EQ(left.index, 1);
    const auto right = ResolveOverlayDropTarget({2000, 72}, Viewport, items, "drag");
    EXPECT_EQ(right.kind, OverlayDropZoneKind::Spacer);
    EXPECT_EQ(right.section, Section::After);
    EXPECT_EQ(right.index, 0);
    items.front().origin = true;
    EXPECT_FALSE(ResolveOverlayDropTarget({1450, 72}, Viewport, items, "first").valid);
    EXPECT_EQ(ResolveOverlayDropTarget({600, 72}, Viewport, items, "first").kind, OverlayDropZoneKind::Origin);
}

TEST(SceneViewOverlayDragTests, AfterSectionUsesVisualOrderOnBothHalves)
{
    using Dock = SceneViewOverlayDock;
    using Section = SceneViewOverlaySection;
    const std::array items{
        OverlayDropCandidate{"last", Dock::BottomToolbar, Section::After, 9, {1940, 1027, 100, 32}},
        OverlayDropCandidate{"first", Dock::BottomToolbar, Section::After, 2, {1732, 1027, 200, 32}}};
    for (const auto [x, index] : {std::pair{1740.0f, 0}, std::pair{1900.0f, 1}, std::pair{1960.0f, 1}, std::pair{2020.0f, 2}})
    {
        const auto hit = ResolveOverlayDropTarget({x, 1040}, Viewport, items, "drag");
        EXPECT_EQ(hit.section, Section::After);
        EXPECT_EQ(hit.index, index);
        EXPECT_EQ(hit.kind, OverlayDropZoneKind::Overlay);
    }
}
TEST(SceneViewOverlayDragTests, OnlyTheActualToolbarSpacerAcceptsInsertion)
{
    using Dock = SceneViewOverlayDock;
    using Section = SceneViewOverlaySection;
    const std::array candidates{
        OverlayDropCandidate{"before", Dock::RightToolbar, Section::Before, 0, {Viewport.x + Viewport.width - 48, 200, 40, 100}},
        OverlayDropCandidate{"after", Dock::RightToolbar, Section::After, 0, {Viewport.x + Viewport.width - 48, 700, 40, 100}}};
    const auto target = ResolveOverlayDropTarget({Viewport.x + Viewport.width - 36, 500}, Viewport, candidates, "dragging", {34, 109});
    ASSERT_TRUE(target.valid);
    EXPECT_EQ(target.zone, Dock::RightToolbar);
    EXPECT_EQ(target.section, Section::After);
    EXPECT_EQ(target.kind, OverlayDropZoneKind::Spacer);
    EXPECT_FLOAT_EQ(target.spacer.height, 200);
    EXPECT_FLOAT_EQ(target.indicator.y + target.indicator.height * 0.5f, 700);
    EXPECT_FLOAT_EQ(target.indicator.height, 2);
    EXPECT_FLOAT_EQ(target.indicator.width, 40);
    EXPECT_FALSE(ResolveOverlayDropTarget({Viewport.x + Viewport.width - 120, 500}, Viewport, candidates, "dragging").valid);
}

TEST(SceneViewOverlayDragTests, BlankColumnSpaceDoesNotDockEvenBetweenWidePanels)
{
    using Dock = SceneViewOverlayDock;
    using Section = SceneViewOverlaySection;
    const std::array candidates{
        OverlayDropCandidate{"before", Dock::RightColumn, Section::Before, 0, {Viewport.x + Viewport.width - 360, 200, 360, 100}},
        OverlayDropCandidate{"after", Dock::RightColumn, Section::After, 0, {Viewport.x + Viewport.width - 360, 700, 360, 100}}};
    EXPECT_FALSE(ResolveOverlayDropTarget({Viewport.x + Viewport.width - 120, 500}, Viewport, candidates, "dragging").valid);
    EXPECT_EQ(ResolveOverlayDropTarget({Viewport.x + Viewport.width - 120, 225}, Viewport, candidates, "dragging").zone, Dock::RightColumn);
}
TEST(SceneViewOverlayDragTests, InsertIndicatorMatchesDraggedOverlaySize)
{
    OverlayDropCandidate column{"column", SceneViewOverlayDock::RightColumn, SceneViewOverlaySection::Before, 0, {Viewport.x + Viewport.width - 100.0f, 300.0f, 85.0f, 109.0f}};
    const std::array columnCandidates{column};
    const auto columnTarget = ResolveOverlayDropTarget({Viewport.x + Viewport.width - 60.0f, 310.0f}, Viewport, columnCandidates, "dragging", {85.0f, 109.0f});
    ASSERT_TRUE(columnTarget.valid);
    EXPECT_FLOAT_EQ(columnTarget.indicator.width, 85.0f);
    EXPECT_FLOAT_EQ(columnTarget.indicator.height, 2.0f);

    OverlayDropCandidate toolbar{"toolbar", SceneViewOverlayDock::TopToolbar, SceneViewOverlaySection::Before, 0, {Viewport.x + 500.0f, Viewport.y + 30.0f, 220.0f, 32.0f}};
    const std::array toolbarCandidates{toolbar};
    const auto toolbarTarget = ResolveOverlayDropTarget({Viewport.x + 520.0f, Viewport.y + 36.0f}, Viewport, toolbarCandidates, "dragging", {220.0f, 32.0f});
    ASSERT_TRUE(toolbarTarget.valid);
    EXPECT_FLOAT_EQ(toolbarTarget.indicator.height, 32.0f);
    EXPECT_FLOAT_EQ(toolbarTarget.indicator.width, 2.0f);
}

TEST(SceneViewOverlayPopupTests, PrefersBelowAndKeepsTheMargin)
{
    const Maths::Rect anchorRect{600.0f, 100.0f, 120.0f, 24.0f};
    const auto placement = PlaceOverlayPopup(anchorRect, Viewport, {200.0f, 160.0f});
    EXPECT_EQ(placement.anchor, OverlayPopupAnchor::BelowLeft);
    EXPECT_FLOAT_EQ(placement.rect.y, anchorRect.y + anchorRect.height + 4.0f);
    EXPECT_FLOAT_EQ(placement.rect.x, anchorRect.x);
}

TEST(SceneViewOverlayPopupTests, FlipsAboveWhenTheBottomIsTight)
{
    const Maths::Rect viewport{0.0f, 0.0f, 800.0f, 300.0f};
    const Maths::Rect anchorRect{600.0f, 250.0f, 120.0f, 24.0f};
    const auto placement = PlaceOverlayPopup(anchorRect, viewport, {200.0f, 120.0f});
    EXPECT_EQ(placement.anchor, OverlayPopupAnchor::AboveLeft);
    EXPECT_FLOAT_EQ(placement.rect.y + placement.rect.height, anchorRect.y - 4.0f);
}

TEST(SceneViewOverlayPopupTests, MovesToTheSideWhenNeitherVerticalDirectionFits)
{
    const Maths::Rect viewport{0.0f, 0.0f, 800.0f, 400.0f};
    const Maths::Rect anchorRect{300.0f, 150.0f, 80.0f, 80.0f};
    const auto placement = PlaceOverlayPopup(anchorRect, viewport, {300.0f, 300.0f});
    EXPECT_EQ(placement.anchor, OverlayPopupAnchor::RightTop);
    EXPECT_FLOAT_EQ(placement.rect.x, anchorRect.x + anchorRect.width + 4.0f);
}

TEST(SceneViewOverlayPopupTests, StaysInsideTheViewport)
{
    const Maths::Rect viewport{0.0f, 0.0f, 400.0f, 300.0f};
    const Maths::Rect anchorRect{360.0f, 20.0f, 30.0f, 22.0f};
    const auto placement = PlaceOverlayPopup(anchorRect, viewport, {260.0f, 200.0f});
    EXPECT_GE(placement.rect.x, viewport.x);
    EXPECT_GE(placement.rect.y, viewport.y);
    EXPECT_LE(placement.rect.x + placement.rect.width, viewport.x + viewport.width);
    EXPECT_LE(placement.rect.y + placement.rect.height, viewport.y + viewport.height);
    EXPECT_FLOAT_EQ(placement.rect.width, 260.0f);
    EXPECT_FLOAT_EQ(placement.rect.height, 200.0f);
}

TEST(SceneViewOverlayPopupTests, OversizedContentIsClampedToTheViewport)
{
    const Maths::Rect viewport{0.0f, 0.0f, 300.0f, 200.0f};
    const auto placement = PlaceOverlayPopup({10.0f, 10.0f, 60.0f, 20.0f}, viewport, {500.0f, 400.0f});
    EXPECT_FLOAT_EQ(placement.rect.width, 300.0f);
    EXPECT_FLOAT_EQ(placement.rect.height, 200.0f);
}
