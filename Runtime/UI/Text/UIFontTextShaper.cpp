#include "UI/Text/UIFontTextShaper.h"

#include "UI/Text/TextLayoutEngine.h"
#include "UI/Text/UIFontAtlas.h"
#include "UI/Rendering/UiDrawDataSnapshot.h"
#include "UI/Rendering/UIRenderKey.h"
// MeasureTextWidth and ElideToWidth are declared here; the shaper is where the atlas they
// measure is already in hand.
#include "UI/Text/UITextMeasure.h"
#include "UI/Text/UITextUnicode.h"

#include <algorithm>
#include <vector>

namespace NLS::UI
{
namespace
{
// A zero font asset id means "engine default font". The atlas keys glyphs by a
// non-zero id, so default text maps onto this stable slot.
constexpr uint64_t kDefaultUiFontAssetId = 1u;

struct UiFontAtlasTextureBinding
{
    uint64_t textureId = 0u;
    uint32_t generation = 0u;
};

UiFontAtlasTextureBinding& FontAtlasTextureBinding()
{
    static UiFontAtlasTextureBinding binding;
    return binding;
}

bool DecodeNextCodepoint(const std::string_view text, size_t& offset, uint32_t& codepoint)
{
    if (offset >= text.size())
        return false;

    const auto lead = static_cast<uint8_t>(text[offset++]);
    if (lead < 0x80u)
    {
        codepoint = lead;
        return true;
    }

    uint32_t continuationCount = 0u;
    uint32_t value = 0u;
    if ((lead & 0xe0u) == 0xc0u)
    {
        continuationCount = 1u;
        value = lead & 0x1fu;
    }
    else if ((lead & 0xf0u) == 0xe0u)
    {
        continuationCount = 2u;
        value = lead & 0x0fu;
    }
    else if ((lead & 0xf8u) == 0xf0u)
    {
        continuationCount = 3u;
        value = lead & 0x07u;
    }
    else
    {
        codepoint = 0xfffdu;
        return false;
    }

    if (offset + continuationCount > text.size())
    {
        offset = text.size();
        codepoint = 0xfffdu;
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
        value = (value << 6u) | (next & 0x3fu);
    }

    codepoint = value;
    return true;
}
}

uint32_t AppendTextQuadGeometry(
    UIDrawSnapshot& snapshot,
    UIFontAtlas& atlas,
    const uint64_t frameId,
    const bool fontAvailable)
{
    size_t firstPending = 0u;
    while (firstPending < snapshot.textRuns.size())
    {
        const auto& run = snapshot.textRuns[firstPending];
        if (!run.geometryEmitted && !run.text.empty())
            break;
        ++firstPending;
    }
    if (firstPending == snapshot.textRuns.size())
        return 0u;

    // One paint pass rasterizes many glyphs; fold them into a single content
    // generation step so an uploader pumped between windows does not treat
    // every glyph batch as a new whole-atlas upload generation.
    const UIFontAtlasGenerationBatch generationBatch(atlas);

    const auto binding = FontAtlasTextureBinding();
    // Decided after the populate pass: a snapshot that rasterizes its first
    // glyphs also brings up the page their quads will sample.
    bool emitGeometry = false;

    uint32_t quadCount = 0u;

    // The fills the snapshot already held before the shaper ran. A run's `batchAnchor` is the number of batches that
    // existed when the run was recorded, so it indexes into exactly this prefix. The glyph batches produced below are
    // woven back into that prefix afterwards: text has to paint with the element that owns it, not above every fill
    // produced later in the frame.
    const size_t originalBatchCount = snapshot.batches.size();
    struct GlyphBatchPlacement
    {
        uint32_t anchor = 0u;
        size_t batchIndex = 0u;
    };
    std::vector<GlyphBatchPlacement> glyphPlacements;
    glyphPlacements.reserve((snapshot.textRuns.size() - firstPending) * 4u);

    const auto runPixelSize = [](const UIDrawTextRun& run) -> uint16_t
    {
        return run.fontPixelSize != 0u
            ? run.fontPixelSize
            : static_cast<uint16_t>((std::max)(1.0f, run.fontSize));
    };
    const auto runFontAssetId = [](const UIDrawTextRun& run) -> uint64_t
    {
        return run.fontAssetId != 0u ? run.fontAssetId : kDefaultUiFontAssetId;
    };

    // Populate phase (batched, before any quad is emitted): collect every
    // glyph this snapshot needs and rasterize the missing ones in a single
    // pass, so the upload flush after this shaper call publishes one
    // complete atlas instead of chasing per-run cohorts. Measuring below
    // stays metrics-only; emission reads the populated cache.
    {
        std::vector<UIFontGlyphKey> missingGlyphs;
        for (size_t runIndex = firstPending; runIndex < snapshot.textRuns.size(); ++runIndex)
        {
            const auto& run = snapshot.textRuns[runIndex];
            if (run.geometryEmitted || run.text.empty())
                continue;
            const uint64_t fontAssetId = runFontAssetId(run);
            const uint16_t pixelSize = runPixelSize(run);
            size_t offset = 0u;
            while (offset < run.text.size())
            {
                uint32_t codepoint = 0xfffdu;
                if (!DecodeNextCodepoint(run.text, offset, codepoint))
                    codepoint = 0xfffdu;
                if (codepoint == 0x0au || codepoint == 0x0du)
                    continue;
                const UIFontGlyphKey key { fontAssetId, codepoint, pixelSize };
                if (!atlas.Find(key).has_value())
                    missingGlyphs.push_back(key);
            }
        }
        std::sort(
            missingGlyphs.begin(),
            missingGlyphs.end(),
            [](const UIFontGlyphKey& lhs, const UIFontGlyphKey& rhs)
            {
                if (lhs.fontAssetId != rhs.fontAssetId)
                    return lhs.fontAssetId < rhs.fontAssetId;
                if (lhs.codepoint != rhs.codepoint)
                    return lhs.codepoint < rhs.codepoint;
                return lhs.pixelSize < rhs.pixelSize;
            });
        missingGlyphs.erase(
            std::unique(missingGlyphs.begin(), missingGlyphs.end()),
            missingGlyphs.end());
        for (const auto& key : missingGlyphs)
        {
            UIFontGlyph populated;
            (void)atlas.EnsureGlyph(key, frameId, populated, fontAvailable);
        }
    }
    emitGeometry = !atlas.GetPages().empty();

    for (size_t runIndex = firstPending; runIndex < snapshot.textRuns.size(); ++runIndex)
    {
        const UIDrawTextRun& run = snapshot.textRuns[runIndex];
        if (run.geometryEmitted || run.text.empty())
            continue;

        // Glyph quads are produced after the tree walk, so the snapshot's current mask stack no longer belongs to
        // this run. Restoring the run's stack before the Add* calls is what keeps deferred text inside the mask that
        // recorded it.
        snapshot.currentMaskStackIndex = run.maskStackIndex;

        const uint16_t pixelSize = runPixelSize(run);
        const uint64_t fontAssetId = runFontAssetId(run);
        // SDF glyphs are rasterized once at the sampling size; every requested
        // size scales those metrics instead of rasterizing its own cohort.
        const float glyphScale = atlas.IsSdfEnabled()
            ? static_cast<float>(pixelSize) /
                static_cast<float>((std::max)(1u, atlas.GetSdfSamplingPixelSize()))
            : 1.0f;
        // The advance the shaper itself uses between lines. Kept in one place so the layout and the glyph placement
        // cannot disagree about where the second line goes.
        const float lineHeight = static_cast<float>(pixelSize) * 1.35f + run.paragraphSpacing;

        // Measuring reads face metrics only: word wrapping works on the
        // first frame over unseen text without rasterizing it (the populate
        // pass above already rasterized this run's glyphs, and MeasureGlyph
        // returns the same advance EnsureGlyph would report).
        const auto measureRun = [&](const std::string_view value) -> float
        {
            float total = 0.0f;
            size_t measureOffset = 0u;
            while (measureOffset < value.size())
            {
                uint32_t codepoint = 0xfffdu;
                if (!DecodeNextCodepoint(value, measureOffset, codepoint))
                    codepoint = 0xfffdu;
                if (codepoint == 0x0au || codepoint == 0x0du)
                    continue;
                UIFontGlyph measured;
                if (!atlas.MeasureGlyph({ fontAssetId, codepoint, pixelSize }, fontAvailable, measured))
                    return 0.0f;
                total += measured.advance * glyphScale;
            }
            return total;
        };

        const UITextWrapMode wrapMode =
            run.noWrap ? UITextWrapMode::None : UITextWrapMode::Word;
        // A height of zero means "no limit"; a positive height truncates after the first line, which the layout
        // engine guarantees is always emitted even when the cell is shorter than the line advance.
        const UITextLayout textLayout = TextLayoutEngine().Layout(
            run.text, run.width, run.height, wrapMode, pixelSize, lineHeight, measureRun);

        const size_t runBatchBegin = snapshot.batches.size();
        size_t lineIndex = 0u;
        // A run can emit several batches per glyph (shadow, outline, the face and a synthetic bold pass). Each gets
        // its own stable ordinal so an unchanged glyph keeps the same retained-renderer key.
        uint64_t glyphBatchOrdinal = 0u;
        for (const auto& line : textLayout.lines)
        {
            // The baseline starts an ascent below the run's top and advances by the shaper's own line height, which
            // is the same arithmetic the pre-layout shaper used when it wrapped a glyph at the box edge.
            const float baseline = run.y + static_cast<float>(pixelSize) +
                static_cast<float>(lineIndex) * lineHeight;
            float penX = run.x;

            size_t offset = line.beginByte;
            while (offset < line.endByte)
            {
                // The span a glyph belongs to is decided by where the glyph starts, and decoding advances `offset`
                // past it. Keeping the start is what stops a character from taking the colour of the span it has
                // already left.
                const size_t glyphStart = offset;
                uint32_t codepoint = 0xfffdu;
                if (!DecodeNextCodepoint(run.text, offset, codepoint))
                    codepoint = 0xfffdu;

                if (codepoint == 0x0au || codepoint == 0x0du)
                    continue;

                UIFontGlyph glyph;
                if (!atlas.EnsureGlyph({ fontAssetId, codepoint, pixelSize }, frameId, glyph, fontAvailable))
                    continue;

                // Sampling-size metrics scaled to the requested size.
                const float glyphWidth = glyph.width * glyphScale;
                const float glyphHeight = glyph.height * glyphScale;
                const float bearingX = glyph.bearingX * glyphScale;
                const float bearingY = glyph.bearingY * glyphScale;
                if (emitGeometry && glyphWidth > 0.0f && glyphHeight > 0.0f)
                {
                    const size_t glyphBatchBegin = snapshot.batches.size();
                    const float left = penX + bearingX;
                    const float top = baseline - bearingY;
                    // The glyph names its own page texture, so its UVs stay page-relative.
                    const auto topLeft = std::array<float, 2>{ glyph.uv[0], glyph.uv[1] };
                    const auto bottomRight = std::array<float, 2>{ glyph.uv[2], glyph.uv[3] };
                    const uint64_t glyphTextureId = MakeUiFontAtlasTextureId(glyph.pageIndex);
                    if (run.shadowColor.a > 0.0f)
                    {
                        const float blur = run.shadowBlur;
                        static constexpr float blurOffsets[4][2] = {
                            { -1.0f, 0.0f }, { 1.0f, 0.0f }, { 0.0f, -1.0f }, { 0.0f, 1.0f }
                        };
                        const int samples = blur > 0.0f ? 5 : 1;
                        for (int sample = 0; sample < samples; ++sample)
                        {
                            const float offsetX = run.shadowOffset.x +
                                (sample > 0 ? blurOffsets[sample - 1][0] * blur : 0.0f);
                            const float offsetY = run.shadowOffset.y +
                                (sample > 0 ? blurOffsets[sample - 1][1] * blur : 0.0f);
                            snapshot.AddTexturedQuad(
                                left + offsetX, top + offsetY,
                                left + glyphWidth + offsetX, top + glyphHeight + offsetY,
                                topLeft, bottomRight,
                                { run.shadowColor.r, run.shadowColor.g, run.shadowColor.b,
                                    sample > 0 ? run.shadowColor.a * 0.25f : run.shadowColor.a },
                                run.clipIndex, glyphTextureId, run.sortKey);
                            snapshot.batches.back().textureGeneration = binding.generation;
                        }
                    }

                    if (run.outlineWidth > 0.0f && run.outlineColor.a > 0.0f)
                    {
                        const float w = run.outlineWidth;
                        static constexpr float offsets[8][2] = {
                            { -1.0f, -1.0f }, { 0.0f, -1.0f }, { 1.0f, -1.0f },
                            { -1.0f, 0.0f }, { 1.0f, 0.0f },
                            { -1.0f, 1.0f }, { 0.0f, 1.0f }, { 1.0f, 1.0f }
                        };
                        for (const auto& offset : offsets)
                        {
                            snapshot.AddTexturedQuad(
                                left + offset[0] * w, top + offset[1] * w,
                                left + glyphWidth + offset[0] * w,
                                top + glyphHeight + offset[1] * w,
                                topLeft, bottomRight,
                                { run.outlineColor.r, run.outlineColor.g, run.outlineColor.b, run.outlineColor.a },
                                run.clipIndex, glyphTextureId, run.sortKey);
                            snapshot.batches.back().textureGeneration = binding.generation;
                        }
                    }

                    const size_t glyphFirstVertex = snapshot.vertices.size();
                    snapshot.AddTexturedQuad(
                        left,
                        top,
                        left + glyphWidth,
                        top + glyphHeight,
                        topLeft,
                        bottomRight,
                        // A spanned run colours each part by where the character starts. The last span whose offset is
                        // at or before this character wins, which is the same rule the producer used to build the
                        // boundaries, so a glyph cannot take the colour of a span it has already left.
                        run.colorSpans.empty()
                            ? run.color
                            : [&run, &glyphStart]() -> const std::array<float, 4>&
                              {
                                  const std::array<float, 4>* chosen = &run.colorSpans.front().second;
                                  for (const auto& span : run.colorSpans)
                                  {
                                      if (span.first > glyphStart)
                                          break;
                                      chosen = &span.second;
                                  }
                                  return *chosen;
                              }(),
                        run.clipIndex,
                        // Font glyph batches are addressed by the atlas sentinel, not the
                        // current registry id. The atlas texture is re-created on growth;
                        // a stored registry id would go stale and the command would be
                        // dropped the moment the atlas changes.
                        glyphTextureId,
                        run.sortKey);
                    snapshot.batches.back().textureGeneration = binding.generation;
                    if (run.fontStyle == UIFontStyle::Bold || run.fontStyle == UIFontStyle::BoldItalic)
                    {
                        snapshot.AddTexturedQuad(left + 0.8f, top,
                            left + glyphWidth + 0.8f, top + glyphHeight,
                            topLeft, bottomRight,
                            { run.color[0], run.color[1], run.color[2], run.color[3] },
                            run.clipIndex, glyphTextureId, run.sortKey);
                        snapshot.batches.back().textureGeneration = binding.generation;
                    }
                    if (run.fontStyle == UIFontStyle::Italic || run.fontStyle == UIFontStyle::BoldItalic)
                    {
                        const float slant = 0.2f;
                        for (size_t vertex = glyphFirstVertex; vertex < snapshot.vertices.size(); ++vertex)
                        {
                            auto& position = snapshot.vertices[vertex].position;
                            position[0] += slant * (baseline - position[1]);
                        }
                    }
                    if (run.hasTransform)
                    {
                        for (size_t vertex = glyphFirstVertex;
                            vertex < glyphFirstVertex + 4u && vertex < snapshot.vertices.size(); ++vertex)
                        {
                            auto& position = snapshot.vertices[vertex].position;
                            const NLS::Maths::Vector2 mapped =
                                run.transform.Apply({ position[0], position[1] });
                            position[0] = mapped.x;
                            position[1] = mapped.y;
                        }
                    }

                    if (run.renderKey != 0u)
                    {
                        for (size_t batchIndex = glyphBatchBegin; batchIndex < snapshot.batches.size(); ++batchIndex)
                        {
                            snapshot.batches[batchIndex].renderKey = MixUIRenderKey(
                                MixUIRenderKey(run.renderKey, runIndex), glyphBatchOrdinal++);
                        }
                    }

                    ++quadCount;
                }

                // The advance is a sampling-size metric too; using the raw value
                // while the quad is scaled widened every gap between glyphs.
                penX += glyph.advance * glyphScale;
            }

            ++lineIndex;
        }

        // Everything this run added belongs at the position its anchor names. Ordering is restored after the whole
        // tree has been shaped, because only then are all the later fills present.
        const uint32_t anchor = static_cast<uint32_t>(
            (std::min)(static_cast<size_t>(run.batchAnchor), originalBatchCount));
        for (size_t batchIndex = runBatchBegin; batchIndex < snapshot.batches.size(); ++batchIndex)
            glyphPlacements.push_back({ anchor, batchIndex });

        // A run that has had its geometry produced must not be expanded again if the panel appends text in a second
        // pass -- otherwise a label that is shaped twice draws twice. Runs whose atlas texture is not bound yet stay
        // unmarked, so a later pass in the same frame can still produce their glyphs once the texture exists.
        if (emitGeometry)
            snapshot.textRuns[runIndex].geometryEmitted = true;
    }

    // A text-only snapshot emitted all its runs after every fill, so the glyph batches are already at the end and the
    // stream is in the right order. Skipping the rebuild here avoids copying the batch list on the common case of a
    // document made only of labels.
    const bool allGlyphsAtEnd = std::all_of(glyphPlacements.begin(), glyphPlacements.end(),
        [originalBatchCount](const GlyphBatchPlacement& placement)
        {
            return placement.anchor == originalBatchCount;
        });

    if (!glyphPlacements.empty() && !allGlyphsAtEnd)
    {
        // Rebuild the batch order rather than moving batches around in place.
        //
        // Each original fill keeps its own index as its key; each glyph batch is keyed by the run's anchor, which
        // places it after every fill emitted before that run and before the fills emitted after it. Both lists are
        // already ordered -- fills by index, glyph batches by creation order because runs are emitted in build order
        // and their anchors do not decrease -- so this is a linear merge, not a sort. A glyph batch wins the tie at
        // an anchor because the text run was emitted before the fill that followed it. Within one run the created
        // order is kept: shadow, outline, face, synthesis.
        std::vector<UIDrawBatch> reordered;
        reordered.reserve(snapshot.batches.size());
        size_t fillIndex = 0u;
        size_t glyphIndex = 0u;
        while (fillIndex < originalBatchCount || glyphIndex < glyphPlacements.size())
        {
            bool takeGlyph = false;
            if (fillIndex >= originalBatchCount)
            {
                takeGlyph = true;
            }
            else if (glyphIndex < glyphPlacements.size())
            {
                const uint32_t glyphAnchor = glyphPlacements[glyphIndex].anchor;
                const uint32_t fillAnchor = static_cast<uint32_t>(fillIndex);
                takeGlyph = glyphAnchor <= fillAnchor;
            }

            if (takeGlyph)
            {
                reordered.push_back(std::move(snapshot.batches[glyphPlacements[glyphIndex].batchIndex]));
                ++glyphIndex;
            }
            else
            {
                reordered.push_back(std::move(snapshot.batches[fillIndex]));
                ++fillIndex;
            }
        }
        snapshot.batches = std::move(reordered);
    }

    return quadCount;
}

uint32_t AppendTextQuadGeometry(UIDrawSnapshot& snapshot, const uint64_t frameId)
{
    return AppendTextQuadGeometry(snapshot, GetSharedUIFontAtlas(), frameId, true);
}

void SetUiFontAtlasTextureId(const uint64_t textureId, const uint32_t generation)
{
    auto& binding = FontAtlasTextureBinding();
    binding.textureId = textureId;
    binding.generation = textureId == 0u ? 0u : (generation == 0u ? 1u : generation);
}

void ClearUiFontAtlasTextureId()
{
    SetUiFontAtlasTextureId(0u, 0u);
}

bool HasUiFontAtlasTextureId()
{
    return FontAtlasTextureBinding().textureId != 0u;
}

uint64_t GetUiFontAtlasTextureId()
{
    return FontAtlasTextureBinding().textureId;
}

uint32_t GetUiFontAtlasTextureGeneration()
{
    return FontAtlasTextureBinding().generation;
}

namespace
{
    // The font identity the shaper uses for a run that names none.
    constexpr uint64_t kMeasureFontAssetId = 1u;

