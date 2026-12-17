#pragma once
#include "CoreDef.h"
#include "Time/DateTime.h"
#include "Time/Hash128.h"

#include <chrono>
#include <compare>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include "Guid.h"

namespace NLS::Core
{
// The fixed path buffer size. It is part of FileEntryData's layout rather than a policy: the struct is
// value-copied and holds the path inline, so a variable-length string would change what a copy costs.
#define NLS_MAX_FILENAME_PATH (260 * 4)

enum FilePermission
{
    kReadPermission = 0,
    kWritePermission = 1,
    kReadWritePermission = 2,
    kAppendPermission = 3,
};

enum FileAutoBehavior
{
    kNormalBehavior = 0,
    kSilentReturnOnOpenFail = 1 << 0,
    kRetryOnOpenFail = 1 << 1,
    kBehaviorOpen = 1 << 16,
    kBehaviorCreate = 2 << 16,
    kBehaviorTruncate = 4 << 16,
};

enum FileLockMode
{
    kShared = 1,
    kExclusive = 2,
    kNoLock = 8,
};

enum FileOrigin
{
    kBeginning = 1,
    kCurrent = 2,
    kEnding = 3,
};

/**
 * Filters for enumeration.
 *
 * Callers pass composites such as kVisibleFilesOnly and expect a specific set of entries, so the masks
 * below are defined once here rather than re-derived at each call site. kNoRecursion is itself a mask
 * rather than a flag -- "do not recurse" is expressed as "skip all directories", which is why it equals
 * kSkipDirectories instead of having a bit of its own.
 */
enum FileEnumerationFlag
{
    kEnumerateAll = 0,
    kSkipHiddenFiles = 1 << 1,
    kSkipHiddenDirectories = 1 << 2,
    kSkipVisibleFiles = 1 << 3,
    kSkipVisibleDirectories = 1 << 4,
    kSkipBlacklist = 1 << 5,
    kSkipTmpFiles = 1 << 6,
    kStoreSizeOnly = 1 << 7,
    kSkipFiles = kSkipHiddenFiles | kSkipVisibleFiles,
    kSkipDirectories = kSkipHiddenDirectories | kSkipVisibleDirectories,
    kVisibleFilesOnly = kSkipDirectories | kSkipHiddenFiles,
    kValidProjectFilesOnly = kSkipBlacklist | kSkipHiddenDirectories | kSkipTmpFiles,
    kValidProjectFilesSizeOnly = kSkipBlacklist | kSkipHiddenDirectories | kSkipTmpFiles | kStoreSizeOnly,
    kAllFilesSizeOnly = kEnumerateAll | kStoreSizeOnly,
    kNoRecursion = kSkipDirectories,
};

/**
 * Behaviour for copy and move when the destination already exists.
 *
 * These are behavioural promises rather than convenience flags, and the default was chosen deliberately:
 * copying onto an existing path fails on some sources and merges on others, so a caller that wants a
 * deterministic outcome has to say which one it wants. "Ensure the file is there" and "ensure the file is
 * exactly this" are different requests, which is why kCopyMoveSkipIfExists exists beside the default.
 */
enum FileSystemCopyMoveFlags
{
    kCopyMoveNoFlags = 0,
    /// The destination is deleted first. The default, so a copy is deterministic.
    kCopyMoveDeleteIfExists = 1 << 0,
    /// Destructive operations leave a `.bak` beside the original, so a mistaken copy is recoverable.
    kCopyMoveBackupInPlace = 1 << 1,
    /// An existing destination is left untouched.
    kCopyMoveSkipIfExists = 1 << 2,
};

/**
 * The typed failure reasons a VFS operation can report.
 *
 * The four Media* values carry recovery instructions in their comments, and that is the reason a typed
 * error exists here at all: they let a caller distinguish "the file is gone" from "the medium was pulled
 * out and must be re-inserted", and act differently. Collapsing them into a single IoError would delete
 * that distinction and force callers back to comparing message text.
 */
enum FileSystemError
{
    kFileSystemErrorSuccess = 0,
    kFileSystemErrorInvalidPath,
    kFileSystemErrorNotFound,
    kFileSystemErrorMediaNotFound,       ///< The medium may be damaged or ejected.
    kFileSystemErrorMediaInvalid,        ///< Close all files, unmount and remount the medium, then retry.
    kFileSystemErrorMediaCorrupted,      ///< The archive was tampered with; the save data must be deleted and recreated.
    kFileSystemErrorMediaAccessError,    ///< Re-insert the medium and retry.
    kFileSystemErrorAlreadyExists,
    kFileSystemErrorWriteProtected,
    kFileSystemErrorAccessDenied,
    kFileSystemErrorCrossVolumeMove,
    kFileSystemErrorOutOfSpace,
    kFileSystemErrorOutOfMemory,
    kFileSystemErrorBusy,               ///< Only meaningful for the host filesystem.
    kFileSystemErrorUnknown,
    kFileSystemErrorNotSupported,       ///< The operation is not implemented by this handler.
};

/**
 * A point in time, as 64-bit 100-nanosecond ticks since 0001-01-01.
 *
 * The unit and origin are fixed by interoperability: .NET's System.DateTime stores exactly this, so a
 * timestamp written by one side reads back as the same instant on the other. Using "seconds since 1970"
 * would lose the sub-second precision that file timestamps and archive metadata are recorded at.
 */
using FileTimestamp = NLS::Time::DateTime;

/**
 * One entry produced by enumeration.
 *
 * m_hash is the invalid-by-default Hash128 rather than an empty string, because "no hash recorded" and
 * "hash of nothing" must stay distinguishable; see Hash128::IsValid.
 */
struct FileEntryInfo
{
    FileEntryInfo()
    {
        m_path[0] = '\0';
    }

