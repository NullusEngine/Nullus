#pragma once

#include <cstdint>

#include "RenderDef.h"
#include "Rendering/RHI/Core/RHIResource.h"

namespace NLS::Render
{
    NLS_RENDER_API bool ShouldRecreateRHITexture(
        const RHITextureDesc& existingDesc,
        uint32_t width,
        uint32_t height,
        TextureFormat format,
        const void* initialData);

    NLS_RENDER_API bool CanUpdateRHITextureInPlace(
        const RHITextureDesc& existingDesc,
        uint32_t width,
        uint32_t height,
        TextureFormat format,
        const void* initialData);
}
