#pragma once
#include "CoreDef.h"
#include "Filesystem/VirtualFileSystemTypes.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace NLS::Core
{
/**
 * The outcome of a filesystem query: an answer plus, when it failed, a typed reason.
 *
 * Carries the enum only. The message is an opt-in out-parameter on the query functions rather than a
 * member, because the hot path is `exists()` inside inner loops and a std::string member would allocate
 * on every call for text most callers never print.
 *
 * `value` is meaningful only when Ok() is true. A zero-byte file is a SUCCESS with value 0; a missing
 * file is NotFound. A bool return merges those two, which is the bug this type exists to prevent.
 */
template <typename T>
struct QueryResult
{
    T value{};
    FileSystemError error = kFileSystemErrorSuccess;

    [[nodiscard]] bool Ok() const { return error == kFileSystemErrorSuccess; }
    explicit operator bool() const { return Ok(); }

    /// The answer, or `fallback` when the query failed. For callers that only branch on the value.
    [[nodiscard]] T ValueOr(T fallback) const { return Ok() ? value : fallback; }
};

/// A query with no value: present/absent, directory/not, and why.
using StatusResult = QueryResult<bool>;

/**
 * Read-only filesystem queries with a typed reason.
 *
 * Free functions over std::filesystem for now, so the 727 existing read-only call sites have a migration
 * target whose semantics are already final while the handler-backed implementation arrives later. Migrating
 * a site twice would be worse than migrating it once against a stable signature.
 *
 * Every function takes an optional `diagnostics` out-parameter. Passing it costs one string assignment on
 * failure only; omitting it costs nothing.
 */
namespace FilesystemQuery
{
/**
 * Whether `path` is a regular file.
 *
 * A missing path reports NotFound rather than a bare false, so a caller can tell "this is a directory" from
 * "there is nothing here" -- a distinction a bool cannot express and which callers of a bare exists()
 * routinely need.
 */
[[nodiscard]] NLS_CORE_API StatusResult IsRegularFile(const std::filesystem::path& path,
    std::string* diagnostics = nullptr);

/// Whether `path` is a directory. Same NotFound distinction as IsRegularFile.
[[nodiscard]] NLS_CORE_API StatusResult IsDirectory(const std::filesystem::path& path,
    std::string* diagnostics = nullptr);

/// Whether `path` exists at all, without distinguishing file from directory.
[[nodiscard]] NLS_CORE_API StatusResult Exists(const std::filesystem::path& path,
    std::string* diagnostics = nullptr);

/**
 * The size of `path` in bytes.
 *
 * A zero-byte file succeeds with value 0; a missing path is NotFound. Distinguishing them is the point.
 */
[[nodiscard]] NLS_CORE_API QueryResult<uint64_t> FileSize(const std::filesystem::path& path,
    std::string* diagnostics = nullptr);

/// The last modification time. `value` is meaningful only when Ok().
[[nodiscard]] NLS_CORE_API QueryResult<FileTimestamp> LastWriteTime(const std::filesystem::path& path,
    std::string* diagnostics = nullptr);

/**
 * Map a std::filesystem error_code into the typed enumeration.
 *
 * A caller that already has an error_code from a std::filesystem call can obtain the same vocabulary
 * without re-querying. Public because the migration of existing sites needs to convert their current
 * failure paths, not just their success paths.
 */
[[nodiscard]] NLS_CORE_API FileSystemError FromErrorCode(const std::error_code& code,
    std::string* diagnostics = nullptr);

/// A human-readable name for logging and assertion messages.
[[nodiscard]] NLS_CORE_API const char* DescribeError(FileSystemError error);

/**
* The path as UTF-8 text, which is the encoding every path-taking string parameter expects.
*
* `path::string()` and `path::generic_string()` narrow through the ANSI code page on Windows, so a name
* the page cannot represent -- a decomposed accent, for one -- throws instead of returning text. Use
* this for both diagnostics and for the strings handed to FileSystem and ContentSourceTable.
*/
[[nodiscard]] NLS_CORE_API std::string ToUtf8Path(const std::filesystem::path& path);

/**
 * @brief The path as UTF-8 text, keeping the platform's native separators.
 *
 * `ToUtf8Path` normalizes separators to '/', which is what mount tables and manifests compare.
 * Paths handed back to callers that compare them with `path::string()` need the native form instead,
 * so both conversions stay code-page independent while matching the shape the caller expects.
 *
 * @param path Path to convert.
 * @return The same path as UTF-8 text with native separators.
 */
[[nodiscard]] NLS_CORE_API std::string ToUtf8NativePath(const std::filesystem::path& path);

/**
 * @brief Build a path from UTF-8 text without going through the ANSI code page.
 *
 * `std::filesystem::u8path` and `path::u8path` narrow through the active code page on some MSVC
 * releases, so a decomposed accent throws on a runner whose page cannot represent it. Constructing
 * from a `u8string` is the code-page-independent route.
 *
 * @param utf8 Path text encoded as UTF-8.
 * @return The same path, with its native encoding applied by the platform.
 */
[[nodiscard]] NLS_CORE_API std::filesystem::path FromUtf8Path(const std::string& utf8);
} // namespace FilesystemQuery
} // namespace NLS::Core
