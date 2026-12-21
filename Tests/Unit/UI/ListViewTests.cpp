#include "UI/Controls/ListView.h"
#include "UI/Layout/UISelectionRange.h"

#include <gtest/gtest.h>

// A list's selection state machine, tested without a pointer or a font.
//
// A list is where selection semantics live, and those rules are what a host should not
// be re-implementing. The cases that matter are the ones users notice immediately when
// they are wrong:
//
//   - a plain click replaces the selection,
//   - ctrl-click adds and removes without touching the rest,
//   - shift-click extends from the anchor and keeps referring to that same anchor when
//     repeated,
//   - repeated shift-clicks contract as well as expand, instead of only ever growing,
//   - a separator inside a range is skipped rather than breaking the range,
//   - a single-selection list collapses every mode to a replace.
//
// Plus the separation the host draws from: the selected set and the active row are not
// the same thing, because a host paints two different highlights.

namespace NLS::UI
{
namespace
{
TEST(UISelectionRangeTests, ResolvesValuesAndIndicesWithOneHalfOpenPolicy)
{
    const auto byIndex = MakeSelectionRange(5u, 4u, 2u);
    ASSERT_TRUE(byIndex);
    EXPECT_EQ(byIndex->first, 2u);
    EXPECT_EQ(byIndex->end, 5u);

    const std::vector<uint64_t> rows{10u, 20u, 30u, 40u};
    const auto byValue = FindSelectionRange(rows, 40u, 20u);
    ASSERT_TRUE(byValue);
    EXPECT_EQ(byValue->first, 1u);
    EXPECT_EQ(byValue->end, 4u);
    EXPECT_FALSE(FindSelectionRange(rows, 40u, 99u));
}

    // A model whose rows can include separators and disabled entries, so the tests can
    // cover the two cases that make navigation interesting.
    class FixedListModel final : public ListModel
    {
    public:
        struct RowSpec
        {
            std::string text;
            bool separator = false;
            bool disabled = false;
        };

        explicit FixedListModel(std::vector<RowSpec> rows) : m_rows(std::move(rows)) {}

        [[nodiscard]] uint32_t GetRowCount() const override
        {
            return static_cast<uint32_t>(m_rows.size());
        }

        void GetRow(uint32_t index, ListRow& out) const override
        {
            if (index >= m_rows.size())
                return;
            out.rowId = static_cast<uint64_t>(index) + 1u;
            out.text = m_rows[index].text;
            out.isSeparator = m_rows[index].separator;
            out.disabled = m_rows[index].disabled;
            out.selectable = !m_rows[index].separator && !m_rows[index].disabled;
        }

        // A plain list of selectable rows, which most tests want.
        static FixedListModel Plain(uint32_t count)
        {
            std::vector<RowSpec> rows;
            for (uint32_t index = 0; index < count; ++index)
                rows.push_back({ "row" + std::to_string(index), false, false });
            return FixedListModel(std::move(rows));
        }

    private:
        std::vector<RowSpec> m_rows;
    };

    ListViewSettings MakeSettings(float width = 400.0f, float height = 220.0f, float rowHeight = 22.0f)
    {
        ListViewSettings settings{};
        settings.width = width;
        settings.height = height;
        settings.rowHeight = rowHeight;
        return settings;
    }
} // namespace

// ---- Selection modes -------------------------------------------------------

TEST(ListViewTests, APlainClickReplacesTheSelection)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    ASSERT_TRUE(list.SelectIndex(2u));
    EXPECT_EQ(list.GetSelectedCount(), 1u);
    EXPECT_TRUE(list.IsRowSelected(3u));

    ASSERT_TRUE(list.SelectIndex(5u));
    // Replacing, not accumulating: a second plain click must not leave the first row
    // selected.
    EXPECT_EQ(list.GetSelectedCount(), 1u);
    EXPECT_TRUE(list.IsRowSelected(6u));
    EXPECT_FALSE(list.IsRowSelected(3u));
}

TEST(ListViewTests, ACtrlClickAddsAndRemovesWithoutTouchingTheRest)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    ListViewSettings settings = MakeSettings();
    settings.allowMultiSelection = true;
    list.SetSettings(settings);

    // Row ids are index + 1, so index 0 selects id 1 and the toggles act on ids 2 and 5.
    ASSERT_TRUE(list.SelectIndex(0u));
    ASSERT_TRUE(list.SelectRow(2u, EListSelectionMode::Toggle));
    ASSERT_TRUE(list.SelectRow(6u, EListSelectionMode::Toggle));
    EXPECT_EQ(list.GetSelectedCount(), 3u);

    // Toggling an already-selected row removes only that one.
    ASSERT_TRUE(list.SelectRow(2u, EListSelectionMode::Toggle));
    EXPECT_EQ(list.GetSelectedCount(), 2u);
    EXPECT_TRUE(list.IsRowSelected(1u));
    EXPECT_FALSE(list.IsRowSelected(2u));
    EXPECT_TRUE(list.IsRowSelected(6u));
}

