#include "UI/Text/TextLayoutEngine.h"

#include "UI/Text/UITextMeasure.h"

#include <algorithm>  // NOLINT: max/min in the line emitter

namespace NLS::UI
{
namespace
{
    // The line height the base layout assumes, as a multiple of the pixel size. 1.2 is what the shaper's own line
    // advance implies for the atlas's faces, and stating it here rather than reading it from a face keeps the
    // layout usable before a face is loaded -- a measurement must not force a glyph into existence.
    constexpr float kLineHeightRatio = 1.2f;

    // Whether a byte starts a UTF-8 sequence. A line may not break before a continuation byte: cutting inside a
    // multi-byte character leaves bytes that the next consumer decodes as a different character.
    bool IsLeadByte(const uint8_t value)
    {
        return (value & 0xC0u) != 0x80u;
    }

    bool IsBreakOpportunity(const char value)
    {
        return value == ' ' || value == '\t' || value == '\n' || value == '\r';
    }

    // Moves `offset` to the next character boundary at or after it, clamped to `size`.
    uint32_t NextBoundary(const std::string_view text, uint32_t offset)
    {
        const uint32_t size = static_cast<uint32_t>(text.size());
        if (offset >= size)
            return size;
        ++offset;
        while (offset < size && !IsLeadByte(static_cast<uint8_t>(text[offset])))
            ++offset;
        return offset;
    }

    float MeasureRange(const std::string_view text, const uint32_t begin, const uint32_t end,
        const TextLayoutEngine::UITextMeasureFunction& measure)
    {
        if (end <= begin)
            return 0.0f;
        return measure(text.substr(begin, end - begin));
    }

    // The widest prefix of [begin, end) that fits in `width`, at a character boundary.
    //
    // A binary search rather than a walk: measuring scans the atlas, so calling it once per character position would
    // make laying out a log line quadratic in its length.
    uint32_t FittingPrefixEnd(const std::string_view text, const uint32_t begin, const uint32_t end,
        const float width, const TextLayoutEngine::UITextMeasureFunction& measure)
    {
        // The common case is that the whole range fits, and it costs one measurement to find out.
        if (MeasureRange(text, begin, end, measure) <= width)
            return end;

        // `low` is the largest boundary known to fit; `high` is a boundary known NOT to fit and is exclusive.
        // `low` starts at `begin`, which trivially fits as an empty prefix; `high` starts at `end`, which does not
        // fit because the whole range is wider than the box.
        //
        // The old search used an inclusive high and probed with `(high - low + 1) / 2`, which could pick `end`
        // itself and read one byte past the string. That went unnoticed while measurement returned zero without a
        // font; the shaper's on-demand measurer reports a real advance, so the probe is now reached.
        uint32_t low = begin;
        uint32_t high = end;

        while (high - low > 1u)
        {
            // Probe strictly between low and high, snapped down to a boundary so nothing measures half a
            // character. `probe < high <= end`, so `text[probe]` is always a valid index.
            uint32_t probe = low + (high - low) / 2u;
            while (probe > low && !IsLeadByte(static_cast<uint8_t>(text[probe])))
                --probe;

            // No boundary between the two means they are adjacent at a character boundary: `low` is the answer.
            if (probe == low)
                break;

            if (MeasureRange(text, begin, probe, measure) <= width)
                low = probe;
            else
                high = probe;
        }
        return low;
    }

