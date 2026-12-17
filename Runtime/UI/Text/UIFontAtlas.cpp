#include "UI/Text/UIFontAtlas.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include "Core/Filesystem/FileSystemQuery.h"

#define STB_TRUETYPE_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb/stb_truetype.h>

namespace NLS::UI
{
namespace
{
    std::vector<uint8_t> BuildDistanceField(const std::vector<uint8_t>& bitmap, uint32_t width,
        uint32_t height, int spread);
}

    struct UIFontAtlas::FontRasterizerState
    {
        stbtt_fontinfo info {};
        bool ready = false;
    };

    struct UIFontAtlas::FontFace
    {
        // stbtt_fontinfo keeps pointers into bytes, so the buffer must never be
        // copied or reallocated after initialization.
        std::vector<uint8_t> bytes;
        std::unique_ptr<FontRasterizerState> rasterizer;
        uint64_t lastUsedFrame = 0u;
    };

    namespace
    {
        bool LooksLikeTrueType(const uint8_t* data, const size_t byteCount)
        {
            if (data == nullptr || byteCount < 12u)
                return false;
            const uint32_t tag =
                (static_cast<uint32_t>(data[0]) << 24u) |
                (static_cast<uint32_t>(data[1]) << 16u) |
                (static_cast<uint32_t>(data[2]) << 8u) |
                static_cast<uint32_t>(data[3]);
            // TrueType, OpenType/CFF, 'true' and 'typ1'. stb_truetype can read
            // the first four formats; collections ('ttcf') need an explicit
            // face offset and are rejected rather than parsed as face zero.
            return tag == 0x00010000u || tag == 0x4f54544fu ||
                tag == 0x74727565u || tag == 0x74797031u;
        }

        // Writes a white RGBA glyph cell. Coverage arrives in `alpha`; `tofu`
        // paints the whole cell so an unbacked font is unmistakably visible.
        void BlitGlyphCell(
            UIFontAtlasPage& page,
            const uint32_t cellX,
            const uint32_t cellY,
            const uint32_t cellWidth,
            const uint32_t cellHeight,
            const uint8_t* alpha,
            const uint32_t alphaWidth,
            const uint32_t alphaHeight,
            const bool tofu)
        {
            const size_t expected = static_cast<size_t>(page.width) * page.height * 4u;
            if (page.pixels.size() != expected)
                return;

            page.dirty = true;
            ++page.generation;
            if (page.dirtyWidth == 0u || page.dirtyHeight == 0u)
            {
                page.dirtyX = cellX;
                page.dirtyY = cellY;
                page.dirtyWidth = cellWidth;
                page.dirtyHeight = cellHeight;
            }
            else
            {
                const uint32_t right = (std::max)(page.dirtyX + page.dirtyWidth, cellX + cellWidth);
                const uint32_t bottom = (std::max)(page.dirtyY + page.dirtyHeight, cellY + cellHeight);
                page.dirtyX = (std::min)(page.dirtyX, cellX);
                page.dirtyY = (std::min)(page.dirtyY, cellY);
                page.dirtyWidth = right - page.dirtyX;
                page.dirtyHeight = bottom - page.dirtyY;
            }

            for (uint32_t y = 0u; y < cellHeight; ++y)
            {
                const uint32_t pageY = cellY + y;
                if (pageY >= page.height)
                    break;
                for (uint32_t x = 0u; x < cellWidth; ++x)
                {
                    const uint32_t pageX = cellX + x;
                    if (pageX >= page.width)
                        break;

                    uint8_t coverage = 0u;
                    if (tofu)
                    {
                        const bool border = x == 0u || y == 0u ||
                            x + 1u == cellWidth || y + 1u == cellHeight;
                        coverage = border ? 255u : 40u;
                    }
                    else if (alpha != nullptr && x < alphaWidth && y < alphaHeight)
                    {
                        coverage = alpha[static_cast<size_t>(y) * alphaWidth + x];
                    }
                    if (coverage == 0u)
                        continue;

                    const size_t offset = (static_cast<size_t>(pageY) * page.width + pageX) * 4u;
                    page.pixels[offset + 0u] = 255u;
                    page.pixels[offset + 1u] = 255u;
                    page.pixels[offset + 2u] = 255u;
                    page.pixels[offset + 3u] = coverage;
                }
            }
        }
    }

    UIFontAtlas::UIFontAtlas() = default;
    UIFontAtlas::~UIFontAtlas() = default;

    namespace
    {
        std::mutex& FaceProviderMutex()
        {
            static std::mutex mutex;
            return mutex;
        }

        UIFontFaceProvider& FaceProviderStorage()
        {
            static UIFontFaceProvider provider;
            return provider;
        }

        UIFontFaceProvider CopyFaceProvider()
        {
            std::lock_guard lock(FaceProviderMutex());
            return FaceProviderStorage();
        }
    }

    void SetUIFontFaceProvider(UIFontFaceProvider provider)
    {
        std::lock_guard lock(FaceProviderMutex());
        FaceProviderStorage() = std::move(provider);
    }

    void ClearUIFontFaceProvider()
    {
        std::lock_guard lock(FaceProviderMutex());
        FaceProviderStorage() = nullptr;
    }

    bool UIFontAtlas::SetFontData(const uint8_t* data, const size_t byteCount)
    {
        return SetFaceData(DefaultFaceId, data, byteCount);
    }

    bool UIFontAtlas::SetFaceData(
        uint64_t fontAssetId,
        const uint8_t* data,
        const size_t byteCount)
    {
        if (fontAssetId == 0u)
            fontAssetId = DefaultFaceId;
        if (!LooksLikeTrueType(data, byteCount))
            return false;

        auto face = std::make_unique<FontFace>();
        face->bytes.assign(data, data + byteCount);

        auto rasterizer = std::make_unique<FontRasterizerState>();
        if (stbtt_InitFont(&rasterizer->info, face->bytes.data(), 0) == 0)
            return false;
        rasterizer->ready = true;
        face->rasterizer = std::move(rasterizer);

        std::lock_guard lock(m_mutex);
        m_faces[fontAssetId] = std::move(face);
        m_failedFaces.erase(fontAssetId);
        if (fontAssetId == DefaultFaceId)
        {
            // The default face backs text runs that did not request a project
            // font; replacing it invalidates every cached page (all pages were
            // rasterized against the previous default). Project faces stay
            // loaded and are re-rasterized on demand.
            m_pages.clear();
            m_glyphs.clear();
        }
        else
        {
            RemoveFaceGlyphsLocked(fontAssetId);
        }
        EvictFacesLocked(fontAssetId);
        BumpGenerationLocked();
        return true;
    }

    bool UIFontAtlas::SetFallbackFontData(const uint8_t* data, const size_t byteCount)
    {
        std::lock_guard lock(m_mutex);
        m_fallbackFaces.clear();
        return AddFallbackFontDataLocked(data, byteCount);
    }

    bool UIFontAtlas::AddFallbackFontData(const uint8_t* data, const size_t byteCount)
    {
        std::lock_guard lock(m_mutex);
        return AddFallbackFontDataLocked(data, byteCount);
    }

    bool UIFontAtlas::AddFallbackFontDataLocked(const uint8_t* data, const size_t byteCount)
    {
        if (!LooksLikeTrueType(data, byteCount))
            return false;
        auto face = std::make_unique<FontFace>();
        face->bytes.assign(data, data + byteCount);
        auto rasterizer = std::make_unique<FontRasterizerState>();
        if (stbtt_InitFont(&rasterizer->info, face->bytes.data(), 0) == 0)
            return false;
        rasterizer->ready = true;
        face->rasterizer = std::move(rasterizer);
        m_fallbackFaces.push_back(std::move(face));
        BumpGenerationLocked();
        return true;
    }

    bool UIFontAtlas::LoadFallbackFontFromFile(const std::filesystem::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            return false;
        const std::vector<uint8_t> bytes {
            std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>() };
        return SetFallbackFontData(bytes.data(), bytes.size());
    }

    bool UIFontAtlas::AddFallbackFontFromFile(const std::filesystem::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            return false;
        const std::vector<uint8_t> bytes {
            std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>() };
        return AddFallbackFontData(bytes.data(), bytes.size());
    }

    UIFontAtlas::FontFace* UIFontAtlas::FindFallbackFaceLocked(
        const uint32_t codepoint,
        int& glyphIndex) const
    {
        // Dedup by face bytes: a host may install the same OS face twice (for
        // example once as a generic fallback and once per script).
        std::unordered_set<const uint8_t*> visited;
        for (const auto& fallback : m_fallbackFaces)
        {
            if (fallback == nullptr || fallback->rasterizer == nullptr ||
                !fallback->rasterizer->ready)
                continue;
            if (!visited.insert(fallback->bytes.data()).second)
                continue;
            const int index = stbtt_FindGlyphIndex(
                &fallback->rasterizer->info, static_cast<int>(codepoint));
            if (index != 0)
            {
                glyphIndex = index;
                return fallback.get();
            }
        }
        glyphIndex = 0;
        return nullptr;
    }

