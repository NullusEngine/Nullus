#include "UI/Rendering/UIRenderDevice.h"

#include <atomic>

namespace NLS::UI
{
namespace
{
// Every device starts with a distinct generation, and Reset takes another one. A renderer can therefore compare the
// generation of the page layout it is about to consume with the one it last uploaded without having to know which
// manager produced it.
std::atomic<uint64_t>& GenerationCounter()
{
    static std::atomic<uint64_t> counter { 1u };
    return counter;
}
}

UIRenderDevice::UIRenderDevice()
    : m_generation(GenerationCounter().fetch_add(1u, std::memory_order_relaxed))
{
}

bool UIRenderDevice::Fits(const Page& page, const uint32_t vertexCount, const uint32_t indexCount)
{
    return page.vertices.size() + vertexCount <= MaxVerticesPerPage &&
        page.indices.size() + indexCount <= MaxIndicesPerPage;
}

UIRenderDevice::Page& UIRenderDevice::EnsurePage()
{
    if (m_pages.empty())
        m_pages.emplace_back();
    return m_pages.back();
}

std::optional<UIRenderAllocation> UIRenderDevice::Allocate(const uint32_t vertexCount, const uint32_t indexCount)
{
    if (vertexCount > MaxVerticesPerPage || indexCount > MaxIndicesPerPage)
        return std::nullopt;

    if (m_pages.empty() || !Fits(m_pages.back(), vertexCount, indexCount))
    {
        m_pages.emplace_back();
        m_vertexCursor = 0u;
        m_indexCursor = 0u;
    }

    auto& page = EnsurePage();
    UIRenderAllocation allocation;
    allocation.page = static_cast<uint32_t>(m_pages.size() - 1u);
    allocation.firstVertex = m_vertexCursor;
    allocation.vertexCount = vertexCount;
    allocation.firstIndex = m_indexCursor;
    allocation.indexCount = indexCount;

    m_vertexCursor += vertexCount;
    m_indexCursor += indexCount;
    page.vertices.resize(m_vertexCursor);
    page.indices.resize(m_indexCursor);
    return allocation;
}

void UIRenderDevice::Reset()
{
    m_pages.clear();
    m_vertexCursor = 0u;
    m_indexCursor = 0u;
    m_generation = GenerationCounter().fetch_add(1u, std::memory_order_relaxed);
}
}
