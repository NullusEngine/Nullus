#include "UI/Controls/MinMaxSlider.h"
#include "UI/Controls/Slider.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

// What a slider gained when it became an element.
//
// UISliderTests already covers the arithmetic and the drag state machine -- normalising, snapping, the delta
// accumulation, cancel, keyboard step. Those are SliderRange's and Slider's and they did not change.
//
// What changed is that UIElement's PerformDefaultAction no longer owns the slider's gesture. It used to:
//
//     if (m_type == UIElementType::Slider && (PointerDown || PointerMove))
//         SetValue((event.position.x - m_layoutRect.x) / m_layoutRect.width);
//
// That division is the reason the control had to move. It reads correct for a horizontal track laid out by the
// engine and is wrong for a vertical one, and no slider written outside UIElement.cpp could have a gesture at all.
// The tests below are about the mapping that replaced it, and about the value the element now owns.

namespace NLS::UI
{
namespace
{
    // A slider laid out by the real layout engine.
    //
    // Setting UILayoutParams alone does not produce a rectangle: the element's m_layoutRect is written by
    // ApplyComputedLayout after Yoga resolves, so an element that was configured but never laid out has every rect at
    // zero. A gesture test that configured only the params would be measuring the mapping against a zero-width track
    // and would see every press land on fraction 0 -- which is exactly what these tests did before this helper existed.
    //
    // The panel is kept alive by the caller because the element belongs to it while it is laid out.
    struct LaidOutSlider
    {
        NLS::UI::VisualPanel panel;
        NLS::UI::UIDrawSnapshot snapshot;
        Slider* slider = nullptr;
    };

