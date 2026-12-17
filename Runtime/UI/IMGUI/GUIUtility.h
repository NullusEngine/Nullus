#pragma once

#include "UI/UIDef.h"
#include "IMGUI/Event.h"
#include "IMGUI/GUIState.h"

#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <cstdint>

namespace NLS::IMGUI
{
    // The static surface GUIUtility exposes. Each function forwards to the current GUIState; keeping the
    // state itself in GUIState means a test can begin/end a pass without touching globals of its own.
    struct NLS_UI_API GUIUtility final
    {
        static void BeginGUI(EventType eventType, float pixelsPerPoint = 1.0f);
        static void EndGUI();

        static int GetControlID(FocusType focusType, int hint = 0, const NLS::Maths::Rect& rect = {});

        static int GetHotControl();
        static void SetHotControl(int id);
        static void GrabMouseControl(int id);
        static void ReleaseMouseControl();
        static bool HasMouseControl(int id);

        static int GetKeyboardControl();
        static void SetKeyboardControl(int id);
        static bool HasKeyboardControl(int id);

        static float GetPixelsPerPoint();
        static void SetPixelsPerPoint(float pixelsPerPoint);

        static Event& GetEvent();
        static void SetEvent(Event* event);

        // 's `GUIUtility.hotControl` and `keyboardControl` properties. Exposed as references so a ported control
        // can write the same `GUIUtility::hotControl = id` shape instead of calling a setter.
        static int& HotControl();
        static int& KeyboardControl();
    };
}
