#pragma once

#include "RenderDef.h"
#include "UI/Rendering/UiDrawDataSnapshot.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Text/UIFontAtlas.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace NLS::Render
{
    class RHITexture;
    class RHITextureView;
}

namespace NLS::Render
{
    class Driver;
}

namespace NLS::Render
{
    // UIFontAtlas is the shared core type now, not a Render forward declaration.
    using UIFontAtlas = NLS::UI::UIFontAtlas;
    using NLS::UI::UiTextureId;

    // Atlas pages are stacked vertically into one RGBA8 image: page i occupies the
    // rows [offset(i), offset(i) + page.height). Glyph UVs are page-relative, so a
    // consumer that samples the stacked image must map them through
    // MapUIFontAtlasPageUv.
    struct NLS_RENDER_API UIFontAtlasImage
    {
        uint32_t width = 0u;
        uint32_t height = 0u;
        uint32_t pageCount = 0u;
        std::vector<uint8_t> rgba;
    };

    NLS_RENDER_API UIFontAtlasImage BuildUIFontAtlasImage(const UIFontAtlas& atlas);

    /**
     * @brief Decides whether a Pump that found changed pixels may start its
     *        upload now or should wait for the generation to settle.
     * @note Hosts pump before each window paints, so at startup glyphs keep
     *       arriving between pumps; deferring until the generation is stable
     *       uploads the burst once, and the deferral cap bounds the delay
     *       when glyphs never settle.
     */
    struct UIFontAtlasUploadCoalescer final
    {
        static constexpr uint32_t kMaxConsecutiveDeferrals = 2u;

        uint64_t lastObservedGeneration = 0u;
        uint32_t consecutiveDeferrals = 0u;
        bool hasObservedGeneration = false;

        /**
         * @brief Records a changed generation and decides deferral.
         * @param generation Generation observed by this Pump.
         * @return True when the upload should be deferred to a later Pump.
         */
        bool ShouldDeferUpload(const uint64_t generation)
        {
            const bool generationMoved =
                !hasObservedGeneration || generation != lastObservedGeneration;
            lastObservedGeneration = generation;
            hasObservedGeneration = true;
            if (!generationMoved)
            {
                consecutiveDeferrals = 0u;
                return false;
            }
            if (consecutiveDeferrals >= kMaxConsecutiveDeferrals)
            {
                consecutiveDeferrals = 0u;
                return false;
            }
            ++consecutiveDeferrals;
            return true;
        }

        /**
         * @brief Anchors the observed generation as settled.
         * @param generation Generation to anchor at.
         */
        void Reset(const uint64_t generation)
        {
            lastObservedGeneration = generation;
            consecutiveDeferrals = 0u;
            hasObservedGeneration = true;
        }
    };

    // Uploads changed atlas pages and registers the result as a UI texture, then
    // publishes it through SetUiFontAtlasTextureId so glyph quads sample real
    // pixels. The upload itself runs on the render thread, so Pump() reports ready
    // a frame or two after the atlas changed. While the content generation is
    // still moving between pumps (startup glyph bursts), Pump defers starting
    // the upload so the burst lands in one upload, and sibling instances adopt
    // each other's published texture instead of re-uploading the whole atlas.
    class NLS_RENDER_API UIFontAtlasUploader final
    {
    public:
        // Takes a mutable atlas so the first pump can pre-warm the default glyph
        // set; otherwise a text-only document never rasterizes anything and the
        // atlas would stay empty while text waits for a texture to sample.
        bool Pump(NLS::Render::Driver& driver, UIFontAtlas& atlas);
        /**
         * @brief Issues this frame's upload without deferral, so the frame's
         *        commands can carry it.
         * @param driver Driver accepting the upload request.
         * @param atlas Atlas whose current generation should be uploaded.
         * @return Whether a texture id is registered (old or new); callers
         *         publish with it either way.
         * @note Does not block. A region copy is recorded before the same
         *       frame's draw and keeps the texture identity. A full upload
         *       registers a new texture the next Pump consumes, so its glyphs
         *       appear a frame later until per-page textures land.
         */
        bool Flush(NLS::Render::Driver& driver, UIFontAtlas& atlas);
        void Release(NLS::Render::Driver& driver);

