#include <Engine/ECS/RenderWorld.h>
#include <Engine/ECS/RuntimeWorld.h>
#include <Engine/ECS/Baking.h>
#include <Engine/GameObject.h>
#include <Engine/SceneSystem/Scene.h>
#include <Engine/Components/MeshFilter.h>
#include <Engine/Components/MeshRenderer.h>
#include <Engine/Components/SpriteRendererComponent.h>
#include <Engine/Rendering/SceneProxySourceRegistry.h>
#include <Engine/Rendering/SceneRenderStore.h>
#include <Engine/Rendering/RenderScene.h>
#include <Rendering/Resources/Shader.h>
#include <Rendering/Context/Driver.h>
#include <Rendering/Context/DriverAccess.h>
#include <Rendering/Settings/DriverSettings.h>
#include <Rendering/Settings/GraphicsBackendUtils.h>
#include <Engine/Assets/AssetLoadService.h>
#include <Rendering/Assets/MeshArtifact.h>
#include <fstream>
#include <Engine/Serialize/ObjectGraphDocument.h>
#include <Core/ServiceLocator.h>
#include <Core/ResourceManagement/MeshManager.h>
#include <Core/ResourceManagement/MaterialManager.h>
#include <Core/ResourceManagement/TextureManager.h>
#include <Core/ResourceManagement/ShaderManager.h>
#include <ECS/Serialization/WorldArchive.h>
#include "Tests/Support/RenderingThreadTestHelpers.h"
#include <gtest/gtest.h>
#include <future>

