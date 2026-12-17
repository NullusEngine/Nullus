#pragma once

#include "Core/SceneViewToolbarState.h"
#include <Math/Matrix4.h>
#include <memory>
#include <string>
#include <unordered_map>

namespace NLS::Render { struct MeshArtifactData; }

namespace NLS::Editor
{
struct SceneVertexHit
{
    Maths::Vector3 position;
    float distanceSquared;
};

std::optional<SceneVertexHit> MeasureSceneVertex(Maths::Vector3 point, const Maths::Matrix4& viewProjection,
    Maths::Vector2 viewportSize, Maths::Vector2 pointer);
std::optional<SceneVertexHit> FindNearestSceneMeshVertex(const Render::MeshArtifactData& mesh,
    const Maths::Matrix4& world, const Maths::Matrix4& viewProjection,
    Maths::Vector2 viewportSize, Maths::Vector2 pointer, float maxDistanceSquared);
std::optional<float> RaycastSceneMesh(const Render::MeshArtifactData& mesh,
    const Maths::Matrix4& world, const SceneViewPlacementRay& ray, float maxDistance);

// Published mesh artifacts are immutable. Queries on the editor thread can poll the decoded geometry.
class SceneViewMeshCache
{
public:
    struct Result
    {
        bool pending = false;
        std::shared_ptr<const Render::MeshArtifactData> mesh;
    };
    Result Request(const std::string& artifact);

private:
    struct Load;
    struct Entry
    {
        std::shared_ptr<Load> load;
        uint64_t accessed = 0;
    };
    std::unordered_map<std::string, Entry> m_entries;
    uint64_t m_accessClock = 0;
};
}
