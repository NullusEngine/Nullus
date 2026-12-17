#include <gtest/gtest.h>
#include <Assets/AssetDatabase.h>
#include <Assets/EditorAssetDatabase.h>
#include <Assets/ImportProgressTracker.h>
#include <Core/Assets/AssetMeta.h>
#include <Core/Assets/ImportedAssetDB.h>
#include <Core/Assets/SerializedFile.h>
#include <Core/ResourceManagement/ShaderManager.h>
#include <Core/ServiceLocator.h>
#include <Engine/Assets/AssetLoadService.h>
#include <Engine/Assets/PhysicsMaterial.h>
#include <Engine/Assets/CollisionMeshAsset.h>
#include <Engine/Assets/PhysicsShapeAsset.h>
#include <Engine/Components/PhysicsColliderComponent.h>
#include <Engine/SceneSystem/Scene.h>
#include <Engine/Serialize/ObjectGraphDocument.h>
#include <Project/Editor/Core/Context.h>
#include <Platform/Process/Process.h>
#include <Platform/Process/ProcessRunner.h>
#include <fstream>
#include <algorithm>
#include <cstdlib>
#include <thread>
#include "Tests/Support/CompiledShaderTestFixture.h"

namespace
{
using namespace NLS;
namespace CA=NLS::Core;
namespace EA=NLS::Engine;
namespace ED=Editor;
namespace ES = NLS::Engine;
const std::string Hull=R"({"version":1,"kind":"convex","vertices":[[0,0,0],[2,0,0],[0,2,0],[0,0,2]]})";
class PhysicsAssetEditorTests : public testing::Test
{
protected:
    std::filesystem::path parent = std::filesystem::temp_directory_path();
    std::filesystem::path root;
    std::string oldProject,oldEngine;
    Core::ResourceLifetimeRegistry lifetime;
    std::shared_ptr<EA::RuntimeAssetDatabase> runtime;
    std::unique_ptr<EA::AssetLoadService> service;
    EA::RuntimeAssetDatabase* previousRuntime = nullptr;
    EA::AssetLoadService* previousService = nullptr;
    void SetUp() override
    {
        if (!parent.has_filename())
            parent = parent.parent_path();
        root = parent / Guid::New().ToString();
        std::filesystem::create_directories(root / "Assets");
        oldProject=Core::ShaderManager::ProjectAssetsRoot(); oldEngine=Core::ShaderManager::EngineAssetsRoot();
        previousRuntime=Core::ServiceLocator::Contains<EA::RuntimeAssetDatabase>() ? &Core::ServiceLocator::Get<EA::RuntimeAssetDatabase>() : nullptr;
        previousService=Core::ServiceLocator::Contains<EA::AssetLoadService>() ? &Core::ServiceLocator::Get<EA::AssetLoadService>() : nullptr;
        Core::ShaderManager::ProvideAssetPaths((root/"Assets").generic_string()+"/",oldEngine);
    }
    void TearDown() override
    {
        if(previousService) Core::ServiceLocator::Provide(*previousService); else Core::ServiceLocator::Remove<EA::AssetLoadService>();
        service.reset();
        if(previousRuntime) Core::ServiceLocator::Provide(*previousRuntime); else Core::ServiceLocator::Remove<EA::RuntimeAssetDatabase>();
        runtime.reset(); Core::ShaderManager::ProvideAssetPaths(oldProject,oldEngine); ES::PersistentManager::Instance().Clear();
        ASSERT_EQ(root.parent_path(),parent); std::error_code error; std::filesystem::remove_all(root,error); EXPECT_FALSE(error)<<error.message();
    }
    void Write(const std::string& name,const std::string& text)
    { std::ofstream file(root/"Assets"/name,std::ios::binary|std::ios::trunc); file<<text; ASSERT_TRUE(file); }
    CA::AssetMeta Make(const std::string& name,const std::string& text)
    {
        Write(name,text); auto meta=CA::AssetMeta::CreateForAsset(root/"Assets"/name);
        if(!meta.Save(CA::GetAssetMetaPath(root/"Assets"/name))) throw std::runtime_error("Cannot save physics editor meta"); return meta;
    }
    CA::ArtifactManifest Manifest(CA::AssetId id)
    {
        CA::ImportedAssetDB database;
        if (!database.Load(root / "Library/ArtifactDB"))
            throw std::runtime_error("Cannot load editor physics ArtifactDB");
        auto manifest=database.BuildManifestForSource(id,"editor"); if(!manifest) throw std::runtime_error("Missing editor physics manifest"); return *manifest;
    }
    void Install(const std::vector<CA::AssetId>& ids)
    {
        EA::RuntimeManifestBuilder builder; std::vector<EA::RuntimeAssetRef> roots;
        for(const auto id:ids)
        {
            auto manifest=Manifest(id); roots.push_back({id,manifest.primarySubAssetKey});
            builder.AddArtifactManifest(std::move(manifest));
        }
        auto built=builder.Build(roots,"editor"); ASSERT_FALSE(built.diagnostics.HasErrors());
        auto previous=std::move(runtime);
        runtime=std::make_shared<EA::RuntimeAssetDatabase>(std::move(built.manifest));
        if(service) service->SetManifestSnapshot(runtime);
        else service=std::make_unique<EA::AssetLoadService>(runtime,root,&lifetime);
        Core::ServiceLocator::Provide<EA::RuntimeAssetDatabase>(*runtime);
        Core::ServiceLocator::Provide<EA::AssetLoadService>(*service);
        (void)previous;
    }
    static std::string Diagnostics(std::span<const NLS::Editor::EditorAssetRoot> assetRoots)
    {
        std::string text;
        for (const auto& error : NLS::Editor::AssetDatabase::GetDiagnostics(assetRoots))
            text += error.code + ":" + error.message + "\n";
        return text;
    }
    static ES::ObjectIdentifier Reference(CA::AssetId id,const std::string& prefix)
    {
        ES::ObjectIdentifier reference; reference.guid=id.GetGuid(); reference.fileType=ES::FileType::SerializedAssetType;
        reference.localIdentifierInFile=ES::MakeLocalIdentifierInFile(reference.guid,prefix+":main"); return reference;
    }
};
}

