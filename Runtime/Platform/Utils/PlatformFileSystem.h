#pragma once

#include "PlatformDef.h"

#include <filesystem>
#include <optional>
#include <string_view>

namespace NLS::Platform
{
/** Compare paths using the host filesystem's path semantics. */
[[nodiscard]] NLS_PLATFORM_API bool ArePathsEquivalent(
    const std::filesystem::path& left, const std::filesystem::path& right);

/** Compare individual normalized path components using the host filesystem's name semantics. */
[[nodiscard]] NLS_PLATFORM_API bool ArePathComponentsEquivalent(
    const std::filesystem::path& left, const std::filesystem::path& right);

/** Whether a directory can accept new entries for the current user. */
[[nodiscard]] NLS_PLATFORM_API bool IsDirectoryWritable(const std::filesystem::path& path);

/** Whether a path component is reserved by the host filesystem. */
[[nodiscard]] NLS_PLATFORM_API bool IsReservedFileName(std::string_view name);

/** Whether a file path uses the host's executable suffix convention. */
[[nodiscard]] NLS_PLATFORM_API bool HasNativeExecutableExtension(const std::filesystem::path& path);

/** File-dialog pattern for files executable by the current host. */
[[nodiscard]] NLS_PLATFORM_API std::string_view GetNativeExecutableFilePattern();

/** Finds the host's preferred installed CJK UI font, when one is available. */
[[nodiscard]] NLS_PLATFORM_API std::optional<std::filesystem::path> FindSystemCjkFont();
}
