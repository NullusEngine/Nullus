#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include "Assets/AssetMeta.h"
#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/SerializedFile.h"
#include "Assets/ContentSource.h"
#include "Assets/NpakArchive.h"
#include "Assets/AssetImporterFacade.h"
#include "Assets/AssetDatabase.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Assets/DistanceFieldSceneBuild.h"
#include "Project/Editor/Assets/DistanceFieldBuildService.h"
#include "Project/Editor/Core/Context.h"
#include "Inspector/AssetTargetAdapter.h"
#include "Inspector/AssetImporterEditing.h"
#include "Inspector/ImporterDraftStore.h"
#include "Serialization/ImporterDraftSerializedBackend.h"
#include "Serialization/SerializedObject.h"
#include "Undo/EditorUndoService.h"
#include "ServiceLocator.h"
#include "Rendering/Assets/DistanceFieldBuildService.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "SceneSystem/Scene.h"
#include "GameObject.h"
#include "CookTypes.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Rendering/Assets/DistanceFieldArtifact.h"
#include "Rendering/Assets/DistanceFieldBuilder.h"
#include "Tests/Support/CompiledShaderTestFixture.h"


// These types live in NLS::Editor; this file is in NLS::Tests and names them unqualified.
using namespace NLS::Editor;
namespace
{
namespace assets = NLS::Core;
namespace df = NLS::Render;
struct Fixture
{
    std::filesystem::path root, source, artifacts, database;
    assets::AssetMeta meta;
    explicit Fixture(const char* name)
    {
        root = std::filesystem::temp_directory_path() / (std::string(name) + "-" + NLS::Guid::New().ToString());
        source = root / "Assets/Cube.obj";
        artifacts = root / "Library/Artifacts";
        database = root / "Library/ArtifactDB";
        std::filesystem::create_directories(source.parent_path());
        std::ofstream file(source);
        file << "v -1 -1 -1\nv 1 -1 -1\nv -1 1 -1\nv 1 1 -1\nv -1 -1 1\nv 1 -1 1\nv -1 1 1\nv 1 1 1\n"
                "f 1 3 4 2\nf 5 6 8 7\nf 1 5 7 3\nf 2 4 8 6\nf 1 2 6 5\nf 3 7 8 4\n";
        file.close();
        meta = assets::AssetMeta::CreateForAsset(source);
        meta.settings["DISTANCE_FIELD_GENERATION"] = "enabled";
        meta.settings["DISTANCE_FIELD_RESOLUTION_SCALE"] = "0.125";
        meta.Save(source.string() + ".meta");
    }
    ~Fixture()
    {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }

    auto PrepareEditorRoots() const
    {
        auto roots = NLS::Editor::MakeProjectEditorAssetRoots(root);
        if (NLS::Tests::HasExecutableShaderCompilerForTests())
        {
            std::string error;
            EXPECT_TRUE(NLS::Editor::AssetDatabase::Refresh(roots) && NLS::Tests::InstallCompiledShaderTestFixture(root, roots, error)) << error;
        }
        return roots;
    }

    NLS::Cook::CookOptions Options() const
    {
        NLS::Cook::CookOptions options;
        options.projectRoot = root;
        options.assetsRoot = root / "Assets";
        options.artifactDatabasePath = database;
        options.artifactRoot = artifacts;
        options.stagingRoot = root / "Library/Staging";
        options.target.artifactPlatform = "win64-dx12";
        return options;
    }
    std::optional<assets::ArtifactManifest> Manifest() const
    {
        assets::ImportedAssetDB db;
        if (!db.Load(database))
            return {};
        return db.BuildManifestForSource(meta.id, "win64-dx12");
    }
    std::filesystem::path Resolve(const std::string& path) const
    {
        if (std::filesystem::path(path).is_absolute())
            return path;
        if (std::filesystem::is_regular_file(root / path))
            return root / path;
        return artifacts / path;
    }
};
    const assets::ImportedArtifact* MainField(const assets::ArtifactManifest& manifest)
    {
        for(const auto& artifact:manifest.subAssets)
            if (artifact.artifactType == assets::ArtifactType::MeshDistanceField && artifact.loaderId == "mesh-distance-field")
                return &artifact;
        return nullptr;
    }
}

TEST(DistanceFieldIntegrationTests, EditorAndCookUseTheSameFieldBuilder)
{
    Fixture fixture("parity");
    const auto cooked=NLS::Cook::AssetCompiler::CookAssets(fixture.Options(),{fixture.source});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    const auto manifest=fixture.Manifest(); ASSERT_TRUE(manifest);
    const auto* field=MainField(*manifest); ASSERT_TRUE(field);
    const auto expected=df::LoadDistanceFieldArtifact(fixture.Resolve(field->artifactPath)); ASSERT_TRUE(expected);
    // The editor import path (Facade -> Cook) must publish the same field:
    // import through the facade and compare the published artifact.
    const auto roots = fixture.PrepareEditorRoots();
    NLS::Editor::AssetImporterFacade importer(roots);
    ASSERT_TRUE(importer.SaveAndReimport("Assets/Cube.obj"));
    const auto databaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto editorManifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", databaseRoots);
    ASSERT_TRUE(editorManifest);
    const auto* editorField=MainField(*editorManifest);
    ASSERT_TRUE(editorField);
    const auto actual = df::LoadDistanceFieldArtifact(
        NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath("Assets/Cube.obj", editorField->subAssetKey, databaseRoots));
    ASSERT_TRUE(actual);
    EXPECT_EQ(actual->buildIdentity,expected->buildIdentity);
    EXPECT_EQ(actual->mips[2].bricks,expected->mips[2].bricks);
}

