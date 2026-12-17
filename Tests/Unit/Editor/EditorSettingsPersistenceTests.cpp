#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include <Reflection/ReflectionDatabase.h>

#include "Settings/EditorSettings.h"
#include "Settings/EditorSettingsPersistence.h"

namespace
{
std::filesystem::path MakeTempSettingsPath(const char* p_name)
{
    const auto root = std::filesystem::temp_directory_path() / "NullusEditorSettingsPersistenceTests";
    std::filesystem::create_directories(root);
    return root / p_name;
}

NLS::Editor::EditorSettingsRegistry MakeRegistry()
{
    NLS::meta::ReflectionDatabase::Instance();
    NLS::Editor::EditorSettingsRegistry registry;
    NLS::Editor::EditorSettings::RegisterSettingObjects(registry);
    return registry;
}
}

TEST(EditorSettingsPersistenceTests, MissingFileKeepsDefaultValues)
{
    auto path = MakeTempSettingsPath("missing.json");
    std::filesystem::remove(path);
    auto registry = MakeRegistry();

    NLS::Editor::EditorSettings::GetSceneToolSettingsObject().translationSnapUnit = 7.0f;
    EXPECT_TRUE(NLS::Editor::EditorSettingsPersistence::Load(path, registry));
    EXPECT_FLOAT_EQ(NLS::Editor::EditorSettings::GetSceneToolSettingsObject().translationSnapUnit, 7.0f);
}

TEST(EditorSettingsPersistenceTests, SavesAndLoadsSupportedValues)
{
    auto path = MakeTempSettingsPath("roundtrip.json");
    auto registry = MakeRegistry();

    auto& sceneTools = NLS::Editor::EditorSettings::GetSceneToolSettingsObject();
    sceneTools.translationSnapUnit = 2.5f;
    sceneTools.rotationSnapUnit = 45.0f;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Save(path, registry));

    sceneTools.translationSnapUnit = 1.0f;
    sceneTools.rotationSnapUnit = 15.0f;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Load(path, registry));

    EXPECT_FLOAT_EQ(sceneTools.translationSnapUnit, 2.5f);
    EXPECT_FLOAT_EQ(sceneTools.rotationSnapUnit, 45.0f);
}

TEST(EditorSettingsPersistenceTests, SavesAndLoadsLightGridRenderingSetting)
{
    auto path = MakeTempSettingsPath("lightgrid-rendering.json");
    auto registry = MakeRegistry();

    auto& rendering = NLS::Editor::EditorSettings::GetRenderingSettingsObject();
    EXPECT_TRUE(rendering.enableLightGrid);

    rendering.enableLightGrid = false;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Save(path, registry));

    rendering.enableLightGrid = true;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Load(path, registry));

    EXPECT_FALSE(rendering.enableLightGrid);
    rendering.enableLightGrid = true;
}

TEST(EditorSettingsPersistenceTests, ReadsLaunchOptionsPersistedByPreviousEditorBuilds)
{
    auto path = MakeTempSettingsPath("legacy-launch-options.json");
    {
        std::ofstream file(path);
        file << R"({"version":1,"objects":{"editor.runtime":{"fields":{"verticalSynchronization":false,"enableThreadedRendering":false,"renderDocStartupCaptureAfterFrames":180,"renderDocEnabled":true}}}})";
    }

    const auto legacy = NLS::Editor::EditorSettingsPersistence::ReadLegacyLaunchOptionValues(path);

    ASSERT_TRUE(legacy.verticalSynchronization.has_value());
    EXPECT_FALSE(*legacy.verticalSynchronization);
    ASSERT_TRUE(legacy.renderDocStartupCaptureFrames.has_value());
    EXPECT_EQ(*legacy.renderDocStartupCaptureFrames, 180);

    std::filesystem::remove(path);
}

TEST(EditorSettingsPersistenceTests, MissingLegacyLaunchOptionsStayEmpty)
{
    const auto path = MakeTempSettingsPath("missing-legacy-launch-options.json");
    std::filesystem::remove(path);

    const auto legacy = NLS::Editor::EditorSettingsPersistence::ReadLegacyLaunchOptionValues(path);
    EXPECT_FALSE(legacy.verticalSynchronization.has_value());
    EXPECT_FALSE(legacy.renderDocStartupCaptureFrames.has_value());
}

TEST(EditorSettingsPersistenceTests, SceneViewStaticCacheDefaultsOffAndRoundTrips)
{
    auto path = MakeTempSettingsPath("scene-view-static-cache.json");
    auto registry = MakeRegistry();

    auto& rendering = NLS::Editor::EditorSettings::GetRenderingSettingsObject();
    rendering = {};
    EXPECT_FALSE(rendering.enableSceneViewStaticFrameCache);

    rendering.enableSceneViewStaticFrameCache = true;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Save(path, registry));

    rendering.enableSceneViewStaticFrameCache = false;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Load(path, registry));

    EXPECT_TRUE(rendering.enableSceneViewStaticFrameCache);
    rendering = {};
}

TEST(EditorSettingsPersistenceTests, SavesAndLoadsLargeSceneSettings)
{
    auto path = MakeTempSettingsPath("large-scene.json");
    auto registry = MakeRegistry();

    auto& largeScene = NLS::Editor::EditorSettings::GetLargeSceneSettingsObject();
    largeScene = {};
    largeScene.enableSpatialIndex = false;
    largeScene.enableHLOD = true;
    largeScene.maxVisibilityJobs = 6;
    largeScene.streamingCpuBudgetUs = 2222;
    largeScene.streamingGpuMemoryBudgetBytes = 300 * 1024 * 1024;

    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Save(path, registry));

    largeScene = {};
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Load(path, registry));

    EXPECT_FALSE(largeScene.enableSpatialIndex);
    EXPECT_TRUE(largeScene.enableHLOD);
    EXPECT_EQ(largeScene.maxVisibilityJobs, 6);
    EXPECT_EQ(largeScene.streamingCpuBudgetUs, 2222);
    EXPECT_EQ(largeScene.streamingGpuMemoryBudgetBytes, 300 * 1024 * 1024);
    largeScene = {};
}

