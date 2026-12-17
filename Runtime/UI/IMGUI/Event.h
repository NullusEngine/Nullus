#pragma once

#include "UI/UIDef.h"

#include <Math/Vector2.h>

#include <cstdint>
#include <string>

namespace NLS::IMGUI
{
    // The event types IMGUI code switches on. Names and ordering follow EventType closely; the ones that
    // only exist editor (ValidateCommand/ExecuteCommand) are kept so a later port of an editor
    // control does not need a translation table.
    enum class EventType : uint8_t
    {
        MouseDown,
        MouseUp,
        MouseMove,
        MouseDrag,
        KeyDown,
        KeyUp,
        TextInput,
        ScrollWheel,
        Repaint,
        Layout,
        DragUpdated,
        DragPerform,
        DragExited,
        Ignore,
        Used,
        ContextClick,
        ValidateCommand,
        ExecuteCommand,
        MouseEnterWindow,
        MouseLeaveWindow
    };

    enum class FocusType : uint8_t
    {
        Passive,
        Keyboard
    };

    // input modifiers are bit flags on Event. Keeping the same values means a control copied from the
    // reference switches on the same bits instead of on a private enum.
    inline constexpr uint32_t kModifierShift = 1u << 0u;
    inline constexpr uint32_t kModifierControl = 1u << 1u;
    inline constexpr uint32_t kModifierAlt = 1u << 2u;
    inline constexpr uint32_t kModifierCommand = 1u << 3u;

    // The event IMGUI is currently processing. One per thread.current.
    class NLS_UI_API Event final
    {
    public:
        EventType type = EventType::Ignore;
        NLS::Maths::Vector2 mousePosition{};
        NLS::Maths::Vector2 delta{};
        uint32_t button = 0u;
        uint32_t character = 0u;
        uint32_t keyCode = 0u;
        uint32_t modifiers = 0u;
        float scrollDelta = 0.0f;
        // Committed text from the host. Event carries a single character; this string is the UTF-8 form of
        // the same commit and is what lets a bridged editor field accept Chinese text.
        std::string text{};
        bool used = false;

        [[nodiscard]] bool shift() const { return (modifiers & kModifierShift) != 0u; }
        [[nodiscard]] bool control() const { return (modifiers & kModifierControl) != 0u; }
        [[nodiscard]] bool alt() const { return (modifiers & kModifierAlt) != 0u; }
        [[nodiscard]] bool command() const { return (modifiers & kModifierCommand) != 0u; }

        // Consumes the event for this frame. Event.Use() turns it into EventType.Used, which is exactly what
        // an outer GUI needs to know that a control claimed the event.
        void Use()
        {
            used = true;
            type = EventType::Used;
        }

        [[nodiscard]] static Event& Current();
        [[nodiscard]] static Event* CurrentOrNull();
        static void SetCurrent(Event* event);
    };
}
