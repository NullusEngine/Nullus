#include <gtest/gtest.h>

#include "Filesystem/FileSystem.h"
#include "Filesystem/VirtualFileSystemTypes.h"
#include "Platform/SystemInfo.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
using namespace NLS::Core;

/// A temporary directory that removes itself.
class ScopedDirectory
{
public:
    ScopedDirectory()
    {
        m_path = std::filesystem::temp_directory_path() /
            ("nullus_facade_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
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

private:
    std::filesystem::path m_path;
};
} // namespace

TEST(FileSystemFacadeTests, TheUserDataFolderMatchesSystemInfo)
{
    // Compared against SystemInfo rather than a literal, so the test fails when the two DIVERGE rather than
    // merely when both move. A literal would keep passing while two sources of truth drifted together.
    FileSystem& fileSystem = GetFileSystem();
    EXPECT_EQ(fileSystem.GetUserAppDataFolder(), NLS::Platform::GetPersistentDataPath())
        << "the facade must delegate, not keep its own answer";
    EXPECT_FALSE(fileSystem.GetUserAppDataFolder().empty())
        << "an empty user data folder would make every write land in the working directory";
}

TEST(FileSystemFacadeTests, TheCacheFolderMatchesSystemInfo)
{
    FileSystem& fileSystem = GetFileSystem();
    EXPECT_EQ(fileSystem.GetUserAppCacheFolder(), NLS::Platform::GetTemporaryCachePath());
    EXPECT_FALSE(fileSystem.GetUserAppCacheFolder().empty());
}

TEST(FileSystemFacadeTests, TheSharedDataFolderMatchesSystemInfo)
{
    FileSystem& fileSystem = GetFileSystem();
    EXPECT_EQ(fileSystem.GetSharedApplicationDataFolder(),
        NLS::Platform::GetCommonPersistentDataPath());
}

TEST(FileSystemFacadeTests, TheExecutablePathIsAnAbsoluteExistingFile)
{
    // The one accessor genuinely new in this stage. Its value must be usable as a path, which means absolute
    // and pointing at something that exists -- not merely non-empty.
    FileSystem& fileSystem = GetFileSystem();
    const std::string executable = fileSystem.GetExecutablePath();

    ASSERT_FALSE(executable.empty()) << "the platform could not report its own executable";
    EXPECT_TRUE(std::filesystem::path(executable).is_absolute())
        << "a relative executable path cannot be used to locate sibling files";
    EXPECT_TRUE(std::filesystem::exists(executable))
        << "the reported executable does not exist, so the detection is wrong";
}

TEST(FileSystemFacadeTests, TheApplicationPathFallsBackToTheExecutableAndFollowsTheOverride)
{
    FileSystem& fileSystem = GetFileSystem();

    // Fallback: with no override set, the application path IS the executable.
    EXPECT_EQ(fileSystem.GetApplicationPath(), fileSystem.GetExecutablePath());

    // Override: an explicitly set path is returned verbatim, and the folder follows it.
    const std::string overridePath =
        (std::filesystem::temp_directory_path() / "nullus_facade_override" / "app.bin").string();
    fileSystem.SetApplicationPath(overridePath);
    EXPECT_EQ(fileSystem.GetApplicationPath(), overridePath);
    EXPECT_EQ(fileSystem.GetApplicationFolder(),
        (std::filesystem::path(overridePath).parent_path()).string());

    // Restore so a later test in the same process is not affected by this one's override.
    fileSystem.SetApplicationPath({});
    EXPECT_EQ(fileSystem.GetApplicationPath(), fileSystem.GetExecutablePath());
}

TEST(FileSystemFacadeTests, TheManagedAndContentsPathsAreEmptyRatherThanPlausible)
{
    // These two have no meaning in this codebase. Empty is the honest answer and callers test for it; a
    // plausible path that does not exist would send callers looking for a directory that was never there.
    FileSystem& fileSystem = GetFileSystem();
    EXPECT_TRUE(fileSystem.GetApplicationManagedPath().empty());
    EXPECT_TRUE(fileSystem.GetApplicationContentsPath().empty());
}

TEST(FileSystemFacadeTests, TheCurrentDirectoryRoundTrips)
{
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const std::string original = fileSystem.CurrentDirectory();
    ASSERT_FALSE(original.empty());

    fileSystem.ChangeCurrentDirectory(directory.Path().string());
    EXPECT_EQ(fileSystem.CurrentDirectory(), std::filesystem::canonical(directory.Path()).string())
        << "setting the working directory did not take effect";

    // Restoring must return the previous value AND actually restore it.
    fileSystem.ChangeCurrentDirectory(original);
    EXPECT_EQ(fileSystem.CurrentDirectory(), original);
}

TEST(FileSystemFacadeTests, ToAbsoluteMakesRelativePathsAbsoluteAndLeavesAbsoluteOnesAlone)
{
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const std::string absolute = std::filesystem::absolute(directory.Path()).string();
    EXPECT_EQ(fileSystem.ToAbsolute(absolute.c_str()), absolute)
        << "an already-absolute path must be returned unchanged";

    const std::string relative = fileSystem.ToAbsolute("relative/test.txt");
    EXPECT_TRUE(std::filesystem::path(relative).is_absolute());

    EXPECT_TRUE(fileSystem.IsAbsoluteFilePath(absolute.c_str()));
    EXPECT_FALSE(fileSystem.IsAbsoluteFilePath("relative/test.txt"));

    // A null path must not crash; it reports a plain false.
    EXPECT_FALSE(fileSystem.IsAbsoluteFilePath(nullptr));
}

TEST(FileSystemFacadeTests, TheSizeAndEnumerationAgreeWithTheQuerySurface)
{
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    // A zero-byte file is a legitimate result, not "unknown".
    const std::filesystem::path emptyFile = directory.Path() / "empty.txt";
    std::ofstream(emptyFile).close();

    ASSERT_TRUE(fileSystem.GetSizeAtPath(emptyFile.string()).has_value());
    EXPECT_EQ(fileSystem.GetSizeAtPath(emptyFile.string()).value(), 0u)
        << "a zero-byte file is a real size, not an absent one";

    EXPECT_FALSE(fileSystem.GetSizeAtPath((directory.Path() / "absent.txt").string()).has_value());

    FileEntryInfoList entries;
    ASSERT_TRUE(fileSystem.Enumerate(directory.Path().string(), &entries, false));
    EXPECT_GE(entries.size(), 1u) << "the file just created should be listed";

    // Not a directory: the walk reports false rather than returning an empty success.
    EXPECT_FALSE(fileSystem.Enumerate(emptyFile.string(), &entries, false));
}

TEST(FileSystemFacadeTests, CreateAndDeleteRoundTrip)
{
    FileSystem& fileSystem = GetFileSystem();
    ScopedDirectory directory;

    const std::string nested = (directory.Path() / "a" / "b" / "c").string();
    ASSERT_TRUE(fileSystem.CreatePath(nested));
    EXPECT_TRUE(std::filesystem::is_directory(nested)) << "CreatePath must create every missing parent";

    std::string diagnostics;
    ASSERT_TRUE(fileSystem.Delete((directory.Path() / "a").string(), true, &diagnostics));
    EXPECT_FALSE(std::filesystem::exists(directory.Path() / "a"));

    // Deleting something absent is not an error worth crashing on, but the caller must learn it failed.
    EXPECT_FALSE(fileSystem.Delete((directory.Path() / "absent").string(), true, &diagnostics));
    EXPECT_FALSE(diagnostics.empty()) << "a failed delete should say why";
}