    bool UIFontAtlas::EnsureFace(const uint64_t fontAssetId)
    {
        const auto faceId = fontAssetId == 0u ? DefaultFaceId : fontAssetId;
        {
            std::lock_guard lock(m_mutex);
            if (FindFaceReadyLocked(faceId))
                return true;
            if (m_failedFaces.find(faceId) != m_failedFaces.end())
                return false;
        }

        const auto provider = CopyFaceProvider();
        if (!provider)
            return false;

        std::vector<uint8_t> bytes;
        if (!provider(faceId, bytes) || bytes.empty())
        {
            std::lock_guard lock(m_mutex);
            m_failedFaces.insert(faceId);
            return false;
        }
        return SetFaceData(faceId, bytes.data(), bytes.size());
    }

    bool UIFontAtlas::HasFace(const uint64_t fontAssetId) const
    {
        const auto faceId = fontAssetId == 0u ? DefaultFaceId : fontAssetId;
        std::lock_guard lock(m_mutex);
        return FindFaceReadyLocked(faceId);
    }

    uint32_t UIFontAtlas::GetFaceCount() const
    {
        std::lock_guard lock(m_mutex);
        return static_cast<uint32_t>(m_faces.size());
    }

    void UIFontAtlas::SetMaxFaces(const uint32_t maxFaces)
    {
        std::lock_guard lock(m_mutex);
        // The default face is always resident, so a useful cap is at least two.
        m_maxFontFaces = std::max(2u, maxFaces);
        EvictFacesLocked(DefaultFaceId);
    }

    void UIFontAtlas::ClearFaceFailures()
    {
        std::lock_guard lock(m_mutex);
        m_failedFaces.clear();
    }

    UIFontAtlas::FontFace* UIFontAtlas::FindFaceLocked(const uint64_t fontAssetId)
    {
        const auto iterator = m_faces.find(fontAssetId);
        return iterator == m_faces.end() ? nullptr : iterator->second.get();
    }

    const UIFontAtlas::FontFace* UIFontAtlas::FindFaceLocked(const uint64_t fontAssetId) const
    {
        const auto iterator = m_faces.find(fontAssetId);
        return iterator == m_faces.end() ? nullptr : iterator->second.get();
    }

    bool UIFontAtlas::FindFaceReadyLocked(const uint64_t fontAssetId) const
    {
        const auto* face = FindFaceLocked(fontAssetId);
        return face != nullptr && face->rasterizer != nullptr && face->rasterizer->ready;
    }

    void UIFontAtlas::RemoveFaceGlyphsLocked(const uint64_t fontAssetId)
    {
        for (auto iterator = m_glyphs.begin(); iterator != m_glyphs.end();)
        {
            if (iterator->first.fontAssetId == fontAssetId)
                iterator = m_glyphs.erase(iterator);
            else
                ++iterator;
        }
    }

    void UIFontAtlas::EvictFacesLocked(const uint64_t keepFaceId)
    {
        while (m_faces.size() > m_maxFontFaces)
        {
            auto victim = m_faces.end();
            for (auto iterator = m_faces.begin(); iterator != m_faces.end(); ++iterator)
            {
                if (iterator->first == DefaultFaceId || iterator->first == keepFaceId)
                    continue;
                if (victim == m_faces.end() ||
                    iterator->second->lastUsedFrame < victim->second->lastUsedFrame)
                {
                    victim = iterator;
                }
            }
            if (victim == m_faces.end())
                break;
            const auto faceId = victim->first;
            RemoveFaceGlyphsLocked(faceId);
            m_faces.erase(victim);
            BumpGenerationLocked();
        }
    }

    bool UIFontAtlas::LoadFontFromFile(const std::filesystem::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            return false;
        const std::vector<uint8_t> bytes {
            std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>() };
        return SetFontData(bytes.data(), bytes.size());
    }

    bool UIFontAtlas::HasFontData() const
    {
        return HasFace(DefaultFaceId);
    }

    namespace
    {
        std::mutex& SharedAtlasMutex()
        {
            static std::mutex mutex;
            return mutex;
        }

        std::filesystem::path& SharedAtlasFontPathStorage()
        {
            static std::filesystem::path path;
            return path;
        }

        // The configured path already applied to the shared atlas. It stops every
        // GetSharedUIFontAtlas call from re-reading the file, while still letting a host
        // switch the atlas from a TTF to a baked payload (or back) by changing the path.
        std::filesystem::path& AppliedSharedAtlasFontPathStorage()
        {
            static std::filesystem::path path;
            return path;
        }

        UIFallbackFontFinder& SharedFallbackFinderStorage()
        {
            static UIFallbackFontFinder finder;
            return finder;
        }

        void EnsureSharedAtlasFontLoaded(UIFontAtlas& atlas)
        {
            // A configured path is the host's explicit choice. It is applied once per distinct
            // path: the file may be a baked payload that only replaces the pages, so a previously
            // loaded default face must not short-circuit it, and re-reading it on every call
            // would cost a file read per frame.
            const std::filesystem::path configured = SharedAtlasFontPathStorage();
            if (!configured.empty())
            {
                if (configured == AppliedSharedAtlasFontPathStorage() && atlas.HasFontData())
                    return;
                if (!NLS::Core::FilesystemQuery::IsRegularFile(configured).value)
                    return;

                std::ifstream input(configured, std::ios::binary);
                if (!input)
                    return;
                const std::vector<uint8_t> bytes {
                    std::istreambuf_iterator<char>(input),
                    std::istreambuf_iterator<char>() };
                if (bytes.empty())
                    return;
                // A baked payload carries its own pages and glyphs; a TTF carries a face.
                // The magic decides which, so both content generations load the same way.
                if (IsBakedUIFontAtlasPayload(bytes.data(), bytes.size()))
                {
                    if (!LoadBakedUIFontAtlas(atlas, bytes.data(), bytes.size()))
                        return;
                    AppliedSharedAtlasFontPathStorage() = configured;
                    return;
                }
                if (atlas.SetFontData(bytes.data(), bytes.size()))
                    AppliedSharedAtlasFontPathStorage() = configured;
                return;
            }

            if (atlas.HasFontData())
                return;

            // Callers may point at an explicit font; otherwise fall back to the
            // engine font relative to the install root and the current directory.
            const std::filesystem::path relative = "Assets/Engine/Fonts/Ruda-Bold.ttf";
            std::filesystem::path candidates[2];
            candidates[0] = relative;
            auto root = std::filesystem::current_path();
            for (int depth = 0; depth < 6 && !root.empty(); ++depth)
            {
                const auto candidate = root / relative;
                if (NLS::Core::FilesystemQuery::IsRegularFile(candidate).value)
                {
                    candidates[1] = candidate;
                    break;
                }
                root = root.parent_path();
            }

            for (const auto& candidate : candidates)
            {
                if (candidate.empty() || !NLS::Core::FilesystemQuery::IsRegularFile(candidate).value)
                    continue;
                if (atlas.LoadFontFromFile(candidate))
                    return;

                // A cooked project may ship the baked atlas instead of the TTF;
                // the magic decides so both content generations keep loading.
                std::ifstream input(candidate, std::ios::binary);
                if (!input)
                    continue;
                const std::vector<uint8_t> bytes {
                    std::istreambuf_iterator<char>(input),
                    std::istreambuf_iterator<char>() };
                if (IsBakedUIFontAtlasPayload(bytes.data(), bytes.size()) &&
                    LoadBakedUIFontAtlas(atlas, bytes.data(), bytes.size()))
                    return;
            }
        }
    }

    UIFontAtlas& GetSharedUIFontAtlas()
    {
        static UIFontAtlas atlas;
        std::lock_guard lock(SharedAtlasMutex());
        EnsureSharedAtlasFontLoaded(atlas);
        return atlas;
    }

    void SetSharedUIFontAtlasFontPath(std::filesystem::path fontPath)
    {
        std::lock_guard lock(SharedAtlasMutex());
        SharedAtlasFontPathStorage() = std::move(fontPath);
        // A new path has to be applied even when the atlas already holds a face: the caller
        // is switching what the shared atlas should be reading from.
        AppliedSharedAtlasFontPathStorage().clear();
    }

    void SetUIFallbackFontFinder(UIFallbackFontFinder finder)
    {
        std::lock_guard lock(SharedAtlasMutex());
        SharedFallbackFinderStorage() = std::move(finder);
    }

    uint32_t PrewarmSharedUIFontAtlas(const std::string_view utf8, const uint16_t pixelSize)
    {
        auto& atlas = GetSharedUIFontAtlas();
        const uint64_t frameId = atlas.GetContentGeneration();
        // Face 1 is the process default, the same id EnsureText callers use.
        return atlas.EnsureText(1u, utf8, pixelSize, frameId, true);
    }

    bool EnsureSharedUIFallbackFont()
    {
        UIFallbackFontFinder finder;
        {
            std::lock_guard lock(SharedAtlasMutex());
            finder = SharedFallbackFinderStorage();
        }
        // GetSharedUIFontAtlas takes the shared lock itself, so the finder is
        // copied above and the atlas is reached outside this critical section.
        auto& atlas = GetSharedUIFontAtlas();
        if (atlas.HasFallbackFont())
            return true;
        if (!finder)
            return false;

        bool added = false;
        for (const auto& path : finder())
        {
            if (path.empty())
                continue;
            // Add, not replace: each face keeps its position in the chain so a
            // later CJK face is not shadowed by an earlier Latin-only one.
            added = atlas.AddFallbackFontFromFile(path) || added;
        }
        return added;
    }

