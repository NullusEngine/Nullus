#include "UI/Rendering/UiDrawDataSnapshot.h"
#include "UI/Text/UITextHandle.h"
#include "UI/Text/UITextUnicode.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace NLS::UI
{
namespace
{
    bool DecodeCodepoint(const std::string& text, size_t& offset, uint32_t& codepoint)
    {
        if (offset >= text.size())
            return false;
        const auto lead = static_cast<uint8_t>(text[offset++]);
        if (lead < 0x80u)
        {
            codepoint = lead;
            return true;
        }

        uint32_t continuation = 0u;
        uint32_t value = 0u;
        if ((lead & 0xe0u) == 0xc0u) { continuation = 1u; value = lead & 0x1fu; }
        else if ((lead & 0xf0u) == 0xe0u) { continuation = 2u; value = lead & 0x0fu; }
        else if ((lead & 0xf8u) == 0xf0u) { continuation = 3u; value = lead & 0x07u; }
        else
        {
            codepoint = 0xfffdu;
            return false;
        }

        for (uint32_t index = 0u; index < continuation; ++index)
        {
            if (offset >= text.size())
            {
                codepoint = 0xfffdu;
                return false;
            }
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

UITextHandle::UITextHandle(std::string text)
    : m_text(std::move(text))
{
}

void UITextHandle::SetText(std::string text)
{
    if (m_text == text)
        return;
    m_text = std::move(text);
    Invalidate();
}

void UITextHandle::SetFont(const uint64_t fontAssetId, const uint16_t pixelSize)
{
    if (m_fontAssetId == fontAssetId && m_pixelSize == pixelSize)
        return;
    m_fontAssetId = fontAssetId;
    m_pixelSize = pixelSize;
    Invalidate();
}

void UITextHandle::SetColorSpans(std::vector<UITextColorSpan> spans)
{
    m_colorSpans = std::move(spans);
    Invalidate();
}

void UITextHandle::SetLayoutSettings(UITextLayoutSettings settings)
{
    if (m_settings.wrapWidth == settings.wrapWidth && m_settings.wrap == settings.wrap &&
        m_settings.alignment == settings.alignment && m_settings.wordWrap == settings.wordWrap)
        return;
    m_settings = settings;
    Invalidate();
}

void UITextHandle::Invalidate()
{
    m_dirty = true;
    ++m_version;
}

void UITextHandle::SetLayout(UITextHandleLayout layout)
{
    m_layout = std::move(layout);
    m_dirty = false;
}

uint32_t UITextHandle::AppendGlyphs(UIDrawSnapshot& snapshot, const NLS::Maths::Vector2 origin,
    const NLS::Maths::Color color, const uint32_t clipIndex, const uint64_t sortKey,
    const uint64_t textureId, const uint32_t textureGeneration) const
{
    if (textureId == 0u)
        return 0u;

    uint32_t emitted = 0u;
    for (const auto& placement : m_layout.glyphs)
    {
        const auto& glyph = placement.glyph;
        if (glyph.width <= 0.0f || glyph.height <= 0.0f)
            continue;
        const std::array<float, 2> uvMin{ glyph.uv[0], glyph.uv[1] };
        const std::array<float, 2> uvMax{ glyph.uv[2], glyph.uv[3] };
        snapshot.AddTexturedQuad(
            std::round(origin.x + placement.x),
            std::round(origin.y + placement.y),
            std::round(origin.x + placement.x + glyph.width),
            std::round(origin.y + placement.y + glyph.height),
            uvMin, uvMax, { placement.color.r, placement.color.g, placement.color.b, placement.color.a * color.a },
            clipIndex, MakeUiFontAtlasTextureId(glyph.pageIndex), sortKey, textureGeneration,
            glyph.sdf ? 1.0f : 0.0f);
        ++emitted;
    }
    return emitted;
}
namespace
{
    struct TextToken
    {
        std::string text;
        bool newline = false;
        bool space = false;
        size_t byteOffset = 0u;
    };

    std::vector<TextToken> Tokenize(const std::string& text)
    {
        std::vector<TextToken> tokens;
        size_t offset = 0u;
        while (offset < text.size())
        {
            const size_t start = offset;
            uint32_t codepoint = 0u;
            if (text[offset] == ' ' || text[offset] == '\t')
            {
                while (offset < text.size() && (text[offset] == ' ' || text[offset] == '\t'))
                    ++offset;
                tokens.push_back({ text.substr(start, offset - start), false, true, start });
                continue;
            }
            if (text[offset] == '\n')
            {
                ++offset;
                tokens.push_back({ "\n", true, false, start });
                continue;
            }
            if (text[offset] == '\r')
            {
                ++offset;
                continue;
            }
            while (offset < text.size() && text[offset] != ' ' && text[offset] != '\t' &&
                text[offset] != '\n' && text[offset] != '\r')
            {
                DecodeCodepoint(text, offset, codepoint);
            }
            tokens.push_back({ text.substr(start, offset - start), false, false, start });
        }
        return tokens;
    }

    float AdvanceOf(const UIFontAtlas&, const uint16_t pixelSize, const uint32_t codepoint,
        const UIFontGlyph& glyph)
    {
        if (glyph.advance > 0.0f)
            return glyph.advance;
        return static_cast<float>(pixelSize) * (codepoint == ' ' ? 0.35f : 0.5f);
    }
}

bool UITextGenerator::Generate(UITextHandle& handle, UIFontAtlas& atlas, const uint64_t frameId,
    const bool fontAvailable)
{
    const auto atlasGeneration = atlas.GetContentGeneration();
    if (!handle.IsDirty() && handle.GetLayout().atlasGeneration == atlasGeneration)
        return false;

    const auto settings = handle.GetLayoutSettings();
    // SDF stores one sampling-size glyph per codepoint; the requested size is a
    // scale factor on those metrics.
    const float glyphScale = atlas.IsSdfEnabled()
        ? static_cast<float>(handle.GetPixelSize()) /
            static_cast<float>((std::max)(1u, atlas.GetSdfSamplingPixelSize()))
        : 1.0f;
    const float lineHeight = static_cast<float>(handle.GetPixelSize()) * 1.25f;
    UITextHandleLayout layout;
    layout.atlasGeneration = atlasGeneration;
    layout.lineHeight = lineHeight;

    uint32_t lineStart = 0u;
    float penX = 0.0f;
    float baseline = lineHeight;
    float maximumWidth = 0.0f;

    const auto finalizeLine = [&]()
    {
        UITextHandleLine line;
        line.firstGlyph = lineStart;
        line.glyphCount = static_cast<uint32_t>(layout.glyphs.size()) - lineStart;
        line.width = penX;
        line.baseline = baseline;
        layout.lines.push_back(line);
        maximumWidth = (std::max)(maximumWidth, penX);
    };

    const auto beginNewLine = [&]()
    {
        finalizeLine();
        penX = 0.0f;
        baseline += lineHeight;
        lineStart = static_cast<uint32_t>(layout.glyphs.size());
    };

    const auto ensureGlyph = [&](const uint32_t codepoint, UIFontGlyph& glyph) -> bool
    {
        // Font asset id 0 means "the process default face". The glyph shaper
        // already maps it to face 1; using the raw 0 here made every CJK lookup
        // miss, so the caret and the selection measured fallback half-advances
        // and each paint retried a face that does not exist.
        const uint64_t faceId = handle.GetFontAssetId() != 0u ? handle.GetFontAssetId() : 1u;
        glyph.key = { faceId, codepoint, handle.GetPixelSize() };
        if (!atlas.EnsureGlyph(glyph.key, frameId, glyph, fontAvailable))
        {
            glyph.advance = static_cast<float>(handle.GetPixelSize()) *
                (codepoint == ' ' ? 0.35f : 0.5f);
            glyph.width = glyph.advance;
            glyph.height = static_cast<float>(handle.GetPixelSize());
            return false;
        }
        if (glyphScale != 1.0f)
        {
            glyph.advance *= glyphScale;
            glyph.bearingX *= glyphScale;
            glyph.bearingY *= glyphScale;
            glyph.width *= glyphScale;
            glyph.height *= glyphScale;
        }
        return true;
    };

    const auto colorFor = [&](const uint32_t byteOffset)
    {
        for (const auto& span : handle.GetColorSpans())
        {
            if (byteOffset >= span.startByte && byteOffset < span.endByte)
                return span.color;
        }
        return NLS::Maths::Color{ 1.0f, 1.0f, 1.0f, 1.0f };
    };

    const auto appendGlyph = [&](const uint32_t codepoint, const UIFontGlyph& glyph, const uint32_t byteOffset)
    {
        UITextGlyphPlacement placement;
        placement.glyph = glyph;
        placement.x = penX;
        placement.y = baseline - static_cast<float>(handle.GetPixelSize());
        placement.color = colorFor(byteOffset);
        layout.glyphs.push_back(placement);
        penX += AdvanceOf(atlas, handle.GetPixelSize(), codepoint, glyph);
    };

    const bool wrap = settings.wrap && settings.wrapWidth > 0.0f;
    const auto tokens = Tokenize(handle.GetText());
    for (const auto& token : tokens)
    {
        if (token.newline)
        {
            beginNewLine();
            continue;
        }

        if (token.space)
        {
            size_t offset = 0u;
            uint32_t codepoint = 0u;
            while (offset < token.text.size())
            {
                const size_t start = offset;
                UIFontGlyph glyph;
                DecodeCodepoint(token.text, offset, codepoint);
                ensureGlyph(codepoint, glyph);
                const float advance = AdvanceOf(atlas, handle.GetPixelSize(), codepoint, glyph);
                if (wrap && penX + advance > settings.wrapWidth && penX > 0.0f)
                {
                    beginNewLine();
                    continue;
                }
                appendGlyph(codepoint, glyph, static_cast<uint32_t>(token.byteOffset));
            }
            continue;
        }

        // A word is measured first when word wrapping is requested, so it can move to the next line as a unit. A
        // word that is itself wider than the line is still split per glyph below.
        struct WordGlyph { uint32_t codepoint; UIFontGlyph glyph; uint32_t byteOffset; };
        std::vector<WordGlyph> wordGlyphs;
        float wordWidth = 0.0f;
        {
            size_t offset = 0u;
            uint32_t codepoint = 0u;
            while (offset < token.text.size())
            {
                const size_t start = offset;
                UIFontGlyph glyph;
                DecodeCodepoint(token.text, offset, codepoint);
                ensureGlyph(codepoint, glyph);
                wordWidth += AdvanceOf(atlas, handle.GetPixelSize(), codepoint, glyph);
                wordGlyphs.push_back({ codepoint, glyph, static_cast<uint32_t>(token.byteOffset + start) });
            }
        }

        if (wrap && settings.wordWrap && penX > 0.0f && penX + wordWidth > settings.wrapWidth)
            beginNewLine();

        const auto clusters = SegmentTextClusters(token.text);
        size_t glyphIndex = 0u;
        for (const auto& cluster : clusters)
        {
            const uint32_t clusterEnd = static_cast<uint32_t>(token.byteOffset) + cluster.endByte;
            const size_t firstGlyph = glyphIndex;
            while (glyphIndex < wordGlyphs.size() && wordGlyphs[glyphIndex].byteOffset < clusterEnd)
                ++glyphIndex;

            float clusterWidth = 0.0f;
            for (size_t index = firstGlyph; index < glyphIndex; ++index)
                clusterWidth += AdvanceOf(atlas, handle.GetPixelSize(), wordGlyphs[index].codepoint, wordGlyphs[index].glyph);

            // A grapheme cluster moves as a unit; an over-wide cluster is allowed to overflow rather than being
            // split between lines.
            if (wrap && penX > 0.0f && penX + clusterWidth > settings.wrapWidth)
                beginNewLine();
            for (size_t index = firstGlyph; index < glyphIndex; ++index)
                appendGlyph(wordGlyphs[index].codepoint, wordGlyphs[index].glyph, wordGlyphs[index].byteOffset);
        }
    }
    finalizeLine();

    // Alignment is applied after line widths are known. Glyphs keep their generated order and only their x moves.
    for (const auto& line : layout.lines)
    {
        if (settings.alignment == UITextAlignment::Left || settings.wrapWidth <= 0.0f)
            continue;
        const float offset = settings.alignment == UITextAlignment::Center
            ? (settings.wrapWidth - line.width) * 0.5f
            : settings.wrapWidth - line.width;
        if (offset <= 0.0f)
            continue;
        for (uint32_t index = 0u; index < line.glyphCount; ++index)
            layout.glyphs[line.firstGlyph + index].x += offset;
    }

    layout.width = maximumWidth;
    layout.height = baseline;
    // Glyph rasterization can allocate a page and bump the atlas generation.
    // Recording the generation from before that would make the next frame
    // regenerate the same layout forever.
    layout.atlasGeneration = atlas.GetContentGeneration();
    handle.SetLayout(std::move(layout));
    return true;
}
}