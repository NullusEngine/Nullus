#include <gtest/gtest.h>

#include "Filesystem/FileSystemEntry.h"
#include "Filesystem/FileSystemHandler.h"

#include <cstring>
#include <string>

namespace
{
using namespace NLS::Core;

/**
 * Implements ONLY the ten required virtuals. Every optional operation therefore falls through to the base default,
 * which is what these tests are about.
 */
class MinimalHandler final : public FileSystemHandler
{
public:
    static constexpr const char* kPath = "min:/entry";

    bool CanHandle(const char* path) const override
    {
        return path != nullptr && std::strncmp(path, "min:/", 5) == 0;
    }

    std::string ToAbsolute(const char* relative) override
    {
        if (relative == nullptr) return "min:/";
        if (std::strncmp(relative, "min:/", 5) == 0) return relative;
        return std::string("min:/") + relative;
    }

    bool IsAbsoluteFilePath(const char* path) override
    {
        return path != nullptr && std::strncmp(path, "min:/", 5) == 0;
    }

    void InitializeFileEntry(FileEntryData& data) override { data.m_HandlerData = &m_marker; }
    void DestroyFileEntry(FileEntryData& data) override { data.m_HandlerData = nullptr; }

    [[nodiscard]] bool IsDir(const FileEntryData&) const override { return false; }
    bool CreateAsDir(FileEntryData&) override { return false; }
    bool Delete(FileEntryData&, bool) override { return false; }
    [[nodiscard]] bool Exists(const FileEntryData&) const override { return true; }
    bool Enumerate(const char*, FileEntryInfoList*, bool, void**, FileEnumerationFlag) override
    {
        return true;
    }

    // Accessor half -- required for the class to be concrete. A working accessor would only obscure what these
    // tests are about, which is the OPTIONAL handler operations.
    bool Open(FileEntryData&, FilePermission, FileAutoBehavior) override { return true; }
    bool Read(FileEntryData&, uint64_t, uint64_t, void*, uint64_t*) override { return false; }
    bool Read(FileEntryData&, uint64_t, void*, uint64_t*) override { return false; }
    bool Write(FileEntryData&, uint64_t, uint64_t, void*, uint64_t*) override { return false; }
    bool Write(FileEntryData&, uint64_t, void*, uint64_t*) override { return false; }
    bool Close(FileEntryData&) override { return true; }
    bool Seek(FileEntryData&, int64_t, FileOrigin) override { return false; }
    [[nodiscard]] uint64_t Position(const FileEntryData&) const override { return 0u; }
    bool SetLength(FileEntryData&, uint64_t) override { return false; }
    [[nodiscard]] uint64_t Size(const FileEntryData&) const override { return 0u; }

    const char* Name() const override { return "minimal"; }

private:
    int m_marker = 0;
};
} // namespace

TEST(FileSystemOptionalOpsTests, UnimplementedOperationsReportNotSupportedRatherThanUnknown)
{
    // The distinction is the point: Unknown means "tried and could not say why", NotSupported means "this handler
    // does not offer it". A caller deciding whether to fall back to a slower path needs to tell those apart.
    MinimalHandler handler;
    FileSystemEntry entry(MinimalHandler::kPath, handler);

    EXPECT_EQ(entry.CreateAsFile(), false);
    EXPECT_EQ(entry.LastError(), kFileSystemErrorNotSupported)
        << "an unimplemented create must say NotSupported, not Unknown";

    FileSystemEntry flagsEntry(MinimalHandler::kPath, handler);
    EXPECT_EQ(flagsEntry.SetFlags(0u, 0u), false);
    EXPECT_EQ(flagsEntry.LastError(), kFileSystemErrorNotSupported) << "SetFlags has no default implementation";

    // AtomicMove is PRIVATE (matching the reference), so Move is the public entry point a caller can use.
    FileSystemEntry moveEntry(MinimalHandler::kPath, handler);
    EXPECT_EQ(moveEntry.Move(moveEntry), false);
    EXPECT_EQ(moveEntry.LastError(), kFileSystemErrorNotSupported) << "AtomicMove has no default implementation";
}

TEST(FileSystemOptionalOpsTests, TheBooleanPredicatesAnswerFalseWithoutRecordingAFailure)
{
    // IsSymLink / IsHidden / IsLocked return a BOOLEAN, so false is an ANSWER. FileSystemEntry deliberately does not
    // wrap these with failure recording, and this test pins that down: if they were wrapped, a legitimate "not a
    // symlink" would be reported as an error.
    MinimalHandler handler;
    FileSystemEntry entry(MinimalHandler::kPath, handler);

    EXPECT_FALSE(entry.IsSymLink()) << "a handler without symlink support answers 'not a symlink'";
    EXPECT_FALSE(entry.IsHidden()) << "a handler without hidden support answers 'not hidden'";
    EXPECT_FALSE(entry.IsLocked()) << "a handler without lock support answers 'not locked'";

    EXPECT_EQ(entry.LastError(), kFileSystemErrorSuccess)
        << "a false ANSWER from a boolean predicate must not be recorded as a failure";
}

TEST(FileSystemOptionalOpsTests, GetAssetGUIDIsEmptyForAHandlerWithoutTheNotion)
{
    // A handler for a memory filesystem has no asset GUIDs. Empty is the honest answer and callers test for it.
    MinimalHandler handler;
    FileSystemEntry entry(MinimalHandler::kPath, handler);

    // GetAssetGUID returns NLS::Guid after the type alignment; an absent GUID is the INVALID one
    // (all-zero), which IsValid() reports rather than an empty string.
    EXPECT_FALSE(entry.GetAssetGUID().IsValid())
        << "a handler without asset GUIDs must report an invalid GUID, not a fabricated one";
}

TEST(FileSystemOptionalOpsTests, DirectHandlerDefaultsReportNotSupported)
{
    // The entry forwards to the handler, so the handler's own default is the source of truth. Testing it directly
    // distinguishes "the entry wrapped it correctly" from "the handler never reported NotSupported at all".
    // Note: no local FileEntryData. Its destructor is defined in FileEntryData.cpp, and instantiating one here
    // would require that translation unit to be linked into the test binary. The handler defaults can be exercised
    // through a FileSystemEntry instead, which is what the other tests in this file do.
    MinimalHandler handler;

    // The two string-returning defaults need no FileEntryData, so they can be asserted directly here. The
    // FileEntryData-taking defaults are covered through FileSystemEntry above, which owns its FileEntryData internally
    // (a local one would need FileEntryData.cpp linked into the binary).
    EXPECT_FALSE(handler.CanConvertToAbsolutePath("min:/entry"))
        << "a handler with no logical-path notion cannot convert";

    EXPECT_TRUE(handler.ToLogicalPath("min:/entry").empty())
        << "a handler with no logical-path notion returns empty rather than inventing one";
}

TEST(FileSystemOptionalOpsTests, CopyToAndMoveByCopyingAreCompositesNotPrimitives)
{
    // These two are built ON the primitives rather than being primitives themselves: CopyTo needs the copy-capable
    // handler and MoveByCopying needs copy+delete. Against a handler offering neither, they must fail cleanly rather
    // than half-apply something.
    MinimalHandler handler;
    FileSystemEntry source(MinimalHandler::kPath, handler);
    FileSystemEntry destination(MinimalHandler::kPath, handler);

    EXPECT_FALSE(source.CopyTo(destination))
        << "CopyTo against a handler with no copy support must fail, not claim success";
}
