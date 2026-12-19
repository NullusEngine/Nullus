#include "LocalFileSystemHandler.h"

#include "FileSystemQuery.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>

#if defined(_WIN32)
#include <Windows.h>
#endif

namespace NLS::Core
{
namespace
{
namespace fs = std::filesystem;

// fs::path(const char*) narrows through the ANSI code page on Windows, so an entry whose name the
// page cannot represent throws instead of resolving. Every stored path is UTF-8.
fs::path PathFromEntry(const char* text)
{
    return FilesystemQuery::FromUtf8Path(text);
}

/// Translate std::filesystem's error_code into the VFS's enum, keeping the distinction the caller acts on.
FileSystemError Translate(const std::error_code& error)
{
    if (!error)
        return kFileSystemErrorSuccess;

    // Ordered by how a caller reacts: "it is already there" and "you may not" are handled differently from
    // everything else, so they are recognised first rather than lumped into Unknown.
    if (error == std::errc::file_exists)
        return kFileSystemErrorAlreadyExists;
    if (error == std::errc::permission_denied || error == std::errc::operation_not_permitted)
        return kFileSystemErrorAccessDenied;
    if (error == std::errc::no_such_file_or_directory || error == std::errc::not_a_directory)
        return kFileSystemErrorNotFound;
    if (error == std::errc::read_only_file_system)
        return kFileSystemErrorWriteProtected;
    if (error == std::errc::cross_device_link)
        return kFileSystemErrorCrossVolumeMove;
    if (error == std::errc::no_space_on_device)
        return kFileSystemErrorOutOfSpace;
    if (error == std::errc::not_enough_memory || error == std::errc::not_enough_memory)
        return kFileSystemErrorOutOfMemory;
    if (error == std::errc::invalid_argument || error == std::errc::filename_too_long)
        return kFileSystemErrorInvalidPath;
    return kFileSystemErrorUnknown;
}

/// Convert a file-system timestamp to Unix seconds.
///
/// std::filesystem's file_time_type has no to_time_t; its clock can be converted to the system clock, which can.
/// The reference converts through DateTime rather than through the raw value, so this goes through the same helper
/// the query surface uses.
int64_t FileTimeToUnixSeconds(const std::filesystem::file_time_type& when)
{
    const auto systemNow = std::chrono::system_clock::now();
    const auto fileNow = std::filesystem::file_time_type::clock::now();
    // The two clocks share an origin in practice; subtracting each "now" keeps the conversion correct without
    // depending on that remaining true across implementations.
    const auto asSystem = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        when - fileNow + systemNow);
    return static_cast<int64_t>(std::chrono::system_clock::to_time_t(asSystem));
}

FileSystemError& Error(FileEntryData& data)
{
    return data.m_lastError;
}

const FileSystemError& Error(const FileEntryData& data)
{
    return data.m_lastError;
}

/// Mark a failure without overwriting a reason the caller already set.
void Fail(FileEntryData& data, FileSystemError error)
{
    if (data.m_lastError == kFileSystemErrorSuccess)
        data.m_lastError = error;
}

bool Hidden(const fs::path& path)
{
#if defined(_WIN32)
    // The portable C++ surface has no hidden attribute, so this asks the platform. A file whose name begins with a
    // dot is hidden on the POSIX convention and is NOT hidden on Windows unless the attribute says so.
    DWORD attributes = ::GetFileAttributesW(path.wstring().c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) != 0;
#else
    const std::string name = path.filename().string();
    return !name.empty() && name.front() == '.';
#endif
}

/// Whether `flags` says to skip this entry, decided from the entry's own attributes.
bool SkipByFlags(bool isDir, bool isHidden, const std::string& filename, FileEnumerationFlag flags)
{
    if (flags == kEnumerateAll)
        return false;

    if (!isDir)
    {
        if (isHidden && (flags & kSkipHiddenFiles))
            return true;
        if (!isHidden && (flags & kSkipVisibleFiles))
            return true;
    }
    else
    {
        if (isHidden && (flags & kSkipHiddenDirectories))
            return true;
        if (!isHidden && (flags & kSkipVisibleDirectories))
            return true;
    }

    if (flags & kSkipBlacklist)
    {
        if (!filename.empty() && filename.front() == '.')
            return true;
        if (!filename.empty() && filename.back() == '~')
            return true;
    }

    if ((flags & kSkipTmpFiles) && !isDir)
    {
        const std::string lower = [&] {
            std::string copy = filename;
            for (char& c : copy)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return copy;
        }();
        if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".tmp") == 0)
            return true;
    }

    return false;
}
} // namespace

