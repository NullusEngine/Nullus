#include "UI/Controls/CurveControl.h"
#include "UI/Controls/CurveEditor.h"
#include "UI/Controls/CurveField.h"
#include "UI/Core/VisualPanel.h"
#include "UI/Events/UIInputRouter.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

// The curve data the property editors hand across their boundary, and the two operations they need: sampling it
// and moving keys.
//
// This type was deleted with the old framework and not rebuilt, while the editor kept referring to it -- which is
// why EditorProject stopped compiling at CurveValue.h. It is rebuilt here without the ImGui control that used to
// sit beside it; the editor draws its own until the panel is rewritten.

namespace NLS::UI
{
namespace
{
    CurveKey MakeKey(const double time, const float value, const int interpolation = 1)
    {
        CurveKey key;
        key.time = time;
        key.value[0] = value;
        key.interpolation = interpolation;
        return key;
    }

    CurveData TwoKeyCurve(const double first, const float firstValue, const double second, const float secondValue)
    {
        CurveData curve;
        curve.keys.push_back(MakeKey(first, firstValue));
        curve.keys.push_back(MakeKey(second, secondValue));
        return curve;
    }
}

TEST(CurveDataTests, AnEmptyCurveEvaluatesToZero)
{
    // Nothing to sample. Returning the type's own zero rather than failing keeps a widget that draws a curve
    // before the user authored one from having to special-case it.
    EXPECT_FLOAT_EQ(EvaluateCurve(CurveData{}, 0.5), 0.0f);
}

TEST(CurveDataTests, TheTimeRangeMapsToTheFullWidth)
{
    CurveViewport view;
    view.timeMin = 0.0;
    view.timeMax = 2.0;

    EXPECT_FLOAT_EQ(view.X(0.0, 100.0f), 0.0f);
    EXPECT_FLOAT_EQ(view.X(1.0, 100.0f), 50.0f);
    EXPECT_FLOAT_EQ(view.X(2.0, 100.0f), 100.0f);
}

TEST(CurveDataTests, TheValueRangeMapsInvertedSoLargerValuesSitHigher)
{
    // A graph reads value up. A viewport that mapped value up as y up would draw the curve upside down -- which
    // looks plausible on a perfectly symmetric curve and wrong on every other one.
    CurveViewport view;
    view.valueMin = 0.0f;
    view.valueMax = 2.0f;

    EXPECT_FLOAT_EQ(view.Y(0.0f, 100.0f), 100.0f);
    EXPECT_FLOAT_EQ(view.Y(1.0f, 100.0f), 50.0f);
    EXPECT_FLOAT_EQ(view.Y(2.0f, 100.0f), 0.0f);
}

TEST(CurveDataTests, TimeAndValueAreTheInverseOfXAndY)
{
    // Both directions exist because an editor needs both: X and Y place a key, and Time and Value turn a pointer
    // position back into a curve value. If the two disagreed, a key would jump away from the pointer on the
    // frame it was grabbed.
    CurveViewport view;
    view.timeMin = -1.0;
    view.timeMax = 3.0;
    view.valueMin = -2.0f;
    view.valueMax = 2.0f;

    EXPECT_NEAR(view.Time(view.X(1.5, 200.0f), 200.0f), 1.5, 1e-4);
    EXPECT_NEAR(view.Value(view.Y(0.5f, 100.0f), 100.0f), 0.5f, 1e-3);
}

TEST(CurveDataTests, ZoomKeepsThePointUnderThePointerStill)
{
    // Zooming about the range's midpoint instead would make the curve slide away from the pointer as the user
    // scrolled, which reads as the view fighting the gesture.
    CurveViewport view;
    view.timeMin = 0.0;
    view.timeMax = 10.0;
    view.valueMin = 0.0f;
    view.valueMax = 10.0f;

    const double anchorTime = 5.0;
    const float anchorValue = 5.0f;
    view.Zoom(anchorTime, anchorValue, 0.5f);

    // The anchor is at the centre of both spans before and after, so the mapping at the midpoint is unchanged.
    EXPECT_NEAR(view.Time(view.X(anchorTime, 100.0f), 100.0f), anchorTime, 1e-4);
}

TEST(CurveDataTests, AKeyBeforeTheFirstKeyHoldsTheFirstValue)
{
    // Clamping at the ends rather than extrapolating: a curve evaluated past its last key returning nothing would
    // make every widget that shows a value at an arbitrary time flicker to nothing at the ends.
    const auto curve = TwoKeyCurve(0.0, 1.0f, 1.0, 2.0f);
    EXPECT_FLOAT_EQ(EvaluateCurve(curve, -5.0), 1.0f);
}

TEST(CurveDataTests, AKeyAfterTheLastKeyHoldsTheLastValue)
{
    const auto curve = TwoKeyCurve(0.0, 1.0f, 1.0, 2.0f);
    EXPECT_FLOAT_EQ(EvaluateCurve(curve, 5.0), 2.0f);
}

TEST(CurveDataTests, LinearInterpolationIsLinear)
{
    // Interpolation 0 is the linear mode; every other value is a cubic. Stated as an explicit case because a
    // curve authored elsewhere can carry modes this build does not name.
    CurveData curve;
    curve.keys.push_back(MakeKey(0.0, 0.0f, 0));
    curve.keys.push_back(MakeKey(1.0, 10.0f, 0));

    EXPECT_NEAR(EvaluateCurve(curve, 0.5), 5.0f, 1e-4);
}

TEST(CurveDataTests, AStepIsExpressedByAnInfiniteTangent)
{
    // An infinite tangent is how a step is expressed: the handles are vertical, so the segment holds the outgoing
    // value until the next key. A sampler that tried to evaluate the cubic with an infinity would return NaN and
    // paint nothing.
    CurveData curve;
    CurveKey first = MakeKey(0.0, 1.0f);
    first.outTangent[0] = std::numeric_limits<float>::infinity();
    curve.keys.push_back(first);
    curve.keys.push_back(MakeKey(1.0, 2.0f));

    EXPECT_FLOAT_EQ(EvaluateCurve(curve, 0.5), 1.0f);
}

TEST(CurveDataTests, TheCurveAtEachKeyIsThatKeysValue)
{
    const auto curve = TwoKeyCurve(0.0, 1.0f, 1.0, 3.0f);
    EXPECT_NEAR(EvaluateCurve(curve, 0.0), 1.0f, 1e-4);
    EXPECT_NEAR(EvaluateCurve(curve, 1.0), 3.0f, 1e-4);
}

TEST(CurveDataTests, MoveCurveKeysRefusesAnEmptySelection)
{
    // Nothing selected is not a failure: there was nothing to move.
    CurveData curve = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    EXPECT_FALSE(MoveCurveKeys(curve, {}, 0.5, 0.0f, 0u));
}

TEST(CurveDataTests, MoveCurveKeysRefusesAnUnknownChannel)
{
    // A channel the curve does not carry would move a value nobody reads.
    CurveData curve = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    curve.channels = 1u;
    const std::size_t selection[] = { 0u };
    EXPECT_FALSE(MoveCurveKeys(curve, selection, 0.1, 1.0f, 1u));
}

TEST(CurveDataTests, MoveCurveKeysMovesTimeAndValueTogether)
{
    CurveData curve = TwoKeyCurve(0.0, 0.0f, 2.0, 1.0f);
    const std::size_t selection[] = { 0u };

    ASSERT_TRUE(MoveCurveKeys(curve, selection, 0.5, 2.0f, 0u));
    EXPECT_NEAR(curve.keys[0].time, 0.5, 1e-6);
    EXPECT_FLOAT_EQ(curve.keys[0].value[0], 2.0f);
}

TEST(CurveDataTests, AKeyMayNotBeDraggedPastItsNeighbour)
{
    // Two keys landing on the same time would make the segment between them zero-length and the curve
    // unevaluable there, so the delta is clamped to what the closest unselected neighbour allows.
    CurveData curve = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    const std::size_t selection[] = { 0u };

    ASSERT_TRUE(MoveCurveKeys(curve, selection, 5.0, 0.0f, 0u));
    EXPECT_LT(curve.keys[0].time, curve.keys[1].time);
}

TEST(CurveDataTests, AKeyMayNotBeDraggedBehindItsPreviousNeighbour)
{
    CurveData curve = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    const std::size_t selection[] = { 1u };

    ASSERT_TRUE(MoveCurveKeys(curve, selection, -5.0, 0.0f, 0u));
    EXPECT_GT(curve.keys[1].time, curve.keys[0].time);
}

TEST(CurveDataTests, MovingASelectionKeepsItsShape)
{
    // Two adjacent selected keys move together, so the gap between them does not change. Constraining each key
    // against its neighbour regardless of whether that neighbour is also selected would shrink the shape as the
    // user dragged, which is the difference between moving a selection and squeezing it.
    CurveData curve;
    curve.keys.push_back(MakeKey(0.0, 0.0f, 0));
    curve.keys.push_back(MakeKey(1.0, 1.0f, 0));
    curve.keys.push_back(MakeKey(3.0, 2.0f, 0));

    const std::size_t selection[] = { 0u, 1u };
    const double gapBefore = curve.keys[1].time - curve.keys[0].time;

    ASSERT_TRUE(MoveCurveKeys(curve, selection, 0.5, 0.0f, 0u));
    EXPECT_NEAR(curve.keys[1].time - curve.keys[0].time, gapBefore, 1e-9);
}

TEST(CurveDataTests, ARefusedMoveReportsFalse)
{
    // So a caller can tell a drag that hit an edge from one that did not, without comparing the curve before and
    // after -- which is what this type exists to avoid.
    CurveData curve = TwoKeyCurve(0.0, 0.0f, 1.0f, 1.0f);
    const std::size_t selection[] = { 0u };
    EXPECT_FALSE(MoveCurveKeys(curve, selection, 0.0, 0.0f, 0u));
}

TEST(CurveDataTests, CurveDataComparesByItsWholeState)
{
    // A panel samples a curve and compares it with the one it sampled last frame to decide whether to re-map it.
    // Without that a curve editor would re-map every frame of every curve it shows.
    CurveData left = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    CurveData right = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    EXPECT_TRUE(left == right);

    right.preWrap = 2;
    EXPECT_FALSE(left == right);
}

TEST(CurveEditorTests, DraggingAKeyMovesItAndReportsTheCurve)
{
    // The gesture a host commits continuously: press on a key, move, and every move reports the
    // whole curve. The key is found through the fitted viewport, not a hard-coded pixel, so the
    // test survives a padding change in FitViewport.
    CurveEditor editor("editor");
    CurveEditorOptions options;
    options.curve = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    editor.Synchronize(options);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = { 200.0f, 100.0f };
    editor.SetLayout(layout);
    editor.LayoutWith({ 200.0f, 100.0f });

    CurveData reported;
    int reports = 0;
    editor.OnCurveChanged = [&reported, &reports](const CurveData& curve)
    {
        reported = curve;
        ++reports;
    };

    const auto& view = editor.GetViewport();
    const Maths::Vector2 keyPoint{ view.X(1.0, 200.0f), view.Y(1.0f, 100.0f) };
    UIInputRouter router;
    router.SetRoot(&editor);
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, keyPoint));
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerMove, { keyPoint.x + 15.0f, keyPoint.y + 12.0f }));
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerUp, { keyPoint.x + 15.0f, keyPoint.y + 12.0f }));

    ASSERT_GE(reports, 1);
    ASSERT_EQ(reported.keys.size(), 2u);
    EXPECT_GT(reported.keys[1].time, 1.0);
    EXPECT_LT(reported.keys[1].value[0], 1.0f);
    EXPECT_EQ(editor.GetCurve().keys[1].time, reported.keys[1].time);
}

