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

    // One entry point for code that still raises UIEvent: the semantic graph receives
    // the event first, and the legacy listener/default-action path only runs when the
    // graph did not stop propagation. Returns true when the semantic graph prevented
    // default handling.
    bool NLS_UI_API DispatchUIEventThroughGraph(
        UIElement& root,
        UIEvent& event,
        UIElement* target);
}
