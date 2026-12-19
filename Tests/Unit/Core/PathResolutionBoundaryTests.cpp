#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
namespace fs = std::filesystem;

/**
 * A temporary tree with a symlink pointing outside its own root.
 *
 * Deleting it must not follow the link: remove_all on the tree would otherwise be able to reach the sibling
 * directory on platforms where it follows symlinks, so the symlink is removed FIRST.
 */
class SymlinkEscapeFixture
{
public:
    SymlinkEscapeFixture()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_pathboundary_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        // The escape target is a SIBLING of the root: a link to a directory inside the root would resolve
        // back under it and the containment check would have nothing to reject.
        m_outside = m_root.string() + "_outside";
        fs::create_directories(m_root / "inside");
        fs::create_directories(m_outside);
        std::ofstream(m_root / "inside" / "file.txt") << "inside";
        std::ofstream(m_outside / "secret.txt") << "secret";

        std::error_code error;
        fs::create_directory_symlink(m_outside, m_root / "link", error);
        m_symlinkCreated = !error;
    }

    ~SymlinkEscapeFixture()
    {
        std::error_code ignored;
        // Remove the LINK first, so cleanup cannot traverse it.
        fs::remove(m_root / "link", ignored);
        fs::remove_all(m_root, ignored);
        fs::remove_all(m_outside, ignored);
    }

    SymlinkEscapeFixture(const SymlinkEscapeFixture&) = delete;
    SymlinkEscapeFixture& operator=(const SymlinkEscapeFixture&) = delete;

    [[nodiscard]] const fs::path& Root() const { return m_root; }
    [[nodiscard]] bool SymlinkCreated() const { return m_symlinkCreated; }

private:
    fs::path m_root;
    fs::path m_outside;
    bool m_symlinkCreated = false;
};
} // namespace

TEST(PathResolutionBoundary, ASymlinkCanEscapeARootThatLooksLexicallyContained)
{
    // This is the whole reason the security-sensitive canonical/weakly_canonical sites are NOT migrated to a
    // pure-string algorithm. If this test ever fails, the recorded boundary in the plan needs re-reading.
    SymlinkEscapeFixture fixture;
    if (!fixture.SymlinkCreated())
        GTEST_SKIP() << "symlink creation is not permitted here (no developer mode / SeCreateSymbolicLink)";

    const fs::path candidate = fixture.Root() / "link" / "secret.txt";

    // Pure-string normalisation keeps the path lexically inside the root.
    const fs::path lexical = candidate.lexically_normal();
    const fs::path lexicalRelative = lexical.lexically_relative(fixture.Root());
    ASSERT_FALSE(lexicalRelative.empty());
    ASSERT_FALSE(lexicalRelative.is_absolute());
    EXPECT_NE(*lexicalRelative.begin(), fs::path(".."))
        << "a string-only algorithm reports this path as contained -- which is the trap";

    // Resolving follows the symlink, so the real location is outside.
    std::error_code error;
    const fs::path resolved = fs::weakly_canonical(candidate, error);
    ASSERT_FALSE(error);

    const fs::path resolvedRelative = resolved.lexically_relative(
        fs::weakly_canonical(fixture.Root(), error));
    ASSERT_FALSE(error);

    // Either the relative walk leaves with "..", or the result is not under the root at all.
    const bool escaped = resolvedRelative.empty() ||
        resolvedRelative.is_absolute() ||
        *resolvedRelative.begin() == fs::path("..");
    EXPECT_TRUE(escaped)
        << "weakly_canonical must reveal the escape that lexically_normal hides"
        << "\n  lexical:  " << lexical.generic_string()
        << "\n  resolved: " << resolved.generic_string();
}

TEST(PathResolutionBoundary, TheContainmentCheckCanonicalWouldAcceptRejectsTheSymlinkCase)
{
    // Reproduces the shape used by the security sites (resolved + lexically_relative + ".." test) and shows it
    // correctly rejects the escape. This is the behaviour that must not be replaced by a lexical check.
    SymlinkEscapeFixture fixture;
    if (!fixture.SymlinkCreated())
        GTEST_SKIP() << "symlink creation is not permitted here";

    std::error_code error;
    const fs::path canonicalRoot = fs::canonical(fixture.Root(), error);
    ASSERT_FALSE(error);

    const fs::path resolved = fs::weakly_canonical(fixture.Root() / "link" / "secret.txt", error);
    ASSERT_FALSE(error);

    const fs::path inside = resolved.lexically_relative(canonicalRoot);
    const bool contained = !inside.empty() && !inside.is_absolute() &&
        *inside.begin() != fs::path("..");

    EXPECT_FALSE(contained)
        << "the canonical form of this path is outside the root, so containment must be false";

    // And the symmetric case: a genuinely inside path IS contained, so the check is not simply always-false.
    const fs::path genuine = fs::weakly_canonical(fixture.Root() / "inside" / "file.txt", error);
    ASSERT_FALSE(error);
    const fs::path genuineInside = genuine.lexically_relative(canonicalRoot);
    EXPECT_TRUE(!genuineInside.empty() && !genuineInside.is_absolute() &&
        *genuineInside.begin() != fs::path(".."))
        << "a real inside path must still be accepted, or the check rejects everything";
}