TEST(ListViewTests, AShiftClickExtendsFromTheAnchorAndTogglesWithinIt)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    ListViewSettings settings = MakeSettings();
    settings.allowMultiSelection = true;
    list.SetSettings(settings);

    // Anchor at row 2 (id 3).
    ASSERT_TRUE(list.SelectIndex(2u));
    // Extend to row 6 (id 7): rows 3..7 selected.
    ASSERT_TRUE(list.SelectIndex(6u, EListSelectionMode::Range));
    EXPECT_EQ(list.GetSelectedCount(), 5u);
    EXPECT_TRUE(list.IsRowSelected(3u));
    EXPECT_TRUE(list.IsRowSelected(7u));

    // Extend backwards to row 1 (id 2): the range contracts, because the anchor stayed
    // where the plain click put it rather than moving to the last shift target.
    ASSERT_TRUE(list.SelectIndex(1u, EListSelectionMode::Range));
    EXPECT_EQ(list.GetSelectedCount(), 2u);
    EXPECT_TRUE(list.IsRowSelected(3u));
    EXPECT_TRUE(list.IsRowSelected(2u));
    EXPECT_FALSE(list.IsRowSelected(7u));
}

TEST(ListViewTests, AShiftClickWithNoAnchorBehavesAsAPlainSelection)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    ListViewSettings settings = MakeSettings();
    settings.allowMultiSelection = true;
    list.SetSettings(settings);

    // Nothing was clicked yet, so there is no anchor to extend from. The first gesture
    // must land on the row itself rather than selecting an arbitrary range.
    ASSERT_TRUE(list.SelectIndex(4u, EListSelectionMode::Range));
    EXPECT_EQ(list.GetSelectedCount(), 1u);
    EXPECT_TRUE(list.IsRowSelected(5u));
}

TEST(ListViewTests, ASingleSelectionListCollapsesEveryModeToReplace)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    ASSERT_TRUE(list.SelectIndex(1u));
    // Multi-selection is off, so a toggle cannot add: the list cannot represent two
    // selected rows, and pretending otherwise would leave it in an invalid state.
    // SelectRow takes a row id, which the fixture makes index + 1.
    ASSERT_TRUE(list.SelectRow(4u, EListSelectionMode::Toggle));
    EXPECT_EQ(list.GetSelectedCount(), 1u);
    EXPECT_TRUE(list.IsRowSelected(4u));
    EXPECT_FALSE(list.IsRowSelected(2u));

    ASSERT_TRUE(list.SelectIndex(5u, EListSelectionMode::Range));
    EXPECT_EQ(list.GetSelectedCount(), 1u);
}

TEST(ListViewTests, SelectAllRefusesWhenMultiSelectionIsOff)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    // A single-selection list cannot represent "everything selected", so this reports
    // refusal rather than silently selecting one row.
    EXPECT_FALSE(list.SelectAll());
    EXPECT_EQ(list.GetSelectedCount(), 0u);
}

TEST(ListViewTests, SelectAllPicksEverySelectableRow)
{
    ListView list;
    FixedListModel model({ { "a" }, { "b" }, { "sep", true }, { "c" }, { "d", false, true } });
    list.SetModel(&model);
    ListViewSettings settings = MakeSettings();
    settings.allowMultiSelection = true;
    list.SetSettings(settings);

    ASSERT_TRUE(list.SelectAll());
    // The separator and the disabled row are not selected, but they still occupy slots.
    EXPECT_EQ(list.GetSelectedCount(), 3u);
    EXPECT_FALSE(list.IsRowSelected(3u)); // separator
    EXPECT_FALSE(list.IsRowSelected(5u)); // disabled
}

// ---- Active row versus selection ------------------------------------------

TEST(ListViewTests, TheActiveRowSurvivesClearingTheSelection)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    ASSERT_TRUE(list.SelectIndex(3u));
    ASSERT_TRUE(list.GetActiveRow().has_value());
    EXPECT_EQ(*list.GetActiveRow(), 4u);

    list.ClearSelection();
    // Focus and selection are different things: a host may want a focused list with
    // nothing picked, and the user is still "at" the row they reached.
    EXPECT_EQ(list.GetSelectedCount(), 0u);
    ASSERT_TRUE(list.GetActiveRow().has_value());
    EXPECT_EQ(*list.GetActiveRow(), 4u);
}

TEST(ListViewTests, ClearActiveDropsTheActiveRowToo)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    ASSERT_TRUE(list.SelectIndex(3u));
    list.ClearActive();
    EXPECT_FALSE(list.GetActiveRow().has_value());
}

