#include "Inspector/NativeReflectionAdapter.h"
#include "Inspector/EditorObjectResolver.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <iterator>

#include <Components/Component.h>
#include <Components/TransformComponent.h>
#include <GameObject.h>
#include <Reflection/Field.h>
#include <Scripting/ScriptComponent.h>

#include "Inspector/PropertyTypeTraits.h"
#include "Inspector/PrefabInspectorSupport.h"
#include "Inspector/ScriptSerializedAdapter.h"

namespace NLS::Editor
{
namespace
{
uint64_t HashCombine(uint64_t seed, const uint64_t value)
{
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U));
}

uint64_t HashString(const std::string& value)
{
    return static_cast<uint64_t>(std::hash<std::string>{}(value));
}

bool HaveMatchingType(const meta::Type& left, const meta::Type& right)
{
    // A module reload gives the same type a new id, so the stable key is the
    // fallback identity. The array flag still has to match, or "int" would
    // compare equal to "Array<int>".
    return left.IsValid() && right.IsValid() &&
        (left == right || (left.GetKey() == right.GetKey() && left.IsArray() == right.IsArray()));
}

std::vector<Engine::Component*> GetComponentsInOrder(Engine::GameObject& gameObject)
{
    std::vector<Engine::Component*> components;
    components.reserve(gameObject.GetComponents().size());
    for (const auto& component : gameObject.GetComponents())
    {
        if (component != nullptr)
            components.push_back(component.get());
    }
    return components;
}

size_t GetComponentTypeOccurrence(
    const std::vector<Engine::Component*>& components,
    const size_t index)
{
    if (index >= components.size() || components[index] == nullptr)
        return 0u;

    size_t occurrence = 0u;
    for (size_t candidateIndex = 0u; candidateIndex < index; ++candidateIndex)
    {
        const auto* candidate = components[candidateIndex];
        if (candidate != nullptr && HaveMatchingType(candidate->GetType(), components[index]->GetType()))
            ++occurrence;
    }
    return occurrence;
}

Engine::Component* FindComponentByTypeOccurrence(
    Engine::GameObject& gameObject,
    const meta::Type& type,
    const size_t occurrence)
{
    size_t matchedOccurrence = 0u;
    for (const auto& component : gameObject.GetComponents())
    {
        if (component == nullptr || !HaveMatchingType(component->GetType(), type))
            continue;
        if (matchedOccurrence == occurrence)
            return component.get();
        ++matchedOccurrence;
    }
    return nullptr;
}

std::string FormatComponentDisplayName(const std::string_view typeName)
{
    constexpr std::string_view suffix = "Component";
    const auto separator = typeName.rfind("::");
    const auto leafStart = separator == std::string_view::npos ? 0u : separator + 2u;
    const auto leaf = typeName.substr(leafStart);
    if (leaf.size() <= suffix.size() || !leaf.ends_with(suffix))
        return FormatInspectorDisplayName(typeName);

    auto trimmedLength = typeName.size() - suffix.size();
    while (trimmedLength > leafStart &&
        std::isspace(static_cast<unsigned char>(typeName[trimmedLength - 1u])) != 0)
    {
        --trimmedLength;
    }
    return FormatInspectorDisplayName(typeName.substr(0u, trimmedLength));
}
} // namespace

bool NativeReflectionAdapter::CanBuild(const InspectorTargetSet& targets) const
{
    if (targets.Empty())
        return false;

    return std::all_of(targets.targets.begin(), targets.targets.end(), [](const InspectorTargetHandle& target)
    {
        return target.IsObjectTarget() && ResolveObject(target) != nullptr;
    });
}

