#pragma once

#include "UI/UIDef.h"
#include "UI/Text/UIFontAtlas.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include <Math/Vector2.h>
#include <Math/Color.h>

#include <cstdint>
#include <string>
#include <vector>

namespace NLS::UI
{
    struct UITextColorSpan
    {
        uint32_t startByte = 0u;
        uint32_t endByte = 0u;
        NLS::Maths::Color color{ 1.0f, 1.0f, 1.0f, 1.0f };
    };

    struct UITextGlyphPlacement
    {
        UIFontGlyph glyph{};
        float x = 0.0f;
        float y = 0.0f;
        NLS::Maths::Color color{ 1.0f, 1.0f, 1.0f, 1.0f };
    };

    enum class UITextAlignment : uint8_t
    {
        Left,
        Center,
        Right
    };

    struct UITextLayoutSettings
    {
        float wrapWidth = 0.0f;
        bool wrap = false;
        UITextAlignment alignment = UITextAlignment::Left;
        bool wordWrap = true;
    };

    struct UITextHandleLine
    {
        uint32_t firstGlyph = 0u;
        uint32_t glyphCount = 0u;
        float width = 0.0f;
        float baseline = 0.0f;
    };

    struct UITextHandleLayout
    {
        std::vector<UITextGlyphPlacement> glyphs;
        std::vector<UITextHandleLine> lines;
        float width = 0.0f;
        float height = 0.0f;
        float lineHeight = 0.0f;
        uint64_t atlasGeneration = 0u;
    };

    // The shared text object: text, font and size are the inputs; the layout is the cached output. Both the retained
    // text elements and the immediate-mode controls read the same generated glyph placements.
    class NLS_UI_API UITextHandle final
    {
    public:
        UITextHandle() = default;
        explicit UITextHandle(std::string text);

        void SetText(std::string text);
        void SetFont(uint64_t fontAssetId, uint16_t pixelSize = 16u);
        void SetLayoutSettings(UITextLayoutSettings settings);
        void SetColorSpans(std::vector<UITextColorSpan> spans);
        [[nodiscard]] const std::vector<UITextColorSpan>& GetColorSpans() const { return m_colorSpans; }
        [[nodiscard]] const UITextLayoutSettings& GetLayoutSettings() const { return m_settings; }
        void Invalidate();

        [[nodiscard]] const std::string& GetText() const { return m_text; }
        [[nodiscard]] uint64_t GetFontAssetId() const { return m_fontAssetId; }
        [[nodiscard]] uint16_t GetPixelSize() const { return m_pixelSize; }
        [[nodiscard]] uint32_t GetVersion() const { return m_version; }
        [[nodiscard]] bool IsDirty() const { return m_dirty; }

        [[nodiscard]] const UITextHandleLayout& GetLayout() const { return m_layout; }
        [[nodiscard]] UITextHandleLayout& GetLayout() { return m_layout; }
        void SetLayout(UITextHandleLayout layout);

        // Emits textured glyph quads for the cached layout. Returns the number of quads; zero when the texture id is
        // unavailable, in which case the run should keep its metadata for the later shaper pass.
        uint32_t AppendGlyphs(UIDrawSnapshot& snapshot, NLS::Maths::Vector2 origin, NLS::Maths::Color color,
            uint32_t clipIndex, uint64_t sortKey, uint64_t textureId, uint32_t textureGeneration) const;

    private:
        std::string m_text;
        uint64_t m_fontAssetId = 0u;
        uint16_t m_pixelSize = 16u;
        uint32_t m_version = 1u;
        bool m_dirty = true;
        UITextLayoutSettings m_settings;
        std::vector<UITextColorSpan> m_colorSpans;
        UITextHandleLayout m_layout;
    };

    class NLS_UI_API UITextGenerator final
    {
    public:
        // Rebuilds the handle's layout when its text/font/version or the atlas generation changed. Returns true when
        // the layout was regenerated.
        static bool Generate(UITextHandle& handle, UIFontAtlas& atlas, uint64_t frameId,
            bool fontAvailable = true);
    };
}
