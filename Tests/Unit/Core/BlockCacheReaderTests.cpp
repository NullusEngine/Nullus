#include <gtest/gtest.h>

#include "Assets/BlockCacheReader.h"
#include "Assets/ContentSource.h"
#include "Assets/SerializedFile.h"
#include "Guid.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <cstring>

namespace
{
namespace fs = std::filesystem;

struct ScopedTempFile
{
    explicit ScopedTempFile(const std::vector<uint8_t>& bytes)
    {
        m_path = fs::temp_directory_path() / ("nullus_block_cache_" + NLS::Guid::New().ToString() + ".bin");
        std::ofstream output(m_path, std::ios::binary);
        output.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }

    ~ScopedTempFile()
    {
        std::error_code ignored;
        fs::remove(m_path, ignored);
    }

    ScopedTempFile(const ScopedTempFile&) = delete;
    ScopedTempFile& operator=(const ScopedTempFile&) = delete;

    [[nodiscard]] const fs::path& Path() const { return m_path; }

private:
    fs::path m_path;
};

std::vector<uint8_t> MakeBytes(const size_t count)
{
    std::vector<uint8_t> bytes(count);
    for (size_t index = 0u; index < count; ++index)
        bytes[index] = static_cast<uint8_t>(index % 251u);
    return bytes;
}
} // namespace

TEST(BlockCacheReaderTests, ReadsAcrossBlockBoundaries)
{
    const std::vector<uint8_t> expected = MakeBytes(100u);
    ScopedTempFile file(expected);

    NLS::Core::BlockCacheReader reader(file.Path(), 16u);
    ASSERT_TRUE(reader.IsOpen());
    EXPECT_EQ(reader.Size(), 100u);
    EXPECT_EQ(reader.CacheSize(), 16u);

    std::vector<uint8_t> actual(50u);
    ASSERT_TRUE(reader.ReadRange(10u, actual.data(), actual.size()));
    EXPECT_EQ(actual, std::vector<uint8_t>(expected.begin() + 10, expected.begin() + 60));

    EXPECT_TRUE(reader.ReadRange(100u, nullptr, 0u));
    EXPECT_FALSE(reader.ReadRange(99u, actual.data(), 2u));
    EXPECT_FALSE(reader.ReadRange(10u, nullptr, 1u));

    std::atomic_bool cancelled{true};
    EXPECT_FALSE(reader.ReadRange(0u, actual.data(), 1u, &cancelled));
}

TEST(BlockCacheReaderTests, LockingIsExclusiveAndPrefetchLoadsNextBlock)
{
    const std::vector<uint8_t> expected = MakeBytes(64u);
    ScopedTempFile file(expected);

    NLS::Core::BlockCacheReader reader(file.Path(), 16u, true);
    ASSERT_TRUE(reader.IsOpen());

    const uint8_t* begin = nullptr;
    const uint8_t* end = nullptr;
    ASSERT_TRUE(reader.LockBlock(0u, &begin, &end));
    ASSERT_EQ(static_cast<size_t>(end - begin), 16u);
    EXPECT_EQ(std::vector<uint8_t>(begin, end), std::vector<uint8_t>(expected.begin(), expected.begin() + 16));

    const uint8_t* blockedBegin = nullptr;
    const uint8_t* blockedEnd = nullptr;
    EXPECT_FALSE(reader.LockBlock(1u, &blockedBegin, &blockedEnd));

    reader.UnlockBlock(0u);
    ASSERT_TRUE(reader.LockBlock(1u, &begin, &end));
    EXPECT_EQ(std::vector<uint8_t>(begin, end), std::vector<uint8_t>(expected.begin() + 16, expected.begin() + 32));
    reader.UnlockBlock(1u);
}

TEST(BlockCacheReaderTests, StatsCountLoadsHitsAndBytes)
{
    const std::vector<uint8_t> expected = MakeBytes(64u);
    ScopedTempFile file(expected);

    NLS::Core::BlockCacheReader reader(file.Path(), 16u);
    ASSERT_TRUE(reader.IsOpen());

    uint8_t buffer[4] = {};
    ASSERT_TRUE(reader.ReadRange(0u, buffer, sizeof(buffer)));
    const auto afterFirst = reader.GetStats();
    EXPECT_EQ(afterFirst.blockLoads, 1u);
    EXPECT_EQ(afterFirst.blockHits, 0u);
    EXPECT_EQ(afterFirst.bytesRead, 4u);

    ASSERT_TRUE(reader.ReadRange(4u, buffer, sizeof(buffer)));
    const auto afterHit = reader.GetStats();
    EXPECT_EQ(afterHit.blockLoads, 1u);
    EXPECT_EQ(afterHit.blockHits, 1u);
    EXPECT_EQ(afterHit.bytesRead, 8u);

    ASSERT_TRUE(reader.ReadRange(32u, buffer, sizeof(buffer)));
    const auto afterMiss = reader.GetStats();
    EXPECT_EQ(afterMiss.blockLoads, 2u);
    EXPECT_EQ(afterMiss.blockHits, 1u);
    EXPECT_EQ(afterMiss.bytesRead, 12u);
}

