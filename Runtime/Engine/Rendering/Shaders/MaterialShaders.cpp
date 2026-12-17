#include "Rendering/Shaders/MaterialShaders.h"

namespace
{
    const NLS::Render::ShaderType& FindRequiredShaderType(std::string_view name)
    {
        const auto* shaderType = NLS::Render::GetShaderTypeRegistry().FindByName(name);
        return *shaderType;
    }
}

namespace NLS::Render
{
    const ShaderType& StandardVS::GetStaticShaderType() { return FindRequiredShaderType("StandardVS"); }
    const ShaderType& StandardPS::GetStaticShaderType() { return FindRequiredShaderType("StandardPS"); }
    const ShaderType& LambertVS::GetStaticShaderType() { return FindRequiredShaderType("LambertVS"); }
    const ShaderType& LambertPS::GetStaticShaderType() { return FindRequiredShaderType("LambertPS"); }
    const ShaderType& StandardPBRVS::GetStaticShaderType() { return FindRequiredShaderType("StandardPBRVS"); }
    const ShaderType& StandardPBRPS::GetStaticShaderType() { return FindRequiredShaderType("StandardPBRPS"); }
    const ShaderType& DeferredGBufferVS::GetStaticShaderType() { return FindRequiredShaderType("DeferredGBufferVS"); }
    const ShaderType& DeferredGBufferPS::GetStaticShaderType() { return FindRequiredShaderType("DeferredGBufferPS"); }
}
