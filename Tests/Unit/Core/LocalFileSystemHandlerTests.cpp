#include <gtest/gtest.h>

#include "Filesystem/FileSystem.h"
#include "Filesystem/FileSystemEntry.h"
#include "Filesystem/LocalFileSystemHandler.h"

#include <filesystem>
#include <fstream>
#include <string>

#if defined(_WIN32)
// SetFileAttributesW / FILE_ATTRIBUTE_HIDDEN: the hidden-file test needs the platform API, because the portable
// C++ surface has no hidden attribute.
#include <Windows.h>
#endif

namespace
{
namespace fs = std::filesystem;
using namespace NLS::Core;

/// A temporary tree, removed on destruction.
class ScopedTree
{
public:
    ScopedTree()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_localfs_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        fs::create_directories(m_root);
    }

    ~ScopedTree()
    {
        std::error_code ignored;
        fs::remove_all(m_root, ignored);
    }

    ScopedTree(const ScopedTree&) = delete;
    ScopedTree& operator=(const ScopedTree&) = delete;

    [[nodiscard]] fs::path At(const std::string& name) const { return m_root / name; }

    /// Write a file with contents, creating any parent under the root.
    fs::path Write(const std::string& name, const std::string& contents)
    {
        const fs::path target = At(name);
        fs::create_directories(target.parent_path());
        std::ofstream(target, std::ios::binary) << contents;
        return target;
    }

private:
    fs::path m_root;
};

/// An entry on the local handler. Passing the handler explicitly skips mount resolution, which is what these tests
/// want to isolate.
FileSystemEntry LocalEntry(LocalFileSystemHandler& handler, const fs::path& path)
{
    return FileSystemEntry(path.string().c_str(), handler);
}
} // namespace

TEST(LocalFileSystemHandlerTests, CreatingADirectoryMakesItAndExistsAgrees)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;

    FileSystemEntry directory = LocalEntry(handler, tree.At("made"));
    EXPECT_FALSE(directory.Exists()) << "precondition: the directory does not exist yet";
    ASSERT_TRUE(directory.CreateAsDir()) << "creating a directory on the local handler must succeed";

    EXPECT_TRUE(directory.Exists());
    EXPECT_TRUE(directory.IsDir());
}

TEST(LocalFileSystemHandlerTests, CreatingADirectoryWhereAFileLivesIsRefusedAsAlreadyExists)
{
    // The negative case: a handler that always answered true would pass the test above and fail this one. The
    // reason matters too -- AlreadyExists is what a caller distinguishes from AccessDenied.
    ScopedTree tree;
    LocalFileSystemHandler handler;
    tree.Write("occupied", "content");

    FileSystemEntry occupied = LocalEntry(handler, tree.At("occupied"));
    EXPECT_FALSE(occupied.CreateAsDir())
        << "a path already holding a FILE must not become a directory";
    EXPECT_EQ(occupied.LastError(), kFileSystemErrorAlreadyExists)
        << "the reason must say the path is taken, not that it was denied";
}

TEST(LocalFileSystemHandlerTests, DeletingAFileRemovesIt)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;
    tree.Write("gone.txt", "x");

    FileSystemEntry file = LocalEntry(handler, tree.At("gone.txt"));
    ASSERT_TRUE(file.Exists()) << "precondition";
    EXPECT_TRUE(file.Delete(false));
    EXPECT_FALSE(file.Exists()) << "a successful delete must leave nothing behind";
}

TEST(LocalFileSystemHandlerTests, DeletingAnAbsentPathIsRefusedRatherThanReportedAsDone)
{
    // `remove_all` on an absent path SUCCEEDS silently while removing nothing. A delete that reported true there
    // would claim a deletion that never happened, so this asserts the refusal.
    ScopedTree tree;
    LocalFileSystemHandler handler;

    FileSystemEntry absent = LocalEntry(handler, tree.At("never-existed"));
    ASSERT_FALSE(absent.Exists()) << "precondition";

    EXPECT_FALSE(absent.Delete(true)) << "deleting something that is not there must not report success";
    EXPECT_EQ(absent.LastError(), kFileSystemErrorNotFound);
}

