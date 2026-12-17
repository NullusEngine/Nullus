#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace NLS::LauncherCore
{
enum class ProjectRecordState
{
    Valid,
    MissingDirectory,
    MissingConfiguration,
    InvalidConfiguration
};

struct ProjectInspection
{
    ProjectRecordState state = ProjectRecordState::MissingDirectory;
    std::filesystem::path settingsFile;
};

class ProjectRegistry
{
public:
    explicit ProjectRegistry(std::filesystem::path filePath);

    bool Load();
    bool Save() const;
    bool Add(const std::filesystem::path& projectPath);
    bool RemoveRecord(const std::filesystem::path& projectPath);
    bool RelocateRecord(const std::filesystem::path& oldPath, const std::filesystem::path& newPath);

    [[nodiscard]] const std::vector<std::string>& GetPaths() const { return m_paths; }
    [[nodiscard]] static ProjectInspection Inspect(const std::filesystem::path& projectPath);

private:
    std::filesystem::path m_filePath;
    std::vector<std::string> m_paths;
};
} // namespace NLS::LauncherCore
