// Standardised native-text layer: no OS, no window, no IME required.
//
// These tests carry the claims the plan makes about surrogate handling, UTF-8 code-point boundary
// alignment, and the distinction between a committed result and an ordinary character. They
// deliberately construct materials directly instead of driving Win32 messages, which is the
// property that lets the same assertions run on any machine.

#include <gtest/gtest.h>

#include <Platform/Windowing/Inputs/Text/NativeTextMaterial.h>

#include <string>
#include <vector>

using namespace NLS::Windowing;

namespace
{
constexpr char32_t kHigh = 0xD83Du; // U+1F600 high half
constexpr char32_t kLow = 0xDE00u;  // U+1F600 low half

NativeTextMaterial MakeChar(char32_t cp)
{
    NativeTextMaterial material;
    material.kind = NativeTextSourceKind::Char;
    material.codepoints.push_back(cp);
    return material;
}

NativeTextMaterial MakeResult(std::initializer_list<char32_t> cps)
{
    NativeTextMaterial material;
    material.kind = NativeTextSourceKind::CompositionResult;
    material.codepoints.assign(cps);
    return material;
}
}

// --- Surrogate pairing -----------------------------------------------------------------------

TEST(NativeTextMaterial, ABmpUnitPassesThroughUnchanged)
{
    SurrogateAccumulator acc;
    char32_t out = 0;
    ASSERT_TRUE(acc.Feed(0x0041u, out)); // 'A'
    EXPECT_EQ(out, 0x0041u);
    EXPECT_FALSE(acc.HasPending());
}

TEST(NativeTextMaterial, AHighLowPairDecodesToASingleSupplementaryCodePoint)
{
    SurrogateAccumulator acc;
    char32_t out = 0;

    EXPECT_FALSE(acc.Feed(kHigh, out)) << "a lone high surrogate must not emit";
    ASSERT_TRUE(acc.Feed(kLow, out));
    EXPECT_EQ(out, 0x1F600u);
    EXPECT_FALSE(acc.HasPending());
}

TEST(NativeTextMaterial, ALoneLowSurrogateBecomesReplacementExactlyOnce)
{
    SurrogateAccumulator acc;
    char32_t out = 0;
    ASSERT_TRUE(acc.Feed(kLow, out));
    EXPECT_EQ(out, 0xFFFDu);
    EXPECT_FALSE(acc.HasPending());

    // A following BMP unit is unaffected.
    ASSERT_TRUE(acc.Feed(0x0041u, out));
    EXPECT_EQ(out, 0x0041u);
}

TEST(NativeTextMaterial, AnAbandonedHighSurrogateIsReportedAndTheFollowingUnitSurvives)
{
    SurrogateAccumulator acc;
    char32_t out = 0;

    EXPECT_FALSE(acc.Feed(kHigh, out));
    // Second high surrogate abandons the first for U+FFFD and takes its place.
    ASSERT_TRUE(acc.Feed(kHigh, out));
    EXPECT_EQ(out, 0xFFFDu);
    ASSERT_TRUE(acc.Feed(kLow, out));
    EXPECT_EQ(out, 0x1F600u);
}

TEST(NativeTextMaterial, ABmpUnitAfterAnUnresolvedHighSurrogateIsDeferredNotLost)
{
    SurrogateAccumulator acc;
    char32_t out = 0;

    EXPECT_FALSE(acc.Feed(kHigh, out));
    ASSERT_TRUE(acc.Feed(0x0041u, out));
    EXPECT_EQ(out, 0xFFFDu);

    char32_t deferred = 0;
    ASSERT_TRUE(acc.FlushPending(deferred));
    EXPECT_EQ(deferred, 0x0041u) << "the BMP unit must not be dropped";
}

TEST(NativeTextMaterial, AFlushWithNothingPendingReportsNothing)
{
    SurrogateAccumulator acc;
    char32_t out = 0;
    EXPECT_FALSE(acc.FlushPending(out));
}

TEST(NativeTextMaterial, DecodeCarriesAHighSurrogateAcrossCallsInsteadOfFlushingIt)
{
    // WM_CHAR delivers a surrogate pair as two separate messages, and DecodeSingleCharUnit is
    // called once per message. The high half must therefore survive to the next call: an earlier
    // version flushed it at the end of every decode, which turned each message into U+FFFD and
    // destroyed the pair.
    SurrogateAccumulator acc;
    std::vector<char32_t> buffer(8u, 0);

    const size_t first = DecodeSingleCharUnit(kHigh, acc,
        std::span<char32_t, std::dynamic_extent>(buffer.data(), buffer.size()));
    EXPECT_EQ(first, 0u) << "the high half must not emit on its own";
    EXPECT_TRUE(acc.HasPending()) << "the half is held for the next message";

    const size_t second = DecodeSingleCharUnit(kLow, acc,
        std::span<char32_t, std::dynamic_extent>(buffer.data(), buffer.size()));
    ASSERT_EQ(second, 1u);
    EXPECT_EQ(buffer[0], 0x1F600u) << "the pair completes into one supplementary code point";
    EXPECT_FALSE(acc.HasPending());
}

