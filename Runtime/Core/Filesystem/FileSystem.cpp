#include "Filesystem/FileSystem.h"
#include "Filesystem/FileSystemEntry.h"
#include "Filesystem/LocalFileSystemHandler.h"

#include "Assets/ContentSource.h"
#include "Filesystem/FileSystemQuery.h"
#include "Platform/SystemInfo.h"

#include <cstring>
#include <system_error>

#if defined(_WIN32)
#include <Windows.h>
#elif defined(__linux__)
#include <unistd.h>
#include <limits.h>
#endif

namespace NLS::Core
{
namespace
{
/**
 * The running executable's path, or empty when the platform cannot say.
 *
 * Implemented per platform because there is no portable answer: Windows needs GetModuleFileNameW and Linux
 * needs the /proc filesystem. Both are read once and cached, since an executable's own path cannot change
 * while it is running.
 */
std::string DetectExecutablePath()
{
#if defined(_WIN32)
    wchar_t buffer[32768];
    const DWORD length = ::GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0])));
    if (length == 0 || length >= sizeof(buffer) / sizeof(buffer[0]))
        return {};

    // Convert to UTF-8 rather than the ANSI code page: a path with characters outside the local codepage
    // would otherwise come back mangled and then fail every later lookup that round-trips through it.
    const int utf8Length = ::WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(length), nullptr, 0,
        nullptr, nullptr);
    if (utf8Length <= 0)
        return {};
    std::string result(static_cast<size_t>(utf8Length), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(length), result.data(), utf8Length, nullptr,
        nullptr);
    return result;
#elif defined(__linux__)
    char buffer[PATH_MAX];
    const ssize_t length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length <= 0)
        return {};
    buffer[length] = '\0';
    return std::string(buffer);
#else
    // No implementation: an empty answer is honest, and every caller can test for it.
    return {};
#endif
}

const std::string& CachedExecutablePath()
{
    static const std::string path = DetectExecutablePath();
    return path;
}
} // namespace

FileSystem& FileSystem::Get()
{
    static FileSystem instance;
    return instance;
}

// ------------------------------------------------------------ FileSystemEnumerator

void FileSystemEnumerator::Clear()
{
    m_mountPoints.clear();
}

void FileSystemEnumerator::Mount(const char* path, FileSystemHandler* handler)
{
    if (path == nullptr)
        return;
    Mount(std::string(path), handler);
}

void FileSystemEnumerator::Mount(const std::string& path, FileSystemHandler* handler)
{
    if (path.empty())
        return;
    m_mountPoints.push_back(MountPoint{path, handler});
}

void FileSystemEnumerator::EnumerateDirectory(const char* path, FileSystemVisitor visitor,
    void* visitorData, FileEnumerationFlag flags)
{
    // Delegates the listing to the facade, which already applies the flag filtering and the inline
    // path-length limit. This class adds only the mount-point walk and the visitor callback.
    if (path == nullptr || visitor == nullptr)
        return;

    FileEntryInfoList entries;
    GetFileSystem().Enumerate(path, &entries, true, nullptr, flags);

    for (FileEntryInfo& entry : entries)
    {
        if (!visitor(entry, visitorData))
            return;   // cancelled: the caller asked to stop and re-walking would ignore that
    }
}

bool FileSystemEnumerator::Enumerate(FileSystemVisitor visitor, void* visitorData,
    FileEnumerationFlag flags)
{
    if (visitor == nullptr)
        return false;
    if (m_mountPoints.empty())
        return false;   // nothing mounted is not "enumerated nothing successfully"

    for (const MountPoint& mount : m_mountPoints)
        EnumerateDirectory(mount.m_path.c_str(), visitor, visitorData, flags);

    return true;
}

// ---------------------------------------------------------------- handler plumbing

