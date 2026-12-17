#pragma once

#include "UI/UIDef.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::UI
{
// One line of laid-out text, as the range of the source string it covers and where it sits.
//
// Byte offsets rather than character indices, because the source is UTF-8 and every consumer of these ranges --
// the shaper, a hit test, the caret -- already works in bytes. A character index would be a second coordinate
// system to keep in step with the first.
struct UITextLine
{
    // The range of the source this line renders, as [beginByte, endByte).
    //
    // A wrapped line does not include the whitespace it broke at: the space is consumed by the break rather than
    // rendered, which is what an elastic break means. The next line therefore starts at the following byte, and a
    // caller reconstructing the text from lines has to put the space back itself.
    uint32_t beginByte = 0u;
    uint32_t endByte = 0u;

    // Where this line's baseline goes, measured from the top of the layout box.
    float baseline = 0.0f;
    // The width of the line as laid out, for an alignment or a background that wants the line rather than the box.
    float width = 0.0f;
};

// The result of laying a string out in a box.
struct UITextLayout
{
    std::vector<UITextLine> lines;
    // The height the lines need, which is lines.size() * lineHeight. Reported rather than implied so a caller
    // laying out a box does not have to reach for the line height it did not ask for.
    float height = 0.0f;
    float lineHeight = 0.0f;
    // Where the widest line ended, so a caller can align without walking the lines again.
    float widestLine = 0.0f;
    // Whether the text did not fit and was cut. A caller that would rather clip than extend uses this to decide.
    bool truncated = false;
    // Whether the atlas could measure at all.
    //
    // False means no font face was available and every width came back zero, so the layout did not wrap. A caller
    // that would rather show nothing than show one unwrapped line uses this to decide; a caller that would rather
    // show the text unwrapped does not need to look.
    bool measurable = false;
};

// How a line is allowed to break.
enum class UITextWrapMode : uint8_t
{
    // One line, clipped at the box's width. What a numeric field or a single-line label wants.
    None,
    // Break at word boundaries, falling back to a character boundary when one word is wider than the box.
    // The fallback matters: a long unbroken token -- a path, a hash, a URL -- would otherwise overflow silently,
    // which is the one case where the text is still correct and looks broken.
    Word,
    // Break at any character boundary. What a log view wants, because it has no words to speak of and a very
    // long token must still fit.
    Character,
};

// Laid-out text for a box: which bytes go on which line, and where each line's baseline sits.
//
// This is the pass the shaper named and did not have. AppendTextQuadGeometry wraps a glyph that would overflow
// the run onto the next line and stops when the box runs out of height -- enough to keep one line inside its
// element, not enough to break at a word, and not able to report what it did. A caller that wanted to know
// where a line ended had to guess from glyph positions.
//
// It measures the atlas and does not rasterize it, for the same reason UITextMeasure does not: measuring a
// string must not be what brings a glyph into existence, or measuring would change the atlas and the next
// measurement of the same string could differ.
class NLS_UI_API TextLayoutEngine
{
public:
    TextLayoutEngine() = default;
    ~TextLayoutEngine() = default;

    // Lays `text` out in a box of `width` by `maxHeight`.
    //
    // `maxHeight` of zero means "no limit": the layout reports the height it needs rather than truncating. A
    // caller that wants to clip passes the box's height and reads `truncated`.
    //
    // The width of zero means the same as it does for wrap mode None -- no wrapping -- because a box with no
    // width cannot break a line anywhere useful. Reporting an empty layout instead would make a caller
    // distinguish "no width given" from "no text", which is not a distinction it asked for.
    //
    // Wrapping needs a measurement, and a measurement needs a font. When no atlas has a face, MeasureTextWidth
    // reports zero for everything -- which reads as "every string fits", so a layout that trusted it would
    // silently produce one very long line. The layout therefore does not wrap when the atlas cannot measure, and
    // `measurable` says so: exactly the wrap mode None result, which is the honest one.
    [[nodiscard]] UITextLayout Layout(
        std::string_view text,
        float width,
        float maxHeight = 0.0f,
        UITextWrapMode wrap = UITextWrapMode::Word,
        uint16_t pixelSize = 16u) const;

    // The same layout with the caller's measurement and line height.
    //
    // The base overload measures through the shared atlas, which must not rasterize: a measurement that changed the
    // atlas would make the next measurement of the same string disagree. A producer that is about to rasterize the
    // string anyway -- the text shaper -- can supply a measurer that resolves glyphs on demand, so wrapping works on
    // the first frame instead of only after the atlas already holds every glyph. `lineHeight` is likewise the
    // caller's, because the shaper draws with its own line advance and a layout that reported a different one would
    // place the second line above or below where the glyphs land.
    using UITextMeasureFunction = std::function<float(std::string_view)>;
    [[nodiscard]] UITextLayout Layout(
        std::string_view text,
        float width,
        float maxHeight,
        UITextWrapMode wrap,
        uint16_t pixelSize,
        float lineHeight,
        const UITextMeasureFunction& measure) const;

    // The line a vertical offset lands on, or -1 when the offset is above the first line or below the last.
    //
    // A caller that hit-tests a click needs the line before it can turn an x into a byte offset, because the
    // line decides which part of the source it is looking at.
    [[nodiscard]] static int LineAtHeight(const UITextLayout& layout, float height);
};
} // namespace NLS::UI
