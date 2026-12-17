#pragma once

#include <filesystem>
#include <memory>
#include <string>

namespace NLS::Render
{
class Driver;
class RHITexture;
}

namespace NLS::Editor
{
// Reads a view render-target texture back to CPU memory and writes it as a
// PNG file, creating parent directories as needed. Returns false with a
// human-readable reason in error when the texture is unavailable, its latest
// frame has not completed readback yet (retry next frame), the readback
// fails, or encoding fails.
bool CaptureEditorScreenshot(
    NLS::Render::Driver& driver,
    const std::shared_ptr<NLS::Render::RHITexture>& texture,
    const std::filesystem::path& path,
    std::string& error);
}