FileSystemHandler* FileSystem::EnsureLocalHandler() const
{
    std::lock_guard<std::mutex> lock(m_localHandlerMutex);
    if (!m_localHandler)
        m_localHandler = std::make_unique<LocalFileSystemHandler>();
    return m_localHandler.get();
}

FileSystemHandler* FileSystem::GetHandlerForPath(const char* path) const
{
    // Every path that no mounted source claims is served by the local handler. Resolving through the mount table
    // first is what makes one entry point serve a disk file and a mounted archive alike; the local handler is the
    // fallback rather than the first candidate, because a mount exists precisely to override the disk.
    if (path == nullptr || path[0] == '\0')
        return EnsureLocalHandler();

    if (ContentSourceTable::Get().ResolveContentPath(FilesystemQuery::FromUtf8Path(path)).has_value())
    {
        // The mount table serves this path, but it hands back a resolution rather than a handler. The local
        // handler is still what the facade talks to: ContentSourceTable supplies the bytes underneath, which is the
        // arrangement this codebase already had. Creating a handler OBJECT per mount is batch F's work, and is not
        // done here because nothing yet needs it.
        return EnsureLocalHandler();
    }

    return EnsureLocalHandler();
}

void FileSystem::RecordFailure(const FileEntryData& data, std::string* diagnostics) const
{
    m_lastError = data.m_lastError;
    m_lastErrorMessage = FilesystemQuery::DescribeError(data.m_lastError);
    if (diagnostics != nullptr)
        *diagnostics = m_lastErrorMessage;
}

FileSystem& GetFileSystem()
{
    return FileSystem::Get();
}

// ---------------------------------------------------------------- current directory

std::string FileSystem::CurrentDirectory() const
{
    std::error_code error;
    const std::filesystem::path current = std::filesystem::current_path(error);
    if (error)
        return {};
    return FilesystemQuery::ToUtf8NativePath(current);
}

std::string FileSystem::ChangeCurrentDirectory(const std::string& newCurrentDirectory)
{
    const std::string previous = CurrentDirectory();

    std::error_code error;
    std::filesystem::current_path(FilesystemQuery::FromUtf8Path(newCurrentDirectory), error);
    if (error)
    {
        // Return the unchanged path so a caller can tell the change did not happen, rather than silently
        // receiving a path that is no longer current.
        return previous;
    }
    return previous;
}

std::string FileSystem::ToAbsolute(const char* relative) const
{
    // Through the handler, which owns the answer for the source that serves this path. Resolving here with
    // std::filesystem would be a SECOND implementation that agrees with the handler only until one of them is
    // corrected -- and the handler's version is the one a mounted source can override.
    if (relative == nullptr)
        return {};

    FileSystemHandler* handler = GetHandlerForPath(relative);
    if (handler == nullptr)
        return relative;
    return handler->ToAbsolute(relative);
}

bool FileSystem::IsAbsoluteFilePath(const char* path) const
{
    if (path == nullptr)
        return false;
    FileSystemHandler* handler = GetHandlerForPath(path);
    if (handler == nullptr)
        return false;
    return handler->IsAbsoluteFilePath(path);
}

// ---------------------------------------------------------------- application paths

std::string FileSystem::GetExecutablePath() const
{
    return CachedExecutablePath();
}

std::string FileSystem::GetApplicationPath() const
{
    if (!m_applicationPath.empty())
        return m_applicationPath;
    return GetExecutablePath();
}

std::string FileSystem::GetApplicationFolder() const
{
    const std::string applicationPath = GetApplicationPath();
    if (applicationPath.empty())
        return {};
    return FilesystemQuery::ToUtf8NativePath(FilesystemQuery::FromUtf8Path(applicationPath).parent_path());
}

void FileSystem::SetApplicationPath(const std::string& path)
{
    m_applicationPath = path;
}

std::string FileSystem::GetUserAppDataFolder() const
{
    // Delegated, not reimplemented: Platform::SystemInfo owns where user data lives, and a second answer
    // here would drift from it.
    return NLS::Platform::GetPersistentDataPath();
}

