#pragma once

#include "UI/UIDef.h"
#include "UI/Core/UIEvent.h"

#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <cstdint>
#include <string>

namespace NLS::UI
{
    class UIElement;

    // The event classes the graph dispatcher understands. These are the semantic classes a control callback
    // receives, not the raw input device type.
    enum class UIEventClass : uint8_t
    {
        PointerDown,
        PointerUp,
        PointerMove,
        PointerCancel,
        PointerEnter,
        PointerLeave,
        Click,
        ContextClick,
        Scroll,
        KeyDown,
        KeyUp,
        TextInput,
        Change,
        GeometryChanged,
        FocusIn,
        FocusOut,
        Navigation,
        Tooltip,
        DragEnter,
        DragUpdated,
        DragPerform,
        DragExit,
        ValidateCommand,
        ExecuteCommand,
        ImeCompositionUpdate,
        ImeCompositionCommit,
        ImeCompositionCancel,
        WindowDpiChanged,
        WindowSafeAreaChanged,
        Submit,
        Cancel
    };

    class NLS_UI_API EventBase
    {
    public:
        explicit EventBase(UIEventClass eventClass);
        virtual ~EventBase() = default;

        [[nodiscard]] UIEventClass GetEventClass() const { return m_eventClass; }
        [[nodiscard]] bool IsPropagationStopped() const { return m_propagationStopped; }
        [[nodiscard]] bool IsDefaultPrevented() const { return m_defaultPrevented; }

        void StopPropagation() { m_propagationStopped = true; }
        void PreventDefault() { m_defaultPrevented = true; }

        void SetTarget(UIElement* target) { m_target = target; }
        [[nodiscard]] UIElement* GetTarget() const { return m_target; }
        void SetCurrentTarget(UIElement* target) { m_currentTarget = target; }
        [[nodiscard]] UIElement* GetCurrentTarget() const { return m_currentTarget; }

        void SetPhase(UIEventPhase phase) { m_phase = phase; }
        [[nodiscard]] UIEventPhase GetPhase() const { return m_phase; }

        void SetTimestamp(uint64_t timestamp) { m_timestamp = timestamp; }
        [[nodiscard]] uint64_t GetTimestamp() const { return m_timestamp; }

    private:
        UIEventClass m_eventClass;
        UIElement* m_target = nullptr;
        UIElement* m_currentTarget = nullptr;
        UIEventPhase m_phase = UIEventPhase::Target;
        uint64_t m_timestamp = 0u;
        bool m_propagationStopped = false;
        bool m_defaultPrevented = false;
    };

    class NLS_UI_API PointerEventBase : public EventBase
    {
    public:
        explicit PointerEventBase(UIEventClass eventClass);

        NLS::Maths::Vector2 position{};
        NLS::Maths::Vector2 delta{};
        uint32_t pointerId = 0u;
        uint32_t button = 0u;
        uint32_t modifiers = 0u;
        bool requestPointerCapture = false;
        bool pointerCaptureLost = false;
    };

    class NLS_UI_API MouseEventBase : public PointerEventBase
    {
    public:
        explicit MouseEventBase(UIEventClass eventClass);
        uint32_t clickCount = 1u;
    };

    class NLS_UI_API KeyboardEventBase : public EventBase
    {
    public:
        explicit KeyboardEventBase(UIEventClass eventClass);

        uint32_t keyCode = 0u;
        uint32_t character = 0u;
        uint32_t modifiers = 0u;
        bool isRepeat = false;
        std::string text{};
    };

    class NLS_UI_API ScrollEvent : public EventBase
    {
    public:
        ScrollEvent();

        NLS::Maths::Vector2 position{};
        NLS::Maths::Vector2 delta{};
        uint32_t modifiers = 0u;
    };

    class NLS_UI_API GeometryChangedEvent : public EventBase
    {
    public:
        GeometryChangedEvent();

        NLS::Maths::Rect oldRect{};
        NLS::Maths::Rect newRect{};
    };

    class NLS_UI_API ImeCompositionEvent : public EventBase
    {
    public:
        explicit ImeCompositionEvent(UIEventClass eventClass);

        std::string text{};
        uint32_t replaceBeforeBytes = 0u;
        uint32_t replaceAfterBytes = 0u;
    };

    class NLS_UI_API ValueChangeEvent : public EventBase
    {
    public:
        ValueChangeEvent();
    };

    class NLS_UI_API SubmitEvent : public EventBase
    {
    public:
        SubmitEvent();
    };

    class NLS_UI_API CancelEvent : public EventBase
    {
    public:
        CancelEvent();
    };

    class NLS_UI_API WindowMetricsEvent : public EventBase
    {
    public:
        explicit WindowMetricsEvent(UIEventClass eventClass);

        float dpiScale = 1.0f;
        NLS::Maths::Vector2 viewportSize{};
    };

    class NLS_UI_API FocusEvent : public EventBase
    {
    public:
        explicit FocusEvent(UIEventClass eventClass);
    };

    class NLS_UI_API NavigationEvent : public EventBase
    {
    public:
        NavigationEvent();

        UIFocusDirection direction = UIFocusDirection::None;
    };

    class NLS_UI_API TooltipEvent : public EventBase
    {
    public:
        TooltipEvent();

        std::string text{};
        NLS::Maths::Rect rect{};
    };

    class NLS_UI_API DragEvent : public EventBase
    {
    public:
        explicit DragEvent(UIEventClass eventClass);

        NLS::Maths::Vector2 position{};
        uint32_t modifiers = 0u;
    };

    enum class UICommand : uint8_t
    {
        Cut,
        Copy,
        Paste,
        SelectAll,
        Delete,
        UndoRedo
    };

    class NLS_UI_API UICommandEvent : public EventBase
    {
    public:
        UICommandEvent(UIEventClass eventClass, UICommand command);
        [[nodiscard]] UICommand GetCommand() const { return m_command; }

    private:
        UICommand m_command;
    };

    template <typename T>
    class ChangeEvent final : public EventBase
    {
    public:
        ChangeEvent(const T& previousValue, const T& newValue)
            : EventBase(UIEventClass::Change), previousValue(previousValue), newValue(newValue)
        {
        }

        T previousValue{};
        T newValue{};
    };
}
