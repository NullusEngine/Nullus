#pragma once

#include "Reflection/Macros.h"

#include "UI/Controls/ControlResult.h"
#include "UI/Controls/Sliders/SliderRange.h"
#include "UI/Core/UIElement.h"

// After UIElement.h, deliberately: that header includes its own generated header, which defines CURRENT_FILE_ID and
// leaves it defined. A GENERATED_BODY() reached before this include expands to UIElement's body instead of
// this class's, and the compiler reports it as an unknown override specifier at the constructor.
#include "Controls/Slider.generated.h"
#include "UI/UIDef.h"

namespace NLS::UI
{
// What a slider is told to show, separate from what it is doing.
struct SliderOptions
{
    SliderRange range{};
    double value = 0.0;
    ESliderOrientation orientation = ESliderOrientation::Horizontal;
    ControlOptions control{};
    // Drags are in fine mode while a modifier is held. Read here rather than decided by the host because the
    // same gesture has to mean the same thing in the editor and in a runtime canvas.
    bool fineDrag = false;
};

// A slider: an element holding a value along a range, dragged along a track.
//
// ---- What this used to be ---------------------------------------------------
//
// A controller class with no element. A host held the Slider, a separate UIElement carried UIElementType::Slider,
// and UIElement's PerformDefaultAction owned the whole gesture:
//
//     if (m_type == UIElementType::Slider && (PointerDown || PointerMove))
//         SetValue((event.position.x - m_layoutRect.x) / m_layoutRect.width);
//
// That expression is the reason this had to move. It divides by the element's own rectangle -- fine for a horizontal
// track laid out by the layout engine, wrong for a vertical one, and impossible to express for any slider that
// wanted a different mapping. A slider written outside UIElement.cpp could not have a gesture at all.
//
// ---- What it is now ---------------------------------------------------------
//
// A UIElement subclass. It holds the value, it maps a pointer position through its own geometry, and it paints the
// track and the handle. The arithmetic stays in SliderRange, which is where it was and where it is tested: value to
// track position and back, snapping, drag deltas.
CLASS(NLS_UI_API Slider final, ElementType("Slider")) : public UIElement
{
public:
    // Metaparser registration; expands to nothing in a normal build.
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new Slider(std::move(name), nodeGuid);
    }

    Slider(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
    ~Slider() = default;

    Slider(const Slider&) = delete;
    Slider& operator=(const Slider&) = delete;

    // Takes the host's current value and range. Does not reset a drag in progress: an undo or a model reload
    // arriving mid-drag must not cancel the gesture the user is making.
    void Synchronize(const SliderOptions& options);

    [[nodiscard]] const SliderOptions& GetOptions() const { return m_options; }
    [[nodiscard]] const SliderRange& GetRange() const { return m_options.range; }

    // The pointer went down over the track at `position` (a fraction of the track in [0, 1]). A click on a track
    // jumps the handle there, which is what every slider does and what makes a long track usable.
    [[nodiscard]] ControlResult OnPointerDown(double position);

    // The pointer moved while captured. `delta` is the movement along the track's axis, in surface units, and
    // `trackLength` is the track's own extent.
    //
    // Expressed as a delta rather than as an absolute position because a drag is relative: taking the absolute
    // position every frame makes the handle snap to wherever the pointer is even when the gesture began
    // elsewhere on the handle, and the handle is wider than a pixel.
    [[nodiscard]] ControlResult OnPointerMove(double delta, float trackLength);

    [[nodiscard]] ControlResult OnPointerUp();

    // The gesture was interrupted: focus loss, the window closing, a modal opening.
    [[nodiscard]] ControlResult OnPointerCancel();

    // Keyboard stepping, for a focused slider. `steps` is signed and counted in the range's own step when it has
    // one, and in a tenth of the range otherwise -- a slider with no step that moved by a whole range per arrow
    // press would be unusable.
    [[nodiscard]] ControlResult Step(int32_t steps);

    // The value the gesture has produced so far, which is what the host should draw. Equals the synchronised
    // value when no gesture is in progress.
    [[nodiscard]] double GetValue() const { return m_value; }

    // The geometry for a track of `trackLength` and a handle of `handleWidth`, which is what a host paints.
    [[nodiscard]] SliderGeometry GetGeometry(float trackLength, float handleWidth) const;

    [[nodiscard]] bool IsDragging() const { return m_dragging; }

    // Sets the value directly, clamped and snapped to the range. What a host does when it has an authoritative value
    // to show -- a load, a binding pushing one in. Reports whether anything moved, so a host that writes every frame
    // does not repaint for nothing.
    [[nodiscard]] bool SetSliderValue(double value);
    bool SetValue(float value) override
    {
        (void)SetSliderValue(value);
        return true;
    }

    // The same write, without the report. A serialized property setter has nothing to do with the return value, and
    // this goes through SetSliderValue, so a document write is clamped and snapped exactly like a drag is.
    void SetValueProperty(double value);


    // The element's GetValue asks this. The slider owns its value, so reading the base's payload field would
    // report a number nothing writes.
    [[nodiscard]] bool TryGetNumberValue(float& outValue) const override
    {
        outValue = static_cast<float>(m_value);
        return true;
    }

protected:
    // A slider's intrinsic size: a track of a standard length and a handle's height, so one dropped into a row with
    // no size still reads as a slider rather than collapsing to nothing.
    [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;

    // The track and the handle, drawn from the geometry this control maps its value through.
    void OnPaint(UiPaintContext& context) const override;

    /**
     * @brief Whether the shared background block paints for this element.
     * @return False: the shared block would fill the whole element rectangle, but a slider's
     * background is only its track groove, which OnPaint draws itself.
     */
    [[nodiscard]] bool PaintsBackground() const override { return false; }

    // The gesture the base's type switch used to own: a pointer event over the track moves the handle.
    void OnDefaultAction(UIEvent& event) override;

private:
    // Clamps to the range and snaps to its step, which every mutation has to do or a drag would leave the value
    // off-step and the next keyboard step would make it jump.
    [[nodiscard]] double Normalise(double value) const;

    // The fraction of the track a surface position lands on, along this slider's own axis. This is where the old
    // switch's `(position.x - rect.x) / rect.width` went, and it is the reason this control had to become one: the
    // division reads correct for a horizontal track and is wrong for a vertical one.
    [[nodiscard]] double TrackFractionForPosition(const NLS::Maths::Rect& trackRect, NLS::Maths::Vector2 position) const;

    // Reports the value a gesture produced. Separate from the click because a listener can prevent one, and the value
    // change is the control's own answer to a gesture.
    void NotifyValueChanged(UIEvent& source);

    SliderOptions m_options{};
    // The value. Serialized, because a slider's position is document state. The drag flag and the controller beside it
    // are not: whether the pointer is currently held down is interaction, and a document that restored it would come
    // back believing a gesture was in progress.
    PROPERTY(DisplayName("Value"), Getter(GetValue), Setter(SetValueProperty))
    double m_value = 0.0;

    bool m_dragging = false;
    // What the drag has moved so far, in surface units. Kept as a total rather than applied incrementally so
    // that rounding does not accumulate over a long drag.
    double m_dragPixels = 0.0;
};
} // namespace NLS::UI
