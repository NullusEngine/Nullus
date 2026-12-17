#include "UI/Text/UIFontAtlas.h"
#include "UI/Text/UITextHandle.h"
#include "UI/Text/UIFontTextShaper.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(TextHandleTests, GeneratesGlyphsAndReusesUntilTextChanges)
{
    UIFontAtlas atlas;
    UITextHandle handle("AB");
    EXPECT_TRUE(UITextGenerator::Generate(handle, atlas, 1u));
    EXPECT_EQ(handle.GetLayout().glyphs.size(), 2u);
    EXPECT_GT(handle.GetLayout().width, 0.0f);
    EXPECT_GT(handle.GetLayout().height, 0.0f);

    EXPECT_FALSE(UITextGenerator::Generate(handle, atlas, 2u));
    handle.SetText("ABC");
    EXPECT_TRUE(UITextGenerator::Generate(handle, atlas, 3u));
    EXPECT_EQ(handle.GetLayout().glyphs.size(), 3u);
}

TEST(TextHandleTests, HandlesUtf8AndNewlines)
{
    UIFontAtlas atlas;
    UITextHandle handle;
    handle.SetText(std::string("\xE4\xB8\xAD\nA"));
    ASSERT_TRUE(UITextGenerator::Generate(handle, atlas, 1u));
    EXPECT_EQ(handle.GetLayout().glyphs.size(), 2u);
    EXPECT_GT(handle.GetLayout().height, 0.0f);
    EXPECT_FLOAT_EQ(handle.GetLayout().glyphs[1].x, 0.0f);
}
}

TEST(TextHandleTests, WrapsWordsAndReportsLines)
{
    UIFontAtlas atlas;
    UITextHandle handle("hello world");
    UITextLayoutSettings settings;
    settings.wrap = true;
    settings.wrapWidth = 60.0f;
    handle.SetLayoutSettings(settings);
    ASSERT_TRUE(UITextGenerator::Generate(handle, atlas, 1u));
    EXPECT_GE(handle.GetLayout().lines.size(), 2u);
    EXPECT_LE(handle.GetLayout().width, 60.0f);
    EXPECT_GT(handle.GetLayout().height, 0.0f);
}

TEST(TextHandleTests, CentersLinesInTheWrapWidth)
{
    UIFontAtlas atlas;
    UITextHandle handle("A");
    UITextLayoutSettings settings;
    settings.wrapWidth = 100.0f;
    settings.alignment = UITextAlignment::Center;
    handle.SetLayoutSettings(settings);
    ASSERT_TRUE(UITextGenerator::Generate(handle, atlas, 1u));
    ASSERT_EQ(handle.GetLayout().glyphs.size(), 1u);
    EXPECT_GT(handle.GetLayout().glyphs[0].x, 0.0f);
}

TEST(TextHandleTests, RichTextSpansColorGlyphs)
{
    UIFontAtlas atlas;
    UITextHandle handle("AB");
    UITextColorSpan red;
    red.startByte = 0u;
    red.endByte = 1u;
    red.color = { 1.0f, 0.0f, 0.0f, 1.0f };
    UITextColorSpan blue;
    blue.startByte = 1u;
    blue.endByte = 2u;
    blue.color = { 0.0f, 0.0f, 1.0f, 1.0f };
    handle.SetColorSpans({ red, blue });
    ASSERT_TRUE(UITextGenerator::Generate(handle, atlas, 1u));
    ASSERT_EQ(handle.GetLayout().glyphs.size(), 2u);
    EXPECT_FLOAT_EQ(handle.GetLayout().glyphs[0].color.r, 1.0f);
    EXPECT_FLOAT_EQ(handle.GetLayout().glyphs[1].color.b, 1.0f);

    NLS::UI::SetUiFontAtlasTextureId(7u, 1u);
    NLS::UI::UIDrawSnapshot snapshot;
    handle.AppendGlyphs(snapshot, { 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 1.0f },
        NLS::UI::UIClipIndexNone, 0u, 7u, 1u);
    ASSERT_GE(snapshot.vertices.size(), 8u);
    EXPECT_FLOAT_EQ(snapshot.vertices[0].color[0], 1.0f);
    EXPECT_FLOAT_EQ(snapshot.vertices[4].color[2], 1.0f);
    NLS::UI::ClearUiFontAtlasTextureId();
}

TEST(TextHandleTests, SdfAtlasProducesDistanceFieldGlyphs)
{
    const auto root = std::filesystem::path(NLS_ROOT_DIR);
    const auto fontPath = root / "App" / "Assets" / "Engine" / "Fonts" / "Ruda-Bold.ttf";
    if (!std::filesystem::is_regular_file(fontPath))
        GTEST_SKIP() << "test font is unavailable";

    UIFontAtlas atlas;
    atlas.SetSdfEnabled(true);
    ASSERT_TRUE(atlas.LoadFontFromFile(fontPath));
    UIFontGlyph glyph;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'A', 32u }, 1u, glyph));
    EXPECT_TRUE(glyph.sdf);
    EXPECT_GT(glyph.width, 0.0f);
}