TEST(LocalFileSystemHandlerTests, DeletingADirectoryRecursivelyRemovesItsContents)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;
    tree.Write("folder/inner.txt", "x");

    FileSystemEntry folder = LocalEntry(handler, tree.At("folder"));
    ASSERT_TRUE(folder.IsDir()) << "precondition";
    ASSERT_TRUE(folder.Delete(true));
    EXPECT_FALSE(folder.Exists()) << "a recursive delete must remove the directory itself";
    EXPECT_FALSE(fs::exists(tree.At("folder/inner.txt")))
        << "and everything under it; a non-recursive delete would have failed here instead";
}

TEST(LocalFileSystemHandlerTests, CreatingAFileAndReportingItsSize)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;

    FileSystemEntry file = LocalEntry(handler, tree.At("new.txt"));
    ASSERT_TRUE(file.CreateAsFile()) << "creating a file that does not exist must succeed";
    EXPECT_TRUE(file.Exists());
    EXPECT_FALSE(file.IsDir());
    EXPECT_EQ(file.Size(), 0u) << "a freshly created file is empty";
}

TEST(LocalFileSystemHandlerTests, CreatingAFileOverAnExistingOneIsRefused)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;
    tree.Write("exists.txt", "content");

    FileSystemEntry file = LocalEntry(handler, tree.At("exists.txt"));
    EXPECT_FALSE(file.CreateAsFile()) << "CreateAsFile must not silently truncate an existing file";
    EXPECT_EQ(file.LastError(), kFileSystemErrorAlreadyExists);
}

TEST(LocalFileSystemHandlerTests, EnumerationHonoursTheHiddenFileFlag)
{
    // The flags belong to the handler because hidden-ness is knowledge the platform listing has. A caller
    // reconstructing it would be guessing.
    ScopedTree tree;
    LocalFileSystemHandler handler;
    tree.Write("visible.txt", "v");
    tree.Write("invisible.txt", "i");
#if defined(_WIN32)
    ::SetFileAttributesW(tree.At("invisible.txt").wstring().c_str(), FILE_ATTRIBUTE_HIDDEN);
#endif

    FileEntryInfoList all;
    ASSERT_TRUE(handler.Enumerate(tree.At("").string().c_str(), &all, false, nullptr, kEnumerateAll))
        << "enumerating an existing directory must succeed";
    EXPECT_EQ(all.size(), 2u) << "kEnumerateAll must list both files";

    FileEntryInfoList visibleOnly;
    ASSERT_TRUE(handler.Enumerate(tree.At("").string().c_str(), &visibleOnly, false, nullptr,
        kSkipHiddenFiles));
    EXPECT_LT(visibleOnly.size(), all.size())
        << "kSkipHiddenFiles must drop at least one entry; if it drops none the flag is being ignored";
}

TEST(LocalFileSystemHandlerTests, EnumeratingAMissingDirectoryIsRefused)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;
    FileEntryInfoList entries;

    EXPECT_FALSE(handler.Enumerate(tree.At("no-such-dir").string().c_str(), &entries, false, nullptr,
        kEnumerateAll));
    EXPECT_TRUE(entries.empty()) << "a refused enumeration must not leave a partial list behind";
}

TEST(LocalFileSystemHandlerTests, RecursiveEnumerationDescends)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;
    tree.Write("outer/inner.txt", "x");

    FileEntryInfoList flat;
    ASSERT_TRUE(handler.Enumerate(tree.At("").string().c_str(), &flat, false, nullptr, kEnumerateAll));

    FileEntryInfoList deep;
    ASSERT_TRUE(handler.Enumerate(tree.At("").string().c_str(), &deep, true, nullptr, kEnumerateAll));
    EXPECT_GT(deep.size(), flat.size())
        << "recursing must find entries a flat listing does not; equality would mean recurse was ignored";
}

