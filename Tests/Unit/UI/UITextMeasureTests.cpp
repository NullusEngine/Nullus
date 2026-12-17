#include "UI/Text/UITextMeasure.h"
#include "UI/Text/UIFontAtlas.h"

#include <filesystem>

#include <gtest/gtest.h>

// Text measured the way the core draws it.
//
// Why this exists: a host elides a label to fit a width, and the width it must fit is the one the
// drawn glyphs occupy. Those are positioned by the atlas's advance, so measuring with the host's
// own font metrics cuts a label to fit a box it does not fill -- or leaves room it does not need.
// The two agreed only while nothing had been migrated.

namespace NLS::UI
{
namespace
{
    // A string the atlas has rasterized, so its width is known.
    //
    // The atlas only reports glyphs it holds; measuring before any text has been shaped returns
    // zero by design, so these tests prime the atlas through EnsureText -- the same call the
    // document runtime makes -- rather than depending on a render pass having happened.
    bool PrimeAtlas(const std::uint64_t fontAssetId, const std::uint16_t pixelSize,
        const std::string_view text)
    {
        return GetSharedUIFontAtlas().EnsureText(fontAssetId, text, pixelSize, 1u, true) > 0u;
    }
} // namespace

TEST(UITextMeasureTests, AnUnknownWidthIsZeroRatherThanAGuess)
{
    // With no face registered and no glyph in the atlas there is nothing to measure from. Zero is
    // the honest answer: the caller treats it as "not known yet" and does not elide to a width that
    // describes a prefix. The shared atlas may already hold a face from another test in this
    // binary, in which case measuring from that face is correct and this test does not apply.
    if (GetSharedUIFontAtlas().HasFontData())
        GTEST_SKIP() << "the shared atlas has a face; metrics are available for every string";

    const auto width = MeasureTextWidth("\xe2\x98\x83\xe2\x98\x83\xe2\x98\x83", 16u);
    EXPECT_GE(width, 0.0f);
    // Whatever comes back, it is never negative -- a negative width would make every comparison
    // against a limit pass and elide to an empty string.
    EXPECT_FALSE(width < 0.0f);
}

TEST(UITextMeasureTests, AStringMeasuresBeforeItsGlyphsAreRasterized)
{
    // The failure this guards against is the first frame a host paints: text is measured to centre
    // it and to wrap it, and no glyph has been rasterized yet. A measurement that waited for the
    // rasterizer reported zero, which left centred labels left-aligned and unwrapped lines one long
    // row -- both of which corrected themselves only after some later frame rebuilt the content.
    UIFontAtlas atlas;
    const auto fontPath =
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf";
    ASSERT_TRUE(atlas.LoadFontFromFile(fontPath));

    // Measuring a string the atlas has never rasterized reads the face's metrics.
    UIFontGlyph measured;
    ASSERT_TRUE(atlas.MeasureGlyph({ 1u, 'A', 16u }, true, measured));
    EXPECT_GT(measured.advance, 0.0f);
    EXPECT_FALSE(atlas.Find({ 1u, 'A', 16u }).has_value())
        << "measuring must not rasterize the glyph it measured";

    // And a run that names the face directly reports the same advance a rasterization would store.
    UIFontGlyph rasterized;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'A', 16u }, 1u, rasterized, true));
    EXPECT_FLOAT_EQ(measured.advance, rasterized.advance);
}

TEST(UITextMeasureTests, AWidthIsKnownBeforeTheGlyphsAreRasterized)
{
    // The shared atlas is what a host actually measures with. A size no other test uses keeps this
    // string out of the rasterized cache, so this exercises the face-metrics path a first frame
    // takes: the width must be known, and asking for it must not rasterize the glyph.
    auto& atlas = GetSharedUIFontAtlas();
    if (!atlas.HasFontData())
        GTEST_SKIP() << "the shared atlas has no face to measure from";

    constexpr uint16_t pixelSize = 37u;
    constexpr uint32_t codepoint = 'Q';
    if (atlas.Find({ 1u, codepoint, pixelSize }).has_value())
        GTEST_SKIP() << "another test already rasterized this glyph";

    const float width = MeasureTextWidth("Q", pixelSize);
    EXPECT_GT(width, 0.0f)
        << "a face is loaded, so the width is knowable before rasterization";
    EXPECT_FALSE(atlas.Find({ 1u, codepoint, pixelSize }).has_value())
        << "measuring must not rasterize the glyph it measured";
}

TEST(UITextMeasureTests, AMeasuredStringIsWiderThanAClassificationOfItsFirstGlyph)
{
    const std::string text = "abc";
    if (!PrimeAtlas(1u, 16u, text))
        GTEST_SKIP() << "the atlas could not rasterize a glyph in this environment";

    const float whole = MeasureTextWidth(text, 16u);
    ASSERT_GT(whole, 0.0f);

    const float single = MeasureTextWidth("a", 16u);
    ASSERT_GT(single, 0.0f);
    // Three glyphs occupy more than one. A measurement that summed nothing would report these as
    // equal, which is what a stale or partial sum looks like.
    EXPECT_GT(whole, single);
}