    std::unique_ptr<LaidOutSlider> LayOutSlider(std::unique_ptr<Slider> slider,
        const float width, const float height)
    {
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.size = { width, height };
        slider->SetLayout(layout);

        auto laidOut = std::make_unique<LaidOutSlider>();
        laidOut->slider = slider.get();

        PanelSettings settings{};
        settings.width = width;
        settings.height = height;
        laidOut->panel.SetSettings(settings);
        laidOut->panel.SetRoot(std::move(slider));
        (void)laidOut->panel.BuildFrame(laidOut->snapshot);
        return laidOut;
    }
}

TEST(SliderElementTests, ASliderIsAnElementInTheTree)
{
    auto slider = std::make_unique<Slider>("volume");
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    root->AddChild(std::move(slider));

    ASSERT_EQ(root->GetChildren().size(), 1u);
    EXPECT_NE(dynamic_cast<Slider*>(root->GetChildren()[0].get()), nullptr);
}

TEST(SliderElementTests, SetSliderValueClampsToTheRange)
{
    // The element owns the value, so a caller pushing one outside the range must not leave a handle off the end of
    // its own track.
    Slider slider;
    SliderOptions options;
    options.range.minimum = 0.0;
    options.range.maximum = 10.0;
    slider.Synchronize(options);

    UIElement& element = slider;
    EXPECT_TRUE(element.SetValue(50.0f));
    EXPECT_DOUBLE_EQ(slider.GetValue(), 10.0);

    EXPECT_TRUE(slider.SetSliderValue(-5.0));
    EXPECT_DOUBLE_EQ(slider.GetValue(), 0.0);
}

TEST(SliderElementTests, SetSliderValueReportsWhetherAnythingMoved)
{
    // A binding that writes the value every frame is the ordinary case; repainting for a value that never moved is
    // the expensive mistake.
    Slider slider;
    SliderOptions options;
    options.range.minimum = 0.0;
    options.range.maximum = 1.0;
    options.value = 0.5;
    slider.Synchronize(options);

    EXPECT_FALSE(slider.SetSliderValue(0.5));
    EXPECT_TRUE(slider.SetSliderValue(0.75));
}


TEST(SliderElementTests, AHorizontalPressMovesTheValueAlongTheWidth)
{
    // The mapping the type switch used to do inline, now through the control's own geometry. Laid out by the real
    // engine, because the element's rectangle is written by ApplyComputedLayout and not by SetLayout.
    auto slider = std::make_unique<Slider>();
    SliderOptions options;
    options.range.minimum = 0.0;
    options.range.maximum = 1.0;
    slider->Synchronize(options);
    auto laidOut = LayOutSlider(std::move(slider), 100.0f, 20.0f);

    UIEvent press;
    press.type = UIEventType::PointerDown;
    press.position = { 25.0f, 10.0f };
    laidOut->slider->PerformDefaultAction(press);

    // A quarter along the track is a quarter of the range.
    EXPECT_NEAR(laidOut->slider->GetValue(), 0.25, 0.01);
    EXPECT_TRUE(press.consumed);
}

TEST(SliderElementTests, AVerticalPressReadsUpward)
{
    // The reason this control exists. A vertical slider's maximum is at the TOP, because that is how a numeric axis
    // reads -- and the switch it replaced divided by the width unconditionally, so a vertical slider there would
    // have moved its handle sideways.
    auto slider = std::make_unique<Slider>();
    SliderOptions options;
    options.range.minimum = 0.0;
    options.range.maximum = 1.0;
    options.orientation = ESliderOrientation::Vertical;
    slider->Synchronize(options);
    auto laidOut = LayOutSlider(std::move(slider), 20.0f, 100.0f);

    UIEvent nearTop;
    nearTop.type = UIEventType::PointerDown;
    nearTop.position = { 10.0f, 10.0f };
    laidOut->slider->PerformDefaultAction(nearTop);
    EXPECT_GT(laidOut->slider->GetValue(), 0.8);

    UIEvent nearBottom;
    nearBottom.type = UIEventType::PointerDown;
    nearBottom.position = { 10.0f, 90.0f };
    laidOut->slider->PerformDefaultAction(nearBottom);
    EXPECT_LT(laidOut->slider->GetValue(), 0.2);
}

TEST(SliderElementTests, APressOutsideTheRangeIsClampedRatherThanExtrapolated)
{
    // A pointer past either end of the track is still a position on it: the user dragged to the end. Extrapolating
    // would ask for a value the range does not contain.
    auto slider = std::make_unique<Slider>();
    SliderOptions options;
    options.range.minimum = 0.0;
    options.range.maximum = 10.0;
    slider->Synchronize(options);
    auto laidOut = LayOutSlider(std::move(slider), 100.0f, 20.0f);

    UIEvent past;
    past.type = UIEventType::PointerDown;
    past.position = { 400.0f, 10.0f };
    laidOut->slider->PerformDefaultAction(past);

    EXPECT_DOUBLE_EQ(laidOut->slider->GetValue(), 10.0);
}

TEST(SliderElementTests, ADisabledSliderDoesNotMove)
{
    // PerformDefaultAction refuses before reaching the hook, which is correct: a disabled control that received
    // events would have to re-check its own state in every handler.
    auto slider = std::make_unique<Slider>();
    SliderOptions options;
    options.range.minimum = 0.0;
    options.range.maximum = 1.0;
    options.control.disabled = true;
    slider->Synchronize(options);
    auto laidOut = LayOutSlider(std::move(slider), 100.0f, 20.0f);

    UIEvent press;
    press.type = UIEventType::PointerDown;
    press.position = { 100.0f, 10.0f };
    laidOut->slider->PerformDefaultAction(press);

    EXPECT_DOUBLE_EQ(laidOut->slider->GetValue(), 0.0);
    EXPECT_FALSE(press.consumed);
}

TEST(SliderElementTests, TheTrackAndTheHandleArePainted)
{
    // The slider paints itself now rather than relying on a host to draw it, so the snapshot has to carry geometry.
    auto slider = std::make_unique<Slider>();
    SliderOptions options;
    options.range.minimum = 0.0;
    options.range.maximum = 1.0;
    options.value = 0.5;
    slider->Synchronize(options);
    auto laidOut = LayOutSlider(std::move(slider), 100.0f, 20.0f);

    EXPECT_FALSE(laidOut->snapshot.indices.empty());
}

namespace
{
    struct BatchBounds
    {
        float minX = 0.0f;
        float minY = 0.0f;
        float maxX = 0.0f;
        float maxY = 0.0f;

        [[nodiscard]] float Width() const { return maxX - minX; }
        [[nodiscard]] float Height() const { return maxY - minY; }
        [[nodiscard]] float CentreX() const { return (minX + maxX) * 0.5f; }
        [[nodiscard]] float CentreY() const { return (minY + maxY) * 0.5f; }
    };

