#pragma once

#include <filesystem>

namespace NLS::Cook
{
/**
 * @brief Preserves source identity for inputs on a different volume from their base.
 * @param root Base directory used for the dependency.
 * @param path Source, metadata or include file.
 * @return A relative path when possible, otherwise the full normalized input path.
 */
[[nodiscard]] inline std::filesystem::path NormalizeCookInputPath(
    const std::filesystem::path& root, const std::filesystem::path& path)
{
    std::error_code error;
    const auto relative = std::filesystem::relative(path, root, error);
    // Different Windows drive letters can yield an empty relative path without an error.
    return error || relative.empty() ? path.lexically_normal() : relative;
}
} // namespace NLS::Cook
