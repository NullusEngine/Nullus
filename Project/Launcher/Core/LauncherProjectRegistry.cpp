#include "LauncherProjectRegistry.h"

#include "LauncherProjectMetadata.h"
#include <Platform/Process/InterprocessFileLock.h>
#include <Platform/Utils/PlatformFileSystem.h>

#include <algorithm>
#include <exception>
#include <fstream>
#include <system_error>

namespace NLS::LauncherCore
{
namespace
{
bool PathsEqual(const std::filesystem::path& left, const std::filesystem::path& right)
{
    return Platform::ArePathsEquivalent(left, right);
}
}

ProjectRegistry::ProjectRegistry(std::filesystem::path filePath)
    : m_filePath(std::move(filePath))
{
}

bool ProjectRegistry::Load()
{
    m_paths.clear();
    std::ifstream input(m_filePath, std::ios::binary);
    if (!input.is_open())
        return false;

    std::string line;
    while (std::getline(input, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        if (std::none_of(m_paths.begin(), m_paths.end(), [&](const std::string& existing)
            { return PathsEqual(existing, line); }))
        {
            m_paths.push_back(std::move(line));
        }
    }
    return !input.bad();
}

bool ProjectRegistry::Save() const
{
    std::error_code error;
    if (m_filePath.has_parent_path())
        std::filesystem::create_directories(m_filePath.parent_path(), error);
    if (error)
        return false;

    auto temporaryPath = m_filePath;
    temporaryPath += ".tmp";
    {
        std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
        if (!output.is_open())
            return false;
        for (const auto& path : m_paths)
            output << path << '\n';
        output.flush();
        if (!output.good())
            return false;
    }

    try
    {
        Platform::ReplaceFileAtomically(temporaryPath, m_filePath);
        return true;
    }
    catch (const std::exception&)
    {
        return false;
    }
}

bool ProjectRegistry::Add(const std::filesystem::path& projectPath)
{
    if (projectPath.empty())
        return false;
    if (std::any_of(m_paths.begin(), m_paths.end(), [&](const std::string& existing)
        { return PathsEqual(existing, projectPath); }))
    {
        return false;
    }
    m_paths.push_back(projectPath.string());
    return true;
}

bool ProjectRegistry::RemoveRecord(const std::filesystem::path& projectPath)
{
    const auto oldSize = m_paths.size();
    std::erase_if(m_paths, [&](const std::string& existing) { return PathsEqual(existing, projectPath); });
    return m_paths.size() != oldSize;
}

bool ProjectRegistry::RelocateRecord(
    const std::filesystem::path& oldPath,
    const std::filesystem::path& newPath)
{
    if (newPath.empty() || oldPath.empty())
        return false;
    const auto found = std::find_if(m_paths.begin(), m_paths.end(), [&](const std::string& existing)
    {
        return PathsEqual(existing, oldPath);
    });
    if (found == m_paths.end())
        return false;
    const auto duplicate = std::find_if(m_paths.begin(), m_paths.end(), [&](const std::string& existing)
    {
        return PathsEqual(existing, newPath);
    });
    if (duplicate != m_paths.end() && duplicate != found)
        m_paths.erase(found);
    else
        *found = newPath.string();
    return true;
}

ProjectInspection ProjectRegistry::Inspect(const std::filesystem::path& projectPath)
{
    std::error_code error;
    if (!std::filesystem::is_directory(projectPath, error) || error)
        return { ProjectRecordState::MissingDirectory, {} };

    const auto settingsFile = ResolveProjectSettingsFilePath(projectPath);
    if (settingsFile.empty())
        return { ProjectRecordState::MissingConfiguration, {} };

    std::ifstream input(settingsFile, std::ios::binary);
    if (!input.is_open())
        return { ProjectRecordState::InvalidConfiguration, settingsFile };

    std::string line;
    bool hasSetting = false;
    while (std::getline(input, line))
    {
        const auto first = line.find_first_not_of(" \t\r\n");
        if (first == std::string::npos || line[first] == '#' || line[first] == ';' || line[first] == '[')
            continue;
        const auto separator = line.find('=', first);
        if (separator != std::string::npos && separator > first)
        {
            hasSetting = true;
            break;
        }
    }
    if (input.bad() || !hasSetting)
        return { ProjectRecordState::InvalidConfiguration, settingsFile };
    return { ProjectRecordState::Valid, settingsFile };
}
} // namespace NLS::LauncherCore
