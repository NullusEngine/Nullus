#include <gtest/gtest.h>
#include "Plugins/ApplicationPlugins.h"
#include "Core/Assets/AssetMeta.h"
#include "Core/Assets/ImportedAssetDB.h"
#include "Core/Assets/ContentHash.h"
#include "Cook/CookTypes.h"
#include "Cook/PluginImporterAdapter.h"
#include "Build/PluginBuildProcessorAdapter.h"
#include "Inspector/InspectorTypes.h"
#include "Inspector/InspectorRegistry.h"
#include "UI/Text/UILocalizationTable.h"
#include "Project/Editor/Plugins/PluginInspectorAdapter.h"
#include "Project/Editor/Assets/AssetDatabase.h"
#include "Guid.h"
#include <fstream>

namespace
{
std::string Diagnostics(std::span<const NLS::Editor::EditorAssetRoot> databaseRoots)
{
    std::string text;
    for (const auto& entry : NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        text += entry.code + ": " + entry.message + "\n";
    return text;
}
struct ToolsProject
{
    std::filesystem::path root=std::filesystem::temp_directory_path()/("NullusAdapters-"+NLS::Guid::New().ToString());
    std::filesystem::path package=root/"Plugins/Tools";
    std::filesystem::path source=root/"Assets/PluginGreeting.nullusloc";
    std::unique_ptr<NLS::Plugins::ApplicationPlugins> application;
    ToolsProject()
    {
        std::filesystem::create_directories(package/"Binaries"); std::filesystem::create_directories(root/"Packages"); std::filesystem::create_directories(root/"Assets");
        std::filesystem::copy_file(std::filesystem::path(NLS_PLUGIN_REPO)/"Examples/Plugins/AssetTools/plugin.json",package/"plugin.json");
        std::filesystem::copy_file(NLS_TEST_ASSET_TOOLS_PATH,package/"Binaries"/std::filesystem::path(NLS_TEST_ASSET_TOOLS_PATH).filename());
        std::ofstream(root/"Packages/plugins.json") << R"({"schemaVersion":1,"enabled":{"org.nullus.sample.assettools":true}})";
        std::ofstream(source) << "greeting=Hello\n";
        Start();
        NLS::Core::AdvanceHostPhase(NLS::Core::LoadingPhase::PreEngine);
    }
    void Start()
    { application=std::make_unique<NLS::Plugins::ApplicationPlugins>(NLS::Core::HostKind::Editor,root); }
    ~ToolsProject() { application.reset(); std::error_code ignored; std::filesystem::remove_all(root,ignored); }
    NLS::Cook::CookOptions Options() const
    {
        NLS::Cook::CookOptions options; options.projectRoot=root; options.assetsRoot=root/"Assets";
        options.artifactDatabasePath=root/"Library/ArtifactDB"; options.target.artifactPlatform="win64-dx12"; return options;
    }
};
}
TEST(PluginSubsystemAdapters, ActualDllImporterPublishesCachesInvalidatesAndLoadsNativeLocalization)
{
    using namespace NLS::Core;
    ToolsProject project;
    auto meta=AssetMeta::CreateForAsset(project.source); const auto id=meta.id;
    ASSERT_EQ(meta.assetType,AssetType::LocalizationTable); EXPECT_EQ(meta.importerId,"plugin:org.nullus.sample.assettools.localization");
    ASSERT_TRUE(meta.Save(GetAssetMetaPath(project.source)));
    const auto cook=[&] { return NLS::Cook::AssetCompiler::CookProject(project.Options()); };
    const auto first=cook(); ASSERT_TRUE(first.Succeeded()) << first.FormatSummary(); ASSERT_EQ(first.cooked,1u);
    const auto path=project.root/std::filesystem::u8path(first.assets[0].artifactPath);
    auto table=NLS::UI::UILocalizationTable::LoadFromArtifactFile(path);
    ASSERT_TRUE(table); ASSERT_NE(table->Lookup("greeting"),nullptr);
    EXPECT_EQ(*table->Lookup("greeting"),"Hello");
    const auto cached=cook(); ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary(); EXPECT_EQ(cached.skipped,1u);
    std::ofstream(project.source) << "greeting=Updated\n";
    const auto changed=cook(); ASSERT_TRUE(changed.Succeeded()) << changed.FormatSummary(); EXPECT_EQ(changed.cooked,1u); EXPECT_NE(changed.assets[0].artifactPath,first.assets[0].artifactPath);
    meta.settings["LOCALE"]="fr"; ASSERT_TRUE(meta.Save(GetAssetMetaPath(project.source)));
    const auto configured=cook(); ASSERT_TRUE(configured.Succeeded()) << configured.FormatSummary(); EXPECT_EQ(configured.cooked,1u);
    table=NLS::UI::UILocalizationTable::LoadFromArtifactFile(project.root/std::filesystem::u8path(configured.assets[0].artifactPath));
    ASSERT_TRUE(table); EXPECT_EQ(table->GetLocale(),"fr");
    project.application.reset();
    auto manifest=nlohmann::json::parse(std::ifstream(project.package/"plugin.json")); manifest["version"]="1.0.1";
    std::ofstream(project.package/"plugin.json") << manifest.dump(2); project.Start();
    const auto upgraded=cook(); ASSERT_TRUE(upgraded.Succeeded()) << upgraded.FormatSummary(); EXPECT_EQ(upgraded.cooked,1u); EXPECT_NE(upgraded.assets[0].artifactPath,configured.assets[0].artifactPath);
    EXPECT_EQ(AssetMeta::Load(GetAssetMetaPath(project.source))->id,id);
    project.application.reset();
    const auto missing=cook(); EXPECT_FALSE(missing.Succeeded());
    EXPECT_TRUE(std::filesystem::is_regular_file(path)); // Failure retains the last successfully published immutable blobs.
}
TEST(PluginSubsystemAdapters, EditorAssetDatabaseUsesPluginProducerAndChecksItsRealArtifacts)
{
    ToolsProject project;
    const auto meta=NLS::Core::AssetMeta::CreateForAsset(project.source);
    ASSERT_TRUE(meta.Save(NLS::Core::GetAssetMetaPath(project.source)));
    NLS::Editor::EditorAssetRoot assets; assets.path=project.root/"Assets"; assets.mountPath="Assets"; assets.libraryPath=project.root/"Library";
    const auto databaseRoots = std::vector<NLS::Editor::EditorAssetRoot>{assets};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/PluginGreeting.nullusloc", databaseRoots)) << Diagnostics(databaseRoots);
    const auto first = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/PluginGreeting.nullusloc", databaseRoots);
    ASSERT_TRUE(first); EXPECT_EQ(first->importerId,"plugin:org.nullus.sample.assettools.localization");
    ASSERT_NE(first->FindPrimaryArtifact(),nullptr);
    auto table = NLS::UI::UILocalizationTable::LoadFromArtifactFile(NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath("Assets/PluginGreeting.nullusloc", {}, databaseRoots));
    ASSERT_TRUE(table); EXPECT_EQ(*table->Lookup("greeting"),"Hello");
    auto options=project.Options(); options.target.artifactPlatform="editor"; options.target.graphicsBackend="editor"; options.target.shaderTarget="editor";
    NLS::Core::ImportedAssetDB snapshot;
    snapshot.UpsertManifest(*first,"Assets/PluginGreeting.nullusloc",NLS::Core::ArtifactRecordStatus::UpToDate);
    const auto probe=NLS::Cook::TryCookPluginAsset(options,project.source,meta,snapshot,true);
    EXPECT_TRUE(probe && probe->succeeded) << (probe ? probe->error : "producer absent");
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/PluginGreeting.nullusloc", false, databaseRoots));
    std::ofstream(project.source) << "greeting=Editor updated\n";
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/PluginGreeting.nullusloc", false, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/PluginGreeting.nullusloc", databaseRoots));
    const auto changed = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/PluginGreeting.nullusloc", databaseRoots);
    ASSERT_TRUE(changed); EXPECT_NE(changed->FindPrimaryArtifact()->artifactPath,first->FindPrimaryArtifact()->artifactPath);
    table = NLS::UI::UILocalizationTable::LoadFromArtifactFile(NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath("Assets/PluginGreeting.nullusloc", {}, databaseRoots));
    ASSERT_TRUE(table); ASSERT_NE(table->Lookup("greeting"),nullptr); EXPECT_EQ(*table->Lookup("greeting"),"Editor updated");
    project.application.reset();
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/PluginGreeting.nullusloc", false, databaseRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ImportAsset("Assets/PluginGreeting.nullusloc", databaseRoots));
}
TEST(PluginSubsystemAdapters, EditorImportsReadOnlyMountedSourceWithoutWritingMeta)
{
    ToolsProject project; project.application.reset();
    const auto content=project.package/"Content"; std::filesystem::create_directories(content);
    const auto source=content/"Mounted.nullusloc"; std::ofstream(source) << "greeting=Mounted\n";
    auto manifest=nlohmann::json::parse(std::ifstream(project.package/"plugin.json"));
    manifest["content"]=nlohmann::json::array({{{"name","data"},{"path","Content"}}});
    std::ofstream(project.package/"plugin.json") << manifest.dump(2); project.Start();
    const auto& mount=project.application->Manager().ContentRoots().roots.at(0);
    NLS::Editor::EditorAssetRoot root; root.path=mount.physicalPath; root.readOnly=true;
    root.mountPath=mount.logicalPath.lexically_relative(project.root); root.libraryPath=mount.libraryPath; root.identityNamespace=mount.identityNamespace;
    const auto databaseRoots = std::vector<NLS::Editor::EditorAssetRoot>{root};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto path = (root.mountPath / "Mounted.nullusloc").generic_string();
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset(path, databaseRoots)) << Diagnostics(databaseRoots);
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(path, false, databaseRoots));
    const auto artifactFile = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(path, {}, databaseRoots);
    ASSERT_FALSE(artifactFile.empty()) << NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(path, databaseRoots)->FindPrimaryArtifact()->artifactPath;
    std::vector<NLS::UI::UILocalizationDiagnostic> diagnostics;
    const auto table=NLS::UI::UILocalizationTable::LoadFromArtifactFile(artifactFile,&diagnostics);
    ASSERT_TRUE(table) << artifactFile << " " << (diagnostics.empty() ? "" : diagnostics.front().message);
    ASSERT_NE(table->Lookup("greeting"),nullptr); EXPECT_EQ(*table->Lookup("greeting"),"Mounted");
    EXPECT_FALSE(std::filesystem::exists(NLS::Core::GetAssetMetaPath(source)));
    const auto first = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(path, databaseRoots);
    ASSERT_TRUE(first);
    std::ofstream(source) << "greeting=Mounted update\n";
    EXPECT_FALSE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(path, false, databaseRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset(path, databaseRoots));
    EXPECT_EQ(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(path, databaseRoots)->sourceAssetId, first->sourceAssetId);
    const auto updated = NLS::UI::UILocalizationTable::LoadFromArtifactFile(NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(path, {}, databaseRoots));
    ASSERT_TRUE(updated); ASSERT_NE(updated->Lookup("greeting"),nullptr); EXPECT_EQ(*updated->Lookup("greeting"),"Mounted update");
}
TEST(PluginSubsystemAdapters, ActualDllBuildProcessorAddsKeepRulesAndStagedOutput)
{
    ToolsProject project;
    NLS::Build::PluginBuildInputs inputs(project.root,"Windows");
    NLS::Build::BuildContext context; context.projectRoot=project.root; context.stagingRoot=project.root/"Stage";
    context.product.productName="Adapter Test"; std::filesystem::create_directories(context.stagingRoot);
    NLS::Build::BuildReport report; NLS::Build::PluginBuildProcessorAdapter processors;
    processors.Run("pre-freeze",context,inputs,report);
    EXPECT_NE(std::find(context.profile.keepAssetPaths.begin(),context.profile.keepAssetPaths.end(),"Assets/PluginGreeting.nullusloc"),context.profile.keepAssetPaths.end());
    EXPECT_FALSE(processors.Fingerprint().empty());
    auto meta=NLS::Core::AssetMeta::CreateForAsset(project.source); ASSERT_TRUE(meta.Save(NLS::Core::GetAssetMetaPath(project.source)));
    const auto scene = project.root / "Assets/Main.scene";
    std::filesystem::copy_file(std::filesystem::path(NLS_PLUGIN_REPO) / "Tests/Fixtures/ObjectGraph/simple_scene.objectgraph.json", scene);
    const auto sceneMeta = NLS::Core::AssetMeta::CreateForAsset(scene);
    ASSERT_TRUE(sceneMeta.Save(NLS::Core::GetAssetMetaPath(scene)));
    const auto cooked = NLS::Cook::AssetCompiler::CookProject(project.Options());
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    context.profile.startScene="Main.scene"; context.profile.target.artifactPlatform="win64-dx12";
    NLS::Build::DependencyCollectionResult collected;
    EXPECT_TRUE(NLS::Build::BuildDependencyCollector::Collect(project.root,project.root/"Assets",context.profile,
        project.Options().artifactDatabasePath,collected,report)) << report.FormatSummary();
    EXPECT_TRUE(std::any_of(collected.manifest.entries.begin(), collected.manifest.entries.end(), [&](const auto& entry)
                            { return entry.assetId == meta.id && entry.artifactType == NLS::Core::ArtifactType::LocalizationTable; }));
    EXPECT_TRUE(std::any_of(collected.manifest.roots.begin(), collected.manifest.roots.end(), [&](const auto& entry)
                            { return entry.assetId == sceneMeta.id; }));
    processors.Run("post-assemble",context,inputs,report);
    const auto file=context.stagingRoot/"BuildExtensions/org.nullus.sample.assettools.build/build-stamp.txt";
    ASSERT_TRUE(std::filesystem::is_regular_file(file)); std::ifstream input(file); const std::string text((std::istreambuf_iterator<char>(input)),{});
    EXPECT_NE(text.find("Adapter Test"),std::string::npos);
}
TEST(PluginSubsystemAdapters, InspectorUsesExistingRegistryPreviewAndRejectsCachedCallbacksAfterRevocation)
{
    using namespace NLS::Editor;
    ToolsProject project;
    auto& requests=NLS::Core::ServiceLocator::Get<NLS::Core::ExtensionRequests>();
    PluginInspectorAdapter adapter(requests); adapter.Sync(); ASSERT_TRUE(adapter.Diagnostics().empty());
    PropertyNode property; property.kind=InspectorPropertyKind::Float;
    property.path=PropertyPath("value"); property.displayName="Value"; property.metadata.customDrawer="NullusPluginScalar";
    auto drawer=InspectorRegistry::Get().ResolvePropertyDrawer(property); ASSERT_TRUE(drawer); EXPECT_EQ(drawer->identifier,"plugin:org.nullus.sample.assettools.scalar");
    NLS::meta::Variant value(1.0f); const std::string widget="plugin-test";
    InspectorPropertyDrawerContext context{property,value,widget};
    bool preview=false; context.preview=[&](NLS::meta::Variant proposed,std::string) { value=std::move(proposed); preview=true; return true; };
    const auto description=requests.Descriptions("editor.inspector").at(0);
    EXPECT_TRUE(ApplyPluginInspectorValue(requests,description,17.26,context));
EXPECT_TRUE(preview); EXPECT_FLOAT_EQ(value.GetValue<float>(),17.5f);
    context.readOnly=true; preview=false; EXPECT_FALSE(ApplyPluginInspectorValue(requests,description,2,context)); EXPECT_FALSE(preview);
    project.application->Manager().Close();
    EXPECT_FALSE(drawer->draw(context)); // Stops before accessing ImGui or any old project state.
}
