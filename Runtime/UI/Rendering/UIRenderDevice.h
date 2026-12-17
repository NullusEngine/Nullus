#pragma once

#include "UI/UIDef.h"
#include "UI/Rendering/UIRenderCommandList.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace NLS::UI
{
    // Vertex/index page allocator. One page holds up to 65535 of each; an allocation that does not fit the current
    // page rolls to a new one, which is the behavior a renderer needs to grow without moving earlier commands.
    class NLS_UI_API UIRenderDevice final
    {
    public:
        UIRenderDevice();

        static constexpr uint32_t MaxVerticesPerPage = 65535u;
        static constexpr uint32_t MaxIndicesPerPage = 65535u;

        struct Page
        {
            std::vector<UIDrawVertex> vertices;
            // Relative to the page, so adjacent allocations can be drawn together.
            std::vector<uint32_t> indices;
        };

        [[nodiscard]] std::optional<UIRenderAllocation> Allocate(uint32_t vertexCount, uint32_t indexCount);
        void Reset();
        // The page layout's identity. Appends keep the generation; Reset (compaction or a forced rebuild) changes it.
        // A renderer that reuses a GPU buffer compares this with the generation it last uploaded: a mismatch means the
        // flattened page offsets moved and the whole range has to be uploaded again.
        [[nodiscard]] uint64_t GetGeneration() const { return m_generation; }

        [[nodiscard]] std::size_t GetPageCount() const { return m_pages.size(); }
        [[nodiscard]] const std::vector<Page>& GetPages() const { return m_pages; }
        [[nodiscard]] Page& GetPage(uint32_t index) { return m_pages[index]; }
        [[nodiscard]] const Page& GetPage(uint32_t index) const { return m_pages[index]; }

    private:
        [[nodiscard]] Page& EnsurePage();
        [[nodiscard]] static bool Fits(const Page& page, uint32_t vertexCount, uint32_t indexCount);

        std::vector<Page> m_pages;
        uint32_t m_vertexCursor = 0u;
        uint32_t m_indexCursor = 0u;
        uint64_t m_generation = 0u;
    };
}
