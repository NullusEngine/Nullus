#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"

#include <gtest/gtest.h>

// Grid column widths: how a grid divides its width, and where each cell lands.
//
// The measure pass and the arrange pass both resolve the columns through one function, because a grid that measured
// columns by one rule and placed them by another would put a cell in the wrong column at the boundary. These tests
// check the geometry that comes out, not the resolver.

namespace NLS::UI
{
namespace
{
    UILayoutParams GridLayout(const uint32_t columns)
    {
        UILayoutParams layout;
        layout.mode = UILayoutMode::Grid;
        layout.gridColumns = columns;
        return layout;
    }

    // Builds a grid of `count` cells as the root of a panel, arranges it against a surface, and returns the cells'
    // arranged rects. A cell is a plain panel whose measured size is fixed by its layout record, so the test does not
    // depend on what a text element happens to measure.
    std::vector<NLS::Maths::Rect> ArrangeCells(const UILayoutParams& layout, const uint32_t count,
        const float surfaceWidth, const float surfaceHeight)
    {
        auto root = std::make_unique<UIElement>(UIElementType::Panel, "grid");
        root->SetLayout(layout);
        for (uint32_t index = 0u; index < count; ++index)
        {
            auto cell = std::make_unique<UIElement>(UIElementType::Panel, "cell");
            root->AddChild(std::move(cell));
        }

        VisualPanel panel;
        panel.SetRoot(std::move(root));
        panel.SetSettings({ surfaceWidth, surfaceHeight, 1.0f, 1u });

        UIDrawSnapshot snapshot;
        (void)panel.BuildFrame(snapshot);

        std::vector<NLS::Maths::Rect> rects;
        if (auto* built = panel.GetRoot(); built != nullptr)
        {
            for (const auto& child : built->GetChildren())
            {
                if (child)
                    rects.push_back(child->GetLayoutRect());
            }
        }
        return rects;
    }
} // namespace

// ---- Equal columns: what every grid asked for before the field existed ------

TEST(GridColumnTests, WithoutASpecificationEveryColumnHasTheSameWidth)
{
    const auto rects = ArrangeCells(GridLayout(2u), 4u, 400.0f, 200.0f);
    ASSERT_EQ(rects.size(), 4u);
    EXPECT_FLOAT_EQ(rects[0].width, rects[1].width);
    // A cell in the second column starts after the first one ends.
    EXPECT_NEAR(rects[1].x, rects[0].x + rects[0].width, 0.01f);
    // A cell in the second row starts under the first row.
    EXPECT_NEAR(rects[2].y, rects[0].y + rects[0].height, 0.01f);
    EXPECT_NEAR(rects[2].x, rects[0].x, 0.01f);
}

TEST(GridColumnTests, AnUnknownColumnCountStillDividesEqually)
{
    // A specification that disagrees with the count is a caller contradicting itself; the same widths is the only
    // answer that does not guess which it meant.
    UILayoutParams layout = GridLayout(2u);
    layout.gridColumnWidths = { UIGridColumn::Fixed(100.0f) };
    const auto rects = ArrangeCells(layout, 2u, 400.0f, 100.0f);
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects[0].width, rects[1].width);
}

// ---- Fixed + stretching: the property table ---------------------------------

TEST(GridColumnTests, AFixedColumnKeepsItsWidthAndTheRestTakesWhatIsLeft)
{
    // This is the shape the inspector's property rows have: a name column of a fixed width, and a value column that
    // takes everything else. Equal columns would misalign every row whose value is a different length.
    UILayoutParams layout = GridLayout(2u);
    layout.gridColumnWidths = { UIGridColumn::Fixed(220.0f), UIGridColumn::Stretch() };
    const auto rects = ArrangeCells(layout, 2u, 400.0f, 120.0f);
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects[0].width, 220.0f);
    EXPECT_FLOAT_EQ(rects[1].width, 180.0f);
}