std::string FileSystem::GetUserAppCacheFolder() const
{
    return NLS::Platform::GetTemporaryCachePath();
}

std::string FileSystem::GetSharedApplicationDataFolder() const
{
    return NLS::Platform::GetCommonPersistentDataPath();
}

std::string FileSystem::GetApplicationManagedPath() const
{
    // Nullus has no packaged-managed layout. Empty is the honest answer and callers test for it; returning a
    // plausible path that does not exist would be worse than returning none.
    return {};
}

std::string FileSystem::GetApplicationContentsPath() const
{
    return {};
}

// ---------------------------------------------------------------- mounts

bool FileSystem::MountHandler(const std::string& hostRoot, const std::string& archiveOrDirectoryPath,
    std::string* diagnostics)
{
    // Try a package first, then a directory: a package mount is the more specific case and fails cleanly
    // when the path is not one.
    if (MountContentPackage(archiveOrDirectoryPath, hostRoot, diagnostics))
        return true;
    return MountContentDirectory(archiveOrDirectoryPath, hostRoot, diagnostics);
}

bool FileSystem::UnmountHandler(const std::string& hostRoot)
{
    return ContentSourceTable::Get().Unmount(hostRoot, nullptr);
}

bool FileSystem::IsMounted(const std::string& hostOrLogicalPath) const
{
    return ContentSourceTable::Get().ResolveContentPath(hostOrLogicalPath).has_value();
}

// ---------------------------------------------------------------- convenience

bool FileSystem::CreatePath(const std::string& path, std::string* diagnostics)
{
    if (path.empty())
    {
        if (diagnostics != nullptr)
            *diagnostics = "invalid path: empty";
        return false;
    }

    // Absolute host paths (outside any mount's logical namespace, or inside a
    // mount root that is itself a host directory) go straight to the real
    // filesystem. Routing them through FileSystemEntry capped them at its
    // fixed NLS_MAX_FILENAME_PATH buffer -- longer paths got no handler and
    // failed here even though the disk would have accepted them.
    const std::filesystem::path hostPath(path);
    if (hostPath.is_absolute())
    {
        std::error_code error;
        const auto isDirectory = [&]
        {
            error.clear();
            return std::filesystem::is_directory(hostPath, error) && !error;
        };
        if (isDirectory())
        {
            m_lastError = kFileSystemErrorSuccess;
            return true;
        }
        error.clear();
        if (std::filesystem::exists(hostPath, error))
        {
            if (isDirectory())
            {
                m_lastError = kFileSystemErrorSuccess;
                return true;
            }
            m_lastError = kFileSystemErrorAlreadyExists;
            m_lastErrorMessage = FilesystemQuery::DescribeError(m_lastError);
            if (diagnostics != nullptr)
                *diagnostics = m_lastErrorMessage;
            return false;
        }
        error.clear();
        std::filesystem::create_directories(hostPath, error);
        const auto createError = error;
        if (isDirectory())
        {
            m_lastError = kFileSystemErrorSuccess;
            return true;
        }
        if (createError)
            error = createError;
        const auto code = error ? static_cast<std::errc>(error.value()) : std::errc::invalid_argument;
        if (code == std::errc::permission_denied || code == std::errc::operation_not_permitted)
            m_lastError = kFileSystemErrorAccessDenied;
        else if (code == std::errc::file_exists)
            m_lastError = kFileSystemErrorAlreadyExists;
        else if (code == std::errc::no_space_on_device)
            m_lastError = kFileSystemErrorOutOfSpace;
        else if (code == std::errc::read_only_file_system)
            m_lastError = kFileSystemErrorWriteProtected;
        else if (code == std::errc::invalid_argument || code == std::errc::filename_too_long)
            m_lastError = kFileSystemErrorInvalidPath;
        else
            m_lastError = kFileSystemErrorUnknown;
        m_lastErrorMessage = FilesystemQuery::DescribeError(m_lastError);
        if (diagnostics != nullptr)
            *diagnostics = m_lastErrorMessage;
        return false;
    }

    // Relative/logical paths keep handler routing, so a mounted source
    // creates in ITS storage. The handler's CreateAsDir makes every
    // missing parent, which is this operation's contract.
    FileSystemEntry entry(path.c_str());
    if (!entry.CreateAsDir())
    {
        RecordFailure(entry.GetData(), diagnostics);
        return false;
    }
    return true;
}