// ---- Keyboard navigation ---------------------------------------------------

TEST(ListViewTests, SteppingMovesTheActiveRowAndSelectsIt)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    ASSERT_TRUE(list.SelectIndex(2u));
    ASSERT_TRUE(list.StepActive(1));
    EXPECT_EQ(*list.GetActiveRow(), 4u);
    EXPECT_TRUE(list.IsRowSelected(4u));
    EXPECT_FALSE(list.IsRowSelected(3u));
}

TEST(ListViewTests, SteppingWithNoActiveRowLandsOnTheFirstOrLastRow)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    // A list nobody has clicked: a downward step starts at the top, an upward one at the
    // bottom. Returning false here would make arrow keys do nothing until a click.
    ASSERT_TRUE(list.StepActive(1));
    EXPECT_EQ(*list.GetActiveRow(), 1u);

    list.ClearActive();
    ASSERT_TRUE(list.StepActive(-1));
    EXPECT_EQ(*list.GetActiveRow(), 10u);
}

TEST(ListViewTests, SteppingSkipsSeparatorsAndDisabledRows)
{
    ListView list;
    FixedListModel model({ { "a" }, { "sep", true }, { "b", false, true }, { "c" } });
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    ASSERT_TRUE(list.SelectIndex(0u));
    ASSERT_TRUE(list.StepActive(1));
    // Rows 1 and 2 are unusable; the step lands on row 3.
    EXPECT_EQ(*list.GetActiveRow(), 4u);
}

TEST(ListViewTests, SteppingPastTheEndReportsNoChange)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(3u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    ASSERT_TRUE(list.MoveActiveToEdge(true, false));
    EXPECT_EQ(*list.GetActiveRow(), 3u);
    // Already at the last row: the step must not wrap around, because wrapping in a list
    // makes the user lose their place.
    EXPECT_FALSE(list.StepActive(1));
}

TEST(ListViewTests, ExtendingAKeyboardStepSelectsTheRange)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    ListViewSettings settings = MakeSettings();
    settings.allowMultiSelection = true;
    list.SetSettings(settings);

    ASSERT_TRUE(list.SelectIndex(2u));
    ASSERT_TRUE(list.StepActive(1, true));
    ASSERT_TRUE(list.StepActive(1, true));
    // Shift-arrow from row 2: rows 2..4 are selected, anchored where the selection landed.
    EXPECT_EQ(list.GetSelectedCount(), 3u);
    EXPECT_TRUE(list.IsRowSelected(3u));
    EXPECT_TRUE(list.IsRowSelected(5u));
}

TEST(ListViewTests, HomeAndEndMoveToTheSelectableEdges)
{
    ListView list;
    FixedListModel model({ { "sep", true }, { "a" }, { "b" }, { "sep2", true } });
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    ASSERT_TRUE(list.MoveActiveToEdge(false, false));
    // The first row is a separator, so Home lands on the first usable row.
    EXPECT_EQ(*list.GetActiveRow(), 2u);

    ASSERT_TRUE(list.MoveActiveToEdge(true, false));
    EXPECT_EQ(*list.GetActiveRow(), 3u);
}

TEST(ListViewTests, KeyboardNavigationCanBeTurnedOffByTheHost)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    ListViewSettings settings = MakeSettings();
    settings.keyboardNavigation = false;
    list.SetSettings(settings);

    // A host that forwards keys itself does its own stepping; the list must not move
    // underneath it.
    EXPECT_FALSE(list.StepActive(1));
    EXPECT_FALSE(list.MoveActiveToEdge(true, false));
}

// ---- Virtualisation -------------------------------------------------------

TEST(ListViewTests, OnlyVisibleRowsBecomeElements)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(100000u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));

    list.BuildFrame();
    ASSERT_NE(list.GetRoot(), nullptr);

    const auto* body = list.GetRoot()->GetChildren().empty() ? nullptr
        : list.GetRoot()->GetChildren().front().get();
    ASSERT_NE(body, nullptr);
    // Ten rows fit in a 220px window. Anything near 100k means the virtualisation
    // regressed, and the assertion catches it without timing anything.
    EXPECT_LT(body->GetChildren().size(), 20u);
}

TEST(ListViewTests, FractionalScrollIncludesBothPartiallyVisibleRowsWithoutOverscan)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(100u);
    list.SetModel(&model);
    auto settings = MakeSettings(400.0f, 44.0f, 22.0f);
    settings.overscanRows = 0u;
    list.SetSettings(settings);
    list.SetScrollOffset(23.0f);
    ListViewFrameStats stats;
    (void)list.BuildFrame(&stats);
    EXPECT_EQ(stats.firstVisibleRow, 1u);
    EXPECT_EQ(stats.lastVisibleRow, 3u);
    EXPECT_EQ(stats.rowsBuilt, 3u);
}

