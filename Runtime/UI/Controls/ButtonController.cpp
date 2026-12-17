#include "UI/Controls/ButtonController.h"

namespace NLS::UI
{
ButtonController::ButtonController() = default;
ButtonController::~ButtonController() = default;

void ButtonController::Synchronize(const ButtonOptions& options)
{
    // Deliberately does not touch the press state. An undo or a model reload arriving
    // while the user is holding the button must not cancel the press they are making.
    m_options = options;
    m_toggledOn = options.toggledOn;
}

ControlResult ButtonController::OnPointerDown()
{
    ControlResult result{};
    if (m_options.control.disabled)
        return result;

    m_pressed = true;
    m_pointerInside = true;
    m_slidOff = false;
    m_heldSeconds = 0.0f;
    m_repeatCount = 0u;

    result.started = true;
    result.active = true;
    return result;
}

ControlResult ButtonController::OnPointerMove(bool inside)
{
    ControlResult result{};
    if (!m_pressed)
        return result;

    m_pointerInside = inside;
    if (!inside)
        m_slidOff = true;

    // Leaving stops the held visual but does not cancel: sliding off a button and back
    // on before releasing is a press, not a mistake. That is why `slidOff` exists
    // separately from `pointerInside`.
    result.active = true;
    return result;
}

ControlResult ButtonController::OnPointerUp(bool inside)
{
    ControlResult result{};
    if (!m_pressed)
        return result;

    // Released outside: the gesture ends without firing. Sliding back on before
    // releasing still fires, which is what `inside` at release time decides.
    const bool fires = inside && !m_options.control.disabled;

    m_pressed = false;
    m_pointerInside = false;
    m_slidOff = false;

    if (!fires)
    {
        result.active = false;
        result.canceled = true;
        return result;
    }

    return Fire(false);
}

ControlResult ButtonController::OnPointerCancel()
{
    ControlResult result{};
    if (!m_pressed)
        return result;

    m_pressed = false;
    m_pointerInside = false;
    m_slidOff = false;

    result.active = false;
    result.canceled = true;
    return result;
}

ControlResult ButtonController::Activate()
{
    ControlResult result{};
    if (m_options.control.disabled)
        return result;

    // A keyboard activation is a complete press and release in one step: there is no
    // pointer position to slide off, so it cannot be cancelled part-way.
    return Fire(true);
}

ControlResult ButtonController::Tick(float deltaSeconds)
{
    ControlResult result{};
    if (!m_pressed || m_options.mode != EButtonMode::Repeat || m_options.control.disabled)
        return result;
    if (!(deltaSeconds > 0.0f))
        return result;

    m_heldSeconds += deltaSeconds;

    // The first fire is the press itself; repeat sequences start after the initial
    // delay. A button that fired immediately and repeated at once would feel like a
    // double click.
    const float initialDelay = m_options.repeat.initialDelaySeconds;
    if (m_heldSeconds < initialDelay)
        return result;

    // Time past the delay, in intervals. Using a computed index rather than accumulating
    // a second timer keeps the pacing correct when a frame is long: one frame of 0.5s
    // fires the right number of times instead of once.
    const float interval = m_options.repeat.intervalSeconds > 0.0f
        ? m_options.repeat.intervalSeconds
        : 0.1f;
    const float elapsed = m_heldSeconds - initialDelay;
    const uint32_t stepsDue = static_cast<uint32_t>(elapsed / interval) + 1u;

    if (stepsDue <= m_repeatCount)
        return result;

    if (m_options.repeat.maxRepeats > 0u && m_repeatCount >= m_options.repeat.maxRepeats)
        return result;

    m_repeatCount = stepsDue;

    result.active = true;
    result.changed = true;
    result.completed = true;
    return result;
}

ControlResult ButtonController::Fire(bool viaKeyboard)
{
    ControlResult result{};
    result.active = false;
    result.changed = true;
    result.completed = true;

    // A toggle reports its new state rather than keeping one the host could disagree
    // with: the host owns the value and hands it back through Synchronize.
    if (m_options.mode == EButtonMode::Toggle)
        m_toggledOn = !m_toggledOn;
    else
        m_toggledOn = m_options.toggledOn;

    (void)viaKeyboard;
    return result;
}
} // namespace NLS::UI
