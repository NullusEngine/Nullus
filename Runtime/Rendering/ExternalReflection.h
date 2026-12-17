#pragma once

#include "Reflection/ExternalReflectionRegistration.h"
#include "Rendering/Geometry/Bounds.h"

namespace NLS::Render
{
NLS_META_EXTERNAL_TYPE_NAME(NLS::Render::Bounds)
}

namespace NLS::Render
{
inline void RegisterRenderingExternalReflection(
    NLS::meta::ReflectionDatabase& db,
    NLS::meta::ReflectionRegistrationPhase phase)
{
    NLS_META_EXTERNAL_BEGIN(NLS::Render::Bounds)
        NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector3, center);
        NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector3, size);
    NLS_META_EXTERNAL_END();
}
} // namespace NLS::Render

NLS_META_EXTERNAL_MODULE(NLS::Render::RegisterRenderingExternalReflection)
