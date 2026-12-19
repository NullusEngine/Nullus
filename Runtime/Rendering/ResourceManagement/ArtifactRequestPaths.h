#pragma once

#include "Assets/ArtifactManifest.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace NLS::Render
{
/**
 * @brief Restricts a synchronous completion pass to the caller's paths.
 * @note The source set must outlive the pass. Only aliases need a resolved index.
 */
template<typename Manager, auto Normalize>
class ArtifactRequestPaths
{
public:
    /**
     * @brief Borrows the paths for one pump call.
     * @param paths Requested artifact paths.
     */
    explicit ArtifactRequestPaths(const std::unordered_set<std::string>& paths)
        : m_paths(paths)
    {
    }

    /**
     * @brief Recognizes content storage keys and their project-local absolute aliases.
     * @param path Original request key.
     * @return Whether the worker can validate the artifact without a synchronous header probe.
     */
    static bool IsPreviewArtifact(const std::string& path)
    {
        if (NLS::Core::IsContentStorageArtifactPath(path))
            return true;
        if (!std::filesystem::path(path).is_absolute())
            return false;
        const auto portable = NLS::Core::TryMakePortableContentArtifactPath(path);
        if (portable.empty())
            return false;
        const auto resolved = Normalize(Manager::ResolveResourcePath(portable));
        return !resolved.empty() && resolved == Normalize(Manager::ResolveResourcePath(path));
    }

    /**
     * @brief Matches exact keys first, then absolute and relative aliases.
     * @param path Original request key.
     * @param resolved Physical path captured at admission.
     * @return Whether this completion belongs to the caller.
     */
    bool Contains(const std::string& path, const std::string& resolved) const
    {
        if (m_paths.contains(path))
            return true;
        if (!m_aliases)
        {
            auto& aliases = m_aliases.emplace();
            aliases.reserve(m_paths.size());
            for (const auto& source : m_paths)
            {
                auto normalized = Normalize(Manager::ResolveResourcePath(source));
                if (!normalized.empty())
                    aliases.emplace(std::move(normalized));
            }
        }
        return m_aliases->contains(Normalize(resolved));
    }

private:
    const std::unordered_set<std::string>& m_paths;
    mutable std::optional<std::unordered_set<std::string>> m_aliases;
};

/**
 * @brief Excludes distinct filenames before normalizing both filesystem paths.
 * @param left First resolved path.
 * @param right Second resolved path.
 * @return True when distinct final components make aliasing impossible.
 */
inline bool HaveDistinctArtifactFilenames(std::string_view left, std::string_view right)
{
    const auto filename = [](std::string_view path)
    {
        return path.substr(path.find_last_of("/\\:") + 1u);
    };
    const auto a = filename(left);
    const auto b = filename(right);
    const auto ordinary = [](std::string_view name)
    {
        return !name.empty() && name != "." && name != "..";
    };
    return a != b && ordinary(a) && ordinary(b);
}
} // namespace NLS::Render