TEST(DistanceFieldIntegrationTests, RestoresOpaqueSectionsAndSkinnedExclusionsFromPublishedMeshes)
{
    df::ImportedScene scene;
    scene.materials.resize(2);
    scene.materials[0].alphaMode = "BLEND";
    auto& node = scene.nodes.emplace_back();
    node.meshKey = "skinned";
    node.skinKey = "skin";
    std::map<std::string, df::MeshArtifactData> meshes;
    auto& mesh = meshes["mesh:mixed"];
    mesh.vertices.resize(4);
    mesh.vertices[1].position[0] = 1.f;
    mesh.vertices[2].position[1] = 1.f;
    mesh.vertices[3].position[2] = 1.f;
    mesh.indices = {0, 1, 2, 0, 2, 3};
    mesh.subMeshes = {{0, 3, 0, 0}, {3, 3, 1, 1}};
    meshes.emplace("mesh:skinned", mesh);
    const auto input = df::DescribeDistanceFieldSource(scene, meshes);
    std::vector<assets::ArtifactPayload> payloads;
    for (const auto& [key, data] : meshes)
    {
        auto& payload = payloads.emplace_back();
        payload.artifactType = assets::ArtifactType::Mesh;
        payload.subAssetKey = key;
    }
    df::RecordDistanceFieldSections(input, payloads);
    assets::ArtifactManifest manifest;
    for (const auto& payload : payloads)
    {
        auto& entry = manifest.subAssets.emplace_back();
        entry.artifactType = payload.artifactType;
        entry.subAssetKey = payload.subAssetKey;
        entry.dependencies.emplace(payload.dependencies.begin(), payload.dependencies.end());
    }
    auto& proxy = manifest.subAssets.emplace_back();
    proxy.artifactType = assets::ArtifactType::Mesh;
    proxy.loaderId = "hlod-proxy";
    auto restored = df::RecoverDistanceFieldSource(manifest, meshes);
    ASSERT_TRUE(restored);
    ASSERT_EQ(restored->meshes.size(), 2u);
    EXPECT_EQ(restored->identity, input.identity);
    const auto& mixed = restored->meshes.front();
    EXPECT_TRUE(mixed.participates);
    EXPECT_EQ(mixed.sections, (std::vector<uint32_t>{1u}));
    auto opaque = mesh;
    opaque.indices = {0, 2, 3};
    EXPECT_EQ(mixed.geometryIdentity, df::ComputeDistanceFieldGeometryIdentity({&opaque, 1}));
    EXPECT_FALSE(restored->meshes.back().participates);
    auto& records = *manifest.subAssets.front().dependencies;
    ASSERT_EQ(records.size(), 1u);
    records.push_back(records.front());
    EXPECT_FALSE(df::RecoverDistanceFieldSource(manifest, meshes));
    records.pop_back();
    for (const auto* invalid : {"[true,[1,1]]", "[true,[2]]", "[false,[1]]", "[true,[0.5]]", "[true,[4294967296]]", "invalid"})
    {
        auto selection = std::string(invalid);
        if (selection.ends_with(']'))
            selection.replace(selection.size() - 1, 1, R"(,"mesh:mixed",[]])");
        records.front().hashOrVersion = selection;
        EXPECT_FALSE(df::RecoverDistanceFieldSource(manifest, meshes)) << invalid;
    }
    records.clear();
    EXPECT_FALSE(df::RecoverDistanceFieldSource(manifest, meshes));
}

TEST(DistanceFieldIntegrationTests, SharedMeshMasksSurviveReconstructionAndRuntimeRegistration)
{
    Fixture fixture("instance-mask");
    df::ImportedScene scene;
    scene.materials.push_back({"solid", "Opaque"});
    scene.materials.push_back({"glass", "Glass"});
    scene.materials.back().alphaMode = "BLEND";
    const std::string name = "frame/primitive/7";
    for (const auto* id : {"left", "right", "hidden"})
    {
        auto& node = scene.nodes.emplace_back();
        node.meshKey = name;
        node.sourceKey = id;
        node.materialBindings = {"glass", id == std::string("hidden") ? "glass" : "solid"};
    }
    const auto key = "mesh:" + name;
    std::map<std::string, df::MeshArtifactData> meshes;
    auto& mesh = meshes[key];
    mesh.vertices.resize(4);
    mesh.vertices[1].position[0] = 1;
    mesh.vertices[2].position[1] = 1;
    mesh.vertices[3].position[2] = 1;
    mesh.indices = {0, 1, 2, 0, 2, 3};
    mesh.subMeshes = {{0, 3, 0, 0}, {3, 3, 1, 1}};
    const auto input = df::DescribeDistanceFieldSource(scene, meshes);
    EXPECT_TRUE(input.groups.empty());
    ASSERT_EQ(input.meshes.size(), 3u);
    const auto& variant = input.meshes.back();
    EXPECT_EQ(variant.nodes, (std::vector<std::string>{"left", "right"}));
    EXPECT_EQ(variant.sections, (std::vector<uint32_t>{1}));
    EXPECT_NE(variant.geometryIdentity, input.meshes.front().geometryIdentity);
    std::vector<assets::ArtifactPayload> payloads(1);
    payloads[0].artifactType = assets::ArtifactType::Mesh;
    payloads[0].subAssetKey = key;
    df::RecordDistanceFieldSections(input, payloads);
    assets::ArtifactManifest manifest;
    manifest.sourceAssetId = fixture.meta.id;
    const auto path = (fixture.root / "mesh").generic_string();
    manifest.subAssets.push_back({fixture.meta.id, key, assets::ArtifactType::Mesh, "mesh", "editor", path});
    manifest.subAssets.front().dependencies.emplace(payloads.front().dependencies.begin(), payloads.front().dependencies.end());
    const auto restored = df::RecoverDistanceFieldSource(manifest, meshes);
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->identity, input.identity);
    const auto bytes = df::SerializeDistanceFieldSource(*restored);
    const auto file = fixture.root / "source";
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    manifest.subAssets.push_back({fixture.meta.id, df::DistanceFieldSourceKey, assets::ArtifactType::MeshDistanceFieldSource, "mesh-distance-field-source", "editor", file.generic_string()});
    const auto field = (fixture.root / "right-field").generic_string();
    manifest.subAssets.push_back({fixture.meta.id, df::DistanceFieldSubAssetKey(variant.key), assets::ArtifactType::MeshDistanceField, "mesh-distance-field", "editor", field});
    df::RegisterDistanceFieldManifest(manifest);
    const auto runtime = df::FindMeshDistanceFieldSource(path);
    ASSERT_TRUE(runtime);
    EXPECT_EQ(runtime->instancePaths.at("left"), field);
    EXPECT_EQ(runtime->instancePaths.at("right"), field);
    EXPECT_TRUE(runtime->instancePaths.at("hidden").empty());
    manifest.subAssets.clear();
    df::RegisterDistanceFieldManifest(manifest);
    EXPECT_FALSE(df::FindMeshDistanceFieldSource(field));
}

