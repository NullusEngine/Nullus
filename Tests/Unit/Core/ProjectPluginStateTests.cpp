#include <gtest/gtest.h>

#include "Plugins/ProjectPluginState.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
namespace fs = std::filesystem;
using namespace NLS::Plugins;

class ScopedTree
{
public:
    ScopedTree()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_plugin_state_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        fs::create_directories(m_root);
    }

    ~ScopedTree()
    {
        std::error_code ignored;
        fs::remove_all(m_root, ignored);
    }

    ScopedTree(const ScopedTree&) = delete;
    ScopedTree& operator=(const ScopedTree&) = delete;

    [[nodiscard]] const fs::path& Root() const { return m_root; }

    /// Write a project plugin-state file, creating Packages/ if needed.
    void WriteState(const std::string& name, const std::string& contents)
    {
        fs::create_directories(m_root / "Packages");
        std::ofstream(m_root / "Packages" / name, std::ios::binary) << contents;
    }

private:
    fs::path m_root;
};
} // namespace

TEST(ProjectPluginStateTests, TheRecognisedFileSetIsExactlyTheDocumentedFive)
{
    // IsProjectPluginStateFile gates which names a recovery journal may touch, so its answer is a security-ish
    // boundary: a name outside the set is refused with "invalid recovery file name".
    for (const char* name : { "manifest.json", "packages-lock.json", "plugins.json",
             "resolved-plugins.json", "build-trust.json" })
    {
        EXPECT_TRUE(IsProjectPluginStateFile(name)) << name << " must be recognised";
    }

    // Names that look adjacent but are not part of the state, including one that would let a journal write
    // outside Packages/.
    EXPECT_FALSE(IsProjectPluginStateFile("state.json"));
    EXPECT_FALSE(IsProjectPluginStateFile("template.json"));
    EXPECT_FALSE(IsProjectPluginStateFile("../escape.json"));
    EXPECT_FALSE(IsProjectPluginStateFile(""));
}

TEST(ProjectPluginStateTests, AProjectWithNoStateFilesStillFingerprints)
{
    // Every one of the five files is absent, so every Read is skipped. An implementation that read unconditionally
    // would throw on the first one.
    ScopedTree tree;
    const std::string fingerprint = ProjectPluginStateFingerprintLocked(tree.Root());

    EXPECT_FALSE(fingerprint.empty()) << "the fingerprint must be produced even with no state files";
    EXPECT_EQ(fingerprint.size(), 64u) << "a SHA-256 hex digest is 64 characters";
}

TEST(ProjectPluginStateTests, TheFingerprintIsStableAcrossRepeatedCalls)
{
    // A fingerprint that changed on every call would invalidate every cache keyed on it.
    ScopedTree tree;
    tree.WriteState("manifest.json", "{}");

    const std::string first = ProjectPluginStateFingerprintLocked(tree.Root());
    const std::string second = ProjectPluginStateFingerprintLocked(tree.Root());
    EXPECT_EQ(first, second);
}

TEST(ProjectPluginStateTests, AddingAnEmptyStateFileChangesTheFingerprint)
{
    // THE ASSERTION THE MIGRATION COULD BREAK. If the "<missing>" substitution were removed, an absent file and an
    // empty file would both contribute zero bytes, and this test would fail -- which is the point. An existence
    // change must be visible in the fingerprint, or a cache would keep serving a stale result after a file appeared.
    ScopedTree tree;
    const std::string withoutFile = ProjectPluginStateFingerprintLocked(tree.Root());

    tree.WriteState("manifest.json", "");
    const std::string withEmptyFile = ProjectPluginStateFingerprintLocked(tree.Root());

    EXPECT_NE(withEmptyFile, withoutFile)
        << "an empty file must not hash the same as an absent one";
}

TEST(ProjectPluginStateTests, ContentChangesTheFingerprint)
{
    // Size and bytes both feed the hash; a one-character change must be visible.
    ScopedTree tree;
    tree.WriteState("manifest.json", "{}");
    const std::string a = ProjectPluginStateFingerprintLocked(tree.Root());

    tree.WriteState("manifest.json", "{} ");
    const std::string b = ProjectPluginStateFingerprintLocked(tree.Root());

    EXPECT_NE(a, b) << "a trailing byte change must alter the fingerprint";
}

TEST(ProjectPluginStateTests, DifferentFileNamesWithTheSameContentDiffer)
{
    // The hash input includes the NAME, so the same bytes under two different state files must not collide.
    ScopedTree tree;
    tree.WriteState("manifest.json", "same-bytes");
    const std::string manifestOnly = ProjectPluginStateFingerprintLocked(tree.Root());

    fs::remove(tree.Root() / "Packages" / "manifest.json");
    tree.WriteState("plugins.json", "same-bytes");
    const std::string pluginsOnly = ProjectPluginStateFingerprintLocked(tree.Root());

    EXPECT_NE(manifestOnly, pluginsOnly)
        << "the file name must participate in the hash, or two different states could produce one fingerprint";
}
