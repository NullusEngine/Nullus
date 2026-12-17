#pragma once

#include "Assets/AssetMeta.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/SpriteOutline.h"
#include <array>
#include <optional>
#include <span>

namespace NLS::Core
{
inline constexpr uint32_t SpriteArtifactVersion = 1;
// The native envelope stays at v1. Payloads without newer features retain
// their original v1/v2/v3 bytes. v4 adds independent physics outline paths.
inline constexpr uint32_t SpriteArtifactPayloadVersion = 4;
using SpritePixelRect = std::array<uint32_t,4>; // X, Y, Width, Height, top-left
inline constexpr size_t MaxSpriteMeshPatches = 65536;

// Authoring coordinates are pixels from the source image's top-left corner.
// The logical source dimensions survive target texture resizing and repacking.
struct SpriteArtifact
{
    std::string id;
    std::string name;
    AssetId textureAssetId;
    std::string textureSubAssetKey;
    uint32_t sourceWidth = 0, sourceHeight = 0;
    uint32_t x = 0, y = 0, width = 0, height = 0;
    std::array<float, 2> pivot {0.5f, 0.5f};
    float pixelsPerUnit = 100.0f;
    // Pixel widths in Left, Bottom, Right, Top order.
    std::array<uint32_t,4> border{};
    // Relative to the original rectangle. An explicit zero-sized trim is an
    // entirely transparent Sprite; no trim means the full original rectangle.
    std::optional<SpritePixelRect> trim;
    // Nonoverlapping pixel rectangles tessellate the opaque region into quads.
    // Both draw paths use these same vertices, including alpha picking.
    bool hasTightMesh = false;
    std::vector<SpritePixelRect> meshPatches;
    bool hasPhysicsOutline = false;
    std::vector<SpriteOutlinePath> physicsPaths;
    std::string textureFile;

    NLS_CORE_API bool Validate(std::string& error) const;
    // Geometry helpers can validate drawing data without repeating the offline
    // physics topology check for every instance and frame.
    NLS_CORE_API bool ValidateRendering(std::string& error) const;
    NLS_CORE_API SpritePixelRect ContentRect() const;
    NLS_CORE_API std::array<float, 4> LocalRect() const;
    NLS_CORE_API std::array<float, 4> UvRect() const;
    NLS_CORE_API std::string SubAssetKey() const;
    // Local meters: original Pivot/PPU and render Flip. Outer rings are CCW,
    // holes CW, including mirrored output. Stored pixels are never changed.
    NLS_CORE_API std::vector<SpriteOutlinePath> PhysicsPathsInLocal(bool flipX=false,bool flipY=false) const;
};

NLS_CORE_API bool IsSpriteTexture(const AssetMeta& meta);
NLS_CORE_API std::optional<SpriteArtifact> BuildSingleSpriteArtifact(
    const AssetMeta& meta, uint32_t sourceWidth, uint32_t sourceHeight,
    std::string textureSubAssetKey, std::string name, std::string& error);
NLS_CORE_API std::optional<SpriteArtifact> BuildSingleSpriteArtifact(
    const AssetMeta& meta, uint32_t sourceWidth, uint32_t sourceHeight,
    std::string textureSubAssetKey, std::string name, std::string& error,std::span<const uint8_t> sourceRgba);
NLS_CORE_API std::vector<uint8_t> SerializeSpriteArtifact(const SpriteArtifact& sprite);
NLS_CORE_API std::optional<SpriteArtifact> DeserializeSpriteArtifact(
    std::span<const uint8_t> bytes, std::string& error);
}
