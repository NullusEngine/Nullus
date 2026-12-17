#pragma once

#include "Rendering/Assets/ImportedScene.h"
#include "RenderDef.h"

#include <Math/Matrix4.h>
#include <Math/Quaternion.h>
#include <Math/Vector3.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace NLS::Render
{
// Declared here because SceneImportPipeline.h includes this header; the
// definitions live in SceneImportPipeline.cpp.
NLS_RENDER_API std::optional<std::pair<std::string, size_t>> ParsePrimitiveMeshSourceKey(
    const std::string& meshKey);
NLS_RENDER_API std::string BuildPrimitiveMeshSourceKey(
    const std::string& meshKey,
    size_t primitiveIndex);
// HLOD proxy sub-assets are mesh artifacts keyed as `hlod-proxy:<clusterKey>`.
// Import-time generation (HlodProxyBuilder) writes them, the generated model
// prefab turns them into inactive proxy GameObjects, and the runtime expands the
// cluster metadata into an HLOD cluster. Producers and consumers share this
// schema so the key and the clustered material slots cannot drift apart.
inline constexpr const char* kHlodProxySubAssetKeyPrefix = "hlod-proxy:";

[[nodiscard]] inline std::string BuildHlodProxySubAssetKey(const std::string& clusterKey)
{
    return std::string(kHlodProxySubAssetKeyPrefix) + clusterKey;
}

namespace HlodProxySchema
{
inline constexpr const char* PropertyName = "largeSceneHLOD";
inline constexpr const char* SourceField = "source";
inline constexpr const char* ImportedHierarchySource = "imported-hierarchy";
inline constexpr const char* ClusterKeyField = "clusterKey";
inline constexpr const char* ChildrenField = "children";
inline constexpr const char* ProxySubAssetKeyField = "proxySubAssetKey";
// Owners with several proxy groups (one per material) use a `clusters` array;
// a single group keeps the flat fields above so existing manifests keep working.
inline constexpr const char* ClustersField = "clusters";
// Screen-relative size (world size / camera distance) below which the runtime
// activates the proxy. Absent or <= 0 means the runtime derives it from the
// cluster's screen-space error budget at build/expand time.
inline constexpr const char* ActivationScreenRelativeSizeField = "activationScreenRelativeSize";
// Per-cluster screen-space error tolerance in pixels. The producer writes the
// source cluster's budget here; the runtime uses it to derive the activation
// threshold when ActivationScreenRelativeSizeField is absent.
inline constexpr const char* PixelErrorField = "pixelError";
}

// One proxy group selected by the offline cluster planner.
struct HlodProxyClusterPlan
{
    // Node whose GameObject owns the cluster and hosts the proxy child. The
    // runtime uses this node as the HLOD scope root.
    std::string ownerSourceKey;
    // Stable identifier for this group. A single group reuses the owner key so
    // existing `hlod-proxy:<node>` keys stay valid.
    std::string clusterKey;
    // Every child resolves to this one material key. A proxy carries a single
    // material index, so grouping by material keeps the merged proxy renderable.
    std::string materialKey;
    // Runtime child keys. For a split multi-primitive mesh these are the
    // synthesized `node:<owner>:primitive:<i>` keys the prefab emits, so the
    // runtime resolves each primitive's sourceObjectKey to its cluster.
    std::vector<std::string> childSourceKeys;
    // Geometry key per child, aligned with childSourceKeys. Matches the mesh
    // artifact sub-asset key (`mesh:...` or `mesh:.../primitive/i`).
    std::vector<std::string> childMeshKeys;
    // Scene node whose world matrix positions each child, aligned with the lists
    // above. A primitive child inherits its parent node's transform.
    std::vector<std::string> childTransformNodeKeys;
    // Runtime activation threshold (worldSize / camera distance) below which the
    // proxy takes over. Filled in after the proxy geometry is built so the value
    // can reflect the actual triangle reduction; 0 means "let the runtime
    // derive a default".
    float activationScreenRelativeSize = 0.0f;
    // Pixel error budget behind the threshold, for telemetry/tuning.
    float pixelError = 0.0f;
};

struct HlodProxyClusterPlanSettings
{
    // Merging one child replaces a single draw with a single draw.
    size_t minChildren = 2u;
    // Large groups split spatially so one proxy mesh cannot grow unbounded.
    size_t maxChildren = 32u;
};

namespace HlodProxyDetail
{
[[nodiscard]] inline const ImportedSceneNamedRecord* FindMaterialRecord(
    const ImportedScene& scene,
    const std::string& materialKey)
{
    if (materialKey.empty())
        return nullptr;
    const auto found = std::find_if(
        scene.materials.begin(),
        scene.materials.end(),
        [&materialKey](const ImportedSceneNamedRecord& candidate)
        {
            return candidate.sourceKey == materialKey;
        });
    return found != scene.materials.end() ? &*found : nullptr;
}

// The single material a proxy can render. A node without a resolvable material
// cannot join a proxy because the proxy mesh and renderer carry one slot.
[[nodiscard]] inline std::string ResolveProxyMaterialKey(
    const ImportedScene& scene,
    const std::string& meshKey)
{
    const auto found = std::find_if(
        scene.meshes.begin(),
        scene.meshes.end(),
        [&meshKey](const ImportedSceneNamedRecord& candidate)
        {
            return candidate.sourceKey == meshKey;
        });
    if (found != scene.meshes.end())
    {
        if (found->primitives.size() != 1u)
            return {};
        return found->primitives.front().materialKey;
    }

    if (const auto parsed = ParsePrimitiveMeshSourceKey(meshKey))
    {
        const auto parent = std::find_if(
            scene.meshes.begin(),
            scene.meshes.end(),
            [&parsed](const ImportedSceneNamedRecord& candidate)
            {
                return candidate.sourceKey == parsed->first;
            });
        if (parent != scene.meshes.end() && parsed->second < parent->primitives.size())
            return parent->primitives[parsed->second].materialKey;
    }
    return {};
}

[[nodiscard]] inline const ImportedSceneNamedRecord* FindMeshRecord(
    const ImportedScene& scene,
    const std::string& meshKey)
{
    const auto found = std::find_if(
        scene.meshes.begin(),
        scene.meshes.end(),
        [&meshKey](const ImportedSceneNamedRecord& candidate)
        {
            return candidate.sourceKey == meshKey;
        });
    return found != scene.meshes.end() ? &*found : nullptr;
}

[[nodiscard]] inline bool IsProxyCompatibleMaterial(const ImportedSceneNamedRecord& material)
{
    // Alpha-tested materials keep their coverage mask on the proxy, so only
    // blended ordering is disqualified.
    return material.alphaMode != "BLEND";
}

[[nodiscard]] inline Maths::Vector3 ReadNodeTranslation(const ImportedSceneNode& node)
{
    return node.translation.size() >= 3u
        ? Maths::Vector3(
            static_cast<float>(node.translation[0]),
            static_cast<float>(node.translation[1]),
            static_cast<float>(node.translation[2]))
        : Maths::Vector3::Zero;
}

[[nodiscard]] inline Maths::Quaternion ReadNodeRotation(const ImportedSceneNode& node)
{
    return node.rotation.size() >= 4u
        ? Maths::Quaternion(
            static_cast<float>(node.rotation[0]),
            static_cast<float>(node.rotation[1]),
            static_cast<float>(node.rotation[2]),
            static_cast<float>(node.rotation[3]))
        : Maths::Quaternion::Identity;
}

[[nodiscard]] inline Maths::Vector3 ReadNodeScale(const ImportedSceneNode& node)
{
    return node.scale.size() >= 3u
        ? Maths::Vector3(
            static_cast<float>(node.scale[0]),
            static_cast<float>(node.scale[1]),
            static_cast<float>(node.scale[2]))
        : Maths::Vector3::One;
}

[[nodiscard]] inline Maths::Matrix4 ComposeLocalMatrix(const ImportedSceneNode& node)
{
    return
        Maths::Matrix4::Translation(ReadNodeTranslation(node)) *
        Maths::Matrix4::Rotation(ReadNodeRotation(node)) *
        Maths::Matrix4::Scaling(ReadNodeScale(node));
}

// Local-to-world matrix by walking parent keys. Caches per node so a large
// hierarchy resolves each chain once. Unknown roots resolve to identity.
class NodeWorldMatrixResolver
{
public:
    explicit NodeWorldMatrixResolver(const ImportedScene& scene)
    {
        m_nodeByKey.reserve(scene.nodes.size());
        for (const auto& node : scene.nodes)
            m_nodeByKey.emplace(node.sourceKey, &node);
    }

    [[nodiscard]] const Maths::Matrix4& Resolve(const std::string& nodeKey)
    {
        if (const auto found = m_matrices.find(nodeKey); found != m_matrices.end())
            return found->second;

        std::vector<const ImportedSceneNode*> chain;
        std::unordered_set<std::string> visiting;
        const ImportedSceneNode* current = FindNode(nodeKey);
        while (current != nullptr && visiting.insert(current->sourceKey).second)
        {
            chain.push_back(current);
            current = current->parentKey.empty() ? nullptr : FindNode(current->parentKey);
        }

        Maths::Matrix4 world = Maths::Matrix4::Identity;
        for (auto iterator = chain.rbegin(); iterator != chain.rend(); ++iterator)
            world *= ComposeLocalMatrix(**iterator);

        m_matrices.emplace(nodeKey, world);
        return m_matrices.at(nodeKey);
    }

    [[nodiscard]] Maths::Vector3 ResolveAnchor(const std::string& nodeKey)
    {
        const auto& world = Resolve(nodeKey);
        return Maths::Vector3(world.data[3], world.data[7], world.data[11]);
    }

private:
    [[nodiscard]] const ImportedSceneNode* FindNode(const std::string& nodeKey) const
    {
        const auto found = m_nodeByKey.find(nodeKey);
        return found != m_nodeByKey.end() ? found->second : nullptr;
    }

    std::unordered_map<std::string, const ImportedSceneNode*> m_nodeByKey;
    std::unordered_map<std::string, Maths::Matrix4> m_matrices;
};
} // namespace HlodProxyDetail

// Decides which static opaque mesh nodes form proxy clusters.
//
// Bottom-up: mesh nodes expose themselves as residuals; a non-mesh node that
// accumulates at least `minChildren` residuals of the same material turns them
// into a cluster and returns nothing upward. A cluster therefore never nests
// inside another cluster, because the runtime resolves each primitive to its
// nearest metadata-bearing ancestor. Oversized groups split along their widest
// world-space axis; spatially far members then use separate proxies.
[[nodiscard]] inline std::vector<HlodProxyClusterPlan> BuildImportedHlodProxyClusterPlans(
    const ImportedScene& scene,
    const HlodProxyClusterPlanSettings& settings = {})
{
    using namespace HlodProxyDetail;

    std::vector<HlodProxyClusterPlan> plans;
    if (scene.nodes.empty())
        return plans;

    std::unordered_map<std::string, size_t> nodeIndexByKey;
    nodeIndexByKey.reserve(scene.nodes.size());
    for (size_t index = 0u; index < scene.nodes.size(); ++index)
        nodeIndexByKey.emplace(scene.nodes[index].sourceKey, index);

    std::unordered_map<std::string, std::vector<std::string>> childKeysByParent;
    std::vector<std::string> rootKeys;
    for (const auto& node : scene.nodes)
    {
        if (node.parentKey.empty() || nodeIndexByKey.find(node.parentKey) == nodeIndexByKey.end())
            rootKeys.push_back(node.sourceKey);
        else
            childKeysByParent[node.parentKey].push_back(node.sourceKey);
    }

    // Nodes driven by animation cannot be frozen into a static proxy.
    std::unordered_set<std::string> animatedNodeKeys;
    for (const auto& animation : scene.animations)
    {
        for (const auto& target : animation.targets)
        {
            const auto separator = target.find(':');
            if (separator != std::string::npos)
                animatedNodeKeys.insert(target.substr(0u, separator));
        }
    }

    NodeWorldMatrixResolver worldMatrices(scene);

    struct Residual
    {
        std::string nodeKey;
        std::string materialKey;
        // Geometry artifact key for this residual. Equals the node's meshKey for
        // a single-primitive node, or the synthesized primitive key for a split.
        std::string meshKey;
        // Scene node key whose transform positions this residual (the parent node
        // for primitive residuals).
        std::string transformNodeKey;
        Maths::Vector3 anchor;
    };

    // Expands a mesh node into proxyable residuals. A single-primitive mesh is one
    // residual; a split multi-primitive mesh becomes one residual per primitive so
    // the cluster can merge them under their material groups. Nodes that are
    // skinned, animated, or morph-driven are skipped entirely.
    const auto expandNodeResiduals = [&](const ImportedSceneNode& node) -> std::vector<Residual>
    {
        std::vector<Residual> residuals;
        if (node.meshKey.empty() || !node.skinKey.empty())
            return residuals;
        if (!animatedNodeKeys.empty() && animatedNodeKeys.find(node.sourceKey) != animatedNodeKeys.end())
            return residuals;

        const auto* mesh = FindMeshRecord(scene, node.meshKey);
        if (mesh == nullptr || mesh->morphTargetCount > 0u)
            return residuals;

        const auto anchor = worldMatrices.ResolveAnchor(node.sourceKey);

        if (mesh->primitives.size() <= 1u)
        {
            const auto materialKey = ResolveProxyMaterialKey(scene, node.meshKey);
            if (materialKey.empty())
                return residuals;
            const auto* material = FindMaterialRecord(scene, materialKey);
            if (material == nullptr || !IsProxyCompatibleMaterial(*material))
                return residuals;
            residuals.push_back({node.sourceKey, materialKey, node.meshKey, node.sourceKey, anchor});
            return residuals;
        }

        // Split mesh: each primitive becomes its own residual keyed by the
        // synthesized primitive source key the prefab uses for the child object.
        for (size_t primitiveIndex = 0u; primitiveIndex < mesh->primitives.size(); ++primitiveIndex)
        {
            const auto materialKey = mesh->primitives[primitiveIndex].materialKey;
            if (materialKey.empty())
                continue;
            const auto* material = FindMaterialRecord(scene, materialKey);
            if (material == nullptr || !IsProxyCompatibleMaterial(*material))
                continue;
            residuals.push_back({
                node.sourceKey + ":primitive:" + std::to_string(primitiveIndex),
                materialKey,
                ParsePrimitiveMeshSourceKey(node.meshKey).has_value()
                    ? node.meshKey
                    : BuildPrimitiveMeshSourceKey(node.meshKey, primitiveIndex),
                node.sourceKey,
                anchor});
        }
        return residuals;
    };

    const size_t minChildren = (std::max)(settings.minChildren, size_t {1u});
    const size_t maxChildren = (std::max)(settings.maxChildren, minChildren);

    std::unordered_map<std::string, std::vector<Residual>> residualByNode;
    residualByNode.reserve(scene.nodes.size());

    const auto visit = [&](auto&& self, const std::string& nodeKey) -> std::vector<Residual>
    {
        std::vector<Residual> residuals;
        const auto nodeIt = nodeIndexByKey.find(nodeKey);
        if (nodeIt == nodeIndexByKey.end())
            return residuals;
        const auto& node = scene.nodes[nodeIt->second];

        if (!node.meshKey.empty())
        {
            const auto nodeResiduals = expandNodeResiduals(node);
            residuals.insert(residuals.end(), nodeResiduals.begin(), nodeResiduals.end());
            for (const auto& childKey : childKeysByParent[node.sourceKey])
            {
                const auto childResiduals = self(self, childKey);
                residuals.insert(residuals.end(), childResiduals.begin(), childResiduals.end());
            }
            residualByNode.emplace(node.sourceKey, residuals);
            return residuals;
        }

        for (const auto& childKey : childKeysByParent[node.sourceKey])
        {
            const auto childResiduals = self(self, childKey);
            residuals.insert(residuals.end(), childResiduals.begin(), childResiduals.end());
        }

        if (residuals.size() < minChildren)
        {
            residualByNode.emplace(node.sourceKey, std::move(residuals));
            return residualByNode.at(node.sourceKey);
        }

        // Group by material: one proxy mesh carries exactly one material.
        std::map<std::string, std::vector<Residual>> byMaterial;
        for (const auto& residual : residuals)
            byMaterial[residual.materialKey].push_back(residual);

        std::vector<Residual> leftovers;
        size_t emittedThisOwner = 0u;
        for (auto& [materialKey, group] : byMaterial)
        {
            std::sort(
                group.begin(),
                group.end(),
                [](const Residual& lhs, const Residual& rhs)
                {
                    return lhs.nodeKey < rhs.nodeKey;
                });
            if (group.size() < minChildren)
            {
                leftovers.insert(leftovers.end(), group.begin(), group.end());
                continue;
            }

            // Split by the widest world axis. The list was just sorted by node key,
            // so equal extents resolve deterministically.
            Maths::Vector3 minimum = group.front().anchor;
            Maths::Vector3 maximum = group.front().anchor;
            for (const auto& residual : group)
            {
                auto& low = residual.anchor;
                auto& high = residual.anchor;
                minimum.x = (std::min)(minimum.x, low.x);
                minimum.y = (std::min)(minimum.y, low.y);
                minimum.z = (std::min)(minimum.z, low.z);
                maximum.x = (std::max)(maximum.x, high.x);
                maximum.y = (std::max)(maximum.y, high.y);
                maximum.z = (std::max)(maximum.z, high.z);
            }
            const auto extent = maximum - minimum;
            const int axis = extent.x >= extent.y && extent.x >= extent.z
                ? 0
                : extent.y >= extent.z ? 1 : 2;

            std::stable_sort(
                group.begin(),
                group.end(),
                [axis](const Residual& lhs, const Residual& rhs)
                {
                    return lhs.anchor.array[axis] < rhs.anchor.array[axis];
                });

            std::vector<std::vector<Residual>> chunks;
            for (size_t begin = 0u; begin < group.size(); begin += maxChildren)
            {
                const auto end = (std::min)(begin + maxChildren, group.size());
                std::vector<Residual> chunk(group.begin() + begin, group.begin() + end);
                // Fold a trailing single child into the previous chunk instead of
                // emitting a cluster that saves no draw.
                if (chunk.size() < minChildren && !chunks.empty())
                    chunks.back().insert(chunks.back().end(), chunk.begin(), chunk.end());
                else
                    chunks.push_back(std::move(chunk));
            }

            size_t emitted = 0u;
            for (auto& chunk : chunks)
            {
                if (chunk.size() < minChildren)
                {
                    leftovers.insert(leftovers.end(), chunk.begin(), chunk.end());
                    continue;
                }
                std::sort(
                    chunk.begin(),
                    chunk.end(),
                    [](const Residual& lhs, const Residual& rhs)
                    {
                        return lhs.nodeKey < rhs.nodeKey;
                    });

                HlodProxyClusterPlan plan;
                plan.ownerSourceKey = node.sourceKey;
                plan.materialKey = materialKey;
                plan.childSourceKeys.reserve(chunk.size());
                plan.childMeshKeys.reserve(chunk.size());
                plan.childTransformNodeKeys.reserve(chunk.size());
                for (const auto& residual : chunk)
                {
                    plan.childSourceKeys.push_back(residual.nodeKey);
                    plan.childMeshKeys.push_back(residual.meshKey);
                    plan.childTransformNodeKeys.push_back(residual.transformNodeKey);
                }
                // The first group of a single-group owner keeps the owner key so
                // existing `hlod-proxy:<node>` keys stay valid; every further group
                // or split appends the owner-wide counter, which cannot collide
                // across material groups.
                plan.clusterKey = (emittedThisOwner == 0u && byMaterial.size() == 1u && chunks.size() == 1u)
                    ? node.sourceKey
                    : node.sourceKey + ":hlod" + std::to_string(emittedThisOwner);
                plans.push_back(std::move(plan));
                ++emitted;
                ++emittedThisOwner;
            }
        }

        residualByNode.emplace(node.sourceKey, leftovers);
        return leftovers;
    };

    for (const auto& rootKey : rootKeys)
        visit(visit, rootKey);

    std::sort(
        plans.begin(),
        plans.end(),
        [](const HlodProxyClusterPlan& lhs, const HlodProxyClusterPlan& rhs)
        {
            return lhs.clusterKey < rhs.clusterKey;
        });
    return plans;
}
} // namespace NLS::Render