TEST(BlockCacheReaderTests, RetainsTwoBlocksAndNeverOverwritesALockedBlock)
{
    const auto bytes = MakeBytes(51u);
    ScopedTempFile file(bytes);
    NLS::Core::BlockCacheReader reader(file.Path(), 16u);
    uint8_t byte = 0;
    ASSERT_TRUE(reader.ReadRange(0, &byte, 1));
    ASSERT_TRUE(reader.ReadRange(16, &byte, 1));
    ASSERT_TRUE(reader.ReadRange(1, &byte, 1));
    EXPECT_EQ(reader.GetStats().blockLoads, 2u);
    EXPECT_EQ(byte, bytes[1]);
    const uint8_t* begin = nullptr;
    const uint8_t* end = nullptr;
    EXPECT_FALSE(reader.LockBlock((std::numeric_limits<size_t>::max)(), &begin, &end));
    EXPECT_FALSE(reader.LockBlock((std::numeric_limits<size_t>::max)() / 16u + 1u, &begin, &end));
    ASSERT_TRUE(reader.LockBlock(0, &begin, &end));
    ASSERT_TRUE(reader.ReadRange(32, &byte, 1));
    ASSERT_TRUE(reader.ReadRange(50, &byte, 1));
    EXPECT_EQ(byte, bytes[50]);
    EXPECT_EQ(std::vector<uint8_t>(begin, end), std::vector<uint8_t>(bytes.begin(), bytes.begin() + 16));
    reader.UnlockBlock(0);
    ASSERT_TRUE(reader.LockBlock(3, &begin, &end));
    EXPECT_EQ(end - begin, 3);
    reader.UnlockBlock(3);
}

TEST(BlockCacheReaderTests, SerializedFileStreamPinsItsMountAndReusesBlocks)
{
    using namespace NLS::Core;
    struct Source final : IContentSource
    {
        mutable size_t reads = 0;
        mutable bool fail = false;
        const char* GetTypeName() const override { return "counting"; }
        bool Exists(std::string_view) const override { return true; }
        std::optional<uint64_t> GetSize(std::string_view) const override { return 1024u * 1024u; }
        bool ReadAt(std::string_view, uint64_t offset, void* destination, size_t count, std::string*) const override
        {
            ++reads;
            std::memset(destination, fail ? 0 : static_cast<int>(offset / BlockCacheReader::DefaultCacheSize() + 1u), count);
            return !fail;
        }
    };
    const auto mount = fs::temp_directory_path() / NLS::Guid::New().ToString();
    auto source = std::make_shared<Source>();
    auto& table = ContentSourceTable::Get();
    table.Mount(mount.generic_string(), source);
    SerializedFileFileStream stream(mount / "payload.bin");
    ASSERT_TRUE(table.Unmount(mount, source.get()));
    ASSERT_TRUE(stream.IsOpen());
    const auto block = BlockCacheReader::DefaultCacheSize();
    uint8_t bytes[2]{};
    ASSERT_TRUE(stream.ReadAt(0, bytes, 1));
    ASSERT_TRUE(stream.ReadAt(block - 1, bytes, 2));
    EXPECT_EQ(bytes[0], 1);
    EXPECT_EQ(bytes[1], 2);
    EXPECT_EQ(source->reads, 2u);
    source->fail = true;
    EXPECT_FALSE(stream.ReadAt(2 * block, bytes, 1));
    source->fail = false;
    ASSERT_TRUE(stream.ReadAt(0, bytes, 1));
    EXPECT_EQ(bytes[0], 1);
    EXPECT_EQ(source->reads, 4u);
    const std::atomic_bool cancelled{true};
    const SerializedFileReadRange range{bytes, 2u};
    EXPECT_FALSE(stream.ReadRanges(0, std::span(&range, 1), &cancelled));
    EXPECT_EQ(source->reads, 4u);
}

TEST(BlockCacheReaderTests, MissingFileIsInvalid)
{
    const auto missing = fs::temp_directory_path() / ("nullus_block_cache_missing_" + NLS::Guid::New().ToString());

    NLS::Core::BlockCacheReader reader(missing, 16u);
    EXPECT_FALSE(reader.IsOpen());
    uint8_t byte = 0u;
    EXPECT_FALSE(reader.ReadRange(0u, &byte, 1u));
}
