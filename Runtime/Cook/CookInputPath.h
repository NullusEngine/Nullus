#pragma once

#include <filesystem>

namespace NLS::Cook
{
/**
 * @brief Preserves source identity for inputs on a different volume from their base.
 * @param root Base directory used for the dependency.
 * @param path Source, metadata or include file.
 * @param engineRoot Optional engine mount for portable dependency identities.
 * @return An engine virtual path, a project-relative path or the full path across volumes.
 */
[[nodiscard]] inline std::filesystem::path NormalizeCookInputPath(
    const std::filesystem::path& root,
    const std::filesystem::path& path,
    const std::filesystem::path& engineRoot = {})
{
    if (!engineRoot.empty())
    {
        const auto engineRelative = path.lexically_normal().lexically_relative(engineRoot.lexically_normal());
        if (!engineRelative.empty() && *engineRelative.begin() != ".." && engineRelative != ".")
            return std::filesystem::path("Assets/Engine") / engineRelative;
    }

    std::error_code error;
    const auto relative = std::filesystem::relative(path, root, error);
    // Different Windows drive letters can yield an empty relative path without an error.
    return error || relative.empty() ? path.lexically_normal() : relative;
}
} // namespace NLS::Cook
