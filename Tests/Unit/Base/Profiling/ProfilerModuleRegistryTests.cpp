#include <gtest/gtest.h>

#include <filesystem>
#include <string>

#include "Panels/ProfilerModuleRegistry.h"
#include "Settings/EditorPrefs.h"

namespace
{
class ProfilerModuleRegistryTest : public testing::Test
{
protected:
    void SetUp() override
    {
        NLS::Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    }

    void TearDown() override
    {
        NLS::Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    }
};
}

TEST_F(ProfilerModuleRegistryTest, DefaultsContainBuiltinsEnabled)
{
    auto& registry = NLS::Editor::ProfilerModuleRegistry::Instance();
    EXPECT_NE(registry.Find("cpu"), nullptr);
    EXPECT_NE(registry.Find("gpu"), nullptr);
    EXPECT_NE(registry.Find("bottlenecks"), nullptr);
    EXPECT_NE(registry.Find("fileio"), nullptr);
    ASSERT_NE(registry.Find("rendering"), nullptr);
    EXPECT_EQ(registry.Find("rendering")->counterCategory, "Render");
    ASSERT_NE(registry.Find("memory"), nullptr);
    EXPECT_EQ(registry.Find("memory")->counterCategory, "Memory");
    EXPECT_TRUE(registry.IsEnabled("cpu"));
    EXPECT_TRUE(registry.IsEnabled("unknown-module"));
}

TEST_F(ProfilerModuleRegistryTest, DisableAndMovePersistThroughPrefs)
{
    namespace fs = std::filesystem;
    auto& prefs = NLS::Editor::EditorPrefs::Instance();
    const auto tempPath = fs::temp_directory_path() / "nls_profiler_modules_roundtrip.json";
    prefs.SetPath(tempPath);
    prefs.Clear();

    auto& registry = NLS::Editor::ProfilerModuleRegistry::Instance();
    registry.SetEnabled("gpu", false);
    registry.Move("fileio", -1);
    registry.SaveTo(prefs);

    registry.ResetForTesting();
    registry.LoadFrom(prefs);

    EXPECT_FALSE(registry.IsEnabled("gpu"));
    const auto& modules = registry.Modules();
    ASSERT_GE(modules.size(), 3u);
    EXPECT_EQ(modules[2].id, "fileio");

    prefs.Clear();
    prefs.SetPath(NLS::Editor::EditorPrefs::DefaultPath());
    std::error_code ec;
    fs::remove(tempPath, ec);
    registry.ResetForTesting();
}

TEST_F(ProfilerModuleRegistryTest, DynamicModuleAddRemoveAndReset)
{
    auto& registry = NLS::Editor::ProfilerModuleRegistry::Instance();

    const std::string id = registry.AddDynamicModule("My Counters", "Render");
    ASSERT_FALSE(id.empty());
    const auto* entry = registry.Find(id);
    ASSERT_NE(entry, nullptr);
    EXPECT_TRUE(entry->dynamic);
    EXPECT_EQ(entry->counterCategory, "Render");

    EXPECT_NE(registry.AddDynamicModule("My Counters", "Physics"), id);
    EXPECT_EQ(registry.AddDynamicModule("", "Render"), "");
    EXPECT_EQ(registry.AddDynamicModule("NameOnly", ""), "");

    EXPECT_TRUE(registry.RemoveDynamicModule(id));
    EXPECT_EQ(registry.Find(id), nullptr);
    EXPECT_FALSE(registry.RemoveDynamicModule("cpu"));

    registry.AddDynamicModule("Temp", "FileIO");
    registry.ResetDefaults();
    EXPECT_EQ(registry.Find("cpu")->enabled, true);
    EXPECT_EQ(registry.Find("dynamic:temp"), nullptr);
}
