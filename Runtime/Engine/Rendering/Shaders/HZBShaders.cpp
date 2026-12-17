#include "Rendering/Shaders/HZBShaders.h"

#include <stdexcept>
#include <string>

namespace NLS::Render
{
    const ShaderType& ResolveRequiredHZBShaderType(
        const ShaderTypeRegistry& registry,
        const std::string_view name)
    {
        const auto* shaderType = registry.FindByName(name);
        if (shaderType == nullptr)
            throw std::runtime_error("Required HZB shader type is not registered: " + std::string(name));
        return *shaderType;
    }

    const ShaderType& HZBBuildCS::GetStaticShaderType()
    {
        return ResolveRequiredHZBShaderType(GetShaderTypeRegistry(), "HZBBuildCS");
    }

    const ShaderType& HZBOcclusionCS::GetStaticShaderType()
    {
        return ResolveRequiredHZBShaderType(GetShaderTypeRegistry(), "HZBOcclusionCS");
    }
}
