#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace NLS
{
struct LauncherInstallEntry
{
    std::string executablePath;
};

struct LauncherInstallView
{
    std::string executablePath;
    std::string versionLabel;
    bool isValid = false;
    bool isDefault = false;
};

struct LauncherHubPreferences
{
    std::vector<std::string> favoriteProjects;
    std::vector<std::string> recentProjects;
    std::string projectSort = "modified";
    bool projectSortAscending = false;
    // Logical points, so a stored geometry keeps its proportions on every display scale.
    // The default is wide enough that the page area clears kCompactPageBreakpoint.
    int windowWidth = 1280;
    int windowHeight = 800;
    bool windowMaximized = false;
    // False for files written before geometry was stored in points; those numbers are client pixels.
    bool windowGeometryInPoints = false;
};

class LauncherSettings
{
public:
    explicit LauncherSettings(std::filesystem::path filePath);

    [[nodiscard]] const std::filesystem::path& GetFilePath() const { return m_filePath; }

    bool Load();
    bool Save() const;

    bool AddEngineExecutablePath(const std::filesystem::path& executablePath);
    bool RemoveEngineExecutablePath(const std::filesystem::path& executablePath);
    bool SetDefaultEngineExecutablePath(const std::filesystem::path& executablePath);
    bool RelocateEngineExecutablePath(const std::filesystem::path& oldExecutablePath,
        const std::filesystem::path& newExecutablePath);

    const std::vector<LauncherInstallEntry>& GetEngineInstallations() const { return m_engineInstallations; }
    const std::string& GetDefaultEngineExecutablePath() const { return m_defaultEngineExecutablePath; }
    bool HasValidDefaultEngineExecutablePath() const;

    bool SetEngineExecutablePath(const std::filesystem::path& executablePath);
    const std::string& GetEngineExecutablePath() const { return m_defaultEngineExecutablePath; }
    bool HasValidEngineExecutablePath() const { return HasValidDefaultEngineExecutablePath(); }

    std::vector<LauncherInstallView> GetEngineInstallationViews() const;
    bool HasAnyValidEngineInstallations() const;

    [[nodiscard]] const LauncherHubPreferences& GetHubPreferences() const { return m_hubPreferences; }
    void SetProjectFavorite(const std::filesystem::path& projectPath, bool favorite);
    [[nodiscard]] bool IsProjectFavorite(const std::filesystem::path& projectPath) const;
    void RecordOpenedProject(const std::filesystem::path& projectPath);
    void ForgetProjectPath(const std::filesystem::path& projectPath);
    void SetProjectSort(std::string sort, bool ascending);
    void SetWindowGeometry(int width, int height, bool maximized);

    /** Returns true when the path is both usable and present in the configured installation list. */
    bool IsRegisteredEngineExecutablePath(const std::filesystem::path& executablePath) const;

    static bool IsValidEngineExecutablePath(const std::filesystem::path& executablePath);
    static std::string DescribeEngineVersion(const std::filesystem::path& executablePath);

private:
    void EnsureDefaultSelection();

    std::filesystem::path m_filePath;
    std::vector<LauncherInstallEntry> m_engineInstallations;
    std::string m_defaultEngineExecutablePath;
    LauncherHubPreferences m_hubPreferences;
};
} // namespace NLS
