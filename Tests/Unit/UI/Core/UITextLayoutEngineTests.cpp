#include "UI/Text/TextLayoutEngine.h"

#include <gtest/gtest.h>

// Laying text out in a box: which bytes go on which line.
//
// This is the pass the shaper named and did not have. AppendTextQuadGeometry wraps a glyph that would overflow
// onto the next line and stops when the box runs out of height -- enough to keep one line inside its element, not
// enough to break at a word, and not able to report what it did. The tests below pin down the parts that are easy
// to get wrong: where a line may break, that breaking never splits a character, and that a box which cannot fit
// even one character terminates.

namespace NLS::UI
{
namespace
{
    // The atlas the measurements read is process-wide and may not have a font registered. A layout that cannot
    // measure a glyph still has to produce lines, so the tests assert structure -- how many lines, which byte
    // ranges -- rather than exact pixel widths, which depend on the font.
    UITextLayout LayoutOf(const std::string& text, const float width,
        const UITextWrapMode wrap = UITextWrapMode::Word)
    {
        return TextLayoutEngine().Layout(text, width, 0.0f, wrap);
    }
}

TEST(TextLayoutEngineTests, EmptyTextLaysOutNoLines)
{
    // No lines at all, rather than one empty line: a caller measuring a box for empty text gets zero height,
    // which is what "there is nothing here" means.
    const auto layout = LayoutOf("", 100.0f);
    EXPECT_TRUE(layout.lines.empty());
    EXPECT_FLOAT_EQ(layout.height, 0.0f);
}

TEST(TextLayoutEngineTests, ASingleShortLineIsOneLine)
{
    const auto layout = LayoutOf("hello", 500.0f);
    ASSERT_EQ(layout.lines.size(), 1u);
    EXPECT_EQ(layout.lines[0].beginByte, 0u);
    EXPECT_EQ(layout.lines[0].endByte, 5u);
}

TEST(TextLayoutEngineTests, ExplicitNewlinesAlwaysBreak)
{
    // A newline is the author saying where the line ends. Re-flowing it away is not the layout's decision, so it
    // breaks whatever the wrap mode is.
    const auto layout = LayoutOf("one\ntwo\nthree", 500.0f);
    ASSERT_EQ(layout.lines.size(), 3u);

    EXPECT_EQ(layout.lines[0].beginByte, 0u);
    EXPECT_EQ(layout.lines[0].endByte, 3u);   // "one", the \n consumed by the break
    EXPECT_EQ(layout.lines[1].beginByte, 4u); // after the newline
    EXPECT_EQ(layout.lines[1].endByte, 7u);   // "two"
    EXPECT_EQ(layout.lines[2].beginByte, 8u);
    EXPECT_EQ(layout.lines[2].endByte, 13u);
}

TEST(TextLayoutEngineTests, ACrLfPairIsOneBreak)
{
    // Treating CRLF as two breaks would produce an empty line between every pair of lines on Windows.
    const auto layout = LayoutOf("one\r\ntwo", 500.0f);
    ASSERT_EQ(layout.lines.size(), 2u);
    EXPECT_EQ(layout.lines[0].endByte, 3u);
    EXPECT_EQ(layout.lines[1].beginByte, 5u);
}

TEST(TextLayoutEngineTests, ABlankLineIsStillALine)
{
    // A blank line is what the author asked for. Dropping it would change the meaning of the text.
    const auto layout = LayoutOf("a\n\nb", 500.0f);
    ASSERT_EQ(layout.lines.size(), 3u);
    EXPECT_EQ(layout.lines[1].beginByte, layout.lines[1].endByte);
}

TEST(TextLayoutEngineTests, TrailingNewlineLeavesARoomForTheNextLine)
{
    // The cursor after the last newline sits on a line of its own. A caller sizing a box for text ending in a
    // newline that got no extra line would clip the position the user is typing at.
    const auto layout = LayoutOf("a\n", 500.0f);
    ASSERT_EQ(layout.lines.size(), 2u);
    EXPECT_EQ(layout.lines[1].beginByte, layout.lines[1].endByte);
}

TEST(TextLayoutEngineTests, EveryLineIsANonEmptyByteRangeOrAnExplicitBlank)
{
    // The structural invariant a consumer can rely on: a line either covers bytes, or is an intentional blank.
    const auto layout = LayoutOf("alpha beta gamma\ndelta", 60.0f);
    ASSERT_FALSE(layout.lines.empty());
    for (const auto& line : layout.lines)
        EXPECT_LE(line.beginByte, line.endByte);
}

TEST(TextLayoutEngineTests, LinesNeverOverlapAndNeverGoBackwards)
{
    // A caller reconstructing the text from the ranges depends on this: each line starts at or after the previous
    // one ended, so the ranges are a walk through the source rather than a set.
    const auto layout = LayoutOf("alpha beta gamma delta epsilon", 40.0f);
    for (size_t index = 1u; index < layout.lines.size(); ++index)
    {
        EXPECT_GE(layout.lines[index].beginByte, layout.lines[index - 1u].endByte);
    }
}

TEST(TextLayoutEngineTests, NoLineBreaksInsideAUtf8Sequence)
{
    // This is the one that matters for correctness. A range that began inside a multi-byte character would hand
    // the shaper bytes that decode as a different character -- or as nothing.
    const auto layout = LayoutOf("héllo wörld ünïcode", 30.0f, UITextWrapMode::Character);

    const std::string source = "héllo wörld ünïcode";
    for (const auto& line : layout.lines)
    {
        ASSERT_LT(line.beginByte, source.size() + 1u);
        if (line.beginByte < source.size())
            EXPECT_EQ((static_cast<uint8_t>(source[line.beginByte]) & 0xC0u) == 0x80u, false)
                << "line " << line.beginByte << " begins inside a character";
        if (line.endByte < source.size())
            EXPECT_EQ((static_cast<uint8_t>(source[line.endByte]) & 0xC0u) == 0x80u, false)
                << "line ends inside a character";
    }
}

TEST(TextLayoutEngineTests, ABoxTooNarrowForOneCharacterTerminates)
{
    // A character wider than the box must not loop forever. One character per line is the only honest answer.
    const auto layout = LayoutOf("abc", 1.0f, UITextWrapMode::Character);
    ASSERT_FALSE(layout.lines.empty());
    for (const auto& line : layout.lines)
        EXPECT_GE(line.endByte, line.beginByte);
}

TEST(TextLayoutEngineTests, AnUnbreakableTokenWrapsWhenItCanBeMeasured)
{
    // A path, a hash, a URL: one word wider than the box. Overflowing silently is the one case where the text is
    // perfectly correct and looks broken, so it falls back to a character boundary.
    //
    // This needs a font. Without one the atlas reports zero width for everything, and a layout that trusted those
    // zeros would produce one very long line -- see ABoxWithNoMeasurableFontDoesNotPretendToWrap below.
    const auto layout = LayoutOf("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 20.0f, UITextWrapMode::Word);
    if (!layout.measurable)
        GTEST_SKIP() << "no font face registered; wrapping needs a measurement";

    EXPECT_GT(layout.lines.size(), 1u);
}

TEST(TextLayoutEngineTests, ABoxWithNoMeasurableFontDoesNotPretendToWrap)
{
    // The failure this guards against is silent. MeasureTextWidth returns zero when no face is loaded, and zero
    // width reads as "fits" -- so a layout that trusted it would emit one very long line and look correct.
    // Reporting not-measurable and not wrapping is the honest result: it equals the wrap mode None result.
    const auto layout = LayoutOf("one two three four five", 10.0f, UITextWrapMode::Word);

    if (layout.measurable)
        GTEST_SKIP() << "a font face is registered; this test is about the state where none is";

    EXPECT_FALSE(layout.measurable);
    EXPECT_EQ(layout.lines.size(), 1u);
    EXPECT_EQ(layout.lines[0].endByte, 23u);
}

TEST(TextLayoutEngineTests, WrapNoneKeepsOneLinePerSegment)
{
    // A single-line label or a numeric field: the text is not re-flowed, only the newlines break it.
    const auto layout = LayoutOf("one two three four", 10.0f, UITextWrapMode::None);
    ASSERT_EQ(layout.lines.size(), 1u);
    EXPECT_EQ(layout.lines[0].endByte, 18u);
}

TEST(TextLayoutEngineTests, AHeightLimitTruncatesRatherThanOverflowing)
{
    // The box cannot hold another line. Painting one on top of whatever is below reads as corrupted text rather
    // than as truncated text, so the layout says it was cut.
    const auto layout = TextLayoutEngine().Layout("a\nb\nc\nd\ne", 100.0f, 30.0f, UITextWrapMode::Word);
    EXPECT_TRUE(layout.truncated);
    EXPECT_LT(layout.lines.size(), 5u);
}

TEST(TextLayoutEngineTests, NoHeightLimitMeansNoTruncation)
{
    // Zero means "no limit": the layout reports the height it needs rather than cutting.
    const auto layout = TextLayoutEngine().Layout("a\nb\nc\nd\ne", 100.0f, 0.0f, UITextWrapMode::Word);
    EXPECT_FALSE(layout.truncated);
    EXPECT_EQ(layout.lines.size(), 5u);
}

TEST(TextLayoutEngineTests, TheHeightIsTheLinesTimesTheLineHeight)
{
    // Report the height rather than imply it, so a caller sizing a box does not reach for a line height it did not
    // ask for.
    const auto layout = LayoutOf("a\nb\nc", 100.0f);
    ASSERT_EQ(layout.lines.size(), 3u);
    EXPECT_FLOAT_EQ(layout.height, layout.lineHeight * 3.0f);
}

TEST(TextLayoutEngineTests, TheWidestLineIsReported)
{
    // For an alignment or a background that wants the line rather than the whole box.
    const auto layout = LayoutOf("a\nlonger line", 500.0f);
    ASSERT_EQ(layout.lines.size(), 2u);
    EXPECT_GE(layout.widestLine, 0.0f);
    for (const auto& line : layout.lines)
        EXPECT_LE(line.width, layout.widestLine);
}

TEST(TextLayoutEngineTests, LineAtHeightFindsTheLineUnderAPosition)
{
    // A click has to become a line before it can become a byte offset.
    const auto layout = LayoutOf("a\nb\nc", 100.0f);
    ASSERT_EQ(layout.lines.size(), 3u);

    EXPECT_EQ(TextLayoutEngine::LineAtHeight(layout, 0.0f), 0);
    EXPECT_EQ(TextLayoutEngine::LineAtHeight(layout, layout.lineHeight * 1.5f), 1);
    EXPECT_EQ(TextLayoutEngine::LineAtHeight(layout, layout.lineHeight * 2.5f), 2);
}

TEST(TextLayoutEngineTests, LineAtHeightReportsNothingOutsideTheLayout)
{
    // -1 rather than a clamp: a caller that got zero for a click above the text could not tell it from a click on
    // the first line, and would place the caret there when the user clicked outside.
    const auto layout = LayoutOf("a\nb", 100.0f);
    EXPECT_EQ(TextLayoutEngine::LineAtHeight(layout, -1.0f), -1);
    EXPECT_EQ(TextLayoutEngine::LineAtHeight(layout, layout.height + 10.0f), -1);
    EXPECT_EQ(TextLayoutEngine::LineAtHeight(UITextLayout{}, 0.0f), -1);
}

TEST(TextLayoutEngineTests, ABoxShorterThanOneLineStillGetsItsFirstLine)
{
    // A single-row cell is often shorter than the font's full line advance. Reporting zero lines would make the
    // text disappear; the first line is always emitted and only later lines are cut by the height limit.
    const auto layout = TextLayoutEngine().Layout("hello", 100.0f, 10.0f, UITextWrapMode::Word);
    ASSERT_EQ(layout.lines.size(), 1u);
    EXPECT_EQ(layout.lines[0].beginByte, 0u);
    EXPECT_EQ(layout.lines[0].endByte, 5u);
}

TEST(TextLayoutEngineTests, ACustomMeasurerAndLineHeightDriveTheLayout)
{
    // The shaper supplies the measurer and the line advance it actually draws with. The layout must use both rather
    // than the shared atlas and its own 1.2 ratio, or wrapped lines land where the glyphs do not.
    const auto measure = [](const std::string_view value)
    {
        return static_cast<float>(value.size());
    };
    const auto layout = TextLayoutEngine().Layout(
        "aaa bbb", 5.0f, 0.0f, UITextWrapMode::Word, 16u, 10.0f, measure);

    ASSERT_EQ(layout.lines.size(), 2u);
    EXPECT_FLOAT_EQ(layout.lineHeight, 10.0f);
    EXPECT_FLOAT_EQ(layout.height, 20.0f);
    EXPECT_EQ(layout.lines.front().beginByte, 0u);
    EXPECT_LE(layout.lines.front().endByte, 7u);
    EXPECT_EQ(layout.lines.back().endByte, 7u);
}
} // namespace NLS::UI
