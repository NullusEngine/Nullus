#pragma once
#include "CoreDef.h"
#include "Filesystem/VirtualFileSystemTypes.h"

#include <cstdint>
#include <string>

namespace NLS::Core
{
class FileSystemHandler;
class FileAccessorHandler;

/**
 * A byte-level handle on an open entry.
 *
 * Separate from FileSystemEntry because opening is stateful and exclusive while entry queries are
 * stateless. Merging the two would make every Exists() call also occupy a file handle slot.
 *
 * Every operation forwards to FileEntryData::m_accessorHandler, and a failure records its reason into
 * m_data.m_lastError so a caller can tell "unsupported" from "I/O error" without inspecting message text.
 */
class NLS_CORE_API FileAccessor
{
public:
    FileAccessor();
    virtual ~FileAccessor();

    FileAccessor(const FileAccessor&) = delete;
    FileAccessor& operator=(const FileAccessor&) = delete;

    /// Open `entry` with the given permission and behaviour.
    bool Open(FileSystemEntry& entry, FilePermission permissions,
        FileAutoBehavior behavior = kNormalBehavior);

    /// Open by path, resolving through the mounted filesystem.
    bool Open(const char* path, FilePermission permissions,
        FileAutoBehavior behavior = kNormalBehavior);

    bool Write(uint64_t at, uint64_t size, const void* buffer, uint64_t* actual);
    bool Write(uint64_t size, const void* buffer, uint64_t* actual);
    bool Read(uint64_t from, uint64_t count, void* buffer, uint64_t* actual);
    bool Read(uint64_t size, void* buffer, uint64_t* actual);

    [[nodiscard]] uint64_t Position() const;
    bool Seek(int64_t offset, FileOrigin origin);
    [[nodiscard]] uint64_t Size() const;
    bool SetLength(uint64_t newSize);
    bool Close();

    [[nodiscard]] FileSystemError LastError() const { return m_data.m_lastError; }

    /// Read exactly `size` bytes, failing when fewer are available.
    bool Read(const uint64_t size, void* buffer)
    {
        uint64_t actual = 0;
        return Read(size, buffer, &actual) && actual == size;
    }

    /// Write exactly `size` bytes, failing when fewer were accepted.
    bool Write(const uint64_t size, const void* buffer)
    {
        uint64_t actual = 0;
        return Write(size, buffer, &actual) && actual == size;
    }

private:
    FileEntryData m_data;
};

/**
 * A handle to a filesystem entry.
 *
 * All operations forward to the entry's handler, which owns the per-entry private state. The entry carries
 * no state beyond FileEntryData, so copying one produces a second handle to the SAME underlying entry
 * rather than a duplicate entry.
 *
 * Failure semantics: operations return bool and record the reason into FileEntryData::m_lastError, read
 * back through LastError(). A bool alone cannot distinguish "this source cannot delete"
 * (kFileSystemErrorNotSupported) from "the delete was refused" (kFileSystemErrorAccessDenied), and the
 * caller's response to those differs.
 */
class NLS_CORE_API FileSystemEntry
{
public:
    FileSystemEntry();
    explicit FileSystemEntry(const FileEntryData& data);
    explicit FileSystemEntry(const char* path);

    /// Construct against a specific handler, bypassing mounted-path resolution -- for a caller that already
    /// knows which source owns the entry.
    FileSystemEntry(const char* path, FileSystemHandler& handler);

    FileSystemEntry(const FileSystemEntry& other);

    /// Re-point this entry at a new path, resolving the handler through the mounted filesystem.
    void Set(const char* path);

    [[nodiscard]] const char* Path() const { return m_data.m_path; }
    [[nodiscard]] const char* Filename() const;
    bool Parent(FileSystemEntry* outParent) const;

    [[nodiscard]] bool IsDir() const;
    [[nodiscard]] bool IsSymLink() const;
    [[nodiscard]] bool IsReadOnly() const;
    bool Target(FileSystemEntry& resolved) const;

    [[nodiscard]] uint64_t Size() const;
    [[nodiscard]] FileTimestamp LastModified() const;
    [[nodiscard]] bool IsHidden() const;
    [[nodiscard]] bool IsLocked();

    /// Whether the entry lives on local storage rather than an archive or a remote source.
    [[nodiscard]] bool IsLocal() const;

    bool Touch();
    bool Lock(FileLockMode lockMode, FileAccessor* outAccessor = nullptr);
    bool SetFlags(uint32_t attributeMask, uint32_t attributeValue);
    bool SetReadOnly(bool readOnly);

    bool CreateAsFile();
    bool CreateAsDir();

    /// Copy to `to`. `flags` selects the overwrite/backup behaviour when `to` already exists.
    bool CopyTo(FileSystemEntry& to, FileSystemCopyMoveFlags flags = kCopyMoveDeleteIfExists);

    bool Delete(bool recurse = false);
    bool MoveToTrash();

    [[nodiscard]] bool Exists() const;

    /// True only when the entry exists AND is a directory.
    ///
    /// Distinct from Exists() rather than equivalent: a caller that needs a directory must not treat a
    /// regular file at the same path as success, and deriving this from Exists() would do exactly that.
    [[nodiscard]] bool FolderExists() const;

    [[nodiscard]] NLS::Guid GetAssetGUID() const;

    /// Materialize the entry into local storage, for archived or remote sources.
    bool MakeLocal(bool overwriteIfAlreadyExistsLocally = false);

    /// Describe where the bytes physically live, for a source that virtualizes them.
    bool ToLocal(std::string& localPath, uint64_t& offset, uint64_t& size) const;

    /// A fast pre-computed content hash, when the source stores one.
    bool HasFastHash(Hash128& fastHash);

    /// Move to `destination`, preferring an atomic rename.
    ///
    /// Falls back to copy-then-delete only when the handler reports that atomic move is unsupported. Doing
    /// the fallback first would silently take the slower, non-atomic path on sources that could have been
    /// atomic, which is the behaviour a caller asking for Move explicitly wanted to avoid.
    bool Move(FileSystemEntry& destination, FileSystemCopyMoveFlags flags = kCopyMoveDeleteIfExists);

    [[nodiscard]] FileSystemError LastError() const { return m_data.m_lastError; }
    [[nodiscard]] const FileEntryData& GetData() const { return m_data; }

private:
    /// Explicit copy-then-delete, for a caller that has already decided atomicity is unavailable.
    ///
    /// PRIVATE, matching the reference: these are the two halves of Move's own fallback logic, not operations a
    /// caller picks between. Exposing them let a caller bypass the cross-device check that decides when the
    /// non-atomic path is acceptable.
    bool MoveByCopying(FileSystemEntry& destination, FileSystemCopyMoveFlags flags);
    bool AtomicMove(FileSystemEntry& destination);

    friend class FileSystem;

    FileEntryData m_data;
};
} // namespace NLS::Core
