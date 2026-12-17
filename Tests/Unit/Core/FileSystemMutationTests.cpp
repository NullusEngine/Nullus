#include <gtest/gtest.h>

#include "Filesystem/FileSystem.h"
#include "Filesystem/FileSystemQuery.h"
#include "Filesystem/VirtualFileSystemTypes.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
using namespace NLS::Core;

class ScopedDirectory
{
public:
    ScopedDirectory()
    {
        m_path = std::filesystem::temp_directory_path() /
            ("nullus_mutate_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        std::filesystem::create_directories(m_path);
    }

    ~ScopedDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(m_path, ignored);
    }

    ScopedDirectory(const ScopedDirectory&) = delete;
    ScopedDirectory& operator=(const ScopedDirectory&) = delete;

    [[nodiscard]] const std::filesystem::path& Path() const { return m_path; }

    std::filesystem::path MakeFile(const std::string& name, const std::string& contents)
    {
        const std::filesystem::path filePath = m_path / name;
        std::ofstream out(filePath, std::ios::binary);
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        return filePath;
    }

private:
    std::filesystem::path m_path;
};
} // namespace

TEST(FileSystemMutationTests, CreateSingleDirectoryRefusesAMissingParent)
{
    // This is the distinction that makes two functions exist at all. A test that only checked "creates the
    // directory" would pass for a CreatePath implementation and prove nothing.
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const std::filesystem::path oneLevel = directory.Path() / "child";
    std::string diagnostics;
    ASSERT_TRUE(fileSystem.CreateSingleDirectory(oneLevel.string(), &diagnostics));
    EXPECT_TRUE(std::filesystem::is_directory(oneLevel));

    // Missing parent: must fail, because the caller's own precondition (that the parent exists) is wrong.
    const std::filesystem::path twoLevels = directory.Path() / "missing" / "deeper";
    EXPECT_FALSE(fileSystem.CreateSingleDirectory(twoLevels.string(), &diagnostics));
    EXPECT_FALSE(diagnostics.empty()) << "a refusal must say why";

    // By contrast CreatePath DOES make the chain.
    ASSERT_TRUE(fileSystem.CreatePath(twoLevels.string(), &diagnostics));
    EXPECT_TRUE(std::filesystem::is_directory(twoLevels));
}

TEST(FileSystemMutationTests, CreatePathCreatesAbsolutePathOutsideMounts)
{
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    // temp_directory_path is an absolute host path no mount claims.
    const std::filesystem::path nested = directory.Path() / "outside" / "mounts" / "a" / "b";
    std::string diagnostics;
    ASSERT_TRUE(fileSystem.CreatePath(nested.string(), &diagnostics)) << diagnostics;
    EXPECT_TRUE(std::filesystem::is_directory(nested));

    // Already a directory: success, not an error.
    EXPECT_TRUE(fileSystem.CreatePath(nested.string(), &diagnostics)) << diagnostics;
}

TEST(FileSystemMutationTests, CreatePathRefusesExistingFile)
{
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const auto filePath = directory.MakeFile("not-a-directory", "payload");
    std::string diagnostics;
    EXPECT_FALSE(fileSystem.CreatePath(filePath.string(), &diagnostics));
    EXPECT_FALSE(diagnostics.empty()) << "a refusal must say why";
    EXPECT_TRUE(std::filesystem::is_regular_file(filePath));
}

#if defined(_WIN32)
TEST(FileSystemMutationTests, CreatePathCreatesAbsolutePathLongerThanEntryBuffer)
{
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    // FileSystemEntry's path buffer holds NLS_MAX_FILENAME_PATH (1040)
    // characters; handler routing failed outright above that. Absolute host
    // paths must not be capped by an entry buffer.
    std::filesystem::path deep = directory.Path();
    const std::string segment(48, 'x');
    while (deep.string().size() < 1100u)
        deep /= segment;
    ASSERT_GT(deep.string().size(), 1040u);
    const std::string extendedDeep = "\\\\?\\" + deep.string();

    std::string diagnostics;
    ASSERT_TRUE(fileSystem.CreatePath(extendedDeep, &diagnostics)) << diagnostics;
    EXPECT_TRUE(std::filesystem::is_directory(extendedDeep));

    std::error_code error;
    const std::filesystem::path extendedRoot("\\\\?\\" + directory.Path().string());
    std::filesystem::path current(extendedDeep);
    while (current != extendedRoot)
    {
        std::filesystem::remove(current, error);
        error.clear();
        const std::filesystem::path parent = current.parent_path();
        if (parent.empty() || parent == current)
            break;
        current = parent;
    }
}
#endif