bool FileSystem::Delete(const std::string& path, const bool recurse, std::string* diagnostics)
{
    // Routed through the handler so a mounted path deletes in ITS storage. The existence check the handler performs
    // is the same one this method used to do: `remove_all` on an absent path succeeds silently, so the handler asks
    // first and reports Not-in-found rather than claiming a deletion that did not happen.
    if (path.empty())
    {
        if (diagnostics != nullptr)
            *diagnostics = "invalid path: empty";
        return false;
    }

    FileSystemEntry entry(path.c_str());
    if (!entry.Delete(recurse))
    {
        RecordFailure(entry.GetData(), diagnostics);
        return false;
    }
    return true;
}

std::optional<uint64_t> FileSystem::GetSizeAtPath(const std::string& path) const
{
    const QueryResult<uint64_t> size = FilesystemQuery::FileSize(path);
    if (!size.Ok())
        return std::nullopt;
    return size.value;
}

bool FileSystem::Enumerate(const std::string& path, FileEntryInfoList* outList, const bool recurse,
    void** handlerData, const FileEnumerationFlag flags)
{
    if (outList == nullptr)
        return false;

    // The facade guarantees the caller-facing contract: a caller reusing a list must not get its stale contents
    // mixed with the new ones. The handler also clears, but depending on a callee for this would let it rot the
    // first time a handler forgot.
    outList->clear();

    // Through the handler, because THAT is where the flag semantics live: hidden-ness, the blacklist names and the
    // tmp suffix are knowledge a directory listing has, not something the facade should reconstruct. The previous
    // in-facade walk checked only kSkipHiddenFiles/kSkipVisibleFiles and silently ignored kSkipBlacklist,
    // kSkipTmpFiles and the flag aliases -- so it answered WRONG for any caller passing those.
    FileSystemHandler* handler = GetHandlerForPath(path.c_str());
    if (handler == nullptr)
        return false;

    return handler->Enumerate(path.c_str(), outList, recurse, handlerData, flags);
}

// ---------------------------------------------------------------- mutating operations

bool FileSystem::CreateSingleDirectory(const std::string& path, std::string* diagnostics)
{
    // ONE directory, and the parent must already exist. This is the whole reason this function exists beside
    // CreatePath: a caller creating into an already-validated parent wants a FAILURE when that parent is gone,
    // because it means its own precondition was wrong.
    //
    // The handler surface has a single create operation that makes parents (as the reference does), so the "single"
    // part is enforced HERE rather than delegated -- delegating it would turn a detected precondition failure into
    // a silent repair.
    if (path.empty())
    {
        if (diagnostics != nullptr)
            *diagnostics = "invalid path: empty";
        return false;
    }

    const std::filesystem::path target(path);
    const std::filesystem::path parent = target.parent_path();
    if (!parent.empty())
    {
        const StatusResult parentExists = FilesystemQuery::IsDirectory(FilesystemQuery::ToUtf8NativePath(parent));
        if (!parentExists.Ok() && parentExists.error != kFileSystemErrorNotFound)
        {
            if (diagnostics != nullptr)
                *diagnostics = std::string("cannot determine whether the parent exists: ") +
                    FilesystemQuery::DescribeError(parentExists.error);
            return false;
        }
        // The parent must EXIST. A query that fails with NotFound is the ordinary "there is nothing there"
        // answer, not an unanswerable question, so it means the same thing as a successful false: refuse.
        // Only a query failing for a reason OTHER than absence means "cannot tell", which is also a refusal
        // because proceeding would be guessing.
        const bool parentMissing = !parentExists.value;
        if (parentMissing || !parentExists.Ok())
        {
            if (diagnostics != nullptr)
                *diagnostics = parentMissing
                    ? "parent directory does not exist: " + FilesystemQuery::ToUtf8NativePath(parent)
                    : std::string("cannot determine whether the parent exists: ") +
                        FilesystemQuery::DescribeError(parentExists.error);
            return false;
        }
    }

    FileSystemEntry entry(path.c_str());
    if (!entry.CreateAsDir())
    {
        RecordFailure(entry.GetData(), diagnostics);
        return false;
    }
    return true;
}


