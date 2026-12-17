#include "UI/Text/UITextUnicode.h"

#include <algorithm>

namespace NLS::UI
{
namespace
{
    bool Decode(std::string_view text, size_t& offset, uint32_t& codepoint)
    {
        if (offset >= text.size())
            return false;
        const uint8_t lead = static_cast<uint8_t>(text[offset]);
        if (lead < 0x80u)
        {
            codepoint = lead;
            ++offset;
            return true;
        }
        int continuation = 0;
        if ((lead & 0xe0u) == 0xc0u)
        {
            codepoint = lead & 0x1fu;
            continuation = 1;
        }
        else if ((lead & 0xf0u) == 0xe0u)
        {
            codepoint = lead & 0x0fu;
            continuation = 2;
        }
        else if ((lead & 0xf8u) == 0xf0u)
        {
            codepoint = lead & 0x07u;
            continuation = 3;
        }
        else
        {
            codepoint = lead;
            ++offset;
            return true;
        }
        ++offset;
        for (int index = 0; index < continuation; ++index)
        {
            if (offset >= text.size() || (static_cast<uint8_t>(text[offset]) & 0xc0u) != 0x80u)
            {
                codepoint = lead;
                offset -= static_cast<size_t>(index);
                return true;
            }
            codepoint = (codepoint << 6u) | (static_cast<uint8_t>(text[offset]) & 0x3fu);
            ++offset;
        }
        return true;
    }
}

bool IsEmojiCodepoint(const uint32_t codepoint)
{
    return (codepoint >= 0x1f000u && codepoint <= 0x1faffu) ||
        (codepoint >= 0x2600u && codepoint <= 0x27bfu) ||
        (codepoint >= 0x2190u && codepoint <= 0x21ffu) ||
        (codepoint >= 0x2b00u && codepoint <= 0x2bffu);
}

bool IsEmojiVariationSelector(const uint32_t codepoint)
{
    return codepoint == 0xfe0eu || codepoint == 0xfe0fu ||
        (codepoint >= 0xe0100u && codepoint <= 0xe01efu);
}

bool IsEmojiModifier(const uint32_t codepoint)
{
    return codepoint >= 0x1f3fbu && codepoint <= 0x1f3ffu;
}

bool IsCombiningMark(const uint32_t codepoint)
{
    return (codepoint >= 0x0300u && codepoint <= 0x036fu) ||
        (codepoint >= 0x1ab0u && codepoint <= 0x1affu) ||
        (codepoint >= 0x1dc0u && codepoint <= 0x1dffu) ||
        (codepoint >= 0x20d0u && codepoint <= 0x20ffu) ||
        (codepoint >= 0xfe20u && codepoint <= 0xfe2fu);
}

bool IsRegionalIndicator(const uint32_t codepoint)
{
    return codepoint >= 0x1f1e6u && codepoint <= 0x1f1ffu;
}

bool IsZeroWidthJoiner(const uint32_t codepoint)
{
    return codepoint == 0x200du;
}

std::vector<UITextCluster> SegmentTextClusters(const std::string_view text)
{
    std::vector<UITextCluster> clusters;
    size_t offset = 0u;
    while (offset < text.size())
    {
        UITextCluster cluster;
        cluster.startByte = static_cast<uint32_t>(offset);

        uint32_t codepoint = 0u;
        Decode(text, offset, codepoint);
        cluster.emoji = IsEmojiCodepoint(codepoint);
        cluster.regionalIndicator = IsRegionalIndicator(codepoint);

        // Regional indicators pair into one flag cluster: only the first pair shares a cluster.
        if (cluster.regionalIndicator)
        {
            const size_t afterFirst = offset;
            uint32_t next = 0u;
            if (Decode(text, offset, next) && IsRegionalIndicator(next))
            {
                cluster.emoji = true;
                cluster.endByte = static_cast<uint32_t>(offset);
                clusters.push_back(cluster);
                continue;
            }
            offset = afterFirst;
        }

        while (offset < text.size())
        {
            size_t nextOffset = offset;
            uint32_t next = 0u;
            if (!Decode(text, nextOffset, next))
                break;

            if (IsCombiningMark(next) || IsEmojiVariationSelector(next) || IsEmojiModifier(next))
            {
                cluster.emoji = cluster.emoji || IsEmojiCodepoint(next) || IsEmojiModifier(next);
                offset = nextOffset;
                continue;
            }

            if (IsZeroWidthJoiner(next))
            {
                offset = nextOffset;
                if (offset < text.size())
                {
                    uint32_t joined = 0u;
                    Decode(text, offset, joined);
                    cluster.emoji = true;
                    continue;
                }
                break;
            }

            break;
        }

        cluster.endByte = static_cast<uint32_t>(offset);
        clusters.push_back(cluster);
    }
    return clusters;
}
}