    size_t UIFontAtlas::GlyphKeyHash::operator()(const UIFontGlyphKey key) const noexcept
    {
        size_t hash = static_cast<size_t>(key.fontAssetId ^ (key.fontAssetId >> 32u));
        hash ^= static_cast<size_t>(key.codepoint) * static_cast<size_t>(0x9e3779b9u);
        hash ^= static_cast<size_t>(key.pixelSize) * static_cast<size_t>(0x85ebca6bu);
        return hash;
    }

    void UIFontAtlas::Configure(
        const uint32_t pageWidth,
        const uint32_t pageHeight,
        const uint32_t maxPages)
    {
        std::lock_guard lock(m_mutex);
        m_pageWidth = std::max(64u, pageWidth);
        m_pageHeight = std::max(64u, pageHeight);
        m_maxPages = std::max(1u, maxPages);
        Clear();
    }

    UIFontGlyphKey UIFontAtlas::NormalizeKeyLocked(const UIFontGlyphKey key) const
    {
        if (!m_sdfEnabled)
            return key;
        UIFontGlyphKey normalized = key;
        normalized.pixelSize = static_cast<uint16_t>((std::min)(m_sdfSamplingPixelSize, 0xffffu));
        return normalized;
    }

    bool UIFontAtlas::EnsureGlyph(
        const UIFontGlyphKey requestedKey,
        const uint64_t frameId,
        UIFontGlyph& output,
        const bool fontAvailable)
    {
        if (requestedKey.fontAssetId == 0u || requestedKey.codepoint == 0u ||
            requestedKey.pixelSize == 0u)
            return false;

        std::unique_lock lock(m_mutex);
        const UIFontGlyphKey key = NormalizeKeyLocked(requestedKey);
        if (const auto existing = m_glyphs.find(key); existing != m_glyphs.end())
        {
            existing->second.lastUsedFrame = frameId;
            output = existing->second;
            return true;
        }

        auto findFace = [&](const uint64_t fontAssetId) -> FontFace*
        {
            return FindFaceLocked(fontAssetId == 0u ? DefaultFaceId : fontAssetId);
        };

        FontFace* requestedFace = fontAvailable ? findFace(key.fontAssetId) : nullptr;
        if (requestedFace == nullptr && fontAvailable && key.fontAssetId != DefaultFaceId)
        {
            // Provider I/O may touch the file system/asset database, so it must
            // not run while holding the atlas lock.
            lock.unlock();
            EnsureFace(key.fontAssetId);
            lock.lock();

            // Another thread may have generated the same glyph while the lock
            // was released; honor its work instead of rasterizing twice.
            if (const auto existing = m_glyphs.find(key); existing != m_glyphs.end())
            {
                existing->second.lastUsedFrame = frameId;
                output = existing->second;
                return true;
            }
            requestedFace = findFace(key.fontAssetId);
        }

        FontFace* face = nullptr;
        bool usingFallbackFace = false;
        if (fontAvailable)
        {
            if (requestedFace != nullptr && requestedFace->rasterizer != nullptr &&
                requestedFace->rasterizer->ready)
            {
                face = requestedFace;
            }
            else if (key.fontAssetId != DefaultFaceId)
            {
                // A missing project face keeps text legible with the default
                // face and reports the fallback instead of painting tofu for an
                // otherwise supported codepoint.
                auto* defaultFace = findFace(DefaultFaceId);
                if (defaultFace != nullptr && defaultFace->rasterizer != nullptr &&
                    defaultFace->rasterizer->ready)
                {
                    face = defaultFace;
                    usingFallbackFace = true;
                }
            }
        }
        if (face != nullptr)
            face->lastUsedFrame = frameId;

        int glyphIndex = face != nullptr
            ? stbtt_FindGlyphIndex(&face->rasterizer->info, static_cast<int>(key.codepoint))
            : 0;
        if (glyphIndex == 0)
        {
            int fallbackIndex = 0;
            if (auto* fallbackFace = FindFallbackFaceLocked(key.codepoint, fallbackIndex))
            {
                face = fallbackFace;
                glyphIndex = fallbackIndex;
                usingFallbackFace = true;
            }
        }

        // The encoded distance band must fit inside the glyph's padding, so the
        // spread scales with the sampling size instead of a fixed 2px. Padding is
        // also derived from the same value: a 90pt SDF needs a wider band than a
        // 16px bitmap glyph to keep edges stable when scaled down.
        const uint32_t sdfSamplingSize = (std::max)(1u, m_sdfSamplingPixelSize);
        const uint32_t kGlyphPadding = m_sdfEnabled
            ? (std::max)(1u, (sdfSamplingSize + 31u) / 32u)
            : 1u;
        const int sdfSpread = static_cast<int>(kGlyphPadding);
        const bool hasGlyph = glyphIndex != 0 && face != nullptr && face->rasterizer != nullptr;
        float scale = 0.0f;
        int advance = 0;
        int bearingX0 = 0;
        int bearingY0 = 0;
        uint32_t bitmapWidth = 0u;
        uint32_t bitmapHeight = 0u;
        if (hasGlyph)
        {
            stbtt_fontinfo& info = face->rasterizer->info;
            scale = stbtt_ScaleForPixelHeight(&info, static_cast<float>(key.pixelSize));
            int leftSideBearing = 0;
            stbtt_GetGlyphHMetrics(&info, glyphIndex, &advance, &leftSideBearing);
            int x0 = 0;
            int y0 = 0;
            int x1 = 0;
            int y1 = 0;
            stbtt_GetGlyphBitmapBox(&info, glyphIndex, scale, scale, &x0, &y0, &x1, &y1);
            bitmapWidth = static_cast<uint32_t>((std::max)(0, x1 - x0));
            bitmapHeight = static_cast<uint32_t>((std::max)(0, y1 - y0));
            bearingX0 = x0;
            bearingY0 = y0;
        }

        // Pack bitmap-sized rects instead of square cells: a cell sized from the
        // point size wasted most of the page on narrow glyphs and forced earlier
        // page growth (each growth re-uploads the whole stacked atlas).
        // The usable width excludes the reserved white texel at x=0, so a tofu
        // cell may never claim the full page width.
        const uint32_t tofuCell = std::clamp<uint32_t>(
            static_cast<uint32_t>(std::ceil(static_cast<float>(key.pixelSize) * 1.5f)),
            8u,
            std::min(m_pageWidth > 1u ? m_pageWidth - 1u : m_pageWidth, m_pageHeight));
        uint32_t rectWidth = 1u;
        uint32_t rectHeight = 1u;
        if (!hasGlyph)
        {
            rectWidth = tofuCell;
            rectHeight = tofuCell;
        }
        else if (bitmapWidth != 0u && bitmapHeight != 0u)
        {
            rectWidth = bitmapWidth + 2u * kGlyphPadding;
            rectHeight = bitmapHeight + 2u * kGlyphPadding;
        }

        if (!AllocateGlyphPage(rectWidth, rectHeight, frameId, output))
            return false;

        output.key = key;
        output.lastUsedFrame = frameId;

        UIFontAtlasPage* page = nullptr;
        for (auto& candidate : m_pages)
        {
            if (candidate.index == output.pageIndex)
            {
                page = &candidate;
                break;
            }
        }

        if (hasGlyph && page != nullptr)
        {
            const auto rectX = static_cast<uint32_t>(
                std::lround(output.uv[0] * static_cast<float>(page->width)));
            const auto rectY = static_cast<uint32_t>(
                std::lround(output.uv[1] * static_cast<float>(page->height)));
            if (bitmapWidth != 0u && bitmapHeight != 0u)
            {
                std::vector<uint8_t> bitmap(static_cast<size_t>(bitmapWidth) * bitmapHeight, 0u);
                stbtt_MakeGlyphBitmap(
                    &face->rasterizer->info,
                    bitmap.data(),
                    static_cast<int>(bitmapWidth),
                    static_cast<int>(bitmapHeight),
                    static_cast<int>(bitmapWidth),
                    scale,
                    scale,
                    glyphIndex);
                if (m_sdfEnabled)
                    bitmap = BuildDistanceField(bitmap, bitmapWidth, bitmapHeight, sdfSpread);

                const uint32_t cellX = rectX + kGlyphPadding;
                const uint32_t cellY = rectY + kGlyphPadding;
                BlitGlyphCell(*page, cellX, cellY, bitmapWidth, bitmapHeight,
                    bitmap.data(), bitmapWidth, bitmapHeight, false);

                // The quad samples the bitmap, not the padding around it.
                output.uv[0] = static_cast<float>(cellX) / static_cast<float>(page->width);
                output.uv[1] = static_cast<float>(cellY) / static_cast<float>(page->height);
                output.uv[2] = static_cast<float>(cellX + bitmapWidth) /
                    static_cast<float>(page->width);
                output.uv[3] = static_cast<float>(cellY + bitmapHeight) /
                    static_cast<float>(page->height);
            }
            output.advance = static_cast<float>(advance) * scale;
            output.bearingX = static_cast<float>(bearingX0);
            output.bearingY = static_cast<float>(-bearingY0);
            output.width = static_cast<float>(bitmapWidth);
            output.height = static_cast<float>(bitmapHeight);
            output.fallback = false;
            output.sdf = m_sdfEnabled;
            ++m_diagnostics.generatedGlyphs;
            if (usingFallbackFace)
                ++m_diagnostics.fallbackFaceGlyphs;
        }
        else
        {
            // A missing glyph paints its whole cell, so the quad covers that cell
            // instead of an arbitrary fraction of it.
            output.advance = static_cast<float>(key.pixelSize) * 0.75f;
            output.bearingY = static_cast<float>(key.pixelSize);
            output.width = static_cast<float>(tofuCell);
            output.height = static_cast<float>(tofuCell);
            output.fallback = true;
            output.sdf = m_sdfEnabled;
            if (page != nullptr)
            {
                const auto cellX = static_cast<uint32_t>(
                    std::lround(output.uv[0] * static_cast<float>(page->width)));
                const auto cellY = static_cast<uint32_t>(
                    std::lround(output.uv[1] * static_cast<float>(page->height)));
                BlitGlyphCell(*page, cellX, cellY, tofuCell, tofuCell, nullptr, 0u, 0u, true);
            }
            ++m_diagnostics.fallbackGlyphs;
            ++m_diagnostics.missingFontRequests;
        }
        m_glyphs.emplace(key, output);
        BumpGenerationLocked();
        return true;
    }

