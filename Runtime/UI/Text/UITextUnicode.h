#pragma once

#include "UI/UIDef.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace NLS::UI
{
    // A grapheme cluster in byte offsets. Wrapping and caret movement use clusters so a combining sequence, a ZWJ
    // emoji sequence or a regional-indicator flag is never split between glyphs.
    struct UITextCluster
    {
        uint32_t startByte = 0u;
        uint32_t endByte = 0u;
        bool emoji = false;
        bool regionalIndicator = false;
    };

    [[nodiscard]] NLS_UI_API bool IsEmojiCodepoint(uint32_t codepoint);
    [[nodiscard]] NLS_UI_API bool IsEmojiVariationSelector(uint32_t codepoint);
    [[nodiscard]] NLS_UI_API bool IsEmojiModifier(uint32_t codepoint);
    [[nodiscard]] NLS_UI_API bool IsCombiningMark(uint32_t codepoint);
    [[nodiscard]] NLS_UI_API bool IsRegionalIndicator(uint32_t codepoint);
    [[nodiscard]] NLS_UI_API bool IsZeroWidthJoiner(uint32_t codepoint);

    [[nodiscard]] NLS_UI_API std::vector<UITextCluster> SegmentTextClusters(std::string_view text);
}
