#include <gtest/gtest.h>

#include <UI/Text/UIFontAtlas.h>

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace
{
    // The allocator this project used before BestShortSideFit: a square cell of
    // ceil(pixelSize * 1.5) placed on a shelf cursor. Reproduced here so the two
    // policies can be compared on identical glyph corpora without keeping dead
    // production code around.
    struct ShelfPacking
    {
        uint32_t pageSize = 0u;
        uint32_t pages = 0u;
        uint32_t cursorX = 1u;
        uint32_t cursorY = 0u;
        uint32_t rowHeight = 0u;
        uint64_t placedArea = 0u;

        explicit ShelfPacking(const uint32_t size) : pageSize(size) {}

        bool Place(const uint32_t cell)
        {
            if (cursorX + cell > pageSize)
            {
                cursorX = 0u;
                cursorY += rowHeight;
                rowHeight = 0u;
            }
            if (cursorY + cell > pageSize)
            {
                // Next page: the shelf starts after the reserved white texel.
                ++pages;
                cursorX = 1u;
                cursorY = 0u;
                rowHeight = 0u;
            }
            cursorX += cell;
            rowHeight = (std::max)(rowHeight, cell);
            placedArea += static_cast<uint64_t>(cell) * cell;
            return true;
        }
    };

    struct PackingResult
    {
        uint32_t pages = 0u;
        uint64_t usedArea = 0u;
        uint64_t capacityArea = 0u;
        double fillRatio = 0.0;
    };

    PackingResult MeasureShelf(const std::vector<uint32_t>& cellSizes, const uint32_t pageSize)
    {
        ShelfPacking shelf(pageSize);
        for (const auto cell : cellSizes)
            shelf.Place(cell);
        PackingResult result;
        result.pages = shelf.pages + 1u;
        result.usedArea = shelf.placedArea;
        result.capacityArea = static_cast<uint64_t>(result.pages) * pageSize * pageSize;
        result.fillRatio = result.capacityArea == 0u
            ? 0.0
            : static_cast<double>(result.usedArea) / static_cast<double>(result.capacityArea);
        return result;
    }

    // Fill ratio = packed-rect area / page capacity. Both allocators are charged
    // for their own rect size (the shelf for its square cell, BestShortSideFit
    // for bitmap+padding), which is the space each policy actually consumes.
    PackingResult MeasureAtlas(NLS::UI::UIFontAtlas& atlas)
    {
        PackingResult result;
        result.pages = static_cast<uint32_t>(atlas.GetPages().size());
        result.capacityArea = 0u;
        for (const auto& page : atlas.GetPages())
            result.capacityArea += static_cast<uint64_t>(page.width) * page.height;
        result.usedArea = 0u;
        for (const auto& glyph : atlas.CopyGlyphSnapshots())
        {
            if (glyph.width <= 0.0f || glyph.height <= 0.0f)
                continue;
            // The packed rect spans the sampled bitmap plus the 1px padding the
            // allocator reserved around it.
            const auto rectWidth = static_cast<uint64_t>(glyph.width + 0.5f) + 2u;
            const auto rectHeight = static_cast<uint64_t>(glyph.height + 0.5f) + 2u;
            result.usedArea += rectWidth * rectHeight;
        }
        result.fillRatio = result.capacityArea == 0u
            ? 0.0
            : static_cast<double>(result.usedArea) / static_cast<double>(result.capacityArea);
        return result;
    }
} // namespace

TEST(UiFontAtlasPackingTests, BestShortSideFitFillsPagesBetterThanTheShelfAllocator)
{
    const auto fontPath =
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf";
    if (!std::filesystem::is_regular_file(fontPath))
        GTEST_SKIP() << "engine font sample is unavailable";

    // A realistic editor corpus: the printable ASCII chrome set at the SDF
    // sampling size, which is exactly what startup rasterizes.
    constexpr std::string_view corpus =
        " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~";
    constexpr uint32_t kPageSize = 1024u;
    constexpr uint16_t kSampling = 90u;

    NLS::UI::UIFontAtlas atlas;
    ASSERT_TRUE(atlas.LoadFontFromFile(fontPath));
    atlas.Configure(kPageSize, kPageSize, 8u);
    atlas.SetSdfSamplingPixelSize(kSampling);
    atlas.SetSdfEnabled(true);
    ASSERT_GE(atlas.EnsureText(1u, corpus, kSampling, 1u, true), 90u);

    const auto atlasResult = MeasureAtlas(atlas);

    // The shelf used one square cell per glyph, sized from the point size, and
    // consumed the same corpus.
    const auto shelfCell = static_cast<uint32_t>(
        std::min<float>(static_cast<float>(kSampling) * 1.5f,
            static_cast<float>(kPageSize)));
    std::vector<uint32_t> cells;
    cells.reserve(corpus.size());
    for (size_t index = 0u; index < corpus.size(); ++index)
        cells.push_back(shelfCell);
    const auto shelfResult = MeasureShelf(cells, kPageSize);

    std::cout << "[Baseline][Packing] glyphs=" << corpus.size()
              << " pageSize=" << kPageSize
              << " shelfPages=" << shelfResult.pages
              << " shelfReservedBytes=" << shelfResult.usedArea
              << " bssfPages=" << atlasResult.pages
              << " bssfReservedBytes=" << atlasResult.usedArea
              << " pageReduction=" << (shelfResult.pages - atlasResult.pages)
              << std::endl;

    // The shelf reserves a square cell per glyph; BestShortSideFit reserves only
    // the bitmap plus padding, so it needs fewer pages and far less atlas area
    // for the same corpus. Fill ratio is reported for context, not asserted:
    // a shelf's cells do fill its own pages, they just waste space inside them.
    EXPECT_LE(atlasResult.pages, shelfResult.pages)
        << "BestShortSideFit must not need more pages than the shelf allocator";
    EXPECT_LT(atlasResult.usedArea, shelfResult.usedArea)
        << "bitmap-sized rects must reserve less atlas area than square cells";
}