TEST_F(PhysicsAssetEditorTests, NativeImporterPersistsBothPhysicsResourcesAndReopensTypedAssets)
{
    const auto commits=CA::ObserveArtifactDatabaseCommits(root/"Library/ArtifactDB");
    const auto mesh=Make("Hull.collisionmesh",Hull),material=Make("Surface.physmat",R"({"version":1,"friction2D":0.2})");
    const auto metaTime=std::filesystem::last_write_time(CA::GetAssetMetaPath(root/"Assets/Hull.collisionmesh"));
    {
        const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
        ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Hull.collisionmesh", assetRoots)) << Diagnostics(assetRoots);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
    }
    EXPECT_EQ(Manifest(mesh.id).subAssets[0].artifactType,CA::ArtifactType::CollisionMesh);
    EXPECT_EQ(Manifest(material.id).subAssets[0].artifactType,CA::ArtifactType::PhysicsMaterial);
    EXPECT_EQ(std::filesystem::last_write_time(CA::GetAssetMetaPath(root/"Assets/Hull.collisionmesh")),metaTime);
    const auto reopenedRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(reopenedRoots));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath("Assets/Hull.collisionmesh", "collision-mesh:main", reopenedRoots).empty());
    Install({mesh.id,material.id});
    std::string error; auto collision=EA::LoadCollisionMeshAsset(Reference(mesh.id,"collision-mesh"),error); ASSERT_TRUE(collision)<<error;
    auto surface=EA::LoadPhysicsMaterial(Reference(material.id,"physics-material"),error); ASSERT_TRUE(surface)<<error;
    EXPECT_FLOAT_EQ(surface->Capture()->friction2D,0.2f); EXPECT_EQ(collision->Capture()->GetKind(),Physics::CollisionMeshKind::Convex);
#if defined(NLS_ENABLE_TEST_HOOKS)
    const auto before=commits->load(); const auto oldData=surface->Capture();
    Write("Surface.physmat",R"({"version":1,"friction2D":0.4})");
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", reopenedRoots)) << Diagnostics(reopenedRoots);
    EXPECT_GT(commits->load(),before);
    auto snapshot=NLS::Editor::LoadEditorRuntimeAssetDatabaseForTesting(root,true); ASSERT_TRUE(snapshot);
    runtime=std::make_shared<EA::RuntimeAssetDatabase>(std::move(*snapshot));
    service->SetManifestSnapshot(runtime); Core::ServiceLocator::Provide<EA::RuntimeAssetDatabase>(*runtime);
    auto refreshed=EA::LoadPhysicsMaterial(Reference(material.id,"physics-material"),error);
    ASSERT_TRUE(refreshed)<<error; EXPECT_EQ(refreshed,surface);
    EXPECT_FLOAT_EQ(refreshed->Capture()->friction2D,0.4f); EXPECT_FLOAT_EQ(oldData->friction2D,0.2f);
#endif
}

TEST_F(PhysicsAssetEditorTests, InvalidReimportRetainsThePreviousSuccessfulArtifact)
{
    const auto mesh = Make("Hull.collisionmesh", Hull);
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Hull.collisionmesh", assetRoots)) << Diagnostics(assetRoots);
    const auto previous = Manifest(mesh.id).subAssets[0];
    Write("Hull.collisionmesh", R"({"version":1,"kind":"convex","vertices":[[0,0,0]]})");
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Hull.collisionmesh", assetRoots));
    EXPECT_EQ(Manifest(mesh.id).subAssets[0].contentHash,previous.contentHash); EXPECT_TRUE(std::filesystem::exists(root/previous.artifactPath));
}

TEST_F(PhysicsAssetEditorTests, PreimportUsesCompilerBindingsForPhysicsAndInputAssets)
{
    const auto material=Make("Surface.physmat",R"({"version":1,"friction2D":0.2})");
    Make("Controls.inputactions",R"({"version":1})");
    Write("Notes.txt","This is not a compiled asset.");
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ED::AssetPreimportScheduler scheduler;
    const auto plan = scheduler.BuildPlan(assetRoots);
    const auto planned=[&](const std::string& path)
    { return std::find(plan.assetPaths.begin(),plan.assetPaths.end(),path)!=plan.assetPaths.end(); };
    EXPECT_TRUE(planned("Assets/Surface.physmat"));
    EXPECT_TRUE(planned("Assets/Controls.inputactions"));
    EXPECT_FALSE(planned("Assets/Notes.txt"));

    ED::ImportProgressTracker progress;
    const ED::AssetPreimportRequest changed{ED::AssetPreimportReason::FileWatcherChanged,{"Assets/Surface.physmat"}};
    ASSERT_TRUE(scheduler.Run(assetRoots, progress, changed)) << Diagnostics(assetRoots);
    const auto first=Manifest(material.id).subAssets[0].contentHash;
    const auto commits=CA::ObserveArtifactDatabaseCommits(root/"Library/ArtifactDB");
    const auto revision=commits->load();
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Surface.physmat", false, assetRoots));
    EXPECT_TRUE(scheduler.BuildPlan(assetRoots, changed).assetPaths.empty());
    ASSERT_TRUE(scheduler.Run(assetRoots, progress, changed)) << Diagnostics(assetRoots);
    EXPECT_EQ(commits->load(),revision);

    Write("Surface.physmat",R"({"version":1,"friction2D":0.4})");
    ASSERT_TRUE(scheduler.Run(assetRoots, progress, changed)) << Diagnostics(assetRoots);
    EXPECT_NE(Manifest(material.id).subAssets[0].contentHash,first);
    EXPECT_GT(commits->load(),revision);
#if defined(NLS_ENABLE_TEST_HOOKS)
    struct ResetHook { ~ResetHook() { CA::SetArtifactDatabaseBeforeCommitForTesting({}); } } resetHook;
    Write("Surface.physmat",R"({"version":1,"friction2D":0.5})");
    CA::SetArtifactDatabaseBeforeCommitForTesting([&]
    {
        Write("Surface.physmat",R"({"version":1,"friction2D":0.6})");
    });
    ASSERT_TRUE(scheduler.Run(assetRoots, progress, changed)) << Diagnostics(assetRoots);
    Install({material.id});
    std::string error;
    auto loaded=EA::LoadPhysicsMaterial(Reference(material.id,"physics-material"),error);
    ASSERT_TRUE(loaded)<<error;
    EXPECT_FLOAT_EQ(loaded->Capture()->friction2D,0.6f);
#endif
}

