#pragma once

#include "BaseDef.h"

#include <cstdint>

namespace NLS::meta
{
// What a reflected type fundamentally is, independent of how any one consumer
// wants to encode or render it.
//
// The point of a shared classifier is that the serializer, the Inspector and
// any future consumer agree on the same answer for the same type. Each of them
// still owns its own richer enum -- SerializedNodeKind has ArraySize and
// FixedBufferSize, InspectorPropertyKind has Flags and Structural -- but those
// are projections of this, not independent judgements.
enum class TypeKind : uint8_t
{
    Unknown = 0,

    // Values that are stored verbatim as a scalar blob.
    Bool,
    SignedInteger,
    UnsignedInteger,
    Float,
    // std::string round-trips as a string node rather than a byte buffer.
    String,

    Enum,
    Array,

    // References to other reflected objects, distinguished from plain structs
    // because they resolve through the instance table rather than by value.
    ObjectReference,

    // Value types with a component structure of their own.
    Vector2,
    Vector3,
    Vector4,
    // Integer vectors are distinct kinds: mapping them onto Vector2/Vector3
    // would make the serializer encode them as float children.
    Vector2Int,
    Vector3Int,
    Quaternion,
    Color,
    Rect,
    RectInt,
    Bounds,
    BoundsInt,
    LayerMask,

    AnimationCurve,
    Gradient,
    ExposedReference,

    // A reflected class with fields, i.e. an aggregate that nests.
    Struct,
    // A class that is reflected but has no component structure to walk.
    Opaque
};

// Stable spelling of a TypeKind, for schema dumps and diagnostics. Changing a
// string here is a schema change for anything that consumed the previous dump.
inline const char* TypeKindName(const TypeKind kind) noexcept
{
    switch (kind)
    {
    case TypeKind::Unknown: return "Unknown";
    case TypeKind::Bool: return "Bool";
    case TypeKind::SignedInteger: return "SignedInteger";
    case TypeKind::UnsignedInteger: return "UnsignedInteger";
    case TypeKind::Float: return "Float";
    case TypeKind::String: return "String";

    case TypeKind::Enum: return "Enum";
    case TypeKind::Array: return "Array";
    case TypeKind::ObjectReference: return "ObjectReference";
    case TypeKind::Vector2: return "Vector2";
    case TypeKind::Vector3: return "Vector3";
    case TypeKind::Vector4: return "Vector4";
    case TypeKind::Vector2Int: return "Vector2Int";
    case TypeKind::Vector3Int: return "Vector3Int";
    case TypeKind::Quaternion: return "Quaternion";
    case TypeKind::Color: return "Color";
    case TypeKind::Rect: return "Rect";
    case TypeKind::RectInt: return "RectInt";
    case TypeKind::Bounds: return "Bounds";
    case TypeKind::BoundsInt: return "BoundsInt";
    case TypeKind::LayerMask: return "LayerMask";
    case TypeKind::AnimationCurve: return "AnimationCurve";
    case TypeKind::Gradient: return "Gradient";
    case TypeKind::ExposedReference: return "ExposedReference";
    case TypeKind::Struct: return "Struct";
    case TypeKind::Opaque: return "Opaque";
    }
    return "Unknown";
}

} // namespace NLS::meta
