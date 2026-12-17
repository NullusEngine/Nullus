#include "BuildFileUtils.h"
#include "Core/Filesystem/FileSystem.h"

#include "Filesystem/FileSystemQuery.h"

#include <algorithm>
#include <fstream>
#include <functional>
#include <sstream>
#include <system_error>

namespace NLS::Build
{
std::vector<std::filesystem::path> EnumerateFiles(const std::filesystem::path& root, const bool recursive)
{
    std::vector<std::filesystem::path> files;
    // Control flow only: an absent or unreadable root yields no files, exactly as before. The
    // reason is not reported because no caller of EnumerateFiles has a way to act on it.
    std::error_code error;
    if (!NLS::Core::FilesystemQuery::IsDirectory(root).value)
        return files;
    if (recursive)
    {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root, error))
        {
            if (error)
                break;
            if (entry.is_regular_file())
                files.push_back(entry.path());
        }
    }
    else
    {
        for (const auto& entry : std::filesystem::directory_iterator(root, error))
        {
            if (error)
                break;
            if (entry.is_regular_file())
                files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::vector<DirectoryFileInfo> EnumerateFilesWithSize(const std::filesystem::path& root, const bool recursive)
{
    std::vector<DirectoryFileInfo> files;
    for (const auto& path : EnumerateFiles(root, recursive))
    {
        // Ok() decides, not the value: a zero-byte file is a successful query with size 0, and
        // `if (size == 0) continue;` would silently drop every empty file from the result.
        const NLS::Core::QueryResult<uint64_t> sizeResult =
            NLS::Core::FilesystemQuery::FileSize(path);
        if (!sizeResult.Ok())
            continue;
        const auto size = sizeResult.value;
        files.push_back({path, size});
    }
    return files;
}

bool EnsureDirectory(const std::filesystem::path& directory, std::string* error)
{
    std::error_code directoryError;
std::string directoryDiagnostics;
    if (!NLS::Core::GetFileSystem().CreatePath(directory.string(), &directoryDiagnostics))

    {
        if (error != nullptr)
            *error = "cannot create directory '" + directory.string() + "'";
        return false;
    }
    return true;
}

void RemoveDirectoryIfExists(const std::filesystem::path& directory)
{
    // "If exists" is the whole contract: failure to remove is not something this helper can act on.
    (void)NLS::Core::GetFileSystem().Delete(directory.string(), /*recurse=*/true);
}

bool CopyFileEnsuringDirectory(
    const std::filesystem::path& source,
    const std::filesystem::path& destination,
    std::string* error)
{
    if (!EnsureDirectory(destination.parent_path(), error))
        return false;
    // The failure message never included the OS text, so nothing user-visible changes here; the diagnostics
    // pointer is left null rather than inventing wording.
    if (!NLS::Core::GetFileSystem().Copy(source.string(), destination.string(),
            NLS::Core::CopyOverwritePolicy::kOverwrite, nullptr))
    {
        if (error != nullptr)
            *error = "cannot copy '" + source.string() + "' to '" + destination.string() + "'";
        return false;
    }
    return true;
}

bool CopyFileIfChanged(
    const std::filesystem::path& source,
    const std::filesystem::path& destination,
    bool* copied,
    std::string* error)
{
    if (copied != nullptr)
        *copied = false;
    // A typed query so the message can tell absent from unreadable. The previous text said "missing"
    // for every failure, which sends the reader looking for a source file that is where they left it.
    std::string sourceDiagnostics;
    const NLS::Core::QueryResult<uint64_t> sourceSizeResult =
        NLS::Core::FilesystemQuery::FileSize(source, &sourceDiagnostics);
    if (!sourceSizeResult.Ok())
    {
        if (error != nullptr)
            *error = sourceSizeResult.error == NLS::Core::kFileSystemErrorNotFound
                ? "source file missing '" + source.string() + "'"
                : "source file unreadable '" + source.string() + "' (" +
                    NLS::Core::FilesystemQuery::DescribeError(sourceSizeResult.error) + ")";
        return false;
    }
    const auto sourceSize = sourceSizeResult.value;
    // An unqueryable destination falls through to a full copy. That is the correct response and must
    // NOT become an error, so the failure is deliberately not propagated here.
    const NLS::Core::QueryResult<uint64_t> destinationSize =
        NLS::Core::FilesystemQuery::FileSize(destination);
    if (destinationSize.Ok() && destinationSize.value == sourceSize)
    {
        // Only a destination whose size already matches is worth a timestamp comparison, since a
        // differing size means a copy is inevitable.
        const NLS::Core::QueryResult<NLS::Time::DateTime> sourceTime =
            NLS::Core::FilesystemQuery::LastWriteTime(source);
        const NLS::Core::QueryResult<NLS::Time::DateTime> destinationTime =
            NLS::Core::FilesystemQuery::LastWriteTime(destination);
        if (sourceTime.Ok() && destinationTime.Ok() && sourceTime.value == destinationTime.value)
            return true;
    }
    if (!CopyFileEnsuringDirectory(source, destination, error))
        return false;
    if (copied != nullptr)
        *copied = true;
    return true;
}

bool CopyTreeFiltered(
    const std::filesystem::path& source,
    const std::filesystem::path& destination,
    const std::function<bool(const std::string&)>& predicate,
    size_t* copiedCount,
    std::string* error)
{
    if (copiedCount != nullptr)
        *copiedCount = 0u;
    for (const auto& file : EnumerateFiles(source, true))
    {
        std::error_code relativeError;
        const auto relative = std::filesystem::relative(file, source, relativeError);
        if (relativeError)
            continue;
        const auto relativeText = relative.generic_string();
        if (predicate && !predicate(relativeText))
            continue;
        if (!CopyFileEnsuringDirectory(file, destination / relative, error))
            return false;
        if (copiedCount != nullptr)
            ++(*copiedCount);
    }
    return true;
}

std::string NormalizePortablePath(const std::filesystem::path& path)
{
    return path.lexically_normal().generic_string();
}

std::string ToForwardSlashes(std::string value)
{
    std::replace(value.begin(), value.end(), '\\', '/');
    while (value.size() > 1u && value.back() == '/')
        value.pop_back();
    return value;
}

std::string ReadTextFileOrEmpty(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return {};
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}
} // namespace NLS::Build
