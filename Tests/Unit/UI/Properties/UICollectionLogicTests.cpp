#include "UI/Controls/CollectionControl.h"
#include "UI/Controls/CurveControl.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

// The collection and curve logic that used to be tested through an ImGui context.
//
// The original tests lived in CollectionControlTests and PropertyControlsTests, which built an ImGui context and
// drove real widgets -- the only way to exercise them, because the rules were inside a draw call. The widgets are
// gone with the old framework; the rules are not, and they were rebuilt as free functions in
// Runtime/UI/Controls. These are the same assertions without the window, which is the point: selection and
// reordering are logic, and logic does not need a renderer to be checked.

namespace NLS::UI
{
TEST(CollectionLogicTests, SelectionSupportsToggleAndAnchoredRanges)
{
    // The three click shapes a list has, and each one is a case a list without it gets wrong:
    // plain click replaces, ctrl-click adds or removes, shift-click selects from the anchor.
    CollectionState state;
    SelectCollectionRow(state, 2, 10, false, false);
    EXPECT_EQ(state.selection, (std::vector<size_t>{ 2 }));

    SelectCollectionRow(state, 5, 10, false, true);
    EXPECT_EQ(state.selection, (std::vector<size_t>{ 2, 3, 4, 5 }));

    SelectCollectionRow(state, 3, 10, true, false);
    EXPECT_EQ(state.selection, (std::vector<size_t>{ 2, 4, 5 }));
}

TEST(CollectionLogicTests, ASingleClickReplacesTheWholeSelection)
{
    // Without this a click on an unselected row leaves everything else selected, and the user cannot get back to
    // a one-row selection.
    CollectionState state;
    SelectCollectionRow(state, 0, 10, false, false);
    SelectCollectionRow(state, 3, 10, true, false);
    ASSERT_EQ(state.selection.size(), 2u);

    SelectCollectionRow(state, 7, 10, false, false);
    EXPECT_EQ(state.selection, (std::vector<size_t>{ 7 }));
    EXPECT_EQ(state.anchor, 7u);
}

TEST(CollectionLogicTests, AClickPastTheLastRowSelectsNothing)
{
    // A list draws padding below its content, so a click below the last row is ordinary rather than rare. Clamping
    // would select a row the user did not point at.
    CollectionState state;
    SelectCollectionRow(state, 0, 5, false, false);
    ASSERT_EQ(state.selection, (std::vector<size_t>{ 0 }));

    SelectCollectionRow(state, 7, 5, false, false);
    EXPECT_EQ(state.selection, (std::vector<size_t>{ 0 }));
    EXPECT_EQ(state.current, 0u);
}

TEST(CollectionLogicTests, TheSelectionIsAlwaysSortedAndDeduplicated)
{
    // A view that hit-tests and a host that reads the selection both assume an ordered set. An overlapping range
    // would otherwise push the same index twice.
    CollectionState state;
    SelectCollectionRow(state, 3, 10, false, false);
    SelectCollectionRow(state, 1, 10, false, true);  // range 1..3
    SelectCollectionRow(state, 5, 10, true, true);   // extend from anchor 1 to 5, overlapping 1..3

    for (size_t index = 1u; index < state.selection.size(); ++index)
        EXPECT_LT(state.selection[index - 1u], state.selection[index]);

    EXPECT_EQ(std::adjacent_find(state.selection.begin(), state.selection.end()), state.selection.end());
}

TEST(CollectionLogicTests, AToggleCreatesTheAnchorItExtendsFrom)
{
    // Ctrl-clicking a row and then shift-clicking must extend from the ctrl-clicked row, not from wherever the
    // anchor was before -- otherwise building a range over a sparse selection picks up rows the user skipped.
    CollectionState state;
    SelectCollectionRow(state, 2, 10, true, false);
    EXPECT_EQ(state.anchor, 2u);

    SelectCollectionRow(state, 6, 10, true, true);
    for (size_t index = 2u; index <= 6u; ++index)
    {
        EXPECT_NE(std::find(state.selection.begin(), state.selection.end(), index), state.selection.end())
            << "index " << index << " missing from the extended range";
    }
}

TEST(CollectionLogicTests, EveryMovePermutationKeepsEveryElementExactlyOnce)
{
    // Whatever the block, gap and count, the order must be a permutation: an element dropped or duplicated here
    // silently corrupts the user's collection, and the corruption would only show up later as missing or repeated
    // rows.
    for (size_t count = 1u; count <= 6u; ++count)
    {
        for (size_t first = 0u; first < count; ++first)
        {
            for (size_t second = first; second < count; ++second)
            {
                std::vector<size_t> block;
                block.push_back(first);
                if (second != first)
                    block.push_back(second);

                for (size_t gap = 0u; gap <= count; ++gap)
                {
                    const auto order = CollectionMoveOrder(count, block, gap);
                    if (order.empty())
                        continue;

                    ASSERT_EQ(order.size(), count);
                    std::vector<size_t> sorted = order;
                    std::sort(sorted.begin(), sorted.end());
                    for (size_t index = 0u; index < count; ++index)
                        EXPECT_EQ(sorted[index], index);
                }
            }
        }
    }
}

TEST(CollectionLogicTests, ABlockMoveLandsWhereItWasDropped)
{
    // The correction that matters: `insertion` is a gap in the ORIGINAL order, but the order no longer contains the
    // moved elements, so how many of them sat before the gap has to be subtracted. Without it a block move lands
    // short by the size of the block that preceded it.
    const size_t block[] = { 1, 3 };
    const auto movedToEnd = CollectionMoveOrder(5, block, 5);
    ASSERT_EQ(movedToEnd.size(), 5u);
    EXPECT_EQ(movedToEnd[0], 0u);
    EXPECT_EQ(movedToEnd[1], 2u);
    EXPECT_EQ(movedToEnd[2], 4u);
}

TEST(CollectionLogicTests, AnImpossibleMoveIsRefusedRatherThanRepaired)
{
    // A command naming the same index twice, or a gap past the end, is malformed. Returning a best guess would
    // reorder the user's data on a command that cannot be honoured.
    const size_t duplicate[] = { 1, 1 };
    EXPECT_TRUE(CollectionMoveOrder(5, duplicate, 2).empty());

    const size_t single[] = { 2 };
    EXPECT_TRUE(CollectionMoveOrder(5, single, 6).empty());

    // A gap equal to the count is the gap after the last element, which is legal.
    EXPECT_FALSE(CollectionMoveOrder(5, single, 5).empty());
}

TEST(CollectionLogicTests, TheCurveAtEachKeyIsThatKeysValue)
{
    CurveData curve;
    CurveKey first;
    first.time = 0.0;
    first.value[0] = 1.0f;
    CurveKey second;
    second.time = 1.0;
    second.value[0] = 3.0f;
    curve.keys.push_back(first);

    // A curve with one key has no interpolation to do, and asking it for a time it does not have must still answer
    // with the value the author set.
    EXPECT_FLOAT_EQ(EvaluateCurve(curve, 0.5), 1.0f);

    curve.keys.push_back(second);
    EXPECT_NEAR(EvaluateCurve(curve, 0.0), 1.0f, 1e-4);
    EXPECT_NEAR(EvaluateCurve(curve, 1.0), 3.0f, 1e-4);
}

TEST(CollectionLogicTests, TheViewportRoundTripsThroughBothDirections)
{
    // A key is placed with X and Y and read back with Time and Value. If the two disagreed, a key would jump away
    // from the pointer on the frame it was grabbed.
    CurveViewport view;
    view.timeMin = 0.0;
    view.timeMax = 4.0;
    view.valueMin = -1.0f;
    view.valueMax = 1.0f;

    for (const double time : { 0.0, 1.0, 2.5, 4.0 })
    {
        const float x = view.X(time, 200.0f);
        EXPECT_NEAR(view.Time(x, 200.0f), time, 1e-3) << "time " << time;
    }
    for (const float value : { -1.0f, 0.0f, 0.5f, 1.0f })
    {
        const float y = view.Y(value, 100.0f);
        EXPECT_NEAR(view.Value(y, 100.0f), value, 1e-3) << "value " << value;
    }
}

TEST(CollectionLogicTests, MovingASelectionPreservesTheGapInsideIt)
{
    // Two adjacent selected keys move together, so the gap between them does not change. Constraining each key
    // against its neighbour regardless of selection would shrink the shape as the user dragged.
    CurveData curve;
    CurveKey a;
    a.time = 0.0;
    CurveKey b;
    b.time = 1.0;
    CurveKey c;
    c.time = 3.0;
    curve.keys = { a, b, c };

    const std::size_t selection[] = { 1u };
    const double gapBefore = curve.keys[2].time - curve.keys[1].time;

    ASSERT_TRUE(MoveCurveKeys(curve, selection, 0.5, 0.0f, 0u));
    EXPECT_NEAR(curve.keys[2].time - curve.keys[1].time, gapBefore - 0.5, 1e-6);
}
} // namespace NLS::UI
