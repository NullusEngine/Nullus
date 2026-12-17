#pragma once

#include "UI/UIDef.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace NLS::UI
{
    struct UIFontGlyphKey
    {
        uint64_t fontAssetId = 0u;
        uint32_t codepoint = 0u;
        uint16_t pixelSize = 16u;

        friend constexpr bool operator==(UIFontGlyphKey, UIFontGlyphKey) = default;
    };

    struct UIFontGlyph
    {
        UIFontGlyphKey key;
        uint32_t pageIndex = 0u;
        std::array<float, 4> uv { 0.0f, 0.0f, 1.0f, 1.0f };
        float advance = 0.0f;
        float bearingX = 0.0f;
        float bearingY = 0.0f;
        // Rasterized bitmap size in pixels. Producers need it to place the glyph
        // quad; tofu supplies a proportional box instead of nothing.
        float width = 0.0f;
        float height = 0.0f;
        bool fallback = false;
        bool sdf = false;
        uint64_t lastUsedFrame = 0u;
    };

    /** @brief Free rectangle on an atlas page for guillotine packing. */
    struct UIFontAtlasFreeRect
    {
        uint32_t x = 0u;
        uint32_t y = 0u;
        uint32_t width = 0u;
        uint32_t height = 0u;
    };

    struct UIFontAtlasPage
    {
        uint32_t index = 0u;
        uint32_t width = 1024u;
        uint32_t height = 1024u;
        uint32_t generation = 1u;
        std::vector<UIFontAtlasFreeRect> freeRects;
        bool dirty = false;
        uint32_t dirtyX = 0u;
        uint32_t dirtyY = 0u;
        uint32_t dirtyWidth = 0u;
        uint32_t dirtyHeight = 0u;
        uint64_t retireFrame = 0u;
        // RGBA8 page pixels. White RGB with the glyph coverage in alpha, which is
        // what the UI overlay samples for text and icons.
        std::vector<uint8_t> pixels;
    };

    struct UIFontAtlasDirtyRect
    {
        uint32_t pageIndex = 0u;
        uint32_t x = 0u;
        uint32_t y = 0u;
        uint32_t width = 0u;
        uint32_t height = 0u;
    };

    struct UIFontAtlasDiagnostics
    {
        uint64_t generatedGlyphs = 0u;
        uint64_t fallbackGlyphs = 0u;
        uint64_t evictedGlyphs = 0u;
        uint64_t pageAllocations = 0u;
        uint64_t missingFontRequests = 0u;
        // Glyphs whose requested face was unavailable and were rasterized with
        // the default face instead. Distinct from tofu fallbackGlyphs.
        uint64_t fallbackFaceGlyphs = 0u;
    };

    // Font backend contract. A production build can install a FreeType/
    // HarfBuzz rasterizer; the default allocator still supplies deterministic
    // metrics and a tofu glyph so missing data is observable, never silent.
    class NLS_UI_API UIFontAtlas final
    {
    public:
        UIFontAtlas();
        ~UIFontAtlas();

        // TrueType bytes used to rasterize real glyph bitmaps. Without font data
        // the atlas keeps deterministic metrics and a visible tofu cell so missing
        // data stays observable instead of silently rendering nothing.
        // The UV of a texel that samples as opaque white, for quads that carry a colour but no
        // texture of their own: the overlay shader multiplies the sampled texel by the vertex
        // colour, so a flat panel has to sample something whose RGB and alpha are both 255.
        //
        // Unwritten page pixels are zero and a glyph cell's alpha is its coverage, so neither can
        // serve. The atlas reserves one texel for this and reports it here, which is what lets the
        // overlay draw untextured quads without asking ImGui's font atlas for the same value.
        [[nodiscard]] std::array<float, 2> GetWhitePixelUv() const;

        bool SetFontData(const uint8_t* data, size_t byteCount);
        bool LoadFontFromFile(const std::filesystem::path& path);
        [[nodiscard]] bool HasFontData() const;

        // Per-font-asset faces. Face id 1 is the process default used when a
        // text run does not request a project font. SetFaceData overrides a
        // face immediately; EnsureFace asks the installed provider for bytes
        // on demand. A failed provider request is cached until InvalidateFont,
        // Clear or ClearFaceFailures so a missing font does not hit the disk
        // for every glyph.
        bool SetFaceData(uint64_t fontAssetId, const uint8_t* data, size_t byteCount);
        // Ordered fallback chain for codepoints the requested face lacks (CJK,
        // emoji outlines). Every face is tried in insertion order and a face
        // whose glyph misses is skipped, so a Latin-only fallback cannot shadow a
        // later CJK face.
        bool SetFallbackFontData(const uint8_t* data, size_t byteCount);
        bool LoadFallbackFontFromFile(const std::filesystem::path& path);
        /** @brief Adds another fallback face after the existing ones. */
        bool AddFallbackFontData(const uint8_t* data, size_t byteCount);
        /** @brief Adds another fallback face from a font file. */
        bool AddFallbackFontFromFile(const std::filesystem::path& path);
        [[nodiscard]] uint32_t GetFallbackFaceCount() const { return static_cast<uint32_t>(m_fallbackFaces.size()); }
        [[nodiscard]] bool HasFallbackFont() const { return !m_fallbackFaces.empty(); }
        bool EnsureFace(uint64_t fontAssetId);
        [[nodiscard]] bool HasFace(uint64_t fontAssetId) const;
        [[nodiscard]] uint32_t GetFaceCount() const;
        void SetMaxFaces(uint32_t maxFaces);
        void ClearFaceFailures();

        void Configure(uint32_t pageWidth, uint32_t pageHeight, uint32_t maxPages);
        void SetCompletedFrame(uint64_t completedFrame) { m_completedFrame = completedFrame; }

        // Signed distance field rasterization. Off by default: the existing overlay samples coverage directly, and
    // distance-field text needs a thresholding shader.
    void SetSdfEnabled(bool enabled);
    [[nodiscard]] bool IsSdfEnabled() const { return m_sdfEnabled; }
    /**
     * @brief Point size SDF glyphs are rasterized at, independent of the
     *        requested display size.
     * @param pixelSize Sampling size; clamped to a usable minimum.
     * @note Only used while SDF is enabled. One glyph then serves every size,
     *       so the glyph key stops carrying the requested size.
     */
    void SetSdfSamplingPixelSize(uint32_t pixelSize);
    [[nodiscard]] uint32_t GetSdfSamplingPixelSize() const { return m_sdfSamplingPixelSize; }

    bool EnsureGlyph(
            UIFontGlyphKey key,
            uint64_t frameId,
            UIFontGlyph& output,
            bool fontAvailable = true);
        /**
         * @brief Metrics for a glyph without rasterizing it.
         * @param key Glyph to measure.
         * @param fontAvailable Whether face loading/fallbacks may be consulted.
         * @param output Filled with advance, bearing and bitmap size; for a
         *        cached glyph this is the stored glyph.
         * @return False only for an invalid key; a missing glyph otherwise
         *         reports the tofu metrics EnsureGlyph would produce.
         * @note Never allocates a cell and never advances the generation.
         */
        bool MeasureGlyph(
            UIFontGlyphKey key,
            bool fontAvailable,
            UIFontGlyph& output);
        uint32_t EnsureText(
            uint64_t fontAssetId,
            std::string_view utf8,
            uint16_t pixelSize,
            uint64_t frameId,
            bool fontAvailable = true);

        [[nodiscard]] std::optional<UIFontGlyph> Find(UIFontGlyphKey key) const;
        [[nodiscard]] const std::vector<UIFontAtlasPage>& GetPages() const { return m_pages; }

        /** @brief Metadata of one page, copied under the atlas lock. */
        struct PageSnapshot
        {
            uint32_t index = 0u;
            uint32_t width = 0u;
            uint32_t height = 0u;
            uint32_t generation = 0u;
        };

        /**
         * @brief Copies every page's metadata under the atlas lock.
         * @return Page list in allocation order; empty when no page exists.
         * @note Safe to call from a render thread while text is rasterized.
         */
        [[nodiscard]] std::vector<PageSnapshot> CopyPageSnapshots() const;

        /**
         * @brief Copies the glyph table under the atlas lock.
         * @return Glyph entries in unspecified order.
         */
        [[nodiscard]] std::vector<UIFontGlyph> CopyGlyphSnapshots() const;

        /**
         * @brief Copies one page's RGBA pixels under the atlas lock.
         * @param pageIndex Page to copy.
         * @param snapshot Receives the page metadata that matches the pixels.
         * @param pixels Resized to width*height*4 and filled with the page image.
         * @return False when the page does not exist.
         * @note Safe to call from a render thread; pixels and metadata are
         *       captured atomically, so a concurrent rasterization cannot tear them.
         */
        bool CopyPagePixels(
            uint32_t pageIndex,
            PageSnapshot& snapshot,
            std::vector<uint8_t>& pixels) const;

        /** @brief One page's dirty regions captured for a render-thread upload. */
        struct PageUpdate
        {
            PageSnapshot page;
            std::vector<UIFontAtlasDirtyRect> rects;
            // Parallel to rects: tight RGBA bytes for each rect.
            std::vector<std::vector<uint8_t>> regionRgba;
        };

        /**
         * @brief Captures and clears every page's dirty regions.
         * @param updates Receives one entry per page that changed.
         * @return False when nothing changed.
         * @note Takes the atlas lock, so pixels and the captured generation are
         *       consistent. A write racing this call keeps its own dirty region
         *       for the next frame.
         */
        bool CopyPendingPageUpdates(std::vector<PageUpdate>& updates);
        // Returns and clears the dirty rectangles accumulated since the last call.
        std::vector<UIFontAtlasDirtyRect> TakeDirtyRects();
        [[nodiscard]] bool HasDirtyRects() const;
        std::optional<UIFontAtlasDirtyRect> TakeNextDirtyRect();
        [[nodiscard]] const UIFontAtlasDiagnostics& GetDiagnostics() const { return m_diagnostics; }
        /**
         * @brief Content generation, bumped once per batch when page pixels change.
         * @return Current generation; uploaders compare it with the generation
         *         they last uploaded to skip unchanged frames.
         * @note Multi-glyph producers bracket their loops with a generation
         *       batch so one paint costs one step, not one per glyph.
         */
        [[nodiscard]] uint64_t GetContentGeneration() const { return m_generation; }
        /** @brief Opens a generation batch; nested begins must pair with ends. */
        void BeginGenerationBatch();
        /** @brief Closes a batch, publishing at most one generation step. */
        void EndGenerationBatch();

        void InvalidateFont(uint64_t fontAssetId, uint64_t retireFrame);
        void CollectRetiredPages(uint64_t completedFrame);
        /**
         * @brief Drops pages, glyphs and every loaded face, returning the atlas to its unloaded state.
         * @note A cleared atlas is indistinguishable from a freshly constructed one, so the shared-atlas
         *       loader will ask the configured font path again on the next use.
         */
        void Clear();

        /**
         * @brief Replaces pages and glyphs with a baked atlas payload.
         * @param samplingPixelSize Sampling size stored in the payload.
         * @param sdf Whether the baked glyphs are distance fields.
         * @param pages Baked pages, in allocation order.
         * @param glyphs Baked glyph table.
         * @return False when the page list is empty.
         */
        bool AdoptBakedAtlas(
            uint16_t samplingPixelSize,
            bool sdf,
            std::vector<UIFontAtlasPage> pages,
            std::vector<UIFontGlyph> glyphs);
        /**
         * @brief Merges baked pages/glyphs under one face id.
         * @param fontAssetId Face id written into every baked glyph key.
         * @param samplingPixelSize Sampling size stored in the payload.
         * @param sdf Whether the baked glyphs are distance fields.
         * @param pages Baked pages, in allocation order.
         * @param glyphs Baked glyph table.
         * @return False when the page list is empty.
         */
        bool MergeBakedAtlas(
            uint64_t fontAssetId,
            uint16_t samplingPixelSize,
            bool sdf,
            std::vector<UIFontAtlasPage> pages,
            std::vector<UIFontGlyph> glyphs);

#if defined(NLS_ENABLE_TEST_HOOKS)
        /**
         * @brief Fills a page with one RGBA colour, for GPU acceptance tests.
         * @param pageIndex Page to paint.
         * @param rgba Colour written to every texel.
         * @return False when the page does not exist.
         * @note Takes the atlas lock and advances the page generation.
         */
        bool PaintPageForTesting(uint32_t pageIndex, std::array<uint8_t, 4> rgba);
        /**
         * @brief Paints one rectangle of a page, for region-refresh tests.
         * @return False when the page or rectangle is out of bounds.
         */
        bool PaintPageRegionForTesting(
            uint32_t pageIndex,
            uint32_t x,
            uint32_t y,
            uint32_t width,
            uint32_t height,
            std::array<uint8_t, 4> rgba);
#endif

        // Brings up a page without rasterizing a glyph.
        //
        // The reserved white texel lives in a page, so an atlas that has never allocated a glyph
        // has no usable image. A consumer that uploads the atlas before the first text run (the
        // RHI overlay uploader, an empty UI document) otherwise has to report "no pages" and drop
        // the whole frame's UI. This allocates the first page and reports false only when the
        // configured page size cannot hold even the reserved texel.
        bool EnsurePage(uint64_t frameId);

    private:
        struct FontRasterizerState;
        struct FontFace;

        struct GlyphKeyHash
        {
            size_t operator()(UIFontGlyphKey key) const noexcept;
        };

        static constexpr uint64_t DefaultFaceId = 1u;

        static bool DecodeUtf8(std::string_view text, size_t& offset, uint32_t& codepoint);
        // SDF glyphs are cached at the sampling size, so every requested size
        // resolves to the same entry.
        [[nodiscard]] UIFontGlyphKey NormalizeKeyLocked(UIFontGlyphKey key) const;
        // Resets a page's free rect list around the reserved white texel at (0,0).
        static void ResetPageLayoutLocked(UIFontAtlasPage& page);
        // Places a glyph-sized rect (bitmap plus padding) on a page that best
        // fits its shorter leftover side; reports the rect origin in output.uv.
        bool AllocateGlyphPage(uint32_t rectWidth, uint32_t rectHeight, uint64_t frameId, UIFontGlyph& output);
        bool EvictOldestPage(uint64_t frameId);
        [[nodiscard]] FontFace* FindFaceLocked(uint64_t fontAssetId);
        [[nodiscard]] const FontFace* FindFaceLocked(uint64_t fontAssetId) const;
        [[nodiscard]] bool FindFaceReadyLocked(uint64_t fontAssetId) const;
        void RemoveFaceGlyphsLocked(uint64_t fontAssetId);
        // First fallback face that provides the codepoint, with a dedup set so a
        // face listed twice is only consulted once.
        FontFace* FindFallbackFaceLocked(uint32_t codepoint, int& glyphIndex) const;
        bool AddFallbackFontDataLocked(const uint8_t* data, size_t byteCount);
        void EvictFacesLocked(uint64_t keepFaceId);
        // Single choke point for generation bumps (callers hold m_mutex). While
        // a batch is open the bump is folded into one step at EndGenerationBatch.
        void BumpGenerationLocked();

        // One reserved texel the page never hands to a glyph, so an untextured quad can sample
        // opaque white whatever the glyphs look like.
        std::array<float, 2> m_whitePixelUv {0.5f / 1024.0f, 0.5f / 1024.0f};
        mutable std::mutex m_mutex;
        uint32_t m_pageWidth = 1024u;
        uint32_t m_pageHeight = 1024u;
        uint32_t m_maxPages = 8u;
        uint64_t m_completedFrame = 0u;
        std::vector<UIFontAtlasPage> m_pages;
        std::unordered_map<UIFontGlyphKey, UIFontGlyph, GlyphKeyHash> m_glyphs;
        UIFontAtlasDiagnostics m_diagnostics;
        std::unordered_map<uint64_t, std::unique_ptr<FontFace>> m_faces;
        std::vector<std::unique_ptr<FontFace>> m_fallbackFaces;
        std::unordered_set<uint64_t> m_failedFaces;
        uint32_t m_maxFontFaces = 16u;
        uint64_t m_generation = 1u;
        uint32_t m_generationBatchDepth = 0u;
        bool m_generationBatchPending = false;
        bool m_sdfEnabled = false;
        uint32_t m_sdfSamplingPixelSize = 90u;
    };

    /**
     * @brief RAII generation batch: glyphs rasterized inside the scope
     *        advance the content generation once, at scope exit.
     */
    class NLS_UI_API UIFontAtlasGenerationBatch final
    {
    public:
        explicit UIFontAtlasGenerationBatch(UIFontAtlas& atlas);
        ~UIFontAtlasGenerationBatch();
        UIFontAtlasGenerationBatch(const UIFontAtlasGenerationBatch&) = delete;
        UIFontAtlasGenerationBatch& operator=(const UIFontAtlasGenerationBatch&) = delete;
        UIFontAtlasGenerationBatch(UIFontAtlasGenerationBatch&&) = delete;
        UIFontAtlasGenerationBatch& operator=(UIFontAtlasGenerationBatch&&) = delete;

    private:
        UIFontAtlas& m_atlas;
    };

    // Baked font atlas: the glyph/character tables plus page pixels produced by
    // the cook. Loading one skips rasterization entirely (no source TTF needed),
    // which is the static-asset half of model.
    struct NLS_UI_API UIFontAtlasBakedGlyph
    {
        UIFontGlyph glyph;
    };

    struct NLS_UI_API UIFontAtlasBakedPage
    {
        uint32_t index = 0u;
        uint32_t width = 0u;
        uint32_t height = 0u;
        std::vector<uint8_t> rgba;
    };

    struct NLS_UI_API UIFontAtlasBakedAsset
    {
        uint32_t version = 1u;
        uint16_t samplingPixelSize = 16u;
        bool sdf = false;
        uint32_t pageWidth = 0u;
        uint32_t pageHeight = 0u;
        std::vector<UIFontAtlasBakedGlyph> glyphs;
        std::vector<UIFontAtlasBakedPage> pages;
    };

    /**
     * @brief Serializes the atlas' current glyphs and page pixels.
     * @return Portable bytes (see LoadBaked); empty when the atlas is empty.
     * @note Takes the atlas lock and copies pixels, so it is safe to call
     *       while another thread rasterizes.
     */
    [[nodiscard]] NLS_UI_API std::vector<uint8_t> SerializeBakedUIFontAtlas(const UIFontAtlas& atlas);

    /**
     * @brief Loads a baked atlas, replacing the atlas' pages and glyphs.
     * @param data Bytes produced by SerializeBakedUIFontAtlas.
     * @return False for a truncated or unsupported payload.
     * @note The atlas keeps its current face data; a baked atlas needs none.
     */
    NLS_UI_API bool LoadBakedUIFontAtlas(UIFontAtlas& atlas, const uint8_t* data, size_t byteCount);

    /**
     * @brief Merges a baked atlas into the atlas under one font asset id.
     * @param atlas Atlas receiving the baked pages.
     * @param fontAssetId Face id the baked glyphs are registered under, so a
     *        shared atlas can hold several baked faces at once.
     * @param data Bytes produced by SerializeBakedUIFontAtlas.
     * @param byteCount Payload length.
     * @return False for a truncated payload or a bad magic.
     * @note Existing pages and faces are preserved; baked pages get fresh
     *       indices and their glyphs are remapped onto them.
     */
    NLS_UI_API bool LoadBakedUIFontAtlasIntoFace(
        UIFontAtlas& atlas,
        uint64_t fontAssetId,
        const uint8_t* data,
        size_t byteCount);

    /** @brief Whether a payload starts with the baked-atlas magic. */
    [[nodiscard]] NLS_UI_API bool IsBakedUIFontAtlasPayload(const uint8_t* data, size_t byteCount);

    // Host-installed face source. The provider receives a stable font asset id
    // (allocated by IUIDocumentResourceResolver) and fills bytes with the TTF
    // payload. Returning false keeps the face unavailable and the atlas uses
    // the default face (or tofu) until the face is invalidated.
    using UIFontFaceProvider = std::function<bool(uint64_t fontAssetId, std::vector<uint8_t>& bytes)>;
    NLS_UI_API void SetUIFontFaceProvider(UIFontFaceProvider provider);
    NLS_UI_API void ClearUIFontFaceProvider();

    // Process-wide atlas for producers that do not own one (the document paint
    // path, for example). The font is loaded lazily from the engine font asset.
    NLS_UI_API UIFontAtlas& GetSharedUIFontAtlas();
    NLS_UI_API void SetSharedUIFontAtlasFontPath(std::filesystem::path fontPath);

    // Installs a host-provided fallback-face finder. The UI library cannot look
    // at the OS font directory itself (it links no platform module), so the
    // Editor and Game hosts install one that resolves a system CJK font.
    // A finder returns the ordered OS fallback faces a host wants installed
    // (a CJK face, then a symbol/emoji face, for example). Duplicates are
    // skipped when the chain is built.
    using UIFallbackFontFinder = std::function<std::vector<std::filesystem::path>()>;
    NLS_UI_API void SetUIFallbackFontFinder(UIFallbackFontFinder finder);

    /**
     * @brief Rasterizes a host's expected glyph set into the shared atlas.
     * @param utf8 Characters the host expects to show early (editor chrome).
     * @param pixelSize Requested size; with SDF enabled the sampling size is
     *        used instead, so one call covers every display size.
     * @return Number of glyphs ensured.
     * @note Optional: the plan enables startup prewarming only when measured
     *       first-frame hitches justify it. It never blocks on GPU upload.
     */
    NLS_UI_API uint32_t PrewarmSharedUIFontAtlas(std::string_view utf8, uint16_t pixelSize = 16u);
    /**
     * @brief Loads the fallback face from the installed finder, if any.
     * @return True when a fallback face is available afterwards.
     * @note Safe to call repeatedly; the finder runs only while no fallback
     *       face is loaded.
     */
    NLS_UI_API bool EnsureSharedUIFallbackFont();

// Stacks a page-local UV onto the shared atlas image: page i occupies rows
// [offset(i), offset(i)+height). Glyph UVs are page-relative, so any consumer
// sampling the stacked image must map through here. It lives with the atlas
// rather than in the RHI uploader because the text shaper needs it too.
[[nodiscard]] NLS_UI_API std::array<float, 2> MapUIFontAtlasPageUv(
    const UIFontAtlas& atlas,
    uint32_t pageIndex,
    float pageU,
    float pageV);
}
