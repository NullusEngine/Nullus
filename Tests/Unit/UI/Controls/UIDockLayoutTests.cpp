#include "UI/Panels/DockLayout.h"
#include "UI/Panels/Panel.h"

#include <gtest/gtest.h>

// The rectangles a dock arrangement gives its panels.
//
// This replaces ImGui's DockSpace, which owned both the arrangement and the window management. The arrangement
// is the part worth rebuilding, and it is pure geometry -- so it can be tested without a window, which is exactly
// what was not possible before. What the tests pin down is that the splits add up: no panel overlaps another,
// the centre gets what the sides leave, and a surface with no extent produces nothing rather than a mosaic of
// one-pixel panels.

namespace NLS::UI
{
namespace
{
    Panel& AddPanel(PanelRegistry& registry, const char* identity, EPanelDock dock, bool opened = true)
    {
        PanelSpec spec;
        spec.name = identity;
        spec.identity = identity;
        spec.dock = dock;
        spec.opened = opened;
        return registry.Add(std::make_unique<Panel>(spec));
    }

    const DockSlotAssignment* FindAssignment(
        const std::vector<DockSlotAssignment>& assignments, const std::string& identity)
    {
        for (const auto& assignment : assignments)
        {
            if (assignment.panelIdentity == identity)
                return &assignment;
        }
        return nullptr;
    }
}

TEST(DockLayoutTests, ASurfaceWithNoExtentProducesNothing)
{
    // A window reports a few pixels on the frame it opens. Splitting that sliver gives every panel a rectangle
    // nobody can see, so the host is better served by skipping the frame.
    PanelRegistry registry;
    AddPanel(registry, "centre", EPanelDock::Center);

    DockLayout layout;
    EXPECT_TRUE(layout.Arrange(registry).empty());

    layout.SetSurface(100.0f, 0.0f);
    EXPECT_TRUE(layout.Arrange(registry).empty());
}

TEST(DockLayoutTests, ACentrePanelTakesTheWholeSurfaceWhenNothingElseIsOpen)
{
    PanelRegistry registry;
    AddPanel(registry, "centre", EPanelDock::Center);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);

    const auto assignments = layout.Arrange(registry);
    ASSERT_EQ(assignments.size(), 1u);
    EXPECT_FLOAT_EQ(assignments[0].rect.x, 0.0f);
    EXPECT_FLOAT_EQ(assignments[0].rect.y, 0.0f);
    EXPECT_FLOAT_EQ(assignments[0].rect.width, 200.0f);
    EXPECT_FLOAT_EQ(assignments[0].rect.height, 100.0f);
}

TEST(DockLayoutTests, ALeftPanelTakesItsShareAndTheCentreTakesTheRest)
{
    PanelRegistry registry;
    AddPanel(registry, "left", EPanelDock::Left);
    AddPanel(registry, "centre", EPanelDock::Center);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);
    layout.SetSideRatio(EPanelDock::Left, 0.25f);

    const auto assignments = layout.Arrange(registry);

    const auto* left = FindAssignment(assignments, "left");
    const auto* centre = FindAssignment(assignments, "centre");
    ASSERT_NE(left, nullptr);
    ASSERT_NE(centre, nullptr);

    EXPECT_FLOAT_EQ(left->rect.width, 50.0f);
    EXPECT_FLOAT_EQ(centre->rect.x, 50.0f);
    EXPECT_FLOAT_EQ(centre->rect.width, 150.0f);
}