    // The advance one codepoint occupies at the requested display size.
    //
    // A rasterized (or baked) glyph is the fastest answer and the only one a baked atlas
    // has: a shipped game ships no face to measure from. When the atlas does hold a face but
    // has not rasterized the glyph yet -- the first frame a host paints -- the face's own
    // metrics are used instead. MeasureGlyph reports exactly the advance EnsureGlyph would
    // rasterize without allocating a cell or advancing the atlas generation, so measuring
    // still cannot change what the next measurement returns.
    bool TryGetAdvance(UIFontAtlas& atlas, const uint32_t codepoint, const uint16_t pixelSize,
        const bool faceAvailable, float& outAdvance)
    {
        if (const auto cached = atlas.Find({ kMeasureFontAssetId, codepoint, pixelSize });
            cached.has_value())
        {
            outAdvance = cached->advance;
            return true;
        }

        // SDF stores one sampling-size entry per codepoint, so the cached lookup above misses
        // every display size but the sampling one. The stored advance is in sampling pixels.
        float glyphScale = 1.0f;
        if (atlas.IsSdfEnabled())
        {
            const uint32_t samplingSize = (std::max)(1u, atlas.GetSdfSamplingPixelSize());
            glyphScale = static_cast<float>(pixelSize) / static_cast<float>(samplingSize);
            if (const auto cached = atlas.Find({ kMeasureFontAssetId, codepoint,
                    static_cast<uint16_t>((std::min)(samplingSize, 0xffffu)) });
                cached.has_value())
            {
                outAdvance = cached->advance * glyphScale;
                return true;
            }
        }

        // Without a face there are no metrics to read. Reporting failure keeps "no font
        // available" distinct from a face that simply has not rasterized the string yet.
        if (!faceAvailable)
            return false;

        UIFontGlyph measured;
        if (!atlas.MeasureGlyph({ kMeasureFontAssetId, codepoint, pixelSize }, true, measured))
            return false;
        outAdvance = measured.advance * glyphScale;
        return true;
    }

