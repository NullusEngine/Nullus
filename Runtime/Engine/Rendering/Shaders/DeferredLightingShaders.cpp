#include "Rendering/Shaders/DeferredLightingShaders.h"

namespace NLS::Render
{
    const ShaderType& DeferredLightingPS::GetStaticShaderType()
    {
        return *GetShaderTypeRegistry().FindByName("DeferredLightingPS");
    }
}
