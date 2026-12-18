#pragma once

#include <cstdint>
#include <span>

namespace NLS::Render
{
/// @brief Contiguous indexed triangles sharing one renderer material slot.
struct SubMesh
{
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    uint32_t materialIndex = 0;
    /// Source material for previews and baking before renderer overrides.
    uint32_t sourceMaterialIndex = UINT32_MAX;

    /// @brief Compare index ranges and material slots.
    /// @param other Range to compare.
    /// @return True when all fields match.
    bool operator==(const SubMesh& other) const = default;
};

/**
 * @brief Validate a complete, ordered partition of a triangle index buffer.
 * @param ranges Explicit submeshes, or empty for a legacy whole-mesh binding.
 * @param indexCount Number of indices in the parent buffer.
 * @return True when the ranges cover the buffer exactly and use valid material slots.
 */
inline bool ValidSubMeshRanges(std::span<const SubMesh> ranges, uint32_t indexCount)
{
    uint32_t next = 0;
    for (const auto& range : ranges)
    {
        if (range.firstIndex != next || range.indexCount == 0 || range.indexCount % 3 != 0 || range.indexCount > indexCount - next || range.materialIndex >= 65536u)
            return false;
        next += range.indexCount;
    }
    return ranges.empty() || next == indexCount;
}
} // namespace NLS::Render
