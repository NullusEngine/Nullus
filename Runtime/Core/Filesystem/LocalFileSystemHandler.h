#pragma once
#include "CoreDef.h"
#include "Filesystem/FileSystemHandler.h"
#include "Filesystem/VirtualFileSystemTypes.h"

namespace NLS::Core
{
/**
 * The handler for the platform's own file system.
 *
 * This is the handler the VFS needs to be an entry point rather than a parallel API: it maps every
 * FileSystemHandler operation onto std::filesystem and every FileAccessor operation onto a stream, so a caller
 * going through FileSystemEntry reaches the disk without knowing that.
 *
 * A disk entry's per-entry state is its PATH -- there is nothing else to carry. The open stream lives in
 * m_AccessorData, which is why Open allocates and Close releases.
 */
class NLS_CORE_API LocalFileSystemHandler final : public FileSystemHandler
{
public:
    LocalFileSystemHandler() = default;
    ~LocalFileSystemHandler() override = default;

    // ---- FileSystemHandler: the required ten -----------------------------------------------

    [[nodiscard]] bool CanHandle(const char* path) const override;

    std::string ToAbsolute(const char* relative) override;

    [[nodiscard]] bool IsAbsoluteFilePath(const char* path) override;

    void InitializeFileEntry(FileEntryData& data) override;
    void DestroyFileEntry(FileEntryData& data) override;

    [[nodiscard]] const char* Name() const override { return "Local"; }

    [[nodiscard]] bool IsDir(const FileEntryData& data) const override;

    bool CreateAsDir(FileEntryData& data) override;

    bool Delete(FileEntryData& data, bool recursively) override;

    [[nodiscard]] bool Exists(const FileEntryData& data) const override;

    /**
     * List the entries under `path`.
     *
     * `flags` is honoured here rather than by the caller, because the platform listing is where hidden-ness and
     * the tmp/blacklist names are actually known.
     */
    bool Enumerate(const char* path, FileEntryInfoList* outList, bool recurse, void** handlerData,
        FileEnumerationFlag flags = kEnumerateAll) override;

    // ---- optional handler operations a local disk DOES support ------------------------------

    [[nodiscard]] bool Parent(const FileEntryData& data, std::string& outPath) const override;
    [[nodiscard]] const char* Filename(const FileEntryData& data) const override;

    [[nodiscard]] bool IsHidden(const FileEntryData& data) const override;
    [[nodiscard]] bool IsSymLink(const FileEntryData& data) const override;
    [[nodiscard]] bool IsReadOnly(const FileEntryData& data) const override;
    [[nodiscard]] FileTimestamp LastModified(const FileEntryData& data) const override;
    [[nodiscard]] bool IsLocked(const FileEntryData& data) override;

    bool SetFlags(FileEntryData& data, uint32_t attributeMask, uint32_t attributeValue) override;
    bool CreateAsFile(FileEntryData& data) override;
    bool MoveToTrash(FileEntryData& data) override;
    bool Lock(FileEntryData& data, FileLockMode lockMode) override;
    bool SetReadOnly(FileEntryData& data, bool readOnly) override;
    bool Copy(FileEntryData& from, FileEntryData& to) override;
    bool AtomicMove(FileEntryData& from, FileEntryData& to) override;
    bool Touch(FileEntryData& data) override;

    /**
     * Always true: a local file IS local. Reporting true without moving anything is the honest answer; a copy
     * would be pointless work whose failure would then have to be reported.
     */
    bool MakeLocal(FileEntryData& data, bool overwriteIfAlreadyExistsLocally) override;

    [[nodiscard]] bool ToLocal(const FileEntryData& data, std::string& localPath, uint64_t& offset,
        uint64_t& size) const override;

    // ---- FileAccessorHandler: the required ten ----------------------------------------------

    bool Open(FileEntryData& data, FilePermission permissions, FileAutoBehavior behavior) override;

    bool Read(FileEntryData& data, uint64_t from, uint64_t count, void* buffer, uint64_t* actual) override;
    bool Read(FileEntryData& data, uint64_t size, void* buffer, uint64_t* actual) override;

    bool Write(FileEntryData& data, uint64_t at, uint64_t size, void* buffer, uint64_t* actual) override;
    bool Write(FileEntryData& data, uint64_t size, void* buffer, uint64_t* actual) override;

    bool Close(FileEntryData& data) override;

    bool Seek(FileEntryData& data, int64_t offset, FileOrigin origin) override;

    [[nodiscard]] uint64_t Position(const FileEntryData& data) const override;

    bool SetLength(FileEntryData& data, uint64_t newSize) override;

    [[nodiscard]] uint64_t Size(const FileEntryData& data) const override;

private:
    /// The stream held in m_AccessorData between Open and Close.
    struct Stream;

    [[nodiscard]] static Stream* GetStream(const FileEntryData& data);
};
} // namespace NLS::Core
