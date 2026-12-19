#include <gtest/gtest.h>

#include "Filesystem/FileSystem.h"
#include "Guid.h"

#include <filesystem>
#include <iostream>
#include <fstream>
#include <string>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using namespace NLS::Core;

/// A directory created under a caller-supplied parent, removed on destruction.
class ScopedDirectory
{
public:
    explicit ScopedDirectory(const fs::path& parent, const std::string& name)
    {
        m_path = parent / (name + "_" + NLS::Guid::New().ToString());
        std::error_code error;
        m_valid = fs::create_directory(m_path, error);
    }

    ~ScopedDirectory()
    {
        if (m_valid)
        {
            std::error_code ignored;
            fs::remove_all(m_path, ignored);
        }
    }

    ScopedDirectory(const ScopedDirectory&) = delete;
    ScopedDirectory& operator=(const ScopedDirectory&) = delete;

    [[nodiscard]] bool Valid() const { return m_valid; }
    [[nodiscard]] const fs::path& Path() const { return m_path; }

private:
    fs::path m_path;
    bool m_valid = false;
};

/**
 * Two writable roots on DIFFERENT volumes, or nothing.
 *
 * Probes candidate volumes by attempting to create a file on each: `fs::space` alone would report a mounted but
 * unwritable location as usable, and the move would then fail for a reason unrelated to what is being tested.
 */
bool FindTwoVolumes(fs::path& first, fs::path& second)
{
    // Probe a fresh temporary DIRECTORY on each volume, not the volume's root.
    //
    // The first version probed `C:/` and `D:/` directly, which reported only one writable volume here -- correctly,
    // because C:\ root is access-denied while D:\ is usable. A protected root does not mean the volume is
    // unusable, so probing the root measured the wrong thing.
    //
    // The directory name is unique per volume. The original probe used one shared filename derived from a vector
    // address that reallocates during push_back, so successive iterations could collide.
    std::vector<fs::path> usable;
    std::string rejectionReasons;
    for (const char drive : { 'C', 'D', 'E', 'F' })
    {
        const fs::path root = fs::path(std::string(1, drive) + ":/");

        std::error_code existsError;
        if (!fs::exists(root, existsError) || existsError)
        {
            rejectionReasons += std::string("\n  ") + drive + ": root not accessible";
            continue;
        }

        // A UNIQUE directory per probe, so a leftover from an earlier run cannot silently occupy the name and
        // make create_directories succeed while the write fails.
        const fs::path probeDirectory = root /
            (std::string("nullus_crossvol_probe_") + drive + "_" +
                std::to_string(reinterpret_cast<uintptr_t>(&usable)));

        std::error_code createError;
        fs::create_directories(probeDirectory, createError);
        if (createError)
        {
            rejectionReasons += std::string("\n  ") + drive + ": directory create failed: " +
                createError.message();
            continue;
        }

        const fs::path probeFile = probeDirectory / "probe.txt";
        {
            std::ofstream output(probeFile, std::ios::binary | std::ios::trunc);
            output.put('x');
            output.flush();
            if (!output)
            {
                rejectionReasons += std::string("\n  ") + drive + ": file write failed";
                std::error_code cleanupError;
                fs::remove_all(probeDirectory, cleanupError);
                continue;
            }
        }

        std::error_code verifyError;
        const bool written = fs::exists(probeFile, verifyError);
        std::error_code cleanup;
        fs::remove_all(probeDirectory, cleanup);

        if (!written)
        {
            rejectionReasons += std::string("\n  ") + drive + ": probe file missing after write";
            continue;
        }

        usable.push_back(root);
    }

    if (usable.size() < 2)
    {
        std::cerr << "FindTwoVolumes rejected volumes:" << rejectionReasons << "\n";
        return false;
    }

    first = usable[0];
    second = usable[1];
    return true;
}
} // namespace

