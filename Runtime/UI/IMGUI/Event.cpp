#include "IMGUI/Event.h"

namespace NLS::IMGUI
{
namespace
{
    thread_local Event* g_current = nullptr;
}


    Event& Event::Current()
    {
        if (g_current == nullptr)
        {
            // A control asked for the event outside a GUI pass. would fatalError here; returning a stable
            // ignore event keeps a host that paints before BeginGUI from corrupting the real event for the frame.
            static thread_local Event s_fallback;
            s_fallback.type = EventType::Ignore;
            s_fallback.used = false;
            return s_fallback;
        }
        return *g_current;
    }

    Event* Event::CurrentOrNull()
    {
        return g_current;
    }

    void Event::SetCurrent(Event* event)
    {
        g_current = event;
    }
}
