#pragma once

#include <string_view>

#include "EngineDef.h"
#include "Rendering/Resources/ShaderType.h"

namespace NLS::Render
{
    NLS_ENGINE_API const ShaderType& ResolveRequiredHZBShaderType(
        const ShaderTypeRegistry& registry,
        std::string_view name);

    class NLS_ENGINE_API HZBBuildCS { public: static const ShaderType& GetStaticShaderType(); };
    class NLS_ENGINE_API HZBOcclusionCS { public: static const ShaderType& GetStaticShaderType(); };
}
