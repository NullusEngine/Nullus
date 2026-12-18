#include "Rendering/RHI/Core/RHIMeshAdapter.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/RHI/Core/RHIDevice.h"

namespace NLS::Render
{
RHIMeshAdapter::RHIMeshAdapter(const Mesh& mesh, uint32_t firstIndex, uint32_t indexCount)
{
    m_vertexCount = mesh.GetVertexCount();
    m_indexCount = indexCount ? indexCount : mesh.GetIndexCount();
    m_indexOffset = static_cast<uint64_t>(firstIndex) * sizeof(uint32_t);
    m_vertexStride = sizeof(Vertex);

    // Get formal RHI buffers from mesh's VertexBuffer/IndexBuffer
    auto vertexView = mesh.GetVertexBufferView();
    if (vertexView.explicitBuffer)
        m_vertexBuffer = vertexView.explicitBuffer;

    auto indexView = mesh.GetIndexBufferView();
    if (indexView.has_value() && indexView->explicitBuffer)
        m_indexBuffer = indexView->explicitBuffer;
}

RHIMeshAdapter::~RHIMeshAdapter() = default;

std::shared_ptr<RHIBuffer> RHIMeshAdapter::GetVertexBuffer() const
{
    return m_vertexBuffer;
}

std::shared_ptr<RHIBuffer> RHIMeshAdapter::GetIndexBuffer() const
{
    return m_indexBuffer;
}
}