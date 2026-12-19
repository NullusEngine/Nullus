#include "Filesystem/FileSystemQuery.h"

#include <cmath>
#include <system_error>

namespace NLS::Core
{
namespace FilesystemQuery
{
namespace
{
// A missing path is reported as NotFound rather than as the generic failure a bool would collapse it into.
// This is the distinction the typed result exists for: "the path is a directory" and "the path is absent"
// are different answers, and a caller acting on either needs to know which it got.
template <typename T>
QueryResult<T> Failure(const FileSystemError error, std::string* diagnostics, const char* message)
{
    QueryResult<T> result;
    result.error = error;
    if (diagnostics != nullptr)
        *diagnostics = message;
    return result;
}
} // namespace

FileSystemError FromErrorCode(const std::error_code& code, std::string* diagnostics)
{
    if (!code)
        return kFileSystemErrorSuccess;

    if (diagnostics != nullptr)
        *diagnostics = code.message();

    // Map the standard errc values onto the vocabulary this codebase uses. Only the distinctions that
    // change a caller's response are separated; everything else is Unknown, because claiming a specific
    // cause for an error we cannot attribute would be inventing information.
    const std::errc condition = static_cast<std::errc>(code.value());
    switch (condition)
    {
    case std::errc::no_such_file_or_directory:
        return kFileSystemErrorNotFound;
    case std::errc::permission_denied:
        return kFileSystemErrorAccessDenied;
    case std::errc::file_exists:
        return kFileSystemErrorAlreadyExists;
    case std::errc::read_only_file_system:
        return kFileSystemErrorWriteProtected;
    case std::errc::no_space_on_device:
        return kFileSystemErrorOutOfSpace;
    case std::errc::not_enough_memory:
        return kFileSystemErrorOutOfMemory;
    case std::errc::operation_not_supported:
    case std::errc::function_not_supported:
        return kFileSystemErrorNotSupported;
    case std::errc::resource_unavailable_try_again:
        return kFileSystemErrorBusy;
    case std::errc::too_many_files_open:
    case std::errc::too_many_files_open_in_system:
        return kFileSystemErrorBusy;
    default:
        return kFileSystemErrorUnknown;
    }
}

const char* DescribeError(const FileSystemError error)
{
    switch (error)
    {
    case kFileSystemErrorSuccess: return "success";
    case kFileSystemErrorInvalidPath: return "invalid path";
    case kFileSystemErrorNotFound: return "not found";
    case kFileSystemErrorMediaNotFound: return "medium not found";
    case kFileSystemErrorMediaInvalid: return "medium invalid";
    case kFileSystemErrorMediaCorrupted: return "medium corrupted";
    case kFileSystemErrorMediaAccessError: return "medium access error";
    case kFileSystemErrorAlreadyExists: return "already exists";
    case kFileSystemErrorWriteProtected: return "write protected";
    case kFileSystemErrorAccessDenied: return "access denied";
    case kFileSystemErrorCrossVolumeMove: return "cross-volume move";
    case kFileSystemErrorOutOfSpace: return "out of space";
    case kFileSystemErrorOutOfMemory: return "out of memory";
    case kFileSystemErrorBusy: return "busy";
    case kFileSystemErrorUnknown: return "unknown error";
    case kFileSystemErrorNotSupported: return "not supported";
    }
    return "unrecognised error";
}

namespace
{
// Shared by the three status queries: distinguish "absent" from "the query's answer is no".
StatusResult Classify(const std::filesystem::path& path, const bool matched, const bool exists,
    std::string* diagnostics)
{
    StatusResult result;
    result.value = matched;
    if (matched)
    {
        result.error = kFileSystemErrorSuccess;
        return result;
    }

    // Not matched: either the path is something else, or there is nothing there. A caller asking
    // is_directory() on a file wants a clean "no"; one asking on a missing path wants to know it is
    // missing.
    if (exists)
        return result;

    result.error = kFileSystemErrorNotFound;
    if (diagnostics != nullptr)
        *diagnostics = "path does not exist";
    return result;
}
} // namespace

StatusResult IsRegularFile(const std::filesystem::path& path, std::string* diagnostics)
{
    std::error_code code;
    const bool isFile = std::filesystem::is_regular_file(path, code);
    if (code)
        return Failure<bool>(FromErrorCode(code, diagnostics), diagnostics, code.message().c_str());

    const bool exists = std::filesystem::exists(path, code);
    if (code)
        return Failure<bool>(FromErrorCode(code, diagnostics), diagnostics, code.message().c_str());
    return Classify(path, isFile, exists, diagnostics);
}

StatusResult IsDirectory(const std::filesystem::path& path, std::string* diagnostics)
{
    std::error_code code;
    const bool isDir = std::filesystem::is_directory(path, code);
    if (code)
        return Failure<bool>(FromErrorCode(code, diagnostics), diagnostics, code.message().c_str());

    const bool exists = std::filesystem::exists(path, code);
    if (code)
        return Failure<bool>(FromErrorCode(code, diagnostics), diagnostics, code.message().c_str());
    return Classify(path, isDir, exists, diagnostics);
}

StatusResult Exists(const std::filesystem::path& path, std::string* diagnostics)
{
    std::error_code code;
    const bool exists = std::filesystem::exists(path, code);
    if (code)
        return Failure<bool>(FromErrorCode(code, diagnostics), diagnostics, code.message().c_str());

    StatusResult result;
    result.value = exists;
    if (!exists)
        result.error = kFileSystemErrorNotFound;
    return result;
}

QueryResult<uint64_t> FileSize(const std::filesystem::path& path, std::string* diagnostics)
{
    std::error_code code;
    const uint64_t size = static_cast<uint64_t>(std::filesystem::file_size(path, code));
    if (code)
        return Failure<uint64_t>(FromErrorCode(code, diagnostics), diagnostics, code.message().c_str());

    // A zero-byte file reaching here is a SUCCESS with value 0, and the caller must not treat that as
    // absent -- which is exactly what a bare 0 from a bool-returning API would invite.
    QueryResult<uint64_t> result;
    result.value = size;
    return result;
}

QueryResult<FileTimestamp> LastWriteTime(const std::filesystem::path& path, std::string* diagnostics)
{
    std::error_code code;
    const std::filesystem::file_time_type fileTime = std::filesystem::last_write_time(path, code);
    if (code)
        return Failure<FileTimestamp>(FromErrorCode(code, diagnostics), diagnostics,
            code.message().c_str());

    QueryResult<FileTimestamp> result;
    if (fileTime == std::filesystem::file_time_type{})
    {
        // A default file time is the clock's origin, which is not a real modification time. Report it as
        // unsupported rather than handing back a timestamp of 1970 that a caller would compare against.
        result.error = kFileSystemErrorNotSupported;
        if (diagnostics != nullptr)
            *diagnostics = "filesystem reports no modification time";
        return result;
    }

    // file_time_type's epoch is implementation-defined; convert through the system clock so the value is
    // comparable with the rest of the codebase.
    result.value = NLS::Time::DateTime::FromSecondsSinceUnixEpoch(
        static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
            fileTime.time_since_epoch()).count()));
    return result;
}

std::string ToUtf8Path(const std::filesystem::path& path)
{
    const auto utf8 = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

std::string ToUtf8NativePath(const std::filesystem::path& path)
{
    const auto utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

std::filesystem::path FromUtf8Path(const std::string& utf8)
{
    const auto* bytes = reinterpret_cast<const char8_t*>(utf8.data());
    return std::filesystem::path(std::u8string(bytes, utf8.size()));
}
} // namespace FilesystemQuery
} // namespace NLS::Core