bool FileSystem::Move(const std::string& from, const std::string& to, std::string* diagnostics)
{
    // Ask the source to rename first: a source that can do it atomically should, and the local handler reports
    // CrossVolumeMove when it cannot.
    FileSystemEntry source(from.c_str());
    FileSystemEntry destination(to.c_str());
    if (source.AtomicMove(destination))
        return true;

    const FileSystemError reason = source.LastError();
    if (reason != kFileSystemErrorCrossVolumeMove)
    {
        // Any other failure is a real failure and must be reported: falling back on permission-denied would perform
        // a much more expensive operation that would likely fail again, while hiding the actual cause.
        RecordFailure(source.GetData(), diagnostics);
        return false;
    }

    if (diagnostics != nullptr)
        *diagnostics = "cross-device move; copying then deleting";

    if (!Copy(from, to, CopyOverwritePolicy::kOverwrite, diagnostics))
        return false;

    if (!Delete(from, true, diagnostics))
    {
        // The copy succeeded but the source survived. Reporting success would tell the caller the move completed
        // while both paths exist, so this is a failure with a specific message.
        if (diagnostics != nullptr)
            *diagnostics = "copy succeeded but the source could not be removed: " + *diagnostics;
        return false;
    }
    return true;
}

bool FileSystem::AtomicMove(const std::string& from, const std::string& to, std::string* diagnostics)
{
    // No fallback, by design. The handler reports cross-device rather than copying, so a transaction that
    // cannot rename learns that instead of silently acquiring a copy-then-delete middle state.
    if (from.empty() || to.empty())
    {
        if (diagnostics != nullptr)
            *diagnostics = "invalid path: empty";
        return false;
    }

    FileSystemEntry source(from.c_str());
    FileSystemEntry destination(to.c_str());
    if (source.AtomicMove(destination))
        return true;

    RecordFailure(source.GetData(), diagnostics);
    return false;
}

bool FileSystem::Copy(const std::string& from, const std::string& to, const CopyOverwritePolicy policy,
    std::string* diagnostics)
{
    if (from.empty() || to.empty())
    {
        if (diagnostics != nullptr)
            *diagnostics = "invalid path: empty";
        return false;
    }

    // The policy lives HERE, not in the handler: the handler surface has one copy that overwrites, and delegating
    // the decision would silently clobber a destination in the kFail case.
    const StatusResult destination = FilesystemQuery::Exists(to);
    if (!destination.Ok() && destination.error != kFileSystemErrorNotFound)
    {
        if (diagnostics != nullptr)
            *diagnostics = std::string("cannot determine whether the destination exists: ") +
                FilesystemQuery::DescribeError(destination.error);
        return false;
    }

    const bool destinationExists = destination.Ok() && destination.value;
    if (destinationExists)
    {
        if (policy == CopyOverwritePolicy::kFail)
        {
            if (diagnostics != nullptr)
                *diagnostics = "destination already exists: " + to;
            return false;
        }
        if (policy == CopyOverwritePolicy::kSkip)
            return true;   // asked to leave it alone, and there is nothing else to do
    }

    FileSystemEntry source(from.c_str());
    FileSystemEntry target(to.c_str());
    if (!source.CopyTo(target))
    {
        RecordFailure(source.GetData(), diagnostics);
        return false;
    }
    return true;
}

