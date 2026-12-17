#pragma once
#include "CoreDef.h"
#include "Filesystem/FileSystemHandler.h"
#include "Filesystem/VirtualFileSystemTypes.h"

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace NLS::Core
{
/**
 * What Copy does when the destination already exists.
 *
 * A parameter rather than an implicit behaviour, because the underlying call's default is to FAIL on an
 * existing destination -- which surprises callers -- while callers who pass overwrite by reflex may not have
 * meant to clobber anything. Making it explicit forces the decision at each call site.
 */
enum class CopyOverwritePolicy
{
    /// Refuse, reporting kFileSystemErrorAlreadyExists.
    kFail,
    /// Replace the destination.
    kOverwrite,
    /// Leave the existing destination untouched and report success.
    kSkip,
};

/**
 * The single entry point for filesystem work.
 *
 * Delegates rather than reimplements. The path accessors forward to NLS::Platform::SystemInfo, which already
 * owns where user data and caches live; mounts forward to ContentSourceTable, which already owns the
 * longest-prefix resolution. A second implementation of either would be a second source of truth that
 * diverges the first time one side is corrected.
 *
 * The instance is a process-wide singleton reached through GetFileSystem(); it holds no
 * state beyond what it delegates to, so a caller sees the same calls regardless of how
 * it was obtained.
 */
class NLS_CORE_API FileSystem
{
public:
    static FileSystem& Get();

    // ---- current directory ----------------------------------------------------------------

    /// The process working directory. Not cached: another part of the engine may change it between calls,
    /// and a cached copy would then be wrong in a way that is hard to see.
    [[nodiscard]] std::string CurrentDirectory() const;

    /// Set the working directory, returning the previous one.
    std::string ChangeCurrentDirectory(const std::string& newCurrentDirectory);

    /// Make `relative` absolute against the current directory. Delegates to std::filesystem, because
    /// hand-written drive-letter and UNC handling is where this usually goes subtly wrong.
    [[nodiscard]] std::string ToAbsolute(const char* relative) const;

    [[nodiscard]] bool IsAbsoluteFilePath(const char* path) const;

    // ---- application paths ----------------------------------------------------------------

    /// The running executable's full path. The one accessor genuinely new here.
    [[nodiscard]] std::string GetExecutablePath() const;

    /// The application path. Equal to the executable path unless a packaged layout says otherwise.
    [[nodiscard]] std::string GetApplicationPath() const;

    /// The directory containing the application.
    [[nodiscard]] std::string GetApplicationFolder() const;

    /// Per-user data directory. Delegates to Platform::SystemInfo::GetPersistentDataPath.
    [[nodiscard]] std::string GetUserAppDataFolder() const;

    /// Per-user cache directory. Delegates to Platform::SystemInfo::GetTemporaryCachePath.
    [[nodiscard]] std::string GetUserAppCacheFolder() const;

    /// Machine-wide application data directory. Delegates to GetCommonPersistentDataPath.
    [[nodiscard]] std::string GetSharedApplicationDataFolder() const;

    /// Empty: Nullus has no packaged-managed layout. A caller can test for empty rather than being handed a
    /// path that does not exist.
    [[nodiscard]] std::string GetApplicationManagedPath() const;

    /// Empty, for the same reason as GetApplicationManagedPath.
    [[nodiscard]] std::string GetApplicationContentsPath() const;

    /// Set an explicit application path, overriding the executable-derived one.
    void SetApplicationPath(const std::string& path);

    // ---- mounts ---------------------------------------------------------------------------

    /// Forward to ContentSourceTable. The facade keeps no mount list of its own.
    bool MountHandler(const std::string& hostRoot, const std::string& archiveOrDirectoryPath,
        std::string* diagnostics = nullptr);

    bool UnmountHandler(const std::string& hostRoot);

    [[nodiscard]] bool IsMounted(const std::string& hostOrLogicalPath) const;

    // ---- convenience operations ------------------------------------------------------------

    /// Create a directory and every missing parent.
    bool CreatePath(const std::string& path, std::string* diagnostics = nullptr);

    /// Delete a file or directory. `recurse` decides whether a non-empty directory is removed.
    bool Delete(const std::string& path, bool recurse = true, std::string* diagnostics = nullptr);

    /// The size of a file in bytes, or nothing when it cannot be read.
    [[nodiscard]] std::optional<uint64_t> GetSizeAtPath(const std::string& path) const;

    /// List the entries under `path`.
    ///
    /// `handlerData` is forwarded to the handler as its own scratch slot; see FileSystemHandler::Enumerate.
    bool Enumerate(const std::string& path, FileEntryInfoList* outList, bool recurse,
        void** handlerData = nullptr, FileEnumerationFlag flags = kEnumerateAll);

    /// Create ONE directory. The parent must already exist.
    ///
    /// Distinct from CreatePath, which makes every missing parent: a caller creating a directory inside an
    /// already-validated parent wants a failure when the parent is gone, because that means its own
    /// precondition was wrong. Collapsing the two would hide that.
    bool CreateSingleDirectory(const std::string& path, std::string* diagnostics = nullptr);

    /// Move a path, preferring an atomic rename.
    ///
    /// Falls back to copy-then-delete ONLY when the rename reports cross-device link, because that is the
    /// single case where a fallback is correct. The copy is not atomic, so a crash between it and the delete
    /// leaves two files -- which is why the fallback is not taken for other failures, and why the delete's
    /// own failure is reported rather than swallowed.
    bool Move(const std::string& from, const std::string& to, std::string* diagnostics = nullptr);

    /// Rename WITHOUT any fallback: if the platform cannot rename, the caller is told why.
    ///
    /// Move() exists for callers that want the path moved and will accept a copy when the rename cannot
    /// cross a device boundary. That is the WRONG contract for a transaction step: a commit or rollback
    /// sequence assumes the operation either happens as one atomic replacement or not at all, and a
    /// copy-then-delete fallback would leave BOTH paths populated in the middle of a rollback that has
    /// already decided what the disk should look like.
    ///
    /// So this reports `kFileSystemErrorCrossVolumeMove` rather than papering over it -- the same
    /// distinction the handler's AtomicMove draws, surfaced for callers that need it. NOT part of the
    /// mirrored reference surface: the reference has only Move(), and its callers accept the fallback.
    bool AtomicMove(const std::string& from, const std::string& to, std::string* diagnostics = nullptr);

    /// Copy a file or a directory tree, with the overwrite policy stated by the caller.
    bool Copy(const std::string& from, const std::string& to,
        CopyOverwritePolicy policy = CopyOverwritePolicy::kFail, std::string* diagnostics = nullptr);

    /// Apply a POSIX-style permission mask. Reports kFileSystemErrorNotSupported where the platform has no
    /// such concept, rather than pretending to have applied it.
    bool SetPermissions(const std::string& path, uint32_t mode, std::string* diagnostics = nullptr);

    /// Move a file into the platform's recycle bin, falling back to a plain delete where unsupported.
    bool MoveToTrash(const std::string& path, std::string* diagnostics = nullptr);


    // ---- equivalents of the remaining surface ---------------------------------------------

    /// Free bytes on the device holding `path`. Zero when it cannot be determined -- which is also
    /// what a full disk reports, so a caller must treat zero as "unknown or full" rather than as
    /// "no space available to ask about".
    [[nodiscard]] uint64_t GetAvailableDiskSpace(const char* path) const;

    /// The last error, as the message the OS or the query surface produced. Empty when nothing
    /// failed since the last successful operation.
    ///
    /// Stateful by nature: this reports what the most recent failing call recorded, so a caller
    /// needing a failure reason should read it immediately rather than later.
    [[nodiscard]] std::string LastErrorMessage() const;

    /// The last error code. Distinct from LastErrorMessage: a caller branching on the cause wants
    /// the enum, one writing a log wants the text.
    [[nodiscard]] FileSystemError LastError() const;

    /// Whether the virtual file system is available at all. Always true here: the facade is
    /// constructed on first use and never torn down, so there is no "mounted then shut down"
    /// state to report. Present because callers ported from another surface ask before using it.
    [[nodiscard]] static bool IsMounted();

    /// The handler that owns the local file system. Never null: the default handler is created on first
    /// use and covers every path no other source claims.
    [[nodiscard]] FileSystemHandler* LocalFileSystem() const;

    /// The handler that will serve `path`, resolved through the mount table and falling back to the local
    /// handler. This is what makes one entry point serve a disk file and a mounted archive alike.
    [[nodiscard]] FileSystemHandler* GetHandlerForPath(const char* path) const;

private:
    FileSystem() = default;

    /// Overrides GetApplicationPath when set; empty means "derive from the executable".
    std::string m_applicationPath;

    /// What the most recent failing call recorded, for LastErrorMessage/LastError.
    mutable FileSystemError m_lastError = kFileSystemErrorSuccess;
    mutable std::string m_lastErrorMessage;

    /// Records a handler's failure into the facade's last-error state, translating the enum to the text that
    /// callers reading `diagnostics` already expect.
    void RecordFailure(const FileEntryData& data, std::string* diagnostics) const;

    /// The default handler, created on first use.
    [[nodiscard]] FileSystemHandler* EnsureLocalHandler() const;

    mutable std::unique_ptr<FileSystemHandler> m_localHandler;
    mutable std::mutex m_localHandlerMutex;
};

/**
 * Enumerates one or more mount points and hands each entry to a visitor.
 *
 * Separate from FileSystem::Enumerate because the two answer different questions: the facade lists the
 * CONTENTS of one path, while this walks a set of mounted roots and lets the visitor stop early.
 *
 * `Mount` takes a path and an optional handler. A handler is accepted so a caller can direct the walk at a
 * specific source, but this implementation does not keep per-handler objects -- the mounted roots are
 * resolved through ContentSourceTable, which is where mounts actually live. Passing a handler therefore
 * records it for the caller's own bookkeeping without changing which source serves the path.
 */
class NLS_CORE_API FileSystemEnumerator
{
public:
    /// Drop the mount points this enumerator has accumulated. Does not unmount anything globally.
    void Clear();

    /// Add a mount point to this enumerator.
    void Mount(const char* path, FileSystemHandler* handler = nullptr);
    void Mount(const std::string& path, FileSystemHandler* handler = nullptr);

    /**
     * Walk every mounted path, calling `visitor` per entry.
     *
     * A visitor returning false CANCELS the walk, and the return value then reflects the cancellation: the
     * distinction between "finished" and "stopped early" is something a caller may need, so it is reported
     * rather than flattened into true.
     *
     * Returns false when the walk could not start -- no mount points, or a mounted path that cannot be
     * listed.
     */
    bool Enumerate(FileSystemVisitor visitor, void* visitorData = nullptr,
        FileEnumerationFlag flags = kEnumerateAll);

private:
    void EnumerateDirectory(const char* path, FileSystemVisitor visitor, void* visitorData,
        FileEnumerationFlag flags);

    struct MountPoint
    {
        std::string m_path;
        FileSystemHandler* m_handler = nullptr;
    };

    std::vector<MountPoint> m_mountPoints;
};

/// The process-wide facade, matching the shape of a global accessor.
[[nodiscard]] NLS_CORE_API FileSystem& GetFileSystem();
} // namespace NLS::Core
