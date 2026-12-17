#include <gtest/gtest.h>

#include "Build/ArchiveWriter.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
namespace fs = std::filesystem;

/// A temporary directory that removes itself.
class ScopedTree
{
public:
    ScopedTree()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_archive_rebuild_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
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

    /// A directory of files to package. `tag` distinguishes the two payloads in the rebuild test.
    fs::path MakePayload(const std::string& name, const std::string& tag)
    {
        const fs::path payload = m_root / ("payload_" + name);
        fs::create_directories(payload);
        std::ofstream(payload / (name + ".txt")) << tag;
        return payload;
    }

private:
    fs::path m_root;
};
} // namespace

TEST(ArchiveRebuildTests, RebuildingOverAnExistingArchiveReplacesItRatherThanFailing)
{
    // The case the old remove-then-rename handled wrongly and the first version of the fix broke outright:
    // std::filesystem::rename does not overwrite on Windows, so a writer using a bare Move fails here.
    ScopedTree tree;
    const fs::path archivePath = tree.Root() / "package.zip";

    // ---- first archive
    {
        const fs::path payload = tree.MakePayload("first", "first-contents");
        NLS::Build::ZipArchiveWriter writer(archivePath);
        std::string error;
        ASSERT_TRUE(writer.AddDirectory("data", payload, &error)) << error;
        ASSERT_TRUE(writer.Write(&error)) << error;
    }
    ASSERT_TRUE(fs::exists(archivePath)) << "the first archive was not written";
    const auto firstSize = fs::file_size(archivePath);

    // ---- rebuild at the SAME path with different contents
    {
        const fs::path payload = tree.MakePayload("second", "second-contents");
        NLS::Build::ZipArchiveWriter writer(archivePath);
        std::string error;
        ASSERT_TRUE(writer.AddDirectory("data", payload, &error)) << error;
        ASSERT_TRUE(writer.Write(&error))
            << "rebuilding over an existing archive must succeed, not fail on the rename: " << error;
    }

    ASSERT_TRUE(fs::exists(archivePath)) << "the rebuilt archive is missing";
    EXPECT_NE(fs::file_size(archivePath), 0u) << "the rebuilt archive is empty";

    // The intermediate names must not survive a successful commit.
    EXPECT_FALSE(fs::exists(archivePath.string() + ".new"))
        << ".new residue means the final rename did not complete";
    EXPECT_FALSE(fs::exists(archivePath.string() + ".old"))
        << ".old residue means the displaced archive was never cleaned up";

    // Size comparison is a weak signal but catches the specific failure of leaving the OLD archive in place
    // while reporting success -- which is what a skipped final rename would produce.
    EXPECT_NE(fs::file_size(archivePath), firstSize)
        << "if the archive still has its first size, the rebuild did not actually replace it";
}

TEST(ArchiveRebuildTests, WritingIntoAMissingParentDirectoryCreatesIt)
{
    // The migration moved the parent creation into the facade and turned its failure into a named diagnostic,
    // so the SUCCESS path needs covering: a two-level missing parent must be created, not reported as an error.
    ScopedTree tree;
    const fs::path archivePath = tree.Root() / "deep" / "nested" / "package.zip";
    ASSERT_FALSE(fs::exists(archivePath.parent_path())) << "precondition: the parent must not exist yet";

    const fs::path payload = tree.MakePayload("deep", "deep-contents");
    NLS::Build::ZipArchiveWriter writer(archivePath);
    std::string error;
    ASSERT_TRUE(writer.AddDirectory("data", payload, &error)) << error;
    ASSERT_TRUE(writer.Write(&error)) << "writing into a missing parent must create it: " << error;

    EXPECT_TRUE(fs::exists(archivePath));
    EXPECT_NE(fs::file_size(archivePath), 0u);
}

TEST(ArchiveRebuildTests, AFirstWriteCreatesNoIntermediateFiles)
{
    // The three-step sequence runs even when there is no previous archive to displace. A first write must not
    // leave .old behind, and must not require one to exist.
    ScopedTree tree;
    const fs::path archivePath = tree.Root() / "fresh.zip";

    const fs::path payload = tree.MakePayload("fresh", "fresh-contents");
    NLS::Build::ZipArchiveWriter writer(archivePath);
    std::string error;
    ASSERT_TRUE(writer.AddDirectory("data", payload, &error)) << error;
    ASSERT_TRUE(writer.Write(&error)) << error;

    EXPECT_TRUE(fs::exists(archivePath));
    EXPECT_FALSE(fs::exists(archivePath.string() + ".old"));
    EXPECT_FALSE(fs::exists(archivePath.string() + ".new"));
}
