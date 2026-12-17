#pragma once

#include "UI/UIDef.h"
#include "UI/Events/EventBase.h"

namespace NLS::UI
{
    class UIElement;

    // Runs capture from root to target, then target, then bubble from target back to root. This is the semantic event
    // graph layer; raw input translation is a separate host responsibility.
    class NLS_UI_API EventGraphDispatcher final
    {
    public:
        // `target` defaults to the event's own target. Returns false when default was prevented.
        static bool Dispatch(UIElement& root, EventBase& event, UIElement* target = nullptr);
    };
}
