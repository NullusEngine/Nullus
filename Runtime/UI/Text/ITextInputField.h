#pragma once

#include "UI/UIDef.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace NLS::UI
{
    // What a text field must expose to the shared KeyboardTextEditor handler. This mirrors the field-facing interface of
    // : the handler owns editing, the field owns filtering and the value notification.
    class ITextInputField
    {
    public:
        virtual ~ITextInputField() = default;

        [[nodiscard]] virtual bool HasFocus() const = 0;
        [[nodiscard]] virtual bool HasMouseCapture() const = 0;
        virtual void CaptureMouse() = 0;
        virtual void ReleaseMouse() = 0;

        virtual void SyncTextEngine() = 0;
        virtual void UpdateText(std::string_view value) = 0;
        [[nodiscard]] virtual std::string CullString(std::string_view value) const = 0;
        [[nodiscard]] virtual bool AcceptCharacter(uint32_t codepoint) const = 0;

        [[nodiscard]] virtual bool DoubleClickSelectsWord() const = 0;
        [[nodiscard]] virtual bool TripleClickSelectsLine() const = 0;
    };
}
