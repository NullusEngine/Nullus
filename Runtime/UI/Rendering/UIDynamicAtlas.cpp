#include "UI/Rendering/UIDynamicAtlas.h"

namespace NLS::UI
{
UIDynamicAtlas::UIDynamicAtlas(const uint32_t pageSize)
    : m_pageSize(pageSize == 0u ? 1024u : pageSize)
{
}

std::optional<UIDynamicAtlasRegion> UIDynamicAtlas::Add(const uint32_t width, const uint32_t height, const uint32_t padding)
{
    if (width == 0u || height == 0u)
        return std::nullopt;
    const uint32_t paddedWidth = width + padding;
    const uint32_t paddedHeight = height + padding;
    if (paddedWidth > m_pageSize || paddedHeight > m_pageSize)
        return std::nullopt;

    if (m_pages.empty())
        m_pages.emplace_back();

    const std::size_t pageIndex = m_pages.size() - 1u;
    if (m_pages[pageIndex].cursorX + paddedWidth > m_pageSize)
    {
        const uint32_t nextShelfY = m_pages[pageIndex].shelfY + m_pages[pageIndex].shelfHeight;
        if (nextShelfY + paddedHeight <= m_pageSize)
        {
            m_pages[pageIndex].shelfY = nextShelfY;
            m_pages[pageIndex].shelfHeight = paddedHeight;
            m_pages[pageIndex].cursorX = 0u;
        }
        else
        {
            m_pages.emplace_back();
        }
    }
    else if (m_pages[pageIndex].shelfY + paddedHeight > m_pageSize)
    {
        m_pages.emplace_back();
    }

    const std::size_t finalIndex = m_pages.size() - 1u;
    if (m_pages[finalIndex].shelfHeight == 0u)
        m_pages[finalIndex].shelfHeight = paddedHeight;
    if (m_pages[finalIndex].cursorX + paddedWidth > m_pageSize ||
        m_pages[finalIndex].shelfY + paddedHeight > m_pageSize)
        return std::nullopt;

    UIDynamicAtlasRegion region;
    region.page = static_cast<uint32_t>(finalIndex);
    region.x = m_pages[finalIndex].cursorX;
    region.y = m_pages[finalIndex].shelfY;
    region.width = width;
    region.height = height;
    region.uvMin[0] = static_cast<float>(region.x) / static_cast<float>(m_pageSize);
    region.uvMin[1] = static_cast<float>(region.y) / static_cast<float>(m_pageSize);
    region.uvMax[0] = static_cast<float>(region.x + width) / static_cast<float>(m_pageSize);
    region.uvMax[1] = static_cast<float>(region.y + height) / static_cast<float>(m_pageSize);
    m_pages[finalIndex].cursorX += paddedWidth;
    m_regions.push_back(region);
    return region;
}

void UIDynamicAtlas::Reset()
{
    m_pages.clear();
    m_regions.clear();
}
}
