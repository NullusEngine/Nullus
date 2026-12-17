#include "LauncherSettings.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include "Core/Filesystem/FileSystem.h"
#include "Core/LauncherDesignTokens.h"
#include <Platform/Process/ExecutableMetadata.h>
#include <Platform/Utils/PlatformFileSystem.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string_view>

namespace NLS
{
namespace
{
constexpr const char* kDefaultEngineExecutableKey = "default_engine_executable";
constexpr const char* kInstallKeyPrefix = "install.";
constexpr const char* kFavoriteProjectKeyPrefix = "project_favorite.";
constexpr const char* kRecentProjectKeyPrefix = "project_recent.";

bool HasPrefix(const std::string& value, const char* prefix)
{
    return value.rfind(prefix, 0u) == 0u;
}

std::string Trim(std::string value)
{
    const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
    value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
    return value;
}

bool PathsEqual(const std::filesystem::path& left, const std::filesystem::path& right)
{
    return Platform::ArePathsEquivalent(left, right);
}
}

LauncherSettings::LauncherSettings(std::filesystem::path filePath)
    : m_filePath(std::move(filePath))
{
}

bool LauncherSettings::Load()
{
    m_engineInstallations.clear();
    m_defaultEngineExecutablePath.clear();
    m_hubPreferences = {};

    std::ifstream input(m_filePath, std::ios::binary);
    if (!input.is_open())
        return false;

    std::string line;
    while (std::getline(input, line))
    {
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[')
            continue;

        const auto separator = line.find('=');
        if (separator == std::string::npos)
            continue;

        const auto key = Trim(line.substr(0, separator));
        auto value = line.substr(separator + 1);
        if (!value.empty() && value.back() == '\r')
            value.pop_back();

        if (key == kDefaultEngineExecutableKey)
        {
            m_defaultEngineExecutablePath = value;
            continue;
        }

        if (HasPrefix(key, kFavoriteProjectKeyPrefix) && !value.empty())
        {
            const std::filesystem::path projectPath(value);
            if (!std::any_of(m_hubPreferences.favoriteProjects.begin(), m_hubPreferences.favoriteProjects.end(),
                [&](const std::string& existing) { return PathsEqual(existing, projectPath); }))
                m_hubPreferences.favoriteProjects.push_back(projectPath.string());
            continue;
        }

        if (HasPrefix(key, kRecentProjectKeyPrefix) && !value.empty())
        {
            const std::filesystem::path projectPath(value);
            if (!std::any_of(m_hubPreferences.recentProjects.begin(), m_hubPreferences.recentProjects.end(),
                [&](const std::string& existing) { return PathsEqual(existing, projectPath); }))
                m_hubPreferences.recentProjects.push_back(projectPath.string());
            continue;
        }

        if (key == "project_sort")
        {
            if (value == "name" || value == "modified" || value == "editor")
                m_hubPreferences.projectSort = value;
            continue;
        }
        if (key == "project_sort_ascending")
        {
            m_hubPreferences.projectSortAscending = value == "true" || value == "1";
            continue;
        }
        if (key == "window_width" || key == "window_height")
        {
            try
            {
                const int parsed = std::stoi(value);
                if (key == "window_width" && parsed >= static_cast<int>(LauncherDesign::kMinimumWindowWidth) && parsed <= 16384)
                    m_hubPreferences.windowWidth = parsed;
                if (key == "window_height" && parsed >= static_cast<int>(LauncherDesign::kMinimumWindowHeight) && parsed <= 16384)
                    m_hubPreferences.windowHeight = parsed;
            }
            catch (const std::exception&)
            {
                // Invalid or old preference values leave the safe defaults in place.
            }
            continue;
        }
        if (key == "window_geometry_units")
        {
            m_hubPreferences.windowGeometryInPoints = value == "points";
            continue;
        }
        if (key == "window_maximized")
        {
            m_hubPreferences.windowMaximized = value == "true" || value == "1";
            continue;
        }

        if (key.rfind(kInstallKeyPrefix, 0) == 0 && !value.empty())
        {
            const std::filesystem::path executablePath(value);
            const bool exists = std::any_of(m_engineInstallations.begin(), m_engineInstallations.end(), [&](const LauncherInstallEntry& entry) {
                return PathsEqual(entry.executablePath, executablePath);
            });
            if (!exists)
                m_engineInstallations.push_back({ executablePath.string() });
        }
    }

    EnsureDefaultSelection();
    return true;
}

bool LauncherSettings::Save() const
{
    if (m_filePath.has_parent_path())
        NLS::Core::GetFileSystem().CreatePath(m_filePath.parent_path().generic_string());

    std::ofstream output(m_filePath, std::ios::binary | std::ios::trunc);
    if (!output.is_open())
        return false;

    output << kDefaultEngineExecutableKey << "=" << m_defaultEngineExecutablePath << "\n";
    for (size_t index = 0; index < m_engineInstallations.size(); ++index)
        output << kInstallKeyPrefix << index << "=" << m_engineInstallations[index].executablePath << "\n";
    for (size_t index = 0; index < m_hubPreferences.favoriteProjects.size(); ++index)
        output << kFavoriteProjectKeyPrefix << index << "=" << m_hubPreferences.favoriteProjects[index] << "\n";
    for (size_t index = 0; index < m_hubPreferences.recentProjects.size(); ++index)
        output << kRecentProjectKeyPrefix << index << "=" << m_hubPreferences.recentProjects[index] << "\n";
    output << "project_sort=" << m_hubPreferences.projectSort << "\n"
        << "project_sort_ascending=" << (m_hubPreferences.projectSortAscending ? "true" : "false") << "\n"
        << "window_width=" << m_hubPreferences.windowWidth << "\n"
        << "window_height=" << m_hubPreferences.windowHeight << "\n"
        << "window_geometry_units=" << (m_hubPreferences.windowGeometryInPoints ? "points" : "pixels") << "\n"
        << "window_maximized=" << (m_hubPreferences.windowMaximized ? "true" : "false") << "\n";
    return true;
}

bool LauncherSettings::AddEngineExecutablePath(const std::filesystem::path& executablePath)
{
    if (!IsValidEngineExecutablePath(executablePath))
        return false;

    const bool exists = std::any_of(m_engineInstallations.begin(), m_engineInstallations.end(), [&](const LauncherInstallEntry& entry) {
        return PathsEqual(entry.executablePath, executablePath);
    });
    if (!exists)
        m_engineInstallations.push_back({ executablePath.string() });

    if (m_defaultEngineExecutablePath.empty())
        m_defaultEngineExecutablePath = executablePath.string();

    EnsureDefaultSelection();
    return true;
}

bool LauncherSettings::RemoveEngineExecutablePath(const std::filesystem::path& executablePath)
{
    const auto previousSize = m_engineInstallations.size();
    m_engineInstallations.erase(
        std::remove_if(m_engineInstallations.begin(), m_engineInstallations.end(), [&](const LauncherInstallEntry& entry) {
            return PathsEqual(entry.executablePath, executablePath);
        }),
        m_engineInstallations.end());

    if (m_engineInstallations.size() == previousSize)
        return false;

    if (PathsEqual(m_defaultEngineExecutablePath, executablePath))
        m_defaultEngineExecutablePath.clear();

    EnsureDefaultSelection();
    return true;
}

bool LauncherSettings::SetDefaultEngineExecutablePath(const std::filesystem::path& executablePath)
{
    const auto found = std::find_if(m_engineInstallations.begin(), m_engineInstallations.end(), [&](const LauncherInstallEntry& entry) {
        return PathsEqual(entry.executablePath, executablePath);
    });
    if (found == m_engineInstallations.end())
        return false;

    m_defaultEngineExecutablePath = found->executablePath;
    return true;
}

bool LauncherSettings::RelocateEngineExecutablePath(
    const std::filesystem::path& oldExecutablePath,
    const std::filesystem::path& newExecutablePath)
{
    if (!IsValidEngineExecutablePath(newExecutablePath))
        return false;
    const auto found = std::find_if(m_engineInstallations.begin(), m_engineInstallations.end(),
        [&](const LauncherInstallEntry& entry) { return PathsEqual(entry.executablePath, oldExecutablePath); });
    if (found == m_engineInstallations.end())
        return false;
    if (PathsEqual(oldExecutablePath, newExecutablePath))
        return true;
    const bool duplicate = std::any_of(m_engineInstallations.begin(), m_engineInstallations.end(),
        [&](const LauncherInstallEntry& entry) {
            return &entry != &*found && PathsEqual(entry.executablePath, newExecutablePath);
        });
    if (duplicate)
        return false;

    const bool wasDefault = PathsEqual(m_defaultEngineExecutablePath, oldExecutablePath);
    found->executablePath = newExecutablePath.string();
    if (wasDefault)
        m_defaultEngineExecutablePath = found->executablePath;
    return true;
}

bool LauncherSettings::SetEngineExecutablePath(const std::filesystem::path& executablePath)
{
    if (!AddEngineExecutablePath(executablePath))
        return false;

    return SetDefaultEngineExecutablePath(executablePath);
}

bool LauncherSettings::HasValidDefaultEngineExecutablePath() const
{
    if (m_defaultEngineExecutablePath.empty())
        return false;

    return IsValidEngineExecutablePath(m_defaultEngineExecutablePath);
}

std::vector<LauncherInstallView> LauncherSettings::GetEngineInstallationViews() const
{
    std::vector<LauncherInstallView> views;
    views.reserve(m_engineInstallations.size());

    for (const auto& entry : m_engineInstallations)
    {
        LauncherInstallView view;
        view.executablePath = entry.executablePath;
        view.versionLabel = DescribeEngineVersion(entry.executablePath);
        view.isValid = IsValidEngineExecutablePath(entry.executablePath);
        view.isDefault = !m_defaultEngineExecutablePath.empty() && PathsEqual(entry.executablePath, m_defaultEngineExecutablePath);
        views.push_back(std::move(view));
    }

    return views;
}

bool LauncherSettings::HasAnyValidEngineInstallations() const
{
    return std::any_of(m_engineInstallations.begin(), m_engineInstallations.end(), [](const LauncherInstallEntry& entry) {
        return IsValidEngineExecutablePath(entry.executablePath);
    });
}

bool LauncherSettings::IsRegisteredEngineExecutablePath(const std::filesystem::path& executablePath) const
{
    if (!IsValidEngineExecutablePath(executablePath))
        return false;

    return std::any_of(m_engineInstallations.begin(), m_engineInstallations.end(), [&](const LauncherInstallEntry& entry) {
        return PathsEqual(entry.executablePath, executablePath);
    });
}

bool LauncherSettings::IsValidEngineExecutablePath(const std::filesystem::path& executablePath)
{
    // `ec` existed only for the second call's non-throwing form, and it was never read.
    if (!NLS::Core::FilesystemQuery::Exists(executablePath).value ||
        NLS::Core::FilesystemQuery::IsDirectory(executablePath).value)
        return false;

    return Platform::HasNativeExecutableExtension(executablePath);
}

std::string LauncherSettings::DescribeEngineVersion(const std::filesystem::path& executablePath)
{
    return Platform::GetExecutableProductVersion(executablePath).value_or(std::string{});
}

void LauncherSettings::SetProjectFavorite(const std::filesystem::path& projectPath, const bool favorite)
{
    if (projectPath.empty())
        return;
    auto& paths = m_hubPreferences.favoriteProjects;
    const auto found = std::find_if(paths.begin(), paths.end(), [&](const std::string& existing) {
        return PathsEqual(existing, projectPath);
    });
    if (favorite && found == paths.end())
        paths.push_back(projectPath.string());
    else if (!favorite && found != paths.end())
        paths.erase(std::remove_if(paths.begin(), paths.end(), [&](const std::string& existing) {
            return PathsEqual(existing, projectPath);
        }), paths.end());
}

bool LauncherSettings::IsProjectFavorite(const std::filesystem::path& projectPath) const
{
    return std::any_of(m_hubPreferences.favoriteProjects.begin(), m_hubPreferences.favoriteProjects.end(),
        [&](const std::string& existing) { return PathsEqual(existing, projectPath); });
}

void LauncherSettings::RecordOpenedProject(const std::filesystem::path& projectPath)
{
    if (projectPath.empty())
        return;
    auto& paths = m_hubPreferences.recentProjects;
    std::erase_if(paths, [&](const std::string& existing) { return PathsEqual(existing, projectPath); });
    paths.insert(paths.begin(), projectPath.string());
    if (paths.size() > 32u)
        paths.resize(32u);
}

void LauncherSettings::ForgetProjectPath(const std::filesystem::path& projectPath)
{
    std::erase_if(m_hubPreferences.favoriteProjects, [&](const std::string& existing)
    {
        return PathsEqual(existing, projectPath);
    });
    std::erase_if(m_hubPreferences.recentProjects, [&](const std::string& existing)
    {
        return PathsEqual(existing, projectPath);
    });
}

void LauncherSettings::SetProjectSort(std::string sort, const bool ascending)
{
    if (sort != "name" && sort != "modified" && sort != "editor")
        return;
    m_hubPreferences.projectSort = std::move(sort);
    m_hubPreferences.projectSortAscending = ascending;
}

void LauncherSettings::SetWindowGeometry(const int width, const int height, const bool maximized)
{
    if (width >= static_cast<int>(LauncherDesign::kMinimumWindowWidth) && width <= 16384)
        m_hubPreferences.windowWidth = width;
    if (height >= static_cast<int>(LauncherDesign::kMinimumWindowHeight) && height <= 16384)
        m_hubPreferences.windowHeight = height;
    m_hubPreferences.windowMaximized = maximized;
    m_hubPreferences.windowGeometryInPoints = true;
}

void LauncherSettings::EnsureDefaultSelection()
{
    if (!m_defaultEngineExecutablePath.empty())
    {
        const auto found = std::find_if(m_engineInstallations.begin(), m_engineInstallations.end(), [&](const LauncherInstallEntry& entry) {
            return PathsEqual(entry.executablePath, m_defaultEngineExecutablePath);
        });
        if (found != m_engineInstallations.end())
        {
            m_defaultEngineExecutablePath = found->executablePath;
            return;
        }
    }

    if (!m_engineInstallations.empty())
    {
        m_defaultEngineExecutablePath = m_engineInstallations.front().executablePath;
        return;
    }

    m_defaultEngineExecutablePath.clear();
}
} // namespace NLS
