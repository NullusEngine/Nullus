#pragma once
#include "CoreDef.h"
#include "Filesystem/VirtualFileSystemTypes.h"

#include <cstdint>
#include <string>

namespace NLS::Core
{
/**
 * One source of files: a directory, an archive, memory, or anything else that can answer for a path.
 *
 * A handler owns the per-entry private state (FileEntryData::m_HandlerData) and the handle state
 * (m_AccessorData), which is what lets a single FileSystemEntry represent entries from any source.
 *
 * Two groups of methods:
 *
 *  - pure virtual: the minimum a source must answer. A source that cannot tell whether it handles a path,
 *    convert a path, or report whether an entry exists is not a source.
 *  - defaulted to report kFileSystemErrorNotSupported: operations a legitimate source may not support
 *    (delete, copy, lock, trash, asset GUID). They return false and record the reason rather than
 *    asserting at runtime, because the contract explicitly allows them to be unsupported -- so
 *    "unsupported" must be an answer a caller can handle, not a crash. A read-only archive that inherits
 *    Delete() reports not-supported loudly and attributably; the alternative, requiring every handler to
 *    implement every operation, would have each of them invent a silent no-op, and a silent no-op on
 *    delete is how data outlives an operation the caller believed had happened.
 */
class NLS_CORE_API FileSystemHandler : public FileAccessorHandler
{
public:
    FileSystemHandler() = default;
    ~FileSystemHandler() override = default;

    FileSystemHandler(const FileSystemHandler&) = delete;
    FileSystemHandler& operator=(const FileSystemHandler&) = delete;

    // ---- Pure virtual: the interface a source must satisfy --------------------------------------

    /// Whether this handler can serve `path`. Called during path resolution, so it must be cheap and
    /// side-effect free.
    virtual bool CanHandle(const char* path) const = 0;

    /// Resolve a relative path against this source's root.
    virtual std::string ToAbsolute(const char* relative) = 0;

    /// Whether `path` is already absolute. Distinct from ToAbsolute: a caller may need the answer without
    /// paying for a conversion.
    virtual bool IsAbsoluteFilePath(const char* path) = 0;

    /// Fill in handler-specific state for a newly constructed entry (m_HandlerData, and any cached
    /// attributes). Paired with DestroyFileEntry so a handler can acquire and release per-entry resources.
    virtual void InitializeFileEntry(FileEntryData& data) = 0;

    /// Release what InitializeFileEntry acquired.
    virtual void DestroyFileEntry(FileEntryData& data) = 0;

    /// A short identifier for logging and diagnostics.
    [[nodiscard]] virtual const char* Name() const { return ""; }

    [[nodiscard]] virtual bool IsDir(const FileEntryData& data) const = 0;

    virtual bool CreateAsDir(FileEntryData& data) = 0;

    virtual bool Delete(FileEntryData& data, bool recursively) = 0;

    [[nodiscard]] virtual bool Exists(const FileEntryData& data) const = 0;

    /**
     * List the entries under `path`.
     *
     * `recurse` descends into subdirectories; `flags` filters by the FileEnumerationFlag masks.
     *
     * `handlerData` is the HANDLER'S OWN scratch slot for a recursive walk, not a callback. A handler
     * that caches directory state across a recursion stores it here and releases it before returning;
     * one that does not need it ignores it. It is `void**` rather than `void*` because the handler
     * REPLACES the pointer as it descends, and the caller sees the final value -- which is what lets
     * a caller pass the same slot for several nested calls and have the handler manage its lifetime.
     */
    virtual bool Enumerate(const char* path, FileEntryInfoList* outList, bool recurse,
        void** handlerData = nullptr, FileEnumerationFlag flags = kEnumerateAll) = 0;

    // ---- Defaulted: valid to be unsupported, reported rather than asserted -----------------------

    /// The parent path of an entry.
    virtual bool Parent(const FileEntryData& data, std::string& outPath) const
    {
        (void)outPath;
        data.m_lastError = kFileSystemErrorNotSupported;
        return false;
    }

    /// The final path component of an entry. Returning nullptr means this handler does not split paths;
    /// callers then fall back to Parent.
    [[nodiscard]] virtual const char* Filename(const FileEntryData& data) const
    {
        (void)data;
        return nullptr;
    }

    [[nodiscard]] virtual bool IsHidden(const FileEntryData& data) const
    {
        (void)data;
        return false;
    }

    [[nodiscard]] virtual bool IsSymLink(const FileEntryData& data) const
    {
        (void)data;
        return false;
    }

    [[nodiscard]] virtual bool IsReadOnly(const FileEntryData& data) const
    {
        (void)data;
        return false;
    }