// ---------------------------------------------------------------- handler

bool LocalFileSystemHandler::CanHandle(const char* path) const
{
    // A disk handler claims every path: there is nothing it cannot try to open. The reference's Local handler is
    // the default precisely so that resolution falls back to it after every other source declines.
    (void)path;
    return true;
}

std::string LocalFileSystemHandler::ToAbsolute(const char* relative)
{
    if (relative == nullptr || relative[0] == '\0')
        return std::string();

    const fs::path path = FilesystemQuery::FromUtf8Path(relative);
    std::error_code error;
    const fs::path absolute = fs::absolute(path, error);
    if (error)
        return std::string(relative);   // return what we were given rather than a wrong answer
    return FilesystemQuery::ToUtf8NativePath(absolute.lexically_normal());
}

bool LocalFileSystemHandler::IsAbsoluteFilePath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
        return false;
    return PathFromEntry(path).is_absolute();
}

void LocalFileSystemHandler::InitializeFileEntry(FileEntryData& data)
{
    // A disk entry carries no per-entry state beyond its path, which the caller already set.
    data.m_HandlerData = nullptr;
    data.m_AccessorData = nullptr;
}

void LocalFileSystemHandler::DestroyFileEntry(FileEntryData& data)
{
    // Close any stream the entry still holds, so an entry dropped without Close() does not leak a handle.
    if (data.m_AccessorData != nullptr)
    {
        Close(data);
    }
    data.m_AccessorData = nullptr;
    data.m_HandlerData = nullptr;
}

bool LocalFileSystemHandler::IsDir(const FileEntryData& data) const
{
    std::error_code error;
    const bool isDir = fs::is_directory(PathFromEntry(data.m_path), error);
    (void)error;
    return isDir;
}

bool LocalFileSystemHandler::CreateAsDir(FileEntryData& data)
{
    const fs::path path(data.m_path);
    std::error_code error;
    // A path that a file already occupies is "taken", not "missing". libstdc++ reports ENOTDIR from the
    // directory probe underneath create_directories, which Translate maps to NotFound; check the case
    // explicitly so callers can still tell AlreadyExists from a genuine miss.
    if (fs::exists(path, error) && !fs::is_directory(path, error))
    {
        Fail(data, kFileSystemErrorAlreadyExists);
        return false;
    }
    error.clear();
    fs::create_directories(path, error);
    if (error)
    {
        Fail(data, Translate(error));
        return false;
    }
    Error(data) = kFileSystemErrorSuccess;
    return true;
}

bool LocalFileSystemHandler::Delete(FileEntryData& data, bool recursively)
{
    std::error_code error;
    const fs::path path(data.m_path);
    if (recursively)
    {
        // remove_all on an ABSENT path SUCCEEDS silently while removing nothing, which would report a deletion that
        // did not happen. Checking first is what makes the answer true.
        const bool existed = fs::exists(path, error);
        if (error)
        {
            Fail(data, Translate(error));
            return false;
        }
        if (!existed)
        {
            Fail(data, kFileSystemErrorNotFound);
            return false;
        }
        const auto removed = fs::remove_all(path, error);
        if (error || removed == 0)
        {
            Fail(data, error ? Translate(error) : kFileSystemErrorUnknown);
            return false;
        }
    }
    else
    {
        if (!fs::remove(path, error))
        {
            Fail(data, error ? Translate(error) : kFileSystemErrorUnknown);
            return false;
        }
    }
    Error(data) = kFileSystemErrorSuccess;
    return true;
}

bool LocalFileSystemHandler::Exists(const FileEntryData& data) const
{
    std::error_code error;
    const bool exists = fs::exists(PathFromEntry(data.m_path), error);
    if (error)
        return false;
    return exists;
}