    UITextLayout LayoutInternal(
        const std::string_view text,
        const float width,
        const float maxHeight,
        const UITextWrapMode wrap,
        const float lineHeight,
        const TextLayoutEngine::UITextMeasureFunction& measure)
    {
        UITextLayout layout{};
        layout.lineHeight = lineHeight;

        if (text.empty())
        {
            // Nothing to measure, so nothing that could have failed to measure. A caller drawing an empty box gets a
            // layout it can use rather than one it must check.
            layout.measurable = true;
            return layout;
        }

        // Whether the atlas can measure at all.
        //
        // A probe rather than a query on the atlas: the measurer is the one entry point the layout already uses, and
        // a second "is a face loaded" predicate would be a second thing that has to mean the same as this one. One
        // character that cannot be zero width when a face is present is enough to tell the two states apart.
        layout.measurable = measure("x") > 0.0f;

        const auto emitLine = [&layout](const uint32_t begin, const uint32_t end, const float lineWidth)
        {
            UITextLine line;
            line.beginByte = begin;
            line.endByte = end;
            line.width = lineWidth;
            // The baseline sits the ascent below the top of its line box, which for this ratio is most of it. A caller
            // that draws from the top of the line box adds this rather than guessing an ascent.
            line.baseline = layout.height + layout.lineHeight * 0.9f;
            layout.widestLine = (std::max)(layout.widestLine, lineWidth);
            layout.height += layout.lineHeight;
            layout.lines.push_back(line);
        };

        // Wrapping needs a measurement, and a measurer with no face reports zero for every string -- which reads as
        // "everything fits". A layout that trusted those zeros would produce one very long line and call it correct.
        // Without a measurement the honest answer is not to wrap, which is exactly what wrap mode None produces.
        const UITextWrapMode effectiveWrap = layout.measurable ? wrap : UITextWrapMode::None;

        // Explicit newlines are always breaks, whatever the wrap mode: a newline is the author saying where the line
        // ends, and re-flowing it away is not the layout's decision.
        uint32_t cursor = 0u;
        const uint32_t size = static_cast<uint32_t>(text.size());
        while (cursor < size)
        {
            // The range from the cursor to the next newline, which is the unit the wrapping works on.
            uint32_t segmentEnd = cursor;
            while (segmentEnd < size && text[segmentEnd] != '\n' && text[segmentEnd] != '\r')
                ++segmentEnd;

            // A CRLF is one break, not two: the second byte would otherwise produce an empty line.
            uint32_t nextSegment = segmentEnd;
            if (nextSegment < size && text[nextSegment] == '\r')
                ++nextSegment;
            if (nextSegment < size && text[nextSegment] == '\n')
                ++nextSegment;

            uint32_t segmentCursor = cursor;
            while (segmentCursor < segmentEnd)
            {
                // The box always gets one line even when its height is smaller than the line advance. A cell sized
                // for a single row often reports a height below the full line height, and laying out zero lines
                // would make its label disappear; only the second and later lines are subject to the height limit.
                const bool heightLimited = maxHeight > 0.0f && !layout.lines.empty() &&
                    layout.height + layout.lineHeight > maxHeight;
                if (heightLimited)
                {
                    // The box cannot hold another line. Report the cut rather than painting a line on top of whatever
                    // is below the box, which reads as corrupted text rather than as truncated text.
                    layout.truncated = true;
                    return layout;
                }

                uint32_t lineEnd = segmentEnd;
                if (effectiveWrap != UITextWrapMode::None && width > 0.0f)
                {
                    lineEnd = FittingPrefixEnd(text, segmentCursor, segmentEnd, width, measure);
                    if (lineEnd < segmentEnd)
                    {
                        if (effectiveWrap == UITextWrapMode::Word)
                        {
                            // Back up to the last break opportunity inside the fitting range, so a line breaks
                            // between words rather than between letters of one.
                            uint32_t breakAt = lineEnd;
                            while (breakAt > segmentCursor && !IsBreakOpportunity(text[breakAt - 1u]))
                                --breakAt;

                            if (breakAt > segmentCursor)
                            {
                                // The space that was broken at is consumed by the break rather than rendered.
                                lineEnd = breakAt;
                                while (breakAt < segmentEnd && IsBreakOpportunity(text[breakAt]))
                                    ++breakAt;
                            }
                            else
                            {
                                // One word wider than the box. Fall back to a character boundary, because the
                                // alternative is a line that overflows silently while its text is perfectly correct.
                                lineEnd = FittingPrefixEnd(text, segmentCursor, segmentEnd, width, measure);
                                // At least one character per line, or a character wider than the box loops forever.
                                if (lineEnd == segmentCursor)
                                    lineEnd = NextBoundary(text, segmentCursor);
                            }
                        }
                        else if (lineEnd == segmentCursor)
                        {
                            // Character wrapping with a character wider than the box: one per line, again to avoid a
                            // non-terminating loop.
                            lineEnd = NextBoundary(text, segmentCursor);
                        }
                    }
                }

                emitLine(segmentCursor, lineEnd,
                    MeasureRange(text, segmentCursor, lineEnd, measure));

                segmentCursor = lineEnd;
                // Skip the whitespace the break consumed, so the next line does not begin with it.
                while (segmentCursor < segmentEnd && IsBreakOpportunity(text[segmentCursor]))
                    ++segmentCursor;
            }

            // An empty segment between two newlines is still a line: a blank line is what the author asked for, and
            // dropping it would change the meaning of the text.
            if (segmentEnd == cursor)
                emitLine(cursor, cursor, 0.0f);

            cursor = nextSegment;
        }

        // Text that ends with a newline has a final empty line, which is what a caller measuring a box needs: the
        // cursor after the last newline sits on a line of its own.
        if (size > 0u && (text[size - 1u] == '\n' || text[size - 1u] == '\r'))
            emitLine(size, size, 0.0f);

        return layout;
    }
} // namespace

UITextLayout TextLayoutEngine::Layout(
    const std::string_view text,
    const float width,
    const float maxHeight,
    const UITextWrapMode wrap,
    const uint16_t pixelSize) const
{
    const UITextMeasureFunction measure = [pixelSize](const std::string_view value) -> float
    {
        return MeasureTextWidth(value, pixelSize);
    };
    return LayoutInternal(text, width, maxHeight, wrap,
        static_cast<float>(pixelSize) * kLineHeightRatio, measure);
}

UITextLayout TextLayoutEngine::Layout(
    const std::string_view text,
    const float width,
    const float maxHeight,
    const UITextWrapMode wrap,
    const uint16_t pixelSize,
    const float lineHeight,
    const UITextMeasureFunction& measure) const
{
    (void)pixelSize;
    return LayoutInternal(text, width, maxHeight, wrap, lineHeight, measure);
}

int TextLayoutEngine::LineAtHeight(const UITextLayout& layout, const float height)
{
    if (layout.lineHeight <= 0.0f || layout.lines.empty())
        return -1;
    if (height < 0.0f)
        return -1;

    const int index = static_cast<int>(height / layout.lineHeight);
    if (index < 0 || index >= static_cast<int>(layout.lines.size()))
        return -1;
    return index;
}
} // namespace NLS::UI