    // Sums the advances of every glyph the string needs.
    //
    // MeasureTextWidth could return a partial sum instead, but a partial width is worse than no
    // width: a caller eliding to it would cut the string to fit a measurement that describes a
    // prefix of itself. Zero is an honest "not known yet" and callers already treat it that way.
    bool TrySumAdvances(const std::string_view text, const uint16_t pixelSize, float& outWidth)
    {
        auto& atlas = GetSharedUIFontAtlas();
        const bool faceAvailable = atlas.HasFace(kMeasureFontAssetId);
        float total = 0.0f;
        size_t offset = 0u;
        while (offset < text.size())
        {
            uint32_t codepoint = 0xfffdu;
            if (!DecodeNextCodepoint(text, offset, codepoint))
                codepoint = 0xfffdu;

            if (codepoint == 0x0au || codepoint == 0x0du)
                continue;

            float advance = 0.0f;
            if (!TryGetAdvance(atlas, codepoint, pixelSize, faceAvailable, advance))
            {
                outWidth = 0.0f;
                return false;
            }
            total += advance;
        }
        outWidth = total;
        return true;
    }
} // namespace

float MeasureTextWidth(const std::string_view utf8, const uint16_t pixelSize)
{
    float width = 0.0f;
    if (!TrySumAdvances(utf8, pixelSize == 0u ? 16u : pixelSize, width))
        return 0.0f;
    return width;
}

std::string ElideToWidthAt(
    const std::string& text,
    const float width,
    const UITextEllipsisPosition position,
    const uint16_t pixelSize)
{
    if (position == UITextEllipsisPosition::End)
        return ElideToWidth(text, width, pixelSize);
    if (text.empty() || width <= 0.0f)
        return {};
    const float ellipsisWidth = MeasureTextWidth(kElideEllipsis, pixelSize);
    if (ellipsisWidth > width)
        return {};
    const auto clusters = SegmentTextClusters(text);
    if (clusters.empty())
        return {};
    if (position == UITextEllipsisPosition::Start)
    {
        for (size_t index = clusters.size(); index > 0u; --index)
        {
            const std::string suffix = text.substr(clusters[index - 1u].startByte);
            if (ellipsisWidth + MeasureTextWidth(suffix, pixelSize) <= width)
                return std::string(kElideEllipsis) + suffix;
        }
        return kElideEllipsis;
    }
    const std::string prefix = ElideToWidth(text, width * 0.5f, pixelSize);
    if (prefix.empty())
        return kElideEllipsis;
    for (size_t index = clusters.size(); index > 0u; --index)
    {
        const std::string suffix = text.substr(clusters[index - 1u].startByte);
        if (MeasureTextWidth(prefix, pixelSize) + ellipsisWidth +
            MeasureTextWidth(suffix, pixelSize) <= width)
            return prefix + kElideEllipsis + suffix;
    }
    return prefix + kElideEllipsis;
}

std::string ElideToWidth(const std::string& text, const float width, const uint16_t pixelSize)
{
    if (width <= 0.0f || text.empty())
        return {};

    const uint16_t size = pixelSize == 0u ? 16u : pixelSize;

    float fullWidth = 0.0f;
    if (TrySumAdvances(text, size, fullWidth) && fullWidth <= width)
        return text;

    const float ellipsisWidth = MeasureTextWidth(kElideEllipsis, size);
    if (ellipsisWidth <= 0.0f || ellipsisWidth > width)
        return {};

    // The widest prefix whose own width plus the ellipsis still fits. Searching per glyph rather
    // than per character keeps the cut on a UTF-8 boundary for free: the decoder advances past
    // the whole sequence, so a prefix never ends inside one.
    auto& atlas = GetSharedUIFontAtlas();
    const bool faceAvailable = atlas.HasFace(kMeasureFontAssetId);
    const float available = width - ellipsisWidth;
    size_t bestOffset = 0u;
    float accumulated = 0.0f;
    size_t offset = 0u;
    while (offset < text.size())
    {
        uint32_t codepoint = 0xfffdu;
        if (!DecodeNextCodepoint(text, offset, codepoint))
            codepoint = 0xfffdu;

        if (codepoint == 0x0au || codepoint == 0x0du)
            continue;

        float advance = 0.0f;
        if (!TryGetAdvance(atlas, codepoint, size, faceAvailable, advance))
            break;

        if (accumulated + advance > available)
            break;

        accumulated += advance;
        // Only a glyph that fit moves the cut. A glyph that did not is excluded by leaving the
        // offset where the previous one ended, which is also the last point that cannot split a
        // multi-byte sequence.
        bestOffset = offset;
    }

    if (bestOffset == 0u)
        return std::string(kElideEllipsis);

    return text.substr(0u, bestOffset) + kElideEllipsis;
}
}