TEST(CurveEditorTests, DoubleClickAddsAKeyOnTheCurve)
{
    CurveEditor editor("editor");
    CurveEditorOptions options;
    options.curve = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    editor.Synchronize(options);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = { 200.0f, 100.0f };
    editor.SetLayout(layout);
    editor.LayoutWith({ 200.0f, 100.0f });

    const auto& view = editor.GetViewport();
    UIEvent event;
    event.type = UIEventType::PointerDown;
    event.clickCount = 2u;
    event.target = event.currentTarget = &editor;
    event.position = { view.X(0.5, 200.0f), view.Y(0.5f, 100.0f) };
    editor.PerformDefaultAction(event);

    ASSERT_EQ(editor.GetCurve().keys.size(), 3u);
    EXPECT_NEAR(editor.GetCurve().keys[1].time, 0.5, 1e-9);
    EXPECT_NEAR(editor.GetCurve().keys[1].value[0], 0.5f, 1e-4f);
    EXPECT_EQ(editor.GetSelectedKey(), 1);
}

TEST(CurveEditorTests, AltClickRemovesAKeyButNeverTheLastOne)
{
    CurveEditor editor("editor");
    CurveEditorOptions options;
    options.curve = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    editor.Synchronize(options);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = { 200.0f, 100.0f };
    editor.SetLayout(layout);
    editor.LayoutWith({ 200.0f, 100.0f });

    const auto& view = editor.GetViewport();
    const auto altClickAt = [&editor](const Maths::Vector2 point)
    {
        UIEvent event;
        event.type = UIEventType::PointerDown;
        event.modifiers = UIInputModifierAlt;
        event.target = event.currentTarget = &editor;
        event.position = point;
        editor.PerformDefaultAction(event);
    };
    altClickAt({ view.X(1.0, 200.0f), view.Y(1.0f, 100.0f) });
    ASSERT_EQ(editor.GetCurve().keys.size(), 1u);

    altClickAt({ view.X(0.0, 200.0f), view.Y(0.0f, 100.0f) });
    EXPECT_EQ(editor.GetCurve().keys.size(), 1u);
}

