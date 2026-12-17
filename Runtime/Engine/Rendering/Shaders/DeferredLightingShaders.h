#pragma once

#include "EngineDef.h"
#include "Rendering/Resources/ShaderType.h"

namespace NLS::Render
{
    class NLS_ENGINE_API DeferredLightingPS
    {
    public:
        static const ShaderType& GetStaticShaderType();
    };
}
