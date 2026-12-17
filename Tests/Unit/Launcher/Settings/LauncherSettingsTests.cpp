#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>

#include "Core/LauncherProjectRegistry.h"
#include "Core/LauncherSettings.h"
#include "Core/ProjectCreationService.h"

namespace
{
std::filesystem::path MakeExecutableFile(const std::filesystem::path& root, const std::string& name)
{
    const auto executable = root / name;
    std::ofstream exe(executable, std::ios::binary);
    exe << "stub";
    return executable;
}

std::filesystem::path MakeUniqueTestRoot()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path() /
        "NullusLauncherHubTests" / std::to_string(stamp);
    std::filesystem::create_directories(root);
    return root;
}
}

TEST(LauncherSettingsTests, PersistsAndReloadsMultipleEngineExecutablePaths)
{
    const auto root = std::filesystem::temp_directory_path() / "NullusLauncherSettingsTests";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    const auto editorA = MakeExecutableFile(root, "EditorA.exe");
    const auto editorB = MakeExecutableFile(root, "EditorB.exe");

    const auto settingsPath = root / "launcher.ini";
    NLS::LauncherSettings settings(settingsPath);
    EXPECT_TRUE(settings.AddEngineExecutablePath(editorA));
    EXPECT_TRUE(settings.AddEngineExecutablePath(editorB));
    EXPECT_TRUE(settings.SetDefaultEngineExecutablePath(editorB));
    EXPECT_TRUE(settings.Save());

    NLS::LauncherSettings reloaded(settingsPath);
    EXPECT_TRUE(reloaded.Load());
    ASSERT_EQ(reloaded.GetEngineInstallations().size(), 2u);
    EXPECT_EQ(reloaded.GetEngineInstallations()[0].executablePath, editorA.string());
    EXPECT_EQ(reloaded.GetEngineInstallations()[1].executablePath, editorB.string());
    EXPECT_EQ(reloaded.GetDefaultEngineExecutablePath(), editorB.string());
    EXPECT_TRUE(reloaded.HasValidDefaultEngineExecutablePath());
}

TEST(LauncherSettingsTests, RemovesInstallAndFallsBackToFirstRemainingDefault)
{
    const auto root = std::filesystem::temp_directory_path() / "NullusLauncherSettingsTests";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    const auto editorA = MakeExecutableFile(root, "EditorA.exe");
    const auto editorB = MakeExecutableFile(root, "EditorB.exe");

    NLS::LauncherSettings settings(root / "launcher.ini");
    ASSERT_TRUE(settings.AddEngineExecutablePath(editorA));
    ASSERT_TRUE(settings.AddEngineExecutablePath(editorB));
    ASSERT_TRUE(settings.SetDefaultEngineExecutablePath(editorB));

    EXPECT_TRUE(settings.RemoveEngineExecutablePath(editorB));
    ASSERT_EQ(settings.GetEngineInstallations().size(), 1u);
    EXPECT_EQ(settings.GetDefaultEngineExecutablePath(), editorA.string());
}

TEST(LauncherSettingsTests, RejectsMissingEngineExecutablePath)
{
    const auto root = std::filesystem::temp_directory_path() / "NullusLauncherSettingsTests";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    NLS::LauncherSettings settings(root / "launcher.ini");
    EXPECT_FALSE(settings.AddEngineExecutablePath(root / "MissingEditor.exe"));
    EXPECT_FALSE(settings.HasValidDefaultEngineExecutablePath());
}

TEST(LauncherSettingsTests, RecognizesOnlyRegisteredValidEngineExecutablePaths)
{
    const auto root = std::filesystem::temp_directory_path() / "NullusLauncherRegisteredEngineTests";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    const auto registeredEditor = MakeExecutableFile(root, "RegisteredEditor.exe");
    const auto staleEditor = MakeExecutableFile(root, "StaleEditor.exe");
    NLS::LauncherSettings settings(root / "launcher.ini");
    ASSERT_TRUE(settings.AddEngineExecutablePath(registeredEditor));

    EXPECT_TRUE(settings.IsRegisteredEngineExecutablePath(registeredEditor));
    EXPECT_FALSE(settings.IsRegisteredEngineExecutablePath(staleEditor));

#ifdef _WIN32
    auto caseVariant = registeredEditor.string();
    std::transform(caseVariant.begin(), caseVariant.end(), caseVariant.begin(), [](unsigned char value) {
        return static_cast<char>(std::toupper(value));
    });
    EXPECT_TRUE(settings.IsRegisteredEngineExecutablePath(caseVariant));
#endif
}

