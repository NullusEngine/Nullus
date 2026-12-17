#pragma once

#include "Reflection/Macros.h"

#include "UI/Controls/ButtonController.h"
#include "UI/Controls/Buttons/ButtonAppearance.h"
#include "UI/Controls/ControlResult.h"
#include "UI/Core/UIElement.h"

// After UIElement.h, deliberately: that header includes its own generated header, which defines CURRENT_FILE_ID and
// leaves it defined. A GENERATED_BODY() reached before this include expands to UIElement's body instead of
// this class's, and the compiler reports it as an unknown override specifier at the constructor.
#include "Controls/Toggle.generated.h"
#include "UI/UIDef.h"

namespace NLS::UI
{
// The proportions the mark is drawn from. Named rather than inlined because they are the difference between a
// checkbox that reads as a checkbox and one that reads as a filled square, and a caller tuning them should not have
// to find four magic numbers in a paint routine.
inline constexpr float kMarkToFontRatio = 1.25f;
inline constexpr float kDefaultMarkSide = 18.0f;
// The check's proportions inside the box, toggle skin: the tick spans most of the
// box, its elbow sits low-left of centre, and its stroke is about a fifth of the inner height.
inline constexpr float kCheckInsetRatio = 0.20f;
inline constexpr float kCheckElbowRatio = 0.38f;
inline constexpr float kCheckMidRatio = 0.42f;
inline constexpr float kCheckStrokeRatio = 0.20f;

// Which mark a toggle draws. A checkbox is a box with a tick; a radio button is a ring with a
// centre dot. They share the value and the gesture, so they are one control with two marks
// rather than two controls.
enum class EToggleMark : uint8_t
{
    CheckBox,
    Radio,
};

// What a toggle is told to show, separate from what it is doing.
struct ToggleOptions
{
    // The value the control has. The element is the one that holds it now, because a toggle that reported a value
    // while something else stored one would disagree with its own drawing the moment an undo arrived.
    bool isOn = false;

    // Several selected objects can have different values. The first value remains the toggle's editable value, while
    // this flag draws the mixed mark used by property editors.
    bool isMixed = false;

    // Whether a press toggles it or requires a separate confirm. A checkbox toggles on click; a switch in a settings
    // dialog often commits immediately. Both are the same control with a different answer here.
    bool togglesOnPress = true;

    // The mark to draw: a checkbox tick or a radio dot. A radio group sets this on its toggles;
    // a boolean field leaves the default.
    EToggleMark markShape = EToggleMark::CheckBox;

    // A row toggle owns a full-width row instead of a standalone checkbox: the mark is drawn at the
    // leading edge and the host places a label/icon beside it. The whole row remains one hit target,
    // so keyboard focus, Space and accessibility all belong to the Toggle itself.
    bool rowLayout = false;
    // The mark side in logical pixels; zero derives it from the font size.
    float markSide = 0.0f;
    // Space between the row's leading edge and the mark.
    float markPadding = 6.0f;

    ControlOptions control{};
};

// A toggle: an element holding a boolean the user flips.
//
// ---- What this used to be ---------------------------------------------------
//
// A controller class with no element: a host held the Toggle, a separate UIElement carried the type tag
// UIElementType::Toggle, and UIElement's own PerformDefaultAction had a `else if (m_type == UIElementType::Toggle)`
// branch that read a `checked` flag off the shared value payload. Three objects for one checkbox, and a toggle
// written outside UIElement.cpp could not have behaviour at all.
//
// ---- What it is now ---------------------------------------------------------
//
// A UIElement subclass. It holds the value, it draws the mark, and its own OnDefaultAction decides what a click
// means. It still delegates the press state machine to ButtonController rather than reimplementing it: sliding off,
// cancelling and keyboard activation are right there and tested, and a toggle that wrote its own would drift from
// the button beside it.
//
// ---- Why it is not a button with a mode flag ---------------------------------
//
// ButtonOptions already expresses a toggle through EButtonMode::Toggle. What that design does not do is present the
// toggle as its own thing, and the two differ in what a host asks: a toolbar's sticky button wants to know whether a
// press fired, a form's checkbox wants to know the value. This is the second one.
CLASS(NLS_UI_API Toggle, ElementType("Toggle")) : public UIElement
{
public:
    // Metaparser registration; expands to nothing in a normal build.
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new Toggle(std::move(name), nodeGuid);
    }

