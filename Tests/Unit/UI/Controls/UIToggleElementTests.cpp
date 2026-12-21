#include "UI/Controls/Toggle.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Styling/UIStyleSheet.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>

// What a toggle gained when it became an element.
//
// The gesture rules are already covered by the ToggleTests beside this file -- synchronising, flipping on a completed
// press, not flipping on a release outside, sliding back on, keyboard activation, disabled, cancelled. Those are
// ButtonController's rules and they did not change.
//
// What changed is that a toggle is now a node: it holds its own value, it decides its own size, it paints its own
// mark, and its own dispatch decides what a click means. Those are the four things tested here.

namespace NLS::UI
{
namespace
{
    UIEvent MakeClick(UIElement& target)
    {
        UIEvent click;
        click.type = UIEventType::Click;
        click.phase = UIEventPhase::Target;
        click.target = &target;
        click.currentTarget = &target;
        return click;
    }
}

TEST(ToggleElementTests, AToggleIsAnElementInTheTree)
{
    // A toggle could not be added to a tree before: it was a controller beside a separate element that carried the
    // type tag. Now it is the node.
    auto toggle = std::make_unique<Toggle>("agree");
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    root->AddChild(std::move(toggle));

    ASSERT_EQ(root->GetChildren().size(), 1u);
    EXPECT_NE(dynamic_cast<Toggle*>(root->GetChildren()[0].get()), nullptr);
}

TEST(ToggleElementTests, AToggleHasASquareIntrinsicSize)
{
    // A checkbox dropped into a row with no size still has to be a checkbox rather than a strip the width of the row.
    // Before, the size came from a `textLike` list in UIElement::Measure, and a toggle was not on it -- which meant
    // it fell through to "take the space available".
    Toggle toggle;
    const auto size = toggle.Measure({ 400.0f, 40.0f });

    EXPECT_GT(size.x, 0.0f);
    EXPECT_NEAR(size.x, size.y, 1.0f);
    EXPECT_LT(size.x, 400.0f);
}

TEST(ToggleElementTests, SetOnReportsWhetherAnythingChanged)
{
    // A host that writes the value every frame -- a binding pushing into the control -- is the ordinary case. Making
    // that a change every time would repaint for a value that never moved.
    Toggle toggle;
    EXPECT_TRUE(toggle.SetOn(true));
    EXPECT_FALSE(toggle.SetOn(true));
    EXPECT_TRUE(toggle.IsOn());
    EXPECT_TRUE(toggle.SetOn(false));
}

TEST(ToggleElementTests, CheckedStyleStateFollowsTheControlValue)
{
    Toggle toggle;
    UIElement& element = toggle;
    constexpr auto checked = static_cast<uint32_t>(UIStyleState::Checked);
    EXPECT_EQ(element.GetStateMask() & checked, 0u);
    ASSERT_TRUE(element.SetChecked(true));
    EXPECT_EQ(element.GetStateMask() & checked, checked);
    ASSERT_TRUE(toggle.SetOn(false));
    EXPECT_EQ(element.GetStateMask() & checked, 0u);
}

TEST(ToggleElementTests, AClickThroughTheElementFlipsTheValue)
{
    // The join: a click arrives as an event, the element decides it means "flip", and the value moves.
    Toggle toggle;
    ASSERT_FALSE(toggle.IsOn());

    UIEvent click = MakeClick(toggle);
    toggle.PerformDefaultAction(click);

    EXPECT_TRUE(toggle.IsOn());
    EXPECT_TRUE(click.consumed);
}

TEST(ToggleElementTests, AClickReportsTheNewValue)
{
    // A toggle's value is what a host binds to, so a click that flips it has to report ValueChanged and not only
    // Click. A host subscribed to Click alone would learn it was pressed but not what it now is.
    Toggle toggle;
    int32_t valueChanges = 0;
    toggle.AddEventListener(UIEventType::ValueChanged,
        [&valueChanges](UIEvent&) { ++valueChanges; });

    UIEvent click = MakeClick(toggle);
    toggle.PerformDefaultAction(click);

    EXPECT_EQ(valueChanges, 1);
}

TEST(ToggleElementTests, KeyboardActivationHonoursClickCancellationAndReportsOneChange)
{
    Toggle toggle;
    int clicks = 0;
    int changes = 0;
    toggle.AddEventListener(UIEventType::Click, [&clicks](UIEvent& event)
                            {
        if (++clicks == 1)
            event.PreventDefault(); });
    toggle.AddEventListener(UIEventType::ValueChanged, [&changes](UIEvent&)
                            { ++changes; });
    const auto submit = [&toggle]
    {
        UIEvent event;
        event.type = UIEventType::Submit;
        toggle.PerformDefaultAction(event);
    };

    submit();
    EXPECT_FALSE(toggle.IsOn());
    EXPECT_EQ(changes, 0);
    submit();
    EXPECT_TRUE(toggle.IsOn());
    EXPECT_EQ(clicks, 2);
    EXPECT_EQ(changes, 1);
    ToggleOptions options;
    options.control.readOnly = true;
    toggle.Synchronize(options);
    submit();
    EXPECT_FALSE(toggle.IsOn());
    EXPECT_EQ(changes, 1);
    EXPECT_EQ(clicks, 2);
}

TEST(ToggleElementTests, RowLayoutRetainsItsMarkOptions)
{
    Toggle toggle;
    ToggleOptions options;
    options.isOn = true;
    options.rowLayout = true;
    options.markSide = 14.0f;
    options.markPadding = 6.0f;
    (void)toggle.Synchronize(options);

    EXPECT_TRUE(toggle.GetOptions().rowLayout);
    EXPECT_FLOAT_EQ(toggle.GetOptions().markSide, 14.0f);
    EXPECT_FLOAT_EQ(toggle.GetOptions().markPadding, 6.0f);
    EXPECT_TRUE(toggle.IsOn());
}

TEST(ToggleElementTests, RowLayoutPaintsTheMarkAtTheLeadingEdge)
{
    auto toggle = std::make_unique<Toggle>("row");
    ToggleOptions options;
    options.isOn = true;
    options.rowLayout = true;
    options.markSide = 14.0f;
    options.markPadding = 6.0f;
    (void)toggle->Synchronize(options);

    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.size = { 200.0f, 20.0f };
    toggle->SetLayout(layout);

    UIDrawSnapshot snapshot;
    VisualPanel panel;
    PanelSettings settings{};
    settings.width = 220.0f;
    settings.height = 40.0f;
    panel.SetSettings(settings);
    panel.SetRoot(std::move(toggle));
    (void)panel.BuildFrame(snapshot);

    ASSERT_FALSE(snapshot.vertices.empty());
    float maxX = 0.0f;
    for (const auto& vertex : snapshot.vertices)
        maxX = (std::max)(maxX, vertex.position[0]);
    // The row is 200 wide, but a row toggle paints only its 14px leading mark at x=6.
    EXPECT_LE(maxX, 21.0f);
}

TEST(ToggleElementTests, TheMarkIsDrawnOnlyWhenTheToggleIsOn)
{
    // The value decides what is painted, which is the whole reason a toggle is not a button with a mode flag: the
    // appearance follows the element's own value.
    //
    // Driven through VisualPanel rather than by calling BuildDrawSnapshot directly, because the element's rectangle is
    // the layout's to decide: a snapshot built without a layout has every rect at zero and paints nothing, which is
    // what a direct call would have measured.
    const auto quadsFor = [](const bool on)
    {
        auto toggle = std::make_unique<Toggle>("toggle");
        toggle->SetOn(on);
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.size = { 20.0f, 20.0f };
        toggle->SetLayout(layout);

        NLS::UI::UIDrawSnapshot snapshot;
        VisualPanel panel;
        PanelSettings settings{};
        settings.width = 40.0f;
        settings.height = 40.0f;
        panel.SetSettings(settings);
        panel.SetRoot(std::move(toggle));
        (void)panel.BuildFrame(snapshot);
        return snapshot;
    };

    // On paints the box plus the two strokes; off paints only the box. Comparing the two snapshots rather than a
    // hard-coded count keeps the test from breaking when the box's own geometry changes.
    const auto offSnapshot = quadsFor(false);
    const auto onSnapshot = quadsFor(true);
    EXPECT_GT(onSnapshot.indices.size(), offSnapshot.indices.size());
}
TEST(ToggleElementTests, APlainContainerDoesNotFlipAnything)
{
    // The extension seam's other half: clicking a container is a click on a container. Without that, every element
    // would be a toggle.
    UIElement container(UIElementType::Panel, "container");
    UIEvent click = MakeClick(container);

    container.PerformDefaultAction(click);

    EXPECT_FALSE(click.consumed);
}

namespace
{
    UIDrawSnapshot PaintToggle(const ToggleOptions& options)
    {
        auto toggle = std::make_unique<Toggle>("toggle");
        toggle->Synchronize(options);
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.size = { 20.0f, 20.0f };
        toggle->SetLayout(layout);

        UIDrawSnapshot snapshot;
        VisualPanel panel;
        PanelSettings settings{};
        settings.width = 20.0f;
        settings.height = 20.0f;
        panel.SetSettings(settings);
        panel.SetRoot(std::move(toggle));
        (void)panel.BuildFrame(snapshot);
        return snapshot;
    }

