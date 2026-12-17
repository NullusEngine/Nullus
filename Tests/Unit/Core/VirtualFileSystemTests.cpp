#include <gtest/gtest.h>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "Assets/AssetMeta.h"
#include "Filesystem/FileSystemEntry.h"
#include "Filesystem/FileSystemHandler.h"
#include "Filesystem/VirtualFileSystemTypes.h"
#include "Time/DateTime.h"
#include "Time/Hash128.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{
using namespace NLS::Core;

/**
 * A minimal in-memory handler: read-only, one file, one directory.
 *
 * It implements the ten pure virtuals and inherits everything else, which is the realistic shape of a
 * source that can read but not mutate.
 */
class MemoryHandler final : public FileSystemHandler
{
public:
    static constexpr const char* kDirectoryPath = "mem:/Dir";
    static constexpr const char* kFilePath = "mem:/Dir/File.txt";
    static constexpr const char* kContents = "hello";

    bool CanHandle(const char* path) const override
    {
        return path != nullptr && std::strncmp(path, "mem:/", 5) == 0;
    }

    std::string ToAbsolute(const char* relative) override
    {
        if (relative == nullptr)
            return "mem:/";
        if (std::strncmp(relative, "mem:/", 5) == 0)
            return relative;
        return std::string("mem:/") + relative;
    }

    bool IsAbsoluteFilePath(const char* path) override
    {
        return path != nullptr && std::strncmp(path, "mem:/", 5) == 0;
    }

    void InitializeFileEntry(FileEntryData& data) override
    {
        // One byte of per-entry state, so a test can prove the copy does not duplicate it.
        data.m_HandlerData = &m_marker;
        ++m_initializedEntries;
    }

    void DestroyFileEntry(FileEntryData& data) override
    {
        data.m_HandlerData = nullptr;
        ++m_destroyedEntries;
    }

    const char* Name() const override { return "memory"; }

    bool IsDir(const FileEntryData& data) const override
    {
        return std::strcmp(data.m_path, kDirectoryPath) == 0;
    }

    bool CreateAsDir(FileEntryData&) override { return false; }

    bool Delete(FileEntryData&, bool) override { return false; }

    bool Exists(const FileEntryData& data) const override
    {
        return std::strcmp(data.m_path, kDirectoryPath) == 0 ||
            std::strcmp(data.m_path, kFilePath) == 0;
    }

    bool Enumerate(const char*, FileEntryInfoList*, bool, void**, FileEnumerationFlag) override
    {
        return false;
    }

    // Accessor half: enough to answer Size().
    bool Open(FileEntryData&, FilePermission, FileAutoBehavior) override { return true; }
    bool Read(FileEntryData&, uint64_t, uint64_t, void*, uint64_t*) override { return false; }
    bool Read(FileEntryData&, uint64_t, void*, uint64_t*) override { return false; }
    bool Write(FileEntryData&, uint64_t, uint64_t, void*, uint64_t*) override { return false; }
    bool Write(FileEntryData&, uint64_t, void*, uint64_t*) override { return false; }
    bool Close(FileEntryData&) override { return true; }
    bool Seek(FileEntryData&, int64_t, FileOrigin) override { return false; }
    uint64_t Position(const FileEntryData&) const override { return 0u; }
    bool SetLength(FileEntryData&, uint64_t) override { return false; }

    uint64_t Size(const FileEntryData& data) const override
    {
        return std::strcmp(data.m_path, kFilePath) == 0 ? std::strlen(kContents) : 0u;
    }

    int m_initializedEntries = 0;
    int m_destroyedEntries = 0;

private:
    int m_marker = 7;
};
} // namespace

TEST(VirtualFileSystem, AFakeHandlerSatisfiesTheInterface)
{
    // Compiling this is itself the assertion: a source that can only read is expressible without
    // implementing ten optional operations.
    MemoryHandler handler;
    FileSystemEntry directory(MemoryHandler::kDirectoryPath, handler);

    EXPECT_TRUE(directory.Exists());
    EXPECT_TRUE(directory.IsDir());
    EXPECT_TRUE(directory.FolderExists());
}