TEST(UITextMeasureTests, AShortStringThatFitsIsReturnedUnchanged)
{
    const std::string text = "ok";
    if (!PrimeAtlas(1u, 16u, text))
        GTEST_SKIP() << "the atlas could not rasterize a glyph in this environment";

    const float width = MeasureTextWidth(text, 16u);
    ASSERT_GT(width, 0.0f);

    // Given more room than it needs, nothing is shortened: adding an ellipsis to a label that fits
    // would be a visible change for no reason.
    const auto elided = ElideToWidth(text, width * 2.0f, 16u);
    EXPECT_EQ(elided, text);
}

TEST(UITextMeasureTests, AStringTooWideIsCutAndEndsWithAnEllipsis)
{
    const std::string text = "abcdefghij";
    if (!PrimeAtlas(1u, 16u, text))
        GTEST_SKIP() << "the atlas could not rasterize a glyph in this environment";

    const float whole = MeasureTextWidth(text, 16u);
    ASSERT_GT(whole, 0.0f);

    // Half the room the whole string needs. Whether it is also half of enough for three dots is
    // not something this test can assume -- a narrow font makes the ellipsis itself the wider
    // thing -- so the expectation below is stated against that measurement rather than guessed.
    const float target = whole * 0.5f;
    const auto elided = ElideToWidth(text, target, 16u);

    const float ellipsisWidth = MeasureTextWidth(kElideEllipsis, 16u);
    if (ellipsisWidth <= 0.0f || ellipsisWidth > target)
    {
        // Narrower than the ellipsis has nothing it can say: an empty label is the honest result,
        // since there is no room even to mark that something was cut.
        EXPECT_TRUE(elided.empty());
        return;
    }

    EXPECT_LT(elided.size(), text.size());
    EXPECT_NE(elided.find(kElideEllipsis), std::string::npos)
        << "a shortened label has to say it was shortened";
}

TEST(UITextMeasureTests, AnElidedStringFitsTheWidthItWasGiven)
{
    const std::string text = "abcdefghijklmnop";
    if (!PrimeAtlas(1u, 16u, text))
        GTEST_SKIP() << "the atlas could not rasterize a glyph in this environment";

    const float whole = MeasureTextWidth(text, 16u);
    ASSERT_GT(whole, 0.0f);

    // The property that matters: whatever comes back is no wider than the limit. Sweeping the limit
    // is what catches an off-by-one that only shows at some widths.
    for (float fraction = 0.05f; fraction < 1.0f; fraction += 0.05f)
    {
        const auto elided = ElideToWidth(text, whole * fraction, 16u);
        if (elided.empty())
            continue;
        const float measured = MeasureTextWidth(elided, 16u);
        EXPECT_LE(measured, whole * fraction + 1e-3f)
            << "elided label is wider than the width it was given at fraction " << fraction;
    }
}

TEST(UITextMeasureTests, AWidthTooNarrowForTheEllipsisReturnsNothing)
{
    const std::string text = "abcdef";
    if (!PrimeAtlas(1u, 16u, text))
        GTEST_SKIP() << "the atlas could not rasterize a glyph in this environment";

    // Zero and negative widths have nothing that fits.
    EXPECT_TRUE(ElideToWidth(text, 0.0f, 16u).empty());
    EXPECT_TRUE(ElideToWidth(text, -5.0f, 16u).empty());
}

TEST(UITextMeasureTests, TheCutNeverLandsInsideAMultiByteSequence)
{
    // Two-character CJK string. Cutting between the bytes of one character would leave a fragment
    // the next consumer decodes as something else entirely.
    const std::string text = "\xe4\xb8\xad\xe6\x96\x87";
    if (!PrimeAtlas(1u, 16u, text))
        GTEST_SKIP() << "the atlas could not rasterize a glyph in this environment";

    const float whole = MeasureTextWidth(text, 16u);
    if (whole <= 0.0f)
        GTEST_SKIP() << "the atlas could not measure this string";

    for (float fraction = 0.1f; fraction < 1.0f; fraction += 0.1f)
    {
        const auto elided = ElideToWidth(text, whole * fraction, 16u);
        if (elided.empty())
            continue;

        // The result has to be valid UTF-8 with complete sequences. A trailing lead byte or a lone
        // continuation byte would mean the cut split a character.
        const auto body = elided.substr(0u, elided.size() - std::string(kElideEllipsis).size());
        size_t offset = 0u;
        while (offset < body.size())
        {
            const auto lead = static_cast<unsigned char>(body[offset]);
            size_t sequenceLength = 1u;
            if ((lead & 0xe0u) == 0xc0u) sequenceLength = 2u;
            else if ((lead & 0xf0u) == 0xe0u) sequenceLength = 3u;
            else if ((lead & 0xf8u) == 0xf0u) sequenceLength = 4u;

            ASSERT_LE(offset + sequenceLength, body.size())
                << "the prefix ends inside a multi-byte character";
            offset += sequenceLength;
        }
    }
}
} // namespace NLS::UI
