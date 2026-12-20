#pragma once

#include "UI/Events/InputEventQueue.h"

#include <Input/InputTypes.h>
#include <span>

namespace NLS::Input
{
class InputSystem;
}

namespace NLS::Windowing
{
struct TextInputOperation;
}

namespace NLS::UI
{
/** @brief Merges one window's text changes with its physical events in platform sequence order. */
class NLS_UI_API UITextInput final
{
public:
    /**
     * @brief Captures pending text before callbacks can re-enter the native message pump.
     * @param operations Ordered platform operations.
     * @param window Target window, or an empty ID for an already routed input frame.
     * @param after Last sequence delivered to this view.
     */
    UITextInput(std::span<const Windowing::TextInputOperation> operations, Input::WindowId window, uint64_t after);

    /**
     * @brief Reconstructs focus before the first pending window event.
     * @param input Platform event pump.
     * @param window Target window.
     * @param after Last sequence delivered to this view.
     * @return Focus state before any pending changes.
     */
    [[nodiscard]] static bool WasFocused(const Input::InputSystem& input, Input::WindowId window, uint64_t after);

    /**
     * @brief Delivers each pending change once, discarding input received outside focus.
     * @param through Inclusive sequence of the next physical event or the sealed pump boundary.
     * @param focused Whether this window has keyboard focus at this point in the stream.
     * @param dispatch Routes the change to the currently focused UI element.
     */
    template<typename Dispatch>
    void DispatchThrough(uint64_t through, bool focused, const Dispatch& dispatch)
    {
        while (m_next < m_events.size() && m_events[m_next].timestamp <= through)
        {
            const auto& event = m_events[m_next++];
            if (focused)
                dispatch(event);
        }
    }

private:
    std::vector<UIInputEvent> m_events;
    size_t m_next = 0;
};
} // namespace NLS::UI
