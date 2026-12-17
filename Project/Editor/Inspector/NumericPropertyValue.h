#pragma once

#include "Inspector/InspectorTypes.h"
#include <UI/Controls/NumericField.h>
#include <array>
#include <optional>
#include <span>

namespace NLS::Editor
{
    struct NumericVectorValue
    {
        std::array<NLS::UI::NumericValue, 4> values;
        size_t count = 0u;
    };

    // Numeric representation and metadata are independent of the window host.
    struct NumericPropertyValue
    {
        static bool SupportsNumeric(InspectorPropertyKind kind);
        static std::optional<NLS::UI::NumericValue> ReadNumeric(const meta::Variant& value);
        static meta::Variant WriteNumeric(const NLS::UI::NumericValue& value);
        static bool NumericOptions(const PropertyNode& property, const NLS::UI::NumericValue& value,
            NLS::UI::NumericFieldOptions& options, std::string& error);
        static bool SupportsVector(InspectorPropertyKind kind);
        static std::optional<NumericVectorValue> ReadVector(const meta::Variant& value);
        static std::optional<meta::Variant> WriteVector(const meta::Variant& original,
            const NumericVectorValue& value, uint64_t components);
        static uint64_t MixedVectorComponents(const meta::Variant& primary,
            std::span<const meta::Variant> targets);
    };
}
