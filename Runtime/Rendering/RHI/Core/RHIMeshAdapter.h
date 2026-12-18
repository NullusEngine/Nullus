#pragma once

#include "Rendering/RHI/Core/RHIMesh.h"
#include <memory>

namespace NLS::Render
{
class Mesh;
}

namespace NLS::Render
{
class NLS_RENDER_API RHIMeshAdapter : public RHIMesh
{
public:
    /**
     * @brief Capture buffer handles and an optional index range without another upload.
     * @param mesh Source geometry owning the buffers.
     * @param firstIndex First index in the source buffer.
     * @param indexCount Number of indices, or zero for the entire mesh.
     */
    explicit RHIMeshAdapter(const Mesh& mesh, uint32_t firstIndex = 0, uint32_t indexCount = 0);
    /// @brief Locate the first index in the original buffer.
    /// @return Binding offset in bytes.
    uint64_t GetIndexBufferOffset() const override { return m_indexOffset; }
    ~RHIMeshAdapter() override;

    std::shared_ptr<RHIBuffer> GetVertexBuffer() const override;
    std::shared_ptr<RHIBuffer> GetIndexBuffer() const override;
    uint32_t GetVertexCount() const override { return m_vertexCount; }
    uint32_t GetIndexCount() const override { return m_indexCount; }
    EPrimitiveMode GetPrimitiveMode() const override { return EPrimitiveMode::TRIANGLES; }
    uint32_t GetVertexStride() const override { return m_vertexStride; }
    IndexType GetIndexType() const override { return IndexType::UInt32; }

private:
    std::shared_ptr<RHIBuffer> m_vertexBuffer;
    std::shared_ptr<RHIBuffer> m_indexBuffer;
    uint32_t m_vertexCount = 0;
    uint32_t m_indexCount = 0;
    uint64_t m_indexOffset = 0;
    uint32_t m_vertexStride = 0;
};
}