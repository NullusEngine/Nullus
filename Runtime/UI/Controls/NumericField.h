#pragma once

#include "UI/UIDef.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace NLS::UI
{
    // Keep the property's representation throughout an edit. In particular, a 64-bit
    // integer must never make a round trip through either float or double.
    using NumericValue = std::variant<int8_t, uint8_t, int16_t, uint16_t, int32_t,
        uint32_t, int64_t, uint64_t, float, double>;

    struct NumericFieldOptions
    {
        double speed = 1.0;
        std::optional<NumericValue> minimum;
        std::optional<NumericValue> maximum;
    };

    struct NumericFieldEdit
    {
        NumericValue value = 0.0f;
        bool changed = false;
        bool completed = false;
        bool canceled = false;
        bool active = false;
    };

    // Numeric editing semantics shared by native UI hosts. Pointer coordinates,
    // text buffers, drawing, serialized properties and undo belong to the host.
    class NLS_UI_API NumericField
    {
    public:
        bool Synchronize(NumericValue value, NumericFieldOptions options = {}, bool mixed = false);
        void BeginDrag();
        NumericFieldEdit Drag(double pixels, bool fine = false, bool fast = false);
        NumericFieldEdit EndDrag();
        void BeginTextEdit();
        NumericFieldEdit CommitText(std::string_view text);
        NumericFieldEdit Cancel();

        [[nodiscard]] const NumericValue& GetValue() const { return m_value; }
        [[nodiscard]] bool IsActive() const { return m_mode != Mode::Idle; }
        [[nodiscard]] bool IsDragging() const { return m_mode == Mode::Drag; }
        [[nodiscard]] bool IsTextEditing() const { return m_mode == Mode::Text; }
        [[nodiscard]] bool IsMixed() const { return m_mixed; }
        [[nodiscard]] std::string FormatValue() const;
        /**
         * @brief Format a number without changing the current edit.
         * @param value Typed numeric value to display.
         * @return Shortest text that preserves the number at its native precision.
         */
        [[nodiscard]] static std::string FormatValue(const NumericValue& value);
        [[nodiscard]] const std::string& GetError() const { return m_error; }

    private:
        enum class Mode { Idle, Drag, Text };
        NumericFieldEdit Result(bool changed = false, bool completed = false, bool canceled = false) const;
        void Begin(Mode mode);

        NumericValue m_value = 0.0f;
        NumericValue m_initial = 0.0f;
        NumericFieldOptions m_options;
        Mode m_mode = Mode::Idle;
        double m_remainder = 0.0;
        bool m_changed = false;
        bool m_mixed = false;
        bool m_initialMixed = false;
        std::string m_error;
    };
}
