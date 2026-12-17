#include "Rendering/Assets/HlodProxyBuilder.h"

#include "Rendering/Assets/MeshReduction.h"
#include "Rendering/Geometry/BoundingSphereUtils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <vector>

namespace NLS::Render
{
namespace
{
[[nodiscard]] const ImportedSceneNode* FindNode(
    const ImportedScene& scene,
    const std::string& nodeKey)
{
    const auto found = std::find_if(
        scene.nodes.begin(),
        scene.nodes.end(),
        [&nodeKey](const ImportedSceneNode& node)
        {
            return node.sourceKey == nodeKey;
        });
    return found != scene.nodes.end() ? &*found : nullptr;
}

[[nodiscard]] Vertex TransformVertex(
    const Vertex& vertex,
    const Maths::Matrix4& transform,
    const Maths::Matrix4& normalTransform)
{
    auto transformed = vertex;

    const auto position = transform * Maths::Vector4(
        vertex.position[0],
        vertex.position[1],
        vertex.position[2],
        1.0f);
    transformed.position[0] = position.x;
    transformed.position[1] = position.y;
    transformed.position[2] = position.z;

    // Normals and tangents use the inverse transpose so non-uniform scale keeps
    // them perpendicular to the transformed surface.
    const auto transformDirection = [&normalTransform](const float x, const float y, const float z, float* out)
    {
        const auto direction = normalTransform * Maths::Vector4(x, y, z, 0.0f);
        auto length = std::sqrt(
            direction.x * direction.x +
            direction.y * direction.y +
            direction.z * direction.z);
        if (!(length > 0.0f) || !std::isfinite(length))
            length = 1.0f;
        out[0] = direction.x / length;
        out[1] = direction.y / length;
        out[2] = direction.z / length;
    };
    transformDirection(
        vertex.normals[0],
        vertex.normals[1],
        vertex.normals[2],
        transformed.normals);
    transformDirection(
        vertex.tangent[0],
        vertex.tangent[1],
        vertex.tangent[2],
        transformed.tangent);
    transformDirection(
        vertex.bitangent[0],
        vertex.bitangent[1],
        vertex.bitangent[2],
        transformed.bitangent);
    return transformed;
}

void AppendMesh(MeshArtifactData& merged, const MeshArtifactData& child, const Maths::Matrix4& transform)
{
    // A zero-scale or mirrored node makes the inverse singular. Skipping the
    // child is wrong (it is visible in the scene), so fall back to reusing the
    // linear part for direction when it is non-degenerate, otherwise keep the
    // source directions unchanged.
    auto normalTransform = transform;
    const auto determinant = Maths::Matrix4::Determinant(transform);
    if (std::isfinite(determinant) && std::abs(determinant) > 1e-9f)
        normalTransform = Maths::Matrix4::Transpose(Maths::Matrix4::Inverse(transform));

    const auto vertexOffset = static_cast<uint32_t>(merged.vertices.size());
    merged.vertices.reserve(merged.vertices.size() + child.vertices.size());
    for (const auto& vertex : child.vertices)
        merged.vertices.push_back(TransformVertex(vertex, transform, normalTransform));

    merged.indices.reserve(merged.indices.size() + child.indices.size());
    for (const auto index : child.indices)
    {
        if (index >= child.vertices.size())
            continue;
        merged.indices.push_back(vertexOffset + index);
    }
}

// Baking per-child transforms produces duplicate vertices at every seam. An
// exact-attribute weld drops those duplicates, which both shrinks the merged
// buffer and gives the reducer connectivity across child boundaries. The
// vendored meshoptimizer build only ships the simplifier, so this is local.
void WeldMergedVertices(MeshArtifactData& merged)
{
    if (merged.vertices.empty() || merged.indices.empty())
        return;

    struct VertexKey
    {
        std::array<float, 3u> position;
        std::array<float, 2u> texCoords;
        std::array<float, 3u> normals;
        std::array<float, 3u> tangent;
        std::array<float, 3u> bitangent;

        [[nodiscard]] bool operator==(const VertexKey& other) const
        {
            return position == other.position &&
                texCoords == other.texCoords &&
                normals == other.normals &&
                tangent == other.tangent &&
                bitangent == other.bitangent;
        }
    };

    struct VertexKeyHash
    {
        [[nodiscard]] static uint32_t Quantize(const float value)
        {
            // Positions that differ only by float noise at a seam would otherwise
            // survive the weld. Quantizing to 1/10000 of a unit is below any
            // authored mesh tolerance and keeps the weld deterministic.
            const auto scaled = std::round(value * 10000.0f);
            return static_cast<uint32_t>(static_cast<int32_t>(scaled));
        }

        [[nodiscard]] size_t operator()(const VertexKey& key) const
        {
            size_t hash = 0xcbf29ce484222325ull;
            const auto mix = [&hash](const auto value)
            {
                hash ^= static_cast<size_t>(value);
                hash *= 0x100000001b3ull;
            };
            for (const auto value : key.position)
                mix(Quantize(value));
            for (const auto value : key.texCoords)
                mix(Quantize(value));
            for (const auto value : key.normals)
                mix(Quantize(value));
            for (const auto value : key.tangent)
                mix(Quantize(value));
            for (const auto value : key.bitangent)
                mix(Quantize(value));
            return hash;
        }
    };

    const auto makeKey = [](const Vertex& vertex)
    {
        VertexKey key;
        for (size_t axis = 0u; axis < 3u; ++axis)
        {
            key.position[axis] = vertex.position[axis];
            key.normals[axis] = vertex.normals[axis];
            key.tangent[axis] = vertex.tangent[axis];
            key.bitangent[axis] = vertex.bitangent[axis];
        }
        key.texCoords[0] = vertex.texCoords[0];
        key.texCoords[1] = vertex.texCoords[1];
        return key;
    };

    std::unordered_map<VertexKey, uint32_t, VertexKeyHash> remap;
    remap.reserve(merged.vertices.size());

    std::vector<Vertex> welded;
    welded.reserve(merged.vertices.size());
    std::vector<uint32_t> weldedIndices;
    weldedIndices.reserve(merged.indices.size());
    for (const auto index : merged.indices)
    {
        if (index >= merged.vertices.size())
            continue;
        const auto key = makeKey(merged.vertices[index]);
        const auto [iterator, inserted] = remap.try_emplace(
            key,
            static_cast<uint32_t>(welded.size()));
        if (inserted)
            welded.push_back(merged.vertices[index]);
        weldedIndices.push_back(iterator->second);
    }

    if (welded.size() < merged.vertices.size())
    {
        merged.vertices = std::move(welded);
        merged.indices = std::move(weldedIndices);
    }
}

[[nodiscard]] uint32_t ResolveMinimumTriangleCount(
    const uint32_t sourceTriangleCount,
    const HlodProxyBuildSettings& settings)
{
    const auto ratioFloor = static_cast<uint32_t>(std::floor(
        static_cast<double>(sourceTriangleCount) * settings.minimumTriangleRatio));
    return (std::min)(
        sourceTriangleCount,
        (std::max)(settings.minimumTriangleCount, ratioFloor));
}

[[nodiscard]] HlodProxyBuildResult BuildOneProxy(
    const ImportedScene& scene,
    const HlodProxyClusterPlan& plan,
    const HlodProxyMeshResolver& resolveMesh,
    const HlodProxyBuildSettings& settings,
    HlodProxyDetail::NodeWorldMatrixResolver& worldMatrices)
{
    HlodProxyBuildResult result;
    result.plan = plan;

    if (FindNode(scene, plan.ownerSourceKey) == nullptr)
    {
        result.diagnostic = "hlod-proxy-owner-missing";
        return result;
    }

    // Build in the owner's local space so the generated proxy object needs no
    // extra transform: childLocalToOwner = inverse(ownerWorld) * childWorld.
    const auto ownerToLocal = Maths::Matrix4::Inverse(worldMatrices.Resolve(plan.ownerSourceKey));

    MeshArtifactData merged;
    bool hasGeometry = false;
    const auto resolveChildGeometry = [&](const size_t index) -> const std::string*
    {
        // Plans built by the multi-primitive-aware planner carry explicit mesh and
        // transform keys. Fall back to the legacy node-derived lookup for plans
        // built before those fields existed.
        if (index < plan.childMeshKeys.size() && !plan.childMeshKeys[index].empty())
            return &plan.childMeshKeys[index];
        return nullptr;
    };
    for (size_t childIndex = 0u; childIndex < plan.childSourceKeys.size(); ++childIndex)
    {
        const auto& childKey = plan.childSourceKeys[childIndex];
        std::string meshKey;
        std::string transformNodeKey;
        if (const auto* plannedMeshKey = resolveChildGeometry(childIndex); plannedMeshKey != nullptr)
        {
            meshKey = *plannedMeshKey;
            transformNodeKey =
                childIndex < plan.childTransformNodeKeys.size() && !plan.childTransformNodeKeys[childIndex].empty()
                ? plan.childTransformNodeKeys[childIndex]
                : childKey;
        }
        else
        {
            const auto* child = FindNode(scene, childKey);
            if (child == nullptr || child->meshKey.empty())
                continue;
            meshKey = child->meshKey;
            transformNodeKey = childKey;
        }

        const auto childMesh = resolveMesh(meshKey);
        if (!childMesh.has_value() ||
            childMesh->vertices.empty() ||
            childMesh->indices.empty())
        {
            continue;
        }

        AppendMesh(merged, *childMesh, ownerToLocal * worldMatrices.Resolve(transformNodeKey));
        hasGeometry = true;
    }

    if (!hasGeometry || merged.vertices.empty() || merged.indices.empty())
    {
        result.diagnostic = "hlod-proxy-source-geometry-missing";
        return result;
    }

    WeldMergedVertices(merged);

    const auto sourceTriangleCount = static_cast<uint32_t>(merged.indices.size() / 3u);
    result.sourceTriangleCount = sourceTriangleCount;
    if (sourceTriangleCount < settings.minimumClusterTriangleCount)
    {
        result.diagnostic = "hlod-proxy-cluster-too-small";
        return result;
    }

    const auto target = (std::max)(
        1u,
        static_cast<uint32_t>(std::floor(
            static_cast<double>(sourceTriangleCount) * settings.targetTriangleRatio)));
    const auto minimum = ResolveMinimumTriangleCount(sourceTriangleCount, settings);

    auto proxy = target >= minimum && target < sourceTriangleCount
        ? ReduceMeshArtifactWithinError(merged, target, settings.maximumRelativeError)
        : std::nullopt;

    if (proxy.has_value())
    {
        result.simplified = true;
        result.proxyTriangleCount = static_cast<uint32_t>(proxy->indices.size() / 3u);
        result.mesh = std::move(*proxy);
    }
    else
    {
        // Keeping the merged geometry is still a win: the cluster drops from N
        // draws to 1. Simplification stays best-effort because a proxy that loses
        // its silhouette is worse than a dense proxy.
        result.proxyTriangleCount = sourceTriangleCount;
        result.mesh = std::move(merged);
        result.diagnostic = "hlod-proxy-simplification-skipped";
    }

    // The proxy renderer carries exactly one material slot, so the mesh index is
    // always 0 regardless of where the material sits in the source scene.
    result.mesh.materialIndex = 0u;
    result.mesh.boundingSphere = ComputeBoundingSphere(result.mesh.vertices);
    result.mesh.hasBoundingSphere = true;
    result.pixelError = settings.pixelError;
    result.activationScreenRelativeSize = DeriveHlodProxyActivationScreenRelativeSize(
        sourceTriangleCount,
        result.proxyTriangleCount,
        settings.pixelError,
        settings.referenceViewportHeightPixels,
        settings.minActivationScreenRelativeSize,
        settings.maxActivationScreenRelativeSize);
    result.plan.activationScreenRelativeSize = result.activationScreenRelativeSize;
    result.plan.pixelError = settings.pixelError;
    result.success = true;
    return result;
}
} // namespace

float DeriveHlodProxyActivationScreenRelativeSize(
    const uint32_t sourceTriangleCount,
    const uint32_t proxyTriangleCount,
    const float pixelError,
    const float referenceViewportHeightPixels,
    const float minScreenRelativeSize,
    const float maxScreenRelativeSize)
{
    // A proxy replaces `source/proxy` triangles with one. The lost detail is
    // proportional to the reduction; expressed as screen-space error it scales
    // with how large the cluster appears on screen. Solving for the largest
    // on-screen size that keeps the deviation inside the pixel budget gives the
    // switch threshold: a smaller proxy reduction tolerates a larger on-screen
    // size, while a near-total collapse may only activate far away.
    const auto source = (std::max)(sourceTriangleCount, uint32_t {1u});
    const auto proxy = (std::min)((std::max)(proxyTriangleCount, uint32_t {1u}), source);
    const auto reduction = 1.0f - static_cast<float>(proxy) / static_cast<float>(source);
    const auto viewportHeight =
        referenceViewportHeightPixels > 1.0f ? referenceViewportHeightPixels : 1080.0f;
    const auto errorBudgetPixels = (std::max)(pixelError, 0.0f);
    if (errorBudgetPixels <= 0.0f || reduction <= 1e-4f)
        return (std::clamp)(0.03f, minScreenRelativeSize, maxScreenRelativeSize);
    // A cluster covering `s` of the viewport height and losing `reduction` of its
    // detail deviates by about `reduction * s * viewportHeight / 2` pixels.
    // Solving `reduction * s * viewportHeight / 2 == pixelError` for s is the
    // activation size.
    const auto derived =
        (2.0f * errorBudgetPixels) /
        (reduction * viewportHeight);
    return (std::clamp)(derived, minScreenRelativeSize, maxScreenRelativeSize);
}

std::vector<HlodProxyBuildResult> BuildHlodProxyArtifacts(
    const ImportedScene& scene,
    const std::vector<HlodProxyClusterPlan>& plans,
    const HlodProxyMeshResolver& resolveMesh,
    const HlodProxyBuildSettings& settings)
{
    std::vector<HlodProxyBuildResult> results;
    if (plans.empty() || !resolveMesh)
        return results;

    results.reserve(plans.size());
    auto worldMatrices = HlodProxyDetail::NodeWorldMatrixResolver(scene);
    for (const auto& plan : plans)
        results.push_back(BuildOneProxy(scene, plan, resolveMesh, settings, worldMatrices));
    return results;
}

std::vector<HlodProxyBuildResult> BuildHlodProxyArtifacts(
    const ImportedScene& scene,
    const HlodProxyMeshResolver& resolveMesh,
    const HlodProxyBuildSettings& settings)
{
    return BuildHlodProxyArtifacts(
        scene,
        BuildImportedHlodProxyClusterPlans(scene),
        resolveMesh,
        settings);
}
} // namespace NLS::Render