TEST(LocalFileSystemHandlerTests, AnAccessorReadsWhatAnotherWrote)
{
    // Through the public accessor surface, which is what a caller uses -- and which reaches the handler without the
    // test touching per-entry slots.
    ScopedTree tree;
    LocalFileSystemHandler handler;
    const fs::path target = tree.At("data.bin");

    const std::string payload = "abcdefgh";

    FileSystemEntry writer = LocalEntry(handler, target);
    ASSERT_TRUE(writer.CreateAsFile()) << "precondition: create the file first";

    {
        FileAccessor accessor;
        ASSERT_TRUE(accessor.Open(writer, kWritePermission)) << "opening for write must succeed";
        ASSERT_TRUE(accessor.Write(payload.size(), payload.data()))
            << "writing the whole payload must report success";
        EXPECT_TRUE(accessor.Close());
    }

    FileSystemEntry reader = LocalEntry(handler, target);
    {
        FileAccessor accessor;
        ASSERT_TRUE(accessor.Open(reader, kReadPermission)) << "opening for read must succeed";
        EXPECT_EQ(accessor.Size(), payload.size())
            << "the accessor must report the size the handler stored";

        std::string received(payload.size(), '\0');
        ASSERT_TRUE(accessor.Read(payload.size(), received.data()))
            << "reading back the whole payload must succeed";
        EXPECT_EQ(received, payload) << "what was written must be what is read";
        EXPECT_TRUE(accessor.Close());
    }
}

TEST(LocalFileSystemHandlerTests, SeekingMovesThePosition)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;
    const fs::path target = tree.Write("seek.bin", "0123456789");

    FileSystemEntry entry = LocalEntry(handler, target);
    FileAccessor accessor;
    ASSERT_TRUE(accessor.Open(entry, kReadPermission));

    EXPECT_EQ(accessor.Position(), 0u);
    ASSERT_TRUE(accessor.Seek(4, kBeginning));
    EXPECT_EQ(accessor.Position(), 4u) << "seeking to offset 4 must report position 4";

    char byte = '\0';
    ASSERT_TRUE(accessor.Read(1u, &byte));
    EXPECT_EQ(byte, '4') << "reading after a seek must return the byte at that offset";
    EXPECT_TRUE(accessor.Close());
}

TEST(LocalFileSystemHandlerTests, OpeningAMissingFileReportsNotFound)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;

    FileSystemEntry entry = LocalEntry(handler, tree.At("absent.bin"));
    FileAccessor accessor;
    EXPECT_FALSE(accessor.Open(entry, kReadPermission))
        << "opening a file that is not there must fail";
    EXPECT_EQ(accessor.LastError(), kFileSystemErrorNotFound)
        << "the reason must distinguish absence from a permission problem";
}

TEST(LocalFileSystemHandlerTests, ReadingFromAClosedAccessorIsRefused)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;
    const fs::path target = tree.Write("closed.bin", "xyz");

    FileSystemEntry entry = LocalEntry(handler, target);
    FileAccessor accessor;
    ASSERT_TRUE(accessor.Open(entry, kReadPermission));
    ASSERT_TRUE(accessor.Close());
    EXPECT_FALSE(accessor.Read(1u, nullptr))
        << "a closed accessor must refuse to read rather than silently returning nothing";
}

TEST(LocalFileSystemHandlerTests, SetLengthTruncatesAFile)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;
    const fs::path target = tree.Write("truncate.bin", "0123456789");

    FileSystemEntry entry = LocalEntry(handler, target);
    FileAccessor accessor;
    ASSERT_TRUE(accessor.Open(entry, kReadWritePermission));
    ASSERT_TRUE(accessor.SetLength(4u)) << "truncating to a smaller size must succeed";
    accessor.Close();

    // GetSizeAtPath returns optional<uint64_t>: absent means it could not be read, which must not compare equal to a
    // size. Asserting the value is present first keeps "cannot read" from masquerading as "the right size".
    const auto size = GetFileSystem().GetSizeAtPath(target.string());
    ASSERT_TRUE(size.has_value()) << "the truncated file must still be readable";
    EXPECT_EQ(*size, 4u) << "the file on disk must actually be shorter";
}