    bool operator==(const FileEntryInfo& other) const
    {
        return std::strcmp(m_path, other.m_path) == 0;
    }

    bool operator<(const FileEntryInfo& other) const
    {
        return std::strcmp(m_path, other.m_path) < 0;
    }

    char m_path[NLS_MAX_FILENAME_PATH]{};
    NLS::Hash128 m_hash;                 ///< content hash, invalid when the source cannot produce one
    NLS::Guid m_guid{};                  ///< asset guid, when the entry is an asset (invalid = no asset)
    FileTimestamp m_lastModified{};
    bool m_isDir = false;
    bool m_isSymLink = false;
    bool m_isHidden = false;
};

using FileEntryInfoList = std::vector<FileEntryInfo>;

/// Enumeration callback shape.
using FileSystemVisitor = bool (*)(FileEntryInfo& entry, void* visitorData);

class FileSystemHandler;
class FileAccessorHandler;
class FileSystemEntry;

struct FileEntryData;

/**
 * Per-entry state shared between a FileSystemEntry and the handler that produced it.
 *
 * The two void* fields are what lets ONE entry type serve disk, archive and in-memory sources: a handler
 * keeps whatever it needs (an archive offset, a cache slot) in m_HandlerData / m_AccessorData, and the
 * entry never learns which handler produced it. Without them every new source would need its own entry
 * type, and every caller would need to know which one it held.
 *
 * m_lastError is per-entry state rather than a return value: operations return bool and the reason
 * accumulates here, read back through FileSystemEntry::LastError. Returning a result struct instead would
 * change every signature, which is the one thing this surface must not do.
 */
struct FileEntryData
{
    FileEntryData() = default;

    ~FileEntryData();
    FileEntryData(const FileEntryData&);
    FileEntryData& operator=(const FileEntryData&);

    bool operator==(const FileEntryData& other) const
    {
        return m_handler == other.m_handler && m_accessorHandler == other.m_accessorHandler &&
            std::strcmp(m_path, other.m_path) == 0;
    }

    char m_path[NLS_MAX_FILENAME_PATH]{};   ///< the full path

    /// The handler that can handle the entry at m_path. Usually the mounted handler; a specialised one
    /// may take over later for a single entry.
    FileSystemHandler* m_handler = nullptr;
    /// The handler FileAccessor forwards to.
    FileAccessorHandler* m_accessorHandler = nullptr;

    void* m_HandlerData = nullptr;      ///< private data owned by the handler
    union
    {
        void* m_AccessorData = nullptr;  ///< private data owned by the accessor
        int m_AccessorData32;            ///< wide-pointer platforms with 32-bit file handles
    };

    /// The last error for THIS entry. Mutable so const queries can record why they failed.
    mutable FileSystemError m_lastError = kFileSystemErrorSuccess;
};

/**
 * Base class for the handle-level accessor operations.
 *
 * All ten are pure virtual because a source that cannot read at all is not a source. Operations a valid
 * source may not support (delete, copy, lock) live on FileSystemHandler with assert-by-default bodies
 * instead, so a read-only source fails loudly rather than being forced to fake a write.
 */
class NLS_CORE_API FileAccessorHandler
{
public:
    FileAccessorHandler() = default;
    virtual ~FileAccessorHandler() = default;

    FileAccessorHandler(const FileAccessorHandler&) = delete;
    FileAccessorHandler& operator=(const FileAccessorHandler&) = delete;

    virtual bool Open(FileEntryData& data, FilePermission permissions, FileAutoBehavior behavior) = 0;
    virtual bool Read(FileEntryData& data, uint64_t from, uint64_t count, void* buffer, uint64_t* actual) = 0;
    virtual bool Read(FileEntryData& data, uint64_t size, void* buffer, uint64_t* actual) = 0;
    virtual bool Write(FileEntryData& data, uint64_t at, uint64_t size, void* buffer, uint64_t* actual) = 0;
    virtual bool Write(FileEntryData& data, uint64_t size, void* buffer, uint64_t* actual) = 0;
    virtual bool Close(FileEntryData& data) = 0;
    virtual bool Seek(FileEntryData& data, int64_t offset, FileOrigin origin) = 0;
    [[nodiscard]] virtual uint64_t Position(const FileEntryData& data) const = 0;
    virtual bool SetLength(FileEntryData& data, uint64_t newSize) = 0;
    [[nodiscard]] virtual uint64_t Size(const FileEntryData& data) const = 0;
};
} // namespace NLS::Core
