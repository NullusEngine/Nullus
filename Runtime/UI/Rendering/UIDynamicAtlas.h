#pragma once

#include "UI/UIDef.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace NLS::UI
{
    struct UIDynamicAtlasRegion
    {
        uint32_t page = 0u;
        uint32_t x = 0u;
        uint32_t y = 0u;
        uint32_t width = 0u;
        uint32_t height = 0u;
        float uvMin[2] {};
        float uvMax[2] {};

        [[nodiscard]] bool IsValid() const { return width != 0u && height != 0u; }
    };

    // Shelf-packed dynamic atlas. Regions are allocated in insertion order and never move, which is what lets a
    // retained command keep a texture region across frames while the page grows.
    class NLS_UI_API UIDynamicAtlas final
    {
    public:
        explicit UIDynamicAtlas(uint32_t pageSize = 1024u);

        [[nodiscard]] std::optional<UIDynamicAtlasRegion> Add(uint32_t width, uint32_t height, uint32_t padding = 1u);
        void Reset();

        [[nodiscard]] uint32_t GetPageSize() const { return m_pageSize; }
        [[nodiscard]] std::size_t GetPageCount() const { return m_pages.size(); }
        [[nodiscard]] std::size_t GetRegionCount() const { return m_regions.size(); }
        [[nodiscard]] const std::vector<UIDynamicAtlasRegion>& GetRegions() const { return m_regions; }

    private:
        struct Page
        {
            uint32_t shelfY = 0u;
            uint32_t shelfHeight = 0u;
            uint32_t cursorX = 0u;
        };

        std::vector<Page> m_pages;
        std::vector<UIDynamicAtlasRegion> m_regions;
        uint32_t m_pageSize = 1024u;
    };
}