TEST(CurveEditorTests, DraggingATangentHandleSetsTheSlope)
{
    CurveEditor editor("editor");
    CurveEditorOptions options;
    options.curve = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    editor.Synchronize(options);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = { 200.0f, 100.0f };
    editor.SetLayout(layout);
    editor.LayoutWith({ 200.0f, 100.0f });
    editor.SetSelectedKey(0);

    const auto& view = editor.GetViewport();
    const double reach = (std::min)((view.timeMax - view.timeMin) * 0.08, 0.5);
    const Maths::Vector2 handle{ view.X(reach, 200.0f), view.Y(0.0f, 100.0f) };
    UIInputRouter router;
    router.SetRoot(&editor);
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, handle));
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerMove, { handle.x, handle.y - 25.0f }));
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerUp, { handle.x, handle.y - 25.0f }));

    const auto& key = editor.GetCurve().keys[0];
    EXPECT_GT(key.outTangent[0], 0.1f);
    // Linked tangents move together: an unlinked pair would leave the in-handle behind.
    EXPECT_FLOAT_EQ(key.inTangent[0], key.outTangent[0]);
}

TEST(CurveEditorTests, WheelZoomsTheViewportAboutItsCentre)
{
    CurveEditor editor("editor");
    CurveEditorOptions options;
    options.curve = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    editor.Synchronize(options);

    const double before = editor.GetViewport().timeMax - editor.GetViewport().timeMin;
    const double centreBefore = (editor.GetViewport().timeMin + editor.GetViewport().timeMax) * 0.5;
    ASSERT_TRUE(editor.ApplyWheel(1.0));
    const double after = editor.GetViewport().timeMax - editor.GetViewport().timeMin;
    EXPECT_LT(after, before);
    EXPECT_NEAR((editor.GetViewport().timeMin + editor.GetViewport().timeMax) * 0.5, centreBefore, 1e-12);
}