TEST(ListViewTests, ScrollingAdvancesTheVisibleWindow)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(1000u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));

    list.BuildFrame();
    EXPECT_EQ(list.GetFirstVisibleRow(), 0u);

    list.SetScrollOffset(220.0f);
    list.BuildFrame();
    EXPECT_EQ(list.GetFirstVisibleRow(), 10u);
}

TEST(ListViewTests, ScrollRangeAndClampingFollowTheRowCount)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));

    const float expected = (10.0f * 22.0f) - 220.0f;
    EXPECT_NEAR(list.GetScrollRange(), expected, 0.5f);

    list.SetScrollOffset(999999.0f);
    EXPECT_LE(list.GetScrollOffset(), list.GetScrollRange() + 0.01f);
    list.SetScrollOffset(-100.0f);
    EXPECT_FLOAT_EQ(list.GetScrollOffset(), 0.0f);
}

TEST(ListViewTests, RevealRowScrollsToARowOutsideTheWindow)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(100u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings(400.0f, 100.0f, 20.0f));

    ASSERT_TRUE(list.RevealRow(60u));
    EXPECT_GT(list.GetScrollOffset(), 0.0f);

    const auto index = list.GetIndexOfRow(60u);
    ASSERT_TRUE(index.has_value());
    const float rowTop = static_cast<float>(*index) * 20.0f;
    EXPECT_GE(rowTop, list.GetScrollOffset() - 0.01f);
    EXPECT_LE(rowTop + 20.0f, list.GetScrollOffset() + 100.0f + 0.01f);
}

// ---- Degenerate inputs ----------------------------------------------------

TEST(ListViewTests, BuildFrameWithoutAModelOrSizeReturnsNull)
{
    ListView list;
    EXPECT_EQ(list.BuildFrame(), nullptr);

    FixedListModel model = FixedListModel::Plain(5u);
    list.SetModel(&model);
    EXPECT_EQ(list.BuildFrame(), nullptr);
}

TEST(ListViewTests, AZeroSizedViewportBuildsNothing)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings(0.0f, 0.0f));

    EXPECT_EQ(list.BuildFrame(), nullptr);
    EXPECT_FLOAT_EQ(list.GetScrollRange(), 0.0f);
}

TEST(ListViewTests, AnEmptyModelBuildsAnEmptyBody)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(0u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    ASSERT_NE(list.BuildFrame(), nullptr);
    const auto* body = list.GetRoot()->GetChildren().empty() ? nullptr
        : list.GetRoot()->GetChildren().front().get();
    ASSERT_NE(body, nullptr);
    EXPECT_TRUE(body->GetChildren().empty());
}

TEST(ListViewTests, SelectingAMissingOrUnusableRowReportsNoChange)
{
    ListView list;
    FixedListModel model({ { "a" }, { "sep", true }, { "dis", false, true } });
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    // A separator and a disabled row cannot be selected, and an id that is not in the
    // model is not a row at all.
    EXPECT_FALSE(list.SelectRow(2u));
    EXPECT_FALSE(list.SelectRow(3u));
    EXPECT_FALSE(list.SelectRow(999u));
    EXPECT_EQ(list.GetSelectedCount(), 0u);
}

TEST(ListViewTests, ReplacingTheModelClearsSelectionAndActiveRow)
{
    ListView list;
    FixedListModel first = FixedListModel::Plain(10u);
    list.SetModel(&first);
    list.SetSettings(MakeSettings());
    ASSERT_TRUE(list.SelectIndex(3u));

    FixedListModel second = FixedListModel::Plain(10u);
    list.SetModel(&second);
    // The ids referred to rows of the previous model; keeping them would highlight an
    // unrelated row in the new one.
    EXPECT_EQ(list.GetSelectedCount(), 0u);
    EXPECT_FALSE(list.GetActiveRow().has_value());
}

TEST(ListViewTests, RevisionAdvancesWhenTheSelectionChanges)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);
    list.SetSettings(MakeSettings());

    const uint64_t before = list.GetRevision();
    ASSERT_TRUE(list.SelectIndex(2u));
    EXPECT_GT(list.GetRevision(), before);
}

TEST(ListViewTests, RowIdsMapToIndicesBothWays)
{
    ListView list;
    FixedListModel model = FixedListModel::Plain(10u);
    list.SetModel(&model);

    // The fixture makes id = index + 1, so the mapping is checkable directly.
    EXPECT_EQ(list.GetRowIdAt(4u).value(), 5u);
    EXPECT_EQ(list.GetIndexOfRow(5u).value(), 4u);
    EXPECT_FALSE(list.GetRowIdAt(99u).has_value());
    EXPECT_FALSE(list.GetIndexOfRow(999u).has_value());
}
} // namespace NLS::UI
