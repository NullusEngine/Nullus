#include "Inspector/PropertyTypeTraits.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <string_view>

#include <Reflection/RuntimeMetaProperties.h>

#include <Components/Component.h>
#include <Base/Time/Hash128.h>
#include <GameObject.h>
#include <LayerMask.h>
#include <Math/ExternalReflection.h>
#include <Math/Bounds.h>
#include <Math/BoundsInt.h>
#include <Math/Matrix4.h>
#include <Serialize/SerializedSpecialTypes.h>
#include <Serialize/SerializedEditorTypes.h>
#include <Base/Guid.h>
#include <Math/RectInt.h>
#include <Math/Vector2.h>
#include <Math/Vector2Int.h>
#include <Math/Vector3.h>
#include <Math/Vector3Int.h>
#include <Math/Vector4.h>
#include <Rendering/ExternalReflection.h>
#include <Rendering/Geometry/BoundingSphere.h>
#include <Rendering/Geometry/Bounds.h>
#include <Scripting/ScriptTypes.h>

#include "Inspector/ObjectReferenceSupport.h"

namespace NLS::Editor
{
namespace
{
void OverlayMetadata(EditorPropertyMetadata& destination, const EditorPropertyMetadata& source)
{
    if (!source.displayName.empty()) destination.displayName = source.displayName;
    if (!source.tooltip.empty()) destination.tooltip = source.tooltip;
    if (!source.header.empty()) destination.header = source.header;
    if (source.spaceBefore != 0.0f) destination.spaceBefore = source.spaceBefore;
    if (source.rangeMin.has_value()) destination.rangeMin = source.rangeMin;
    if (source.rangeMax.has_value()) destination.rangeMax = source.rangeMax;
    if (source.min.has_value()) destination.min = source.min;
    if (source.max.has_value()) destination.max = source.max;
    if (source.step.has_value()) destination.step = source.step;
    if (source.numericMinimum) destination.numericMinimum = source.numericMinimum;
    if (source.numericMaximum) destination.numericMaximum = source.numericMaximum;
    if (!source.visibleIf.empty()) destination.visibleIf = source.visibleIf;
    if (!source.enabledIf.empty()) destination.enabledIf = source.enabledIf;
    if (!source.codeLanguage.empty()) destination.codeLanguage = source.codeLanguage;
    destination.multiline = destination.multiline || source.multiline;
    destination.delayed = destination.delayed || source.delayed;
    destination.readOnly = destination.readOnly || source.readOnly;
    destination.hideInInspector = destination.hideInInspector || source.hideInInspector;
    destination.flags = destination.flags || source.flags;
    destination.nonReorderable = destination.nonReorderable || source.nonReorderable;
    destination.enumButtons = destination.enumButtons || source.enumButtons;
    destination.enumIncludeObsolete = destination.enumIncludeObsolete || source.enumIncludeObsolete;
    for (const auto& name : source.enumObsoleteNames)
    {
        if (std::find(destination.enumObsoleteNames.begin(), destination.enumObsoleteNames.end(), name) ==
            destination.enumObsoleteNames.end())
            destination.enumObsoleteNames.push_back(name);
    }
    if (source.colorUsage)
    {
        destination.colorUsage = true;
        destination.colorShowAlpha = source.colorShowAlpha;
        destination.colorHdr = source.colorHdr;
    }
    if (source.gradientUsage)
    {
        destination.gradientUsage = true;
        destination.gradientHdr = source.gradientHdr;
        destination.gradientColorSpace = source.gradientColorSpace;
    }
    if (!source.referenceTypeConstraint.empty()) destination.referenceTypeConstraint = source.referenceTypeConstraint;
    if (!source.customDrawer.empty()) destination.customDrawer = source.customDrawer;
}

} // namespace

InspectorPropertyKind GetInspectorPropertyKind(const meta::Type& type)
{
    if (!type.IsValid())
        return InspectorPropertyKind::Unsupported;
    if (type.IsArray())
        return InspectorPropertyKind::Array;
    if (type.IsEnum())
        return InspectorPropertyKind::Enum;

    // The shared classification decides the common cases, so the Inspector and
    // the serializer cannot disagree about the same type. What remains below is
    // Inspector-specific: the exact integer-width split that drives which
    // control a row gets, plus the alias spellings the editor still has to
    // accept for types that never reach the reflection table.
    switch (type.GetKind())
    {
    case meta::TypeKind::Bool: return InspectorPropertyKind::Boolean;
    case meta::TypeKind::Float: return InspectorPropertyKind::Float;
    case meta::TypeKind::String: return InspectorPropertyKind::String;
    case meta::TypeKind::Vector2: return InspectorPropertyKind::Vector2;
    case meta::TypeKind::Vector3: return InspectorPropertyKind::Vector3;
    case meta::TypeKind::Vector4: return InspectorPropertyKind::Vector4;
    case meta::TypeKind::Vector2Int: return InspectorPropertyKind::Vector2Int;
    case meta::TypeKind::Vector3Int: return InspectorPropertyKind::Vector3Int;
    case meta::TypeKind::Quaternion: return InspectorPropertyKind::Quaternion;
    case meta::TypeKind::Color: return InspectorPropertyKind::Color;
    case meta::TypeKind::Rect: return InspectorPropertyKind::Rect;
    case meta::TypeKind::RectInt: return InspectorPropertyKind::RectInt;
    case meta::TypeKind::Bounds: return InspectorPropertyKind::Bounds;
    case meta::TypeKind::BoundsInt: return InspectorPropertyKind::BoundsInt;
    case meta::TypeKind::AnimationCurve: return InspectorPropertyKind::AnimationCurve;
    case meta::TypeKind::Gradient: return InspectorPropertyKind::Gradient;
    case meta::TypeKind::ObjectReference: return InspectorPropertyKind::ObjectReference;
    case meta::TypeKind::ExposedReference: return InspectorPropertyKind::ObjectReference;
    default: break;
    }

    // Integer widths stay here: TypeKind only says "signed or unsigned", and the
    // row needs the exact width to choose between the int8/16/32/64 controls.
    // The width is the registered sizeof, never an alias spelling.
    if (type.GetKind() == meta::TypeKind::SignedInteger)
    {
        switch (type.GetSize())
        {
        case 1u: return InspectorPropertyKind::SignedInteger8;
        case 2u: return InspectorPropertyKind::SignedInteger16;
        case 4u: return InspectorPropertyKind::SignedInteger32;
        case 8u: return InspectorPropertyKind::SignedInteger64;
        default: return InspectorPropertyKind::Unsupported;
        }
    }
    if (type.GetKind() == meta::TypeKind::UnsignedInteger)
    {
        switch (type.GetSize())
        {
        case 1u: return InspectorPropertyKind::UnsignedInteger8;
        case 2u: return InspectorPropertyKind::UnsignedInteger16;
        case 4u: return InspectorPropertyKind::UnsignedInteger32;
        case 8u: return InspectorPropertyKind::UnsignedInteger64;
        default: return InspectorPropertyKind::Unsupported;
        }
    }
    if (type == NLS_TYPEOF(float))
        return InspectorPropertyKind::Float;
    if (type == NLS_TYPEOF(double))
        return InspectorPropertyKind::Double;
    if (type == NLS_TYPEOF(std::string))
        return InspectorPropertyKind::String;
    if (type == NLS_TYPEOF(Maths::Vector2))
        return InspectorPropertyKind::Vector2;
    if (type == NLS_TYPEOF(Maths::Vector3))
        return InspectorPropertyKind::Vector3;
    if (type == NLS_TYPEOF(Maths::Vector4))
        return InspectorPropertyKind::Vector4;
    if (type == NLS_TYPEOF(Maths::Quaternion))
        return InspectorPropertyKind::Quaternion;
    if (type == NLS_TYPEOF(Maths::Color))
        return InspectorPropertyKind::Color;
    if (type == NLS_TYPEOF(Maths::Rect))
        return InspectorPropertyKind::Rect;
    if (type == NLS_TYPEOF(Maths::Matrix4)) return InspectorPropertyKind::Matrix;
    if (type == NLS_TYPEOF(Engine::AnimationCurve)) return InspectorPropertyKind::AnimationCurve;
    if (type == NLS_TYPEOF(Engine::Gradient)) return InspectorPropertyKind::Gradient;
    if (type == NLS_TYPEOF(Maths::Vector2Int))
        return InspectorPropertyKind::Vector2Int;
    if (type == NLS_TYPEOF(Maths::Vector3Int))
        return InspectorPropertyKind::Vector3Int;
    if (type == NLS_TYPEOF(Maths::RectInt))
        return InspectorPropertyKind::RectInt;
    if (type == NLS_TYPEOF(Maths::Bounds))
        return InspectorPropertyKind::Bounds;
    if (type == NLS_TYPEOF(Maths::BoundsInt))
        return InspectorPropertyKind::BoundsInt;
    if (type == NLS_TYPEOF(Render::Bounds))
        return InspectorPropertyKind::Bounds;
    if (type == NLS_TYPEOF(Render::BoundingSphere))
        return InspectorPropertyKind::BoundingSphere;
    if (type == NLS_TYPEOF(Engine::LayerMask))
        return InspectorPropertyKind::LayerMask;
    if (type == NLS_TYPEOF(Engine::RenderingLayerMask))
        return InspectorPropertyKind::RenderingLayerMask;
    if (type == NLS_TYPEOF(Engine::ManagedReference))
        return InspectorPropertyKind::ManagedReference;
    if (type == NLS_TYPEOF(NLS::Hash128))
        return InspectorPropertyKind::Hash128;
    if (type == NLS_TYPEOF(NLS::Guid))
        return InspectorPropertyKind::Guid;
    if (type == NLS_TYPEOF(Engine::EntityId))
        return InspectorPropertyKind::EntityId;
    if (type == NLS_TYPEOF(Engine::LoadableObjectId))
        return InspectorPropertyKind::LoadableObjectId;
    if (type == NLS_TYPEOF(Engine::LoadableSceneId))
        return InspectorPropertyKind::LoadableSceneId;
    if (IsSupportedInspectorObjectReferenceType(type))
        return InspectorPropertyKind::ObjectReference;
    if (type.IsClass())
        return InspectorPropertyKind::Struct;
    return InspectorPropertyKind::Unsupported;
}

EditorPropertyMetadata BuildEditorPropertyMetadata(const meta::Field& field)
{
    EditorPropertyMetadata metadata;
    metadata.displayName = FormatInspectorDisplayName(field.GetName());
    metadata.readOnly = field.IsReadOnly();

    if (const auto* displayName = field.GetMeta().GetProperty<meta::DisplayName>())
        metadata.displayName = displayName->value;
    if (const auto* tooltip = field.GetMeta().GetProperty<meta::Tooltip>())
        metadata.tooltip = tooltip->value;
    if (const auto* header = field.GetMeta().GetProperty<meta::Header>())
        metadata.header = header->value;
    if (const auto* category = field.GetMeta().GetProperty<meta::Category>();
        category != nullptr && metadata.header.empty())
        metadata.header = category->value;
    if (const auto* space = field.GetMeta().GetProperty<meta::Space>())
        metadata.spaceBefore = (std::max)(0.0f, space->value);
    if (const auto* range = field.GetMeta().GetProperty<meta::Range>())
    {
        metadata.rangeMin = (std::min)(range->min, range->max);
        metadata.rangeMax = (std::max)(range->min, range->max);
    }
    if (const auto* minimum = field.GetMeta().GetProperty<meta::Min>())
        metadata.min = minimum->value;
    if (const auto* maximum = field.GetMeta().GetProperty<meta::Max>())
        metadata.max = maximum->value;
    metadata.multiline = field.GetMeta().HasTag("Multiline");
    metadata.delayed = field.GetMeta().HasTag("Delayed");
    metadata.readOnly = metadata.readOnly || field.GetMeta().HasTag("ReadOnly");
    metadata.hideInInspector = field.GetMeta().HasTag("HideInInspector");
    metadata.flags = field.GetMeta().HasTag("Flags");
    metadata.nonReorderable = field.GetMeta().HasTag("NonReorderable");
    metadata.enumButtons = field.GetMeta().HasTag("EnumButtons");
    metadata.enumIncludeObsolete = field.GetMeta().HasTag("EnumIncludeObsolete");
    metadata.colorUsage = field.GetMeta().HasTag("ColorUsage");
    metadata.advanced = field.GetMeta().HasTag("Advanced");
    if (const auto* drawer = field.GetMeta().GetProperty<meta::CustomDrawer>())
        metadata.customDrawer = drawer->value;
    if (const auto* constraint = field.GetMeta().GetProperty<meta::ReferenceTypeConstraint>())
        metadata.referenceTypeConstraint = constraint->value;

    return InspectorMetadataRegistry::Get().Resolve(field.GetClassType().GetName(), field.GetName(), metadata);
}

EditorPropertyMetadata BuildEditorPropertyMetadata(
    const NLS::Scripting::ScriptFieldDescriptor& field,
    const std::string_view ownerTypeName)
{
    const auto& source = field.metadata;
    EditorPropertyMetadata metadata;
    metadata.displayName = source.displayName;
    metadata.tooltip = source.tooltip;
    metadata.header = source.header;
    metadata.spaceBefore = source.spaceBefore;
    metadata.rangeMin = source.rangeMin;
    metadata.rangeMax = source.rangeMax;
    metadata.min = source.min;
    metadata.max = source.max;
    metadata.multiline = source.multiline;
    metadata.delayed = source.delayed;
    metadata.readOnly = source.readOnly;
    metadata.hideInInspector = source.hideInInspector;
    metadata.flags = source.flags;
    metadata.nonReorderable = source.nonReorderable;
    metadata.enumButtons = source.enumButtons;
    metadata.enumIncludeObsolete = source.enumIncludeObsolete;
    metadata.enumObsoleteNames = source.enumObsoleteNames;
    metadata.colorUsage = source.colorUsage;
    metadata.colorShowAlpha = source.colorShowAlpha;
    metadata.colorHdr = source.colorHdr;
    metadata.gradientUsage = source.gradientUsage;
    metadata.gradientHdr = source.gradientHdr;
    metadata.gradientColorSpace = source.gradientColorSpace;
    metadata.referenceTypeConstraint = source.referenceTypeConstraint;
    return BuildEditorPropertyMetadata(ownerTypeName, field.name, std::move(metadata));
}

EditorPropertyMetadata BuildEditorPropertyMetadata(
    const std::string_view ownerTypeName,
    const std::string_view fieldName,
    EditorPropertyMetadata reflectedMetadata)
{
    if (reflectedMetadata.displayName.empty())
        reflectedMetadata.displayName = FormatInspectorDisplayName(fieldName);
    return InspectorMetadataRegistry::Get().Resolve(ownerTypeName, fieldName, reflectedMetadata);
}

std::string FormatInspectorDisplayName(const std::string_view name)
{
    // Only the leaf name is shown: the enclosing namespaces are an implementation
    // detail and a panel reading "NLS::Engine::Transform Component" spends
    // half its width on text the user never types.
    std::string_view leaf = name;
    if (const auto separator = name.rfind("::"); separator != std::string_view::npos)
        leaf = name.substr(separator + 2u);
    if (leaf.empty())
        leaf = name;

    std::string result;
    result.reserve(leaf.size() + 4u);
    for (size_t index = 0u; index < leaf.size(); ++index)
    {
        const char current = leaf[index];
        const bool previousLower = index > 0u && std::islower(static_cast<unsigned char>(leaf[index - 1u])) != 0;
        const bool nextLower = index + 1u < leaf.size() && std::islower(static_cast<unsigned char>(leaf[index + 1u])) != 0;
        if (index > 0u && std::isupper(static_cast<unsigned char>(current)) != 0 &&
            (previousLower || (std::isupper(static_cast<unsigned char>(leaf[index - 1u])) != 0 && nextLower)))
        {
            result.push_back(' ');
        }

        result.push_back(current == '_' ? ' ' : current);
    }

    if (!result.empty())
        result.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(result.front())));
    return result;
}