    Toggle(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
    ~Toggle() = default;

    Toggle(const Toggle&) = delete;
    Toggle& operator=(const Toggle&) = delete;

    // Takes the host's current value. Does not reset a press in progress, for the same reason every other control
    // does not: an undo arriving mid-press must not cancel the press the user is making.
    virtual void Synchronize(const ToggleOptions& options);

    [[nodiscard]] const ToggleOptions& GetOptions() const { return m_options; }

    // The value the control shows.
    [[nodiscard]] bool IsOn() const { return m_options.isOn; }

    // Sets the value directly, which is what a host does when it has an authoritative value to show -- a load, an
    // undo, a binding pushing a new one in. Reports whether anything changed, so a caller that writes every frame
    // does not repaint for nothing.
    [[nodiscard]] bool SetOn(bool on);
    bool SetChecked(bool checked) override
    {
        (void)SetOn(checked);
        return true;
    }

    // The same write without the report, for the serialized property. Goes through SetOn, so a document write marks
    // the same dirty flags a host write does.
    void SetOnProperty(bool on);

    // The pointer went down over the control.
    [[nodiscard]] ControlResult OnPointerDown();
    // The pointer moved, and `inside` says whether it is still over the control. A press that slides off must stop
    // looking pressed but must not cancel, so sliding back on and releasing there still fires.
    [[nodiscard]] ControlResult OnPointerMove(bool inside);
    // The pointer went up, and `inside` says whether it landed on the control.
    [[nodiscard]] ControlResult OnPointerUp(bool inside);
    // The gesture was interrupted: focus loss, the window closing, a modal opening.
    [[nodiscard]] ControlResult OnPointerCancel();

    // The toggle was flipped from the keyboard -- Space on a focused toggle. Reports a complete press-and-release in
    // one step, because there is no pointer position to slide off.
    [[nodiscard]] ControlResult Activate();

    [[nodiscard]] bool IsHeldVisual() const { return m_controller.IsHeldVisual(); }

    // What the mark looks like for the current value and state. A host that draws its own toggle can use this rather
    // than deriving the four colours again; the element's own OnPaint does exactly that.
    [[nodiscard]] ButtonAppearance GetAppearance(bool enabled) const;

protected:
    // A toggle is a box with a mark, sized by the font it would use rather than by a label.
    [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;

    // The box and the check mark, drawn from the appearance the controller and the value decide.
    void OnPaint(UiPaintContext& context) const override;

    // What a click means: flip the value, once.
    void OnDefaultAction(UIEvent& event) override;

    // The element's IsChecked asks this rather than reading a payload field. The toggle owns the value, so it is the
    // one that can answer -- a base element has no checked state and answers false, which is what keeps an element
    // created by tag working while the migration is part-way.
    [[nodiscard]] bool TryGetCheckedValue(bool& outValue) const override;

private:
    // Applies the flip a completed press means, and reports it. Shared by the pointer path and the keyboard one so
    // the two cannot disagree about when a toggle happens.
    [[nodiscard]] ControlResult Flip();

    // Reports the new value. Separate from the click because a click can be prevented by a listener, and the value
    // change is the control's own answer to one.
    void NotifyValueChanged(UIEvent& source);

    // The options struct holds the checked value, and the parser does not descend into it -- so the reflected view is
    // defined here over that one field rather than beside it. One storage, two views: the struct a host configures,
    // and the single bindable property a document writes. Getter/Setter route the write through SetOn, so a document
    // write marks the same paint dirty a host write does.
    PROPERTY(DisplayName("On"), Getter(IsOn), Setter(SetOnProperty))
    ToggleOptions m_options{};
    // The gesture machine is ButtonController's, not a second copy of it: sliding off, cancelling and keyboard
    // activation are already implemented and tested there.
    ButtonController m_controller{};
    ButtonAppearanceOptions m_appearance{};
};
} // namespace NLS::UI