    bool UIFontAtlas::MeasureGlyph(
        const UIFontGlyphKey requestedKey,
        const bool fontAvailable,
        UIFontGlyph& output)
    {
        if (requestedKey.fontAssetId == 0u || requestedKey.codepoint == 0u ||
            requestedKey.pixelSize == 0u)
            return false;

        std::unique_lock lock(m_mutex);
        const UIFontGlyphKey key = NormalizeKeyLocked(requestedKey);
        if (const auto existing = m_glyphs.find(key); existing != m_glyphs.end())
        {
            output = existing->second;
            return true;
        }

        auto findFace = [&](const uint64_t fontAssetId) -> FontFace*
        {
            return FindFaceLocked(fontAssetId == 0u ? DefaultFaceId : fontAssetId);
        };
        const auto faceReady = [](const FontFace* face)
        {
            return face != nullptr && face->rasterizer != nullptr && face->rasterizer->ready;
        };

        FontFace* face = fontAvailable ? findFace(key.fontAssetId) : nullptr;
        if (!faceReady(face) && fontAvailable && key.fontAssetId != DefaultFaceId)
        {
            // Provider I/O must not run under the atlas lock (see EnsureGlyph).
            lock.unlock();
            EnsureFace(key.fontAssetId);
            lock.lock();
            if (const auto existing = m_glyphs.find(key); existing != m_glyphs.end())
            {
                output = existing->second;
                return true;
            }
            face = findFace(key.fontAssetId);
        }
        if (!faceReady(face) && fontAvailable && key.fontAssetId != DefaultFaceId)
        {
            // Missing project face: measure with the default face, exactly
            // like EnsureGlyph's fallback-face rasterization.
            face = findFace(DefaultFaceId);
        }

        output = {};
        output.key = key;
        output.sdf = m_sdfEnabled;

        int glyphIndex = faceReady(face)
            ? stbtt_FindGlyphIndex(&face->rasterizer->info, static_cast<int>(key.codepoint))
            : 0;
        if (glyphIndex == 0)
        {
            int fallbackIndex = 0;
            if (auto* fallbackFace = FindFallbackFaceLocked(key.codepoint, fallbackIndex))
            {
                face = fallbackFace;
                glyphIndex = fallbackIndex;
            }
        }

        if (glyphIndex != 0 && faceReady(face))
        {
            stbtt_fontinfo& info = face->rasterizer->info;
            const float scale = stbtt_ScaleForPixelHeight(
                &info,
                static_cast<float>(key.pixelSize));
            int advance = 0;
            int leftSideBearing = 0;
            stbtt_GetGlyphHMetrics(&info, glyphIndex, &advance, &leftSideBearing);
            int x0 = 0;
            int y0 = 0;
            int x1 = 0;
            int y1 = 0;
            stbtt_GetGlyphBitmapBox(&info, glyphIndex, scale, scale, &x0, &y0, &x1, &y1);
            output.advance = static_cast<float>(advance) * scale;
            output.bearingX = static_cast<float>(x0);
            output.bearingY = static_cast<float>(-y0);
            output.width = static_cast<float>((std::max)(0, x1 - x0));
            output.height = static_cast<float>((std::max)(0, y1 - y0));
            output.fallback = false;
            return true;
        }

        // Missing glyph: report the same metrics the tofu rasterization in
        // EnsureGlyph would produce, without allocating its cell.
        const uint32_t cell = std::clamp<uint32_t>(
            static_cast<uint32_t>(std::ceil(static_cast<float>(key.pixelSize) * 1.5f)),
            8u,
            std::min(m_pageWidth > 1u ? m_pageWidth - 1u : m_pageWidth, m_pageHeight));
        output.advance = static_cast<float>(key.pixelSize) * 0.75f;
        output.bearingY = static_cast<float>(key.pixelSize);
        output.width = static_cast<float>(cell);
        output.height = static_cast<float>(cell);
        output.fallback = true;
        return true;
    }

    uint32_t UIFontAtlas::EnsureText(
        const uint64_t fontAssetId,
        const std::string_view utf8,
        const uint16_t pixelSize,
        const uint64_t frameId,
        const bool fontAvailable)
    {
        const UIFontAtlasGenerationBatch generationBatch(*this);
        uint32_t count = 0u;
        size_t offset = 0u;
        while (offset < utf8.size())
        {
            uint32_t codepoint = 0xfffdu;
            if (!DecodeUtf8(utf8, offset, codepoint))
                codepoint = 0xfffdu;
            UIFontGlyph glyph;
            if (EnsureGlyph({ fontAssetId, codepoint, pixelSize }, frameId, glyph, fontAvailable))
                ++count;
        }
        return count;
    }

    bool UIFontAtlas::AdoptBakedAtlas(
        const uint16_t samplingPixelSize,
        const bool sdf,
        std::vector<UIFontAtlasPage> pages,
        std::vector<UIFontGlyph> glyphs)
    {
        if (pages.empty())
            return false;
        std::lock_guard lock(m_mutex);
        m_pages = std::move(pages);
        m_glyphs.clear();
        m_glyphs.reserve(glyphs.size());
        // A baked payload may have been produced for a project face id. Adopting it as
        // the atlas' own face means the default face id is what requests will name, so
        // the keys have to be re-homed the same way MergeBakedAtlas does.
        for (auto& glyph : glyphs)
        {
            glyph.key.fontAssetId = DefaultFaceId;
            m_glyphs[glyph.key] = glyph;
        }
        m_sdfEnabled = sdf;
        if (samplingPixelSize != 0u)
            m_sdfSamplingPixelSize = samplingPixelSize;
        for (const auto& page : m_pages)
        {
            if (page.width > 0u && page.height > 0u && !page.pixels.empty())
            {
                m_whitePixelUv = {
                    (0.5f) / static_cast<float>(page.width),
                    (0.5f) / static_cast<float>(page.height)};
                break;
            }
        }
        BumpGenerationLocked();
        return true;
    }

    bool UIFontAtlas::MergeBakedAtlas(
        const uint64_t fontAssetId,
        const uint16_t samplingPixelSize,
        const bool sdf,
        std::vector<UIFontAtlasPage> pages,
        std::vector<UIFontGlyph> glyphs)
    {
        if (pages.empty())
            return false;
        std::lock_guard lock(m_mutex);

        // Baked pages are appended after the atlas' own pages and their indices
        // are renumbered, so several baked faces can coexist in the shared atlas.
        uint32_t nextIndex = 0u;
        for (const auto& page : m_pages)
            nextIndex = (std::max)(nextIndex, page.index + 1u);
        std::unordered_map<uint32_t, uint32_t> remap;
        for (auto& page : pages)
        {
            remap[page.index] = nextIndex;
            page.index = nextIndex++;
            m_pages.push_back(std::move(page));
        }
        for (auto& glyph : glyphs)
        {
            if (const auto found = remap.find(glyph.pageIndex); found != remap.end())
                glyph.pageIndex = found->second;
            glyph.key.fontAssetId = fontAssetId;
            m_glyphs[glyph.key] = glyph;
        }

        // A baked face has no source bytes, but the glyph table is authoritative;
        // marking the face ready keeps text shaping from retrying a provider.
        if (fontAssetId != 0u)
            m_failedFaces.erase(fontAssetId);
        if (samplingPixelSize != 0u)
            m_sdfSamplingPixelSize = samplingPixelSize;
        if (sdf)
            m_sdfEnabled = true;
        BumpGenerationLocked();
        return true;
    }