InspectorMetadataRegistry& InspectorMetadataRegistry::Get()
{
    static InspectorMetadataRegistry registry;
    return registry;
}

void InspectorMetadataRegistry::Register(std::string typeName, std::string fieldName, EditorPropertyMetadata metadata)
{
    const auto existing = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& entry)
    {
        return entry.typeName == typeName && entry.fieldName == fieldName;
    });

    if (existing != m_entries.end())
        existing->metadata = std::move(metadata);
    else
        m_entries.push_back({std::move(typeName), std::move(fieldName), std::move(metadata)});
    ++m_version;
}

EditorPropertyMetadata InspectorMetadataRegistry::Resolve(
    const meta::Type& type,
    const std::string_view fieldName,
    const EditorPropertyMetadata& reflectedMetadata) const
{
    return Resolve(type.GetName(), fieldName, reflectedMetadata);
}

EditorPropertyMetadata InspectorMetadataRegistry::Resolve(
    const std::string_view typeName,
    const std::string_view fieldName,
    const EditorPropertyMetadata& reflectedMetadata) const
{
    EditorPropertyMetadata result = reflectedMetadata;
    const auto existing = std::find_if(m_entries.rbegin(), m_entries.rend(), [&](const Entry& entry)
    {
        return entry.typeName == typeName && entry.fieldName == fieldName;
    });
    if (existing != m_entries.rend())
        OverlayMetadata(result, existing->metadata);
    return result;
}

uint64_t InspectorMetadataRegistry::GetVersion() const
{
    return m_version;
}
} // namespace NLS::Editor