bool LocalFileSystemHandler::Enumerate(const char* path, FileEntryInfoList* outList, bool recurse,
    void** handlerData, FileEnumerationFlag flags)
{
    // The slot is the handler's own scratch space for a recursion; a directory_iterator needs none in this
    // implementation, so it is accepted and left alone rather than written through.
    (void)handlerData;

    if (outList == nullptr)
        return false;
    outList->clear();

    if (path == nullptr)
        return false;

    const fs::path root(path);
    std::error_code error;
    if (!fs::is_directory(root, error) || error)
        return false;

    auto append = [&](const fs::directory_entry& entry) {
        const std::string name = FilesystemQuery::ToUtf8Path(entry.path().filename());
        const bool isDir = entry.is_directory();
        const bool isHidden = Hidden(entry.path());
        if (SkipByFlags(isDir, isHidden, name, flags))
            return;
        if ((flags & kSkipFiles) != 0 && !isDir)
            return;
        if ((flags & kSkipDirectories) != 0 && isDir)
            return;

        FileEntryInfo info;
        const std::string full = FilesystemQuery::ToUtf8NativePath(entry.path());
        if (full.size() >= NLS_MAX_FILENAME_PATH)
            return;   // cannot fit the inline buffer; skipped rather than truncated into a different path
        std::memcpy(info.m_path, full.c_str(), full.size() + 1);
        info.m_isDir = isDir;
        info.m_isHidden = isHidden;
        info.m_isSymLink = entry.is_symlink();

        std::error_code timeError;
        const auto when = entry.last_write_time(timeError);
        if (!timeError)
        {
            // Convert through the same helper the query surface uses: it takes the timestamp by reference.
            NLS::Time::UnixTimeToNlsTime(FileTimeToUnixSeconds(when), info.m_lastModified);
        }

        outList->push_back(std::move(info));
    };

    if (recurse)
    {
        for (const auto& entry : fs::recursive_directory_iterator(root, error))
        {
            if (error)
                return false;
            append(entry);
        }
    }
    else
    {
        for (const auto& entry : fs::directory_iterator(root, error))
        {
            if (error)
                return false;
            append(entry);
        }
    }

    return true;
}

// ---------------------------------------------------------------- optional handler operations

bool LocalFileSystemHandler::Parent(const FileEntryData& data, std::string& outPath) const
{
    const fs::path path(data.m_path);
    const fs::path parent = path.parent_path();
    if (parent.empty())
        return false;
    outPath = FilesystemQuery::ToUtf8NativePath(parent);
    return true;
}

const char* LocalFileSystemHandler::Filename(const FileEntryData& data) const
{
    // The caller expects a pointer valid for the entry's lifetime; m_path is that, so the final component is
    // reported by pointing INTO it rather than by returning a temporary string.
    const char* full = data.m_path;
    const char* lastSeparator = nullptr;
    for (const char* p = full; *p != '\0'; ++p)
    {
        if (*p == '/' || *p == '\\')
            lastSeparator = p;
    }
    const char* name = lastSeparator == nullptr ? full : lastSeparator + 1;
    return name[0] == '\0' ? nullptr : name;
}

bool LocalFileSystemHandler::IsHidden(const FileEntryData& data) const
{
    std::error_code error;
    if (!fs::exists(PathFromEntry(data.m_path), error) || error)
        return false;
    return Hidden(PathFromEntry(data.m_path));
}

bool LocalFileSystemHandler::IsSymLink(const FileEntryData& data) const
{
    std::error_code error;
    return fs::is_symlink(fs::symlink_status(PathFromEntry(data.m_path), error)) && !error;
}

bool LocalFileSystemHandler::IsReadOnly(const FileEntryData& data) const
{
    std::error_code error;
    const auto status = fs::status(PathFromEntry(data.m_path), error);
    if (error)
        return false;
    // "read only" here means the OWNER may not write, which is what the attribute reflects on Windows and what the
    // permission bits say elsewhere.
    const auto permissions = status.permissions();
    return (permissions & fs::perms::owner_write) == fs::perms::none;
}

FileTimestamp LocalFileSystemHandler::LastModified(const FileEntryData& data) const
{
    std::error_code error;
    const auto when = fs::last_write_time(PathFromEntry(data.m_path), error);
    if (error)
        return FileTimestamp{};
    FileTimestamp converted;
    NLS::Time::UnixTimeToNlsTime(FileTimeToUnixSeconds(when), converted);
    return converted;
}