    std::vector<BatchBounds> BatchBoundsOf(const UIDrawSnapshot& snapshot)
    {
        std::vector<BatchBounds> bounds;
        for (const auto& batch : snapshot.batches)
        {
            if (batch.vertexCount == 0u)
                continue;
            BatchBounds batchBounds;
            const auto& first = snapshot.vertices[batch.firstVertex];
            batchBounds.minX = batchBounds.maxX = first.position[0];
            batchBounds.minY = batchBounds.maxY = first.position[1];
            for (uint32_t index = 1u; index < batch.vertexCount; ++index)
            {
                const auto& vertex = snapshot.vertices[batch.firstVertex + index];
                batchBounds.minX = (std::min)(batchBounds.minX, vertex.position[0]);
                batchBounds.maxX = (std::max)(batchBounds.maxX, vertex.position[0]);
                batchBounds.minY = (std::min)(batchBounds.minY, vertex.position[1]);
                batchBounds.maxY = (std::max)(batchBounds.maxY, vertex.position[1]);
            }
            bounds.push_back(batchBounds);
        }
        return bounds;
    }

    // The widest batch along one axis is the groove: the thumb batches are all thumb-sized.
    const BatchBounds* WidestBatch(const std::vector<BatchBounds>& bounds, const bool vertical)
    {
        const BatchBounds* widest = nullptr;
        for (const auto& batch : bounds)
        {
            const float extent = vertical ? batch.Height() : batch.Width();
            if (widest == nullptr || extent > (vertical ? widest->Height() : widest->Width()))
                widest = &batch;
        }
        return widest;
    }

    // The thumb's rim batch: a 12px disc, centred on the groove. The shadow is the same size but
    // sits a pixel lower and is emitted first, so the rim is the last disc of that size.
    const BatchBounds* ThumbBatch(const std::vector<BatchBounds>& bounds)
    {
        const BatchBounds* thumb = nullptr;
        for (const auto& batch : bounds)
        {
            if (std::abs(batch.Width() - 12.0f) < 0.6f && std::abs(batch.Height() - 12.0f) < 0.6f)
                thumb = &batch;
        }
        return thumb;
    }