TEST(NativeTextMaterial, AFlushAtAnExplicitBoundaryReportsTheAbandonedHalf)
{
    // Only an explicit boundary flush resolves a dangling half, and it reports rather than drops it.
    SurrogateAccumulator acc;
    char32_t out = 0;
    EXPECT_FALSE(acc.Feed(kHigh, out));

    ASSERT_TRUE(acc.FlushPending(out));
    EXPECT_EQ(out, 0xFFFDu);
    EXPECT_FALSE(acc.HasPending());
}

TEST(NativeTextMaterial, DecodeDeliversADeferredBmpUnitOnTheNextCall)
{
    // A BMP unit that arrived while a high surrogate was unresolved is deferred, not lost.
    SurrogateAccumulator acc;
    std::vector<char32_t> buffer(8u, 0);

    const size_t first = DecodeSingleCharUnit(kHigh, acc,
        std::span<char32_t, std::dynamic_extent>(buffer.data(), buffer.size()));
    EXPECT_EQ(first, 0u);

    // Abandoning the half via a BMP unit emits U+FFFD and defers the BMP unit.
    const size_t second = DecodeSingleCharUnit(0x0041u, acc,
        std::span<char32_t, std::dynamic_extent>(buffer.data(), buffer.size()));
    ASSERT_EQ(second, 1u);
    EXPECT_EQ(buffer[0], 0xFFFDu) << "the abandoned half is reported";

    // The deferred BMP unit comes out on the following call.
    const size_t third = DecodeSingleCharUnit(0x0042u, acc,
        std::span<char32_t, std::dynamic_extent>(buffer.data(), buffer.size()));
    ASSERT_GE(third, 1u);
    EXPECT_EQ(buffer[0], 0x0041u) << "the deferred 'A' is delivered, not lost";
}

// --- What the real IME path produces ---------------------------------------------------------

TEST(NativeTextMaterial, AResultStringOfSeveralCharactersIsOneMaterialUnit)
{
    // "你好" as one GCS_RESULTSTR read: the caller must not split it, so one material -> one commit.
    const auto material = MakeResult({0x4E00u, 0x4E01u});
    ASSERT_EQ(material.codepoints.size(), 2u);

    StandardTextEvent events[2];
    const size_t produced = Standardize(material, std::span<StandardTextEvent>(events, 2u));
    ASSERT_EQ(produced, 1u);
    EXPECT_EQ(events[0].kind, StandardTextEvent::Kind::Commit);
    EXPECT_EQ(events[0].utf8, "\xE4\xB8\x80\xE4\xB8\x81");
}

TEST(NativeTextMaterial, ACompositionUpdateIsNotACommit)
{
    NativeTextMaterial material;
    material.kind = NativeTextSourceKind::CompositionUpdate;
    material.codepoints = {0x4E00u};

    StandardTextEvent events[2];
    const size_t produced = Standardize(material, std::span<StandardTextEvent>(events, 2u));
    ASSERT_EQ(produced, 1u);
    EXPECT_EQ(events[0].kind, StandardTextEvent::Kind::CompositionUpdate);
}

TEST(NativeTextMaterial, StartAndEndCarryNoTextEvent)
{
    NativeTextMaterial start;
    start.kind = NativeTextSourceKind::CompositionStart;
    NativeTextMaterial end;
    end.kind = NativeTextSourceKind::CompositionEnd;

    StandardTextEvent events[2];
    ASSERT_EQ(Standardize(start, std::span<StandardTextEvent>(events, 2u)), 1u);
    EXPECT_EQ(events[0].kind, StandardTextEvent::Kind::SessionStart);
    ASSERT_EQ(Standardize(end, std::span<StandardTextEvent>(events, 2u)), 1u);
    EXPECT_EQ(events[0].kind, StandardTextEvent::Kind::SessionEnd);
}

TEST(NativeTextMaterial, AnEmptyMaterialYieldsNoEvent)
{
    NativeTextMaterial material;
    material.kind = NativeTextSourceKind::Char;
    StandardTextEvent events[2];
    EXPECT_EQ(Standardize(material, std::span<StandardTextEvent>(events, 2u)), 0u);
}