    std::vector<UIFontAtlas::PageSnapshot> UIFontAtlas::CopyPageSnapshots() const
    {
        std::lock_guard lock(m_mutex);
        std::vector<PageSnapshot> snapshots;
        snapshots.reserve(m_pages.size());
        for (const auto& page : m_pages)
            snapshots.push_back({ page.index, page.width, page.height, page.generation });
        return snapshots;
    }

    bool UIFontAtlas::CopyPendingPageUpdates(std::vector<PageUpdate>& updates)
    {
        std::lock_guard lock(m_mutex);
        updates.clear();
        for (auto& page : m_pages)
        {
            if (!page.dirty || page.dirtyWidth == 0u || page.dirtyHeight == 0u)
                continue;
            const uint32_t x = page.dirtyX;
            const uint32_t y = page.dirtyY;
            const uint32_t width = (std::min)(page.dirtyWidth, page.width - x);
            const uint32_t height = (std::min)(page.dirtyHeight, page.height - y);
            if (width == 0u || height == 0u)
                continue;
            const size_t expected = static_cast<size_t>(page.width) * page.height * 4u;
            if (page.pixels.size() < expected)
                continue;

            PageUpdate update;
            update.page = { page.index, page.width, page.height, page.generation };
            update.rects.push_back({ page.index, x, y, width, height });
            std::vector<uint8_t> region(static_cast<size_t>(width) * height * 4u);
            for (uint32_t row = 0u; row < height; ++row)
            {
                const size_t sourceOffset =
                    (static_cast<size_t>(y + row) * page.width + x) * 4u;
                std::copy_n(page.pixels.begin() + static_cast<std::ptrdiff_t>(sourceOffset),
                    static_cast<size_t>(width) * 4u,
                    region.begin() + static_cast<std::ptrdiff_t>(row) * width * 4u);
            }
            update.regionRgba.push_back(std::move(region));
            updates.push_back(std::move(update));

            page.dirty = false;
            page.dirtyX = 0u;
            page.dirtyY = 0u;
            page.dirtyWidth = 0u;
            page.dirtyHeight = 0u;
        }
        return !updates.empty();
    }

    std::vector<UIFontGlyph> UIFontAtlas::CopyGlyphSnapshots() const
    {
        std::lock_guard lock(m_mutex);
        std::vector<UIFontGlyph> glyphs;
        glyphs.reserve(m_glyphs.size());
        for (const auto& [key, glyph] : m_glyphs)
            glyphs.push_back(glyph);
        return glyphs;
    }

    bool UIFontAtlas::CopyPagePixels(
        const uint32_t pageIndex,
        PageSnapshot& snapshot,
        std::vector<uint8_t>& pixels) const
    {
        std::lock_guard lock(m_mutex);
        for (const auto& page : m_pages)
        {
            if (page.index != pageIndex)
                continue;
            const size_t pageBytes = static_cast<size_t>(page.width) * page.height * 4u;
            if (page.pixels.size() < pageBytes)
                return false;
            snapshot = { page.index, page.width, page.height, page.generation };
            pixels.assign(page.pixels.begin(), page.pixels.begin() +
                static_cast<std::ptrdiff_t>(pageBytes));
            return true;
        }
        return false;
    }

    std::optional<UIFontGlyph> UIFontAtlas::Find(const UIFontGlyphKey key) const
    {
        std::lock_guard lock(m_mutex);
        const auto iterator = m_glyphs.find(key);
        return iterator == m_glyphs.end()
            ? std::nullopt
            : std::optional<UIFontGlyph>(iterator->second);
    }

    void UIFontAtlas::InvalidateFont(const uint64_t fontAssetId, const uint64_t retireFrame)
    {
        std::lock_guard lock(m_mutex);
        RemoveFaceGlyphsLocked(fontAssetId);
        m_failedFaces.erase(fontAssetId);
        if (fontAssetId != DefaultFaceId)
            m_faces.erase(fontAssetId);
        for (auto& page : m_pages)
            page.retireFrame = std::max(page.retireFrame, retireFrame);
        BumpGenerationLocked();
    }

    void UIFontAtlas::CollectRetiredPages(const uint64_t completedFrame)
    {
        std::lock_guard lock(m_mutex);
        m_completedFrame = std::max(m_completedFrame, completedFrame);
        m_pages.erase(
            std::remove_if(
                m_pages.begin(), m_pages.end(),
                [completedFrame](const UIFontAtlasPage& page)
                {
                    return page.retireFrame != 0u && page.retireFrame <= completedFrame;
                }),
            m_pages.end());
    }

    namespace
    {
        // 1D squared-distance transform of one line (Felzenszwalb & Huttenlocher).
        // Replaces the previous brute-force radius search: cost is O(n) per line
        // instead of O(spread^2) per pixel, so the spread can follow the glyph
        // padding without a rasterization spike.
        void DistanceTransform1D(
            const std::vector<float>& source,
            std::vector<float>& destination,
            std::vector<int>& v,
            std::vector<float>& z)
        {
            const int count = static_cast<int>(source.size());
            v.assign(static_cast<size_t>(count), 0);
            z.assign(static_cast<size_t>(count) + 1u, 0.0f);
            int k = 0;
            v[0] = 0;
            z[0] = -std::numeric_limits<float>::infinity();
            z[1] = std::numeric_limits<float>::infinity();
            for (int q = 1; q < count; ++q)
            {
                float s = ((source[static_cast<size_t>(q)] + static_cast<float>(q * q)) -
                    (source[static_cast<size_t>(v[static_cast<size_t>(k)])] +
                        static_cast<float>(v[static_cast<size_t>(k)] * v[static_cast<size_t>(k)]))) /
                    static_cast<float>(2 * q - 2 * v[static_cast<size_t>(k)]);
                while (s <= z[static_cast<size_t>(k)])
                {
                    --k;
                    s = ((source[static_cast<size_t>(q)] + static_cast<float>(q * q)) -
                        (source[static_cast<size_t>(v[static_cast<size_t>(k)])] +
                            static_cast<float>(v[static_cast<size_t>(k)] * v[static_cast<size_t>(k)]))) /
                        static_cast<float>(2 * q - 2 * v[static_cast<size_t>(k)]);
                }
                ++k;
                v[static_cast<size_t>(k)] = q;
                z[static_cast<size_t>(k)] = s;
                z[static_cast<size_t>(k) + 1u] = std::numeric_limits<float>::infinity();
            }
            k = 0;
            for (int q = 0; q < count; ++q)
            {
                while (z[static_cast<size_t>(k) + 1u] < static_cast<float>(q))
                    ++k;
                const float dx = static_cast<float>(q - v[static_cast<size_t>(k)]);
                destination[static_cast<size_t>(q)] =
                    dx * dx + source[static_cast<size_t>(v[static_cast<size_t>(k)])];
            }
        }

