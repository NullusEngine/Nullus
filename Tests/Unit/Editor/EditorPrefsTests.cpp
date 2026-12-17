#include <gtest/gtest.h>

#include <Reflection/ReflectionDatabase.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "Core/Filesystem/IniFile.h"
#include "Settings/EditorPrefs.h"
#include "Settings/EditorSettings.h"
#include "Settings/EditorSettingsPersistence.h"
#include "Settings/EditorSettingsRegistry.h"
#include "Settings/TagLayerSettings.h"
#include "Shortcuts/EditorShortcutService.h"

namespace
{
std::filesystem::path MakeTempDirectory(const char* tag)
{
    static int counter = 0;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto path = std::filesystem::temp_directory_path() /
        ("nullus-prefs-test-" + std::string(tag) + "-" + std::to_string(stamp) + "-" + std::to_string(++counter));
    std::filesystem::create_directories(path);
    return path;
}

void SetEnv(const char* name, const std::string& value)
{
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}

struct EnvRestore
{
    explicit EnvRestore(const char* name) : name(name) {}
    ~EnvRestore()
    {
#ifdef _WIN32
        _putenv_s(name, previous.c_str());
#else
        if (previous.empty()) unsetenv(name); else setenv(name, previous.c_str(), 1);
#endif
    }
    const char* name;
    std::string previous = [] {
        const char* value = std::getenv("NULLUS_EDITOR_STATE_DIR");
        return value != nullptr ? value : "";
    }();
};
}

TEST(EditorPrefsTests, TypedRoundTripPersistsAcrossLoad)
{
    const auto dir = MakeTempDirectory("roundtrip");
    auto& prefs = NLS::Editor::EditorPrefs::Instance();
    prefs.SetPath(dir / "editor-prefs.json");

    prefs.SetBool("Feature.enabled", true);
    prefs.SetInt("Count", 42);
    prefs.SetFloat("Ratio", 0.25);
    prefs.SetString("Name", "hello");

    EXPECT_TRUE(prefs.Has("Feature.enabled"));
    EXPECT_TRUE(prefs.GetBool("Feature.enabled", false));
    EXPECT_EQ(prefs.GetInt("Count", 0), 42);
    EXPECT_DOUBLE_EQ(prefs.GetFloat("Ratio", 0.0), 0.25);
    EXPECT_EQ(prefs.GetString("Name", ""), "hello");
    EXPECT_EQ(prefs.GetInt("missing", 7), 7);

    // Values came from the file, not only memory.
    prefs.Load();
    EXPECT_EQ(prefs.GetInt("Count", 0), 42);
    EXPECT_EQ(prefs.GetString("Name", ""), "hello");

    prefs.DeleteKey("Count");
    EXPECT_FALSE(prefs.Has("Count"));
    prefs.Load();
    EXPECT_FALSE(prefs.Has("Count"));

    std::filesystem::remove_all(dir);
}

TEST(EditorPrefsTests, SettingsPathIsTheSinglePerUserFile)
{
    const auto stateDir = MakeTempDirectory("state");
    const auto projectDir = MakeTempDirectory("project");
    EnvRestore env("NULLUS_EDITOR_STATE_DIR");
    SetEnv("NULLUS_EDITOR_STATE_DIR", stateDir.string());

    // A stale project-local copy must be ignored: there is only one path.
    const auto legacy = projectDir / "UserSettings" / "editor-settings.json";
    std::filesystem::create_directories(legacy.parent_path());
    std::ofstream(legacy) << "{}";

    EXPECT_EQ(NLS::Editor::EditorSettingsPersistence::UserSettingsPath(),
        stateDir / "editor-settings.json");

    std::filesystem::remove_all(stateDir);
    std::filesystem::remove_all(projectDir);
}
TEST(EditorPrefsTests, ResetToDefaultsRestoresStructDefaults)
{
    NLS::meta::ReflectionDatabase::Instance();
    NLS::Editor::EditorSettingsRegistry registry;
    NLS::Editor::EditorSettings::RegisterSettingObjects(registry);

    ASSERT_NE(registry.Find("editor.general"), nullptr);
    EXPECT_TRUE(registry.Find("editor.general")->type.GetField("darkTheme").IsValid());

    auto& tools = NLS::Editor::EditorSettings::GetSceneToolSettingsObject();
    const float original = tools.translationSnapUnit;
    tools.translationSnapUnit = 42.0f;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::ResetToDefaults(registry, "editor.scene-tools"));
    EXPECT_FLOAT_EQ(tools.translationSnapUnit, 1.0f);
    tools.translationSnapUnit = original;
}

TEST(EditorPrefsTests, RegistryFiltersByScope)
{
    NLS::meta::ReflectionDatabase::Instance();
    NLS::Editor::EditorSettingsRegistry registry;
    NLS::Editor::EditorSettings::RegisterSettingObjects(registry);
    const auto user = registry.GetObjectsByScope(NLS::Editor::EditorSettingPersistenceScope::User);
    const auto project = registry.GetObjectsByScope(NLS::Editor::EditorSettingPersistenceScope::Project);
    EXPECT_EQ(user.size(), 11u);
    ASSERT_EQ(project.size(), 3u);
    EXPECT_NE(registry.Find("editor.project.player"), nullptr);
    EXPECT_EQ(user.size() + project.size(), registry.GetObjects().size());
}

