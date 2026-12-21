#pragma once

#include "UI/UIDef.h"
#include "UI/Core/UIEvent.h"

#include <memory>

namespace NLS::UI
{
    class UIElement;
    class EventBase;

    // Translates one legacy UIEvent into its semantic EventBase counterpart. Returns
    // null for event types that have no semantic class yet (value changes, DPI, ...).
    [[nodiscard]] NLS_UI_API std::unique_ptr<EventBase> BuildEventBaseFromUIEvent(const UIEvent& event);

    /**
     * @brief Raises a control notification on its target without repeating the default action.
     * @param target Control sending the notification.
     * @param type Event delivered to capture and target listeners.
     * @param source Original input for position, modifiers and click count.
     * @return Notification after listeners have had the chance to prevent activation.
     */
    UIEvent DispatchTargetEvent(UIElement& target, UIEventType type, const UIEvent& source);

    // One entry point for code that still raises UIEvent: the semantic graph receives
    // the event first, and the legacy listener/default-action path only runs when the
    // graph did not stop propagation. Returns true when the semantic graph prevented
    // default handling.
    bool NLS_UI_API DispatchUIEventThroughGraph(
        UIElement& root,
        UIEvent& event,
        UIElement* target);
}
