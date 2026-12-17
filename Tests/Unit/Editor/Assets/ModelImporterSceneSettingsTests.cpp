#include "Assets/AssetImporter.h"
#include "Assets/AssetImporterSettings.h"
#include "Assets/ImporterConfigSettings.h"

#include <Rendering/Assets/ImportedScene.h>

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace A = NLS::Editor;
namespace CA = NLS::Core;

TEST(ModelImporterSceneSettingsTests, ReflectedFieldsMapToSceneImportSettings)
{
    A::ModelImporter importer;
    importer.modelScale = 2.5;
    importer.axisConversion = "z-up";
    importer.unitConversion = "cm";
    importer.importNormals = false;
    importer.importUvs = false;
    importer.importMaterials = false;
    importer.importAnimations = false;
    importer.importLights = true;
    importer.lodGroup = "High";
    importer.importMeshLods = true;
    importer.minLod = 1u;
    importer.maxLod = 3u;
    importer.autoComputeLodScreenSize = false;
    importer.generateHlodProxies = false;

    const auto settings = importer.ToSceneImportSettings();
    EXPECT_DOUBLE_EQ(settings.globalScale, 2.5);
    EXPECT_EQ(settings.axisConversion, "z-up");
    EXPECT_EQ(settings.unitConversion, "cm");
    EXPECT_FALSE(settings.importNormals);
    EXPECT_FALSE(settings.importUvs);
    EXPECT_FALSE(settings.importMaterials);
    EXPECT_FALSE(settings.importAnimations);
    EXPECT_TRUE(settings.importLights);
    EXPECT_EQ(settings.lodGroup, "High");
    EXPECT_TRUE(settings.importMeshLODs);
    EXPECT_EQ(settings.minLOD, 1u);
    EXPECT_EQ(settings.maxLOD, 3u);
    EXPECT_FALSE(settings.autoComputeLODScreenSize);
    EXPECT_FALSE(settings.generateHlodProxies);
}

TEST(ModelImporterSceneSettingsTests, DefaultsMatchTheReflectedFieldDefaults)
{
    const A::ModelImporter importer;
    const auto settings = importer.ToSceneImportSettings();

    EXPECT_DOUBLE_EQ(settings.globalScale, 1.0);
    EXPECT_EQ(settings.hierarchyPolicy, "preserve");
    EXPECT_TRUE(settings.importNormals);
    EXPECT_TRUE(settings.importUvs);
    EXPECT_TRUE(settings.importMaterials);
    EXPECT_FALSE(settings.importCameras);
    EXPECT_FALSE(settings.importLights);
    EXPECT_TRUE(settings.ignoreFbxTexturedNeutralDiffuseTint);
    EXPECT_EQ(settings.lodGroup, "None");
    EXPECT_FALSE(settings.importMeshLODs);
    EXPECT_EQ(settings.minLOD, 0u);
    EXPECT_EQ(settings.maxLOD, 0u);
    EXPECT_TRUE(settings.autoComputeLODScreenSize);
    EXPECT_TRUE(settings.generateHlodProxies);
}

TEST(ModelImporterSceneSettingsTests, ImporterFieldsAreTheSettingsSource)
{
    // The importer object owns the parameters; `.meta` is only its persisted
    // snapshot, so scene settings derive from the reflected fields.
    A::ModelImporter importer;
    importer.modelScale = 1.5;

    const auto resolved = importer.ToSceneImportSettings();
    EXPECT_DOUBLE_EQ(resolved.globalScale, 1.5);
}

TEST(ModelImporterSceneSettingsTests, MetaSettingsDeriveSceneSettings)
{
    // The persisted `.meta` map still derives the same scene settings through
    // the settings codec.
    const std::map<std::string, std::string> serialized {{"MODEL_GLOBAL_SCALE", "9.0"}};
    const auto resolved = A::ToSceneImportSettings(A::ModelImporterSettingsFromSerialized(serialized));
    EXPECT_DOUBLE_EQ(resolved.globalScale, 9.0);
}
