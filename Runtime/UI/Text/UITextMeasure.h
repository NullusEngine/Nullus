#pragma once

#include "UI/UIDef.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace NLS::UI
{
    // How wide a string is when the core draws it.
    //
    // This is deliberately not the host's text measurement. The core draws glyph quads positioned
    // by the atlas's own advance, so a host that elided a label with its own font metrics would
    // cut it to fit a width it does not actually occupy -- or leave room it does not need. The two
    // measured the same only while nothing had been migrated.
    //
    // A glyph the atlas has already rasterized reports its stored advance. Otherwise the advance
    // comes from the font face's metrics, which are the same numbers rasterization would store, so
    // a host's first frame -- which paints before any glyph exists -- measures and centres text
    // correctly instead of treating every label as zero-width. A baked atlas with no face falls
    // back to its stored glyphs.
    //
    // Returns 0 when no face is registered and the glyph is not in the atlas: an unresolved atlas
    // means the width is unknown, not zero, and a caller that gets 0 should not treat it as "fits".
    //
    // Reading face metrics does not rasterize: a measurement must not be what brings a glyph into
    // existence, because then measuring a string would change the atlas and the next measurement
    // of the same string could differ.
    [[nodiscard]] NLS_UI_API float MeasureTextWidth(std::string_view utf8, uint16_t pixelSize = 16u);

    // The prefix of `text` that fits in `width`, with an ellipsis when it had to be shortened.
    //
    // Searches the same way an editor does: the widest prefix that still fits, rather than a
    // fixed character budget, because the two diverge as soon as a string mixes glyph widths --
    // a run of 'i' fits twice as much as a run of 'm'.
    //
    // The cut lands on a UTF-8 boundary. Cutting inside a multi-byte sequence would leave bytes
    // that the next consumer decodes as a different character.
    //
    // Returns an empty string when even the ellipsis does not fit.
    [[nodiscard]] NLS_UI_API std::string ElideToWidth(
        const std::string& text, float width, uint16_t pixelSize = 16u);

    enum class UITextEllipsisPosition : uint8_t
    {
        Start,
        Middle,
        End
    };

    // Elides at the requested edge: End keeps the prefix, Start keeps the suffix,
    // Middle keeps both sides around an ellipsis.
    [[nodiscard]] NLS_UI_API std::string ElideToWidthAt(
        const std::string& text, float width, UITextEllipsisPosition position,
        uint16_t pixelSize = 16u);

    // The ellipsis ElideToWidth appends.
    inline constexpr const char* kElideEllipsis = "...";
}
