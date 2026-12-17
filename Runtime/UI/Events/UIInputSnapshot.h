#pragma once

#include "UI/UIDef.h"
#include "UI/Events/FocusManager.h"
#include "UI/Events/KeyboardRouter.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::UI
{
    // One frame of input, as the host saw it.
    //
    // This exists so a control can act on what the user did without reading the host's input API.
    // The numeric property control used to poll ImGui directly -- IsKeyPressed, GetClipboardText,
    // the modifier flags and the character queue -- which meant a core control could only run
    // inside an ImGui window. A control that takes a snapshot instead can be driven by any host that
    // can fill one in, and the host that fills it is the only place that has to know how its input
    // works.
    //
    // Keys are Win32 virtual-key codes, the same space KeyboardRouter::OnKey takes, so a host
    // translates once at the boundary rather than at each control.
    struct UIInputSnapshot
    {
        // Held this frame. A control reads these as continuous state -- a drag modifier, a caret
        // that moves while a key is down.
        bool shiftHeld = false;
        bool controlHeld = false;
        bool altHeld = false;

        // Pressed this frame, ignoring repeats: one entry on the frame the key goes down and none
        // while it stays down. This is the edge, which is what a command wants -- a commit key that
        // repeated would commit the same value several times while the user held it.
        std::vector<uint32_t> pressedKeys;

        // Pressed this frame, including auto-repeat. A caret that moves or a character that deletes
        // while a key is held reads this; the edge list is what a command reads.
        std::vector<uint32_t> repeatedKeys;

        // Characters the platform queued this frame, already filtered to the ones the control
        // accepts. Wide characters are what the platform reports; this is a contract for text a
        // control may insert as-is.
        std::string typedText;

        // Released this frame.
        bool leftButtonPressed = false;
        bool leftButtonReleased = false;
        bool leftButtonDown = false;
        // The press and release landed on the same control, which is what a click is. Kept separate
        // from the two edges because a control that opened a drag wants the release even when it
        // happened elsewhere.
        bool clicked = false;
        bool doubleClicked = false;

        // The pointer moved this frame, in the host's own units. A drag adds this rather than
        // reading an absolute position: the host removes any cursor-warp compensation before
        // writing it, so a drag that warped the pointer does not undo itself.
        float pointerDeltaX = 0.0f;
        float pointerDeltaY = 0.0f;

        // Where the pointer is over the control, in the control's own space. A host fills this from
        // the hit test it already performs; a control that is not hovered still receives the frame,
        // with this false.
        bool hovered = false;

        // The host's clipboard, for a control that copies and pastes. Empty when it has none.
        std::string clipboardText;

        [[nodiscard]] bool ModifiersAllowText() const { return !controlHeld && !altHeld; }

        [[nodiscard]] uint32_t ModifierMask() const
        {
            return (shiftHeld ? UIInputModifierShift : 0u) |
                (controlHeld ? UIInputModifierControl : 0u);
        }

        [[nodiscard]] bool WasPressed(const uint32_t keyCode) const
        {
            for (const auto code : pressedKeys)
            {
                if (code == keyCode)
                    return true;
            }
            return false;
        }

        // The same question including auto-repeat, for a key that should keep acting while held.
        [[nodiscard]] bool WasRepeated(const uint32_t keyCode) const
        {
            for (const auto code : repeatedKeys)
            {
                if (code == keyCode)
                    return true;
            }
            return false;
        }
    };

    // The keys a text-editing control reads, as Win32 virtual-key codes.
    //
    // Named here rather than spelled as numbers in each control: the numeric field and the vector
    // field's axis editors all drive the same KeyboardRouter, and a literal 37 in one of them is a
    // left arrow only for as long as nobody mistypes it.
    namespace UIKeys
    {
        inline constexpr uint32_t LeftArrow = 37u;
        inline constexpr uint32_t RightArrow = 39u;
        inline constexpr uint32_t Backspace = 8u;
        inline constexpr uint32_t Delete = 127u;
        inline constexpr uint32_t Enter = 13u;
        inline constexpr uint32_t Escape = 27u;
        inline constexpr uint32_t Tab = 9u;
        inline constexpr uint32_t Home = 36u;
        inline constexpr uint32_t End = 35u;
        inline constexpr uint32_t KeyA = 65u;
        inline constexpr uint32_t KeyC = 67u;
        inline constexpr uint32_t KeyV = 86u;
        inline constexpr uint32_t KeyX = 88u;
        inline constexpr uint32_t KeyZ = 90u;
    }
}
