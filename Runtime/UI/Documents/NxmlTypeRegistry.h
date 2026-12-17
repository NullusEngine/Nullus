#pragma once

#include "UI/UIDef.h"
#include "Guid.h"
#include "Reflection/Field.h"
#include "Reflection/Type.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::meta
{
    class Variant;
}

namespace NLS::UI
{
    class UIElement;

    struct NxmlAttributeDescriptor
    {
        std::string name;
        meta::Field field;
    };

    struct NxmlTypeDescriptor
    {
        std::string xmlType;
        std::string qualifiedName;
        meta::Type type;
        std::vector<NxmlAttributeDescriptor> attributes;
    };

    // Reflection-backed NXML type and attribute lookup. There is no generated
    // NXML table: every descriptor is rebuilt from the same MetaParser
    // reflection data that scripts and the editor use.
    class NLS_UI_API NxmlTypeRegistry final
    {
    public:
        [[nodiscard]] static const NxmlTypeDescriptor* Find(std::string_view xmlType);

        /** @brief Finds the descriptor registered for a reflected class, or
         *  null when the class is not a NXML type. */
        [[nodiscard]] static const NxmlTypeDescriptor* Find(const meta::Type& type);
        [[nodiscard]] static std::span<const NxmlTypeDescriptor> All();

        [[nodiscard]] static std::unique_ptr<UIElement> Create(
            const NxmlTypeDescriptor& descriptor, std::string name, const NLS::Guid& nodeGuid);
        [[nodiscard]] static bool SetAttribute(UIElement& element, const NxmlTypeDescriptor& descriptor,
            std::string_view name, std::string_view value);

        /** @brief True when a reflected type can be written from an attribute
         *  string: enum, bool, integer, floating point or std::string.
         *  Arrays and aggregate types are rejected.
         */
        [[nodiscard]] static bool IsScalarType(const meta::Type& type);

        /** @brief Parses one attribute string into a Variant carrying the
         *  field's exact type, so FieldSetter never reinterprets memory.
         */
        [[nodiscard]] static bool ParseAttributeValue(
            const meta::Type& type, std::string_view text, meta::Variant& value);
    };
}