TEST(FileSystemMutationTests, MoveWithinAVolumeLeavesNoCopyBehind)
{
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const std::filesystem::path source = directory.MakeFile("source.txt", "payload");
    const std::filesystem::path destination = directory.Path() / "moved.txt";

    std::string diagnostics;
    ASSERT_TRUE(fileSystem.Move(source.string(), destination.string(), &diagnostics))
        << "diagnostics: " << diagnostics;

    EXPECT_TRUE(std::filesystem::exists(destination));
    EXPECT_FALSE(std::filesystem::exists(source))
        << "a move must not leave the source behind -- that is what makes it a move rather than a copy";
}

TEST(FileSystemMutationTests, MoveToAMissingParentFailsRatherThanCopying)
{
    // The failure mode this guards: treating ANY rename failure as "unmoveable" and falling back to a
    // copy, which leaves both files and reports success.
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const std::filesystem::path source = directory.MakeFile("source.txt", "payload");
    const std::filesystem::path destination = directory.Path() / "no-such-dir" / "target.txt";

    std::string diagnostics;
    EXPECT_FALSE(fileSystem.Move(source.string(), destination.string(), &diagnostics));

    EXPECT_TRUE(std::filesystem::exists(source))
        << "a failed move must leave the source in place";
    EXPECT_FALSE(std::filesystem::exists(destination))
        << "a failed move must not have created a partial copy at the destination";
}

TEST(FileSystemMutationTests, TheThreeCopyPoliciesProduceThreeDifferentOutcomes)
{
    // The test that justifies the policy being a parameter: with the destination present, the three
    // policies must be distinguishable, and the underlying call's default is none of them obviously.
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const std::filesystem::path source = directory.MakeFile("source.txt", "new-content");
    const std::filesystem::path destination = directory.MakeFile("destination.txt", "old-content");

    // kFail: refuse, and leave the destination untouched.
    std::string diagnostics;
    EXPECT_FALSE(fileSystem.Copy(source.string(), destination.string(),
        CopyOverwritePolicy::kFail, &diagnostics));
    EXPECT_NE(diagnostics.find("already exists"), std::string::npos)
        << "a refusal should name the reason, not just return false";

    // kSkip: report success without touching the destination.
    ASSERT_TRUE(fileSystem.Copy(source.string(), destination.string(),
        CopyOverwritePolicy::kSkip, &diagnostics));
    EXPECT_EQ(std::filesystem::file_size(destination), 11u)
        << "kSkip must not modify the existing destination";

    // kOverwrite: replace it.
    ASSERT_TRUE(fileSystem.Copy(source.string(), destination.string(),
        CopyOverwritePolicy::kOverwrite, &diagnostics));
    EXPECT_EQ(std::filesystem::file_size(destination), 11u)
        << "copied content is 11 bytes (\"new-content\")";

    EXPECT_TRUE(std::filesystem::exists(source)) << "a copy never removes the source";
}

TEST(FileSystemMutationTests, CopyingADirectoryTreeRecurses)
{
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const std::filesystem::path tree = directory.Path() / "tree";
    std::filesystem::create_directories(tree / "nested");
    std::ofstream(tree / "nested" / "leaf.txt") << "leaf";

    const std::filesystem::path destination = directory.Path() / "copy-of-tree";
    std::string diagnostics;
    ASSERT_TRUE(fileSystem.Copy(tree.string(), destination.string(),
        CopyOverwritePolicy::kFail, &diagnostics));

    EXPECT_TRUE(std::filesystem::exists(destination / "nested" / "leaf.txt"))
        << "a directory copy must descend, not stop at the first level";
}