TEST(DockLayoutTests, ALeftAndARightPanelSplitTheWidthWithoutOverlapping)
{
    PanelRegistry registry;
    AddPanel(registry, "left", EPanelDock::Left);
    AddPanel(registry, "right", EPanelDock::Right);
    AddPanel(registry, "centre", EPanelDock::Center);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);
    layout.SetSideRatio(EPanelDock::Left, 0.2f);
    layout.SetSideRatio(EPanelDock::Right, 0.2f);

    const auto assignments = layout.Arrange(registry);
    const auto* left = FindAssignment(assignments, "left");
    const auto* right = FindAssignment(assignments, "right");
    const auto* centre = FindAssignment(assignments, "centre");
    ASSERT_NE(left, nullptr);
    ASSERT_NE(right, nullptr);
    ASSERT_NE(centre, nullptr);

    EXPECT_FLOAT_EQ(left->rect.x, 0.0f);
    EXPECT_FLOAT_EQ(left->rect.width, 40.0f);

    // The centre starts where the left ends and finishes where the right begins: no overlap and no gap.
    EXPECT_FLOAT_EQ(centre->rect.x, left->rect.x + left->rect.width);
    EXPECT_FLOAT_EQ(centre->rect.width, 120.0f);
    EXPECT_FLOAT_EQ(right->rect.x, centre->rect.x + centre->rect.width);
    EXPECT_FLOAT_EQ(right->rect.x + right->rect.width, 200.0f);
}

TEST(DockLayoutTests, ATopPanelSpansTheWholeSurfaceWidth)
{
    // A top dock is a band across the window, not only across the centre. A menu bar under it belongs to the
    // window rather than to the area inside two side panels.
    PanelRegistry registry;
    AddPanel(registry, "top", EPanelDock::Top);
    AddPanel(registry, "left", EPanelDock::Left);
    AddPanel(registry, "centre", EPanelDock::Center);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);
    layout.SetSideRatio(EPanelDock::Top, 0.2f);
    layout.SetSideRatio(EPanelDock::Left, 0.2f);

    const auto assignments = layout.Arrange(registry);
    const auto* top = FindAssignment(assignments, "top");
    const auto* left = FindAssignment(assignments, "left");
    ASSERT_NE(top, nullptr);
    ASSERT_NE(left, nullptr);

    EXPECT_FLOAT_EQ(top->rect.x, 0.0f);
    EXPECT_FLOAT_EQ(top->rect.width, 200.0f);
    EXPECT_FLOAT_EQ(top->rect.height, 20.0f);

    // The side panels start below the top band: they share the window with it rather than overlapping it.
    EXPECT_FLOAT_EQ(left->rect.y, 20.0f);
    EXPECT_FLOAT_EQ(left->rect.height, 80.0f);
}

TEST(DockLayoutTests, AClosedPanelGetsNoRectangle)
{
    // A closed panel is not part of the arrangement: giving it a rectangle and letting the host skip it would
    // mean computing geometry for something nobody draws.
    PanelRegistry registry;
    AddPanel(registry, "closed", EPanelDock::Left, false);
    AddPanel(registry, "centre", EPanelDock::Center);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);

    const auto assignments = layout.Arrange(registry);
    EXPECT_EQ(assignments.size(), 1u);
    EXPECT_EQ(FindAssignment(assignments, "closed"), nullptr);
}

TEST(DockLayoutTests, AFloatingPanelKeepsTheRectItsHostGaveIt)
{
    // A floating panel has been moved out of the arrangement on purpose. Recomputing its rect here would drag it
    // back to its dock.
    PanelSpec spec;
    spec.name = "floating";
    spec.identity = "floating";
    spec.dock = EPanelDock::Floating;

    PanelRegistry registry;
    auto& floating = registry.Add(std::make_unique<Panel>(spec));
    floating.SetRect({ 30.0f, 40.0f, 120.0f, 80.0f });

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);

    const auto assignments = layout.Arrange(registry);
    ASSERT_EQ(assignments.size(), 1u);
    EXPECT_FLOAT_EQ(assignments[0].rect.x, 30.0f);
    EXPECT_FLOAT_EQ(assignments[0].rect.y, 40.0f);
    EXPECT_FLOAT_EQ(assignments[0].rect.width, 120.0f);
    EXPECT_FLOAT_EQ(assignments[0].rect.height, 80.0f);
}