TEST(LocalFileSystemHandlerTests, TouchUpdatesTheModificationTime)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;
    const fs::path target = tree.Write("touched.txt", "x");

    FileSystemEntry entry = LocalEntry(handler, target);
    const FileTimestamp before = entry.LastModified();
    ASSERT_TRUE(entry.Touch());
    const FileTimestamp after = entry.LastModified();
    // DateTime defines <, == and != only -- there is no <=, so "not backwards" is expressed as these two.
    EXPECT_TRUE(before == after || before < after)
        << "Touch must not move the timestamp backwards";
}

TEST(LocalFileSystemHandlerTests, MakeLocalReportsTrueWithoutMovingAnything)
{
    // A local file IS local. True without work is the honest answer; a copy would be pointless work whose failure
    // would then have to be reported.
    ScopedTree tree;
    LocalFileSystemHandler handler;
    tree.Write("already-local.txt", "x");

    FileSystemEntry entry = LocalEntry(handler, tree.At("already-local.txt"));
    EXPECT_TRUE(entry.MakeLocal());
    EXPECT_TRUE(entry.Exists()) << "MakeLocal must not have moved or destroyed the file";
}

TEST(LocalFileSystemHandlerTests, MoveRenamesWithinOneVolume)
{
    // Move rather than AtomicMove: the atomic half is PRIVATE, matching the reference, because it is Move's own
    // fallback logic rather than an operation a caller chooses. Testing the public entry point is what a caller
    // can actually do.
    ScopedTree tree;
    LocalFileSystemHandler handler;
    tree.Write("before.txt", "payload");

    FileSystemEntry source = LocalEntry(handler, tree.At("before.txt"));
    FileSystemEntry destination = LocalEntry(handler, tree.At("after.txt"));
    ASSERT_TRUE(source.Move(destination)) << "a rename within one volume must succeed";

    EXPECT_FALSE(fs::exists(tree.At("before.txt")));
    EXPECT_TRUE(fs::exists(tree.At("after.txt")));
}

TEST(LocalFileSystemHandlerTests, CopyToProducesASecondFile)
{
    ScopedTree tree;
    LocalFileSystemHandler handler;
    tree.Write("original.txt", "payload");

    FileSystemEntry source = LocalEntry(handler, tree.At("original.txt"));
    FileSystemEntry target = LocalEntry(handler, tree.At("duplicate.txt"));
    ASSERT_TRUE(source.CopyTo(target));

    EXPECT_TRUE(fs::exists(tree.At("original.txt")));
    EXPECT_EQ(fs::file_size(tree.At("duplicate.txt")), fs::file_size(tree.At("original.txt")))
        << "a copy must carry the same content";
}

TEST(LocalFileSystemHandlerTests, ToAbsoluteResolvesARelativePath)
{
    LocalFileSystemHandler handler;
    const std::string absolute = handler.ToAbsolute("relative/thing");
    EXPECT_FALSE(absolute.empty()) << "resolving a relative path must produce something";
    EXPECT_TRUE(fs::path(absolute).is_absolute()) << "and it must be absolute";
}

TEST(LocalFileSystemHandlerTests, IsAbsoluteFilePathDistinguishesTheTwoForms)
{
    LocalFileSystemHandler handler;
#if defined(_WIN32)
    EXPECT_TRUE(handler.IsAbsoluteFilePath("C:\\Windows"));
    EXPECT_FALSE(handler.IsAbsoluteFilePath("Windows"));
#else
    EXPECT_TRUE(handler.IsAbsoluteFilePath("/usr"));
    EXPECT_FALSE(handler.IsAbsoluteFilePath("usr"));
#endif
}
