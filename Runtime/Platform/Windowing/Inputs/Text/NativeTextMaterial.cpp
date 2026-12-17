#include "NativeTextMaterial.h"

#include <algorithm>

namespace NLS::Windowing
{
namespace
{
constexpr char32_t kReplacementCharacter = 0xFFFDu;

bool IsHighSurrogate(char16_t unit) { return unit >= 0xD800u && unit <= 0xDBFFu; }
bool IsLowSurrogate(char16_t unit) { return unit >= 0xDC00u && unit <= 0xDFFFu; }
}
bool SurrogateAccumulator::Feed(char16_t unit, char32_t& out)
{
    if (IsHighSurrogate(unit))
    {
        if (high != 0u)
        {
            // A second high surrogate abandons the first. Emit U+FFFD for it so the loss is
            // visible, and keep the newer half for the next unit.
            out = kReplacementCharacter;
            high = unit;
            return true;
        }
        high = unit;
        return false;
    }

    if (IsLowSurrogate(unit))
    {
        if (high == 0u)
        {
            // Lone low surrogate: nothing to pair with.
            out = kReplacementCharacter;
            return true;
        }
        out = 0x10000u + ((static_cast<char32_t>(high) - 0xD800u) << 10u)
            + (static_cast<char32_t>(unit) - 0xDC00u);
        high = 0u;
        return true;
    }

    // BMP unit. A pending high surrogate has no partner and is abandoned here.
    if (high != 0u)
    {
        // Report the abandoned half now and defer this BMP unit to the next call, so the
        // contract stays "one call = at most one code point" while still preserving both values.
        out = kReplacementCharacter;
        high = 0u;
        pendingBmp = unit;
        hasPendingBmp = true;
        return true;
    }

    out = static_cast<char32_t>(unit);
    return true;
}

bool SurrogateAccumulator::FlushPending(char32_t& out)
{
    if (hasPendingBmp)
    {
        hasPendingBmp = false;
        out = static_cast<char32_t>(pendingBmp);
        return true;
    }
    if (high != 0u)
    {
        high = 0u;
        out = kReplacementCharacter;
        return true;
    }
    return false;
}

size_t DecodeUtf16(std::span<const char16_t> units, SurrogateAccumulator& pending,
    std::span<char32_t> out)
{
    size_t written = 0u;
    size_t index = 0u;

    const auto emit = [&](char32_t value) -> bool
        {
            if (written >= out.size())
                return false;
            out[written++] = value;
            return true;
        };

    // Deliver any BMP unit that a previous Feed deferred (it arrived while a high surrogate was
    // still unresolved). A pending HIGH surrogate is deliberately NOT flushed here: DecodeUtf16 is
    // called once per native message, and WM_CHAR delivers a surrogate pair as two separate
    // messages. Flushing the half at the end of every call (as an earlier version did) turned each
    // message into U+FFFD and destroyed the pair. Resolution happens either when the next message
    // completes it, or at an explicit boundary via FlushPending.
    if (pending.hasPendingBmp)
    {
        char32_t deferred = 0;
        if (pending.FlushPending(deferred) && !emit(deferred))
            return written;
    }

    while (index < units.size())
    {
        char32_t value = 0;
        const bool complete = pending.Feed(units[index], value);
        ++index;
        if (complete && !emit(value))
            return written;
    }

    return written;
}

size_t DecodeSingleCharUnit(char16_t unit, SurrogateAccumulator& pending, std::span<char32_t> out)
{
    return DecodeUtf16(std::span<const char16_t>(&unit, 1u), pending, out);
}

size_t EncodeUtf8(std::span<const char32_t> codepoints, std::span<char> out,
    std::span<uint32_t> codePointBoundaryOffsets)
{
    size_t bytes = 0u;
    if (!codePointBoundaryOffsets.empty())
        codePointBoundaryOffsets[0] = 0u;

    // Encode a single code point into `out` only if the whole sequence fits. A partially written
    // sequence would leave bytes that the boundary table does not describe, so the write is
    // all-or-nothing: the caller either gets a complete code point or nothing.
    const auto putSequence = [&](const char* encoded, size_t length) -> bool
        {
            if (bytes + length > out.size())
                return false;
            for (size_t i = 0; i < length; ++i)
                out[bytes + i] = encoded[i];
            bytes += length;
            return true;
        };

    for (size_t i = 0; i < codepoints.size(); ++i)
    {
        const char32_t cp = codepoints[i];
        char encoded[4];
        size_t length = 0u;

        if (cp < 0x80u)
        {
            encoded[0] = static_cast<char>(cp);
            length = 1u;
        }
        else if (cp < 0x800u)
        {
            encoded[0] = static_cast<char>(0xC0u | (cp >> 6));
            encoded[1] = static_cast<char>(0x80u | (cp & 0x3Fu));
            length = 2u;
        }
        else if (cp < 0x10000u)
        {
            encoded[0] = static_cast<char>(0xE0u | (cp >> 12));
            encoded[1] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
            encoded[2] = static_cast<char>(0x80u | (cp & 0x3Fu));
            length = 3u;
        }
        else
        {
            encoded[0] = static_cast<char>(0xF0u | (cp >> 18));
            encoded[1] = static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu));
            encoded[2] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
            encoded[3] = static_cast<char>(0x80u | (cp & 0x3Fu));
            length = 4u;
        }

        if (!putSequence(encoded, length))
            return bytes;
        if (i + 1u < codePointBoundaryOffsets.size())
            codePointBoundaryOffsets[i + 1u] = static_cast<uint32_t>(bytes);
    }
    return bytes;
}

size_t Standardize(const NativeTextMaterial& material, std::span<StandardTextEvent> out)
{
    if (out.empty())
        return 0u;

    using Kind = StandardTextEvent::Kind;
    StandardTextEvent event;
    event.compositionCursor = material.compositionCursor;

    switch (material.kind)
    {
    case NativeTextSourceKind::CompositionStart:
        event.kind = Kind::SessionStart;
        out[0] = event;
        return 1u;

    case NativeTextSourceKind::CompositionEnd:
        event.kind = Kind::SessionEnd;
        out[0] = event;
        return 1u;

    case NativeTextSourceKind::Cancelled:
        event.kind = Kind::Cancel;
        out[0] = event;
        return 1u;

    case NativeTextSourceKind::CompositionUpdate:
        event.kind = Kind::CompositionUpdate;
        break;

    case NativeTextSourceKind::CompositionResult:
    case NativeTextSourceKind::ImeChar:
    case NativeTextSourceKind::Char:
    default:
        event.kind = Kind::Commit;
        break;
    }

    if (material.codepoints.empty())
        return 0u;

    std::string utf8;
    utf8.resize(material.codepoints.size() * 4u);
    std::vector<uint32_t> boundaries(material.codepoints.size() + 1u, 0u);
    const size_t bytes = EncodeUtf8(material.codepoints,
        std::span<char>(utf8.data(), utf8.size()),
        std::span<uint32_t>(boundaries.data(), boundaries.size()));
    utf8.resize(bytes);

    event.utf8 = std::move(utf8);
    // Commit replaces nothing: it is an insertion at the caret. A composition update replaces the
    // provider's previous pre-edit range, which the caller supplies; material itself is unsigned.
    event.replaceBeforeBytes = 0u;
    event.replaceAfterBytes = 0u;

    out[0] = std::move(event);
    return 1u;
}
} // namespace NLS::Windowing
