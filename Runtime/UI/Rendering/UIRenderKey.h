#pragma once

#include <cstdint>

namespace NLS::UI
{
    // A stable identity for one batch produced by an element.
    //
    // The retained renderer reuses a batch's command, page allocation and shader/clip entries when the same owner
    // produces a batch at the same ordinal with the same geometry. Element identity plus the ordinal is what lets an
    // unchanged label, background or glyph survive a rebuild while its neighbours change; a zero key means "no
    // stable identity" and the batch is rebuilt every pass.
    [[nodiscard]] inline uint64_t MixUIRenderKey(const uint64_t owner, const uint64_t ordinal)
    {
        // A small 64-bit mixer; uniqueness matters, not a cryptographic distribution. Two owners and two ordinals
        // that differ must not collapse onto the same key.
        uint64_t value = owner + 0x9e3779b97f4a7c15ull + (ordinal << 6u) + (ordinal >> 2u);
        value ^= ordinal + 0x9e3779b97f4a7c15ull + (value << 6u) + (value >> 2u);
        return value;
    }
}