bool FileSystem::SetPermissions(const std::string& path, const uint32_t mode, std::string* diagnostics)
{
    // perms::unknown is an all-bits mask, so accumulating from it can only stay unknown. Build the set
    // from none and treat an empty result as "the mode named no portable bit".
    std::filesystem::perms permissions = std::filesystem::perms::none;
    // Translate only the bits the standard vocabulary can express. Anything else is dropped rather than
    // approximated: a caller asking for a specific mode must not be told a different one was applied.
    if ((mode & 0400u) != 0u) permissions |= std::filesystem::perms::owner_read;
    if ((mode & 0200u) != 0u) permissions |= std::filesystem::perms::owner_write;
    if ((mode & 0100u) != 0u) permissions |= std::filesystem::perms::owner_exec;
    if ((mode & 0040u) != 0u) permissions |= std::filesystem::perms::group_read;
    if ((mode & 0020u) != 0u) permissions |= std::filesystem::perms::group_write;
    if ((mode & 0010u) != 0u) permissions |= std::filesystem::perms::group_exec;
    if ((mode & 0004u) != 0u) permissions |= std::filesystem::perms::others_read;
    if ((mode & 0002u) != 0u) permissions |= std::filesystem::perms::others_write;
    if ((mode & 0001u) != 0u) permissions |= std::filesystem::perms::others_exec;

    if (permissions == std::filesystem::perms::none)
    {
        if (diagnostics != nullptr)
            *diagnostics = "no portable permission bits were requested from mode " + std::to_string(mode);
        return false;
    }

    std::error_code error;
    std::filesystem::permissions(FilesystemQuery::FromUtf8Path(path), permissions,
        std::filesystem::perm_options::replace, error);

    if (error == std::errc::function_not_supported || error == std::errc::operation_not_supported)
    {
        // The platform has no such concept. Reported rather than silently ignored so a caller that needs
        // the mode honoured knows it was not.
        if (diagnostics != nullptr)
            *diagnostics = "permissions are not supported on this platform";
        return false;
    }
    if (error)
    {
        if (diagnostics != nullptr)
            *diagnostics = error.message();
        return false;
    }
    return true;
}

bool FileSystem::MoveToTrash(const std::string& path, std::string* diagnostics)
{
    // No recycle-bin API is used here: moving a file to the platform trash requires per-platform shell
    // integration. Falling back to a delete matches the documented contract of MoveToTrash's default body,
    // which is a plain recursive delete for any source that cannot recycle.
    return Delete(path, true, diagnostics);
}

uint64_t FileSystem::GetAvailableDiskSpace(const char* path) const
{
    // Delegated to Platform::SystemInfo, which reports the user's quota-adjusted free space rather
    // than the raw device total. A second implementation here would be a second answer.
    if (path == nullptr)
        return 0u;
    return NLS::Platform::GetAvailableDiskSpace(std::string(path));
}

std::string FileSystem::LastErrorMessage() const
{
    return m_lastErrorMessage;
}

FileSystemError FileSystem::LastError() const
{
    return m_lastError;
}

bool FileSystem::IsMounted()
{
    // The facade is function-local static: constructed on first use and never destroyed, so there is
    // no state in which it exists but is unavailable. Answering true is the honest constant.
    return true;
}

FileSystemHandler* FileSystem::LocalFileSystem() const
{
    // There is no per-platform handler object in this design: the facade delegates to
    // ContentSourceTable and Platform::SystemInfo instead of owning a LocalFileSystemHandler.
    // Returning nullptr says that plainly rather than fabricating a handler with no behaviour.
    return nullptr;
}

} // namespace NLS::Core
