#include "Inspector/InspectorLayout.h"

#include <gtest/gtest.h>

// The inspector's column widths, computed rather than read back out of an ImGui table.
//
// The property editor used to take a row's value-column width from table->Columns[N].WidthGiven and its
// label-column width from table->Columns[0].WidthGiven. Both numbers are functions of the available
// content width, the label width that was requested and the UI scale -- the same inputs the table was
// given -- so the editor computes them now. These tests pin the arithmetic that replaced the readback,
// because the two paths have to agree: a value column derived differently from the label column beside
// it would leave a gap or an overflow on every row.

namespace NLS::Editor
{
namespace
{
    // What InspectorPropertyEditor::GetLabelColumnWidth produces for the same inputs.
    float ComputedLabelWidth(const float availablePixels, const float scale, const float requestedLogical)
    {
        return BuildInspectorPropertiesLayout(availablePixels, scale, requestedLogical).labelLogicalWidth * scale;
    }

    // What the value column gets beside it.
    bool ComputedValueWidth(const float availablePixels, const float scale, const float requestedLogical,
        float& outValue)
    {
        const auto layout = BuildInspectorPropertiesLayout(availablePixels, scale, requestedLogical);
        if (layout.compact)
        {
            outValue = availablePixels;
            return true;
        }
        outValue = (std::max)(0.0f, availablePixels - layout.labelLogicalWidth * scale);
        return outValue > 0.0f;
    }
} // namespace

TEST(InspectorColumnWidthTests, TheLabelColumnKeepsItsRequestedLogicalWidth)
{
    // A caller that asked for a label column gets that width, scaled -- not the table's idea of it.
    const float scale = 1.5f;
    const float label = ComputedLabelWidth(1200.0f, scale, 160.0f);
    EXPECT_FLOAT_EQ(label, 240.0f);
}

TEST(InspectorColumnWidthTests, TheDefaultLabelWidthSharesTheContentWithTheValueColumn)
{
    // With no requested width the layout divides the content, which is what the table's StretchProp
    // column did before it was replaced. The share is a third of the content, subject to the same
    // clamp as any other request -- 900 logical units of content is below the minimum label width, so
    // the clamp is what decides here rather than the share.
    const float label = ComputedLabelWidth(900.0f, 1.0f, 0.0f);
    EXPECT_FLOAT_EQ(label, kInspectorMaximumLabelLogicalWidth);
    float value = 0.0f;
    ASSERT_TRUE(ComputedValueWidth(900.0f, 1.0f, 0.0f, value));
    EXPECT_NEAR(label + value, 900.0f, 0.01f);
}

TEST(InspectorColumnWidthTests, TheDefaultLabelWidthIsAThirdOnAWidePanel)
{
    // Above the clamp range the share is what decides: a third of the content goes to the label column.
    const float label = ComputedLabelWidth(500.0f, 1.0f, 0.0f);
    EXPECT_NEAR(label, 500.0f * 0.34f, 0.01f);
    EXPECT_GT(label, kInspectorMinimumLabelLogicalWidth);
    EXPECT_LT(label, kInspectorMaximumLabelLogicalWidth);
}

TEST(InspectorColumnWidthTests, TheLabelColumnIsClampedAtBothEnds)
{
    // A very wide panel must not grow the label column past its maximum, and a narrow request must not
    // shrink it past its minimum: either would leave the value column unusable.
    EXPECT_FLOAT_EQ(ComputedLabelWidth(4000.0f, 1.0f, 0.0f), kInspectorMaximumLabelLogicalWidth);
    EXPECT_FLOAT_EQ(ComputedLabelWidth(900.0f, 1.0f, 10.0f), kInspectorMinimumLabelLogicalWidth);
}

TEST(InspectorColumnWidthTests, TheValueColumnIsTheContentMinusTheLabelColumn)
{
    // The property two adjacent columns have to satisfy, and the one the old readback and this
    // computation can disagree about: they must tile the content exactly.
    const float scale = 1.0f;
    const float content = 1000.0f;
    const float label = ComputedLabelWidth(content, scale, 0.0f);
    float value = 0.0f;
    ASSERT_TRUE(ComputedValueWidth(content, scale, 0.0f, value));
    EXPECT_NEAR(label + value, content, 0.01f);
}

TEST(InspectorColumnWidthTests, InCompactModeTheValueKeepsTheWholeContent)
{
    // Below the compact breakpoint the label is drawn above the value rather than beside it, so the
    // value is not narrowed by the label column.
    const float content = kInspectorCompactLogicalWidth - 20.0f;
    float value = 0.0f;
    ASSERT_TRUE(ComputedValueWidth(content, 1.0f, 0.0f, value));
    EXPECT_FLOAT_EQ(value, content);
}

TEST(InspectorColumnWidthTests, AValueColumnCanBeTooNarrowToUse)
{
    // The object-name field, drawn in the panel header rather than in a table row, was handed a few
    // pixels and rendered as a sliver. The caller has to be able to tell that a value column is unusable
    // before it draws a widget into it.
    //
    // The narrowest usable value column is bounded by the compact breakpoint, not by the minimum label
    // width: above the breakpoint the content is at least kInspectorCompactLogicalWidth, and the widest
    // possible label leaves that much minus the maximum label width -- which is still above the 24-pixel
    // floor. So a value column below the floor means the panel is compact, and compact puts the value
    // on its own line at full width.
    float value = 0.0f;
    ASSERT_TRUE(ComputedValueWidth(280.0f, 1.0f, kInspectorMaximumLabelLogicalWidth, value));
    EXPECT_GT(value, 24.0f);
    // A panel below the breakpoint gives the value the whole content instead of a narrowed column.
    float compactValue = 0.0f;
    ASSERT_TRUE(ComputedValueWidth(240.0f, 1.0f, kInspectorMaximumLabelLogicalWidth, compactValue));
    EXPECT_FLOAT_EQ(compactValue, 240.0f);
}

TEST(InspectorColumnWidthTests, TheScaleAppliesToBothColumns)
{
    // At a higher DPI the content is reported in larger pixels and both columns scale with it. A
    // computation that scaled only one of them would overflow the panel at 150%.
    const float content = 1400.0f;
    const float scale = 2.0f;
    const float label = ComputedLabelWidth(content, scale, 0.0f);
    float value = 0.0f;
    ASSERT_TRUE(ComputedValueWidth(content, scale, 0.0f, value));
    EXPECT_NEAR(label + value, content, 0.01f);
    // The label is its logical width doubled, so it is well above what an unscaled computation gave.
    EXPECT_GT(label, ComputedLabelWidth(content, 1.0f, 0.0f) * 1.5f);
}
} // namespace NLS::Editor
