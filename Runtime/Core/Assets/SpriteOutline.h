#pragma once

#include "CoreDef.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Core
{
struct SpriteArtifact;
using SpriteOutlinePoint = std::array<float,2>;
struct SpriteOutlinePath
{
    // Original Sprite pixels, top-left origin; closing point is implicit.
    std::vector<SpriteOutlinePoint> points;
    bool hole = false;
    bool operator==(const SpriteOutlinePath&) const = default;
};
enum class SpriteOutlineMode : uint8_t { Disabled, Alpha, Custom };
struct SpriteOutlineSettings
{
    SpriteOutlineMode mode = SpriteOutlineMode::Disabled;
    uint8_t threshold = 0;
    std::vector<SpriteOutlinePath> paths;
    bool operator==(const SpriteOutlineSettings&) const = default;
};
inline constexpr size_t MaxSpriteOutlinePaths = 1024;
inline constexpr size_t MaxSpriteOutlinePoints = 8192;
NLS_CORE_API bool ValidateSpriteOutlinePaths(std::span<const SpriteOutlinePath> paths,
    uint32_t width,uint32_t height,std::string& error);
NLS_CORE_API bool ValidateSpriteOutlineSettings(const SpriteOutlineSettings& settings,
    uint32_t width,uint32_t height,std::string& error);
NLS_CORE_API std::optional<std::vector<SpriteOutlinePath>> GenerateSpriteOutlinePaths(
    std::span<const uint8_t> sourceRgba,uint32_t sourceWidth,uint32_t sourceHeight,
    uint32_t x,uint32_t y,uint32_t width,uint32_t height,uint8_t threshold,std::string& error);
NLS_CORE_API std::string SerializeSpriteOutlineSettings(const SpriteOutlineSettings& settings,std::string& error);
NLS_CORE_API std::optional<SpriteOutlineSettings> DeserializeSpriteOutlineSettings(std::string_view text,std::string& error);
NLS_CORE_API double SpriteOutlineSignedArea(std::span<const SpriteOutlinePoint> points);
NLS_CORE_API bool BuildSpritePhysicsOutline(SpriteArtifact& sprite,const SpriteOutlineSettings& settings,
    std::span<const uint8_t> sourceRgba,std::string& error);
}