TEST(DistanceFieldIntegrationTests, ProjectSettingInvalidatesCookAndFailedBakePreservesPublishedData)
{
    Fixture fixture("cache");
    fixture.meta.settings["DISTANCE_FIELD_GENERATION"]="inherit"; ASSERT_TRUE(fixture.meta.Save(fixture.source.string()+".meta"));
    { std::ofstream project(fixture.root/"Test.nullus"); project << "generate_mesh_distance_fields=false\n"; }
    auto options=fixture.Options();
    ASSERT_TRUE(NLS::Cook::AssetCompiler::CookAssets(options,{fixture.source}).Succeeded());
    auto before=fixture.Manifest(); ASSERT_TRUE(before); EXPECT_FALSE(MainField(*before));
    EXPECT_EQ(NLS::Cook::AssetCompiler::CookAssets(options,{fixture.source}).skipped,1u);
    { std::ofstream project(fixture.root/"Test.nullus"); project << "generate_mesh_distance_fields=true\n"; }
    const auto enabled=NLS::Cook::AssetCompiler::CookAssets(options,{fixture.source});
    ASSERT_TRUE(enabled.Succeeded()) << enabled.FormatSummary(); EXPECT_EQ(enabled.cooked,1u);
    auto published=fixture.Manifest(); ASSERT_TRUE(published); ASSERT_TRUE(MainField(*published));
    const auto oldHash=MainField(*published)->contentHash;
    fixture.meta.settings["DISTANCE_FIELD_RESOLUTION_SCALE"]="nan"; ASSERT_TRUE(fixture.meta.Save(fixture.source.string()+".meta"));
    const auto failed=NLS::Cook::AssetCompiler::CookAssets(options,{fixture.source});
    EXPECT_FALSE(failed.Succeeded());
    auto retained=fixture.Manifest(); ASSERT_TRUE(retained); ASSERT_TRUE(MainField(*retained));
    EXPECT_EQ(MainField(*retained)->contentHash,oldHash);
    EXPECT_TRUE(std::filesystem::is_regular_file(fixture.Resolve(MainField(*retained)->artifactPath)));
}

TEST(DistanceFieldIntegrationTests, EditorReimportPreservesNewDistanceFieldSettings)
{
    Fixture fixture("reimport");
    const auto roots = fixture.PrepareEditorRoots();
    NLS::Editor::AssetImporterFacade importer(roots);
    const auto reimport=[&]()
    {
        const bool imported=importer.SaveAndReimport("Assets/Cube.obj");
        for(const auto& diagnostic:importer.GetDiagnostics())
            if(diagnostic.severity==assets::AssetDiagnosticSeverity::Error)
                ADD_FAILURE() << diagnostic.code << ": " << diagnostic.message;
        return imported;
    };
    ASSERT_TRUE(reimport());
    const auto beforeRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(beforeRoots));
    const auto original = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", beforeRoots);
    ASSERT_TRUE(original);
    ASSERT_TRUE(MainField(*original));
    fixture.meta.settings["DISTANCE_FIELD_RESOLUTION_SCALE"]="0.25";
    fixture.meta.settings["DISTANCE_FIELD_TWO_SIDED"]="true";
    ASSERT_TRUE(fixture.meta.Save(fixture.source.string()+".meta"));
    ASSERT_TRUE(reimport());
    const auto persisted=assets::AssetMeta::Load(fixture.source.string()+".meta"); ASSERT_TRUE(persisted);
    EXPECT_EQ(persisted->settings.at("DISTANCE_FIELD_RESOLUTION_SCALE"),"0.25");
    EXPECT_EQ(persisted->settings.at("DISTANCE_FIELD_TWO_SIDED"),"true");
    const auto afterRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(afterRoots));
    const auto updated = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", afterRoots);
    ASSERT_TRUE(updated);
    ASSERT_TRUE(MainField(*updated));
    EXPECT_NE(MainField(*updated)->contentHash,MainField(*original)->contentHash);
}

TEST(DistanceFieldIntegrationTests, SceneBuildResolvesUnloadedInstancesAndBuildsFieldsAfterProjectEnable)
{
    Fixture fixture("scene-build");
    fixture.meta.settings["DISTANCE_FIELD_GENERATION"] = "inherit";
    ASSERT_TRUE(fixture.meta.Save(fixture.source.string() + ".meta"));
    { std::ofstream project(fixture.root / "Test.nullus"); project << "generate_mesh_distance_fields=false\n"; }
    const auto roots = fixture.PrepareEditorRoots();
    NLS::Editor::AssetImporterFacade importer(roots);
    ASSERT_TRUE(importer.SaveAndReimport("Assets/Cube.obj"));
    const auto databaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto before = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", databaseRoots);
    ASSERT_TRUE(before); EXPECT_FALSE(MainField(*before));

    NLS::Engine::Scene scene;
    const auto add = [&](const char* name)
    {
        auto& object = scene.CreateGameObject(name);
        auto* filter = object.AddComponent<NLS::Engine::MeshFilter>();
        object.AddComponent<NLS::Engine::MeshRenderer>();
        filter->SetDeferredMeshObjectIdentifierHint(NLS::Engine::ObjectIdentifier::Asset(
            NLS::Engine::AssetId(fixture.meta.id.GetGuid()), 123, "mesh:Cube"));
        return &object;
    };
    auto* first = add("First");
    auto* second = add("Second");
    EXPECT_EQ(NLS::Editor::CollectSceneDistanceFieldModelAssets(scene, databaseRoots),
              (std::vector<std::string>{"Assets/Cube.obj"}));
    first->GetComponent<NLS::Engine::MeshRenderer>()->SetAffectDistanceField(false);
    second->GetComponent<NLS::Engine::MeshRenderer>()->SetAffectDistanceField(false);
    EXPECT_TRUE(NLS::Editor::CollectSceneDistanceFieldModelAssets(scene, databaseRoots).empty());
    second->GetComponent<NLS::Engine::MeshRenderer>()->SetAffectDistanceField(true);

    { std::ofstream project(fixture.root / "Test.nullus"); project << "generate_mesh_distance_fields=true\n"; }
    const auto paths = NLS::Editor::CollectSceneDistanceFieldModelAssets(scene, databaseRoots);
    ASSERT_EQ(paths.size(), 1u);
    ASSERT_TRUE(importer.SaveAndReimport(paths.front()));
    const auto rebuiltRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(rebuiltRoots));
    const auto after = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(paths.front(), rebuiltRoots);
    ASSERT_TRUE(after); ASSERT_TRUE(MainField(*after));
    for (const auto& artifact : after->subAssets)
        if (artifact.artifactType == assets::ArtifactType::Mesh)
            EXPECT_TRUE(df::FindMeshDistanceFieldSource(
                NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(paths.front(), artifact.subAssetKey, rebuiltRoots).generic_string()));
}