TEST(LauncherSettingsTests, PersistsHubPreferences)
{
    const auto root = MakeUniqueTestRoot();
    const auto project = root / "Project";
    NLS::LauncherSettings settings(root / "launcher.ini");
    settings.SetProjectFavorite(project, true);
    settings.RecordOpenedProject(project);
    settings.SetProjectSort("name", true);
    settings.SetWindowGeometry(1440, 900, true);
    ASSERT_TRUE(settings.Save());

    NLS::LauncherSettings reloaded(root / "launcher.ini");
    ASSERT_TRUE(reloaded.Load());
    EXPECT_TRUE(reloaded.IsProjectFavorite(project));
    ASSERT_EQ(reloaded.GetHubPreferences().recentProjects.size(), 1u);
    EXPECT_EQ(reloaded.GetHubPreferences().recentProjects.front(), project.string());
    EXPECT_EQ(reloaded.GetHubPreferences().projectSort, "name");
    EXPECT_TRUE(reloaded.GetHubPreferences().projectSortAscending);
    EXPECT_EQ(reloaded.GetHubPreferences().windowWidth, 1440);
    EXPECT_EQ(reloaded.GetHubPreferences().windowHeight, 900);
    EXPECT_TRUE(reloaded.GetHubPreferences().windowMaximized);
    std::filesystem::remove_all(root);
}

TEST(LauncherProjectRegistryTests, PreservesInvalidRecordsAndNeverDeletesProjectFiles)
{
    const auto root = MakeUniqueTestRoot();
    const auto project = root / "ProjectWithoutConfiguration";
    std::filesystem::create_directories(project);
    const auto registryFile = root / "projects.ini";
    {
        std::ofstream output(registryFile, std::ios::binary);
        output << project.string() << '\n';
    }

    NLS::LauncherCore::ProjectRegistry registry(registryFile);
    ASSERT_TRUE(registry.Load());
    ASSERT_EQ(registry.GetPaths().size(), 1u);
    EXPECT_EQ(NLS::LauncherCore::ProjectRegistry::Inspect(project).state,
        NLS::LauncherCore::ProjectRecordState::MissingConfiguration);
    ASSERT_TRUE(registry.RemoveRecord(project));
    ASSERT_TRUE(registry.Save());
    EXPECT_TRUE(std::filesystem::is_directory(project));
    EXPECT_TRUE(registry.GetPaths().empty());
    std::filesystem::remove_all(root);
}

TEST(ProjectCreationServiceTests, CreatesTemplateAndLeavesExistingTargetUntouched)
{
    const auto root = MakeUniqueTestRoot();
    const auto editor = MakeExecutableFile(root, "Editor.exe");
    const auto templateRoot = root / "Templates" / "EmptyProject";
    const auto contentRoot = templateRoot / "content";
    std::filesystem::create_directories(contentRoot / "Assets");
    {
        std::ofstream content(contentRoot / "Assets" / "readme.txt", std::ios::binary);
        content << "template content";
    }

    NLS::ProjectTemplate projectTemplate;
    projectTemplate.id = "EmptyProject";
    projectTemplate.name = "Empty Project";
    projectTemplate.templateDirectory = templateRoot;
    projectTemplate.startScene = "Scenes/Main.scene";

    NLS::ProjectCreationConfig config;
    config.projectName = "CreatedProject";
    config.projectLocation = root.string();
    config.editorExecutablePath = editor.string();
    config.windowWidth = 1280;
    config.windowHeight = 720;
    config.templateId = projectTemplate.id;

    const auto created = NLS::LauncherCore::ProjectCreationService::Create(config, projectTemplate);
    ASSERT_TRUE(created.success) << created.detail;
    EXPECT_TRUE(std::filesystem::exists(created.projectPath / "CreatedProject.nullus"));
    EXPECT_TRUE(std::filesystem::exists(created.projectPath / "Assets" / "readme.txt"));
    EXPECT_EQ(NLS::LauncherCore::ProjectRegistry::Inspect(created.projectPath).state,
        NLS::LauncherCore::ProjectRecordState::Valid);

    const auto existing = root / "ExistingProject";
    std::filesystem::create_directories(existing);
    const auto sentinel = existing / "keep.txt";
    {
        std::ofstream output(sentinel, std::ios::binary);
        output << "keep";
    }
    config.projectName = existing.filename().string();
    const auto validation = NLS::LauncherCore::ProjectCreationService::Validate(config, &projectTemplate);
    EXPECT_FALSE(validation.ok);
    const auto conflict = NLS::LauncherCore::ProjectCreationService::Create(config, projectTemplate);
    EXPECT_FALSE(conflict.success);
    EXPECT_TRUE(std::filesystem::exists(sentinel));
    std::filesystem::remove_all(root);
}

#ifdef _WIN32
TEST(LauncherSettingsTests, RejectsNonExecutableExtensionOnWindows)
{
    const auto root = std::filesystem::temp_directory_path() / "NullusLauncherSettingsTests";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    const auto invalidExecutable = root / "Editor.txt";
    {
        std::ofstream file(invalidExecutable, std::ios::binary);
        file << "stub";
    }

    NLS::LauncherSettings settings(root / "launcher.ini");
    EXPECT_FALSE(settings.AddEngineExecutablePath(invalidExecutable));
    EXPECT_FALSE(settings.HasValidDefaultEngineExecutablePath());
}
#endif