        [[nodiscard]] UiTextureId GetTextureId() const { return m_textureId; }
        /** @brief Number of full-atlas upload requests issued. */
        [[nodiscard]] uint64_t GetFullUploadCount() const { return m_fullUploadCount; }
        /** @brief Number of atlas region upload requests issued. */
        [[nodiscard]] uint64_t GetRegionUploadCount() const { return m_regionUploadCount; }
        /** @brief Payload bytes of all issued upload requests. */
        [[nodiscard]] uint64_t GetUploadedByteCount() const { return m_uploadedByteCount; }
        [[nodiscard]] uint32_t GetWidth() const { return m_width; }
        [[nodiscard]] uint32_t GetHeight() const { return m_height; }
        [[nodiscard]] uint64_t GetReadyGeneration() const { return m_readyGeneration; }
        [[nodiscard]] bool IsUploadPending() const { return m_requestId != 0u; }
        // Coverage of the image that the sampled texture actually holds. Diagnostics
        // use it to answer "does the texture contain ink where the geometry samples",
        // which is the difference between correct pixels and invisible glyphs.
        [[nodiscard]] bool HasUploadedCoverage() const { return m_uploadedCoverageWidth != 0u; }
        [[nodiscard]] uint32_t GetUploadedCoverageWidth() const { return m_uploadedCoverageWidth; }
        [[nodiscard]] uint32_t GetUploadedCoverageHeight() const { return m_uploadedCoverageHeight; }
        [[nodiscard]] uint8_t SampleUploadedCoverage(uint32_t x, uint32_t y) const;
        // Forces the next pump to upload the atlas again. Used when the sampled
        // texture is proven not to match the atlas the geometry was built from.
        void InvalidateUploadedGeneration()
        {
            m_readyGeneration = 0u;
            m_retryCooldownFrames = 0u;
        }

    private:
        // Adopts the texture another uploader instance already published for
        // this atlas/driver, and publishes this instance's completed uploads
        // for siblings. Hosts keep one uploader per window all pumping the
        // shared atlas; without this every instance pays its own first full
        // upload and region uploads land on divergent texture bases.
        bool AdoptSharedUploadedAtlas(NLS::Render::Driver& driver, UIFontAtlas& atlas);
        void PublishSharedUploadedAtlas(
            const NLS::Render::Driver& driver,
            const UIFontAtlas& atlas,
            bool uploadedFullCoverage);

        UIFontAtlasUploadCoalescer m_uploadCoalescer;
        bool m_prewarmed = false;
        bool m_usesAtlasPage = false;
        // Region uploads stay opt-in until the per-page texture path is validated end to end.
        bool m_regionUploadsEnabled = true;
        bool m_requestIsRegion = false;
        uint32_t m_requestAtlasPageSize = 0u;
        uint64_t m_requestId = 0u;
        // Frames the in-flight request has been waiting for its result. A request
        // whose result never arrives would otherwise pin the atlas to stale pixels
        // forever, because no further upload is ever started.
        uint32_t m_requestAgeFrames = 0u;
        // Backs off after a rejected or failed upload so a broken path cannot
        // allocate a multi-megabyte atlas image every frame.
        uint32_t m_retryCooldownFrames = 0u;
        uint64_t m_requestedGeneration = 0u;
        uint64_t m_readyGeneration = 0u;
        uint64_t m_fullUploadCount = 0u;
        uint64_t m_regionUploadCount = 0u;
        uint64_t m_uploadedByteCount = 0u;
        uint32_t m_width = 0u;
        uint32_t m_height = 0u;
        UiTextureId m_textureId {};
        std::shared_ptr<RHITexture> m_texture;
        std::shared_ptr<RHITextureView> m_textureView;
        // Coverage of the last successfully uploaded image, and of the request that
        // is currently in flight (published only once that upload succeeds).
        std::vector<uint8_t> m_uploadedCoverage;
        uint32_t m_uploadedCoverageWidth = 0u;
        uint32_t m_uploadedCoverageHeight = 0u;
        std::vector<uint8_t> m_pendingCoverage;
        uint32_t m_pendingCoverageWidth = 0u;
        uint32_t m_pendingCoverageHeight = 0u;
    };
}