namespace
{
using namespace NLS;
using namespace NLS::ECS;
using namespace NLS::Engine;
namespace EA = NLS::Engine;
namespace ER = NLS::Engine;
namespace RM = NLS::Core;
using Scene = NLS::Engine::Scene;
struct HeadlessDriver
{
    std::unique_ptr<Render::Driver> driver;
    explicit HeadlessDriver(const Render::EGraphicsBackend backend = Render::EGraphicsBackend::NONE)
    {
        Render::DriverSettings settings; settings.graphicsBackend=backend;
        driver=std::make_unique<Render::Driver>(settings);
        if (backend != Render::EGraphicsBackend::NONE)
            Render::DriverTestAccess::PauseThreadedRenderingWorkers(*driver);
        Core::ServiceLocator::Provide<Render::Driver>(*driver);
    }
    ~HeadlessDriver() { Core::ServiceLocator::Remove<Render::Driver>(); }
};
struct Services
{
    HeadlessDriver driver;
    RM::ResourceLifetimeRegistry lifetime;
    RM::MeshManager meshes;
    RM::MaterialManager materials;
    RM::TextureManager textures;
    RM::ShaderManager shaders;
    const Core::AssetId asset = Core::AssetId::New();
    std::shared_ptr<EA::RuntimeAssetDatabase> database;
    std::shared_ptr<AssetLoadService> loader;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("NullusECSRender-" + asset.ToString());
    std::shared_ptr<IRenderResourceResolver> resolver;
    RenderAssetReference reference;
    explicit Services(const Render::EGraphicsBackend backend = Render::EGraphicsBackend::NONE)
        : driver(backend)
    {
        const std::vector<Render::Vertex> vertices{
            {{-1,-1,0},{0,0},{0,0,1},{1,0,0},{0,1,0}},
            {{1,-1,0},{1,0},{0,0,1},{1,0,0},{0,1,0}},
            {{0,1,0},{0.5f,1},{0,0,1},{1,0,0},{0,1,0}}};
        Render::MeshArtifactData geometry{vertices, {0,1,2}, 0};
        Render::MeshArtifactBundle bundle;
        bundle.lodResources = {{geometry, 1.0f}, {geometry, 0.25f}};
        bundle.minLOD = 1u;
        Core::SerializedFileMetadata metadata;
        metadata.artifactType = Core::ArtifactType::Mesh;
        metadata.schemaName = "mesh";
        metadata.schemaVersion = Core::ArtifactSchemaVersion(metadata.artifactType);
        metadata.sourceAssetId = asset;
        metadata.subAssetKey = "mesh:first";
        const auto bytes = Core::WriteSerializedFile(metadata, Render::SerializeMeshArtifactBundle(bundle));
        const auto storageHash = Core::BuildArtifactStorageFileName(bytes.data(), bytes.size());
        const auto path = std::filesystem::path("Library/Artifacts") / Core::BuildArtifactStorageRelativePath(storageHash);
        std::filesystem::create_directories((root/path).parent_path());
        std::ofstream(root/path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        EA::RuntimeAssetManifest manifest; manifest.targetPlatform="win64";
        manifest.entries.push_back({asset,"mesh:first",Core::ArtifactType::Mesh,"mesh",path.generic_string(),
            "sha256:" + storageHash,{}});
        database=std::make_shared<EA::RuntimeAssetDatabase>(std::move(manifest));
        loader = std::make_shared<AssetLoadService>(database, root, &lifetime);
        BindPublishedGpuAssets(loader, meshes, materials, textures, shaders,
            NLS::Engine::PublishedArtifactMissPolicy::AllowSourceFallback);
        Core::ServiceLocator::Provide<RM::ResourceLifetimeRegistry>(lifetime);
        Core::ServiceLocator::Provide<RM::MeshManager>(meshes);
        Core::ServiceLocator::Provide<RM::MaterialManager>(materials);
        Core::ServiceLocator::Provide<EA::RuntimeAssetDatabase>(*database);
        resolver=CreateRenderResourceResolver(loader.get());
        reference={asset.ToString(),"mesh:first"};
    }
    ~Services()
    {
        resolver.reset();
        std::filesystem::remove_all(root);
        Core::ServiceLocator::Remove<EA::RuntimeAssetDatabase>();
        Core::ServiceLocator::Remove<RM::MaterialManager>();
        Core::ServiceLocator::Remove<RM::MeshManager>();
        Core::ServiceLocator::Remove<RM::ResourceLifetimeRegistry>();
    }
};
Entity MeshEntity(World& world, const RenderAssetReference& asset, float x=0)
{
    auto entity=world.CreateEntity(); AddTransform(world,entity,{{x,0,0}});
    MeshRender render; render.mesh=asset; world.AddComponent<MeshRender>(entity,std::move(render));
    world.Systems().RunPhase(SystemPhase::LateUpdate,{}); return entity;
}
template<class T> Engine::ObjectRef<T> AuthoringReference(const Guid& guid,const std::string& key)
{
    const auto identifier=Engine::ObjectIdentifier::Asset(Engine::AssetId(guid),
        Engine::MakeLocalIdentifierInFile(guid,key));
    return Engine::ObjectRef<T>(Engine::PersistentManager::Instance().ObjectIdentifierToInstanceID(identifier));
}

TEST(ECSRender, ArchiveTracksDistinctSubAssetsUnderTheSameGuidAndPreservesEnablement)
{
    World world; RegisterTransformComponents(world); RegisterRenderComponents(world);
    const auto guid=Guid::New().ToString();
    const auto entity=world.CreateEntity(); AddTransform(world,entity,{{4,0,0}});
    MeshRender mesh; mesh.mesh={guid,"mesh:left"}; mesh.material={guid,"material:blue"};
    world.AddComponent<MeshRender>(entity,mesh); world.SetEnabled<MeshRender>(entity,false);
    auto document=WorldArchive::CaptureAll(world); ASSERT_EQ(document.resources.size(),2u);
    EXPECT_EQ(document.resources[0].guid,document.resources[1].guid);
    EXPECT_NE(document.resources[0].subAssetKey,document.resources[1].subAssetKey);
    document=WorldArchive::Parse(WorldArchive::Encode(document));
    World loaded; RegisterTransformSystem(loaded); RegisterRenderComponents(loaded);
    const auto result=WorldArchive::Instantiate(loaded,document,{.resolveResource=[&](const ResourceDependency& dependency)
        { return dependency.guid==guid && (dependency.subAssetKey=="mesh:left" || dependency.subAssetKey=="material:blue"); }});
    ASSERT_EQ(result.entities.size(),1u); EXPECT_EQ(loaded.ReadComponent<MeshRender>(result.entities[0]),mesh);
    EXPECT_FALSE(loaded.IsEnabled<MeshRender>(result.entities[0]));
    World rejected; RegisterTransformComponents(rejected); RegisterRenderComponents(rejected);
    EXPECT_THROW(WorldArchive::Instantiate(rejected,document,{.resolveResource=[](const ResourceDependency& d)
        { return d.subAssetKey!="material:blue"; }}),std::invalid_argument);
    EXPECT_EQ(rejected.GetEntityCount(),0u);
}
TEST(ECSRender, GuidOnlyResourceDocumentsRetainTheirOriginalVersionOneEncoding)
{
    WorldDocument document; document.resources={{Guid::New().ToString(),"v1"}};
    const auto text=WorldArchive::Encode(document);
    EXPECT_EQ(text.find("sub_asset_key"),std::string::npos);
    EXPECT_TRUE(WorldArchive::Parse(text).resources[0].subAssetKey.empty());
    document.resources.push_back(document.resources[0]);
    EXPECT_THROW(WorldArchive::Encode(document),std::invalid_argument);
}
TEST(ECSRender, CodecRejectsUndeclaredSubAssetsInvalidModesAndOutOfRangeLayers)
{
    World world; RegisterRenderComponents(world);
    const auto type=world.GetComponentType<SpriteRender>().id;
    const auto codec=world.GetRegistry().GetCodec(type); ASSERT_TRUE(codec);
    const auto guid=Guid::New().ToString(); std::unordered_map<Entity,std::string,EntityHash> ids;
    std::vector<ResourceDependency> dependencies;
    EntityWriteContext write(ids,dependencies);
    SpriteRender source; source.sprite={guid,"sprite:hero"}; source.size={3,2};
    auto json=codec->encode(&source,write);
    std::unordered_map<std::string,Entity> entities;
    EntityReadContext read(entities,dependencies); SpriteRender copy;
    codec->decode(&copy,json,read); EXPECT_EQ(copy,source);
    json["sprite"]["sub_asset_key"]="sprite:other";
    EXPECT_THROW(codec->decode(&copy,json,read),std::invalid_argument);
    json=codec->encode(&source,write); json["layer"]=-1;
    EXPECT_THROW(codec->decode(&copy,json,read),std::invalid_argument);
    json["layer"]=0; json["mode"]=256;
    EXPECT_THROW(codec->decode(&copy,json,read),std::invalid_argument);
}
TEST(ECSRender, LegacySpriteBakesPersistentSubAssetReferencesAndRebuildsOnlyOnChangedInputs)
{
    Services services; Scene scene; auto& object=scene.CreateGameObject("sprite");
    const auto spriteGuid=Guid::New(); const std::string key="sprite:hero";
    EA::RuntimeAssetManifest manifest; manifest.targetPlatform="win64";
    manifest.entries.push_back({Core::AssetId(spriteGuid),key,Core::ArtifactType::Sprite,"sprite","sprite.bin","sprite-v1",{}});
    EA::RuntimeAssetDatabase sprites(std::move(manifest)); Core::ServiceLocator::Provide<EA::RuntimeAssetDatabase>(sprites);
    auto* component=object.AddComponent<Engine::SpriteRendererComponent>();
    component->SetSpriteReference(AuthoringReference<EA::SpriteAsset>(spriteGuid,key));
    World schemas; RegisterTransformComponents(schemas); RegisterRenderComponents(schemas);
    BakingPipeline pipeline(schemas.GetRegistryLifetime()); RegisterTransformBaker(pipeline); RegisterRenderBakers(pipeline);
    BakingOptions options; options.resourceReferenceRevision=[&](const Guid& id,std::string_view sub)->std::optional<std::string>
        { return id==spriteGuid && sub==key ? std::optional("sprite-v1") : std::nullopt; };
    auto first=pipeline.Bake(CaptureSceneBakingSources(scene),options); ASSERT_TRUE(first.succeeded)<<testing::PrintToString(first.diagnostics);
    ASSERT_EQ(first.artifact->resources.size(),1u); EXPECT_EQ(first.artifact->resources[0].subAssetKey,key);
    const auto same=pipeline.Bake(CaptureSceneBakingSources(scene),options); EXPECT_EQ(same.statistics.rebuilt,0u);
    component->SetFlipX(true); component->SetOrderInLayer(7); component->SetEnabled(false);
    const auto changed=pipeline.Bake(CaptureSceneBakingSources(scene),options); ASSERT_TRUE(changed.succeeded);
    EXPECT_EQ(changed.statistics.rebuilt,1u);
    auto target=World({},schemas.GetRegistryLifetime());
    const auto instance=WorldArchive::Instantiate(target,*changed.artifact,{.resolveResource=[](const auto&){return true;}});
    const auto& render=target.ReadComponent<SpriteRender>(instance.entities.at(0));
    EXPECT_TRUE(render.flipX); EXPECT_EQ(render.orderInLayer,7); EXPECT_FALSE(render.visible);
    ASSERT_TRUE(object.RemoveComponent(component));
    const auto removed=pipeline.Bake(CaptureSceneBakingSources(scene),options); ASSERT_TRUE(removed.succeeded);
    EXPECT_EQ(removed.statistics.removed,1u);
}
TEST(ECSRender, NativeEntitiesPublishWithoutCreatingGameObjectsAndReuseUnchangedFrames)
{
    Services services; Scene scene; World world; RegisterTransformSystem(world);
    RenderWorld renderer(world,services.resolver); renderer.AttachScene(scene);
    const auto entity=MeshEntity(world,services.reference,7);
    auto first=renderer.Capture(); ASSERT_EQ(first->meshes.size(),1u);
    EXPECT_TRUE(scene.GetGameObjects().empty()); EXPECT_EQ(first->meshes[0].entity,entity);
    EXPECT_FLOAT_EQ(first->meshes[0].transform.worldMatrix.data[3],7);
    const auto revision=scene.GetRenderContentRevision();
    EXPECT_EQ(renderer.Capture(),first); EXPECT_EQ(scene.GetRenderContentRevision(),revision);
    const auto frames=CaptureSceneRenderSnapshots(scene); ASSERT_EQ(frames.size(),1u); EXPECT_EQ(frames[0],first);
    auto loaded = services.loader->Load<Render::Mesh>({services.asset, "mesh:first"});
    ASSERT_TRUE(loaded);
    std::string identityError;
    const auto resolved = services.resolver->ResolveMesh(services.reference, {}, identityError);
    EXPECT_EQ(resolved.mesh, loaded.Get()) << identityError;
    EXPECT_EQ(services.meshes.GetResource(resolved.meshPath), loaded.Get());
    services.meshes.UnloadResource(resolved.meshPath);
    EXPECT_EQ(resolved.meshHandle->Get(), loaded.Get());
    EXPECT_EQ(loaded->GetLODCount(), 2u);
    EXPECT_EQ(loaded->GetMinLOD(), 1u);
    std::string error; EXPECT_FALSE(services.resolver->ResolveMesh({services.asset.ToString(),"mesh:missing"},{},error).mesh);
    EXPECT_FALSE(error.empty());
}
TEST(ECSRender, ManagerFirstAndManifestReferenceShareOnePublishedMesh)
{
    Services services(Render::GetPlatformDefaultGraphicsBackend());
    const auto* entry = services.database->Resolve({services.asset, "mesh:first"});
    ASSERT_NE(entry, nullptr);
    auto* mesh = services.meshes.PrewarmArtifact(entry->artifactPath);
    if (mesh == nullptr)
    {
        NLS::Engine::AssetLoadError error;
        const auto direct = services.loader->LoadPublishedPath<Render::Mesh>(entry->artifactPath, error);
        FAIL() << "Mesh manager prewarm returned null; direct published load has handle="
               << (direct.has_value() && static_cast<bool>(*direct))
               << ", service error=" << static_cast<int>(error.code) << ": " << error.message;
    }
    const auto loaded = services.loader->Load<Render::Mesh>({services.asset, entry->subAssetKey});
    ASSERT_TRUE(loaded);
    EXPECT_EQ(mesh, loaded.Get());
    EXPECT_EQ(services.meshes.GetResource((services.root/entry->artifactPath).string()), mesh);
}

TEST(ECSRender, AuthoringHlodScopeBakesAndPublishesToChildren)
{
    Services services; Scene scene;
    auto& cluster = scene.CreateGameObject("Cluster");
    cluster.SetLargeSceneHLODMetadata(std::string(
        "{\"children\":[\"node/child\"],\"clusterKey\":\"node/cluster\","
        "\"proxySubAssetKey\":\"hlod-proxy:node/cluster\",\"source\":\"imported-hierarchy\"}"));
    auto& child = scene.CreateGameObject("Child");
    child.SetParent(cluster); child.SetSourceObjectKey("node/child");
    auto* filter=child.AddComponent<Engine::MeshFilter>();
    filter->SetMeshReference(AuthoringReference<Render::Mesh>(services.asset.GetGuid(),"mesh:first"));
    child.AddComponent<Engine::MeshRenderer>();

    World schemas; RegisterTransformComponents(schemas); RegisterRenderComponents(schemas);
    BakingPipeline pipeline(schemas.GetRegistryLifetime()); RegisterTransformBaker(pipeline); RegisterRenderBakers(pipeline);
    BakingOptions options; options.resourceReferenceRevision=[&](const Guid& guid,std::string_view key)->std::optional<std::string>
        { return guid==services.asset.GetGuid() && key=="mesh:first" ? std::optional(std::string("mesh-version")) : std::nullopt; };
    auto result=pipeline.Bake(CaptureSceneBakingSources(scene),options);
    ASSERT_TRUE(result.succeeded)<<testing::PrintToString(result.diagnostics);

    // The archive must carry a HlodScope on the cluster entity and the child's
    // authoring sourceObjectKey, so the runtime can resolve the cluster.
    World target({},schemas.GetRegistryLifetime());
    auto instance=WorldArchive::Instantiate(target,*result.artifact,{.resolveResource=[](const auto&){return true;}});
    bool sawScope=false, sawChildKey=false;
    for (auto entity : instance.entities)
    {
        if (const auto* scope=target.TryGetComponent<HlodScope>(entity); scope!=nullptr && !scope->metadata.empty())
            sawScope=true;
        if (const auto* render=target.TryGetComponent<MeshRender>(entity); render!=nullptr && render->sourceObjectKey=="node/child")
            sawChildKey=true;
    }
    EXPECT_TRUE(sawScope) << "The owning node must bake an HlodScope component.";
    EXPECT_TRUE(sawChildKey) << "The child mesh must bake its authoring sourceObjectKey.";
}

TEST(ECSRender, RenderWorldResolvesHlodScopeThroughParentChain)
{
    Services services; Scene scene;
    World world; RegisterTransformSystem(world); RenderWorld renderer(world,services.resolver); renderer.AttachScene(scene);
    auto scopeEntity=world.CreateEntity(); AddTransform(world,scopeEntity,{});
    HlodScope scope; scope.metadata=std::string(
        "{\"children\":[\"node/child\"],\"clusterKey\":\"node/cluster\","
        "\"proxySubAssetKey\":\"hlod-proxy:node/cluster\",\"source\":\"imported-hierarchy\"}");
    world.AddComponent<HlodScope>(scopeEntity,scope);
    auto child=world.CreateEntity(); AddTransform(world,child,{},scopeEntity);
    MeshRender render; render.mesh=services.reference; render.sourceObjectKey="node/child";
    world.AddComponent<MeshRender>(child,std::move(render));
    world.Systems().RunPhase(SystemPhase::LateUpdate,{});

    const auto snapshot=renderer.Capture();
    ASSERT_EQ(snapshot->meshes.size(),1u);
    EXPECT_EQ(snapshot->meshes.front().payload.sourceObjectKey, "node/child");
    EXPECT_NE(snapshot->meshes.front().payload.hlodScopeRootInstanceId, 0u);
    EXPECT_FALSE(snapshot->meshes.front().payload.hlodScopeMetadata.empty());
}

TEST(ECSRender, MeshBakingUsesTheNativeAssetSlotAndCapturesAuthoringVisibility)
{
    Services services; Scene scene; auto& object=scene.CreateGameObject("mesh");
    auto* filter=object.AddComponent<Engine::MeshFilter>();
    filter->SetMeshReference(AuthoringReference<Render::Mesh>(services.asset.GetGuid(),"mesh:first"));
    object.AddComponent<Engine::MeshRenderer>(); object.SetLayer(3);
    World schemas; RegisterTransformComponents(schemas); RegisterRenderComponents(schemas);
    BakingPipeline pipeline(schemas.GetRegistryLifetime()); RegisterTransformBaker(pipeline); RegisterRenderBakers(pipeline);
    BakingOptions options; options.resourceReferenceRevision=[&](const Guid& guid,std::string_view key)->std::optional<std::string>
        { return guid==services.asset.GetGuid() && key=="mesh:first" ? std::optional("mesh-version") : std::nullopt; };
    auto first=pipeline.Bake(CaptureSceneBakingSources(scene),options);
    ASSERT_TRUE(first.succeeded)<<testing::PrintToString(first.diagnostics);
    World target({},schemas.GetRegistryLifetime());
    auto instance=WorldArchive::Instantiate(target,*first.artifact,{.resolveResource=[](const auto&){return true;}});
    EXPECT_EQ(target.ReadComponent<MeshRender>(instance.entities[0]).mesh,services.reference);
    EXPECT_EQ(target.ReadComponent<MeshRender>(instance.entities[0]).layer,3u);
    object.SetActive(false);
    const auto disabled=pipeline.Bake(CaptureSceneBakingSources(scene),options); ASSERT_TRUE(disabled.succeeded);
    auto hidden=WorldArchive::Instantiate(target,*disabled.artifact,{.resolveResource=[](const auto&){return true;}});
    EXPECT_FALSE(target.ReadComponent<MeshRender>(hidden.entities[0]).visible);
}
TEST(ECSRender, InvalidLiveComponentValuesAreDiagnosedBeforeTheyReachTheRenderer)
{
    Services services; World world; RegisterTransformSystem(world); RenderWorld renderer(world,services.resolver);
    const auto entity=MeshEntity(world,services.reference);
    ASSERT_EQ(renderer.Capture()->meshes.size(),1u);
    world.WriteComponent<MeshRender>(entity).layer=100;
    EXPECT_TRUE(renderer.Capture()->meshes.empty()); EXPECT_FALSE(renderer.Diagnostics().empty());
    world.WriteComponent<MeshRender>(entity).layer=0;
    world.WriteComponent<WorldTransform>(entity).matrix[3]=std::numeric_limits<float>::infinity();
    EXPECT_TRUE(renderer.Capture()->meshes.empty()); EXPECT_FALSE(renderer.Diagnostics().empty());
}
TEST(ECSRender, ExistingProxyRegistryEmitsAddTransformUpdateDisableAndRemoveForNativeEntities)
{
    Services services; Scene scene; World world; RegisterTransformSystem(world);
    RenderWorld renderer(world,services.resolver); renderer.AttachScene(scene);
    const auto entity=MeshEntity(world,services.reference,2); renderer.Capture();
    ER::SceneProxySourceRegistry registry;
    auto add=registry.Collect(scene,{},1); ASSERT_EQ(add.commands.size(),1u); EXPECT_EQ(add.commands[0].kind,ER::SceneProxyCommandKind::Add);
    const auto handle=add.commands[0].handle; EXPECT_TRUE(registry.Collect(scene,{},2).commands.empty());
    world.WriteComponent<LocalTransform>(entity).position[0]=9;
    world.Systems().RunPhase(SystemPhase::LateUpdate,{}); renderer.Capture();
    auto update=registry.Collect(scene,{},3); ASSERT_EQ(update.commands.size(),1u);
    EXPECT_EQ(update.commands[0].kind,ER::SceneProxyCommandKind::UpdateTransform); EXPECT_EQ(update.commands[0].handle,handle);
    EXPECT_FLOAT_EQ(update.commands[0].transform.worldPosition.x,9);
    world.SetEnabled<MeshRender>(entity,false); renderer.Capture();
    const auto disabled=registry.Collect(scene,{},4); ASSERT_EQ(disabled.commands.size(),1u); EXPECT_EQ(disabled.commands[0].kind,ER::SceneProxyCommandKind::Remove);
    world.SetEnabled<MeshRender>(entity,true); renderer.Capture();
    const auto enabled=registry.Collect(scene,{},5); ASSERT_EQ(enabled.commands.size(),1u); EXPECT_NE(enabled.commands[0].handle,handle);
    world.DestroyEntity(entity); renderer.Capture();
    EXPECT_EQ(registry.Collect(scene,{},6).commands.at(0).kind,ER::SceneProxyCommandKind::Remove);
}
TEST(ECSRender, WorldSwitchStopAndEntityGenerationCannotAliasLegacyObjectsOrOtherWorlds)
{
    Services services; Scene first,second; World a,b; RegisterTransformSystem(a); RegisterTransformSystem(b);
    RenderWorld one(a,services.resolver),two(b,services.resolver); one.AttachScene(first); two.AttachScene(first);
    const auto original=MeshEntity(a,services.reference),other=MeshEntity(b,services.reference);
    auto old=one.Capture(); auto another=two.Capture(); ASSERT_EQ(CaptureSceneRenderSnapshots(first).size(),2u);
    const auto owner=old->meshes[0].payload.ownerInstanceId;
    EXPECT_NE(owner,another->meshes[0].payload.ownerInstanceId);
    EXPECT_NE(owner,uint64_t(first.CreateGameObject("legacy").GetInstanceID()));
    a.DestroyEntity(original); const auto recycled=MeshEntity(a,services.reference); auto fresh=one.Capture();
    EXPECT_NE(recycled,original); EXPECT_NE(fresh->meshes[0].payload.ownerInstanceId,owner);
    EXPECT_EQ(old->meshes[0].entity,original);
    one.AttachScene(second); one.Capture(); EXPECT_EQ(CaptureSceneRenderSnapshots(first).size(),1u);
    EXPECT_EQ(CaptureSceneRenderSnapshots(second).size(),1u); two.Stop();
    EXPECT_TRUE(CaptureSceneRenderSnapshots(first).empty());
    static_cast<void>(other);
}
TEST(ECSRender, ImmutableMeshSnapshotRetainsARealResourceLeaseAfterWorldDestruction)
{
    Services services; std::shared_ptr<const RenderSnapshot> retained;
    {
        World world; RegisterTransformSystem(world); RenderWorld renderer(world,services.resolver);
        MeshEntity(world,services.reference); retained=renderer.Capture();
    }
    ASSERT_EQ(retained->meshes.size(),1u);
    const auto& binding=retained->meshes[0].payload.resources;
    ASSERT_TRUE(binding.meshHandle); EXPECT_EQ(binding.meshHandle->Get(),binding.mesh);
    EXPECT_EQ(binding.mesh->GetIndexCount(),3u);
    retained.reset();
}
TEST(ECSRender, RuntimePresentationPublishesOnceAndStopWithdrawsOnlyItsWorld)
{
    Services services; Scene scene; RuntimeWorld runtime; RegisterTransformSystem(runtime.GetWorld());
    runtime.AttachScene(scene); runtime.EnableRendering(services.resolver);
    MeshEntity(runtime.GetWorld(),services.reference,4);
    EXPECT_TRUE(CaptureSceneRenderSnapshots(scene).empty());
    runtime.RunPhase(SystemPhase::Presentation,{});
    ASSERT_EQ(CaptureSceneRenderSnapshots(scene).size(),1u); runtime.Stop();
    EXPECT_TRUE(CaptureSceneRenderSnapshots(scene).empty());
}
TEST(ECSRender, WorkerThreadsCannotReadOrPublishLiveWorldRendering)
{
    Services services; World world; RenderWorld renderer(world,services.resolver);
    auto result=std::async(std::launch::async,[&] { EXPECT_THROW(renderer.Capture(),std::logic_error); }); result.get();
}
TEST(ECSRender, NativeMeshEntersTheExistingVisibilityAndDrawCacheWithoutAPresentationObject)
{
    Services services; Scene scene; World world; RegisterTransformSystem(world);
    auto* shader=Render::Shader::CreateForTesting("ECSNativeMesh.shader");
    struct DestroyShader { Render::Shader*& value; ~DestroyShader(){Render::Shader::DestroyForTesting(value);} } cleanup{shader};
    Render::Material material; material.SetShader(shader);
    RenderWorld renderer(world,services.resolver); renderer.AttachScene(scene);
    const auto entity=MeshEntity(world,services.reference,6);
    world.WriteComponent<MeshRender>(entity).frustumBehaviour=0;
    renderer.Capture();
    ER::RenderScene sceneRenderer;
    ER::RenderSceneSyncOptions options; options.defaultMaterial=&material;
    auto request=sceneRenderer.BeginSynchronize(scene,options); ASSERT_TRUE(request.IsValid());
    Tests::CompleteSceneSynchronizationForTest(sceneRenderer,std::move(request),options);
    Tests::RunOnRenderThread([&]
    {
        EXPECT_EQ(sceneRenderer.GetPrimitiveCount(),1u);
        const auto queues=sceneRenderer.GatherVisibleCommands();
        EXPECT_EQ(queues.opaques.size(),1u);
    });
    EXPECT_TRUE(scene.GetGameObjects().empty());
    world.DestroyEntity(entity); renderer.Capture();
    Tests::SynchronizeSceneForTest(sceneRenderer,scene,options);
    Tests::RunOnRenderThread([&] { EXPECT_EQ(sceneRenderer.GetPrimitiveCount(),0u); });
}
}