        // Signed distance field via two-pass EDT. Inside pixels are distances to
        // the nearest outside pixel and vice versa; `spread` is the half-width of
        // the encoded band, so the normalized value keeps its 0.5 midpoint.
        std::vector<uint8_t> BuildDistanceField(
            const std::vector<uint8_t>& bitmap,
            const uint32_t width,
            const uint32_t height,
            const int spread)
        {
            std::vector<uint8_t> result(bitmap.size(), 0u);
            if (width == 0u || height == 0u)
                return result;
            const float large = 1.0e20f;
            const size_t pixelCount = static_cast<size_t>(width) * height;

            // Two seeds: distance to the inside set and to the outside set.
            std::vector<float> insideSeed(pixelCount, large);
            std::vector<float> outsideSeed(pixelCount, large);
            for (size_t index = 0u; index < pixelCount; ++index)
            {
                if (bitmap[index] >= 128u)
                    insideSeed[index] = 0.0f;
                else
                    outsideSeed[index] = 0.0f;
            }

            std::vector<float> line(static_cast<size_t>(width), 0.0f);
            std::vector<float> lineOut(static_cast<size_t>(width), 0.0f);
            std::vector<int> v;
            std::vector<float> z;
            const auto transform = [&](std::vector<float>& field)
            {
                for (uint32_t y = 0u; y < height; ++y)
                {
                    for (uint32_t x = 0u; x < width; ++x)
                        line[x] = field[static_cast<size_t>(y) * width + x];
                    DistanceTransform1D(line, lineOut, v, z);
                    for (uint32_t x = 0u; x < width; ++x)
                        field[static_cast<size_t>(y) * width + x] = lineOut[x];
                }
                std::vector<float> column(static_cast<size_t>(height), 0.0f);
                std::vector<float> columnOut(static_cast<size_t>(height), 0.0f);
                for (uint32_t x = 0u; x < width; ++x)
                {
                    for (uint32_t y = 0u; y < height; ++y)
                        column[y] = field[static_cast<size_t>(y) * width + x];
                    DistanceTransform1D(column, columnOut, v, z);
                    for (uint32_t y = 0u; y < height; ++y)
                        field[static_cast<size_t>(y) * width + x] = columnOut[y];
                }
            };
            transform(insideSeed);
            transform(outsideSeed);

            const float band = static_cast<float>((std::max)(1, spread));
            for (size_t index = 0u; index < pixelCount; ++index)
            {
                const bool inside = bitmap[index] >= 128u;
                // Inside: positive distance to the outside edge; outside: negative.
                const float distance = inside
                    ? std::sqrt(outsideSeed[index])
                    : -std::sqrt(insideSeed[index]);
                const float normalized = 0.5f + distance / (2.0f * band);
                result[index] = static_cast<uint8_t>(
                    (std::clamp)(normalized, 0.0f, 1.0f) * 255.0f);
            }
            return result;
        }
    }

void UIFontAtlas::SetSdfEnabled(const bool enabled)
{
    std::lock_guard lock(m_mutex);
    if (m_sdfEnabled == enabled)
        return;
    m_sdfEnabled = enabled;
    // Rasterization mode changed, so the pages and glyphs built for the old mode are
    // stale. The loaded faces are not: a mode switch is not a reason to forget them,
    // and forgetting them would discard a baked face that has no source bytes.
    m_pages.clear();
    m_glyphs.clear();
    m_failedFaces.clear();
    m_diagnostics = {};
    BumpGenerationLocked();
}

void UIFontAtlas::SetSdfSamplingPixelSize(const uint32_t pixelSize)
{
    std::lock_guard lock(m_mutex);
    const uint32_t clamped = std::clamp<uint32_t>(pixelSize, 8u, 512u);
    if (m_sdfSamplingPixelSize == clamped)
        return;
    m_sdfSamplingPixelSize = clamped;
    if (m_sdfEnabled)
    {
        m_pages.clear();
        m_glyphs.clear();
        m_failedFaces.clear();
        m_diagnostics = {};
        BumpGenerationLocked();
    }
}
bool UIFontAtlas::EnsurePage(const uint64_t frameId)
    {
        std::lock_guard lock(m_mutex);
        for (const auto& page : m_pages)
            if (page.retireFrame == 0u)
                return true;

        if (m_pages.size() >= m_maxPages && !EvictOldestPage(frameId))
            return false;

        UIFontAtlasPage page;
        page.index = m_pages.empty() ? 0u : m_pages.back().index + 1u;
        page.width = m_pageWidth;
        page.height = m_pageHeight;
        page.pixels.assign(static_cast<size_t>(page.width) * page.height * 4u, 0u);
        if (page.pixels.size() < 4u)
            return false;

        // Reserve the first texel as opaque white. An atlas that has never rasterized a glyph still
        // owes its consumer a sampleable image: the overlay multiplies the sampled texel by the
        // vertex colour, so a quad sampling a zero texel vanishes.
        page.pixels[0] = 255u;
        page.pixels[1] = 255u;
        page.pixels[2] = 255u;
        page.pixels[3] = 255u;
        m_whitePixelUv = {
            (0.5f) / static_cast<float>(page.width),
            (0.5f) / static_cast<float>(page.height)};
        ResetPageLayoutLocked(page);
        ++m_diagnostics.pageAllocations;
        BumpGenerationLocked();
        m_pages.push_back(page);
        return true;
    }

    void UIFontAtlas::BumpGenerationLocked()
    {
        if (m_generationBatchDepth != 0u)
        {
            m_generationBatchPending = true;
            return;
        }
        ++m_generation;
    }

    void UIFontAtlas::BeginGenerationBatch()
    {
        std::lock_guard lock(m_mutex);
        ++m_generationBatchDepth;
    }

    void UIFontAtlas::EndGenerationBatch()
    {
        std::lock_guard lock(m_mutex);
        if (m_generationBatchDepth != 0u)
            --m_generationBatchDepth;
        if (m_generationBatchDepth == 0u && m_generationBatchPending)
        {
            m_generationBatchPending = false;
            ++m_generation;
        }
    }

    UIFontAtlasGenerationBatch::UIFontAtlasGenerationBatch(UIFontAtlas& atlas)
        : m_atlas(atlas)
    {
        m_atlas.BeginGenerationBatch();
    }

    UIFontAtlasGenerationBatch::~UIFontAtlasGenerationBatch()
    {
        m_atlas.EndGenerationBatch();
    }

#if defined(NLS_ENABLE_TEST_HOOKS)
    bool UIFontAtlas::PaintPageForTesting(
        const uint32_t pageIndex,
        const std::array<uint8_t, 4> rgba)
    {
        std::lock_guard lock(m_mutex);
        for (auto& page : m_pages)
        {
            if (page.index != pageIndex)
                continue;
            for (size_t pixel = 0u; pixel + 3u < page.pixels.size(); pixel += 4u)
            {
                page.pixels[pixel + 0u] = rgba[0];
                page.pixels[pixel + 1u] = rgba[1];
                page.pixels[pixel + 2u] = rgba[2];
                page.pixels[pixel + 3u] = rgba[3];
            }
            ++page.generation;
            page.dirty = true;
            BumpGenerationLocked();
            return true;
        }
        return false;
    }

    bool UIFontAtlas::PaintPageRegionForTesting(
        const uint32_t pageIndex,
        const uint32_t x,
        const uint32_t y,
        const uint32_t width,
        const uint32_t height,
        const std::array<uint8_t, 4> rgba)
    {
        std::lock_guard lock(m_mutex);
        for (auto& page : m_pages)
        {
            if (page.index != pageIndex)
                continue;
            if (x >= page.width || y >= page.height ||
                width == 0u || height == 0u ||
                x + width > page.width || y + height > page.height)
                return false;
            for (uint32_t row = 0u; row < height; ++row)
            {
                for (uint32_t column = 0u; column < width; ++column)
                {
                    const size_t offset =
                        (static_cast<size_t>(y + row) * page.width + x + column) * 4u;
                    page.pixels[offset + 0u] = rgba[0];
                    page.pixels[offset + 1u] = rgba[1];
                    page.pixels[offset + 2u] = rgba[2];
                    page.pixels[offset + 3u] = rgba[3];
                }
            }
            // Accumulate into the page's dirty rect like a real glyph blit.
            if (page.dirtyWidth == 0u || page.dirtyHeight == 0u)
            {
                page.dirtyX = x;
                page.dirtyY = y;
                page.dirtyWidth = width;
                page.dirtyHeight = height;
            }
            else
            {
                const uint32_t right = (std::max)(page.dirtyX + page.dirtyWidth, x + width);
                const uint32_t bottom = (std::max)(page.dirtyY + page.dirtyHeight, y + height);
                page.dirtyX = (std::min)(page.dirtyX, x);
                page.dirtyY = (std::min)(page.dirtyY, y);
                page.dirtyWidth = right - page.dirtyX;
                page.dirtyHeight = bottom - page.dirtyY;
            }
            page.dirty = true;
            ++page.generation;
            BumpGenerationLocked();
            return true;
        }
        return false;
    }
#endif

    void UIFontAtlas::Clear()
    {
        m_pages.clear();
        m_glyphs.clear();
        m_failedFaces.clear();
        m_diagnostics = {};
        BumpGenerationLocked();
    }

    bool UIFontAtlas::DecodeUtf8(
        const std::string_view text,
        size_t& offset,
        uint32_t& codepoint)
    {
        if (offset >= text.size())
            return false;
        const auto byte = static_cast<uint8_t>(text[offset++]);
        if (byte < 0x80u)
        {
            codepoint = byte;
            return true;
        }

        uint32_t continuationCount = 0u;
        uint32_t result = 0u;
        uint32_t minimum = 0u;
        if ((byte & 0xe0u) == 0xc0u)
        {
            continuationCount = 1u;
            result = byte & 0x1fu;
            minimum = 0x80u;
        }
        else if ((byte & 0xf0u) == 0xe0u)
        {
            continuationCount = 2u;
            result = byte & 0x0fu;
            minimum = 0x800u;
        }
        else if ((byte & 0xf8u) == 0xf0u)
        {
            continuationCount = 3u;
            result = byte & 0x07u;
            minimum = 0x10000u;
        }
        else
        {
            codepoint = 0xfffdu;
            return false;
        }

        if (offset + continuationCount > text.size())
        {
            codepoint = 0xfffdu;
            offset = text.size();
            return false;
        }
        for (uint32_t index = 0u; index < continuationCount; ++index)
        {
            const auto next = static_cast<uint8_t>(text[offset++]);
            if ((next & 0xc0u) != 0x80u)
            {
                codepoint = 0xfffdu;
                return false;
            }
            result = (result << 6u) | (next & 0x3fu);
        }
        if (result < minimum || result > 0x10ffffu ||
            (result >= 0xd800u && result <= 0xdfffu))
        {
            codepoint = 0xfffdu;
            return false;
        }
        codepoint = result;
        return true;
    }

    void UIFontAtlas::ResetPageLayoutLocked(UIFontAtlasPage& page)
    {
        page.freeRects.clear();
        // The reserved white texel occupies (0,0), so the usable area starts at x=1.
        if (page.width > 1u && page.height > 0u)
            page.freeRects.push_back({ 1u, 0u, page.width - 1u, page.height });
    }