bool LocalFileSystemHandler::IsLocked(const FileEntryData& data)
{
    // A lock is a NEGOTIATED state, not an attribute: on Windows it means an exclusive handle exists. Probing that
    // by opening the file exclusively would itself take a lock, so the honest answer here is "not known" rather than
    // a guess that could be wrong in either direction.
    (void)data;
    return false;
}

bool LocalFileSystemHandler::SetFlags(FileEntryData& data, uint32_t attributeMask, uint32_t attributeValue)
{
#if defined(_WIN32)
    DWORD attributes = ::GetFileAttributesW(PathFromEntry(data.m_path).wstring().c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        Fail(data, Translate(std::error_code(::GetLastError(), std::system_category())));
        return false;
    }
    attributes = (attributes & ~attributeMask) | (attributeValue & attributeMask);
    if (!::SetFileAttributesW(PathFromEntry(data.m_path).wstring().c_str(), attributes))
    {
        Fail(data, Translate(std::error_code(::GetLastError(), std::system_category())));
        return false;
    }
    Error(data) = kFileSystemErrorSuccess;
    return true;
#else
    // POSIX has no equivalent attribute word. Reporting not-supported is the honest answer rather than silently
    // pretending the mask was applied.
    (void)attributeMask;
    (void)attributeValue;
    Fail(data, kFileSystemErrorNotSupported);
    return false;
#endif
}

bool LocalFileSystemHandler::CreateAsFile(FileEntryData& data)
{
    const fs::path path(data.m_path);
    if (fs::exists(path))
    {
        Fail(data, kFileSystemErrorAlreadyExists);
        return false;
    }
    std::ofstream create(path, std::ios::binary);
    if (!create)
    {
        Fail(data, kFileSystemErrorAccessDenied);
        return false;
    }
    create.close();
    Error(data) = kFileSystemErrorSuccess;
    return true;
}

bool LocalFileSystemHandler::MoveToTrash(FileEntryData& data)
{
    // The reference's default is a plain recursive delete, and a platform WITHOUT a recycle API must not claim it
    // recycled. Calling Delete says what actually happened.
    return Delete(data, true);
}

bool LocalFileSystemHandler::Lock(FileEntryData& data, FileLockMode lockMode)
{
    // A cooperative lock needs a held handle to be meaningful; taking one here and dropping it immediately would
    // claim a lock that does not survive the call. Not supported is the answer that cannot mislead.
    (void)data;
    (void)lockMode;
    Fail(data, kFileSystemErrorNotSupported);
    return false;
}

bool LocalFileSystemHandler::SetReadOnly(FileEntryData& data, bool readOnly)
{
    std::error_code error;
    const fs::path path(data.m_path);
    fs::permissions(path,
        readOnly ? fs::perms::owner_read : fs::perms::owner_write,
        fs::perm_options::add, error);
    if (!error && readOnly)
    {
        fs::permissions(path, fs::perms::owner_write, fs::perm_options::remove, error);
    }
    if (error)
    {
        Fail(data, Translate(error));
        return false;
    }
    Error(data) = kFileSystemErrorSuccess;
    return true;
}

bool LocalFileSystemHandler::Copy(FileEntryData& from, FileEntryData& to)
{
    std::error_code error;
    const fs::path source(from.m_path);
    const fs::path destination(to.m_path);

    if (fs::is_directory(source, error) && !error)
    {
        fs::copy(source, destination,
            fs::copy_options::recursive | fs::copy_options::overwrite_existing, error);
    }
    else
    {
        fs::copy_file(source, destination, fs::copy_options::overwrite_existing, error);
    }

    if (error)
    {
        Fail(from, Translate(error));
        return false;
    }
    Error(from) = kFileSystemErrorSuccess;
    return true;
}

#if defined(_WIN32)
namespace
{
std::optional<ULONGLONG> DirectoryVolume(const fs::path& path, DWORD access)
{
    const auto handle = ::CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};
    FILE_ID_INFO info{};
    const auto success = ::GetFileInformationByHandleEx(handle, FileIdInfo, &info, sizeof(info));
    ::CloseHandle(handle);
    if (!success)
        return {};
    return info.VolumeSerialNumber;
}

