#include <gtest/gtest.h>

#include <UI/Text/UIFontAtlas.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
    std::vector<uint8_t> ReadAll(const std::filesystem::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            return {};
        return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
    }
} // namespace

// The shipped Game resolves its font from the install's engine asset root. A
// baked atlas has to serve that lookup with no source TTF present, which is the
// Phase 4 acceptance criterion.
TEST(UiFontAtlasBakedGameTests, EngineFontRootServesABakedAtlasWithoutTheTtf)
{
    const auto sourceFont = std::filesystem::path(NLS_ROOT_DIR) /
        "App/Assets/Engine/Fonts/Ruda-Bold.ttf";
    if (!std::filesystem::is_regular_file(sourceFont))
        GTEST_SKIP() << "engine font sample is unavailable";

    const auto root = std::filesystem::path(NLS_BUILD_DIR) / "baked-game-font";
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    const auto fontsDirectory = root / "Assets/Engine/Fonts";
    std::filesystem::create_directories(fontsDirectory);
    const auto ttfPath = fontsDirectory / "Ruda-Bold.ttf";
    const auto bakedPath = fontsDirectory / "Ruda-Bold.baked";

    // Bake the face, then delete every raw TTF so only the baked payload exists.
    {
        const auto bytes = ReadAll(sourceFont);
        ASSERT_FALSE(bytes.empty());
        NLS::UI::UIFontAtlas baker;
        ASSERT_TRUE(baker.SetFaceData(1u, bytes.data(), bytes.size()));
        baker.Configure(1024u, 1024u, 8u);
        baker.SetSdfSamplingPixelSize(90u);
        baker.SetSdfEnabled(true);
        (void)baker.EnsureText(1u, "A", 90u, 1u, true);
        const auto baked = NLS::UI::SerializeBakedUIFontAtlas(baker);
        ASSERT_FALSE(baked.empty());
        std::ofstream output(bakedPath, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(baked.data()),
            static_cast<std::streamsize>(baked.size()));
    }
    ASSERT_FALSE(std::filesystem::exists(ttfPath));

    // The shared atlas' default lookup walks the install root; point it at the
    // baked file the same way a cooked Game ships it.
    NLS::UI::GetSharedUIFontAtlas().Clear();
    NLS::UI::SetSharedUIFontAtlasFontPath(bakedPath);
    auto& atlas = NLS::UI::GetSharedUIFontAtlas();
    ASSERT_FALSE(atlas.GetPages().empty())
        << "the baked payload must be adopted as pages, not parsed as a face";

    NLS::UI::UIFontGlyph glyph;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'A', 90u }, 1u, glyph, true));
    EXPECT_FALSE(glyph.fallback);
    EXPECT_GT(glyph.advance, 0.0f);
    EXPECT_GT(glyph.width, 0.0f);

    // The shared atlas outlives this test; leave it with no baked pages and no
    // forced SDF mode so later suites see the default face again.
    NLS::UI::GetSharedUIFontAtlas().Clear();
    NLS::UI::GetSharedUIFontAtlas().SetSdfEnabled(false);
    NLS::UI::SetSharedUIFontAtlasFontPath({});
    std::filesystem::remove_all(root, ignored);
}
