#pragma once

#include "RenderDef.h"
#include "Rendering/RHI/Core/RHIResource.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace NLS::Render
{
class RHITexture;
}

namespace NLS::Render
{
struct NLS_RENDER_API TextureRuntimeUploadMip
{
    uint32_t level = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t rowPitch = 0u;
    uint32_t slicePitch = 0u;
    std::vector<uint8_t> pixels;
};

struct NLS_RENDER_API TextureRuntimeUploadRequest
{
    /** @brief Work admitted by one graphics submission, with a single oversized texture allowed. */
    static constexpr size_t MaxBatchTextures = 8u;
    /** @brief Source payload budget in bytes for one graphics submission. */
    static constexpr size_t MaxBatchBytes = 32u * 1024u * 1024u;

    RHITextureDesc desc;
    std::vector<TextureRuntimeUploadMip> mips;
    std::string debugName;

    size_t ByteSize() const
    {
        size_t size = 0u;
        for (const auto& mip : mips)
            size += mip.pixels.size();
        return size;
    }
};

struct NLS_RENDER_API TextureRuntimeUploadResult
{
    bool ready = false;
    bool success = false;
    std::shared_ptr<RHITexture> texture;
    std::string diagnostic;
};
}