TEST_F(PhysicsAssetEditorTests, SourceAndMetaChangesDuringCookingOrFinalPublicationCannotReplaceGoodArtifacts)
{
    const auto mesh = Make("Hull.collisionmesh", Hull);
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Hull.collisionmesh", assetRoots)) << Diagnostics(assetRoots);
    for(const auto phase:{ED::ImportPhase::SourceParse,ED::ImportPhase::ArtifactWrite,ED::ImportPhase::Commit}) for(bool changeMeta:{false,true})
    {
        const auto previous=Manifest(mesh.id).subAssets[0]; ED::ImportProgressTracker progress; bool changed=false;
        progress.Subscribe([&](const ED::ImportProgressEvent& event)
        {
            if(changed || event.phase!=phase ||
                (phase==ED::ImportPhase::SourceParse && event.localProgress<0.2)) return;
            changed=true;
            if(changeMeta)
            {
                auto changedMeta=mesh; changedMeta.settings["physics.revision"]="changed-during-cook";
                EXPECT_TRUE(changedMeta.Save(CA::GetAssetMetaPath(root/"Assets/Hull.collisionmesh")));
            }
            else
            {
                auto changedSource=Hull; changedSource.insert(changedSource.size()-1,",\"bakeScale\":[2,1,1]"); Write("Hull.collisionmesh",changedSource);
            }
        });
        EXPECT_FALSE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Hull.collisionmesh", progress, assetRoots)) << "Stale import unexpectedly succeeded";
        EXPECT_TRUE(changed);
        if(phase==ED::ImportPhase::Commit)
            EXPECT_NE(Diagnostics(assetRoots).find("cook-stale-result"), std::string::npos);
        EXPECT_EQ(Manifest(mesh.id).subAssets[0].contentHash,previous.contentHash); EXPECT_TRUE(std::filesystem::exists(root/previous.artifactPath));
        Write("Hull.collisionmesh",Hull); ASSERT_TRUE(mesh.Save(CA::GetAssetMetaPath(root/"Assets/Hull.collisionmesh")));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Hull.collisionmesh", assetRoots)) << Diagnostics(assetRoots);
    }
}

TEST_F(PhysicsAssetEditorTests, UncapturedUiSourceAndMetaChangesCannotPublishStaleArtifacts)
{
    const std::string original=R"xml(<VisualElement name="Hud" />)xml";
    const auto ui=Make("Hud.nxml",original);
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Hud.nxml", assetRoots)) << Diagnostics(assetRoots);
    for(const auto phase:{ED::ImportPhase::SourceParse,ED::ImportPhase::ArtifactWrite,ED::ImportPhase::Commit}) for(bool changeMeta:{false,true})
    {
        const auto previous=Manifest(ui.id).subAssets[0];
        ED::ImportProgressTracker progress;
        bool changed=false;
        progress.Subscribe([&](const ED::ImportProgressEvent& event)
        {
            if(changed || event.phase!=phase ||
                (phase==ED::ImportPhase::SourceParse && event.localProgress<0.2)) return;
            changed=true;
            if(changeMeta)
            {
                auto revised=ui;
                revised.settings["ui.revision"]="changed-during-cook";
                EXPECT_TRUE(revised.Save(CA::GetAssetMetaPath(root/"Assets/Hud.nxml")));
            }
            else
                Write("Hud.nxml",R"xml(<VisualElement name="Changed" />)xml");
        });
        EXPECT_FALSE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Hud.nxml", progress, assetRoots));
        EXPECT_TRUE(changed);
        if(phase==ED::ImportPhase::Commit)
            EXPECT_NE(Diagnostics(assetRoots).find("cook-stale-result"), std::string::npos);
        EXPECT_EQ(Manifest(ui.id).subAssets[0].contentHash,previous.contentHash);
        Write("Hud.nxml",original);
        ASSERT_TRUE(ui.Save(CA::GetAssetMetaPath(root/"Assets/Hud.nxml")));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Hud.nxml", assetRoots)) << Diagnostics(assetRoots);
    }
}

