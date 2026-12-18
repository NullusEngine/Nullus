#pragma once

#include "Rendering/RenderDef.h"
#include "Rendering/Geometry/BoundingSphere.h"
#include "Rendering/Geometry/Vertex.h"
#include "Rendering/Geometry/SubMesh.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace NLS::Render
{
class Mesh;
}

namespace NLS::Render
{
struct MeshRuntimeUploadResultStorage;

struct NLS_RENDER_API MeshRuntimeUploadRequest
{
    struct LODResource
    {
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
        uint32_t materialIndex = 0u;
        BoundingSphere boundingSphere;
        float screenSize = 0.0f;
        std::vector<SubMesh> subMeshes;
    };

    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    uint32_t materialIndex = 0u;
    BoundingSphere boundingSphere;
    std::string debugName;
    std::vector<LODResource> lodResources;
    uint32_t minLOD = 0u;
    std::vector<SubMesh> subMeshes;

    size_t ByteSize() const
    {
        size_t size = vertices.size() * sizeof(Vertex) + indices.size() * sizeof(uint32_t);
        for (const auto& lod : lodResources)
            size += lod.vertices.size() * sizeof(Vertex) + lod.indices.size() * sizeof(uint32_t);
        return size;
    }
};

struct NLS_RENDER_API MeshRuntimeUploadResult
{
    MeshRuntimeUploadResult();
    ~MeshRuntimeUploadResult();
    MeshRuntimeUploadResult(MeshRuntimeUploadResult&&) noexcept;
    MeshRuntimeUploadResult& operator=(MeshRuntimeUploadResult&&) noexcept;
    MeshRuntimeUploadResult(const MeshRuntimeUploadResult&) = delete;
    MeshRuntimeUploadResult& operator=(const MeshRuntimeUploadResult&) = delete;

    bool ready = false;
    bool success = false;
    std::unique_ptr<NLS::Render::Mesh> mesh;
    // Threaded RHI recording transfers the CPU-resolved payload instead of
    // constructing a Mesh there. The owning resource manager materializes the
    // GPU-backed Mesh after consuming this result on its normal thread.
    std::optional<MeshRuntimeUploadRequest> uploadRequest;
    std::string diagnostic;
};
}
