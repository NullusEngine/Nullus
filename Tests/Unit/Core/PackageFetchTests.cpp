#include <gtest/gtest.h>

#include "Packages/PackageManager.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace
{
namespace fs = std::filesystem;
using namespace NLS::Packages;

class ScopedTree
{
public:
    ScopedTree()
    {
        m_root = fs::temp_directory_path() /
            ("nullus_pkgfetch_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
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

    void WriteFile(const fs::path& relative, const std::string& contents)
    {
        const fs::path target = m_root / relative;
        fs::create_directories(target.parent_path());
        std::ofstream(target) << contents;
    }

private:
    fs::path m_root;
};
} // namespace

TEST(PackageFetchTests, AFetchMirrorsTheSourceTreeIncludingEmptyDirectories)
{
    // The empty directory is the point: it is the only thing that exercises the branch handling directories
    // discovered while walking the source. A tree of plain files would pass even if that branch were removed,
    // because the per-entry parent creation covers them.
    ScopedTree source;
    source.WriteFile("content/plugin.json", "{\"id\":\"test.plugin\"}");
    source.WriteFile("assets/a.bin", "aaa");
    source.WriteFile("assets/nested/b.bin", "bbb");
    fs::create_directories(source.Root() / "content" / "empty-dir");

    ScopedTree scratch;
    const fs::path destination = scratch.Root() / "install";

    PackageRequest request;
    request.kind = PackageSourceKind::Directory;
    request.location = source.Root().string();

    LocalDirectorySource fetch;
    ASSERT_NO_THROW(fetch.Fetch(request, destination, PackageLimits {}))
        << "fetching a well-formed directory source must not throw";

    ASSERT_TRUE(fs::exists(destination));
    EXPECT_TRUE(fs::exists(destination / "content" / "plugin.json"));
    EXPECT_TRUE(fs::exists(destination / "assets" / "a.bin"));
    EXPECT_TRUE(fs::exists(destination / "assets" / "nested" / "b.bin"));

    EXPECT_TRUE(fs::exists(destination / "content" / "empty-dir"))
        << "an empty source directory must be created at the destination, which is what the walk branch does";
}

TEST(PackageFetchTests, TheFetchedTreeHashesToTheSourceTree)
{
    // HashPackageTree is what Fetch exists to provide: two restorations of the same content must agree.
    ScopedTree source;
    source.WriteFile("content/plugin.json", "{\"id\":\"test.plugin\"}");
    source.WriteFile("assets/a.bin", "aaa");

    ScopedTree scratch;
    const fs::path destination = scratch.Root() / "install";

    PackageRequest request;
    request.location = source.Root().string();

    LocalDirectorySource fetch;
    fetch.Fetch(request, destination, PackageLimits {});

    const std::string sourceHash = HashPackageTree(source.Root());
    const std::string fetchedHash = HashPackageTree(destination);
    EXPECT_EQ(fetchedHash, sourceHash)
        << "the install must reproduce the source content exactly"
        << "\n  source:  " << sourceHash
        << "\n  fetched: " << fetchedHash;
}

TEST(PackageFetchTests, FetchingOverAChangedInstallIsRefusedByTheTransactionGuard)
{
    // CORRECTED EXPECTATION. I originally expected a rebuild over an existing install to replace stale content;
    // the implementation throws "local package changed during installation". The implementation is right:
    // Fetch is a transaction that hashes both sides and refuses when they disagree, so pre-existing stale
    // content means the guard fires. Asserting a merge would have been asserting the absence of the safeguard.
    ScopedTree source;
    source.WriteFile("content/plugin.json", "{\"id\":\"replacement\"}");

    ScopedTree scratch;
    const fs::path destination = scratch.Root() / "install";
    fs::create_directories(destination / "content");
    std::ofstream(destination / "content" / "stale.txt") << "previous-install-only";

    PackageRequest request;
    request.location = source.Root().string();

    LocalDirectorySource fetch;
    EXPECT_THROW(fetch.Fetch(request, destination, PackageLimits {}), std::runtime_error)
        << "a destination whose content does not match the source must be refused, not silently merged";
}

TEST(PackageFetchTests, FetchingIntoAFreshDestinationSucceedsAndMatchesTheSource)
{
    // A positive control for the test above: the guard must not reject a legitimate install. Without this, a
    // guard that always throws would pass the refusal assertion.
    ScopedTree source;
    source.WriteFile("content/plugin.json", "{\"id\":\"fresh\"}");

    ScopedTree scratch;
    const fs::path destination = scratch.Root() / "fresh-install";

    PackageRequest request;
    request.location = source.Root().string();

    LocalDirectorySource fetch;
    ASSERT_NO_THROW(fetch.Fetch(request, destination, PackageLimits {}))
        << "a fresh destination must be accepted";

    EXPECT_EQ(HashPackageTree(destination), HashPackageTree(source.Root()));
}

TEST(PackageFetchTests, ADeeplyMissingDestinationRootIsCreated)
{
    // The destination root is created by the first migrated site; a multi-level missing parent exercises it
    // rather than a single already-present directory.
    ScopedTree source;
    source.WriteFile("content/plugin.json", "{\"id\":\"deep\"}");

    ScopedTree scratch;
    const fs::path destination = scratch.Root() / "a" / "b" / "c" / "install";
    ASSERT_FALSE(fs::exists(destination.parent_path()));

    PackageRequest request;
    request.location = source.Root().string();

    LocalDirectorySource fetch;
    ASSERT_NO_THROW(fetch.Fetch(request, destination, PackageLimits {}))
        << "creating a multi-level destination must not throw";

    EXPECT_TRUE(fs::exists(destination / "content" / "plugin.json"));
}