TEST_F(PhysicsAssetEditorTests, ProgressSubscribersCanReadOrReenterWithoutPublishingAnOldDatabase)
{
    const auto first=Make("First.physmat",R"({"version":1,"friction2D":0.2})");
    const auto second=Make("Second.physmat",R"({"version":1,"friction2D":0.3})");
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/First.physmat", assetRoots)) << Diagnostics(assetRoots);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Second.physmat", assetRoots)) << Diagnostics(assetRoots);

    ED::ImportProgressTracker readProgress;
    bool read=false;
    readProgress.Subscribe([&](const ED::ImportProgressEvent& event)
    {
        if(read || event.phase!=ED::ImportPhase::ArtifactWrite) return;
        read=true;
        EXPECT_TRUE(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Second.physmat", assetRoots));
    });
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/First.physmat", readProgress, assetRoots)) << Diagnostics(assetRoots);
    ASSERT_TRUE(read);

    for(const int mode:{0,1,2})
    {
        const bool sameFacade=mode!=1;
        const bool deferCommit=mode==2;
        const auto previousFirst=Manifest(first.id).subAssets[0].contentHash;
        const auto previousSecond=Manifest(second.id).subAssets[0].contentHash;
        Write("First.physmat","{\"version\":1,\"friction2D\":"+std::to_string(0.4+mode*0.1)+"}");
        Write("Second.physmat","{\"version\":1,\"friction2D\":"+std::to_string(0.5+mode*0.1)+"}");
        if (deferCommit)
            NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
        ED::ImportProgressTracker progress;
        bool reentered=false;
        bool nestedSucceeded=false;
        progress.Subscribe([&](const ED::ImportProgressEvent& event)
        {
            if(reentered || event.phase!=(deferCommit ? ED::ImportPhase::Commit : ED::ImportPhase::ArtifactWrite)) return;
            reentered=true;
            if(sameFacade)
                nestedSucceeded = NLS::Editor::AssetDatabase::ReimportAsset("Assets/Second.physmat", assetRoots);
            else
            {
                std::thread worker([&]
                                   {
                    const auto nestedRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
                    nestedSucceeded=NLS::Editor::AssetDatabase::Refresh(nestedRoots) && NLS::Editor::AssetDatabase::ReimportAsset("Assets/Second.physmat", nestedRoots); });
                worker.join();
            }
        });
        // Commits merge onto the latest database instead of aborting when a
        // subscriber imports reentrantly: the nested commit is preserved and
        // this import still publishes its own updated source.
        EXPECT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/First.physmat", progress, assetRoots));
        EXPECT_TRUE(reentered);
        EXPECT_TRUE(nestedSucceeded);
        if (deferCommit)
            ASSERT_TRUE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots));
        EXPECT_NE(Manifest(first.id).subAssets[0].contentHash,previousFirst);
        EXPECT_NE(Manifest(second.id).subAssets[0].contentHash,previousSecond);
    }
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST_F(PhysicsAssetEditorTests, ReadOnlyAssetWithoutMetaUsesStableVirtualMetadata)
{
    struct ResetHook { ~ResetHook() { CA::SetArtifactDatabaseBeforeCommitForTesting({}); } } resetHook;
    const auto source = root / "Builtin" / "Surface.physmat";
    const auto metaPath = CA::GetAssetMetaPath(source);
    std::filesystem::create_directories(source.parent_path());
    const auto write = [&](const char* text)
    {
        std::ofstream output(source, std::ios::binary | std::ios::trunc);
        output << text;
        ASSERT_TRUE(output);
    };
    write(R"({"version":1,"friction2D":0.2})");
    std::vector<ED::EditorAssetRoot> roots{
        {root / "Assets", false, "Assets", root / "Library"},
        {source.parent_path(), true, "Assets/Builtin", root / "Library", "test.builtin"}};
    const auto assetRoots = std::move(roots);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    const std::string path = "Assets/Builtin/Surface.physmat";
    const auto guid = NLS::Editor::AssetDatabase::AssetPathToGUID(path, assetRoots);
    ASSERT_FALSE(guid.empty());
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset(path, assetRoots)) << Diagnostics(assetRoots);
    EXPECT_FALSE(std::filesystem::exists(metaPath));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(path, false, assetRoots));
    const auto id = CA::AssetId(Guid::Parse(guid));
    const auto original = Manifest(id);
    ASSERT_TRUE(original.FindPrimaryArtifact());
    const auto oldHash = original.FindPrimaryArtifact()->contentHash;
    const auto commits = CA::ObserveArtifactDatabaseCommits(root / "Library/ArtifactDB");
    const auto revision = commits->load();
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset(path, assetRoots)) << Diagnostics(assetRoots);
    EXPECT_EQ(commits->load(), revision);

    write(R"({"version":1,"friction2D":0.4})");
    NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset(path, assetRoots)) << Diagnostics(assetRoots);
    CA::SetArtifactDatabaseBeforeCommitForTesting([&]
    {
        std::ofstream appeared(metaPath, std::ios::binary | std::ios::trunc);
        appeared << "GUID=" << guid << '\n';
        EXPECT_TRUE(appeared.good());
    });
    EXPECT_FALSE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots));
    EXPECT_EQ(commits->load(), revision);
    const auto retained = Manifest(id);
    ASSERT_TRUE(retained.FindPrimaryArtifact());
    EXPECT_EQ(retained.FindPrimaryArtifact()->contentHash, oldHash);
    EXPECT_TRUE(std::filesystem::remove(metaPath));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset(path, assetRoots)) << Diagnostics(assetRoots);
    const auto updated = Manifest(id);
    ASSERT_TRUE(updated.FindPrimaryArtifact());
    EXPECT_NE(updated.FindPrimaryArtifact()->contentHash, oldHash);
    EXPECT_EQ(NLS::Editor::AssetDatabase::AssetPathToGUID(path, assetRoots), guid);
}

TEST_F(PhysicsAssetEditorTests, SourceChangeAtDatabaseCommitRetainsPreviousManifest)
{
    struct ResetHook { ~ResetHook() { CA::SetArtifactDatabaseBeforeCommitForTesting({}); } } resetHook;
    const auto material=Make("Surface.physmat",R"({"version":1,"friction2D":0.2})");
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
    const auto old=Manifest(material.id).subAssets[0].contentHash;
    Write("Surface.physmat",R"({"version":1,"friction2D":0.4})");
    CA::SetArtifactDatabaseBeforeCommitForTesting([&]
    {
        Write("Surface.physmat",R"({"version":1,"friction2D":0.6})");
    });
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", assetRoots));
    EXPECT_NE(Diagnostics(assetRoots).find("assetdatabase-import-stale"), std::string::npos);
    EXPECT_EQ(Manifest(material.id).subAssets[0].contentHash,old);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
    EXPECT_NE(Manifest(material.id).subAssets[0].contentHash,old);
}

TEST_F(PhysicsAssetEditorTests, FirstImportCanRetryAfterCommitValidationFails)
{
    struct ResetHook { ~ResetHook() { CA::SetArtifactDatabaseBeforeCommitForTesting({}); } } resetHook;
    const auto material=Make("Surface.physmat",R"({"version":1,"friction2D":0.2})");
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    CA::SetArtifactDatabaseBeforeCommitForTesting([&]
    {
        Write("Surface.physmat",R"({"version":1,"friction2D":0.4})");
    });
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Surface.physmat", assetRoots));
    EXPECT_NE(Diagnostics(assetRoots).find("assetdatabase-import-stale"), std::string::npos);
    CA::ImportedAssetDB before;
    ASSERT_TRUE(before.Load(root/"Library/ArtifactDB"))<<before.GetLastError();
    EXPECT_FALSE(before.BuildManifestForSource(material.id,"editor"));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
    EXPECT_TRUE(Manifest(material.id).FindPrimaryArtifact());
}

