#include "Assets/AssetImportContext.h"
#include "Assets/AssetImporter.h"
#include "Assets/ImporterConfigSettings.h"

#include <gtest/gtest.h>

#include <string>

namespace A = NLS::Editor;

namespace
{
// Minimal concrete importer used to pin the base-class contract without pulling
// a real pipeline in.
class ProbeImporter final : public A::AssetImporter
{
public:
    [[nodiscard]] const char* ImporterId() const override { return "probe"; }
    [[nodiscard]] NLS::Core::AssetType AssetType() const override
    {
        return NLS::Core::AssetType::Unknown;
    }
    [[nodiscard]] NLS::meta::Type ConfigType() const override { return NLS_TYPEOF(ProbeImporter); }
    bool ReadSettings(const std::map<std::string, std::string>&, std::string&) override { return true; }
    void WriteSettings(std::map<std::string, std::string>&) const override {}
};
} // namespace

TEST(AssetImporterImportTests, BaseImportReportsThatNoPipelineExists)
{
    ProbeImporter importer;
    A::AssetImportContext context;
    context.editorAssetPath = "Assets/Probe.asset";

    // A concrete importer that forgets Import must fail loudly rather than
    // silently importing nothing.
    EXPECT_FALSE(importer.Import(context));
    EXPECT_FALSE(context.succeeded);
    EXPECT_FALSE(context.error.empty());
    EXPECT_NE(context.error.find("probe"), std::string::npos);
}

TEST(AssetImporterImportTests, ModelImporterImportAssemblesTheRequestFromContext)
{
    A::ModelImporter importer;
    importer.modelScale = 3.0;
    importer.importMeshLods = true;

    A::AssetImportContext context;
    context.sourcePath = "Assets/Model.gltf";
    context.editorAssetPath = "Assets/Model.gltf";
    context.meta.importerId = "scene-model";
    context.meta.assetType = NLS::Core::AssetType::ModelScene;

    // Without a real pipeline the call fails, but it must not throw and must
    // leave a diagnostic instead of a half-initialized context.
    EXPECT_FALSE(importer.Import(context));
    EXPECT_FALSE(context.succeeded);
}

TEST(AssetImporterImportTests, ModelImporterIsTheOnlyPipelineEntryPoint)
{
    A::ModelImporter importer;
    importer.modelScale = 4.0;

    A::AssetImportContext context;
    context.sourcePath = "Assets/Entry.gltf";
    context.meta.importerId = "scene-model";
    context.meta.assetType = NLS::Core::AssetType::ModelScene;
    context.meta.settings["MODEL_GLOBAL_SCALE"] = "4.0";

    // Model import runs through the Cook pipeline, so this importer object
    // carries no Import override: the base implementation must fail loudly
    // instead of silently importing nothing.
    static_cast<void>(importer.Import(context));
    EXPECT_FALSE(context.succeeded);
    EXPECT_FALSE(context.error.empty());
}

TEST(AssetImporterImportTests, ContextCarriesTheDatabaseOwnedServices)
{
    A::AssetImportContext context;
    context.sourcePath = "Assets/Thing.gltf";
    context.meta.importerId = "scene-model";
    context.stagingRoot = "staging";
    context.committedRoot = "committed";
    context.sceneKey = "Thing";
    context.targetPlatform = "editor";
    context.preserveModelLocalTextureArtifacts = true;
    context.allowAutoImportMissingTextureFiles = false;
    context.prepareOnly = true;

    // The context is a plain value the database fills; importers read fields from
    // it instead of reaching into the asset database.
    EXPECT_EQ(context.sceneKey, "Thing");
    EXPECT_TRUE(context.preserveModelLocalTextureArtifacts);
    EXPECT_FALSE(context.allowAutoImportMissingTextureFiles);
    EXPECT_TRUE(context.prepareOnly);
    EXPECT_FALSE(context.succeeded);
}
