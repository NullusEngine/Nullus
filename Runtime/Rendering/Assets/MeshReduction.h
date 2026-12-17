#pragma once

#include "Rendering/Assets/StaticMeshBuildDef.h"
#include "Rendering/Assets/MeshArtifact.h"

#include <cstdint>
#include <optional>

namespace NLS::Render
{
// Reduces a triangle mesh to at most targetTriangleCount triangles.
// The reducer preserves vertex attributes and the source material assignment.
NLS_STATIC_MESH_BUILD_API std::optional<MeshArtifactData> ReduceMeshArtifact(
    const MeshArtifactData& source,
    uint32_t targetTriangleCount);

// Strict variant used by the LOD build pipeline. It gives up instead of falling
// back to index decimation, so a level that cannot be simplified inside the
// error budget is reported as "not reducible" rather than silently losing
// triangles and silhouette. maxRelativeError is relative to the mesh extent.
NLS_STATIC_MESH_BUILD_API std::optional<MeshArtifactData> ReduceMeshArtifactWithinError(
    const MeshArtifactData& source,
    uint32_t targetTriangleCount,
    float maxRelativeError);
}
