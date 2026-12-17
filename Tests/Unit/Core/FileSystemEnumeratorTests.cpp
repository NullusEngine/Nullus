#include <gtest/gtest.h>

#include "Filesystem/FileSystem.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
namespace fs = std::filesystem;
using namespace NLS::Core;

class ScopedTree
{
public:
    ScopedTree()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_enum_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        fs::create_directories(m_root / "A");
        std::ofstream(m_root / "A" / "one.txt") << "1";
        std::ofstream(m_root / "A" / "two.txt") << "2";
    }

    ~ScopedTree()
    {
        std::error_code ignored;
        fs::remove_all(m_root, ignored);
    }

    ScopedTree(const ScopedTree&) = delete;
    ScopedTree& operator=(const ScopedTree&) = delete;

    [[nodiscard]] fs::path Directory() const { return m_root / "A"; }

private:
    fs::path m_root;
};

struct Counter
{
    int visited = 0;
    int stopAfter = -1;      // -1 means never stop
};

bool CountingVisitor(FileEntryInfo&, void* data)
{
    Counter* counter = static_cast<Counter*>(data);
    ++counter->visited;
    return counter->stopAfter < 0 || counter->visited < counter->stopAfter;
}
} // namespace

TEST(FileSystemEnumeratorTests, AnEnumeratorWithNoMountPointsDoesNotReportSuccess)
{
    // "Nothing mounted" and "mounted and found nothing" are different answers. Flattening them would let a
    // forgotten Mount() look like a successful empty walk.
    FileSystemEnumerator enumerator;
    Counter counter;

    EXPECT_FALSE(enumerator.Enumerate(&CountingVisitor, &counter))
        << "an enumerator with no mount points must report failure, not an empty success";
    EXPECT_EQ(counter.visited, 0);
}

TEST(FileSystemEnumeratorTests, AVisitorSeesEveryEntryUnderAMountedDirectory)
{
    ScopedTree tree;
    FileSystemEnumerator enumerator;
    enumerator.Mount(tree.Directory().string().c_str());

    Counter counter;
    EXPECT_TRUE(enumerator.Enumerate(&CountingVisitor, &counter));
    EXPECT_GT(counter.visited, 0)
        << "a mounted directory containing files must produce at least one entry";
}

TEST(FileSystemEnumeratorTests, AVisitorReturningFalseStopsTheWalkImmediately)
{
    // THE CANCELLATION CONTRACT. An implementation that ignored the visitor's return value would pass the test
    // above but fail this one: exactly one entry, not all of them.
    ScopedTree tree;
    FileSystemEnumerator enumerator;
    enumerator.Mount(tree.Directory().string().c_str());

    Counter counter;
    counter.stopAfter = 1;

    enumerator.Enumerate(&CountingVisitor, &counter);
    EXPECT_EQ(counter.visited, 1)
        << "returning false from the visitor must cancel the walk, not merely be ignored";
}

TEST(FileSystemEnumeratorTests, ClearRemovesTheMountPoints)
{
    ScopedTree tree;
    FileSystemEnumerator enumerator;
    enumerator.Mount(tree.Directory().string().c_str());

    Counter counter;
    ASSERT_TRUE(enumerator.Enumerate(&CountingVisitor, &counter)) << "precondition";

    enumerator.Clear();
    Counter afterClear;
    EXPECT_FALSE(enumerator.Enumerate(&CountingVisitor, &afterClear))
        << "Clear must leave the enumerator with no mount points";
    EXPECT_EQ(afterClear.visited, 0);
}

TEST(FileSystemEnumeratorTests, ANullVisitorIsRefused)
{
    // A null visitor would mean "walk with nobody to call". Refusing says the caller made a mistake rather than
    // reporting that a walk with no observer succeeded.
    ScopedTree tree;
    FileSystemEnumerator enumerator;
    enumerator.Mount(tree.Directory().string().c_str());

    EXPECT_FALSE(enumerator.Enumerate(nullptr, nullptr));
}

TEST(FileSystemEnumeratorTests, MountingAnEmptyPathIsIgnored)
{
    // An empty mount path would resolve to the working directory, which is not what the caller meant. Ignoring it
    // keeps the enumerator honest about what it was asked to walk.
    FileSystemEnumerator enumerator;
    enumerator.Mount("");
    enumerator.Mount(nullptr);

    Counter counter;
    EXPECT_FALSE(enumerator.Enumerate(&CountingVisitor, &counter))
        << "empty and null mount paths must not become mount points";
}
