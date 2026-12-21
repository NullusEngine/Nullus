#pragma once

#include "UI/Layout/UICommon.h"

#include <cstdint>
#include <string>

namespace NLS::UI
{
    class UIElement;

    enum class UIEventType : uint8_t
    {
        PointerMove,
        PointerDown,
        PointerUp,
        PointerCancel,
        Click,
        HoverEnter,
        HoverLeave,
        Scroll,
        KeyDown,
        KeyUp,
        TextInput,
        ImeCompositionUpdate,
        ImeCompositionCommit,
        ImeCompositionCancel,
        Navigation,
        WindowDpiChanged,
        WindowSafeAreaChanged,
        FocusGained,
        FocusLost,
        ValueChanged,
        Submit,
        Cancel,
        ContextMenu,
        Count
    };

    enum class UIInputDevice : uint8_t
    {
        Unknown,
        Mouse,
        Keyboard,
        Gamepad,
        Text,
        Ime,
        Window
    };

    enum UIInputModifier : uint32_t
    {
        UIInputModifierNone = 0u,
        UIInputModifierShift = 1u << 0u,
        UIInputModifierControl = 1u << 1u,
        UIInputModifierAlt = 1u << 2u,
        UIInputModifierSuper = 1u << 3u
    };

    enum class UIFocusDirection : uint8_t
    {
        None,
        Up,
        Down,
        Left,
        Right,
        Next,
        Previous
    };

    enum class UIEventPhase : uint8_t
    {
        Capture,
        Target,
        Bubble,
        DefaultAction
    };

    struct UIEvent
    {
        UIEventType type = UIEventType::PointerMove;
        UIEventPhase phase = UIEventPhase::Target;
        UIElement* target = nullptr;
        UIElement* currentTarget = nullptr;
        UIInputDevice device = UIInputDevice::Unknown;
        NLS::Maths::Vector2 position {};
        NLS::Maths::Vector2 delta {};
        float wheel = 0.0f;
        uint32_t pointerId = 0u;
        uint32_t viewportId = 0u;
        uint32_t keyCode = 0u;
        uint32_t modifiers = 0u;
        uint64_t timestamp = 0u;
        std::string text;
        uint64_t deviceId = 0u;
        uint32_t repeatCount = 0u;
        bool isRepeat = false;
        UIFocusDirection focusDirection = UIFocusDirection::None;
        float dpiScale = 1.0f;
        NLS::Maths::Vector2 viewportSize {};
        uint32_t replaceBeforeBytes = 0, replaceAfterBytes = 0;
        bool consumed = false;
        bool defaultPrevented = false;
        bool propagationStopped = false;
        bool requestPointerCapture = false;
        uint32_t clickCount = 1u;
        bool requestPointerWrap = false;

        void StopPropagation()
        {
            propagationStopped = true;
            consumed = true;
        }

        void PreventDefault()
        {
            defaultPrevented = true;
            consumed = true;
        }
    };
}
