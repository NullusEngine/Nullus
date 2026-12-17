#include "UI/Documents/BuildSignature.h"

#include <gtest/gtest.h>

// The signature a panel uses to decide whether its content changed.
//
// This is a small type with one property that matters: two different contents must not produce the same
// signature. A collision means a panel skips a rebuild and its content silently stops updating -- a bug that
// shows up as stale text on screen and takes a while to trace back to string concatenation. The tests below are
// mostly about that, plus the two states a signature must distinguish from "unchanged": first build, and a
// forced invalidation.

namespace NLS::UI
{
TEST(BuildSignatureTests, TheFirstSignatureIsAlwaysAChange)
{
    // A panel's first frame has no tree to compare against, so it has to build.
    BuildSignature signature;
    signature.Reset();
    EXPECT_TRUE(signature.Changed());
}

TEST(BuildSignatureTests, CommittingMakesAnIdenticalSignatureUnchanged)
{
    BuildSignature signature;
    signature.Reset();
    signature.Append(std::string_view("row"));
    signature.Append(uint64_t{7});

    ASSERT_TRUE(signature.Changed());
    signature.Commit();
    EXPECT_FALSE(signature.Changed());

    // Composing the same values again is the case a panel hits every frame.
    signature.Reset();
    signature.Append(std::string_view("row"));
    signature.Append(uint64_t{7});
    EXPECT_FALSE(signature.Changed());
}

TEST(BuildSignatureTests, ADifferentValueIsAChange)
{
    BuildSignature signature;
    signature.Reset();
    signature.Append(std::string_view("a"));
    signature.Commit();

    signature.Reset();
    signature.Append(std::string_view("b"));
    EXPECT_TRUE(signature.Changed());
}

TEST(BuildSignatureTests, ConcatenationOrderCannotCollide)
{
    // "ab" + "c" against "a" + "bc": a naive concatenation folds both to the same string, so the panel would
    // skip a rebuild when the labels genuinely changed.
    BuildSignature first;
    first.Reset();
    first.Append(std::string_view("ab"));
    first.Append(std::string_view("c"));
    first.Commit();

    BuildSignature second;
    second.Reset();
    second.Append(std::string_view("a"));
    second.Append(std::string_view("bc"));
    EXPECT_TRUE(second.Changed());
}

TEST(BuildSignatureTests, AnEmptyValueStillSeparates)
{
    // A panel folding an empty label is ordinary -- an unnamed row, a search field with nothing in it. Two
    // empty labels in a row must not be indistinguishable from one.
    BuildSignature one;
    one.Reset();
    one.Append(std::string_view("row"));
    one.Append(std::string_view(""));
    one.Commit();

    BuildSignature two;
    two.Reset();
    two.Append(std::string_view("row"));
    EXPECT_TRUE(two.Changed());
}

TEST(BuildSignatureTests, ANumericBorderCannotCollide)
{
    // "1" then "23" against "12" then "3". Without a separator both fold the same.
    BuildSignature first;
    first.Reset();
    first.Append(uint64_t{1});
    first.Append(uint64_t{23});
    first.Commit();

    BuildSignature second;
    second.Reset();
    second.Append(uint64_t{12});
    second.Append(uint64_t{3});
    EXPECT_TRUE(second.Changed());
}

TEST(BuildSignatureTests, ADoubleIsFoldedByItsPrintedValue)
{
    // A double that differs in the last bit of its mantissa is not a change a builder can act on; folding the
    // bits would rebuild a tree for a value that prints identically.
    BuildSignature signature;
    signature.Reset();
    signature.Append(1.5, 3u);
    signature.Commit();
    EXPECT_FALSE(signature.Changed());

    // The same object, because a signature only means anything against the one it committed.
    signature.Reset();
    signature.Append(1.6, 3u);
    EXPECT_TRUE(signature.Changed());
}

TEST(BuildSignatureTests, ABooleanIsADistinctValue)
{
    BuildSignature first;
    first.Reset();
    first.Append(true);
    first.Commit();

    BuildSignature second;
    second.Reset();
    second.Append(false);
    EXPECT_TRUE(second.Changed());
}

TEST(BuildSignatureTests, InvalidatingForcesTheNextBuild)
{
    // A model reload that keeps the same labels, a theme change, a host resize: the tree is not what the
    // signature describes, and the signature cannot see why.
    BuildSignature signature;
    signature.Reset();
    signature.Append(std::string_view("unchanged"));
    signature.Commit();
    ASSERT_FALSE(signature.Changed());

    signature.Invalidate();
    EXPECT_TRUE(signature.Changed());
}

TEST(BuildSignatureTests, CommittingClearsTheForcedInvalidation)
{
    // A build that ran because it was forced must not force the next one too, or the panel would rebuild every
    // frame from then on.
    BuildSignature signature;
    signature.Reset();
    signature.Append(std::string_view("same"));
    signature.Commit();
    signature.Invalidate();
    ASSERT_TRUE(signature.Changed());

    signature.Commit();
    EXPECT_FALSE(signature.Changed());
}

TEST(BuildSignatureTests, ResettingClearsTheForcedFlag)
{
    // Reset starts a new signature, so whatever forced the previous one does not carry into the new composition.
    // A signature that is already identical to the committed one reports unchanged after the reset.
    BuildSignature signature;
    signature.Reset();
    signature.Append(std::string_view("same"));
    signature.Commit();
    ASSERT_FALSE(signature.Changed());

    signature.Invalidate();
    ASSERT_TRUE(signature.Changed());

    signature.Reset();
    signature.Append(std::string_view("same"));
    EXPECT_FALSE(signature.Changed());
}

TEST(BuildSignatureTests, TheComposedAndCommittedSignaturesAreInspectable)
{
    // A panel that logs why it rebuilt needs to print what changed; a test asserting a rebuild needs the same.
    BuildSignature signature;
    signature.Reset();
    signature.Append(std::string_view("value"));
    const auto composed = signature.Get();
    EXPECT_FALSE(composed.empty());

    signature.Commit();
    EXPECT_EQ(signature.GetLastCommitted(), composed);
}
} // namespace NLS::UI
