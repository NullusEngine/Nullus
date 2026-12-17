#include "Core/SceneViewMeshQueries.h"

#include <Jobs/BackgroundJobQueue.h>
#include <Math/Vector4.h>
#include <Rendering/Assets/MeshArtifact.h>

#include <atomic>
#include <cmath>
#include <utility>

namespace NLS::Editor
{
namespace
{
using Maths::Matrix4;
using Maths::Vector2;
using Maths::Vector3;
using Maths::Vector4;

Vector3 TransformVertex(const Matrix4& world, const Render::Vertex& vertex)
{
    const auto p = world * Vector4{vertex.position[0], vertex.position[1], vertex.position[2], 1.0f};
    return {p.x, p.y, p.z};
}

std::optional<float> RayTriangle(const SceneViewPlacementRay& ray, Vector3 a, Vector3 b, Vector3 c)
{
    const auto edgeU = b - a;
    const auto edgeV = c - a;
    const auto edgeCross = Vector3::Cross(ray.direction, edgeV);
    const float determinant = Vector3::Dot(edgeU, edgeCross);
    const float epsilon = 1.e-6f * Vector3::Length(edgeU) * Vector3::Length(edgeV);
    if (!std::isfinite(determinant) || std::abs(determinant) <= epsilon) return std::nullopt;
    const auto offset = ray.origin - a;
    const float u = Vector3::Dot(offset, edgeCross) / determinant;
    if (u < 0.0f || u > 1.0f) return std::nullopt;
    const auto offsetCross = Vector3::Cross(offset, edgeU);
    const float v = Vector3::Dot(ray.direction, offsetCross) / determinant;
    if (v < 0.0f || u + v > 1.0f) return std::nullopt;
    const float distance = Vector3::Dot(edgeV, offsetCross) / determinant;
    return distance > 0.0f && std::isfinite(distance) ? std::optional{distance} : std::nullopt;
}
}

std::optional<SceneVertexHit> MeasureSceneVertex(Vector3 point, const Matrix4& viewProjection,
    Vector2 viewportSize, Vector2 pointer)
{
    const auto clip = viewProjection * Vector4{point.x, point.y, point.z, 1.0f};
    if (clip.w <= 1.e-6f || clip.z < -clip.w || clip.z > clip.w) return std::nullopt;
    const float dx = (1.0f + clip.x / clip.w) * viewportSize.x * 0.5f - pointer.x;
    const float dy = (1.0f - clip.y / clip.w) * viewportSize.y * 0.5f - pointer.y;
    const float distanceSquared = dx * dx + dy * dy;
    if (!std::isfinite(distanceSquared)) return std::nullopt;
    return SceneVertexHit{point, distanceSquared};
}

std::optional<SceneVertexHit> FindNearestSceneMeshVertex(const Render::MeshArtifactData& mesh,
    const Matrix4& world, const Matrix4& viewProjection, Vector2 viewportSize, Vector2 pointer, float maxDistanceSquared)
{
    std::optional<SceneVertexHit> nearest;
    for (const auto& vertex : mesh.vertices)
    {
        const auto hit = MeasureSceneVertex(TransformVertex(world, vertex), viewProjection, viewportSize, pointer);
        if (hit && hit->distanceSquared < maxDistanceSquared)
        {
            maxDistanceSquared = hit->distanceSquared;
            nearest = *hit;
        }
    }
    return nearest;
}

std::optional<float> RaycastSceneMesh(const Render::MeshArtifactData& mesh,
    const Matrix4& world, const SceneViewPlacementRay& ray, float maxDistance)
{
    std::optional<float> nearest;
    const auto test = [&](size_t a, size_t b, size_t c) {
        if (a >= mesh.vertices.size() || b >= mesh.vertices.size() || c >= mesh.vertices.size()) return;
        const auto hit = RayTriangle(ray, TransformVertex(world, mesh.vertices[a]),
            TransformVertex(world, mesh.vertices[b]), TransformVertex(world, mesh.vertices[c]));
        if (hit && *hit < maxDistance)
        {
            maxDistance = *hit;
            nearest = *hit;
        }
    };
    if (mesh.indices.empty())
    {
        for (size_t index = 0; index + 2 < mesh.vertices.size(); index += 3) test(index, index + 1, index + 2);
    }
    else
    {
        for (size_t index = 0; index + 2 < mesh.indices.size(); index += 3)
            test(mesh.indices[index], mesh.indices[index + 1], mesh.indices[index + 2]);
    }
    return nearest;
}

struct SceneViewMeshCache::Load
{
    std::atomic<bool> complete{false};
    std::shared_ptr<const Render::MeshArtifactData> mesh;
};

SceneViewMeshCache::Result SceneViewMeshCache::Request(const std::string& artifact)
{
    if (artifact.empty()) return {};
    const auto result = [](const Load& load) -> Result {
        if (!load.complete.load(std::memory_order_acquire)) return {true, {}};
        return {false, load.mesh};
    };
    if (auto existing = m_entries.find(artifact); existing != m_entries.end())
    {
        existing->second.accessed = ++m_accessClock;
        return result(*existing->second.load);
    }

    constexpr size_t kMaxEntries = 128;
    constexpr size_t kMaxInflight = 8;
    size_t inflight = 0;
    auto oldest = m_entries.end();
    for (auto entry = m_entries.begin(); entry != m_entries.end(); ++entry)
    {
        if (!entry->second.load->complete.load(std::memory_order_acquire)) ++inflight;
        else if (oldest == m_entries.end() || entry->second.accessed < oldest->second.accessed) oldest = entry;
    }
    if (inflight >= kMaxInflight) return {true, {}};
    if (m_entries.size() >= kMaxEntries && oldest != m_entries.end()) m_entries.erase(oldest);

    struct RequestData
    {
        std::string path;
        std::shared_ptr<Load> load;
    };
    auto load = std::make_shared<Load>();
    auto* request = new RequestData{artifact, load};
    Base::BackgroundJobDesc job{};
    job.debugName = "Read Scene Mesh Geometry";
    job.userData = request;
    job.function = [](void* opaque) {
        std::unique_ptr<RequestData> data(static_cast<RequestData*>(opaque));
        try
        {
            if (auto mesh = Render::LoadMeshArtifact(data->path))
                data->load->mesh = std::make_shared<Render::MeshArtifactData>(std::move(*mesh));
        }
        catch (...)
        {
            // The artifact may be replaced or removed while an import is publishing.
        }
        data->load->complete.store(true, std::memory_order_release);
    };
    job.cancelUserData = request;
    job.cancelFunction = [](void* opaque) {
        std::unique_ptr<RequestData> data(static_cast<RequestData*>(opaque));
        data->load->complete.store(true, std::memory_order_release);
    };
    if (Base::ScheduleBackgroundJob(job).id == 0)
    {
        delete request;
        return {};
    }
    m_entries.emplace(artifact, Entry{load, ++m_accessClock});
    return result(*load);
}
}