    struct BatchBounds
    {
        float minX = 0.0f;
        float minY = 0.0f;
        float maxX = 0.0f;
        float maxY = 0.0f;
    };

    BatchBounds BoundsOf(const UIDrawSnapshot& snapshot, const UIDrawBatch& batch)
    {
        BatchBounds bounds;
        const auto& first = snapshot.vertices[batch.firstVertex];
        bounds.minX = bounds.maxX = first.position[0];
        bounds.minY = bounds.maxY = first.position[1];
        for (uint32_t index = 1u; index < batch.vertexCount; ++index)
        {
            const auto& vertex = snapshot.vertices[batch.firstVertex + index];
            bounds.minX = (std::min)(bounds.minX, vertex.position[0]);
            bounds.maxX = (std::max)(bounds.maxX, vertex.position[0]);
            bounds.minY = (std::min)(bounds.minY, vertex.position[1]);
            bounds.maxY = (std::max)(bounds.maxY, vertex.position[1]);
        }
        return bounds;
    }
}

TEST(ToggleElementTests, TheCheckBoxColourDoesNotChangeWhenOn)
{
    // The checkbox skin draws the same box on and off; only the tick appears. The box fill is
    // the inner rounded fan, so its colour must match between states and must not be the toggled
    // button blue the appearance carries for sticky buttons.
    ToggleOptions off;
    ToggleOptions on;
    on.isOn = true;
    const auto offSnapshot = PaintToggle(off);
    const auto onSnapshot = PaintToggle(on);

    const auto boxFillColor = [](const UIDrawSnapshot& snapshot)
    {
        size_t roundedFans = 0;
        for (const auto& batch : snapshot.batches)
        {
            if (batch.vertexCount < 20u)
                continue;
            if (++roundedFans == 2u)
                return std::array<float, 4>{
                    snapshot.vertices[batch.firstVertex].color[0],
                    snapshot.vertices[batch.firstVertex].color[1],
                    snapshot.vertices[batch.firstVertex].color[2],
                    snapshot.vertices[batch.firstVertex].color[3]};
        }
        return std::array<float, 4>{};
    };

    const auto offFill = boxFillColor(offSnapshot);
    const auto onFill = boxFillColor(onSnapshot);
    for (size_t channel = 0; channel < 4u; ++channel)
        EXPECT_NEAR(onFill[channel], offFill[channel], 0.01f);
    EXPECT_GT(std::abs(onFill[1] - 0.38f), 0.05f);
}

TEST(ToggleElementTests, ARadioMarkIsARingWithACentreDot)
{
    // A radio toggle paints circles (24-vertex fans): the ring at the element's full size and,
    // when on, a centre dot half that diameter. It must not paint the checkbox's four-point
    // check strokes, and the dot must vanish when off.
    ToggleOptions on;
    on.isOn = true;
    on.markShape = EToggleMark::Radio;
    ToggleOptions off;
    off.markShape = EToggleMark::Radio;

    const auto hasDot = [](const UIDrawSnapshot& snapshot)
    {
        for (const auto& batch : snapshot.batches)
        {
            if (batch.vertexCount != 24u)
                continue;
            const auto bounds = BoundsOf(snapshot, batch);
            const float width = bounds.maxX - bounds.minX;
            const float centreX = (bounds.minX + bounds.maxX) * 0.5f;
            const float centreY = (bounds.minY + bounds.maxY) * 0.5f;
            if (std::abs(width - 10.0f) < 0.6f && std::abs(centreX - 10.0f) < 0.6f &&
                std::abs(centreY - 10.0f) < 0.6f)
                return true;
        }
        return false;
    };

    const auto onSnapshot = PaintToggle(on);
    EXPECT_TRUE(hasDot(onSnapshot));
    for (const auto& batch : onSnapshot.batches)
        EXPECT_NE(batch.vertexCount, 4u);

    const auto offSnapshot = PaintToggle(off);
    EXPECT_FALSE(hasDot(offSnapshot));
}
} // namespace NLS::UI