TEST(DockLayoutTests, TwoPanelsInTheSameDockGetTheSameRectangle)
{
    // Two panels sharing a dock are tabbed, as far as the arrangement is concerned. The arrangement does not know
    // what a tab is -- inventing a tab artefact here would put a UI concept into a geometry calculation -- so it
    // gives both the slot and the host decides which is on top.
    PanelRegistry registry;
    AddPanel(registry, "first", EPanelDock::Left);
    AddPanel(registry, "second", EPanelDock::Left);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);
    layout.SetSideRatio(EPanelDock::Left, 0.25f);

    const auto assignments = layout.Arrange(registry);
    ASSERT_EQ(assignments.size(), 2u);

    const auto* first = FindAssignment(assignments, "first");
    const auto* second = FindAssignment(assignments, "second");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);

    EXPECT_FLOAT_EQ(first->rect.x, second->rect.x);
    EXPECT_FLOAT_EQ(first->rect.width, second->rect.width);
}

TEST(DockLayoutTests, ARatioIsClampedToAUsableRange)
{
    // A panel that exists and cannot be seen or clicked is worse than one that is small, so a ratio that would
    // leave it nothing is raised to the smallest usable share.
    PanelRegistry registry;
    AddPanel(registry, "left", EPanelDock::Left);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);
    layout.SetSideRatio(EPanelDock::Left, 0.001f);

    EXPECT_GT(layout.GetSideRatio(EPanelDock::Left), 0.0f);
    const auto assignments = layout.Arrange(registry);
    ASSERT_EQ(assignments.size(), 1u);
    EXPECT_GT(assignments[0].rect.width, 0.0f);
}

TEST(DockLayoutTests, TwoSidesAskingForHalfEachLeaveTheCentreNothing)
{
    // A real arrangement rather than an error: a caller that meant "a fifth each" should set a fifth each. What
    // must not happen is a negative centre width, which would place the centre before the left panel.
    PanelRegistry registry;
    AddPanel(registry, "left", EPanelDock::Left);
    AddPanel(registry, "right", EPanelDock::Right);
    AddPanel(registry, "centre", EPanelDock::Center);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);
    layout.SetSideRatio(EPanelDock::Left, 0.85f);
    layout.SetSideRatio(EPanelDock::Right, 0.85f);

    const auto assignments = layout.Arrange(registry);
    const auto* centre = FindAssignment(assignments, "centre");
    ASSERT_NE(centre, nullptr);
    EXPECT_GE(centre->rect.width, 0.0f);
}

TEST(DockLayoutTests, AZeroRatioMeansDoNotDockRatherThanTheSmallestDock)
{
    // A host that turns a side dock off sets its ratio to zero, and expects the centre to expand into it rather
    // than to leave a sliver with a panel nobody can use.
    PanelRegistry registry;
    AddPanel(registry, "centre", EPanelDock::Center);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);
    layout.SetSideRatio(EPanelDock::Left, 0.0f);

    EXPECT_FLOAT_EQ(layout.GetSideRatio(EPanelDock::Left), 0.0f);

    const auto assignments = layout.Arrange(registry);
    ASSERT_EQ(assignments.size(), 1u);
    EXPECT_FLOAT_EQ(assignments[0].rect.width, 200.0f);
}

TEST(DockLayoutTests, HasAnyDockedReportsWhetherAnythingIsSplit)
{
    // A host draws a splitter only when there is something on both sides of it.
    PanelRegistry registry;
    EXPECT_FALSE(DockLayout().HasAnyDocked(registry));

    PanelSpec floating;
    floating.name = "floating";
    floating.identity = "floating";
    floating.dock = EPanelDock::Floating;
    registry.Add(std::make_unique<Panel>(floating));
    EXPECT_FALSE(DockLayout().HasAnyDocked(registry));

    AddPanel(registry, "left", EPanelDock::Left);
    EXPECT_TRUE(DockLayout().HasAnyDocked(registry));
}

TEST(DockLayoutTests, AnAssignmentReportsTheRatioItWasComputedFrom)
{
    // A host that saves its layout saves the ratio, not the pixels: a split stored as a fraction survives a window
    // resize and one stored as an offset does not.
    PanelRegistry registry;
    AddPanel(registry, "left", EPanelDock::Left);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);
    layout.SetSideRatio(EPanelDock::Left, 0.25f);

    const auto assignments = layout.Arrange(registry);
    ASSERT_EQ(assignments.size(), 1u);
    EXPECT_FLOAT_EQ(assignments[0].splitRatio, 0.25f);
}
} // namespace NLS::UI
