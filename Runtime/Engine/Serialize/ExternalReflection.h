#pragma once

#include "Reflection/ExternalReflectionRegistration.h"
#include "Components/Component.h"
#include "Engine/LayerMask.h"
#include "GameObject.h"
#include "Serialize/ObjectGraphDocument.h"
#include "Serialize/ObjectRef.h"
#include "Serialize/ObjectRefResourceTypes.h"
#include "Serialize/SerializedSpecialTypes.h"
#include "UI/Documents/UIResourceReference.h"
#include "UI/Documents/UIDocumentReference.h"
#include "Rendering/ExternalReflection.h"

namespace NLS::Engine
{
NLS_META_EXTERNAL_TYPE_NAME(NLS::Engine::LayerMask)
}

namespace NLS::Engine
{
NLS_META_EXTERNAL_TYPE_NAME(NLS::Engine::FileType)
NLS_META_EXTERNAL_TYPE_NAME(NLS::Engine::ObjectIdentifier)
NLS_META_EXTERNAL_TYPE_NAME(NLS::Engine::ObjectRef<NLS::Engine::GameObject>)
NLS_META_EXTERNAL_TYPE_NAME(NLS::Engine::ObjectRef<NLS::Engine::Component>)
#define NLS_ENGINE_SERIALIZE_DECLARE_OBJECT_REF_EXTERNAL_TYPE(type, label, artifactType, subAssetPrefix) \
NLS_META_EXTERNAL_TYPE_NAME(NLS::Engine::ObjectRef<type>)
NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(NLS_ENGINE_SERIALIZE_DECLARE_OBJECT_REF_EXTERNAL_TYPE)
#undef NLS_ENGINE_SERIALIZE_DECLARE_OBJECT_REF_EXTERNAL_TYPE

inline void RegisterSerializeExternalReflection(
    NLS::meta::ReflectionDatabase& db,
    NLS::meta::ReflectionRegistrationPhase phase)
{
    NLS_META_EXTERNAL_BEGIN(NLS::Engine::LayerMask)
        NLS_META_EXTERNAL_FIELD_NAMED(uint32_t, "mask", &NLS::Engine::LayerMask::GetMask, &NLS::Engine::LayerMask::SetMask);
    NLS_META_EXTERNAL_END();

    NLS_META_EXTERNAL_BEGIN(NLS::Engine::FileType)
    NLS_META_EXTERNAL_END();

    NLS_META_EXTERNAL_BEGIN(NLS::Engine::ObjectIdentifier)
        NLS_META_EXTERNAL_FIELD(NLS::Guid, guid);
        NLS_META_EXTERNAL_FIELD(int64_t, localIdentifierInFile);
        NLS_META_EXTERNAL_FIELD(NLS::Engine::FileType, fileType);
        NLS_META_EXTERNAL_FIELD(std::string, filePath);
    NLS_META_EXTERNAL_END();

    NLS_META_EXTERNAL_BEGIN(NLS::Engine::ObjectRef<NLS::Engine::GameObject>)
    NLS_META_EXTERNAL_END();

    NLS_META_EXTERNAL_BEGIN(NLS::Engine::ObjectRef<NLS::Engine::Component>)
    NLS_META_EXTERNAL_END();

    NLS_META_EXTERNAL_BEGIN(NLS::Engine::AnimationCurveKeyframe)
        NLS_META_EXTERNAL_FIELD(float, time);
        NLS_META_EXTERNAL_FIELD(float, value);
        NLS_META_EXTERNAL_FIELD(float, inTangent);
        NLS_META_EXTERNAL_FIELD(float, outTangent);
        NLS_META_EXTERNAL_FIELD(float, inWeight);
        NLS_META_EXTERNAL_FIELD(float, outWeight);
        NLS_META_EXTERNAL_FIELD(int32_t, weightedMode);
    NLS_META_EXTERNAL_END();

    NLS_META_EXTERNAL_BEGIN(NLS::Engine::AnimationCurve)
        NLS_META_EXTERNAL_FIELD(NLS::Array<NLS::Engine::AnimationCurveKeyframe>, keys);
        NLS_META_EXTERNAL_FIELD(int32_t, preWrapMode);
        NLS_META_EXTERNAL_FIELD(int32_t, postWrapMode);
    NLS_META_EXTERNAL_END();

    NLS_META_EXTERNAL_BEGIN(NLS::Engine::GradientColorKey)
        NLS_META_EXTERNAL_FIELD(NLS::Maths::Color, color);
        NLS_META_EXTERNAL_FIELD(float, time);
    NLS_META_EXTERNAL_END();

    NLS_META_EXTERNAL_BEGIN(NLS::Engine::GradientAlphaKey)
        NLS_META_EXTERNAL_FIELD(float, alpha);
        NLS_META_EXTERNAL_FIELD(float, time);
    NLS_META_EXTERNAL_END();

    NLS_META_EXTERNAL_BEGIN(NLS::Engine::Gradient)
        NLS_META_EXTERNAL_FIELD(NLS::Array<NLS::Engine::GradientColorKey>, colorKeys);
        NLS_META_EXTERNAL_FIELD(NLS::Array<NLS::Engine::GradientAlphaKey>, alphaKeys);
        NLS_META_EXTERNAL_FIELD(int32_t, mode);
    NLS_META_EXTERNAL_END();

    NLS_META_EXTERNAL_BEGIN(NLS::Engine::ExposedReference)
        NLS_META_EXTERNAL_FIELD(NLS::Engine::ObjectRef<NLS::Engine::GameObject>, defaultValue);
        NLS_META_EXTERNAL_FIELD(std::string, exposedName);
    NLS_META_EXTERNAL_END();

#define NLS_ENGINE_SERIALIZE_REGISTER_OBJECT_REF_EXTERNAL_TYPE(type, label, artifactType, subAssetPrefix) \
    NLS_META_EXTERNAL_BEGIN(NLS::Engine::ObjectRef<type>)       \
    NLS_META_EXTERNAL_END();
    NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(NLS_ENGINE_SERIALIZE_REGISTER_OBJECT_REF_EXTERNAL_TYPE)
#undef NLS_ENGINE_SERIALIZE_REGISTER_OBJECT_REF_EXTERNAL_TYPE
}
} // namespace NLS::Engine

NLS_META_EXTERNAL_MODULE(NLS::Engine::RegisterSerializeExternalReflection)