TEST(DistanceFieldIntegrationTests, IndependentBuildReusesPublishedGeometryAndOnlyPatchesDistanceFields)
{
    Fixture fixture("independent");fixture.meta.settings["DISTANCE_FIELD_GENERATION"]="inherit";
    ASSERT_TRUE(fixture.meta.Save(fixture.source.string()+".meta"));
    {std::ofstream project(fixture.root/"Test.nullus");project<<"generate_mesh_distance_fields=false\n";}
    const auto roots = fixture.PrepareEditorRoots();
    NLS::Editor::AssetImporterFacade importer(roots);ASSERT_TRUE(importer.SaveAndReimport("Assets/Cube.obj"));
    const auto beforeRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(beforeRoots));
    const auto original = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", beforeRoots);
    ASSERT_TRUE(original);
    ASSERT_TRUE(original->FindSubAsset(df::DistanceFieldSourceKey));EXPECT_FALSE(MainField(*original));
    std::map<std::string,std::string> originalHashes;
    for(const auto& artifact:original->subAssets)originalHashes[artifact.subAssetKey]=artifact.contentHash;
    {std::ofstream project(fixture.root/"Test.nullus");project<<"generate_mesh_distance_fields=true\n";}
#if defined(NLS_ENABLE_TEST_HOOKS)
    NLS::Editor::ResetAssetDatabaseFullSourceRefreshCountForTesting();
#endif
    NLS::Editor::DistanceFieldBuildRequest request;request.projectRoot=fixture.root;request.assetPath="Assets/Cube.obj";request.mipMask=4;
    const auto coarse=NLS::Editor::DistanceFieldBuildService::Build(request);
    ASSERT_TRUE(coarse.success)<<coarse.error;EXPECT_EQ(coarse.legacySourceReads,0u);EXPECT_EQ(coarse.model.stats.builtMips,1u);
#if defined(NLS_ENABLE_TEST_HOOKS)
    EXPECT_EQ(NLS::Editor::GetAssetDatabaseFullSourceRefreshCountForTesting(),0u);
#endif
    const auto current = [&]()
    {const auto databaseRoots = roots;EXPECT_TRUE(NLS::Editor::AssetDatabase::RefreshKnownSourceAssets(std::array{fixture.source}, databaseRoots));return NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", databaseRoots); };
    auto published=current();ASSERT_TRUE(published);ASSERT_TRUE(MainField(*published));
    for(const auto& [key,hash]:originalHashes){const auto* artifact=published->FindSubAsset(key);ASSERT_TRUE(artifact);EXPECT_EQ(artifact->contentHash,hash);}
    // A source parser would reject this; derived builds use immutable LOD0 artifacts.
    {std::ofstream source(fixture.source);source<<"not a valid model";}
    request.mipMask=7;
    const auto details=NLS::Editor::DistanceFieldBuildService::Build(request);
    ASSERT_TRUE(details.success)<<details.error;EXPECT_EQ(details.legacySourceReads,0u);EXPECT_EQ(details.model.stats.builtMips,2u);
    const auto warm=NLS::Editor::DistanceFieldBuildService::Build(request);
    ASSERT_TRUE(warm.success)<<warm.error;EXPECT_EQ(warm.model.stats.builtMips,0u);EXPECT_EQ(warm.model.meshLoads,0u);
    EXPECT_EQ(warm.model.stats.bvhBuilds,0u);EXPECT_EQ(warm.model.stats.signRays,0u);EXPECT_EQ(warm.publications,0u);
    fixture.meta.settings["DISTANCE_FIELD_RESOLUTION_SCALE"]="0.25";ASSERT_TRUE(fixture.meta.Save(fixture.source.string()+".meta"));
    const auto changed=NLS::Editor::DistanceFieldBuildService::Build(request);
    ASSERT_TRUE(changed.success)<<changed.error;EXPECT_EQ(changed.legacySourceReads,0u);
    published=current();ASSERT_TRUE(published);
    for(const auto& [key,hash]:originalHashes){const auto* artifact=published->FindSubAsset(key);ASSERT_TRUE(artifact);EXPECT_EQ(artifact->contentHash,hash);}
}