    /// The modification time. A source with no notion of time returns a default FileTimestamp, which
    /// compares as the epoch -- callers comparing timestamps should treat that as "unknown" rather than
    /// as "modified in year 1".
    [[nodiscard]] virtual FileTimestamp LastModified(const FileEntryData& data) const
    {
        (void)data;
        return FileTimestamp{};
    }

    [[nodiscard]] virtual bool IsLocked(const FileEntryData& data)
    {
        (void)data;
        return false;
    }

    /// A fast pre-computed hash, when the source has one stored (an archive can). Returning false means
    /// the caller must compute a full hash itself.
    virtual bool HasFastHash(const FileEntryData& data, Hash128& fastHash)
    {
        (void)data;
        (void)fastHash;
        return false;
    }

    virtual bool SetFlags(FileEntryData& data, uint32_t attributeMask, uint32_t attributeValue)
    {
        (void)data;
        (void)attributeMask;
        (void)attributeValue;
        data.m_lastError = kFileSystemErrorNotSupported;
        return false;
    }

    virtual bool CreateAsFile(FileEntryData& data)
    {
        (void)data;
        data.m_lastError = kFileSystemErrorNotSupported;
        return false;
    }

    /// Moving to a recycle bin rather than deleting. Defaults to a plain recursive delete, which is a
    /// correct fallback for any source that cannot recycle.
    virtual bool MoveToTrash(FileEntryData& data)
    {
        return Delete(data, true);
    }

    /// Resolve a symlink to its target, when the source has symlinks.
    virtual bool Target(const FileEntryData& data, FileSystemEntry& outSymLink) const
    {
        (void)outSymLink;
        data.m_lastError = kFileSystemErrorNotSupported;
        return false;
    }

    virtual bool Lock(FileEntryData& data, FileLockMode lockMode)
    {
        (void)data;
        (void)lockMode;
        data.m_lastError = kFileSystemErrorNotSupported;
        return false;
    }

    virtual bool SetReadOnly(FileEntryData& data, bool readOnly)
    {
        (void)data;
        (void)readOnly;
        data.m_lastError = kFileSystemErrorNotSupported;
        return false;
    }

    virtual bool Copy(FileEntryData& from, FileEntryData& to)
    {
        (void)to;
        from.m_lastError = kFileSystemErrorNotSupported;
        return false;
    }

    /// Rename without exposing an intermediate state. A source that cannot do this atomically must report
    /// not-supported rather than falling back to copy-then-delete, because that fallback is not atomic and
    /// the caller asked for atomicity.
    virtual bool AtomicMove(FileEntryData& from, FileEntryData& to)
    {
        from.m_lastError = kFileSystemErrorNotSupported;
        (void)to;
        return false;
    }

    /// The asset GUID backing this entry, for sources that index assets.
    [[nodiscard]] virtual NLS::Guid GetAssetGUID(const FileEntryData& data) const
    {
        (void)data;
        return NLS::Guid::Empty();
    }

    /// Copy an entry into local storage, for sources that are remote or archived.
    virtual bool MakeLocal(FileEntryData& data, bool overwriteIfAlreadyExistsLocally)
    {
        (void)data;
        (void)overwriteIfAlreadyExistsLocally;
        data.m_lastError = kFileSystemErrorNotSupported;
        return false;
    }

    /// Describe where the bytes actually live, for a source that virtualizes them.
    virtual bool ToLocal(const FileEntryData& data, std::string& localPath, uint64_t& offset,
        uint64_t& size) const
    {
        (void)localPath;
        (void)offset;
        (void)size;
        data.m_lastError = kFileSystemErrorNotSupported;
        return false;
    }

    virtual bool Touch(FileEntryData& data)
    {
        (void)data;
        data.m_lastError = kFileSystemErrorNotSupported;
        return false;
    }

    /// Create a file and write its contents in one operation. Atomic on sources that support it; a source
    /// that cannot must report not-supported, since the caller asked for the atomicity.
    virtual bool CreateFileWithContentAtomically(const FileEntryData& data, const void* buffer,
        uint64_t size)
    {
        (void)buffer;
        (void)size;
        data.m_lastError = kFileSystemErrorNotSupported;
        return false;
    }

    /// Whether this source can produce a real host path for a virtual one.
    [[nodiscard]] virtual bool CanConvertToAbsolutePath(const char* path) const
    {
        (void)path;
        return false;
    }

    /// Map a host path to the logical path this source uses, when the two differ.
    [[nodiscard]] virtual std::string ToLogicalPath(const std::string& physicalPath) const
    {
        (void)physicalPath;
        return {};
    }
};
} // namespace NLS::Core