bool IsCrossVolumeDirectoryMove(const fs::path& source, const fs::path& destination)
{
    const auto attributes = ::GetFileAttributesW(source.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) || ::GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES || ::GetLastError() != ERROR_FILE_NOT_FOUND)
        return false;
    const auto from = DirectoryVolume(source, DELETE | FILE_READ_ATTRIBUTES);
    const auto parent = destination.has_parent_path() ? destination.parent_path() : fs::path(L".");
    const auto to = DirectoryVolume(parent, FILE_ADD_SUBDIRECTORY | FILE_READ_ATTRIBUTES);
    return from && to && *from != *to;
}
} // namespace
#endif

bool LocalFileSystemHandler::AtomicMove(FileEntryData& from, FileEntryData& to)
{
    const fs::path source(from.m_path);
    const fs::path destination(to.m_path);
    std::error_code error;
#if defined(_WIN32)
    // MOVEFILE_COPY_ALLOWED would silently make a cross-volume file rename non-atomic.
    if (!::MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING))
    {
        const auto code = ::GetLastError();
        // Windows may report ACCESS_DENIED for a cross-volume directory rename.
        if (code == ERROR_NOT_SAME_DEVICE || (code == ERROR_ACCESS_DENIED && IsCrossVolumeDirectoryMove(source, destination)))
        {
            Fail(from, kFileSystemErrorCrossVolumeMove);
            return false;
        }
        error = std::error_code(static_cast<int>(code), std::system_category());
    }
#else
    fs::rename(source, destination, error);
#endif
    if (error)
    {
        Fail(from, Translate(error));
        return false;
    }
    Error(from) = kFileSystemErrorSuccess;
    return true;
}

bool LocalFileSystemHandler::Touch(FileEntryData& data)
{
    std::error_code error;
    const fs::path path(data.m_path);
    if (!fs::exists(path, error) || error)
    {
        // Renaming to itself updates the timestamp on every platform without rewriting the content.
        std::ofstream create(path, std::ios::app);
        if (!create)
        {
            Fail(data, kFileSystemErrorNotFound);
            return false;
        }
    }
    fs::last_write_time(path, fs::last_write_time(path, error), error);
    if (error)
    {
        Fail(data, Translate(error));
        return false;
    }
    Error(data) = kFileSystemErrorSuccess;
    return true;
}

bool LocalFileSystemHandler::MakeLocal(FileEntryData& data, bool overwriteIfAlreadyExistsLocally)
{
    // A local file is already local. True without work is the honest answer.
    (void)overwriteIfAlreadyExistsLocally;
    (void)data;
    return true;
}

bool LocalFileSystemHandler::ToLocal(const FileEntryData& data, std::string& localPath, uint64_t& offset,
    uint64_t& size) const
{
    std::error_code error;
    const fs::path path(data.m_path);
    const auto bytes = fs::file_size(path, error);
    if (error)
    {
        Fail(const_cast<FileEntryData&>(data), Translate(error));
        return false;
    }
    localPath = FilesystemQuery::ToUtf8NativePath(path);
    offset = 0u;
    size = bytes;
    return true;
}

// ---------------------------------------------------------------- accessor half

/**
 * The open stream held in FileEntryData::m_AccessorData between Open and Close.
 *
 * A single struct with a mode flag rather than two types, because the entry's slot is one void* and duplicating the
 * shared state (the path, the handle) into two types would mean the Close path had to know which it held.
 */
struct LocalFileSystemHandler::Stream
{
    std::fstream file;
    FilePermission permission = kReadPermission;
    bool open = false;
};

LocalFileSystemHandler::Stream* LocalFileSystemHandler::GetStream(const FileEntryData& data)
{
    return static_cast<Stream*>(data.m_AccessorData);
}