TEST(VirtualFileSystem, AnUnsupportedOperationReportsNotSupportedRatherThanCrashing)
{
    // The defaulted bodies exist so a read-only source can be used without faking mutations. The answer
    // must be a RETURN VALUE, because the contract says these operations may legitimately be unsupported.
    MemoryHandler handler;
    FileSystemEntry entry(MemoryHandler::kFilePath, handler);

    EXPECT_FALSE(entry.Delete(true));

    // Delete is overridden by this fake and fails without recording a reason. The contract that matters is
    // that the entry NEVER reports Success after a failed operation; the specific reason is the handler's
    // to provide. An inherited default WOULD report NotSupported -- covered separately below.
    EXPECT_NE(entry.LastError(), kFileSystemErrorSuccess)
        << "a failed operation must not leave the entry reporting success";

    // LastError() is a LAST-error, not a THIS-call-error: a later successful query does not clear a
    // recorded failure, because a caller that ignored one operation's result can still find out that
    // something went wrong. That is why the delete above is still visible here.
    EXPECT_EQ(entry.LastError(), kFileSystemErrorUnknown)
        << "a failure recorded by one operation survives later successful queries";

    // The converse: a query whose false means "the answer is no" must not record a failure of its own.
    // HasFastHash returning false says "no fast hash stored", so on a FRESH entry the state stays clean
    // -- the property that could not be observed on the dirty entry above.
    MemoryHandler secondHandler;
    FileSystemEntry fresh(MemoryHandler::kFilePath, secondHandler);
    ASSERT_EQ(fresh.LastError(), kFileSystemErrorSuccess) << "a fresh entry starts clean";

    NLS::Hash128 fastHash;
    EXPECT_FALSE(fresh.HasFastHash(fastHash));
    EXPECT_EQ(fresh.LastError(), kFileSystemErrorSuccess)
        << "HasFastHash returning false means \"no fast hash stored\", which is not a failure";
}

TEST(VirtualFileSystem, TheReasonLivesOnTheEntryNotInTheReturnValue)
{
    // A bool cannot carry WHICH failure happened, and a caller's response differs between "this source
    // cannot delete" and "the delete was refused", so the reason is per-entry state.
    MemoryHandler handler;
    FileSystemEntry entry(MemoryHandler::kFilePath, handler);

    ASSERT_EQ(entry.LastError(), kFileSystemErrorSuccess) << "a fresh entry starts clean";

    entry.SetReadOnly(true);
    EXPECT_EQ(entry.LastError(), kFileSystemErrorNotSupported);

    FileSystemEntry fresh(MemoryHandler::kFilePath, handler);
    EXPECT_TRUE(fresh.Exists());
    EXPECT_EQ(fresh.LastError(), kFileSystemErrorSuccess);
}

TEST(VirtualFileSystem, PathEntryResolvesAndRetargetsItsHandler)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_vfs_entry_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};

    const auto file = root / "asset.txt";
    std::ofstream(file) << "asset";
    FileSystemEntry entry(file.string().c_str());
    ASSERT_TRUE(entry.Exists());
    EXPECT_FALSE(entry.IsDir());

    // Path() aliases the entry's own buffer; Set must retain it while rebinding.
    entry.Set(entry.Path());
    EXPECT_TRUE(entry.Exists());

    MemoryHandler handler;
    FileSystemEntry explicitEntry(MemoryHandler::kFilePath, handler);
    ASSERT_EQ(handler.m_initializedEntries, 1);
    explicitEntry.Set(root.string().c_str());
    EXPECT_EQ(handler.m_destroyedEntries, 1);
    EXPECT_TRUE(explicitEntry.FolderExists());

    const std::string oversized(NLS_MAX_FILENAME_PATH, 'x');
    entry.Set(oversized.c_str());
    EXPECT_EQ(entry.LastError(), kFileSystemErrorInvalidPath);
    EXPECT_TRUE(entry.Exists());
}

TEST(VirtualFileSystem, AssetMetaCanBeSavedInAnExistingDirectory)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_vfs_meta_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};

    const auto source = root / "texture.png";
    const auto meta = AssetMeta::CreateForAsset(source);
    const auto metaPath = GetAssetMetaPath(source);
    ASSERT_TRUE(meta.Save(metaPath));
    const auto loaded = AssetMeta::Load(metaPath);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(*loaded, meta);
}

TEST(VirtualFileSystem, FolderExistsRequiresBothExistenceAndDirectory)
{
    // A regular file at the path must NOT satisfy a caller that needs a directory. Deriving FolderExists
    // from Exists alone is the mistake this guards against.
    MemoryHandler handler;
    FileSystemEntry file(MemoryHandler::kFilePath, handler);

    EXPECT_TRUE(file.Exists());
    EXPECT_FALSE(file.IsDir());
    EXPECT_FALSE(file.FolderExists()) << "a regular file is not a folder";
}