TEST(EditorSettingsPersistenceTests, SavesAndLoadsPowerSavingIdlePacingSetting)
{
    auto path = MakeTempSettingsPath("power-saving-idle-pacing.json");
    auto registry = MakeRegistry();

    auto& runtime = NLS::Editor::EditorSettings::GetRuntimeSettingsObject();
    const auto oldRuntime = runtime;

    runtime.enablePowerSavingIdlePacing = true;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Save(path, registry));

    runtime.enablePowerSavingIdlePacing = false;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Load(path, registry));

    EXPECT_TRUE(runtime.enablePowerSavingIdlePacing);
    runtime = oldRuntime;
}

TEST(EditorSettingsPersistenceTests, IgnoresInvalidValueTypes)
{
    auto path = MakeTempSettingsPath("invalid.json");
    {
        std::ofstream file(path, std::ios::trunc);
        file << R"({"version":1,"objects":{"editor.scene-tools":{"fields":{"translationSnapUnit":"bad"}}}})";
    }

    auto registry = MakeRegistry();
    auto& sceneTools = NLS::Editor::EditorSettings::GetSceneToolSettingsObject();
    sceneTools.translationSnapUnit = 3.0f;

    EXPECT_TRUE(NLS::Editor::EditorSettingsPersistence::Load(path, registry));
    EXPECT_FLOAT_EQ(sceneTools.translationSnapUnit, 3.0f);
}

TEST(EditorSettingsPersistenceTests, MigratesLegacySceneCameraSpeedSettingsOnce)
{
    const auto path = MakeTempSettingsPath("legacy-camera-speed.json");
    {
        std::ofstream file(path, std::ios::trunc);
        file << R"({"version":2,"objects":{"editor.view":{"fields":{"sceneViewCameraSpeed":15.0}},"editor.scene-view":{"fields":{"cameraDynamicClipping":false,"cameraOcclusionCulling":true,"cameraEasing":true,"cameraAcceleration":false,"cameraMinSpeed":1.0,"cameraMaxSpeed":50.0,"cameraFov":60.0,"cameraNear":0.1,"cameraFar":5000.0}}}})";
    }

    auto registry = MakeRegistry();
    auto& view = NLS::Editor::EditorSettings::GetViewSettingsObject();
    auto& scene = NLS::Editor::EditorSettings::GetSceneViewSettingsObject();
    struct RestoreSettings
    {
        NLS::Editor::EditorViewSettingsObject& view;
        NLS::Editor::EditorSceneViewSettingsObject& scene;
        float speed;
        float minimum;
        float maximum;
        bool dynamicClipping;
        bool occlusionCulling;
        bool acceleration;
        float nearPlane;
        float farPlane;
        ~RestoreSettings()
        {
            view.sceneViewCameraSpeed = speed;
            scene.cameraMinSpeed = minimum;
            scene.cameraMaxSpeed = maximum;
            scene.cameraDynamicClipping = dynamicClipping;
            scene.cameraOcclusionCulling = occlusionCulling;
            scene.cameraAcceleration = acceleration;
            scene.cameraNear = nearPlane;
            scene.cameraFar = farPlane;
        }
    } restore{view, scene, view.sceneViewCameraSpeed, scene.cameraMinSpeed, scene.cameraMaxSpeed,
        scene.cameraDynamicClipping, scene.cameraOcclusionCulling, scene.cameraAcceleration,
        scene.cameraNear, scene.cameraFar};
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Load(path, registry));
    EXPECT_FLOAT_EQ(view.sceneViewCameraSpeed, 1.005f);
    EXPECT_FLOAT_EQ(scene.cameraMinSpeed, 0.01f);
    EXPECT_FLOAT_EQ(scene.cameraMaxSpeed, 2.0f);
    EXPECT_TRUE(scene.cameraDynamicClipping);
    EXPECT_FALSE(scene.cameraOcclusionCulling);
    EXPECT_TRUE(scene.cameraAcceleration);
    EXPECT_FLOAT_EQ(scene.cameraNear, 0.03f);
    EXPECT_FLOAT_EQ(scene.cameraFar, 10000.0f);

    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Save(path, registry));
    view.sceneViewCameraSpeed = 0.5f;
    scene.cameraMinSpeed = 0.5f;
    scene.cameraMaxSpeed = 1.5f;
    ASSERT_TRUE(NLS::Editor::EditorSettingsPersistence::Load(path, registry));
    EXPECT_FLOAT_EQ(view.sceneViewCameraSpeed, 1.005f);
    EXPECT_FLOAT_EQ(scene.cameraMinSpeed, 0.01f);
    EXPECT_FLOAT_EQ(scene.cameraMaxSpeed, 2.0f);
    EXPECT_TRUE(scene.cameraDynamicClipping);
    EXPECT_FALSE(scene.cameraOcclusionCulling);
    EXPECT_TRUE(scene.cameraAcceleration);
    EXPECT_FLOAT_EQ(scene.cameraNear, 0.03f);
    EXPECT_FLOAT_EQ(scene.cameraFar, 10000.0f);

    std::error_code error;
    std::filesystem::remove(path, error);
}