TEST(TextHandleTests, CjkFallbackFaceRasterizesMissingGlyphs)
{
#ifdef _WIN32
    const auto cjkPath = std::filesystem::path("C:/Windows/Fonts/simhei.ttf");
    if (!std::filesystem::is_regular_file(cjkPath))
        GTEST_SKIP() << "system CJK face is unavailable";
    UIFontAtlas atlas;
    ASSERT_TRUE(atlas.LoadFontFromFile(std::filesystem::path(NLS_ROOT_DIR) / "App" / "Assets" / "Engine" / "Fonts" / "Ruda-Bold.ttf"));
    ASSERT_TRUE(atlas.LoadFallbackFontFromFile(cjkPath));
    UIFontGlyph glyph;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 0x4e2du, 17u }, 1u, glyph));
    EXPECT_FALSE(glyph.fallback);
    EXPECT_GT(glyph.width, 0.0f);
#else
    GTEST_SKIP();
#endif
}

TEST(TextHandleTests, CjkGlyphResolvesThroughTheSecondFallbackFace)
{
#ifdef _WIN32
    const auto cjkPath = std::filesystem::path("C:/Windows/Fonts/simhei.ttf");
    const auto latinPath = std::filesystem::path(NLS_ROOT_DIR) / "App" / "Assets" / "Engine" / "Fonts" / "Ruda-Bold.ttf";
    if (!std::filesystem::is_regular_file(cjkPath) ||
        !std::filesystem::is_regular_file(latinPath))
        GTEST_SKIP() << "system CJK or engine face is unavailable";

    UIFontAtlas atlas;
    ASSERT_TRUE(atlas.LoadFontFromFile(latinPath));
    // A Latin-only fallback sits first in the chain. It must not shadow the CJK
    // face behind it: the chain skips a face whose glyph lookup misses.
    ASSERT_TRUE(atlas.AddFallbackFontFromFile(latinPath));
    ASSERT_TRUE(atlas.AddFallbackFontFromFile(cjkPath));
    EXPECT_EQ(atlas.GetFallbackFaceCount(), 2u);

    UIFontGlyph cjk;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 0x4e2du, 17u }, 1u, cjk));
    EXPECT_FALSE(cjk.fallback);
    EXPECT_GT(cjk.width, 0.0f);

    // The same chain still serves plain Latin from the primary face.
    UIFontGlyph latin;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'A', 17u }, 1u, latin));
    EXPECT_FALSE(latin.fallback);

    // MeasureGlyph resolves the same chain, so layout and rasterization agree.
    UIFontGlyph measured;
    ASSERT_TRUE(atlas.MeasureGlyph({ 1u, 0x4e2du, 17u }, true, measured));
    EXPECT_FALSE(measured.fallback);
    EXPECT_FLOAT_EQ(measured.advance, cjk.advance);
#else
    GTEST_SKIP();
#endif
}

TEST(FontAtlasDirtyTests, GlyphWriteRecordsADirtyRect)
{
    UIFontAtlas atlas;
    atlas.Configure(128u, 128u, 1u);
    UIFontGlyph glyph;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'A', 16u }, 1u, glyph, true));
    ASSERT_FALSE(atlas.GetPages().empty());
    const auto& page = atlas.GetPages().front();
    EXPECT_TRUE(page.dirty);
    EXPECT_GT(page.dirtyWidth, 0u);
    EXPECT_GT(page.dirtyHeight, 0u);
    EXPECT_LE(page.dirtyX + page.dirtyWidth, page.width);
    EXPECT_LE(page.dirtyY + page.dirtyHeight, page.height);
    auto dirtyRects = atlas.TakeDirtyRects();
    ASSERT_EQ(dirtyRects.size(), 1u);
    EXPECT_EQ(dirtyRects[0].pageIndex, page.index);
    EXPECT_FALSE(atlas.GetPages().front().dirty);
}

TEST(FontAtlasDirtyTests, DirtyRectsAreConsumedOnePageAtATime)
{
    UIFontAtlas atlas;
    atlas.Configure(128u, 128u, 2u);
    UIFontGlyph first;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'A', 16u }, 1u, first, true));
    UIFontGlyph second;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'B', 16u }, 1u, second, true));
    EXPECT_TRUE(atlas.HasDirtyRects());
    const auto rect = atlas.TakeNextDirtyRect();
    ASSERT_TRUE(rect.has_value());
    EXPECT_GE(atlas.GetPages().size(), 1u);
    EXPECT_EQ(atlas.HasDirtyRects(), false);
}