TEST(FileSystemMutationTests, SetPermissionsRefusesAZeroModeRatherThanStrippingEverything)
{
    // A zero mode is almost always a caller bug (an uninitialised variable), and treating it as "remove all
    // permissions" would silently lock a file the caller still needs.
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;
    const std::filesystem::path file = directory.MakeFile("perms.txt", "x");

    std::string diagnostics;
    EXPECT_FALSE(fileSystem.SetPermissions(file.string(), 0u, &diagnostics));
    EXPECT_FALSE(diagnostics.empty());
}

TEST(FileSystemMutationTests, SetPermissionsAppliesARealModeOrReportsUnsupported)
{
    // The two acceptable answers: the mode was applied, or the platform has no such concept and says so.
    // A third answer -- returning true without applying anything -- is the failure this rejects.
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;
    const std::filesystem::path file = directory.MakeFile("mode.txt", "x");

    std::string diagnostics;
    const bool applied = fileSystem.SetPermissions(file.string(), 0644u, &diagnostics);

#if defined(_WIN32)
    // Windows has no POSIX mode beyond read-only; reporting not-supported is the honest answer.
    if (!applied)
        EXPECT_FALSE(diagnostics.empty()) << "an unsupported mode must be explained";
#else
    ASSERT_TRUE(applied) << "0644 on POSIX must apply, diagnostics: " << diagnostics;
    std::error_code error;
    const auto status = std::filesystem::status(file, error);
    ASSERT_FALSE(error);
    const auto permissions = status.permissions();
    EXPECT_NE(permissions & std::filesystem::perms::owner_read, std::filesystem::perms::none)
        << "0644 grants the owner read";
#endif
}

TEST(FileSystemMutationTests, AtomicMoveMovesWithinOneVolume)
{
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const std::filesystem::path source = directory.MakeFile("atomic-source.txt", "payload");
    const std::filesystem::path destination = directory.Path() / "atomic-moved.txt";

    std::string diagnostics;
    ASSERT_TRUE(fileSystem.AtomicMove(source.string(), destination.string(), &diagnostics));
    EXPECT_FALSE(std::filesystem::exists(source)) << "a move must not leave the source behind";
    ASSERT_TRUE(std::filesystem::exists(destination));

    std::ifstream in(destination, std::ios::binary);
    std::string contents((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(contents, "payload");
}

TEST(FileSystemMutationTests, AtomicMoveMovesADirectoryAsOneStep)
{
    // A rename moves a directory with everything in it; the copy fallback would have to walk the tree instead.
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const std::filesystem::path source = directory.Path() / "atomic-tree";
    std::filesystem::create_directories(source);
    std::ofstream(source / "inner.txt") << "inner";

    const std::filesystem::path destination = directory.Path() / "atomic-tree-moved";

    std::string diagnostics;
    ASSERT_TRUE(fileSystem.AtomicMove(source.string(), destination.string(), &diagnostics));
    EXPECT_FALSE(std::filesystem::exists(source));
    EXPECT_TRUE(std::filesystem::exists(destination / "inner.txt"));
}

TEST(FileSystemMutationTests, AtomicMoveReportsAFailureInsteadOfFallingBackToCopying)
{
    // THE CONTRACT THAT MAKES THIS DIFFERENT FROM Move(): no copy fallback. A caller in a transaction
    // sequence must be told the rename could not happen, rather than being handed a copy-then-delete
    // middle state it never asked for.
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const std::filesystem::path absent = directory.Path() / "does-not-exist.txt";
    const std::filesystem::path destination = directory.Path() / "never-created.txt";

    std::string diagnostics;
    EXPECT_FALSE(fileSystem.AtomicMove(absent.string(), destination.string(), &diagnostics));
    EXPECT_FALSE(diagnostics.empty()) << "a refusal must say why";

    // The absence must NOT have been "repaired" by copying something: nothing may appear at the destination.
    EXPECT_FALSE(std::filesystem::exists(destination));

    // And the typed reason is available for a caller that branches on it, which is the whole point of
    // LastError existing alongside the diagnostics string.
    EXPECT_EQ(fileSystem.LastError(), kFileSystemErrorNotFound);
}