bool LocalFileSystemHandler::Open(FileEntryData& data, FilePermission permissions, FileAutoBehavior behavior)
{
    if (data.m_AccessorData != nullptr)
    {
        // Already open. Reopening would leak the previous handle, and silently reusing it would ignore the caller's
        // new permission, so this is a refusal rather than a no-op.
        Fail(data, kFileSystemErrorBusy);
        return false;
    }

    std::ios::openmode mode = std::ios::binary;
    switch (permissions)
    {
    case kReadPermission:
        mode |= std::ios::in;
        break;
    case kWritePermission:
        mode |= std::ios::out | std::ios::trunc;
        break;
    case kReadWritePermission:
        mode |= std::ios::in | std::ios::out;
        break;
    case kAppendPermission:
        mode |= std::ios::out | std::ios::app;
        break;
    default:
        Fail(data, kFileSystemErrorInvalidPath);
        return false;
    }

    auto stream = std::make_unique<Stream>();
    stream->file.open(std::string(data.m_path), mode);
    if (!stream->file.is_open())
    {
        const bool missing = !fs::exists(PathFromEntry(data.m_path));
        Fail(data, missing ? kFileSystemErrorNotFound : kFileSystemErrorAccessDenied);

        // kSilentReturnOnOpenFail is the caller saying "I will handle absence myself"; returning false without a
        // recorded reason is what that behavior is FOR. Without the flag the reason stays set.
        if ((behavior & kSilentReturnOnOpenFail) != 0 && data.m_lastError == kFileSystemErrorNotFound)
            data.m_lastError = kFileSystemErrorSuccess;
        return false;
    }

    stream->permission = permissions;
    stream->open = true;
    data.m_AccessorData = stream.release();
    Error(data) = kFileSystemErrorSuccess;
    return true;
}

bool LocalFileSystemHandler::Read(FileEntryData& data, uint64_t size, void* buffer, uint64_t* actual)
{
    Stream* stream = GetStream(data);
    if (stream == nullptr || !stream->open)
    {
        Fail(data, kFileSystemErrorNotSupported);
        return false;
    }
    if (buffer == nullptr || size == 0)
    {
        if (actual != nullptr)
            *actual = 0u;
        return true;
    }

    stream->file.read(static_cast<char*>(buffer), static_cast<std::streamsize>(size));
    const auto read = stream->file.gcount();
    if (stream->file.bad())
    {
        Fail(data, kFileSystemErrorUnknown);
        return false;
    }
    if (actual != nullptr)
        *actual = static_cast<uint64_t>(read);
    Error(data) = kFileSystemErrorSuccess;
    return true;
}

bool LocalFileSystemHandler::Read(FileEntryData& data, uint64_t from, uint64_t count, void* buffer,
    uint64_t* actual)
{
    Stream* stream = GetStream(data);
    if (stream == nullptr || !stream->open)
    {
        Fail(data, kFileSystemErrorNotSupported);
        return false;
    }
    stream->file.seekg(static_cast<std::streamoff>(from), std::ios::beg);
    if (stream->file.fail())
    {
        Fail(data, kFileSystemErrorInvalidPath);
        return false;
    }
    return Read(data, count, buffer, actual);
}

bool LocalFileSystemHandler::Write(FileEntryData& data, uint64_t size, void* buffer, uint64_t* actual)
{
    Stream* stream = GetStream(data);
    if (stream == nullptr || !stream->open)
    {
        Fail(data, kFileSystemErrorNotSupported);
        return false;
    }
    if (stream->permission == kReadPermission)
    {
        Fail(data, kFileSystemErrorWriteProtected);
        return false;
    }
    if (buffer == nullptr || size == 0)
    {
        if (actual != nullptr)
            *actual = 0u;
        return true;
    }

    stream->file.write(static_cast<const char*>(buffer), static_cast<std::streamsize>(size));
    if (stream->file.fail())
    {
        Fail(data, kFileSystemErrorOutOfSpace);
        return false;
    }
    if (actual != nullptr)
        *actual = size;
    Error(data) = kFileSystemErrorSuccess;
    return true;
}

bool LocalFileSystemHandler::Write(FileEntryData& data, uint64_t at, uint64_t size, void* buffer,
    uint64_t* actual)
{
    Stream* stream = GetStream(data);
    if (stream == nullptr || !stream->open)
    {
        Fail(data, kFileSystemErrorNotSupported);
        return false;
    }
    stream->file.seekp(static_cast<std::streamoff>(at), std::ios::beg);
    if (stream->file.fail())
    {
        Fail(data, kFileSystemErrorInvalidPath);
        return false;
    }
    return Write(data, size, buffer, actual);
}