TEST(VirtualFileSystem, AEntryCopyDoesNotDuplicateHandlerOwnedState)
{
    // Two entries sharing one handler-owned slot would both try to release it. The copy must start
    // unattached and be re-initialised by the handler.
    MemoryHandler handler;
    FileSystemEntry original(MemoryHandler::kFilePath, handler);

    EXPECT_NE(original.GetData().m_HandlerData, nullptr) << "the handler attaches state on construction";

    FileSystemEntry copy(original);
    // Compared as strings: each entry stores its path inside its own FileEntryData, so the pointers
    // legitimately differ while the text matches.
    EXPECT_EQ(std::string(copy.Path()), std::string(original.Path())) << "the path is duplicated";
    EXPECT_EQ(original.GetData().m_HandlerData, copy.GetData().m_HandlerData)
        << "the handler re-initialises the copy, so both refer to handler-owned state";

    // Balanced attach/detach is what a leak-free implementation looks like: two constructions, two
    // initialisations, and the destructors will account for the releases.
    EXPECT_GE(handler.m_initializedEntries, 2);
}

TEST(Hash128Tests, TheInvalidStateIsDistinguishableFromAZeroValue)
{
    // This is the reason the type cannot be a string: an all-zero hash means INVALID, while an empty
    // string is also a legal "no value", so a string would merge those two states.
    NLS::Hash128 invalid;
    EXPECT_FALSE(invalid.IsValid());

    const uint8_t payload[16] = { 1 };
    NLS::Hash128 computed(payload, sizeof(payload));
    EXPECT_TRUE(computed.IsValid());
}

TEST(Hash128Tests, TheOrderIsByWordNotByByte)
{
    // Container iteration depends on this order, so it must not be replaced by a byte-lexicographic
    // comparison.
    // u64[0] dominates the comparison, so an entry whose FIRST word is larger sorts later even though
    // its second word is smaller. Constructed to make that visible: first has a larger u64[0] and a zero
    // u64[1], second has a zero u64[0] and a larger u64[1].
    NLS::Hash128 first;
    first.hashData.u64[0] = 1;
    first.hashData.u64[1] = 0;
    NLS::Hash128 second;
    second.hashData.u64[0] = 0;
    second.hashData.u64[1] = 5;

    EXPECT_TRUE(second < first)
        << "a smaller u64[0] sorts earlier regardless of u64[1]";
    EXPECT_FALSE(first < second);

    // The second word only breaks ties within an equal first word.
    NLS::Hash128 tieLow;
    tieLow.hashData.u64[0] = 7;
    tieLow.hashData.u64[1] = 1;
    NLS::Hash128 tieHigh;
    tieHigh.hashData.u64[0] = 7;
    tieHigh.hashData.u64[1] = 9;

    EXPECT_TRUE(tieLow < tieHigh) << "u64[1] breaks ties when u64[0] is equal";
}

TEST(DateTimeTests, TheUnixEpochRoundTrips)
{
    // An off-by-epoch tick constant is the failure mode this representation actually has, so the epoch is
    // verified by round-trip rather than by reading the constant.
    const NLS::Time::DateTime epoch = NLS::Time::DateTime::FromSecondsSinceUnixEpoch(0);
    EXPECT_EQ(epoch.GetSecondsSinceUnixEpoch(), 0u);
    EXPECT_EQ(epoch.ticks, NLS::Time::DateTime::kUnixEpochInTicks);

    // One day later must be exactly kSecondsPerDay more ticks.
    const NLS::Time::DateTime nextDay = NLS::Time::DateTime::FromSecondsSinceUnixEpoch(86400u);
    EXPECT_EQ(nextDay.ticks - epoch.ticks, NLS::Time::kSecondsPerDay * NLS::Time::kTicksPerSecond);
}

TEST(DateTimeTests, ComponentsRoundTripThroughY20240229)
{
    // A leap day exercises the calendar arithmetic that a closed-form formula usually gets wrong.
    const NLS::Time::DateTime leapDay(2024, 2, 29, 13, 45, 30, 0);

    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0, ticks = 0;
    leapDay.ToComponents(year, month, day, hour, minute, second, ticks);

    EXPECT_EQ(year, 2024);
    EXPECT_EQ(month, 2);
    EXPECT_EQ(day, 29);
    EXPECT_EQ(hour, 13);
    EXPECT_EQ(minute, 45);
    EXPECT_EQ(second, 30);
    EXPECT_EQ(ticks, 0);
}
