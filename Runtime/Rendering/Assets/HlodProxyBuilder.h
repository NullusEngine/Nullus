#pragma once

#include "Rendering/Assets/HlodProxySchema.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Assets/StaticMeshBuildDef.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace NLS::Render
{
// Resolves the source geometry for a mesh key. The offline importer supplies
// parsed mesh data; the cooker reads the already-cooked artifact. Returning
// nullopt means the child cannot participate and must be skipped.
using HlodProxyMeshResolver =
    std::function<std::optional<MeshArtifactData>(const std::string& meshKey)>;

struct HlodProxyBuildSettings
{
    // Fraction of the merged triangle count kept in the proxy. HLOD proxies are
    // viewed at a distance, so half the source detail is a conservative default.
    float targetTriangleRatio = 0.5f;
    // Absolute floor: a proxy below this cannot describe the cluster silhouette.
    uint32_t minimumTriangleCount = 12u;
    // Never drop below this fraction of merged triangles; it stops thin,
    // disconnected cluster geometry from collapsing into slivers.
    float minimumTriangleRatio = 0.05f;
    // Relative simplification error budget. Larger clusters tolerate more
    // deformation because they are only drawn when small on screen.
    float maximumRelativeError = 0.01f;
    // Triangles below this count never justify a separate proxy.
    uint32_t minimumClusterTriangleCount = 24u;
    // Screen-space error budget the proxy may deviate by, in pixels at the
    // activation distance. Drives the derived activation screen-relative size.
    float pixelError = 12.0f;
    // Viewport height the pixel budget is measured against.
    float referenceViewportHeightPixels = 1080.0f;
    // Hard bounds for the derived activation threshold so a degenerate cluster
    // never activates too early or too late.
    float minActivationScreenRelativeSize = 0.01f;
    float maxActivationScreenRelativeSize = 0.5f;
};

struct HlodProxyBuildResult
{
    bool success = false;
    HlodProxyClusterPlan plan;
    // Merged, localized, simplified proxy geometry. materialIndex points at the
    // plan material inside the shared material-slot ordering.
    MeshArtifactData mesh;
    uint32_t sourceTriangleCount = 0u;
    uint32_t proxyTriangleCount = 0u;
    // Set when simplification had to be skipped and the merged geometry is used.
    bool simplified = false;
    // Derived threshold: the screen-relative size (worldSize / distance) below
    // which the cluster should switch to the proxy. Emitted into prefab metadata
    // so the runtime does not hardcode a magic number.
    float activationScreenRelativeSize = 0.0f;
    // The pixel error budget that produced the threshold.
    float pixelError = 0.0f;
    std::string diagnostic;
};

// Derives the screen-relative activation size for a cluster from the triangle
// reduction and the screen-space pixel budget. Shared by the builder (to write
// the threshold into metadata) and any consumer that must recompute it.
NLS_STATIC_MESH_BUILD_API float DeriveHlodProxyActivationScreenRelativeSize(
    uint32_t sourceTriangleCount,
    uint32_t proxyTriangleCount,
    float pixelError,
    float referenceViewportHeightPixels = 1080.0f,
    float minScreenRelativeSize = 0.01f,
    float maxScreenRelativeSize = 0.5f);

// Builds one proxy mesh per plan that has enough proxyable geometry. Child
// vertices are baked into the owner's local space so the generated proxy
// GameObject can keep an identity local transform.
NLS_STATIC_MESH_BUILD_API std::vector<HlodProxyBuildResult> BuildHlodProxyArtifacts(
    const ImportedScene& scene,
    const std::vector<HlodProxyClusterPlan>& plans,
    const HlodProxyMeshResolver& resolveMesh,
    const HlodProxyBuildSettings& settings = {});

// Convenience wrapper that also runs the deterministic cluster planner.
NLS_STATIC_MESH_BUILD_API std::vector<HlodProxyBuildResult> BuildHlodProxyArtifacts(
    const ImportedScene& scene,
    const HlodProxyMeshResolver& resolveMesh,
    const HlodProxyBuildSettings& settings = {});
} // namespace NLS::Render