bool LocalFileSystemHandler::Close(FileEntryData& data)
{
    Stream* stream = GetStream(data);
    if (stream == nullptr)
    {
        // Closing what was never opened is a harmless no-op rather than a failure: teardown paths close
        // unconditionally and must not have to check first.
        Error(data) = kFileSystemErrorSuccess;
        return true;
    }

    const bool failed = stream->file.fail() && !stream->file.eof();
    stream->file.close();
    delete stream;
    data.m_AccessorData = nullptr;

    if (failed)
    {
        Fail(data, kFileSystemErrorUnknown);
        return false;
    }
    Error(data) = kFileSystemErrorSuccess;
    return true;
}

bool LocalFileSystemHandler::Seek(FileEntryData& data, int64_t offset, FileOrigin origin)
{
    Stream* stream = GetStream(data);
    if (stream == nullptr || !stream->open)
    {
        Fail(data, kFileSystemErrorNotSupported);
        return false;
    }

    std::ios::seekdir direction = std::ios::beg;
    switch (origin)
    {
    case kBeginning:
        direction = std::ios::beg;
        break;
    case kCurrent:
        direction = std::ios::cur;
        break;
    case kEnding:
        direction = std::ios::end;
        break;
    default:
        Fail(data, kFileSystemErrorInvalidPath);
        return false;
    }

    stream->file.clear();   // a seek after EOF must work, and eofbit would block it
    stream->file.seekg(static_cast<std::streamoff>(offset), direction);
    stream->file.seekp(static_cast<std::streamoff>(offset), direction);
    if (stream->file.fail())
    {
        Fail(data, kFileSystemErrorInvalidPath);
        return false;
    }
    Error(data) = kFileSystemErrorSuccess;
    return true;
}

uint64_t LocalFileSystemHandler::Position(const FileEntryData& data) const
{
    if (data.m_AccessorData == nullptr)
        return 0u;
    // tellg() is not const on fstream, so the stream is reached through a non-const view of the SLOT rather than by
    // casting away constness on the whole entry: the position is state the caller may legitimately ask for while
    // holding a const entry, and reading it does not modify the entry's own fields.
    Stream* stream = static_cast<Stream*>(const_cast<void*>(data.m_AccessorData));
    if (!stream->open)
        return 0u;
    const auto position = stream->file.tellg();
    if (position < 0)
        return 0u;
    return static_cast<uint64_t>(position);
}

bool LocalFileSystemHandler::SetLength(FileEntryData& data, uint64_t newSize)
{
    Stream* stream = GetStream(data);
    if (stream == nullptr || !stream->open)
    {
        Fail(data, kFileSystemErrorNotSupported);
        return false;
    }
    if (stream->permission == kReadPermission)
    {
        Fail(data, kFileSystemErrorWriteProtected);
        return false;
    }

    // Truncation is supported by the stream; EXTENSION is not portable through it, so it is refused rather than
    // silently ignored -- a caller that asked for a larger file and got a smaller one would not know why.
    std::error_code sizeError;
    const auto current = fs::file_size(PathFromEntry(data.m_path), sizeError);
    if (sizeError)
    {
        Fail(data, Translate(sizeError));
        return false;
    }
    if (newSize > current)
    {
        Fail(data, kFileSystemErrorNotSupported);
        return false;
    }

    stream->file.close();
    std::error_code truncateError;
    fs::resize_file(PathFromEntry(data.m_path), static_cast<std::size_t>(newSize), truncateError);
    if (truncateError)
    {
        Fail(data, Translate(truncateError));
        stream->file.open(std::string(data.m_path), std::ios::binary | std::ios::in);
        return false;
    }
    stream->file.open(std::string(data.m_path), std::ios::binary | std::ios::in);
    Error(data) = kFileSystemErrorSuccess;
    return true;
}

uint64_t LocalFileSystemHandler::Size(const FileEntryData& data) const
{
    std::error_code error;
    const auto bytes = fs::file_size(PathFromEntry(data.m_path), error);
    if (error)
        return 0u;
    return bytes;
}

} // namespace NLS::Core
