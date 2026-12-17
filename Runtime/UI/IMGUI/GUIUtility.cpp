#include "IMGUI/GUIUtility.h"

namespace NLS::IMGUI
{
    void GUIUtility::BeginGUI(const EventType eventType, const float pixelsPerPoint)
    {
        GUIState::Current().BeginFrame(eventType, pixelsPerPoint);
    }

    void GUIUtility::EndGUI()
    {
        GUIState::Current().EndFrame();
    }

    int GUIUtility::GetControlID(const FocusType focusType, const int hint, const NLS::Maths::Rect& rect)
    {
        return GUIState::Current().GetControlID(hint, focusType, rect);
    }

    int GUIUtility::GetHotControl()
    {
        return GUIState::Current().GetHotControl();
    }

    void GUIUtility::SetHotControl(const int id)
    {
        GUIState::Current().SetHotControl(id);
    }

    void GUIUtility::GrabMouseControl(const int id)
    {
        GUIState::Current().SetHotControl(id);
    }

    void GUIUtility::ReleaseMouseControl()
    {
        GUIState::Current().SetHotControl(0);
    }

    bool GUIUtility::HasMouseControl(const int id)
    {
        return GUIState::Current().HasHotControl(id);
    }

    int GUIUtility::GetKeyboardControl()
    {
        return GUIState::Current().GetKeyboardControl();
    }

    void GUIUtility::SetKeyboardControl(const int id)
    {
        GUIState::Current().SetKeyboardControl(id);
    }

    bool GUIUtility::HasKeyboardControl(const int id)
    {
        return GUIState::Current().HasKeyboardControl(id);
    }

    float GUIUtility::GetPixelsPerPoint()
    {
        return GUIState::Current().GetPixelsPerPoint();
    }

    void GUIUtility::SetPixelsPerPoint(const float pixelsPerPoint)
    {
        GUIState::Current().SetPixelsPerPoint(pixelsPerPoint);
    }

    Event& GUIUtility::GetEvent()
    {
        return Event::Current();
    }

    void GUIUtility::SetEvent(Event* event)
    {
        Event::SetCurrent(event);
    }

    int& GUIUtility::HotControl()
    {
        return GUIState::Current().HotControlRef();
    }

    int& GUIUtility::KeyboardControl()
    {
        return GUIState::Current().KeyboardControlRef();
    }
}