TEST(EditorPrefsTests, ProjectSettingsPersistInProjectScopeAndMigrateFromIni)
{
    NLS::meta::ReflectionDatabase::Instance();
    NLS::Editor::EditorSettingsRegistry registry;
    NLS::Editor::EditorSettings::RegisterSettingObjects(registry);
    ASSERT_NE(registry.Find("editor.project.player"), nullptr);
    ASSERT_NE(registry.Find("editor.project.graphics"), nullptr);
    ASSERT_NE(registry.Find("editor.project.debugging"), nullptr);

    const auto dir = MakeTempDirectory("project-settings");
    const auto path = NLS::Editor::EditorSettingsPersistence::ResolveProjectSettingsPath(dir);
    auto& player = NLS::Editor::EditorSettings::GetPlayerSettingsObject();
    const float originalGravity = player.gravity;
    const int originalX = player.xResolution;
    player.gravity = -3.25f;
    player.xResolution = 800;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::SaveProjectSettings(path, registry));

    player.gravity = originalGravity;
    player.xResolution = 1280;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Load(path, registry));
    EXPECT_FLOAT_EQ(player.gravity, -3.25f);
    EXPECT_EQ(player.xResolution, 800);

    // Legacy INI keys migrate into the objects once, then are stripped.
    NLS::Filesystem::IniFile ini((dir / "game.nullus").string());
    ini.Add<float>("gravity", -7.5f);
    ini.Add<int>("x_resolution", 640);
    ini.Add<std::string>("executable_name", "Game");
    NLS::Editor::EditorSettings::SyncProjectSettingsFromIni(ini);
    EXPECT_FLOAT_EQ(player.gravity, -7.5f);
    EXPECT_EQ(player.xResolution, 640);
    EXPECT_TRUE(NLS::Editor::EditorSettings::RemoveProjectSettingsKeysFromIni(ini));
    EXPECT_FALSE(ini.IsKeyExisting("gravity"));
    EXPECT_FALSE(ini.IsKeyExisting("x_resolution"));
    EXPECT_TRUE(ini.IsKeyExisting("executable_name"));

    player.gravity = originalGravity;
    player.xResolution = originalX;
    std::filesystem::remove_all(dir);
}

TEST(EditorPrefsTests, TagLayerSettingsPersistProjectAndValidate)
{
    using namespace NLS::Editor;
    const auto dir = MakeTempDirectory("taglayers");
    TagLayerSettings::ResetToDefaults();
    const auto initialRevision = TagLayerSettings::GetRevision();
    EXPECT_TRUE(TagLayerSettings::SetTags(TagLayerSettings::GetTags()));
    EXPECT_EQ(TagLayerSettings::GetRevision(), initialRevision);

    ASSERT_TRUE(TagLayerSettings::SetTags({"Whatever", "Hero", "Sidekick"}));
    const auto editedTagsRevision = TagLayerSettings::GetRevision();
    EXPECT_NE(editedTagsRevision, initialRevision);
    EXPECT_EQ(TagLayerSettings::GetTags().front(), "Untagged");
    ASSERT_EQ(TagLayerSettings::GetTags().size(), 3u);
    EXPECT_FALSE(TagLayerSettings::SetTags({"Dup", "Dup"}));
    EXPECT_EQ(TagLayerSettings::GetRevision(), editedTagsRevision);

    auto layers = TagLayerSettings::GetLayers();
    layers[0] = "Hacked";
    layers[8] = "Heroes";
    ASSERT_TRUE(TagLayerSettings::SetLayers(layers));
    const auto editedLayersRevision = TagLayerSettings::GetRevision();
    EXPECT_NE(editedLayersRevision, editedTagsRevision);
    EXPECT_TRUE(TagLayerSettings::SetLayers(layers));
    EXPECT_EQ(TagLayerSettings::GetRevision(), editedLayersRevision);
    EXPECT_EQ(TagLayerSettings::GetLayers()[0], "Default");
    EXPECT_EQ(TagLayerSettings::GetLayers()[8], "Heroes");

    ASSERT_TRUE(TagLayerSettings::SaveToProject(dir));
    EXPECT_TRUE(std::filesystem::exists(TagLayerSettings::ResolvePath(dir)));
    TagLayerSettings::ResetToDefaults();
    EXPECT_EQ(TagLayerSettings::GetTags().size(), 7u);
    ASSERT_TRUE(TagLayerSettings::LoadFromProject(dir));
    ASSERT_EQ(TagLayerSettings::GetTags().size(), 3u);
    EXPECT_EQ(TagLayerSettings::GetTags()[1], "Hero");
    EXPECT_EQ(TagLayerSettings::GetLayers()[8], "Heroes");

    TagLayerSettings::ResetToDefaults();
    std::filesystem::remove_all(dir);
}

TEST(EditorPrefsTests, ProfileIdValidationRules)
{
    using Service = NLS::Editor::EditorShortcutService;
    std::string reason;
    EXPECT_TRUE(Service::IsValidProfileId("My Profile"));
    EXPECT_TRUE(Service::IsValidProfileId("QWERTY"));
    EXPECT_FALSE(Service::IsValidProfileId("Default"));
    EXPECT_FALSE(Service::IsValidProfileId("default"));
    EXPECT_FALSE(Service::IsValidProfileId(""));
    EXPECT_FALSE(Service::IsValidProfileId(" padded"));
    EXPECT_FALSE(Service::IsValidProfileId("a/b"));
    EXPECT_FALSE(Service::IsValidProfileId("a\\b"));
    EXPECT_FALSE(Service::IsValidProfileId(std::string(128, 'x')));
    EXPECT_FALSE(Service::IsValidProfileId("bad%name", &reason));
    EXPECT_FALSE(reason.empty());
}
