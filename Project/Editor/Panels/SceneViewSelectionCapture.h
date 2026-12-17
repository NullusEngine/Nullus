#pragma once

#include <cstdint>

namespace NLS::Editor
{
enum class SceneViewSelectionCaptureState { Held, Released, Lost };

// Mouse ownership for a Scene selection gesture. Call only while drawing the
// Scene window; Reset also works outside a frame or after the context is gone.
class SceneViewSelectionCapture
{
public:
    [[nodiscard]] bool CanBegin(bool pressed) const { return !m_held && pressed; }
    void Begin() { m_held = true; }
    // The rect selection stays alive through hot-control ownership: losing keyboard focus does
    // not cancel a drag that already owns the mouse. Only the button state ends it.
    [[nodiscard]] SceneViewSelectionCaptureState Poll(bool down, bool released) const
    {
        if (!m_held) return SceneViewSelectionCaptureState::Lost;
        // A release can be consumed by an earlier pass in the same frame; treating a missing
        // button as completion keeps click picking alive instead of cancelling the gesture and
        // restoring the previous (empty) selection.
        (void)released;
        return down ? SceneViewSelectionCaptureState::Held : SceneViewSelectionCaptureState::Released;
    }
    void Reset() { m_held = false; }

private:
    bool m_held = false;
};
}
