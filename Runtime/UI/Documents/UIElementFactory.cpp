#include "UI/Documents/UIElementFactory.h"

#include "UI/Core/UIElement.h"
#include "UI/Documents/NxmlTypeRegistry.h"

#include "Reflection/Enum.h"
#include "Reflection/Field.h"
#include "Reflection/Function.h"
#include "Reflection/RuntimeMetaProperties.h"

#include <algorithm>
#include <map>
#include <string_view>
#include <utility>

namespace NLS::UI
{
namespace
{
    // Controls declare the tag(s) they answer for with ElementType meta on their own CLASS
    // line, exactly as controls declare [UxmlElement]. Discovery scans the reflection
    // registry for that declaration, so adding a control never touches this file: its class
    // registration (MetaParser) is the registration. Tags with no declaring class -- Panel,
    // ListView and friends -- stay plain elements.
    [[nodiscard]] const std::map<UIElementType, meta::Type>& ControlTypes()
    {
        static const std::map<UIElementType, meta::Type> types = []()
        {
            std::map<UIElementType, meta::Type> result;
            for (const auto& derived : NLS_TYPEOF(UIElement).GetDerivedTypes(true))
            {
                const auto* elementType = derived.GetMeta().GetProperty<meta::ElementType>();
                if (elementType == nullptr)
                    continue;
                if (!derived.GetStaticMethod("ConstructElement",
                        meta::Invokable::CreateSignature<std::string, NLS::Guid>()).IsValid())
                    continue;
                for (const auto& name : elementType->Names())
                {
                    const auto tag = ElementTypeFromString(name);
                    if (tag != UIElementType::Unknown)
                        result.emplace(tag, derived);
                }
            }
            return result;
        }();
        return types;
    }

    [[nodiscard]] meta::Type FindControlType(const UIElementType type)
    {
        const auto& types = ControlTypes();
        const auto found = types.find(type);
        return found == types.end() ? meta::Type{} : found->second;
    }

    [[nodiscard]] std::unique_ptr<UIElement> CreateViaReflection(
        const meta::Type& reflectedType, std::string name, const NLS::Guid& nodeGuid)
    {
        const auto& constructor = reflectedType.GetStaticMethod("ConstructElement",
            meta::Invokable::CreateSignature<std::string, NLS::Guid>());
        if (!constructor.IsValid())
            return nullptr;
        auto result = constructor.Invoke(std::move(name), nodeGuid);
        return result.IsValid() ? std::unique_ptr<UIElement>(result.GetValue<UIElement*>()) : nullptr;
    }
}

std::unique_ptr<UIElement> CreateElement(const UIElementType type, std::string name, const NLS::Guid& nodeGuid)
{
    // A tag with a class behind it gets that class. This is the whole point: `UIElement(UIElementType::TextField, ...)`
    // produces an element that CARRIES the tag and has none of the behaviour, and every call site that did that before
    // was silently building a field that could not be typed into.
    if (const auto reflectedType = FindControlType(type); reflectedType)
    {
        if (auto created = CreateViaReflection(reflectedType, std::move(name), nodeGuid))
            return created;
    }

    // Layout-only nodes have no control-specific implementation.
    return std::make_unique<UIElement>(type, std::move(name), nodeGuid);
}

std::unique_ptr<UIElement> CreateElementByName(const std::string& typeName, std::string name,
    const NLS::Guid& nodeGuid)
{
    // Reuses UICommon.h's table rather than restating it. A second spellings table is how a document writer and a
    // document reader drift apart one control type at a time.
    const auto type = ElementTypeFromString(typeName);

    // Unknown is the parse failure, and it is also a real enum value -- so this cannot distinguish "the name was
    // wrong" from "the document asked for Unknown". A document cannot usefully ask for Unknown, so treating it as a
    // failure is right; a container that loaded for a misspelled control name would hide the typo.
    if (type == UIElementType::Unknown)
        return nullptr;

    return CreateElement(type, std::move(name), nodeGuid);
}

std::unique_ptr<UIElement> CreateDocumentElement(const UIElementType type, std::string name,
    const NLS::Guid& nodeGuid)
{
    const auto reflectedType = FindControlType(type);
    if (!reflectedType)
        return CreateElement(type, std::move(name), nodeGuid);

    return CreateViaReflection(reflectedType, std::move(name), nodeGuid);
}

meta::Type GetControlReflectionType(const UIElementType type)
{
    return FindControlType(type);
}

std::vector<std::string> GetControlNxmlPropertyNames(const UIElementType type)
{
    // One source of truth: the reflection registry owns the attribute spelling,
    // so this cannot drift from the names the loader actually accepts.
    std::vector<std::string> names;
    const auto reflectedType = GetControlReflectionType(type);
    const auto* descriptor = NxmlTypeRegistry::Find(reflectedType);
    if (descriptor == nullptr)
        return names;
    names.reserve(descriptor->attributes.size());
    for (const auto& attribute : descriptor->attributes)
        names.push_back(attribute.name);
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

bool ApplyControlNxmlProperty(const UIElementType type, UIElement& element,
    const std::string& name, const std::string& value)
{
    // The registry path is the one the document loader uses; reusing it here
    // removes the second name-matching and conversion implementation.
    const auto reflectedType = GetControlReflectionType(type);
    const auto* descriptor = NxmlTypeRegistry::Find(reflectedType);
    if (descriptor == nullptr)
        return false;
    return NxmlTypeRegistry::SetAttribute(element, *descriptor, name, value);
}

bool HasControlClass(const UIElementType type)
{
    return static_cast<bool>(FindControlType(type));
}
} // namespace NLS::UI