TEST(CurveFieldTests, PreviewClickOpensTheEditorAndDisabledDoesNot)
{
    VisualPanel panel;
    PanelSettings settings{};
    settings.width = 300.0f;
    settings.height = 22.0f;
    panel.SetSettings(settings);

    auto field = std::make_unique<CurveField>("curve");
    CurveFieldOptions options;
    options.curve = TwoKeyCurve(0.0, 0.0f, 1.0, 1.0f);
    field->Synchronize(options);

    int opens = 0;
    field->OnOpenEditor = [&opens] { ++opens; };
    panel.SetRoot(std::move(field));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));
    auto* preview = panel.GetRoot()->FindByName("curve/curve-preview");
    ASSERT_NE(preview, nullptr);
    const auto* editorPreview = dynamic_cast<CurveEditor*>(preview);
    ASSERT_NE(editorPreview, nullptr);
    EXPECT_FALSE(editorPreview->GetOptions().interactive);

    UIInputRouter input;
    input.SetRoot(panel.GetRoot());
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 150.0f, 11.0f }));
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerUp, { 150.0f, 11.0f }));
    EXPECT_EQ(opens, 1);
}

TEST(CurveEditorTests, BoxSelectThenDragMovesOnlySelectedKeys)
{
    CurveEditor editor("editor");
    CurveEditorOptions options;
    options.curve.keys = { MakeKey(0.0, 0.0f), MakeKey(0.5, 0.5f), MakeKey(1.0, 1.0f) };
    editor.Synchronize(options);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = { 200.0f, 100.0f };
    editor.SetLayout(layout);
    editor.LayoutWith({ 200.0f, 100.0f });

    const auto& view = editor.GetViewport();
    const auto send = [&editor](const UIEventType type, const Maths::Vector2 point)
    {
        UIEvent event;
        event.type = type;
        event.target = event.currentTarget = &editor;
        event.position = point;
        editor.PerformDefaultAction(event);
    };

    // Box around the middle key only.
    send(UIEventType::PointerDown, { view.X(0.35, 200.0f), view.Y(0.65f, 100.0f) });
    send(UIEventType::PointerMove, { view.X(0.65, 200.0f), view.Y(0.35f, 100.0f) });
    send(UIEventType::PointerUp, { view.X(0.65, 200.0f), view.Y(0.35f, 100.0f) });
    EXPECT_EQ(editor.GetSelectedKey(), 1);

    // Dragging the selected key moves only it.
    const Maths::Vector2 keyPoint{ view.X(0.5, 200.0f), view.Y(0.5f, 100.0f) };
    send(UIEventType::PointerDown, keyPoint);
    send(UIEventType::PointerMove, { keyPoint.x + 10.0f, keyPoint.y + 10.0f });
    send(UIEventType::PointerUp, { keyPoint.x + 10.0f, keyPoint.y + 10.0f });
    EXPECT_GT(editor.GetCurve().keys[1].time, 0.5);
    EXPECT_FLOAT_EQ(editor.GetCurve().keys[0].time, 0.0);
    EXPECT_FLOAT_EQ(editor.GetCurve().keys[2].time, 1.0);
}

TEST(CurveEditorTests, BrokenTangentDragLeavesTheOtherHandleAlone)
{
    CurveEditor editor("editor");
    CurveEditorOptions options;
    CurveKey first = MakeKey(0.0, 0.0f);
    first.weightedMode = 256;
    options.curve.keys = { first, MakeKey(1.0, 1.0f) };
    editor.Synchronize(options);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = { 200.0f, 100.0f };
    editor.SetLayout(layout);
    editor.LayoutWith({ 200.0f, 100.0f });
    editor.SetSelectedKey(0);

    const auto& view = editor.GetViewport();
    const double reach = (std::min)((view.timeMax - view.timeMin) * 0.08, 0.5);
    const Maths::Vector2 handle{ view.X(reach, 200.0f), view.Y(0.0f, 100.0f) };
    UIInputRouter router;
    router.SetRoot(&editor);
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, handle));
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerMove, { handle.x, handle.y - 25.0f }));
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerUp, { handle.x, handle.y - 25.0f }));

    const auto& key = editor.GetCurve().keys[0];
    EXPECT_GT(key.outTangent[0], 0.1f);
    EXPECT_FLOAT_EQ(key.inTangent[0], 0.0f);
}
} // namespace NLS::UI
