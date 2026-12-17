#include "IMGUI/GUIState.h"

namespace NLS::IMGUI
{
    GUIState& GUIState::Current()
    {
        static thread_local GUIState state;
        return state;
    }

    void GUIState::BeginFrame(const EventType eventType, const float pixelsPerPoint)
    {
        m_eventType = eventType;
        m_pixelsPerPoint = pixelsPerPoint > 0.0f ? pixelsPerPoint : 1.0f;
        ++m_frameIndex;
        m_nextControlId = 0;
    }

    void GUIState::EndFrame()
    {
        m_eventType = EventType::Ignore;
    }

    int GUIState::GetControlID(const int hint, const FocusType focusType, const NLS::Maths::Rect& rect)
    {
        // hinted IDs are stable by construction; an unhinted ID is stable only while controls are created in
        // the same order, which is the contract every IMGUI layout relies on. `rect` and `focusType` are accepted now
        // so a later collision-avoidance pass can use them without changing every call site.
        (void)focusType;
        (void)rect;
        if (hint != 0)
            return hint;
        return ++m_nextControlId;
    }
}
