#include "Inspector/InspectorProjectionBuilder.h"

#include <algorithm>
#include <cctype>
#include <string>

#include "Inspector/NativeReflectionAdapter.h"
#include "Inspector/ObjectReferenceSupport.h"
#include "Inspector/PropertyTypeTraits.h"
#include "Inspector/InspectorRegistry.h"
#include "Inspector/ScriptSerializedAdapter.h"
#include "Serialization/SerializedObject.h"

#include <Scripting/ScriptComponent.h>

namespace NLS::Editor
{
namespace
{
std::string LowerAscii(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](const unsigned char character)
    {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

bool MatchesSearch(const PropertyNode& node, const std::string_view searchText)
{
    if (searchText.empty())
        return true;

    const auto needle = LowerAscii(std::string(searchText));
    return LowerAscii(node.displayName).find(needle) != std::string::npos ||
        LowerAscii(node.fieldName).find(needle) != std::string::npos ||
        LowerAscii(node.path.ToString()).find(needle) != std::string::npos ||
        LowerAscii(node.metadata.tooltip).find(needle) != std::string::npos;
}


PropertyNode BuildNode(
    const SerializedProperty& property,
    const InspectorTargetSet& targets,
    SerializedObject& owner)
{
    PropertyNode node;
    node.path = PropertyPath(std::string(property.GetPropertyPath()));
    node.fieldName = std::string(property.GetName());
    node.displayName = std::string(property.GetDisplayName());
    if (node.displayName == node.fieldName)
        node.displayName = FormatInspectorDisplayName(node.fieldName);
    node.kind = InspectorProjectionBuilder::GetPropertyKind(property);
    node.metadata = property.GetMetadata();
    if (!property.GetTooltip().empty())
        node.metadata.tooltip = std::string(property.GetTooltip());
    node.readOnly = property.IsReadOnly();
    node.valueState = property.GetValueState();
    node.prefabOverride = property.IsPrefabOverride()
        ? PrefabOverrideState::PropertyOverride
        : PrefabOverrideState::None;
    node.targets = targets.targets;
    if (const auto* primary = targets.Primary(); primary != nullptr)
        node.target = *primary;
    node.isFixedBuffer=property.IsFixedBuffer();
    node.fixedBufferSize=property.GetFixedBufferSize();

    // TypeTree owns serialization; labels and drawers come from the reflected
    // declaring field and the same metadata registry as the scene Inspector.
    const auto* stream = owner.GetPrimaryByteStream();
    const auto schema = stream ? stream->GetSchema() : nullptr;
    const auto* schemaNode = schema ? schema->FindPath(node.path.ToString()) : nullptr;
    if(schemaNode && schemaNode->typeId!=meta::InvalidTypeID) node.valueType=meta::Type(schemaNode->typeId,property.IsArray());
    if(!node.valueType.IsValid()) if(const auto value=property.GetValue();value.IsValid()) node.valueType=value.GetType();
    if (schemaNode != nullptr)
    {
        // Presentation metadata travels with the schema node so asset-backed
        // backends (importer drafts, project settings, materials) can describe
        // labels, tooltips, categories and advanced grouping without the
        // Inspector re-deriving them from field names or UI paths.
        if (!schemaNode->displayName.empty())
            node.displayName = schemaNode->displayName;
        if (!schemaNode->tooltip.empty())
            node.metadata.tooltip = schemaNode->tooltip;
        if (!schemaNode->ownerTypeName.empty())
            node.ownerTypeName = schemaNode->ownerTypeName;
        node.metadata.header = schemaNode->category;
        node.metadata.advanced = schemaNode->advanced;
        if (schemaNode->fieldId != 0u)
            node.fieldId = schemaNode->fieldId;
    }
    const auto* parent = schemaNode ? schema->FindNode(schemaNode->parent) : nullptr;
    if (parent)
        node.ownerTypeName = parent->typeName;
    if (parent && parent->typeId != meta::InvalidTypeID)
    {
        const meta::Type declaringType(parent->typeId);
        node.ownerTypeName = declaringType.GetName();
        if (declaringType.IsValid())
            for (const auto& field : declaringType.GetFields())
                if (field.GetName() == node.fieldName)
                {
                    node.ownerTypeName=field.GetClassType().GetName();
                    node.metadata = InspectorMetadataRegistry::Get().Resolve(
                        declaringType,field.GetName(),BuildEditorPropertyMetadata(field));
                    node.readOnly |= node.metadata.readOnly;
                    if (!node.metadata.displayName.empty()) node.displayName = node.metadata.displayName;
                    if (const auto* primary = targets.Primary();
                        primary != nullptr && primary->kind == InspectorTargetKind::ProjectSettings)
                    {
                        auto defaults = declaringType.GetDynamicConstructor().Invoke();
                        if (void* raw = defaults.GetRawPointer())
                            defaults = meta::Variant(raw, declaringType, meta::raw_object);
                        if (defaults.IsValid())
                            node.defaultValue = field.GetValue(defaults);
                    }
                    break;
                }
    }

    // Asset references such as NLS::UI::UIDocumentReference persist a value
    // type (an AssetId plus a resource path), so their byte stream node is a
    // structured field. Classify them by the declared value type so the shared
    // object reference drawer owns the picker, drop target, Clear and Ping.
    // Without this the field renders as an expandable struct whose child edits
    // the accessor backend cannot commit, leaving the reference unassignable.
    if (node.valueType.IsValid() && IsSupportedInspectorObjectReferenceType(node.valueType))
        node.kind = InspectorPropertyKind::ObjectReference;
    if (node.valueType.IsValid())
    {
        const auto reflectedKind = GetInspectorPropertyKind(node.valueType);
        if (node.kind == InspectorPropertyKind::Struct && reflectedKind != InspectorPropertyKind::Struct)
            node.kind = reflectedKind;
    }

    if (const auto* primary = targets.Primary(); primary != nullptr)
    {
        if (const auto* script = dynamic_cast<const Scripting::ScriptComponent*>(
                NativeReflectionAdapter::ResolveObject(*primary)); script != nullptr)
        {
            ScriptSerializedAdapter::ApplyPropertyPresentation(*script, node);
        }
    }

    if (node.kind == InspectorPropertyKind::Enum && node.metadata.flags)
        node.kind = InspectorPropertyKind::Flags;
    if (node.kind == InspectorPropertyKind::Unsupported && node.diagnostic.empty())
        node.diagnostic = "No safe inspector drawer is registered for '" +
            std::string(property.GetExactTypeName()) + "'.";
    if (node.defaultValue.IsValid())
    {
        const auto current = property.GetValue();
        node.modifiedFromDefault = !current.IsValid() || current.ToString() != node.defaultValue.ToString();
    }
    return node;
}
} // namespace
InspectorPropertyKind InspectorProjectionBuilder::GetPropertyKind(const SerializedProperty& property)
{
    if (property.IsArray())
        return InspectorPropertyKind::Array;

    switch (property.GetPropertyType())
    {
    case SerializedPropertyType::Boolean: return InspectorPropertyKind::Boolean;
    case SerializedPropertyType::Float:
        return property.GetNumericType() == SerializedNumericType::Double
            ? InspectorPropertyKind::Double
            : InspectorPropertyKind::Float;
    case SerializedPropertyType::String: return InspectorPropertyKind::String;
    case SerializedPropertyType::Color: return InspectorPropertyKind::Color;
    case SerializedPropertyType::ObjectReference:
    case SerializedPropertyType::ExposedReference: return InspectorPropertyKind::ObjectReference;
    case SerializedPropertyType::LayerMask: return InspectorPropertyKind::LayerMask;
    case SerializedPropertyType::RenderingLayerMask: return InspectorPropertyKind::RenderingLayerMask;
    case SerializedPropertyType::Hash128: return InspectorPropertyKind::Hash128;
    case SerializedPropertyType::GUID: return InspectorPropertyKind::Guid;
    case SerializedPropertyType::EntityId: return InspectorPropertyKind::EntityId;
    case SerializedPropertyType::LoadableObjectId: return InspectorPropertyKind::LoadableObjectId;
    case SerializedPropertyType::LoadableSceneId: return InspectorPropertyKind::LoadableSceneId;
    case SerializedPropertyType::ManagedReference: return InspectorPropertyKind::ManagedReference;
    case SerializedPropertyType::Enum: return InspectorPropertyKind::Enum;
    case SerializedPropertyType::Vector2: return InspectorPropertyKind::Vector2;
    case SerializedPropertyType::Vector3: return InspectorPropertyKind::Vector3;
    case SerializedPropertyType::Vector4: return InspectorPropertyKind::Vector4;
    case SerializedPropertyType::Quaternion: return InspectorPropertyKind::Quaternion;
    case SerializedPropertyType::Rect: return InspectorPropertyKind::Rect;
    case SerializedPropertyType::Vector2Int: return InspectorPropertyKind::Vector2Int;
    case SerializedPropertyType::Vector3Int: return InspectorPropertyKind::Vector3Int;
    case SerializedPropertyType::RectInt: return InspectorPropertyKind::RectInt;
    case SerializedPropertyType::BoundsInt: return InspectorPropertyKind::BoundsInt;
    case SerializedPropertyType::AnimationCurve: return InspectorPropertyKind::AnimationCurve;
    case SerializedPropertyType::Gradient: return InspectorPropertyKind::Gradient;
    case SerializedPropertyType::Bounds: return InspectorPropertyKind::Bounds;
    case SerializedPropertyType::ArraySize: return InspectorPropertyKind::SignedInteger32;
    case SerializedPropertyType::Character:
        return property.GetNumericType() == SerializedNumericType::Char
            ? InspectorPropertyKind::Character
            : InspectorPropertyKind::Unsupported;
    case SerializedPropertyType::Integer:
        switch (property.GetNumericType())
        {
        case SerializedNumericType::Int8: return InspectorPropertyKind::SignedInteger8;
        case SerializedNumericType::UInt8: return InspectorPropertyKind::UnsignedInteger8;
        case SerializedNumericType::Int16: return InspectorPropertyKind::SignedInteger16;
        case SerializedNumericType::UInt16: return InspectorPropertyKind::UnsignedInteger16;
        case SerializedNumericType::Int32: return InspectorPropertyKind::SignedInteger32;
        case SerializedNumericType::UInt32: return InspectorPropertyKind::UnsignedInteger32;
        case SerializedNumericType::Int64: return InspectorPropertyKind::SignedInteger64;
        case SerializedNumericType::UInt64: return InspectorPropertyKind::UnsignedInteger64;
        default: return InspectorPropertyKind::Unsupported;
        }
    case SerializedPropertyType::Generic:
    case SerializedPropertyType::FixedBufferSize:
    default: return property.HasChildren() ? InspectorPropertyKind::Struct : InspectorPropertyKind::Unsupported;
    }
}

std::vector<PropertyNode> InspectorProjectionBuilder::BuildPropertyProjection(
    SerializedObject& serializedObject,
    const InspectorTargetSet& targets,
    const std::string_view searchText,
    const std::unordered_set<std::string>* collapsedPaths)
{
    std::vector<PropertyNode> result;
    auto iterator = serializedObject.GetIterator();
    if (!iterator)
        return result;

    struct Ancestor final
    {
        size_t depth = 0u;
        std::vector<size_t> path;
    };
    const auto resolveNode = [&result](const std::vector<size_t>& path) -> PropertyNode*
    {
        if (path.empty() || path.front() >= result.size())
            return nullptr;
        PropertyNode* node = &result[path.front()];
        for (size_t index = 1u; index < path.size(); ++index)
        {
            if (path[index] >= node->children.size())
                return nullptr;
            node = &node->children[path[index]];
        }
        return node;
    };

    std::vector<Ancestor> ancestors;
    const auto* stream = serializedObject.GetPrimaryByteStream();
    const auto schema = stream ? stream->GetSchema() : nullptr;
    const auto rootPath = schema ? schema->GetPath(schema->GetRoot()) : std::string{};
    bool enterChildren = true;
    while (iterator.NextVisible(enterChildren))
    {
        // Top-level fields of unnamed roots also have depth zero.
        if (iterator.GetPropertyPath() == rootPath)
        {
            enterChildren = true;
            continue;
        }
        const auto depth = iterator.GetDepth();
        auto node = BuildNode(iterator, targets, serializedObject);
        const auto drawer=InspectorRegistry::Get().ResolvePropertyDrawer(node);
        const bool expandArray = node.kind == InspectorPropertyKind::Array &&
            (!searchText.empty() || collapsedPaths == nullptr || !collapsedPaths->contains(node.path.ToString()));
        enterChildren = expandArray ||
            (node.kind == InspectorPropertyKind::Struct && (!drawer || drawer->scope == InspectorDrawerScope::Builtin));
        if (node.metadata.hideInInspector) {enterChildren=false;continue;}

        while (!ancestors.empty() && ancestors.back().depth >= depth)
            ancestors.pop_back();

        std::vector<size_t> nodePath;
        if (ancestors.empty())
        {
            result.push_back(std::move(node));
            nodePath = {result.size() - 1u};
        }
        else
        {
            auto* parent = resolveNode(ancestors.back().path);
            if (parent == nullptr)
                continue;
            parent->children.push_back(std::move(node));
            nodePath = ancestors.back().path;
            nodePath.push_back(parent->children.size() - 1u);
        }
        ancestors.push_back({depth, std::move(nodePath)});
    }

    if (!searchText.empty())
    {
        const auto retainMatchingBranch = [&searchText](auto&& self, PropertyNode& node) -> bool
        {
            node.children.erase(
                std::remove_if(node.children.begin(), node.children.end(), [&self](PropertyNode& child)
                {
                    return !self(self, child);
                }),
                node.children.end());
            return MatchesSearch(node, searchText) || !node.children.empty();
        };
        result.erase(
            std::remove_if(result.begin(), result.end(), [&retainMatchingBranch](PropertyNode& node)
            {
                return !retainMatchingBranch(retainMatchingBranch, node);
            }),
            result.end());
    }
    return result;
}
} // namespace NLS::Editor