    namespace
    {
        // Best-short-side-fit guillotine placement. The split keeps the larger
        // leftover dimension as one free rect so later, differently shaped
        // glyphs still have a usable shelf.
        bool AllocateRectInPage(
            UIFontAtlasPage& page,
            const uint32_t rectWidth,
            const uint32_t rectHeight,
            uint32_t& outX,
            uint32_t& outY)
        {
            size_t best = page.freeRects.size();
            uint32_t bestShort = std::numeric_limits<uint32_t>::max();
            uint32_t bestLong = std::numeric_limits<uint32_t>::max();
            for (size_t index = 0u; index < page.freeRects.size(); ++index)
            {
                const auto& free = page.freeRects[index];
                if (free.width < rectWidth || free.height < rectHeight)
                    continue;
                const uint32_t leftoverWidth = free.width - rectWidth;
                const uint32_t leftoverHeight = free.height - rectHeight;
                const uint32_t shortSide = std::min(leftoverWidth, leftoverHeight);
                const uint32_t longSide = std::max(leftoverWidth, leftoverHeight);
                if (shortSide < bestShort || (shortSide == bestShort && longSide < bestLong))
                {
                    best = index;
                    bestShort = shortSide;
                    bestLong = longSide;
                }
            }
            if (best == page.freeRects.size())
                return false;

            UIFontAtlasFreeRect free = page.freeRects[best];
            outX = free.x;
            outY = free.y;
            const uint32_t leftoverWidth = free.width - rectWidth;
            const uint32_t leftoverHeight = free.height - rectHeight;
            if (leftoverWidth <= leftoverHeight)
            {
                // Split horizontally: the strip below the glyph keeps the full width.
                page.freeRects[best] = { free.x, free.y + rectHeight, free.width, leftoverHeight };
                if (leftoverWidth != 0u)
                    page.freeRects.push_back({ free.x + rectWidth, free.y, leftoverWidth, rectHeight });
            }
            else
            {
                // Split vertically: the strip to the right keeps the full height.
                page.freeRects[best] = { free.x + rectWidth, free.y, leftoverWidth, free.height };
                if (leftoverHeight != 0u)
                    page.freeRects.push_back({ free.x, free.y + rectHeight, rectWidth, leftoverHeight });
            }
            if (page.freeRects[best].width == 0u || page.freeRects[best].height == 0u)
            {
                page.freeRects[best] = page.freeRects.back();
                page.freeRects.pop_back();
            }
            return true;
        }
    }

    bool UIFontAtlas::AllocateGlyphPage(
        const uint32_t rectWidth,
        const uint32_t rectHeight,
        const uint64_t frameId,
        UIFontGlyph& output)
    {
        auto placeInPage = [&](UIFontAtlasPage& page) -> bool
        {
            uint32_t x = 0u;
            uint32_t y = 0u;
            if (!AllocateRectInPage(page, rectWidth, rectHeight, x, y))
                return false;
            const float width = static_cast<float>(page.width);
            const float height = static_cast<float>(page.height);
            output.pageIndex = page.index;
            output.uv = {
                static_cast<float>(x) / width,
                static_cast<float>(y) / height,
                static_cast<float>(x + rectWidth) / width,
                static_cast<float>(y + rectHeight) / height };
            page.dirty = true;
            return true;
        };

        for (auto& page : m_pages)
            if (page.retireFrame == 0u && placeInPage(page))
                return true;

        if (m_pages.size() >= m_maxPages && !EvictOldestPage(frameId))
            return false;

        UIFontAtlasPage page;
        page.index = m_pages.empty() ? 0u : m_pages.back().index + 1u;
        page.width = m_pageWidth;
        page.height = m_pageHeight;
        page.pixels.assign(static_cast<size_t>(page.width) * page.height * 4u, 0u);
        // Reserve the first texel as opaque white and start glyph allocation after it, so an
        // untextured quad always has somewhere to sample that multiplies the vertex colour by
        // 1.0. The overlay shader multiplies the sampled texel by the vertex colour, so a quad
        // sampling a zero texel would vanish and one sampling a glyph would show its coverage.
        if (!page.pixels.empty())
        {
            page.pixels[0] = 255u;
            page.pixels[1] = 255u;
            page.pixels[2] = 255u;
            page.pixels[3] = 255u;
            m_whitePixelUv = {
                (0.5f) / static_cast<float>(page.width),
                (0.5f) / static_cast<float>(page.height)};
        }
        ResetPageLayoutLocked(page);
        ++m_diagnostics.pageAllocations;
        m_pages.push_back(page);
        return placeInPage(m_pages.back());
    }

    bool UIFontAtlas::EvictOldestPage(const uint64_t frameId)
    {
        if (m_pages.empty())
            return false;
        auto oldest = m_pages.end();
        uint64_t oldestFrame = std::numeric_limits<uint64_t>::max();
        for (auto iterator = m_pages.begin(); iterator != m_pages.end(); ++iterator)
        {
            uint64_t newestUse = 0u;
            for (const auto& [key, glyph] : m_glyphs)
                if (glyph.pageIndex == iterator->index)
                    newestUse = std::max(newestUse, glyph.lastUsedFrame);
            if (newestUse <= m_completedFrame && newestUse < oldestFrame)
            {
                oldestFrame = newestUse;
                oldest = iterator;
            }
        }
        if (oldest == m_pages.end())
            return false;
        const auto pageIndex = oldest->index;
        for (auto iterator = m_glyphs.begin(); iterator != m_glyphs.end();)
        {
            if (iterator->second.pageIndex == pageIndex)
            {
                iterator = m_glyphs.erase(iterator);
                ++m_diagnostics.evictedGlyphs;
            }
            else
                ++iterator;
        }
        oldest->retireFrame = 0u;
        oldest->dirty = true;
        std::fill(oldest->pixels.begin(), oldest->pixels.end(), 0u);
        // Restore the reserved white texel wiped by the clear and start packing after it.
        if (oldest->pixels.size() >= 4u)
        {
            oldest->pixels[0] = 255u;
            oldest->pixels[1] = 255u;
            oldest->pixels[2] = 255u;
            oldest->pixels[3] = 255u;
        }
        ResetPageLayoutLocked(*oldest);
        ++oldest->generation;
        BumpGenerationLocked();
        (void)frameId;
        return true;
    }

namespace
{
    constexpr uint32_t kBakedMagic = 0x4e4c4641u; // "NLFA"
    constexpr uint32_t kBakedVersion = 1u;

    void AppendU32(std::vector<uint8_t>& out, const uint32_t value)
    {
        out.push_back(static_cast<uint8_t>(value & 0xffu));
        out.push_back(static_cast<uint8_t>((value >> 8u) & 0xffu));
        out.push_back(static_cast<uint8_t>((value >> 16u) & 0xffu));
        out.push_back(static_cast<uint8_t>((value >> 24u) & 0xffu));
    }

    void AppendF32(std::vector<uint8_t>& out, const float value)
    {
        uint32_t bits = 0u;
        static_assert(sizeof(bits) == sizeof(value));
        std::memcpy(&bits, &value, sizeof(bits));
        AppendU32(out, bits);
    }

    void AppendU16(std::vector<uint8_t>& out, const uint16_t value)
    {
        out.push_back(static_cast<uint8_t>(value & 0xffu));
        out.push_back(static_cast<uint8_t>((value >> 8u) & 0xffu));
    }

    void AppendU64(std::vector<uint8_t>& out, const uint64_t value)
    {
        AppendU32(out, static_cast<uint32_t>(value & 0xffffffffull));
        AppendU32(out, static_cast<uint32_t>((value >> 32u) & 0xffffffffull));
    }

    struct ByteReader
    {
        const uint8_t* data = nullptr;
        size_t size = 0u;
        size_t offset = 0u;

        bool ReadU32(uint32_t& value)
        {
            if (offset + 4u > size)
                return false;
            value = static_cast<uint32_t>(data[offset]) |
                (static_cast<uint32_t>(data[offset + 1u]) << 8u) |
                (static_cast<uint32_t>(data[offset + 2u]) << 16u) |
                (static_cast<uint32_t>(data[offset + 3u]) << 24u);
            offset += 4u;
            return true;
        }

        bool ReadU16(uint16_t& value)
        {
            if (offset + 2u > size)
                return false;
            value = static_cast<uint16_t>(data[offset]) |
                static_cast<uint16_t>(static_cast<uint16_t>(data[offset + 1u]) << 8u);
            offset += 2u;
            return true;
        }

        bool ReadU64(uint64_t& value)
        {
            uint32_t low = 0u;
            uint32_t high = 0u;
            if (!ReadU32(low) || !ReadU32(high))
                return false;
            value = static_cast<uint64_t>(low) | (static_cast<uint64_t>(high) << 32u);
            return true;
        }

