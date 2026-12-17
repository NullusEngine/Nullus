#include "UI/Core/UIElement.h"
#include "UI/Layout/UIScrollRegion.h"

#include <gtest/gtest.h>

// The scroll region: one rectangle of a surface that lays out its children on its own, clips them at its bounds, and
// scrolls them while the wheel is over it. These tests pin the three shapes a caller can ask for and the two properties
// that make it a child window rather than a plain panel -- clipping and scrolling.

namespace NLS::UI
{
namespace
{
    UIScrollRegionSpec Spec(const float width, const float height, const UIScrollFill fill)
    {
        UIScrollRegionSpec spec;
        spec.size = { width, height };
        spec.fill = fill;
        spec.parentExtent = { 800.0f, 600.0f };
        return spec;
    }
} // namespace

// ---- The three shapes ------------------------------------------------------

TEST(UIScrollRegionTests, AFixedExtentIsTakenAsGiven)
{
    const auto region = BuildScrollRegion(Spec(240.0f, 0.0f, UIScrollFill::Vertical));
    ASSERT_NE(region, nullptr);
    // A fixed width, and the height filling what the parent has left; the offset is zero, so that is the parent's.
    EXPECT_FLOAT_EQ(region->GetLayout().size.x, 240.0f);
    EXPECT_FLOAT_EQ(region->GetLayout().size.y, 600.0f);
}

TEST(UIScrollRegionTests, AHorizontalFillTakesTheParentsRemainingWidth)
{
    const auto region = BuildScrollRegion(Spec(0.0f, 200.0f, UIScrollFill::Horizontal));
    ASSERT_NE(region, nullptr);
    EXPECT_FLOAT_EQ(region->GetLayout().size.x, 800.0f);
    EXPECT_FLOAT_EQ(region->GetLayout().size.y, 200.0f);
}

TEST(UIScrollRegionTests, AChildThatOwnsTheSurfaceFillsBothAxes)
{
    // This is the `{0, 0}` case: neither extent is given, and both are what the surface has.
    const auto region = BuildScrollRegion(Spec(0.0f, 0.0f, UIScrollFill::Both));
    ASSERT_NE(region, nullptr);
    EXPECT_FLOAT_EQ(region->GetLayout().size.x, 800.0f);
    EXPECT_FLOAT_EQ(region->GetLayout().size.y, 600.0f);
}

TEST(UIScrollRegionTests, AnOffsetIsRemovedFromWhatAFillingAxisGets)
{
    // A region placed to the right of a sidebar has that much less room. Filling without subtracting the offset would
    // run the region past the surface.
    UIScrollRegionSpec spec = Spec(0.0f, 0.0f, UIScrollFill::Both);
    spec.offset = { 240.0f, 30.0f };
    const auto region = BuildScrollRegion(spec);
    ASSERT_NE(region, nullptr);
    EXPECT_FLOAT_EQ(region->GetLayout().size.x, 560.0f);
    EXPECT_FLOAT_EQ(region->GetLayout().size.y, 570.0f);
}

TEST(UIScrollRegionTests, ARegionWithNoRoomIsNotBuilt)
{
    // A surface that has already been consumed by its siblings leaves nothing; a zero-extent region would be a
    // zero-sized element nobody can click, which is worse than not having one.
    EXPECT_EQ(BuildScrollRegion(Spec(0.0f, 0.0f, UIScrollFill::None)), nullptr);
    UIScrollRegionSpec spec = Spec(0.0f, 0.0f, UIScrollFill::Both);
    spec.parentExtent = { 0.0f, 0.0f };
    EXPECT_EQ(BuildScrollRegion(spec), nullptr);
}

// ---- Clipping and scrolling -----------------------------------------------

TEST(UIScrollRegionTests, ARegionScrollsAndClips)
{
    // Both are what make it a child window rather than a panel. Scroll is what applies the offset to its children and
    // is also what the router looks for when it routes a wheel sample; clip is what stops rows that scrolled past from
    // being drawn over the neighbouring region.
    const auto region = BuildScrollRegion(Spec(240.0f, 400.0f, UIScrollFill::None));
    ASSERT_NE(region, nullptr);
    EXPECT_EQ(region->GetLayout().mode, UILayoutMode::Scroll);
    EXPECT_TRUE(region->GetLayout().clipChildren);
}

TEST(UIScrollRegionTests, TheReportedContentOffsetSitsInsideTheBorder)
{
    // The border is the region's own fill and the inset is what leaves the rule visible. A caller placing its first row
    // at the region's origin would draw over the rule, so the offset it is given has to account for both the padding it
    // asked for and the rule's own thickness.
    UIScrollRegionSpec spec = Spec(240.0f, 400.0f, UIScrollFill::None);
    spec.padding = { 6.0f, 5.0f };
    spec.borderInset = { 5.0f, 4.0f };
    spec.offset = { 10.0f, 20.0f };
    NLS::Maths::Vector2 contentOffset {};
    ASSERT_NE(BuildScrollRegion(spec, &contentOffset), nullptr);
    EXPECT_FLOAT_EQ(contentOffset.x, 10.0f + 6.0f + 2.5f);
    EXPECT_FLOAT_EQ(contentOffset.y, 20.0f + 5.0f + 2.0f);
}

TEST(UIScrollRegionTests, TheReportedExtentIsTheRegionsOwn)
{
    // A caller has to know how much room its rows have before they overflow, because that is when it starts building
    // only the rows inside the visible band.
    NLS::Maths::Vector2 extent {};
    ASSERT_NE(BuildScrollRegion(Spec(240.0f, 400.0f, UIScrollFill::None), nullptr, &extent), nullptr);
    EXPECT_FLOAT_EQ(extent.x, 240.0f);
    EXPECT_FLOAT_EQ(extent.y, 400.0f);
}

TEST(UIScrollRegionTests, TheRegionItselfDoesNotTakePointerInput)
{
    // The region is a frame. A press belongs to a row inside it, and a region that was itself interactive would
    // capture presses aimed at rows it merely contains.
    const auto region = BuildScrollRegion(Spec(240.0f, 400.0f, UIScrollFill::None));
    ASSERT_NE(region, nullptr);
    EXPECT_FALSE(region->GetStyle().interactive);
}

// ---- Children are added to the region itself -------------------------------

TEST(UIScrollRegionTests, ChildrenGoIntoTheRegionDirectly)
{
    // No wrapper element between the region and its rows: the scroll offset is applied by the scroll element to its
    // own children, so an intermediate node would change what the offset means.
    auto region = BuildScrollRegion(Spec(240.0f, 400.0f, UIScrollFill::None));
    ASSERT_NE(region, nullptr);
    EXPECT_TRUE(region->GetChildren().empty());

    auto row = std::make_unique<UIElement>(UIElementType::Button, "row");
    region->AddChild(std::move(row));
    EXPECT_EQ(region->GetChildren().size(), 1u);
}
} // namespace NLS::UI