    std::unique_ptr<LaidOutSlider> LayOutValuedSlider(const double value, const float width, const float height,
        const ESliderOrientation orientation = ESliderOrientation::Horizontal)
    {
        auto slider = std::make_unique<Slider>();
        SliderOptions options;
        options.range.minimum = 0.0;
        options.range.maximum = 1.0;
        options.value = value;
        options.orientation = orientation;
        slider->Synchronize(options);
        return LayOutSlider(std::move(slider), width, height);
    }
}

TEST(SliderElementTests, TheGrooveIsACentredPillInsetByTheThumbRadius)
{
    // The groove runs between the thumb centre's two extremes, so at the ends of the travel the
    // pill stops a thumb radius short of the element instead of ending square at its edge -- and it
    // is the skin's 5px, centred, not a strip spanning the width.
    auto laidOut = LayOutValuedSlider(0.5, 100.0f, 20.0f);
    const auto bounds = BatchBoundsOf(laidOut->snapshot);

    const auto* groove = WidestBatch(bounds, false);
    ASSERT_NE(groove, nullptr);
    EXPECT_NEAR(groove->minX, 6.0f, 0.6f);
    EXPECT_NEAR(groove->maxX, 94.0f, 0.6f);
    EXPECT_NEAR(groove->Height(), 5.0f, 0.6f);
    EXPECT_NEAR(groove->CentreY(), 10.0f, 0.6f);
}

TEST(SliderElementTests, TheThumbIsARoundKnobNotAFullHeightBar)
{
    // The thumb is a 12px disc centred on the groove. The bar this replaced spanned the whole
    // element height, so no painted batch may do that any more, and the knob must protrude above
    // and below the 5px groove it rides on.
    auto laidOut = LayOutValuedSlider(0.5, 100.0f, 20.0f);
    const auto bounds = BatchBoundsOf(laidOut->snapshot);

    for (const auto& batch : bounds)
        EXPECT_LE(batch.Height(), 13.0f);

    const auto* thumb = ThumbBatch(bounds);
    ASSERT_NE(thumb, nullptr);
    EXPECT_NEAR(thumb->CentreX(), 50.0f, 0.6f);
    EXPECT_NEAR(thumb->CentreY(), 10.0f, 0.6f);
}

TEST(SliderElementTests, TheThumbTravelsInsetByItsOwnRadius)
{
    // At the extremes the whole knob stays on the groove: its centre stops a radius short of each
    // end rather than sliding half off the track.
    const auto atMinimum = LayOutValuedSlider(0.0, 100.0f, 20.0f);
    const auto minimumBounds = BatchBoundsOf(atMinimum->snapshot);
    const auto* thumbAtMinimum = ThumbBatch(minimumBounds);
    ASSERT_NE(thumbAtMinimum, nullptr);
    EXPECT_NEAR(thumbAtMinimum->CentreX(), 6.0f, 0.6f);

    const auto atMaximum = LayOutValuedSlider(1.0, 100.0f, 20.0f);
    const auto maximumBounds = BatchBoundsOf(atMaximum->snapshot);
    const auto* thumbAtMaximum = ThumbBatch(maximumBounds);
    ASSERT_NE(thumbAtMaximum, nullptr);
    EXPECT_NEAR(thumbAtMaximum->CentreX(), 94.0f, 0.6f);
}

TEST(SliderElementTests, AVerticalSliderDrawsTheSameKnobOnAVerticalPill)
{
    // Orientation changes the axis, not the parts: the pill stands vertical between the thumb
    // centre's extremes and the knob is still the 12px disc, centred across the element.
    auto laidOut = LayOutValuedSlider(0.5, 20.0f, 100.0f, ESliderOrientation::Vertical);
    const auto bounds = BatchBoundsOf(laidOut->snapshot);

    const auto* groove = WidestBatch(bounds, true);
    ASSERT_NE(groove, nullptr);
    EXPECT_NEAR(groove->minY, 6.0f, 0.6f);
    EXPECT_NEAR(groove->maxY, 94.0f, 0.6f);
    EXPECT_NEAR(groove->Width(), 5.0f, 0.6f);
    EXPECT_NEAR(groove->CentreX(), 10.0f, 0.6f);

    const auto* thumb = ThumbBatch(bounds);
    ASSERT_NE(thumb, nullptr);
    EXPECT_NEAR(thumb->CentreX(), 10.0f, 0.6f);
    EXPECT_NEAR(thumb->CentreY(), 50.0f, 0.6f);
}

TEST(MinMaxSliderPaintTests, TheRangeIsABarWithEndGripsOnAPillGroove)
{
    // The min-max slider: the plain slider's 5px pill groove, a 12px range bar between the
    // values, and a grip triangle at each end -- not full-height handle bars. Values travel
    // inset by half the thumb texture (8px), so 25 and 75 of 0..100 over 100px sit at 29 and 71.
    auto slider = std::make_unique<MinMaxSlider>("range");
    slider->SetRange(0.0f, 100.0f);
    slider->SetValues(25.0f, 75.0f);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.size = { 100.0f, 20.0f };
    slider->SetLayout(layout);

    UIDrawSnapshot snapshot;
    VisualPanel panel;
    PanelSettings settings{};
    settings.width = 100.0f;
    settings.height = 20.0f;
    panel.SetSettings(settings);
    panel.SetRoot(std::move(slider));
    (void)panel.BuildFrame(snapshot);

    const auto bounds = BatchBoundsOf(snapshot);
    ASSERT_FALSE(bounds.empty());

    const auto* groove = WidestBatch(bounds, false);
    ASSERT_NE(groove, nullptr);
    EXPECT_NEAR(groove->minX, 8.0f, 0.6f);
    EXPECT_NEAR(groove->maxX, 92.0f, 0.6f);
    EXPECT_NEAR(groove->Height(), 5.0f, 0.6f);
    EXPECT_NEAR(groove->CentreY(), 10.0f, 0.6f);

    const BatchBounds* bar = nullptr;
    size_t grips = 0;
    for (const auto& batch : snapshot.batches)
    {
        if (batch.vertexCount == 3u)
            ++grips;
    }
    for (const auto& candidate : bounds)
    {
        if (std::abs(candidate.Height() - 12.0f) < 0.6f && std::abs(candidate.CentreY() - 10.0f) < 0.6f)
            bar = &candidate;
    }
    ASSERT_NE(bar, nullptr);
    EXPECT_NEAR(bar->minX, 29.0f, 0.6f);
    EXPECT_NEAR(bar->maxX, 71.0f, 0.6f);
    EXPECT_EQ(grips, 2u);
}

TEST(SliderElementTests, APlainContainerDoesNotMoveAValue)
{
    // The other half of the seam: clicking a container is a click on a container.
    UIElement container(UIElementType::Panel, "container");
    UIEvent press;
    press.type = UIEventType::PointerDown;
    container.PerformDefaultAction(press);

    EXPECT_FALSE(press.consumed);
}
} // namespace NLS::UI