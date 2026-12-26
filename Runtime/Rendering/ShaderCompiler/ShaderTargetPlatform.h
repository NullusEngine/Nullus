#pragma once

#include "Rendering/RHI/RHITypes.h"
#include "Rendering/ShaderCompiler/ShaderCompilationTypes.h"

namespace NLS::Render
{
/**
 * @brief Selects the compiled shader format consumed by a graphics backend.
 * @param backend Backend that will create the shader module.
 * @return The required artifact format, or Unknown for an unsupported backend.
 */
constexpr ShaderTargetPlatform ShaderTargetPlatformForBackend(NativeBackendType backend)
{
    switch (backend)
    {
        case NativeBackendType::DX12:
            return ShaderTargetPlatform::DXIL;
        case NativeBackendType::Vulkan:
        case NativeBackendType::Metal:
            return ShaderTargetPlatform::SPIRV;
        case NativeBackendType::OpenGL:
            return ShaderTargetPlatform::GLSL;
        default:
            return ShaderTargetPlatform::Unknown;
    }
}
} // namespace NLS::Render