TEST_F(PhysicsAssetEditorTests, DeferredCommitRejectsChangedSourceOrMetadataAndCanRetry)
{
    const auto material=Make("Surface.physmat",R"({"version":1,"friction2D":0.2})");
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
    const auto observer=CA::ObserveArtifactDatabaseCommits(root/"Library/ArtifactDB");
    for(const bool changeMeta:{false,true})
    {
        const auto old=Manifest(material.id).subAssets[0].contentHash;
        const auto revision=observer->load();
        Write("Surface.physmat",R"({"version":1,"friction2D":0.4})");
        NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
        EXPECT_EQ(Manifest(material.id).subAssets[0].contentHash,old);
        const auto whilePending = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Surface.physmat", assetRoots);
        ASSERT_TRUE(whilePending && whilePending->FindPrimaryArtifact());
        EXPECT_EQ(whilePending->FindPrimaryArtifact()->contentHash,old);
        if(changeMeta)
        {
            auto changed=material;
            changed.settings["physics.revision"]="changed-after-compile";
            ASSERT_TRUE(changed.Save(CA::GetAssetMetaPath(root/"Assets/Surface.physmat")));
        }
        else
            Write("Surface.physmat",R"({"version":1,"friction2D":0.6})");
        EXPECT_FALSE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots));
        EXPECT_EQ(observer->load(),revision);
        EXPECT_NE(Diagnostics(assetRoots).find("assetdatabase-import-stale"), std::string::npos);
        EXPECT_EQ(Manifest(material.id).subAssets[0].contentHash,old);
        const auto visible = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Surface.physmat", assetRoots);
        ASSERT_TRUE(visible && visible->FindPrimaryArtifact());
        EXPECT_EQ(visible->FindPrimaryArtifact()->contentHash,old);
        ASSERT_TRUE(material.Save(CA::GetAssetMetaPath(root/"Assets/Surface.physmat")));
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
    }
    const auto previous=Manifest(material.id).subAssets[0].contentHash;
    const auto revision=observer->load();
    Write("Surface.physmat",R"({"version":1,"friction2D":0.8})");
    NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
    const auto whilePending = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Surface.physmat", assetRoots);
    ASSERT_TRUE(whilePending && whilePending->FindPrimaryArtifact());
    EXPECT_EQ(whilePending->FindPrimaryArtifact()->contentHash,previous);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots)) << Diagnostics(assetRoots);
    EXPECT_GT(observer->load(),revision);
    const auto committed = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Surface.physmat", assetRoots);
    ASSERT_TRUE(committed && committed->FindPrimaryArtifact());
    EXPECT_NE(committed->FindPrimaryArtifact()->contentHash,previous);
}

TEST_F(PhysicsAssetEditorTests, DeferredCommitRejectsChangedBuildDependency)
{
    const auto templateRoot=std::filesystem::path(NLS_ROOT_DIR)/"Templates/Animation";
    for(const auto* name:{"TwoBoneCharacter.gltf","Walk.animclip"})
    {
        std::filesystem::copy_file(templateRoot/name,root/"Assets"/name);
        std::filesystem::copy_file(CA::GetAssetMetaPath(templateRoot/name),
            CA::GetAssetMetaPath(root/"Assets"/name));
    }
    const auto model=CA::AssetMeta::Load(CA::GetAssetMetaPath(root/"Assets/TwoBoneCharacter.gltf"));
    const auto clip=CA::AssetMeta::Load(CA::GetAssetMetaPath(root/"Assets/Walk.animclip"));
    ASSERT_TRUE(model && clip);
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    if (NLS::Tests::HasExecutableShaderCompilerForTests())
    {
        std::string error;
        ASSERT_TRUE(NLS::Tests::InstallCompiledShaderTestFixture(root, assetRoots, error)) << error;
    }
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/TwoBoneCharacter.gltf", assetRoots)) << Diagnostics(assetRoots);
    const auto initialModel=Manifest(model->id);
    std::string modelKeys;
    for(const auto& artifact:initialModel.subAssets) modelKeys+=artifact.subAssetKey+"="+artifact.displayName+" ";
    const auto animation=std::find_if(initialModel.subAssets.begin(),initialModel.subAssets.end(),[](const auto& artifact)
    { return artifact.artifactType==CA::ArtifactType::AnimationClip && artifact.displayName=="Walk"; });
    ASSERT_NE(animation,initialModel.subAssets.end())<<modelKeys;
    const auto animationKey=animation->subAssetKey;
    std::ifstream clipInput(root/"Assets/Walk.animclip",std::ios::binary);
    std::string clipSource{std::istreambuf_iterator<char>(clipInput),std::istreambuf_iterator<char>()};
    clipInput.close();
    const auto reference=clipSource.find("animation:animation/1");
    ASSERT_NE(reference,std::string::npos);
    clipSource.replace(reference,std::string("animation:animation/1").size(),animationKey);
    Write("Walk.animclip",clipSource);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Walk.animclip", assetRoots)) << Diagnostics(assetRoots);
    const auto oldModel=Manifest(model->id);
    const auto oldClip=Manifest(clip->id);
    ASSERT_TRUE(oldModel.FindSubAsset(animationKey));
    ASSERT_TRUE(oldClip.FindPrimaryArtifact());
    EXPECT_TRUE(std::any_of(oldClip.dependencies.begin(),oldClip.dependencies.end(),[](const auto& input)
    { return input.kind==CA::AssetDependencyKind::ArtifactBuildInput; }));

    const auto observer=CA::ObserveArtifactDatabaseCommits(root/"Library/ArtifactDB");
    const auto revision=observer->load();
    NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
    ED::ImportProgressTracker cachedProgress;
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAssetFromCurrentDatabase("Assets/Walk.animclip", cachedProgress, 1, assetRoots)) << Diagnostics(assetRoots);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots)) << Diagnostics(assetRoots);
    EXPECT_EQ(observer->load(),revision);

    NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
    ED::ImportProgressTracker progress;
    bool clipRecompiled=false;
    progress.Subscribe([&](const ED::ImportProgressEvent& event)
    {
        if(event.sourcePath=="Assets/Walk.animclip" && event.phase==ED::ImportPhase::ArtifactWrite)
            clipRecompiled=true;
    });
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAssetFromCurrentDatabase("Assets/Walk.animclip", progress, 2, assetRoots)) << Diagnostics(assetRoots);
    EXPECT_FALSE(clipRecompiled);
    std::ifstream input(root/"Assets/TwoBoneCharacter.gltf",std::ios::binary);
    std::string source{std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
    input.close();
    const auto name=source.find("\"name\": \"Walk\"");
    ASSERT_NE(name,std::string::npos);
    source.replace(name,std::string("\"name\": \"Walk\"").size(),"\"name\": \"WalkEdited\"");
    Write("TwoBoneCharacter.gltf",source);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAssetFromCurrentDatabase("Assets/TwoBoneCharacter.gltf", progress, 2, assetRoots)) << Diagnostics(assetRoots);
    EXPECT_FALSE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots));
    EXPECT_NE(Diagnostics(assetRoots).find("assetdatabase-import-stale"), std::string::npos);
    EXPECT_EQ(Manifest(model->id).FindSubAsset(animationKey)->contentHash,
        oldModel.FindSubAsset(animationKey)->contentHash);
    EXPECT_EQ(Manifest(clip->id).FindPrimaryArtifact()->contentHash,oldClip.FindPrimaryArtifact()->contentHash);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/TwoBoneCharacter.gltf", assetRoots)) << Diagnostics(assetRoots);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Walk.animclip", assetRoots)) << Diagnostics(assetRoots);
}

