#pragma once

#include "Rendering/Context/FrameDebugCapture.h"
#include "Rendering/Resources/ShaderReflection.h"

#include <array>
#include <span>

namespace NLS::Editor
{
/// @brief Host copy of a single replay attachment, kept while adjusting the display.
struct FrameDebugPixels
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<std::array<float, 4>> samples;

    /**
     * @brief Reads one texture plane after the replay fence has completed.
     * @param device Device that owns the texture.
     * @param texture Color or depth/stencil replay target.
     * @param plane Nonnegative color slot, -1 for depth, -2 for stencil.
     * @param error Reason for failure.
     * @return Whether the cache contains a complete image.
     */
    bool Read(Render::RHIDevice& device, const std::shared_ptr<Render::RHITexture>& texture, int32_t plane, std::string& error);
    /**
     * @brief Converts the cached values to opaque RGBA8 for the UI.
     * @param mask Bit mask of red, green, blue and alpha in that order.
     * @param black Lower display level.
     * @param white Upper display level.
     * @return Tightly packed pixels or an empty vector for invalid settings.
     */
    [[nodiscard]] std::vector<uint8_t> Display(uint8_t mask, float black, float white) const;
};

/// @brief Named value displayed in a frame debugger property group.
struct FrameDebugProperty
{
    std::string id;
    std::string label;
    std::string value;
};

/**
 * @brief Decodes the bounded constant-buffer slice described by reflection.
 * @param bytes Readback bytes starting at the buffer binding.
 * @param member Reflected member offset, size and type.
 * @return Value or an explicit out-of-range or unsupported-type diagnostic.
 */
[[nodiscard]] std::string DecodeFrameDebugUniform(std::span<const std::byte> bytes, const Render::ShaderCBufferMemberDesc& member);

/**
 * @brief Describes the selected draw or dispatch from its recorded binding sets.
 * @param command Command for the selected event.
 * @param device Device used for an explicit buffer read, or null for metadata only.
 * @param mesh Receives mesh layout and data.
 * @param parameters Receives shader bindings, push constants and reflected fields.
 */
void InspectFrameDebugCommand(const Render::FrameReplayCommand& command, Render::RHIDevice* device,
                              std::vector<FrameDebugProperty>& mesh, std::vector<FrameDebugProperty>& parameters);
} // namespace NLS::Editor