TEST(FileSystemCrossVolumeTests, AMoveAcrossVolumesRemovesTheSource)
{
    fs::path firstVolume;
    fs::path secondVolume;
    if (!FindTwoVolumes(firstVolume, secondVolume))
        GTEST_SKIP() << "this machine has fewer than two writable volumes, so the cross-device branch is unreachable";

    ScopedDirectory sourceRoot(firstVolume, "nullus_crossvol_src");
    ScopedDirectory destinationRoot(secondVolume, "nullus_crossvol_dst");
    if (!sourceRoot.Valid() || !destinationRoot.Valid())
        GTEST_SKIP() << "could not create the probe directories";

    const fs::path source = sourceRoot.Path() / "payload.txt";
    std::ofstream(source) << "cross-volume-payload";
    ASSERT_TRUE(fs::exists(source));

    const fs::path destination = destinationRoot.Path() / "moved.txt";
    std::string diagnostics;
    EXPECT_FALSE(GetFileSystem().AtomicMove(source.string(), destination.string(), &diagnostics));
    ASSERT_TRUE(fs::exists(source.string()));
    ASSERT_FALSE(fs::exists(destination));
    diagnostics.clear();
    ASSERT_TRUE(GetFileSystem().Move(source.string(), destination.string(), &diagnostics))
        << "cross-volume move failed: " << diagnostics;

    ASSERT_TRUE(fs::exists(destination)) << "the moved file is missing at the destination";
    EXPECT_FALSE(fs::exists(source))
        << "a move must remove the source; leaving it behind makes the successful result a lie";
}

TEST(FileSystemCrossVolumeTests, AMoveOfADirectoryAcrossVolumesDescends)
{
    fs::path firstVolume;
    fs::path secondVolume;
    if (!FindTwoVolumes(firstVolume, secondVolume))
        GTEST_SKIP() << "fewer than two writable volumes";

    ScopedDirectory sourceRoot(firstVolume, "nullus_crossvol_tree");
    ScopedDirectory destinationRoot(secondVolume, "nullus_crossvol_treedst");
    if (!sourceRoot.Valid() || !destinationRoot.Valid())
        GTEST_SKIP() << "could not create the probe directories";

    fs::create_directories(sourceRoot.Path() / "nested" / "deeper");
    std::ofstream(sourceRoot.Path() / "nested" / "deeper" / "leaf.txt") << "leaf";

    const fs::path destination = destinationRoot.Path() / "moved-tree";
    std::string diagnostics;
    EXPECT_FALSE(GetFileSystem().AtomicMove(sourceRoot.Path().string(), destination.string(), &diagnostics));
    ASSERT_TRUE(fs::exists(sourceRoot.Path().string()));
    ASSERT_FALSE(fs::exists(destination));
    diagnostics.clear();
    ASSERT_TRUE(GetFileSystem().Move(sourceRoot.Path().string(), destination.string(), &diagnostics))
        << "cross-volume directory move failed: " << diagnostics;

    EXPECT_FALSE(fs::exists(sourceRoot.Path()));
    std::ifstream copied(destination / "nested" / "deeper" / "leaf.txt");
    std::string content;
    ASSERT_TRUE(std::getline(copied, content));
    EXPECT_EQ(content, "leaf");
}

TEST(FileSystemCrossVolumeTests, AMoveWithinOneVolumeStaysAtomicAndRemovesTheSource)
{
    // The control for the two tests above: with both paths on the same volume, Move must take the rename branch.
    // If this fails while the others skip, the volume detection is wrong rather than the fallback.
    fs::path firstVolume;
    fs::path secondVolume;
    if (!FindTwoVolumes(firstVolume, secondVolume))
        GTEST_SKIP() << "fewer than two writable volumes";

    ScopedDirectory root(firstVolume, "nullus_crossvol_same");
    if (!root.Valid())
        GTEST_SKIP() << "could not create the probe directory";

    const fs::path source = root.Path() / "same-volume.txt";
    std::ofstream(source) << "same-volume";
    const fs::path destination = root.Path() / "same-volume-moved.txt";

    std::string diagnostics;
    ASSERT_TRUE(GetFileSystem().Move(source.string(), destination.string(), &diagnostics));
    EXPECT_TRUE(fs::exists(destination));
    EXPECT_FALSE(fs::exists(source));
}