TEST_F(PhysicsAssetEditorTests, PublicReimportsRemainPendingUntilBatchCommit)
{
    const auto first=Make("First.physmat",R"({"version":1,"friction2D":0.2})");
    const auto second=Make("Second.physmat",R"({"version":1,"friction2D":0.3})");
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/First.physmat", assetRoots)) << Diagnostics(assetRoots);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Second.physmat", assetRoots)) << Diagnostics(assetRoots);
    const auto oldFirst=Manifest(first.id).subAssets[0].contentHash;
    const auto oldSecond=Manifest(second.id).subAssets[0].contentHash;
    const auto observer=CA::ObserveArtifactDatabaseCommits(root/"Library/ArtifactDB");
    const auto revision=observer->load();
    NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
    Write("First.physmat",R"({"version":1,"friction2D":0.4})");
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/First.physmat", assetRoots)) << Diagnostics(assetRoots);
    Write("Second.physmat",R"({"version":1,"friction2D":0.5})");
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Second.physmat", assetRoots)) << Diagnostics(assetRoots);
    EXPECT_EQ(observer->load(),revision);
    EXPECT_EQ(Manifest(first.id).subAssets[0].contentHash,oldFirst);
    EXPECT_EQ(Manifest(second.id).subAssets[0].contentHash,oldSecond);
    const auto visible = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/First.physmat", assetRoots);
    ASSERT_TRUE(visible && visible->FindPrimaryArtifact());
    EXPECT_EQ(visible->FindPrimaryArtifact()->contentHash,oldFirst);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots)) << Diagnostics(assetRoots);
    EXPECT_GT(observer->load(),revision);
    EXPECT_NE(Manifest(first.id).subAssets[0].contentHash,oldFirst);
    EXPECT_NE(Manifest(second.id).subAssets[0].contentHash,oldSecond);
}

TEST_F(PhysicsAssetEditorTests, SaveFailureRetainsPublishedManifestAndAllowsRetry)
{
    struct ResetFailure { ~ResetFailure() { CA::SetArtifactDatabaseFailNextSaveForTesting(false); } } resetFailure;
    const auto material=Make("Surface.physmat",R"({"version":1,"friction2D":0.2})");
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
    for(const bool defer:{false,true})
    {
        const auto previous=Manifest(material.id).subAssets[0].contentHash;
        Write("Surface.physmat",defer ? R"({"version":1,"friction2D":0.6})" : R"({"version":1,"friction2D":0.4})");
        if(defer)
        {
            NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
            ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
            CA::SetArtifactDatabaseFailNextSaveForTesting(true);
            EXPECT_FALSE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots));
        }
        else
        {
            CA::SetArtifactDatabaseFailNextSaveForTesting(true);
            EXPECT_FALSE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", assetRoots));
        }
        EXPECT_NE(Diagnostics(assetRoots).find("assetdatabase-artifactdb-save-failed"), std::string::npos);
        EXPECT_EQ(Manifest(material.id).subAssets[0].contentHash,previous);
        const auto visible = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Surface.physmat", assetRoots);
        ASSERT_TRUE(visible && visible->FindPrimaryArtifact());
        EXPECT_EQ(visible->FindPrimaryArtifact()->contentHash,previous);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
        EXPECT_NE(Manifest(material.id).subAssets[0].contentHash,previous);
    }
}

TEST_F(PhysicsAssetEditorTests, NativeEditorWritesPublishOnlyAfterCommit)
{
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    if (NLS::Tests::HasExecutableShaderCompilerForTests())
    {
        std::string error;
        ASSERT_TRUE(NLS::Tests::InstallCompiledShaderTestFixture(root, assetRoots, error)) << error;
    }
    const auto observer=CA::ObserveArtifactDatabaseCommits(root/"Library/ArtifactDB");
    ED::AssetObjectRecord main{"Main", CA::ArtifactType::Material, "material", "shaderLabMaterialVersion=1\nshader=Assets/Engine/Shaders/ShaderLab/StandardPBR.shader\n"};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateAsset(main, "Assets/Native.mat", assetRoots)) << Diagnostics(assetRoots);
    EXPECT_EQ(observer->load(),1u);
    const auto first = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Native.mat", assetRoots);
    ASSERT_TRUE(first && first->FindPrimaryArtifact());
    ASSERT_EQ(first->subAssets.size(),1u);

    NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
    ED::AssetObjectRecord child{"Child",CA::ArtifactType::Material,"material","child"};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::AddObjectToAsset(child, "Assets/Native.mat", assetRoots)) << Diagnostics(assetRoots);
    ED::AssetObjectRecord secondChild{"Second",CA::ArtifactType::Material,"material","second"};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::AddObjectToAsset(secondChild, "Assets/Native.mat", assetRoots)) << Diagnostics(assetRoots);
    ED::AssetObjectRecord other{"Other", CA::ArtifactType::Material, "material", main.serializedPayload};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::CreateAsset(other, "Assets/Other.mat", assetRoots)) << Diagnostics(assetRoots);
    const auto whilePending = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Native.mat", assetRoots);
    ASSERT_TRUE(whilePending);
    EXPECT_EQ(whilePending->subAssets.size(),1u);
    EXPECT_FALSE(NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Other.mat", assetRoots));
    EXPECT_EQ(observer->load(),1u);
    ASSERT_TRUE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots)) << Diagnostics(assetRoots);
    const auto committed = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Native.mat", assetRoots);
    ASSERT_TRUE(committed);
    EXPECT_EQ(committed->subAssets.size(),3u);
    auto otherManifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Other.mat", assetRoots);
    ASSERT_TRUE(otherManifest);
    Write("Settings.txt","one");
    const std::vector<uint8_t> settings{'o','n','e'};
    otherManifest->dependencies.push_back({CA::AssetDependencyKind::SourceFileHash,
        "Assets/Settings.txt",CA::ComputeSerializedFilePayloadHash(settings)});
    NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
    NLS::Editor::AssetDatabase::AddArtifactManifest(*otherManifest, assetRoots);
    Write("Settings.txt","two");
    EXPECT_FALSE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots));
    EXPECT_NE(Diagnostics(assetRoots).find("assetdatabase-import-stale"), std::string::npos);
    const auto retainedOther = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Other.mat", assetRoots);
    ASSERT_TRUE(retainedOther);
    EXPECT_FALSE(std::any_of(retainedOther->dependencies.begin(),retainedOther->dependencies.end(),[](const auto& dependency)
    { return dependency.value=="Assets/Settings.txt"; }));

    NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
    ED::AssetObjectRecord stale{"Stale",CA::ArtifactType::Material,"material","stale"};
    ASSERT_TRUE(NLS::Editor::AssetDatabase::AddObjectToAsset(stale, "Assets/Native.mat", assetRoots)) << Diagnostics(assetRoots);
    auto changedMeta=CA::AssetMeta::Load(CA::GetAssetMetaPath(root/"Assets/Native.mat"));
    ASSERT_TRUE(changedMeta);
    changedMeta->settings["revision"]="changed-after-staging";
    ASSERT_TRUE(changedMeta->Save(CA::GetAssetMetaPath(root/"Assets/Native.mat")));
    EXPECT_FALSE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots));
    EXPECT_NE(Diagnostics(assetRoots).find("assetdatabase-import-stale"), std::string::npos);
    const auto retained = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Native.mat", assetRoots);
    ASSERT_TRUE(retained);
    EXPECT_EQ(retained->subAssets.size(),3u);
}

