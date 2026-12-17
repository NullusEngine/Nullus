#include <gtest/gtest.h>

#include "Core/Filesystem/FileSystem.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
namespace fs = std::filesystem;
using namespace NLS::Core;

/// A temporary tree with a unique host root name, unmounted on destruction.
class ScopedMount
{
public:
    ScopedMount()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_mount_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        fs::create_directories(m_root / "Content");
        m_hostRoot = "mount-test-" + std::to_string(reinterpret_cast<uintptr_t>(this));
    }

    ~ScopedMount()
    {
        // Always unmount: the content-source table is process-wide, and a leaked mount would silently change what
        // other tests resolve.
        GetFileSystem().UnmountHandler(m_hostRoot);
        std::error_code ignored;
        fs::remove_all(m_root, ignored);
    }

    ScopedMount(const ScopedMount&) = delete;
    ScopedMount& operator=(const ScopedMount&) = delete;

    [[nodiscard]] const fs::path& Root() const { return m_root; }
    [[nodiscard]] const std::string& HostRoot() const { return m_hostRoot; }
    [[nodiscard]] fs::path ContentDirectory() const { return m_root / "Content"; }

private:
    fs::path m_root;
    std::string m_hostRoot;
};
} // namespace

TEST(FileSystemMountTests, MountingARealDirectoryMakesItMounted)
{
    // The positive case. Without this, the negative assertions elsewhere could be satisfied by a facade that never
    // mounts anything at all.
    ScopedMount scope;

    std::string diagnostics;
    const bool mounted = GetFileSystem().MountHandler(
        scope.HostRoot(), scope.ContentDirectory().string(), &diagnostics);

    ASSERT_TRUE(mounted) << "mounting an existing directory failed: " << diagnostics;
    EXPECT_TRUE(GetFileSystem().IsMounted(scope.HostRoot()))
        << "a successfully mounted host root must report as mounted";
}

TEST(FileSystemMountTests, MountingAMissingPathFailsAndMountsNothing)
{
    // MountHandler must not report success for a source it could not open. A facade that returned true unconditionally
    // would pass the positive test above but fail this one.
    ScopedMount scope;
    const std::string absent = (scope.Root() / "does-not-exist").string();
    ASSERT_FALSE(fs::exists(absent)) << "precondition";

    std::string diagnostics;
    const bool mounted = GetFileSystem().MountHandler(scope.HostRoot(), absent, &diagnostics);

    EXPECT_FALSE(mounted) << "mounting a non-existent path must fail";
    EXPECT_FALSE(GetFileSystem().IsMounted(scope.HostRoot()))
        << "a failed mount must not leave the host root mounted";
}

TEST(FileSystemMountTests, UnmountingClearsTheMountAndIsIdempotent)
{
    ScopedMount scope;
    std::string diagnostics;
    ASSERT_TRUE(GetFileSystem().MountHandler(
        scope.HostRoot(), scope.ContentDirectory().string(), &diagnostics)) << diagnostics;
    ASSERT_TRUE(GetFileSystem().IsMounted(scope.HostRoot())) << "precondition";

    EXPECT_TRUE(GetFileSystem().UnmountHandler(scope.HostRoot()));
    EXPECT_FALSE(GetFileSystem().IsMounted(scope.HostRoot()))
        << "an unmounted host root must stop reporting as mounted";

    // Teardown paths unmount unconditionally, so a second call must not be an error.
    EXPECT_NO_THROW(GetFileSystem().UnmountHandler(scope.HostRoot()))
        << "unmounting a host root that is not mounted must not throw";
}

TEST(FileSystemMountTests, AnUnmountedPathIsNotMounted)
{
    // IsMounted must be a real query, not something that always answers true.
    ScopedMount scope;
    const std::string neverMounted = "never-mounted-" + std::to_string(reinterpret_cast<uintptr_t>(&scope));
    EXPECT_FALSE(GetFileSystem().IsMounted(neverMounted))
        << "a host root that was never mounted must report as not mounted";
}

TEST(FileSystemMountTests, MoveToTrashRemovesAnExistingFile)
{
    // MoveToTrash defaults to Delete(data, true) in the handler. The assertion is that the file is gone and nothing
    // throws -- not where it went, because a handler with no trash support deletes in place by design.
    ScopedMount scope;
    const fs::path file = scope.Root() / "trash-me.txt";
    std::ofstream(file) << "content";
    ASSERT_TRUE(fs::exists(file)) << "precondition";

    std::string diagnostics;
    EXPECT_NO_THROW(GetFileSystem().MoveToTrash(file.string(), &diagnostics));
    EXPECT_FALSE(fs::exists(file))
        << "MoveToTrash on an existing file must remove it";
}

TEST(FileSystemMountTests, MoveToTrashOnAnAbsentPathDoesNotThrow)
{
    // Callers invoke cleanup paths unconditionally. An absent path must be a quiet failure, not an exception.
    ScopedMount scope;
    const std::string absent = (scope.Root() / "not-here.txt").string();
    ASSERT_FALSE(fs::exists(absent)) << "precondition";

    std::string diagnostics;
    EXPECT_NO_THROW(GetFileSystem().MoveToTrash(absent, &diagnostics))
        << "MoveToTrash on an absent path must not throw";
    EXPECT_FALSE(fs::exists(absent));
}
