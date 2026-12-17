#include "Rendering/Shaders/LightGridShaders.h"

namespace
{
    const NLS::Render::ShaderType& FindRequiredShaderType(std::string_view name)
    {
        return *NLS::Render::GetShaderTypeRegistry().FindByName(name);
    }
}

namespace NLS::Render
{
    const ShaderType& LightGridBuildCS::GetStaticShaderType() { return FindRequiredShaderType("LightGridBuildCS"); }
}