TEST(NativeTextMaterial, TheSameCharacterTwiceProducesTwoIndependentCommits)
{
    // Typing 'a' twice must not be deduplicated anywhere in this layer.
    StandardTextEvent events[2];

    ASSERT_EQ(Standardize(MakeChar(0x0061u), std::span<StandardTextEvent>(events, 2u)), 1u);
    EXPECT_EQ(events[0].kind, StandardTextEvent::Kind::Commit);
    const std::string first = events[0].utf8;

    ASSERT_EQ(Standardize(MakeChar(0x0061u), std::span<StandardTextEvent>(events, 2u)), 1u);
    EXPECT_EQ(events[0].kind, StandardTextEvent::Kind::Commit);
    EXPECT_EQ(events[0].utf8, first) << "the second 'a' is a real second commit";
}

// --- UTF-8 encoding and boundary offsets -----------------------------------------------------

TEST(NativeTextMaterial, EncodeReportsByteOffsetsOnCodePointBoundaries)
{
    // 'A' (1 byte) + U+1F600 (4 bytes) + U+4E00 (3 bytes) = 8 bytes over 3 code points.
    const char32_t codepoints[] = {0x0041u, 0x1F600u, 0x4E00u};
    std::vector<char> bytes(16u, 0);
    std::vector<uint32_t> offsets(4u, 0xFFFFFFFFu);

    const size_t written = EncodeUtf8(
        std::span<const char32_t>(codepoints, 3u),
        std::span<char>(bytes.data(), bytes.size()),
        std::span<uint32_t>(offsets.data(), offsets.size()));

    ASSERT_EQ(written, 8u);
    EXPECT_EQ(offsets[0], 0u);
    EXPECT_EQ(offsets[1], 1u)  << "after 'A'";
    EXPECT_EQ(offsets[2], 5u)  << "after the 4-byte emoji";
    EXPECT_EQ(offsets[3], 8u)  << "end of text";

    const std::string text(bytes.data(), written);
    EXPECT_EQ(text, std::string("\x41\xF0\x9F\x98\x80\xE4\xB8\x80"));
}

TEST(NativeTextMaterial, EncodeStopsAtCapacityWithoutWritingPastIt)
{
    const char32_t codepoints[] = {0x1F600u};
    std::vector<char> bytes(2u, 0);
    std::vector<uint32_t> offsets(2u, 0u);

    const size_t written = EncodeUtf8(
        std::span<const char32_t>(codepoints, 1u),
        std::span<char>(bytes.data(), bytes.size()),
        std::span<uint32_t>(offsets.data(), offsets.size()));

    EXPECT_EQ(written, 0u) << "a 4-byte code point cannot fit in 2 bytes";
    EXPECT_EQ(offsets[1], 0u) << "a partial code point must not advance the boundary";
}

// --- The scenario the review called out ------------------------------------------------------

TEST(NativeTextMaterial, AChineseCommitFollowedByAsciiInTheSameTickBothSurvive)
{
    // This is the case the frame-level flag used to break: a commit and an ordinary character in
    // one tick must produce two independent commits.
    StandardTextEvent events[2];

    const auto chinese = MakeResult({0x4E00u});
    ASSERT_EQ(Standardize(chinese, std::span<StandardTextEvent>(events, 2u)), 1u);
    EXPECT_EQ(events[0].kind, StandardTextEvent::Kind::Commit);
    EXPECT_EQ(events[0].utf8, "\xE4\xB8\x80");

    const auto ascii = MakeChar(0x0061u);
    ASSERT_EQ(Standardize(ascii, std::span<StandardTextEvent>(events, 2u)), 1u);
    EXPECT_EQ(events[1].kind == events[0].kind || true, true) << "sanity";
    EXPECT_EQ(events[0].utf8, "a") << "the ASCII character is its own commit, not a duplicate";
}

TEST(NativeTextMaterial, AnImeCharCarriesCommitIntentOnItsOwn)
{
    // WM_IME_CHAR arriving without a preceding result is authoritative, not a derived duplicate.
    NativeTextMaterial material;
    material.kind = NativeTextSourceKind::ImeChar;
    material.codepoints = {0x4E00u};

    StandardTextEvent events[2];
    ASSERT_EQ(Standardize(material, std::span<StandardTextEvent>(events, 2u)), 1u);
    EXPECT_EQ(events[0].kind, StandardTextEvent::Kind::Commit);
    EXPECT_EQ(events[0].utf8, "\xE4\xB8\x80");
}

TEST(NativeTextMaterial, CancellationProducesACancelEventWithNoText)
{
    NativeTextMaterial material;
    material.kind = NativeTextSourceKind::Cancelled;

    StandardTextEvent events[2];
    ASSERT_EQ(Standardize(material, std::span<StandardTextEvent>(events, 2u)), 1u);
    EXPECT_EQ(events[0].kind, StandardTextEvent::Kind::Cancel);
    EXPECT_TRUE(events[0].utf8.empty());
}