uint64_t NativeReflectionAdapter::GetStructureVersion(const InspectorTargetSet& targets) const
{
    uint64_t version = 0xcbf29ce484222325ULL;
    for (const auto& handle : targets.targets)
    {
        const auto* object = ResolveObject(handle);
        if (object == nullptr)
            return 0u;

        if (handle.objectIdentifier.IsValid())
        {
            version = HashCombine(version, static_cast<uint64_t>(handle.objectIdentifier.localIdentifierInFile));
            version = HashCombine(
                version,
                static_cast<uint64_t>(static_cast<int32_t>(handle.objectIdentifier.fileType)));
            version = HashCombine(version, HashString(handle.objectIdentifier.guid.ToString()));
        }
        else
        {
            version = HashCombine(version, static_cast<uint64_t>(handle.instanceId));
        }
        version = HashCombine(version, HashString(object->GetType().GetName()));

        if (const auto* scriptComponent = dynamic_cast<const NLS::Scripting::ScriptComponent*>(object))
        {
            version = HashCombine(
                version,
                ScriptSerializedAdapter::GetComponentStructureVersion(*scriptComponent));
        }

        const auto* gameObject = dynamic_cast<const Engine::GameObject*>(object);
        if (gameObject == nullptr)
            continue;

        for (const auto& component : gameObject->GetComponents())
        {
            if (!component)
                continue;
            version = HashCombine(version, static_cast<uint64_t>(component->GetInstanceID()));
            version = HashCombine(version, HashString(component->GetType().GetName()));
            if (const auto* scriptComponent = dynamic_cast<const NLS::Scripting::ScriptComponent*>(component.get()))
                version = HashCombine(
                    version,
                    ScriptSerializedAdapter::GetComponentStructureVersion(*scriptComponent));
        }
    }
    return version;
}

