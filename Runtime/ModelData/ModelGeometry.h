#pragma once

#include <Rendering/Geometry/Vertex.h>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace NLS::Render
{
/// @brief Owned CPU geometry of one source primitive before artifact assembly.
struct ParsedMeshData
{
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    uint32_t materialIndex = 0u;
    uint32_t sourceMeshIndex = std::numeric_limits<uint32_t>::max();
    std::string sourceKey;
    std::vector<uint32_t> sourceVertexIndices;
    uint32_t primitiveIndex = 0;
};
} // namespace NLS::Render
