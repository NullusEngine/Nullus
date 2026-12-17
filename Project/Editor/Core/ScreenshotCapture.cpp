#include "Core/ScreenshotCapture.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/Settings/EPixelDataFormat.h"

#include <vector>

namespace NLS::Editor
{
bool CaptureEditorScreenshot(
    NLS::Render::Driver& driver,
    const std::shared_ptr<NLS::Render::RHITexture>& texture,
    const std::filesystem::path& path,
    std::string& error)
{
    if (texture == nullptr)
    {
        error = "No view render target available";
        return false;
    }
    if (!NLS::Render::DriverRendererAccess::HasCompletedReadbackTexture(driver, texture))
    {
        error = "View render target frame not ready";
        return false;
    }

    const auto extent = texture->GetDesc().extent;
    if (extent.width == 0u || extent.height == 0u)
    {
        error = "View render target has no extent";
        return false;
    }

    std::vector<uint8_t> pixels(static_cast<size_t>(extent.width) * extent.height * 4u);
    const auto result = NLS::Render::DriverRendererAccess::ReadPixelsChecked(
        driver,
        texture,
        0u,
        0u,
        extent.width,
        extent.height,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE,
        pixels.data());
    if (!result.Succeeded())
    {
        error = result.message.empty() ? "Framebuffer readback failed" : result.message;
        return false;
    }

    std::error_code ec;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ec);
    if (stbi_write_png(path.string().c_str(), static_cast<int>(extent.width), static_cast<int>(extent.height), 4,
            pixels.data(), static_cast<int>(extent.width * 4u)) != 1)
    {
        error = "Failed to encode PNG screenshot";
        return false;
    }
    return true;
}
}