TEST(DistanceFieldIntegrationTests, SupersededDistanceFieldSettingsCannotPublishOldResults)
{
    Fixture fixture("obsolete");
    const auto roots = fixture.PrepareEditorRoots();
    NLS::Editor::AssetImporterFacade importer(roots);ASSERT_TRUE(importer.SaveAndReimport("Assets/Cube.obj"));
    const auto databaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto before = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", databaseRoots);
    ASSERT_TRUE(before);
    ASSERT_TRUE(MainField(*before));
    const auto oldHash=MainField(*before)->contentHash;
    fixture.meta.settings["DISTANCE_FIELD_RESOLUTION_SCALE"]="0.25";ASSERT_TRUE(fixture.meta.Save(fixture.source.string()+".meta"));
    NLS::Editor::DistanceFieldBuildRequest request;request.projectRoot=fixture.root;request.assetPath="Assets/Cube.obj";
    bool superseded=false;
    const auto result=NLS::Editor::DistanceFieldBuildService::Build(request,nullptr,[&](const auto&)
    {
        if(!superseded){superseded=true;fixture.meta.settings["DISTANCE_FIELD_RESOLUTION_SCALE"]="0.5";EXPECT_TRUE(fixture.meta.Save(fixture.source.string()+".meta"));}
    });
    EXPECT_FALSE(result.success);EXPECT_TRUE(superseded);
    const auto afterRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(afterRoots));
    const auto unchanged = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", afterRoots);
    ASSERT_TRUE(unchanged);
    ASSERT_TRUE(MainField(*unchanged));
    EXPECT_EQ(MainField(*unchanged)->contentHash,oldHash);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(DistanceFieldIntegrationTests, IncrementalCommitRechecksSettingsAndMigratedSource)
{
    struct ResetHook { ~ResetHook() { assets::SetArtifactDatabaseBeforeCommitForTesting({}); } } resetHook;
    Fixture fixture("incremental-commit");
    const auto roots = fixture.PrepareEditorRoots();
    NLS::Editor::AssetImporterFacade importer(roots);
    ASSERT_TRUE(importer.SaveAndReimport("Assets/Cube.obj"));
    const auto databaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    const auto original = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", databaseRoots);
    ASSERT_TRUE(original);
    const auto* field = MainField(*original);
    const auto* source = original->FindSubAsset(df::DistanceFieldSourceKey);
    ASSERT_TRUE(field);
    ASSERT_TRUE(source);

    const auto readBytes = [&](const std::string& path)
    {
        std::ifstream stream(fixture.Resolve(path), std::ios::binary);
        return std::vector<uint8_t>((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    };
    const auto fieldBytes = readBytes(field->artifactPath);
    const auto sourceBytes = readBytes(source->artifactPath);
    ASSERT_FALSE(fieldBytes.empty());
    ASSERT_FALSE(sourceBytes.empty());
    const std::vector<assets::ArtifactPayload> fieldPatch{{field->subAssetKey, field->artifactType,
        field->loaderId, "Commit validation", "distancefields/commit-validation.ndf", fieldBytes}};
    const std::vector<assets::ArtifactPayload> sourcePatch{{source->subAssetKey, source->artifactType,
        source->loaderId, source->displayName, "distancefields/source-validation.ndfi", sourceBytes}};
    const auto fingerprint = assets::ComputeModelImportSettingsFingerprint(fixture.meta);
    auto settings = fixture.meta.settings;
    settings["__DF_PROJECT_ROOT"] = fixture.root.generic_string();
    settings["__DF_PROJECT_ENABLED"] = "false";
    const auto observer = assets::ObserveArtifactDatabaseCommits(fixture.database);
    const auto revision = observer->load();
    const auto sourceIdentity = df::DistanceFieldSourceManifestIdentity(*original);
    bool hookRan = false;
    assets::SetArtifactDatabaseBeforeCommitForTesting([&]
    {
        hookRan = true;
        auto changed = fixture.meta;
        changed.settings["DISTANCE_FIELD_RESOLUTION_SCALE"] = "0.5";
        EXPECT_TRUE(changed.Save(fixture.source.string() + ".meta"));
    });
    EXPECT_FALSE(NLS::Editor::AssetDatabase::PublishDistanceFieldArtifactPatch("Assets/Cube.obj", sourceIdentity, fingerprint, settings, fieldPatch, {}, nullptr, databaseRoots));
    EXPECT_TRUE(hookRan);
    EXPECT_EQ(observer->load(), revision);
    assets::ImportedAssetDB persisted;
    ASSERT_TRUE(persisted.Load(fixture.database));
    auto retained = persisted.BuildManifestForSource(fixture.meta.id, "editor");
    ASSERT_TRUE(retained);
    ASSERT_TRUE(MainField(*retained));
    EXPECT_EQ(MainField(*retained)->displayName, field->displayName);

    ASSERT_TRUE(fixture.meta.Save(fixture.source.string() + ".meta"));
    auto accepted = NLS::Editor::AssetDatabase::PublishDistanceFieldArtifactPatch("Assets/Cube.obj", sourceIdentity, fingerprint, settings, fieldPatch, {}, nullptr, databaseRoots);
    ASSERT_TRUE(accepted);
    EXPECT_GT(observer->load(), revision);
    const auto acceptedRevision = observer->load();
    hookRan = false;
    assets::SetArtifactDatabaseBeforeCommitForTesting([&]
    {
        hookRan = true;
        std::ofstream changed(fixture.source, std::ios::binary | std::ios::trunc);
        changed << "changed during source metadata migration";
        EXPECT_TRUE(changed.good());
    });
    EXPECT_FALSE(NLS::Editor::AssetDatabase::PublishDistanceFieldArtifactPatch("Assets/Cube.obj",
                                                                               df::DistanceFieldSourceManifestIdentity(*accepted),
                                                                               fingerprint,
                                                                               settings,
                                                                               sourcePatch,
                                                                               {},
                                                                               nullptr,
                                                                               databaseRoots));
    EXPECT_TRUE(hookRan);
    EXPECT_EQ(observer->load(), acceptedRevision);
    ASSERT_TRUE(persisted.Load(fixture.database));
    retained = persisted.BuildManifestForSource(fixture.meta.id, "editor");
    ASSERT_TRUE(retained);
    ASSERT_TRUE(retained->FindSubAsset(df::DistanceFieldSourceKey));
    EXPECT_EQ(retained->FindSubAsset(df::DistanceFieldSourceKey)->contentHash, source->contentHash);
}
#endif

TEST(DistanceFieldIntegrationTests, LegacyMetadataTimestampDoesNotForceAFullModelReimport)
{
    Fixture fixture("legacy-derived");fixture.meta.settings["DISTANCE_FIELD_GENERATION"]="inherit";
    ASSERT_TRUE(fixture.meta.Save(fixture.source.string()+".meta"));
    {std::ofstream project(fixture.root/"Test.nullus");project<<"generate_mesh_distance_fields=false\n";}
    const auto roots = fixture.PrepareEditorRoots();
    NLS::Editor::AssetImporterFacade importer(roots);ASSERT_TRUE(importer.SaveAndReimport("Assets/Cube.obj"));
    const auto databaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    auto legacy = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", databaseRoots);
    ASSERT_TRUE(legacy);
    std::erase_if(legacy->subAssets,[](const auto& a){return a.artifactType==assets::ArtifactType::MeshDistanceFieldSource;});
    const auto metaPath=std::filesystem::path(fixture.source.string()+".meta");
    const auto oldStamp=NLS::Editor::DistanceFieldBuildService::MetadataStamp(metaPath);
    std::erase_if(legacy->dependencies,[](const auto& dependency)
        {return dependency.kind==assets::AssetDependencyKind::PathToGuidMapping && dependency.value=="Assets/Cube.obj.meta";});
    legacy->dependencies.push_back({assets::AssetDependencyKind::PathToGuidMapping,"Assets/Cube.obj.meta",oldStamp});
    assets::ImportedAssetDB oldDatabase;
    ASSERT_TRUE(oldDatabase.Load(fixture.database));
    oldDatabase.UpsertManifest(*legacy,"Assets/Cube.obj",assets::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(oldDatabase.SaveIfUnchanged(fixture.database)) << oldDatabase.GetLastError();
    std::filesystem::last_write_time(metaPath,std::filesystem::last_write_time(metaPath)+std::chrono::seconds(2));
    {std::ofstream project(fixture.root/"Test.nullus");project<<"generate_mesh_distance_fields=true\n";}
    NLS::Editor::DistanceFieldBuildRequest request;request.projectRoot=fixture.root;request.assetPath="Assets/Cube.obj";request.mipMask=4;
    const auto built=NLS::Editor::DistanceFieldBuildService::Build(request);
    ASSERT_TRUE(built.success)<<built.error;EXPECT_EQ(built.legacySourceReads,1u);
    const auto afterRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::RefreshKnownSourceAssets(std::array{fixture.source}, afterRoots));
    const auto published = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", afterRoots);
    ASSERT_TRUE(published);
    ASSERT_TRUE(MainField(*published));
    const auto stamp=std::find_if(published->dependencies.begin(),published->dependencies.end(),[](const auto& d)
        {return d.kind==assets::AssetDependencyKind::PathToGuidMapping && d.value=="Assets/Cube.obj.meta";});
    ASSERT_NE(stamp,published->dependencies.end());EXPECT_EQ(stamp->hashOrVersion,oldStamp);
    const auto warm=NLS::Editor::DistanceFieldBuildService::Build(request);
    ASSERT_TRUE(warm.success)<<warm.error;EXPECT_EQ(warm.legacySourceReads,0u);EXPECT_EQ(warm.model.stats.builtMips,0u);

    // Older manifests used an FNV source hash instead of the shared compiler's SHA-256.
    auto fnvLegacy=*published;
    std::erase_if(fnvLegacy.subAssets,[](const auto& a){return a.artifactType==assets::ArtifactType::MeshDistanceFieldSource;});
    std::ifstream input(fixture.source,std::ios::binary);
    const std::vector<uint8_t> sourceBytes((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
    ASSERT_FALSE(sourceBytes.empty());
    bool updatedHash=false;
    for(auto& dependency:fnvLegacy.dependencies)
        if(dependency.kind==assets::AssetDependencyKind::SourceFileHash && dependency.value=="Assets/Cube.obj")
        {
            dependency.hashOrVersion=assets::ComputeSerializedFilePayloadHash(sourceBytes);
            updatedHash=true;
        }
    ASSERT_TRUE(updatedHash);
    ASSERT_TRUE(oldDatabase.Load(fixture.database));
    oldDatabase.UpsertManifest(fnvLegacy,"Assets/Cube.obj",assets::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(oldDatabase.SaveIfUnchanged(fixture.database)) << oldDatabase.GetLastError();
    const auto fnvBuilt=NLS::Editor::DistanceFieldBuildService::Build(request);
    ASSERT_TRUE(fnvBuilt.success)<<fnvBuilt.error;
    EXPECT_EQ(fnvBuilt.legacySourceReads,1u);
}

TEST(DistanceFieldIntegrationTests, PrefabFreshnessIgnoresDistanceFieldSettingsAndChecksModelSettings)
{
    Fixture fixture("prefab-freshness");
    const auto roots = fixture.PrepareEditorRoots();
    NLS::Editor::AssetImporterFacade importer(roots);
    ASSERT_TRUE(importer.SaveAndReimport("Assets/Cube.obj"));
    const auto databaseRoots = roots;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::RefreshKnownSourceAssets(std::array{fixture.source}, databaseRoots));
    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Cube.obj", databaseRoots);
    ASSERT_TRUE(manifest);
    auto meta = assets::AssetMeta::Load(fixture.source.string() + ".meta");
    ASSERT_TRUE(meta);
    const auto current = [&](const assets::ArtifactManifest& candidate)
    {
        return NLS::Editor::ManifestDependenciesAreCurrentForTesting(
            candidate, *meta, fixture.root, fixture.source);
    };
    ASSERT_TRUE(current(*manifest));
    NLS::Editor::EditorAssetDragDropBridge bridge(fixture.root / "Assets");
    ASSERT_TRUE(bridge.TryLoadImportedPrefabArtifact("Assets/Cube.obj", manifest->primarySubAssetKey));
    meta->settings["DISTANCE_FIELD_RESOLUTION_SCALE"] = "0.5";
    ASSERT_TRUE(meta->Save(fixture.source.string() + ".meta"));
    EXPECT_TRUE(current(*manifest));
    EXPECT_TRUE(bridge.TryLoadImportedPrefabArtifact("Assets/Cube.obj", manifest->primarySubAssetKey));

    auto legacy = *manifest;
    for (auto& dependency : legacy.dependencies)
        if (dependency.kind == assets::AssetDependencyKind::PathToGuidMapping &&
            dependency.value == "Assets/Cube.obj.meta")
            dependency.hashOrVersion = NLS::Editor::DistanceFieldBuildService::MetadataStamp(
                fixture.source.string() + ".meta");
    EXPECT_TRUE(current(legacy));
    meta->settings["GLOBAL_SCALE"] = "2";
    ASSERT_TRUE(meta->Save(fixture.source.string() + ".meta"));
    EXPECT_FALSE(current(*manifest));
    EXPECT_FALSE(bridge.TryLoadImportedPrefabArtifact("Assets/Cube.obj", manifest->primarySubAssetKey));
}

TEST(DistanceFieldIntegrationTests, EditorStartupResolvesFieldsAgainstTheProjectDirectory)
{
    Fixture fixture("startup-field-paths");
    const auto roots = fixture.PrepareEditorRoots();
    NLS::Editor::AssetImporterFacade importer(roots);
    ASSERT_TRUE(importer.SaveAndReimport("Assets/Cube.obj"));
    assets::ImportedAssetDB artifacts;
    ASSERT_TRUE(artifacts.Load(fixture.database));
    const auto manifest = artifacts.BuildManifestForSource(fixture.meta.id, "editor");
    ASSERT_TRUE(manifest);
    // Rebase only the host root so no previously registered absolute source can
    // satisfy the lookup. The current directory stays outside this project.
    const auto movedRoot = fixture.root / "Relocated";
    std::filesystem::create_directories(movedRoot / "Library");
    std::filesystem::copy(fixture.artifacts, movedRoot / "Library/Artifacts",
        std::filesystem::copy_options::recursive);
    std::filesystem::copy(fixture.database, movedRoot / "Library/ArtifactDB",
        std::filesystem::copy_options::recursive);
    const auto startup = NLS::Editor::LoadEditorRuntimeAssetDatabaseForTesting(movedRoot, true);
    ASSERT_TRUE(startup);
    uint32_t fields = 0;
    for (const auto& artifact : manifest->subAssets)
    {
        if (artifact.artifactType != assets::ArtifactType::Mesh) continue;
        const auto source = df::FindMeshDistanceFieldSource((movedRoot / artifact.artifactPath).generic_string());
        ASSERT_TRUE(source);
        EXPECT_TRUE(std::filesystem::path(source->mainPath).is_absolute());
        const auto field = df::LoadDistanceFieldArtifact(source->mainPath);
        ASSERT_TRUE(field) << source->mainPath;
        EXPECT_LT(df::SampleMeshDistanceField(*field, {0, 0, 0}, 2).distance, 0);
        for (uint32_t mip = 0; mip < 2; ++mip)
            EXPECT_TRUE(df::LoadDistanceFieldMip(source->mipPaths[mip]));
        ++fields;
    }
    EXPECT_GT(fields, 0u);
}

TEST(DistanceFieldIntegrationTests, InspectorTracksExternalMetadataWithoutOverwritingLocalChanges)
{
    Fixture fixture("inspector-external");
    const auto target = InspectorTargetHandle::FromAsset(
        InspectorTargetKind::AssetImporter, fixture.source.generic_string(), fixture.meta.id.ToString());
    TestHooks::SeedImporterDraftForTesting(target, fixture.meta.settings);
    struct Cleanup
    {
        InspectorTargetHandle target;
        ~Cleanup() { TestHooks::ClearImporterDraftForTesting(target); }
    } cleanup{target};

    const auto backend = ImporterDraftSerializedBackend::Create();
    const auto initial = backend->GetVersion(target);
    const std::string key = "DISTANCE_FIELD_RESOLUTION_SCALE";
    const auto changeDisk = [&](const std::string& value)
    {
        fixture.meta.settings[key] = value;
        return fixture.meta.Save(assets::GetAssetMetaPath(fixture.source));
    };
    ASSERT_TRUE(changeDisk("0.250"));
    const auto adopted = backend->GetVersion(target);
    EXPECT_NE(initial.dataGeneration, adopted.dataGeneration);
    EXPECT_EQ(adopted, backend->GetVersion(target));
    auto local = ImporterDraftStreamDetail::Read(target).settings;
    ASSERT_EQ(local.at(key), "0.250");
    local[key] = "0.5";
    ASSERT_TRUE(ImporterDraftStreamDetail::Write(target, local));
    const auto edited = backend->GetVersion(target);
    ASSERT_TRUE(changeDisk("0.750"));
    const auto conflict = backend->GetVersion(target);
    EXPECT_NE(edited.dataGeneration, conflict.dataGeneration);
    const auto kept = ImporterDraftStreamDetail::Read(target);
    EXPECT_TRUE(kept.externallyModified);
    EXPECT_EQ(kept.settings.at(key), "0.5");
    EXPECT_EQ(conflict, backend->GetVersion(target));
    ASSERT_TRUE(changeDisk("0.250"));
    EXPECT_NE(conflict.dataGeneration, backend->GetVersion(target).dataGeneration);
    EXPECT_FALSE(ImporterDraftStreamDetail::Read(target).externallyModified);
}

TEST(DistanceFieldIntegrationTests, InspectorFieldEditPreservesModelDefaultsAndFloatingPointType)
{
    namespace inspector = NLS::Editor;
    namespace serialization = NLS::Editor;
    Fixture fixture("inspector-field-delta");
    fixture.meta.settings["DISTANCE_FIELD_RESOLUTION_SCALE"] = "1";
    fixture.meta.settings["MODEL_GLOBAL_SCALE"] = "1.0";
    auto draft = fixture.meta.settings;
    draft["MODEL_FBX_READER"] = "autodesk-with-assimp-fallback";
    draft["MIN_LOD"] = "0";
    draft["MODEL_GLOBAL_SCALE"] = "1";
    const auto target = inspector::InspectorTargetHandle::FromAsset(
        inspector::InspectorTargetKind::AssetImporter, "Assets/Cube.obj", fixture.meta.id.ToString());
    NLS::Editor::EditorUndoService undo;
    NLS::Core::ServiceLocator::Provide(undo);
    inspector::TestHooks::SeedImporterDraftForTesting(target, draft);
    struct Cleanup
    {
        inspector::InspectorTargetHandle target;
        ~Cleanup()
        {
            inspector::TestHooks::ClearImporterDraftForTesting(target);
            NLS::Core::ServiceLocator::Remove<NLS::Editor::EditorUndoService>();
        }
    } cleanup{target};
    inspector::InspectorTargetSet targets;
    targets.targets = {target};
    serialization::SerializedObject object(targets, serialization::ImporterDraftSerializedBackend::Create());
    ASSERT_TRUE(object.IsValid()) << object.GetLastError();
    const auto property = object.FindProperty("Importer.Settings.DISTANCE_FIELD_RESOLUTION_SCALE");
    ASSERT_TRUE(property);
    EXPECT_EQ(property.GetNumericType(), serialization::SerializedNumericType::Double);
    ASSERT_TRUE(property.SetDoubleValue(0.5));
    ASSERT_TRUE(object.ApplyModifiedProperties()) << object.GetLastError();
    const auto edited = inspector::ReadImporterEditingState(target).settings;
    auto updated = fixture.meta;
    updated.settings = inspector::TestHooks::BuildImporterSettingsForApplyForTesting(fixture.meta, edited);
    // Apply rewrites reflected keys with canonical spelling and keeps every
    // pre-existing .meta key, so unrelated authoring lines (including
    // MODEL_GLOBAL_SCALE=1.0) stay untouched and the model-import fingerprint
    // is unchanged by a distance-field-only edit.
    auto expected = fixture.meta.settings;
    expected["DISTANCE_FIELD_RESOLUTION_SCALE"] = "0.5";
    EXPECT_EQ(updated.settings, expected);
    EXPECT_EQ(assets::ComputeModelImportSettingsFingerprint(updated),
        assets::ComputeModelImportSettingsFingerprint(fixture.meta));
    serialization::SerializedObject refreshed(targets, serialization::ImporterDraftSerializedBackend::Create());
    EXPECT_DOUBLE_EQ(refreshed.FindProperty("Importer.Settings.DISTANCE_FIELD_RESOLUTION_SCALE").GetDoubleValue(), 0.5);
    EXPECT_FALSE(refreshed.UpdateIfRequiredOrScript());
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    ASSERT_TRUE(refreshed.UpdateIfRequiredOrScript());
    EXPECT_DOUBLE_EQ(refreshed.FindProperty("Importer.Settings.DISTANCE_FIELD_RESOLUTION_SCALE").GetDoubleValue(), 1.0);
    ASSERT_TRUE(undo.RequestRedo().Succeeded());
    ASSERT_TRUE(refreshed.UpdateIfRequiredOrScript());
    EXPECT_DOUBLE_EQ(refreshed.FindProperty("Importer.Settings.DISTANCE_FIELD_RESOLUTION_SCALE").GetDoubleValue(), 0.5);
    EXPECT_FALSE(refreshed.UpdateIfRequiredOrScript());
    auto normalEdit = edited;
    normalEdit["MODEL_GLOBAL_SCALE"] = "2";
    updated.settings = inspector::TestHooks::BuildImporterSettingsForApplyForTesting(fixture.meta, normalEdit);
    EXPECT_NE(assets::ComputeModelImportSettingsFingerprint(updated),
        assets::ComputeModelImportSettingsFingerprint(fixture.meta));
}

TEST(DistanceFieldIntegrationTests, MeshOnlyPackIncludesIndependentMipsAndLoadsWithoutLooseArtifacts)
{
    if(assets::HasContentMounts()) GTEST_SKIP() << "Another test owns content mounts";
    Fixture fixture("package");
    const auto shader = fixture.root / NLS::Tests::kTestStandardPbrPath;
    std::filesystem::create_directories(shader.parent_path());
    {
        std::ofstream output(shader);
        ASSERT_TRUE(output << NLS::Tests::kMinimalStandardPbrSource);
    }
    auto shaderMeta = assets::AssetMeta::CreateForAsset(shader);
    shaderMeta.id = assets::AssetId(NLS::Cook::MakeEngineAssetGuid(NLS::Tests::kTestStandardPbrPath));
    ASSERT_TRUE(shaderMeta.Save(shader.string() + ".meta"));
    const auto cooked = NLS::Cook::AssetCompiler::CookAssets(fixture.Options(), {shader, fixture.source});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    auto manifest=fixture.Manifest(); ASSERT_TRUE(manifest); ASSERT_TRUE(MainField(*manifest));
    std::string meshKey;
    for(auto& artifact:manifest->subAssets)
    {
        artifact.artifactPath=std::filesystem::relative(fixture.Resolve(artifact.artifactPath),fixture.root).generic_string();
        if(artifact.artifactType==assets::ArtifactType::Mesh) meshKey=artifact.subAssetKey;
    }
    ASSERT_FALSE(meshKey.empty());
    assets::ImportedAssetDB database;
    ASSERT_TRUE(database.Load(fixture.database));
    auto shaderManifest=database.BuildManifestForSource(shaderMeta.id,"win64-dx12"); ASSERT_TRUE(shaderManifest);
    for(auto& artifact:shaderManifest->subAssets)
        artifact.artifactPath=std::filesystem::relative(fixture.Resolve(artifact.artifactPath),fixture.root).generic_string();
    NLS::Engine::RuntimeManifestBuilder builder; builder.AddArtifactManifest(*manifest); builder.AddArtifactManifest(*shaderManifest);
    const auto packed=builder.BuildAssetPacks({{"distance-field","",{fixture.meta.id,meshKey}}},"win64-dx12");
    for(const auto& diagnostic:packed.diagnostics.GetItems())
        if(diagnostic.IsError()) ADD_FAILURE() << diagnostic.code << " key=" << diagnostic.subAssetKey << " path=" << diagnostic.path;
    ASSERT_FALSE(packed.diagnostics.HasErrors());
    ASSERT_EQ(packed.manifest.assetPacks.size(),1u);
    uint32_t fields=0;
    assets::NpakWriter writer; std::string error;
    for(const auto& entry:packed.manifest.assetPacks[0].entries)
    {
        if(entry.artifactType==assets::ArtifactType::MeshDistanceField) ++fields;
        ASSERT_TRUE(writer.AddFileFromDisk(entry.artifactPath,fixture.root/entry.artifactPath,&error)) << error;
    }
    EXPECT_EQ(fields,3u);
    const auto package=fixture.root/"distance-field.npak"; ASSERT_TRUE(writer.Write(package,{},&error)) << error;
    std::filesystem::rename(fixture.artifacts,fixture.root/"LooseArtifactsBackup");
    ASSERT_TRUE(assets::MountContentPackage(package,fixture.root,&error)) << error;
    struct Unmount { ~Unmount(){assets::ClearContentMounts();} } unmount;
    NLS::Engine::RuntimeAssetDatabase runtime(packed.manifest);
    const auto source=df::FindMeshDistanceFieldSource((fixture.root/manifest->FindSubAsset(meshKey)->artifactPath).generic_string()); ASSERT_TRUE(source);
    EXPECT_EQ(source->contentHash,MainField(*manifest)->contentHash);
    auto asset=df::LoadDistanceFieldArtifact(source->mainPath); ASSERT_TRUE(asset);
    EXPECT_LT(df::SampleMeshDistanceField(*asset,{0,0,0},2).distance,0);
    auto mip=df::LoadDistanceFieldMip(source->mipPaths[0]); ASSERT_TRUE(mip);
    asset->mips[0]=std::move(*mip);
    EXPECT_LT(df::SampleMeshDistanceField(*asset,{0,0,0},0).distance,0);
}
