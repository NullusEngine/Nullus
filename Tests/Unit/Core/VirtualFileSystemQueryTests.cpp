#include <gtest/gtest.h>

#include "Filesystem/FileSystemQuery.h"
#include "Filesystem/VirtualFileSystemTypes.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{
using namespace NLS::Core;

/// A temporary directory that removes itself, so a failing assertion cannot leave junk behind.
class ScopedDirectory
{
public:
    ScopedDirectory()
    {
        m_path = std::filesystem::temp_directory_path() /
            ("nullus_vfs_query_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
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

    /// Create a file with the given contents and return its path.
    std::filesystem::path MakeFile(const std::string& name, const std::string& contents)
    {
        const std::filesystem::path filePath = m_path / name;
        std::ofstream out(filePath, std::ios::binary);
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        out.close();
        return filePath;
    }

private:
    std::filesystem::path m_path;
};
} // namespace

TEST(FilesystemQueryTests, ADirectoryAndAMissingPathAreDistinguishable)
{
    // Both report "not a regular file". The typed result separates them, which a bool cannot.
    ScopedDirectory directory;

    const StatusResult onDirectory = FilesystemQuery::IsRegularFile(directory.Path());
    EXPECT_FALSE(onDirectory.Ok() && onDirectory.value);
    EXPECT_EQ(onDirectory.error, kFileSystemErrorSuccess)
        << "the path exists and it simply is not a file, so the QUERY succeeded";
    EXPECT_FALSE(onDirectory.value);

    const StatusResult onMissing = FilesystemQuery::IsRegularFile(
        directory.Path() / "does-not-exist");
    EXPECT_EQ(onMissing.error, kFileSystemErrorNotFound)
        << "a missing path must be attributable, not a bare false";
    EXPECT_FALSE(onMissing.value);
}

TEST(FilesystemQueryTests, AZeroByteFileAndAMissingFileAreDistinguishable)
{
    // Both a zero-byte file and an absent file are "size 0" to a bool-returning API that ignores its
    // out-parameter. This is the bug the typed result exists to prevent.
    ScopedDirectory directory;
    const std::filesystem::path emptyFile = directory.MakeFile("empty.txt", "");

    const QueryResult<uint64_t> emptySize = FilesystemQuery::FileSize(emptyFile);
    ASSERT_TRUE(emptySize.Ok()) << "a zero-byte file is a successful query";
    EXPECT_EQ(emptySize.value, 0u);

    const QueryResult<uint64_t> missingSize = FilesystemQuery::FileSize(
        directory.Path() / "does-not-exist");
    EXPECT_FALSE(missingSize.Ok());
    EXPECT_EQ(missingSize.error, kFileSystemErrorNotFound);

    // The two answers are identical (0), and yet only one is a success. That is the distinction.
    EXPECT_EQ(emptySize.value, missingSize.value);
    EXPECT_NE(emptySize.Ok(), missingSize.Ok());
}

TEST(FilesystemQueryTests, ARealFileReportsItsActualSize)
{
    ScopedDirectory directory;
    const std::filesystem::path file = directory.MakeFile("data.bin", "1234567890");

    const QueryResult<uint64_t> size = FilesystemQuery::FileSize(file);
    ASSERT_TRUE(size.Ok());
    EXPECT_EQ(size.value, 10u);

    const StatusResult isFile = FilesystemQuery::IsRegularFile(file);
    ASSERT_TRUE(isFile.Ok());
    EXPECT_TRUE(isFile.value);
}

TEST(FilesystemQueryTests, ADirectoryIsReportedAsADirectory)
{
    ScopedDirectory directory;

    const StatusResult isDirectory = FilesystemQuery::IsDirectory(directory.Path());
    ASSERT_TRUE(isDirectory.Ok());
    EXPECT_TRUE(isDirectory.value);

    // And the converse: a regular file is not a directory, and that is a clean "no" rather than a failure.
    const std::filesystem::path file = directory.MakeFile("file.txt", "x");
    const StatusResult fileIsDirectory = FilesystemQuery::IsDirectory(file);
    EXPECT_FALSE(fileIsDirectory.value);
    EXPECT_EQ(fileIsDirectory.error, kFileSystemErrorSuccess)
        << "the query succeeded; the answer is simply no";
}

TEST(FilesystemQueryTests, ExistsReportsNotFoundRatherThanAnAnonymousFalse)
{
    ScopedDirectory directory;
    const std::filesystem::path file = directory.MakeFile("present.txt", "x");

    const StatusResult present = FilesystemQuery::Exists(file);
    EXPECT_TRUE(present.Ok());
    EXPECT_TRUE(present.value);
    EXPECT_EQ(present.error, kFileSystemErrorSuccess);

    const StatusResult absent = FilesystemQuery::Exists(directory.Path() / "absent.txt");
    EXPECT_FALSE(absent.Ok());
    EXPECT_EQ(absent.error, kFileSystemErrorNotFound);
}

TEST(FilesystemQueryTests, LastWriteTimeIsAttributable)
{
    ScopedDirectory directory;
    const std::filesystem::path file = directory.MakeFile("stamped.txt", "x");

    const QueryResult<NLS::Time::DateTime> timestamp = FilesystemQuery::LastWriteTime(file);
    ASSERT_TRUE(timestamp.Ok()) << "an existing file must report a time";

    // The value must be a real instant, not the epoch, so a caller comparing timestamps is comparing
    // modification times rather than a default.
    EXPECT_GT(timestamp.value.GetSecondsSinceUnixEpoch(), 1600000000u)
        << "the reported time must be a plausible modification time";

    const QueryResult<NLS::Time::DateTime> missing = FilesystemQuery::LastWriteTime(
        directory.Path() / "absent.txt");
    EXPECT_FALSE(missing.Ok());
    EXPECT_EQ(missing.error, kFileSystemErrorNotFound);
}

TEST(FilesystemQueryTests, AnErrorCodeMapsToTheTypedVocabulary)
{
    // Migrating a call site means converting its existing error_code path, so the mapping has to be
    // available on its own and has to preserve the distinctions callers act on.
    std::string diagnostics;

    EXPECT_EQ(FilesystemQuery::FromErrorCode(
        std::make_error_code(std::errc::no_such_file_or_directory), &diagnostics),
        kFileSystemErrorNotFound);
    EXPECT_FALSE(diagnostics.empty()) << "the platform message is kept as detail";

    EXPECT_EQ(FilesystemQuery::FromErrorCode(
        std::make_error_code(std::errc::permission_denied), nullptr),
        kFileSystemErrorAccessDenied);

    EXPECT_EQ(FilesystemQuery::FromErrorCode(
        std::make_error_code(std::errc::file_exists), nullptr),
        kFileSystemErrorAlreadyExists);

    EXPECT_EQ(FilesystemQuery::FromErrorCode(std::make_error_code(std::errc{}), nullptr),
        kFileSystemErrorSuccess) << "no error code means success";

    // A code with no specific mapping must not be reported as a specific cause.
    EXPECT_EQ(FilesystemQuery::FromErrorCode(
        std::make_error_code(std::errc::io_error), nullptr),
        kFileSystemErrorUnknown);
}

TEST(FilesystemQueryTests, EveryErrorHasAName)
{
    // Assertion messages print the name, so a missing case would produce an unhelpful failure at exactly
    // the moment someone needs to understand it.
    for (int error = kFileSystemErrorSuccess; error <= kFileSystemErrorNotSupported; ++error)
    {
        const char* name = FilesystemQuery::DescribeError(static_cast<FileSystemError>(error));
        ASSERT_NE(name, nullptr);
        EXPECT_GT(std::strlen(name), 0u) << "error value " << error << " has no name";
    }
}
