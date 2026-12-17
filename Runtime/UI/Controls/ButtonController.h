#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/Controls/ControlResult.h"
#include "UI/UIDef.h"

#include <cstdint>
#include <optional>

namespace NLS::UI
{
// What a button does when a gesture completes.
//
// Semantics is a button property rather than a host property because the host cannot
// infer it: a dialog's default button and its cancel button look identical and behave
// differently under Enter and Escape.
enum class EButtonMode : uint8_t
{
    // Fires once, on release inside the control. The ordinary button.
    Push,
    // Stays pressed between clicks. The control reports `changed` on each toggle and
    // the host owns the resulting state -- a toggle button does not keep a boolean
    // that a host could disagree with.
    Toggle,
    // A push button that also fires while held, repeating after a delay. Used for
    // arrow and stepper buttons where one click is not enough for a long list.
    Repeat
};

// How a held Repeat button paces itself. Read from the settings rather than the host
// so the timing is the same in the editor and in a runtime canvas.
struct ButtonRepeatSettings
{
    // How long the button must be held before the second fire.
    float initialDelaySeconds = 0.5f;
    // The interval between fires after that.
    float intervalSeconds = 0.1f;
    // Repeat stops after this many fires, or forever when zero.
    uint32_t maxRepeats = 0u;
};

// Everything about how one button behaves. Presentation stays with the host.
struct ButtonOptions
{
    EButtonMode mode = EButtonMode::Push;
    ControlOptions control{};
    ButtonRepeatSettings repeat{};

    // A default button fires on Enter even when it does not hold focus, which is what
    // makes Enter-to-confirm work in a dialog. A cancel button fires on Escape. Both
    // are declared here rather than chosen by the host because they are properties of
    // the dialog's layout, and a host does not know which button is which.
    bool isDefault = false;
    bool isCancel = false;

    // The current toggle state, for EButtonMode::Toggle. Ignored by other modes.
    // Passed in on synchronise so the host's value is the one that is shown.
    bool toggledOn = false;
};

// A button's interaction state machine.
//
// Why this is a separate object rather than a few flags on the element: the states are
// what make a button feel right, and they are easy to get subtly wrong in a way that
// only shows up in use. A press that slides off the button must stop looking pressed
// but must not cancel, so that sliding back on and releasing there still fires. A
// release outside must cancel. A repeat button must fire once immediately and then on
// a timer. Those rules live here once, tested, instead of in every host.
//
// The control does not own hover, focus or hit testing: the router decides those and
// tells the button. It keeps only its own press state.
class NLS_UI_API ButtonController final
{
public:
    ButtonController();
    ~ButtonController();

    ButtonController(const ButtonController&) = delete;
    ButtonController& operator=(const ButtonController&) = delete;

    // Takes the host's current values. Called when the host knows the button's state
    // changed -- after an undo, a re-selection, or a model reload. It does not reset a
    // gesture in progress, because an undo arriving mid-press must not cancel the
    // press the user is making.
    void Synchronize(const ButtonOptions& options);

    [[nodiscard]] const ButtonOptions& GetOptions() const { return m_options; }

    // The pointer went down over the button. Returns what that meant; `active` is set
    // so the host can draw a pressed state this frame.
    [[nodiscard]] ControlResult OnPointerDown();
    // The pointer moved, and `inside` says whether it is still over the button. A
    // press stays live when the pointer leaves, because sliding back on and releasing
    // there must still fire -- that is standard button behaviour and not a nicety.
    [[nodiscard]] ControlResult OnPointerMove(bool inside);
    // The pointer went up, and `inside` says whether it landed on the button.
    [[nodiscard]] ControlResult OnPointerUp(bool inside);
    // The gesture was interrupted: focus loss, the window closing, a modal opening.
    [[nodiscard]] ControlResult OnPointerCancel();

    // The button was activated from the keyboard (Enter or Space on a focused button),
    // or as a dialog default. Reports a complete press-and-release in one step, because
    // there is no pointer position to slide off.
    [[nodiscard]] ControlResult Activate();

    // Whether the button should be treated as a dialog default or cancel target. The
    // host calls these when Enter or Escape arrives; a false return means the key is
    // not this button's.
    [[nodiscard]] bool ShouldActivateOnConfirm() const { return m_options.isDefault; }
    [[nodiscard]] bool ShouldActivateOnCancel() const { return m_options.isCancel; }

    // Advances any repeat pacing. Returns a `changed` result on the frames a Repeat
    // button fires. A host calls this every frame; a host that does not is still
    // correct, just without repeat.
    [[nodiscard]] ControlResult Tick(float deltaSeconds);

    // True while a press is in progress, whether or not the pointer is still inside.
    // The host reads this to decide whether the pointer belongs to the button, which is
    // what keeps a press that slid off from clicking the widget underneath.
    [[nodiscard]] bool IsPressed() const { return m_pressed; }
    // True while the pointer is both pressed and inside: the visual "held down" state.
    [[nodiscard]] bool IsHeldVisual() const { return m_pressed && m_pointerInside; }
    [[nodiscard]] bool IsToggledOn() const { return m_toggledOn; }

private:
    [[nodiscard]] ControlResult Fire(bool viaKeyboard);

    ButtonOptions m_options{};

    bool m_pressed = false;
    bool m_pointerInside = false;
    // Set when the pointer slid off during a press and has not come back. Distinct from
    // !m_pointerInside so a press that never left the button reads the same either way.
    bool m_slidOff = false;
    bool m_toggledOn = false;

    // Repeat pacing: time since the press started, and how many times it has fired.
    float m_heldSeconds = 0.0f;
    uint32_t m_repeatCount = 0u;
};
} // namespace NLS::UI