TEST(GridColumnTests, TwoProportionalColumnsSplitWhatIsLeftByTheirWeights)
{
    UILayoutParams layout = GridLayout(2u);
    layout.gridColumnWidths = { UIGridColumn::Proportional(2.0f), UIGridColumn::Proportional(1.0f) };
    const auto rects = ArrangeCells(layout, 2u, 300.0f, 100.0f);
    ASSERT_EQ(rects.size(), 2u);
    // Two shares of three, then one.
    EXPECT_FLOAT_EQ(rects[0].width, 200.0f);
    EXPECT_FLOAT_EQ(rects[1].width, 100.0f);
}

TEST(GridColumnTests, AFixedColumnIsTakenOutBeforeTheProportionalOnesShare)
{
    UILayoutParams layout = GridLayout(2u);
    layout.gridColumnWidths = { UIGridColumn::Fixed(100.0f), UIGridColumn::Proportional(1.0f) };
    const auto rects = ArrangeCells(layout, 2u, 400.0f, 100.0f);
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects[0].width, 100.0f);
    EXPECT_FLOAT_EQ(rects[1].width, 300.0f);
}

TEST(GridColumnTests, ThreeColumnsWithFixedLeadingAndTwoStretching)
{
    // The shape of the inspector's toolbar: a label, then a control, then a trailing action.
    UILayoutParams layout = GridLayout(3u);
    layout.gridColumnWidths = { UIGridColumn::Fixed(80.0f), UIGridColumn::Stretch(), UIGridColumn::Stretch() };
    const auto rects = ArrangeCells(layout, 3u, 480.0f, 60.0f);
    ASSERT_EQ(rects.size(), 3u);
    EXPECT_FLOAT_EQ(rects[0].width, 80.0f);
    EXPECT_FLOAT_EQ(rects[1].width, 200.0f);
    EXPECT_FLOAT_EQ(rects[2].width, 200.0f);
}

TEST(GridColumnTests, SpacingIsSubtractedBeforeTheColumnsShare)
{
    // A grid with gaps has that much less to divide. Without this the columns would overflow the surface by one gap per
    // boundary.
    UILayoutParams layout = GridLayout(2u);
    layout.spacing = 10.0f;
    layout.gridColumnWidths = { UIGridColumn::Fixed(100.0f), UIGridColumn::Stretch() };
    const auto rects = ArrangeCells(layout, 2u, 400.0f, 100.0f);
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_FLOAT_EQ(rects[1].width, 290.0f);
}

TEST(GridColumnTests, ACellIsAsWideAsItsOwnColumn)
{
    // The property that makes a table readable: two cells in different columns have different widths, and two cells in
    // the same column have the same one even when they are in different rows.
    UILayoutParams layout = GridLayout(2u);
    layout.gridColumnWidths = { UIGridColumn::Fixed(150.0f), UIGridColumn::Stretch() };
    const auto rects = ArrangeCells(layout, 6u, 400.0f, 300.0f);
    ASSERT_EQ(rects.size(), 6u);
    EXPECT_FLOAT_EQ(rects[0].width, rects[2].width);
    EXPECT_FLOAT_EQ(rects[0].width, rects[4].width);
    EXPECT_FLOAT_EQ(rects[1].width, rects[3].width);
    EXPECT_FLOAT_EQ(rects[1].width, rects[5].width);
    EXPECT_NE(rects[0].width, rects[1].width);
}

TEST(GridColumnTests, TheColumnsFillTheContentWidth)
{
    // Whatever the mix, the columns plus their gaps are the content. A grid that left a remainder unassigned would
    // leave a strip of surface no cell covers.
    UILayoutParams layout = GridLayout(3u);
    layout.spacing = 4.0f;
    layout.gridColumnWidths = { UIGridColumn::Fixed(60.0f), UIGridColumn::Proportional(1.0f),
        UIGridColumn::Stretch() };
    const auto rects = ArrangeCells(layout, 3u, 400.0f, 60.0f);
    ASSERT_EQ(rects.size(), 3u);
    const float total = rects[0].width + rects[1].width + rects[2].width
        + layout.spacing * 2.0f;
    EXPECT_NEAR(total, 400.0f, 0.01f);
}
} // namespace NLS::UI