InspectorPresentation NativeReflectionAdapter::BuildPresentation(
    const InspectorTargetSet& targets,
    const InspectorBuildContext&) const
{
    InspectorPresentation presentation;
    presentation.targets = targets;
    presentation.targets.Normalize();
    presentation.structureVersion = GetStructureVersion(presentation.targets);
    if (targets.Empty())
        return presentation;

    const auto& primary = targets.targets.front();
    auto* object = ResolveObject(primary);
    if (object == nullptr)
        return presentation;

    if (auto* gameObject = dynamic_cast<Engine::GameObject*>(object))
    {
        PropertyNode gameObjectNode;
        gameObjectNode.path = PropertyPath("GameObject");
        gameObjectNode.displayName = targets.targets.size() == 1u
            ? gameObject->GetName()
            : std::to_string(targets.targets.size()) + " GameObjects";
        gameObjectNode.kind = InspectorPropertyKind::Struct;
        gameObjectNode.valueType = gameObject->GetType();
        gameObjectNode.target = primary;
        gameObjectNode.structuralVersion = presentation.structureVersion;
        SetPropertyNodeTargets(gameObjectNode, targets.targets);

        const auto addHeaderProperty = [&](const std::string_view name, const std::string_view label,
                                           const InspectorPropertyKind kind, const meta::Type& valueType)
        {
            PropertyNode property;
            property.path = PropertyPath("GameObject").Field(name);
            property.fieldName = std::string(name);
            property.displayName = std::string(label);
            property.kind = kind;
            property.valueType = valueType;
            property.ownerTypeName = NLS_TYPEOF(Engine::GameObject).GetName();
            property.target = primary;
            SetPropertyNodeTargets(property, targets.targets);
            presentation.auxiliary.push_back(std::move(property));
        };
        addHeaderProperty("active", "Active", InspectorPropertyKind::Boolean, NLS_TYPEOF(bool));
        addHeaderProperty("name", "Name", InspectorPropertyKind::String, NLS_TYPEOF(std::string));
        addHeaderProperty("iconId", "Icon", InspectorPropertyKind::String, NLS_TYPEOF(std::string));
        addHeaderProperty("tag", "Tag", InspectorPropertyKind::String, NLS_TYPEOF(std::string));
        addHeaderProperty("layer", "Layer", InspectorPropertyKind::SignedInteger32, NLS_TYPEOF(int32_t));
        addHeaderProperty("staticEditorFlags", "Static", InspectorPropertyKind::SignedInteger32, NLS_TYPEOF(int32_t));

        std::vector<Engine::GameObject*> selectedObjects;
        selectedObjects.reserve(targets.targets.size());
        for (const auto& handle : targets.targets)
        {
            auto* selected = dynamic_cast<Engine::GameObject*>(ResolveObject(handle));
            if (selected == nullptr)
                return presentation;
            selectedObjects.push_back(selected);
        }

        const auto primaryComponents = GetComponentsInOrder(*gameObject);
        for (size_t componentIndex = 0u; componentIndex < primaryComponents.size(); ++componentIndex)
        {
            auto* primaryComponent = primaryComponents[componentIndex];
            if (primaryComponent == nullptr)
                continue;

            const auto componentOccurrence = GetComponentTypeOccurrence(primaryComponents, componentIndex);
            const auto componentPath = gameObjectNode.path
                .Field("Components")
                .Field(primaryComponent->GetType().GetName())
                .Index(componentOccurrence);
            const bool isTransform = primaryComponent->GetType() == NLS_TYPEOF(Engine::TransformComponent);
            std::vector<InspectorTargetHandle> componentTargets;
            componentTargets.reserve(selectedObjects.size());
            for (auto* selected : selectedObjects)
            {
                auto* matchedComponent = FindComponentByTypeOccurrence(
                    *selected,
                    primaryComponent->GetType(),
                    componentOccurrence);
                if (matchedComponent == nullptr)
                {
                    componentTargets.clear();
                    break;
                }

                componentTargets.push_back(InspectorTargetHandle::FromObject(
                    *matchedComponent,
                    InspectorTargetKind::NativeObject));
            }
            if (componentTargets.size() != selectedObjects.size())
                continue;

            PropertyNode componentNode;
            componentNode.path = componentPath;
            componentNode.fieldName = primaryComponent->GetType().GetName();
            componentNode.displayName = FormatComponentDisplayName(componentNode.fieldName);
            componentNode.kind = InspectorPropertyKind::Struct;
            componentNode.valueType = primaryComponent->GetType();
            componentNode.target = componentTargets.front();
            componentNode.isComponent = true;
            componentNode.isTransform = isTransform;
            componentNode.structuralVersion = presentation.structureVersion;
            SetPropertyNodeTargets(componentNode, std::move(componentTargets));
            if (const auto* scriptComponent = dynamic_cast<const NLS::Scripting::ScriptComponent*>(primaryComponent))
                componentNode.displayName = ScriptSerializedAdapter::GetComponentDisplayName(*scriptComponent);
            gameObjectNode.children.push_back(std::move(componentNode));
        }

        // Removed Component overrides have no live object; the Inspector renders them as a
        // non-expandable titlebar with a Revert action instead of a property body.
        const auto removedComponents = GetRemovedPrefabComponents(targets);
        size_t removedOccurrence = 0u;
        for (const auto& removed : removedComponents)
        {
            PropertyNode removedNode;
            removedNode.path = gameObjectNode.path
                .Field("Components")
                .Field(removed.typeName)
                .Field("removed")
                .Index(removedOccurrence++);
            removedNode.fieldName = removed.typeName;
            removedNode.displayName = removed.displayName;
            removedNode.kind = InspectorPropertyKind::Struct;
            removedNode.valueType = meta::Type::GetFromName(removed.typeName);
            removedNode.target = primary;
            removedNode.isComponent = true;
            removedNode.isRemovedComponent = true;
            removedNode.prefabSourceObjectId = removed.sourceObjectId;
            removedNode.structuralVersion = presentation.structureVersion;
            SetPropertyNodeTargets(removedNode, {primary});
            gameObjectNode.children.push_back(std::move(removedNode));
        }

        presentation.roots.push_back(std::move(gameObjectNode));
        return presentation;
    }

    PropertyNode root;
    root.path = PropertyPath(object->GetType().GetName());
    root.displayName = FormatInspectorDisplayName(object->GetType().GetName());
    root.kind = InspectorPropertyKind::Struct;
    root.valueType = object->GetType();
    root.target = primary;
    root.structuralVersion = presentation.structureVersion;
    if (const auto* component = dynamic_cast<const Engine::Component*>(object))
    {
        root.isComponent = true;
        root.isTransform = dynamic_cast<const Engine::TransformComponent*>(component) != nullptr;
        root.displayName = FormatComponentDisplayName(object->GetType().GetName());
    }
    SetPropertyNodeTargets(root, targets.targets);
    if (const auto* scriptComponent = dynamic_cast<const NLS::Scripting::ScriptComponent*>(object))
        root.displayName = ScriptSerializedAdapter::GetComponentDisplayName(*scriptComponent);
    presentation.roots.push_back(std::move(root));
    return presentation;
}

Object* NativeReflectionAdapter::ResolveObject(const InspectorTargetHandle& handle)
{
    if (!handle.IsObjectTarget())
        return nullptr;

    // Single shared resolver: persistent identifier first, draw-frame cache as
    // the fallback for transient selections that have no identifier yet.
    return EditorObjectResolver::Resolve(handle, ObjectResolutionMode::IdentifierThenCache);
}

} // namespace NLS::Editor