TEST_F(PhysicsAssetEditorTests, ExternalProcessCommitCannotBeOverwrittenBySingleOrBatchImport)
{
    constexpr const char* childPathKey="NLS_TEST_EDITOR_ARTIFACT_DATABASE_CHILD";
    const auto externalId=CA::AssetId(Guid::NewDeterministic("editor-artifactdb-external-writer"));
    if(const auto* childPath=std::getenv(childPathKey);childPath && *childPath)
    {
        CA::ImportedAssetDB external;
        ASSERT_TRUE(external.Load(childPath))<<external.GetLastError();
        CA::ArtifactManifest manifest;
        manifest.sourceAssetId=externalId;
        manifest.targetPlatform="editor";
        external.UpsertManifest(manifest,"Assets/External.asset",CA::ArtifactRecordStatus::UpToDate);
        ASSERT_TRUE(external.SaveIfUnchanged(childPath))<<external.GetLastError();
        return;
    }
    const auto material=Make("Surface.physmat",R"({"version":1,"friction2D":0.2})");
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
    const auto observer=CA::ObserveArtifactDatabaseCommits(root/"Library/ArtifactDB");
    const auto commitExternal=[&]
    {
        Platform::ProcessRunOptions child;
        child.executable=Platform::GetCurrentExecutablePath();
        child.workingDirectory=NLS_ROOT_DIR;
        child.arguments={"--gtest_filter=PhysicsAssetEditorTests.ExternalProcessCommitCannotBeOverwrittenBySingleOrBatchImport"};
        child.environment[childPathKey]=(root/"Library/ArtifactDB").generic_string();
        for(const auto* key:{"PATH","SystemRoot","WINDIR","TMP","TEMP","LD_LIBRARY_PATH","DYLD_LIBRARY_PATH"})
            if(const auto* value=std::getenv(key)) child.environment[key]=value;
        child.timeout=std::chrono::seconds(20);
        const auto result=Platform::Run(child);
        EXPECT_TRUE(result.Succeeded())<<result.output<<result.error;
        return result.Succeeded();
    };
    for(const bool defer:{false,true})
    {
        const auto previous=Manifest(material.id).subAssets[0].contentHash;
        Write("Surface.physmat",defer ? R"({"version":1,"friction2D":0.6})" : R"({"version":1,"friction2D":0.4})");
        const auto before=observer->load();
        bool childSucceeded=false;
        if(defer)
        {
            NLS::Editor::AssetDatabase::BeginArtifactDatabaseFlushBatch(assetRoots);
            ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
            childSucceeded=commitExternal();
            EXPECT_FALSE(NLS::Editor::AssetDatabase::EndArtifactDatabaseFlushBatch(assetRoots));
        }
        else
        {
            ED::ImportProgressTracker progress;
            progress.Subscribe([&](const ED::ImportProgressEvent& event)
            {
                if(!childSucceeded && event.phase==ED::ImportPhase::Commit)
                    childSucceeded=commitExternal();
            });
            // The commit merges onto the externally updated database instead
            // of failing: both records survive and this import publishes.
            EXPECT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", progress, assetRoots));
        }
        ASSERT_TRUE(childSucceeded);
        if(defer)
        {
            EXPECT_EQ(observer->load(),before);
            EXPECT_NE(Diagnostics(assetRoots).find("assetdatabase-artifactdb-conflict"), std::string::npos);
        }
        else
        {
            EXPECT_NE(observer->load(),before);
        }
        CA::ImportedAssetDB current;
        ASSERT_TRUE(current.Load(root/"Library/ArtifactDB"));
        EXPECT_TRUE(current.BuildManifestForSource(externalId,"editor"));
        if(defer)
            EXPECT_EQ(Manifest(material.id).subAssets[0].contentHash,previous);
        else
            EXPECT_NE(Manifest(material.id).subAssets[0].contentHash,previous);
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Surface.physmat", assetRoots)) << Diagnostics(assetRoots);
        ASSERT_TRUE(current.Load(root/"Library/ArtifactDB"));
        EXPECT_TRUE(current.BuildManifestForSource(externalId,"editor"));
        EXPECT_NE(Manifest(material.id).subAssets[0].contentHash,previous);
    }
    const auto previous=Manifest(material.id).subAssets[0].contentHash;
    Write("Surface.physmat",R"({"version":1,"friction2D":0.8})");
    ED::ImportProgressTracker progress;
    bool childSucceeded=false;
    progress.Subscribe([&](const ED::ImportProgressEvent& event)
    {
        if(!childSucceeded && event.phase==ED::ImportPhase::Commit)
            childSucceeded=commitExternal();
    });
    ED::AssetPreimportScheduler scheduler;
    const ED::AssetPreimportRequest changed{ED::AssetPreimportReason::FileWatcherChanged,{"Assets/Surface.physmat"}};
    ASSERT_TRUE(scheduler.Run(assetRoots, progress, changed)) << Diagnostics(assetRoots);
    EXPECT_TRUE(childSucceeded);
    CA::ImportedAssetDB current;
    ASSERT_TRUE(current.Load(root/"Library/ArtifactDB"));
    EXPECT_TRUE(current.BuildManifestForSource(externalId,"editor"));
    EXPECT_NE(Manifest(material.id).subAssets[0].contentHash,previous);
}
#endif