        bool ReadF32(float& value)
        {
            uint32_t bits = 0u;
            if (!ReadU32(bits))
                return false;
            std::memcpy(&value, &bits, sizeof(value));
            return true;
        }
    };
}

std::vector<uint8_t> SerializeBakedUIFontAtlas(const UIFontAtlas& atlas)
{
    std::vector<uint8_t> out;
    const auto snapshots = atlas.CopyPageSnapshots();
    if (snapshots.empty())
        return out;

    AppendU32(out, kBakedMagic);
    AppendU32(out, kBakedVersion);
    AppendU16(out, static_cast<uint16_t>(atlas.GetSdfSamplingPixelSize()));
    AppendU32(out, atlas.IsSdfEnabled() ? 1u : 0u);
    AppendU32(out, snapshots.front().width);
    AppendU32(out, snapshots.front().height);

    // Glyphs come from a locked snapshot so a concurrent rasterization cannot
    // change the table between reading it and writing its pixels.
    const auto glyphs = atlas.CopyGlyphSnapshots();
    AppendU32(out, static_cast<uint32_t>(glyphs.size()));
    for (const auto& glyph : glyphs)
    {
        AppendU64(out, glyph.key.fontAssetId);
        AppendU32(out, glyph.key.codepoint);
        AppendU16(out, glyph.key.pixelSize);
        AppendU32(out, glyph.pageIndex);
        AppendF32(out, glyph.uv[0]);
        AppendF32(out, glyph.uv[1]);
        AppendF32(out, glyph.uv[2]);
        AppendF32(out, glyph.uv[3]);
        AppendF32(out, glyph.advance);
        AppendF32(out, glyph.bearingX);
        AppendF32(out, glyph.bearingY);
        AppendF32(out, glyph.width);
        AppendF32(out, glyph.height);
        AppendU32(out, glyph.fallback ? 1u : 0u);
        AppendU32(out, glyph.sdf ? 1u : 0u);
    }

    AppendU32(out, static_cast<uint32_t>(snapshots.size()));
    for (const auto& page : snapshots)
    {
        AppendU32(out, page.index);
        AppendU32(out, page.width);
        AppendU32(out, page.height);
        NLS::UI::UIFontAtlas::PageSnapshot copied;
        std::vector<uint8_t> pixels;
        if (!atlas.CopyPagePixels(page.index, copied, pixels))
            return {};
        AppendU32(out, static_cast<uint32_t>(pixels.size()));
        out.insert(out.end(), pixels.begin(), pixels.end());
    }
    return out;
}

namespace
{
    struct DecodedBakedAtlas
    {
        uint16_t samplingPixelSize = 0u;
        bool sdf = false;
        std::vector<UIFontAtlasPage> pages;
        std::vector<UIFontGlyph> glyphs;
    };

    bool DecodeBakedUIFontAtlas(
        const uint8_t* data,
        const size_t byteCount,
        DecodedBakedAtlas& decoded)
    {
        if (data == nullptr || byteCount < 24u)
            return false;
        ByteReader reader { data, byteCount, 0u };
        uint32_t magic = 0u;
        uint32_t version = 0u;
        uint16_t sampling = 0u;
        uint32_t sdf = 0u;
        uint32_t pageWidth = 0u;
        uint32_t pageHeight = 0u;
        if (!reader.ReadU32(magic) || magic != kBakedMagic ||
            !reader.ReadU32(version) || version != kBakedVersion ||
            !reader.ReadU16(sampling) || !reader.ReadU32(sdf) ||
            !reader.ReadU32(pageWidth) || !reader.ReadU32(pageHeight))
            return false;

        uint32_t glyphCount = 0u;
        if (!reader.ReadU32(glyphCount))
            return false;
        decoded.glyphs.reserve(glyphCount);
        for (uint32_t index = 0u; index < glyphCount; ++index)
        {
            UIFontGlyph glyph;
            uint32_t codepoint = 0u;
            uint16_t pixelSize = 0u;
            uint32_t fallback = 0u;
            uint32_t glyphSdf = 0u;
            if (!reader.ReadU64(glyph.key.fontAssetId) || !reader.ReadU32(codepoint) ||
                !reader.ReadU16(pixelSize) || !reader.ReadU32(glyph.pageIndex) ||
                !reader.ReadF32(glyph.uv[0]) || !reader.ReadF32(glyph.uv[1]) ||
                !reader.ReadF32(glyph.uv[2]) || !reader.ReadF32(glyph.uv[3]) ||
                !reader.ReadF32(glyph.advance) || !reader.ReadF32(glyph.bearingX) ||
                !reader.ReadF32(glyph.bearingY) || !reader.ReadF32(glyph.width) ||
                !reader.ReadF32(glyph.height) || !reader.ReadU32(fallback) ||
                !reader.ReadU32(glyphSdf))
                return false;
            glyph.key.codepoint = codepoint;
            glyph.key.pixelSize = pixelSize;
            glyph.fallback = fallback != 0u;
            glyph.sdf = glyphSdf != 0u;
            decoded.glyphs.push_back(glyph);
        }

        uint32_t pageCount = 0u;
        if (!reader.ReadU32(pageCount) || pageCount == 0u)
            return false;
        decoded.pages.reserve(pageCount);
        for (uint32_t index = 0u; index < pageCount; ++index)
        {
            UIFontAtlasPage page;
            uint32_t pageBytes = 0u;
            if (!reader.ReadU32(page.index) || !reader.ReadU32(page.width) ||
                !reader.ReadU32(page.height) || !reader.ReadU32(pageBytes))
                return false;
            const size_t expected = static_cast<size_t>(page.width) * page.height * 4u;
            if (pageBytes != expected || reader.offset + pageBytes > reader.size)
                return false;
            page.pixels.assign(
                reader.data + reader.offset,
                reader.data + reader.offset + pageBytes);
            reader.offset += pageBytes;
            decoded.pages.push_back(std::move(page));
        }
        decoded.samplingPixelSize = sampling;
        decoded.sdf = sdf != 0u;
        return true;
    }
}

bool IsBakedUIFontAtlasPayload(const uint8_t* data, const size_t byteCount)
{
    if (data == nullptr || byteCount < 4u)
        return false;
    const uint32_t magic = static_cast<uint32_t>(data[0]) |
        (static_cast<uint32_t>(data[1]) << 8u) |
        (static_cast<uint32_t>(data[2]) << 16u) |
        (static_cast<uint32_t>(data[3]) << 24u);
    return magic == kBakedMagic;
}

bool LoadBakedUIFontAtlasIntoFace(
    UIFontAtlas& atlas,
    const uint64_t fontAssetId,
    const uint8_t* data,
    const size_t byteCount)
{
    DecodedBakedAtlas decoded;
    if (!DecodeBakedUIFontAtlas(data, byteCount, decoded))
        return false;
    return atlas.MergeBakedAtlas(
        fontAssetId,
        decoded.samplingPixelSize,
        decoded.sdf,
        std::move(decoded.pages),
        std::move(decoded.glyphs));
}

bool LoadBakedUIFontAtlas(UIFontAtlas& atlas, const uint8_t* data, const size_t byteCount)
{
    DecodedBakedAtlas decoded;
    if (!DecodeBakedUIFontAtlas(data, byteCount, decoded))
        return false;
    return atlas.AdoptBakedAtlas(
        decoded.samplingPixelSize,
        decoded.sdf,
        std::move(decoded.pages),
        std::move(decoded.glyphs));
}

std::array<float, 2> MapUIFontAtlasPageUv(
    const UIFontAtlas& atlas,
    const uint32_t pageIndex,
    const float pageU,
    const float pageV)
{
    // Each page is sampled through its own texture, so page-relative UVs need
    // no remap. The parameters stay for callers that name the page they sample.
    (void)atlas;
    (void)pageIndex;
    return { (std::clamp)(pageU, 0.0f, 1.0f), (std::clamp)(pageV, 0.0f, 1.0f) };
}
bool UIFontAtlas::HasDirtyRects() const
{
    for (const auto& page : m_pages)
        if (page.dirty && page.dirtyWidth != 0u && page.dirtyHeight != 0u)
            return true;
    return false;
}

std::optional<UIFontAtlasDirtyRect> UIFontAtlas::TakeNextDirtyRect()
{
    for (auto& page : m_pages)
    {
        if (!page.dirty || page.dirtyWidth == 0u || page.dirtyHeight == 0u)
            continue;
        const UIFontAtlasDirtyRect rect{ page.index, page.dirtyX, page.dirtyY,
            page.dirtyWidth, page.dirtyHeight };
        page.dirty = false;
        page.dirtyX = 0u;
        page.dirtyY = 0u;
        page.dirtyWidth = 0u;
        page.dirtyHeight = 0u;
        return rect;
    }
    return std::nullopt;
}

std::vector<UIFontAtlasDirtyRect> UIFontAtlas::TakeDirtyRects()
{
    std::vector<UIFontAtlasDirtyRect> dirty;
    for (auto& page : m_pages)
    {
        if (!page.dirty || page.dirtyWidth == 0u || page.dirtyHeight == 0u)
            continue;
        dirty.push_back({ page.index, page.dirtyX, page.dirtyY, page.dirtyWidth, page.dirtyHeight });
        page.dirty = false;
        page.dirtyX = 0u;
        page.dirtyY = 0u;
        page.dirtyWidth = 0u;
        page.dirtyHeight = 0u;
    }
    return dirty;
}
std::array<float, 2> UIFontAtlas::GetWhitePixelUv() const
{
    // The reserved white texel lives on page 0, which has its own texture, so
    // the stored page-relative UV is already final.
    return m_whitePixelUv;
}

}
