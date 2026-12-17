#include "UI/Documents/NxmlTypeRegistry.h"

#include "UI/Core/UIElement.h"

#include "Reflection/Enum.h"
#include "Reflection/Function.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Reflection/Variant.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <map>
#include <string>
#include <utility>

namespace NLS::UI
{
namespace
{
    std::string KebabName(const std::string& value)
    {
        std::string name = value;
        if (name.rfind("m_", 0u) == 0u)
            name.erase(0u, 2u);
        std::string result;
        for (const char character : name)
        {
            if (character == ' ')
            {
                result.push_back('-');
                continue;
            }
            if (std::isupper(static_cast<unsigned char>(character)) && !result.empty() && result.back() != '-')
                result.push_back('-');
            result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
        }
        return result;
    }

    std::string AttributeName(const meta::Field& field)
    {
        if (const auto* display = field.GetMeta().GetProperty<meta::DisplayName>())
            return KebabName(display->value);
        return KebabName(field.GetName());
    }

    const meta::Field* FindAttribute(const NxmlTypeDescriptor& descriptor, const std::string_view name)
    {
        for (const auto& attribute : descriptor.attributes)
            if (attribute.name == name)
                return &attribute.field;
        return nullptr;
    }

    std::vector<NxmlTypeDescriptor> BuildRegistry()
    {
        std::vector<NxmlTypeDescriptor> result;
        // Enumerate the subclass family directly instead of scanning every
        // reflected type and filtering: the reflection table owns the edges.
        for (const auto& type : NLS_TYPEOF(UIElement).GetDerivedTypes(true))
        {
            if (!type.IsValid() || !type.IsClass())
                continue;

            const auto staticMethods = type.GetStaticMethods();
            const auto construct = std::find_if(staticMethods.begin(), staticMethods.end(),
                [](const meta::Function& function)
                {
                    return function.IsValid() && function.GetName() == "ConstructElement";
                });
            if (construct == staticMethods.end())
                continue;

            NxmlTypeDescriptor descriptor;
            const auto qualified = type.GetName();
            const auto separator = qualified.rfind("::");
            descriptor.xmlType = separator == std::string::npos ? qualified : qualified.substr(separator + 2u);
            descriptor.qualifiedName = qualified;
            descriptor.type = type;
            for (const auto& field : type.GetAllFields())
            {
                if (!field.IsValid() || field.IsReadOnly() || !NxmlTypeRegistry::IsScalarType(field.GetType()))
                    continue;
                descriptor.attributes.push_back({ AttributeName(field), field });
            }
            result.push_back(std::move(descriptor));
        }
        return result;
    }

    const std::vector<NxmlTypeDescriptor>& Registry()
    {
        static const auto registry = BuildRegistry();
        return registry;
    }
}

bool NxmlTypeRegistry::IsScalarType(const meta::Type& type)
{
    if (!type.IsValid() || type.IsArray())
        return false;
    switch (type.GetKind())
    {
    case meta::TypeKind::Bool:
    case meta::TypeKind::SignedInteger:
    case meta::TypeKind::UnsignedInteger:
    case meta::TypeKind::Float:
    case meta::TypeKind::String:
    case meta::TypeKind::Enum:
        return true;
    default:
        return false;
    }
}

bool NxmlTypeRegistry::ParseAttributeValue(const meta::Type& type, const std::string_view text,
    meta::Variant& value)
{
    // Text parsing belongs to the reflection layer; NXML only decides which
    // fields are attributes.
    return type.TryParseScalar(text, value);
}

const NxmlTypeDescriptor* NxmlTypeRegistry::Find(const std::string_view xmlType)
{
    for (const auto& descriptor : Registry())
        if (descriptor.xmlType == xmlType)
            return &descriptor;
    return nullptr;
}

const NxmlTypeDescriptor* NxmlTypeRegistry::Find(const meta::Type& type)
{
    if (!type.IsValid())
        return nullptr;
    for (const auto& descriptor : Registry())
        if (descriptor.type == type)
            return &descriptor;
    return nullptr;
}

std::span<const NxmlTypeDescriptor> NxmlTypeRegistry::All()
{
    return Registry();
}

std::unique_ptr<UIElement> NxmlTypeRegistry::Create(
    const NxmlTypeDescriptor& descriptor, std::string name, const NLS::Guid& nodeGuid)
{
    for (const auto& function : descriptor.type.GetStaticMethods())
    {
        if (!function.IsValid() || function.GetName() != "ConstructElement")
            continue;
        auto result = function.Invoke(std::move(name), nodeGuid);
        auto* element = result.GetValue<UIElement*>();
        return element != nullptr ? std::unique_ptr<UIElement>(element) : nullptr;
    }
    return nullptr;
}

bool NxmlTypeRegistry::SetAttribute(UIElement& element, const NxmlTypeDescriptor& descriptor,
    const std::string_view name, const std::string_view value)
{
    const auto* field = FindAttribute(descriptor, name);
    if (field == nullptr || field->IsReadOnly())
        return false;
    meta::Variant parsed;
    if (!ParseAttributeValue(field->GetType(), value, parsed))
        return false;
    meta::Variant instance(&element, descriptor.type, meta::raw_object);
    return field->SetValue(instance, parsed);
}
}