TEST_F(PhysicsAssetEditorTests, CancellationDuringFinalPublicationRetainsArtifactsAndEndsTheJob)
{
    const auto mesh = Make("Hull.collisionmesh", Hull);
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Hull.collisionmesh", assetRoots)) << Diagnostics(assetRoots);
    const auto previous = Manifest(mesh.id).subAssets[0];
    for(const auto phase:{ED::ImportPhase::ArtifactWrite,ED::ImportPhase::Commit})
    {
        ED::ImportProgressTracker progress; bool cancelled=false; ED::ImportJobTerminalStatus terminal=ED::ImportJobTerminalStatus::None;
        progress.Subscribe([&](const ED::ImportProgressEvent& event)
        {
            if(event.phase==ED::ImportPhase::Finished) terminal=event.terminalStatus;
            if(event.phase==phase)
            { const auto token=progress.GetCancellationToken(event.jobId); ASSERT_TRUE(token); token->get().Cancel(); cancelled=true; }
        });
        EXPECT_FALSE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Hull.collisionmesh", progress, assetRoots));
        EXPECT_TRUE(cancelled);
        EXPECT_FALSE(progress.HasRunningJobs());
        EXPECT_EQ(terminal,ED::ImportJobTerminalStatus::Cancelled); EXPECT_EQ(Manifest(mesh.id).subAssets[0].contentHash,previous.contentHash);
    }
}

TEST_F(PhysicsAssetEditorTests, ShapeImporterPublishesReferencesReloadsAndPreservesThePreviousGroupOnInvalidSource)
{
    const auto mesh=Make("Hull.collisionmesh",Hull),material=Make("Surface.physmat",R"({"version":1,"restitution":0.1})");
    const auto text="{\"version\":1,\"shapes\":[{\"id\":7,\"type\":\"box\",\"position\":[-3,0,0]},{\"id\":19,\"type\":\"mesh\",\"mesh\":{\"guid\":\""+
        mesh.id.ToString()+"\"},\"material\":{\"guid\":\""+material.id.ToString()+"\"}}]}";
    const auto shape = Make("Compound.physshape", text);
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    for (const auto* path : {"Assets/Hull.collisionmesh", "Assets/Surface.physmat", "Assets/Compound.physshape"})
        ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset(path, assetRoots)) << Diagnostics(assetRoots);
    const auto first=Manifest(shape.id); EXPECT_EQ(first.subAssets[0].artifactType,CA::ArtifactType::PhysicsShape);
    EXPECT_EQ(std::count_if(first.dependencies.begin(),first.dependencies.end(),[](const auto& dep){return dep.kind==CA::AssetDependencyKind::ImportedArtifact;}),2);
    Install({mesh.id,material.id,shape.id});
    Engine::Scene scene; auto* collider=scene.CreateGameObject("Compound").AddComponent<Engine::PhysicsColliderComponent>();
    collider->SetShape(Engine::PhysicsColliderComponent::EColliderShape::SHAPE_ASSET);
    collider->SetShapeResource(ES::ObjectRef<EA::PhysicsShapeAsset>(ES::PersistentManager::Instance().ObjectIdentifierToInstanceID(Reference(shape.id,"physics-shape"))));
    scene.SyncTransforms(); ASSERT_TRUE(collider->IsQueryReady())<<collider->LastError(); const auto old=collider->GetShapeHandles();
    Write("Compound.physshape",R"({"version":1,"shapes":[{"id":19,"type":"sphere","radius":1,"position":[3,0,0]}]})");
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Compound.physshape", assetRoots)) << Diagnostics(assetRoots);
    Install({mesh.id,material.id,shape.id}); scene.SyncTransforms();
    ASSERT_EQ(collider->GetShapeHandles().size(),1u); for(auto handle:old) EXPECT_FALSE(scene.GetPhysicsWorld()->IsValid(handle));
    Physics::QueryHit hit; ASSERT_TRUE(scene.GetPhysicsWorld()->Read()->Raycast({3,4,0},{0,-1,0},8,hit)); EXPECT_EQ(hit.subShapeId,19u); EXPECT_NEAR(hit.position.y,1,1e-4f);
    const auto good=Manifest(shape.id).subAssets[0]; const auto handles=collider->GetShapeHandles();
    Write("Compound.physshape",R"({"version":1,"shapes":[{"id":19,"type":"sphere","radius":-1}]})");
    EXPECT_FALSE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Compound.physshape", assetRoots));
    scene.SyncTransforms();
    EXPECT_EQ(Manifest(shape.id).subAssets[0].contentHash,good.contentHash); EXPECT_EQ(collider->GetShapeHandles(),handles); EXPECT_TRUE(collider->IsQueryReady());
}

TEST_F(PhysicsAssetEditorTests, ShapeFinalPublicationRejectsSourceChangesAndCancellation)
{
    const std::string shapeText=R"({"version":1,"shapes":[{"id":7,"type":"box"}]})";
    const auto shape = Make("Compound.physshape", shapeText);
    const auto assetRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(assetRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Compound.physshape", assetRoots)) << Diagnostics(assetRoots);
    for(bool cancel:{false,true})
    {
        const auto old=Manifest(shape.id).subAssets[0]; ED::ImportProgressTracker progress; bool touched=false;
        progress.Subscribe([&](const ED::ImportProgressEvent& event)
        {
            if(touched || event.phase!=ED::ImportPhase::ArtifactWrite) return; touched=true;
            if(cancel) { const auto token=progress.GetCancellationToken(event.jobId); ASSERT_TRUE(token); token->get().Cancel(); }
            else Write("Compound.physshape",R"({"version":1,"shapes":[{"id":7,"type":"sphere"}]})");
        });
        EXPECT_FALSE(NLS::Editor::AssetDatabase::ReimportAsset("Assets/Compound.physshape", progress, assetRoots));
        EXPECT_TRUE(touched);
        EXPECT_FALSE(progress.HasRunningJobs());
        EXPECT_EQ(Manifest(shape.id).subAssets[0].contentHash,old.contentHash); Write("Compound.physshape",shapeText);
    }
}
