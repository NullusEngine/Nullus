#include <Cook/ModelCooker.h>
#include <Rendering/Assets/MeshArtifact.h>
#include <Engine/Assets/ModelPrefabBuilder.h>
#include <Cook/CookTypes.h>
#include <Assets/ImportedAssetDB.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <Rendering/Assets/SceneImportPipeline.h>
#include <Animation/Graph.h>
#include <ModelImport/IModelParser.h>
#include <Rendering/Assets/AnimationArtifacts.h>
#include <ModelImport/AssimpParser.h>
#include <Assets/AssetMeta.h>
#include <Assets/ArtifactManifest.h>
#include <Assets/ContentSource.h>
#include <Assets/NpakArchive.h>
#include <Rendering/Assets/ShaderArtifact.h>
#include <Rendering/Resources/Loaders/ShaderLoader.h>
#include <Rendering/Resources/IndexedObjectDataShaderSupport.h>
#include <Json/json.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>


using namespace NLS::Core;
namespace
{
using Json=nlohmann::json;

std::filesystem::path ShaderArtifactPath(const std::vector<uint8_t>& bytes)
{
    const auto hash = BuildArtifactStorageFileName(bytes.data(), bytes.size());
    return std::filesystem::path("Artifacts") / BuildArtifactStorageRelativePath(hash);
}

struct ScopedArtifactAuthorization
{
    explicit ScopedArtifactAuthorization(const std::filesystem::path& path)
    {
        ClearRuntimeArtifactAuthorization();
        RegisterRuntimeAuthorizedArtifactPath(path.generic_string());
        SetRuntimeArtifactAuthorizationEnabled(true);
    }

    ~ScopedArtifactAuthorization() { ClearRuntimeArtifactAuthorization(); }
};

struct AnimationFixture:testing::Test
{
    std::filesystem::path root;
    void SetUp()override{root=std::filesystem::temp_directory_path()/("NullusAnimation-"+NLS::Guid::New().ToString());std::filesystem::create_directories(root);}
    void TearDown()override{std::error_code ignored;std::filesystem::remove_all(root,ignored);}
    std::filesystem::path Gltf(bool glb=false,bool sparse=false)
    {
        std::vector<uint8_t> bytes;Json views=Json::array(),accessors=Json::array();
        auto accessor=[&](auto values,uint32_t component,const char* type,size_t count)
        {
            while(bytes.size()%4)bytes.push_back(0);const auto start=bytes.size();const auto* begin=reinterpret_cast<const uint8_t*>(values.data());bytes.insert(bytes.end(),begin,begin+values.size()*sizeof(values[0]));
            views.push_back({{"buffer",0},{"byteOffset",start},{"byteLength",bytes.size()-start}});accessors.push_back({{"bufferView",views.size()-1},{"componentType",component},{"type",type},{"count",count}});return accessors.size()-1;
        };
        auto positions=accessor(std::vector<float>{0,0,0,1,0,0,0,1,0},5126,"VEC3",3);
        auto joints=accessor(std::vector<uint16_t>{0,0,0,0,0,0,0,0,0,0,0,0},5123,"VEC4",3);
        auto weights=accessor(std::vector<uint16_t>{65535,0,0,0,65535,0,0,0,65535,0,0,0},5123,"VEC4",3);accessors[weights]["normalized"]=true;
        auto times=accessor(std::vector<float>{0,1},5126,"SCALAR",2);
        auto translations=accessor(std::vector<float>{0,0,0,2,0,0},5126,"VEC3",2);
        if(sparse)
        {
            auto indices=accessor(std::vector<uint8_t>{1},5121,"SCALAR",1),values=accessor(std::vector<float>{3,0,0},5126,"VEC3",1);
            accessors[translations]["sparse"]={{"count",1},{"indices",{{"bufferView",accessors[indices]["bufferView"]},{"componentType",5121}}},{"values",{{"bufferView",accessors[values]["bufferView"]}}}};
        }
        Json j{{"asset",{{"version","2.0"}}},{"buffers",Json::array({{{"byteLength",bytes.size()}}})},{"bufferViews",views},{"accessors",accessors},
            {"nodes",Json::array({{{"name","root"}},{{"name","mesh"},{"mesh",0},{"skin",0}}})},
            {"skins",Json::array({{{"name","Skin"},{"joints",{0}}}})},
            {"meshes",Json::array({{{"name","Triangle"},{"primitives",Json::array({{{"attributes",{{"POSITION",positions},{"JOINTS_0",joints},{"WEIGHTS_0",weights}}}}})}}})},
            {"animations",Json::array({{{"name","Move"},{"samplers",Json::array({{{"input",times},{"output",translations}}})},{"channels",Json::array({{{"sampler",0},{"target",{{"node",0},{"path","translation"}}}}})}}})}};
        const auto path=root/(glb?"triangle.glb":"triangle.gltf");
        if(!glb)
        {
            j["buffers"][0]["uri"]="triangle%20data.bin";std::ofstream data(root/"triangle data.bin",std::ios::binary);data.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());data.close();std::ofstream(path)<<j.dump();
        }
        else
        {
            auto json=j.dump();while(json.size()%4)json+=' ';while(bytes.size()%4)bytes.push_back(0);
            std::ofstream file(path,std::ios::binary);auto u32=[&](uint32_t v){file.write(reinterpret_cast<const char*>(&v),4);};
            u32(0x46546c67);u32(2);u32(uint32_t(28+json.size()+bytes.size()));u32(uint32_t(json.size()));u32(0x4e4f534a);file.write(json.data(),json.size());u32(uint32_t(bytes.size()));u32(0x004e4942);file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
        }
        return path;
    }
};
TEST_F(AnimationFixture, StagedBuiltinMeshRemainsReadableWithoutItsSource)
{
    const auto engine = root / "Engine";
    const auto player = root / "Data" / "User";
    std::filesystem::create_directories(engine / "Models");
    const auto source = engine / "Models" / "Test.obj";
    std::ofstream(source) << "o T\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    std::string error;
    ASSERT_TRUE(NLS::Cook::PrepareBuiltinMeshes(engine, player, &error)) << error;
    ASSERT_TRUE(std::filesystem::remove(source));
    const auto file = player / "Library" / "BuiltinArtifacts" / "Models" / NLS::Core::BuildArtifactStorageFileName("BuiltinMeshArtifact:Models/Test.obj");
    const auto mesh = NLS::Render::LoadMeshArtifact(file);
    ASSERT_TRUE(mesh);
    EXPECT_EQ(mesh->vertices.size(), 3u);
    EXPECT_EQ(mesh->indices.size(), 3u);
}

TEST_F(AnimationFixture, StableSkinnedMeshKeysPreservePrimitiveOwners)
{
    using namespace NLS;
    const auto source = Gltf();
    Json gltf;
    {
        std::ifstream input(source);
        input >> gltf;
    }
    auto& primitives = gltf["meshes"][0]["primitives"];
    auto second = primitives.at(0);
    gltf["materials"] = Json::array({{{"name", "A"}}, {{"name", "B"}}});
    primitives[0]["material"] = 0;
    second["material"] = 1;
    primitives.push_back(second);
    std::ofstream(source) << gltf.dump();
    Render::ModelReadRequest request{source, Core::AssetId::New()};
    request.cacheDirectory = root / "Library" / "ModelCache";
    request.sourceHash = Core::BuildArtifactStorageFileNameFromFile(source);
    for (bool cached : {false, true})
    {
        auto result = Render::ReadModelSource(request);
        ASSERT_TRUE(result.document) << result.error;
        EXPECT_EQ(result.reusedDocument, cached);
        auto& scene = result.document->scene;
        Core::ImportedAssetDB database;
        std::string error;
        ASSERT_TRUE(Render::AttachAnimationSceneData(source, scene, database, root, "editor", error)) << error;
        ASSERT_TRUE(Render::StabilizeModelSubAssetIdentities(scene, nullptr, error)) << error;
        ASSERT_TRUE(scene.animationData);
        ASSERT_EQ(scene.animationData->meshes.size(), 2u);
        for (size_t i = 0; i < 2; ++i)
        {
            const auto& mesh = scene.animationData->meshes[i];
            EXPECT_TRUE(mesh.id.starts_with("id/"));
            ASSERT_TRUE(scene.skinnedMeshSections.contains(mesh.id));
            EXPECT_EQ(scene.skinnedMeshSections.at(mesh.id), i);
        }
        const auto prefab = Engine::BuildGeneratedModelPrefab(scene, Render::GenerateSceneSubAssets(scene), {});
        const auto& objects = prefab.artifact.graph.objects;
        for (size_t i = 0; i < 2; ++i)
        {
            const auto target = "mesh Primitive " + std::to_string(i);
            const auto owner = std::find_if(objects.begin(), objects.end(), [&](const auto& item)
                                            { return item.debugName == target; });
            ASSERT_NE(owner, objects.end()) << target;
            const auto components = std::find_if(owner->properties.begin(), owner->properties.end(), [](const auto& p)
                                                 { return p.name == "components"; });
            ASSERT_NE(components, owner->properties.end());
            const auto expected = "skinned-mesh:" + scene.animationData->meshes.at(i).id;
            std::vector<std::string> boundSkins;
            for (const auto& ref : components->value.GetArray())
            {
                const auto component = std::find_if(objects.begin(), objects.end(), [&](const auto& item)
                                                    { return item.id == ref.GetObjectId(); });
                ASSERT_NE(component, objects.end());
                for (const auto& property : component->properties)
                {
                    if (property.name != "mesh")
                        continue;
                    const auto& key = property.value.GetObjectReference().filePath;
                    if (key.starts_with("skinned-mesh:"))
                        boundSkins.push_back(key);
                }
            }
            EXPECT_EQ(boundSkins, std::vector<std::string>{expected}) << target;
        }
    }
}

TEST_F(AnimationFixture, ModelDocumentCacheRestoresIndependentGeometryAndAnimation)
{
    using namespace NLS::Render;
    const auto path = Gltf(true);
    ModelReadRequest request{path, NLS::Core::AssetId::New()};
    request.cacheDirectory = root / "Library" / "ModelCache";
    request.sourceHash = NLS::Core::BuildArtifactStorageFileNameFromFile(path);
    auto cold = ReadModelSource(request);
    ASSERT_TRUE(cold.document) << cold.error;
    EXPECT_FALSE(cold.reusedDocument);
    ASSERT_TRUE(cold.document->scene.animationData);
    ASSERT_FALSE(cold.document->geometry.empty());
    const auto indices = cold.document->geometry.front().indices;
    const auto name = cold.document->scene.animationData->clips.at(0).name;
    cold.document->geometry.front().indices.clear();
    cold.document->scene.animationData->clips.front().name = "mutated after reading";
    request.settings.generateHlodProxies = false;
    auto warm = ReadModelSource(request);
    ASSERT_TRUE(warm.document) << warm.error;
    ASSERT_TRUE(warm.reusedDocument);
    EXPECT_EQ(warm.document->geometry.at(0).indices, indices);
    ASSERT_TRUE(warm.document->scene.animationData);
    EXPECT_EQ(warm.document->scene.animationData->clips.at(0).name, name);
    EXPECT_FALSE(warm.document->scene.importSettings.generateHlodProxies);
    request.settings.globalScale = 2;
    auto scaled = ReadModelSource(request);
    ASSERT_TRUE(scaled.document) << scaled.error;
    EXPECT_FALSE(scaled.reusedDocument);
    EXPECT_EQ(scaled.document->geometry.at(0).vertices.at(1).position[0],
              warm.document->geometry.at(0).vertices.at(1).position[0] * 2);
}

TEST_F(AnimationFixture, ModelCacheEvictsColdIndicesWithoutRemovingSharedGeometry)
{
    using namespace NLS::Render;
    const auto path = Gltf(true);
    ModelReadRequest request{path, NLS::Core::AssetId::New()};
    request.cacheDirectory = root / "Library" / "ModelCache";
    request.sourceHash = NLS::Core::BuildArtifactStorageFileNameFromFile(path);
    const auto cold = request.assetId;
    ASSERT_TRUE(ReadModelSource(request).document);
    const auto first = request.cacheDirectory / (cold.ToString() + ".model");
    std::filesystem::last_write_time(first, std::filesystem::file_time_type::clock::now() - std::chrono::hours(2));
    auto bytes = [](const auto& dir)
    {
        uint64_t total = 0;
        for (const auto& item : std::filesystem::recursive_directory_iterator(dir))
            if (item.is_regular_file() && item.path().extension() != ".lock")
                total += item.file_size();
        return total;
    };
    const auto one = bytes(request.cacheDirectory);
    request.assetId = NLS::Core::AssetId::New();
    request.cacheBudgetBytes = one + 64;
    auto second = ReadModelSource(request);
    ASSERT_TRUE(second.document) << second.error;
    EXPECT_FALSE(std::filesystem::exists(first));
    EXPECT_LE(bytes(request.cacheDirectory), request.cacheBudgetBytes);
    EXPECT_TRUE(ReadModelSource(request).reusedDocument);
    const auto chunk = std::filesystem::directory_iterator(request.cacheDirectory / "chunks")->path();
    std::ofstream(chunk, std::ios::binary | std::ios::trunc) << "damaged";
    auto repaired = ReadModelSource(request);
    ASSERT_TRUE(repaired.document) << repaired.error;
    EXPECT_FALSE(repaired.reusedDocument);
    EXPECT_TRUE(ReadModelSource(request).reusedDocument);
}

TEST_F(AnimationFixture, ChangedModelBufferBeforePublicationKeepsPreviousMesh)
{
    using namespace NLS;
    const auto assets = root / "Assets";
    std::filesystem::create_directories(assets);
    const auto source = assets / "mesh.gltf";
    const auto buffer = assets / "mesh.bin";
    std::ofstream(source) << R"({"asset":{"version":"2.0"},"buffers":[{"uri":"mesh.bin","byteLength":36}],"bufferViews":[{"buffer":0,"byteLength":36}],"accessors":[{"bufferView":0,"count":3,"type":"VEC3","componentType":5126}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"nodes":[{"mesh":0}]})";
    const auto update = [&](float x)
    {
        const float positions[] = {0, 0, 0, x, 0, 0, 0, 1, 0};
        std::ofstream(buffer, std::ios::binary).write(reinterpret_cast<const char*>(positions), sizeof(positions));
    };
    update(1);
    auto meta = Core::AssetMeta::CreateForAsset(source);
    meta.settings["MODEL_IMPORT_MATERIALS"] = "false";
    meta.settings["GENERATE_HLOD_PROXIES"] = "false";
    Cook::CookOptions options;
    options.projectRoot = root;
    options.assetsRoot = assets;
    options.artifactRoot = root / "Library" / "Artifacts";
    options.stagingRoot = root / "Library" / "ArtifactStaging";
    options.artifactDatabasePath = root / "Library" / "ArtifactDB";
    options.target.artifactPlatform = "editor";
    Core::ImportedAssetDB database;
    const auto initial = Cook::AssetCompiler::CookAsset(options, source, meta, database, false);
    ASSERT_EQ(initial.cooked, 1u) << initial.FormatSummary();
    const auto previous = database.BuildManifestForSource(meta.id, "editor");
    ASSERT_TRUE(previous);
    update(2);
    bool changed = false;
    options.assetProgress = [&](const std::filesystem::path&, Cook::CookAssetStage stage)
    {
        if (stage == Cook::CookAssetStage::BeforeArtifactWrite)
        {
            update(3);
            changed = true;
        }
    };
    const auto rejected = Cook::AssetCompiler::CookAsset(options, source, meta, database, false);
    ASSERT_TRUE(changed) << rejected.FormatSummary();
    EXPECT_EQ(rejected.failed, 1u);
    EXPECT_EQ(database.BuildManifestForSource(meta.id, "editor"), previous);
    options.assetProgress = {};
    const auto recovered = Cook::AssetCompiler::CookAsset(options, source, meta, database, false);
    ASSERT_EQ(recovered.cooked, 1u) << recovered.FormatSummary();
    const auto current = database.BuildManifestForSource(meta.id, "editor");
    ASSERT_TRUE(current);
    const auto hash = Core::BuildArtifactStorageFileNameFromFile(buffer);
    EXPECT_TRUE(std::any_of(current->dependencies.begin(), current->dependencies.end(), [&](const auto& dep)
                            { return dep.kind == Core::AssetDependencyKind::SourceFileHash && dep.value == "Assets/mesh.bin" && dep.hashOrVersion == hash; }));
}

TEST_F(AnimationFixture, ModelDocumentCacheChecksExternalGeometryAndRecoversCorruption)
{
    using namespace NLS::Render;
    const auto source = root / "triangle.gltf";
    const auto buffer = root / "mesh.bin";
    std::ofstream(source) << R"({"asset":{"version":"2.0"},"buffers":[{"uri":"mesh.bin","byteLength":36}],"bufferViews":[{"buffer":0,"byteLength":36}],"accessors":[{"bufferView":0,"count":3,"type":"VEC3","componentType":5126}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"nodes":[{"mesh":0}]})";
    const auto update = [&](float x)
    {
        const float positions[] = {0, 0, 0, x, 0, 0, 0, 1, 0};
        std::ofstream(buffer, std::ios::binary).write(reinterpret_cast<const char*>(positions), sizeof(positions));
    };
    update(1);
    ModelReadRequest request{source, NLS::Core::AssetId::New()};
    request.cacheDirectory = root / "Library" / "ModelCache";
    request.sourceHash = NLS::Core::BuildArtifactStorageFileNameFromFile(source);
    ASSERT_TRUE(ReadModelSource(request).document);
    ASSERT_TRUE(ReadModelSource(request).reusedDocument);
    const auto stamp = std::filesystem::last_write_time(buffer);
    update(3);
    std::filesystem::last_write_time(buffer, stamp);
    auto changed = ReadModelSource(request);
    ASSERT_TRUE(changed.document) << changed.error;
    EXPECT_FALSE(changed.reusedDocument);
    EXPECT_FLOAT_EQ(changed.document->geometry.at(0).vertices.at(1).position[0], 3);
    const auto cache = request.cacheDirectory / (request.assetId.ToString() + ".model");
    std::ofstream(cache, std::ios::binary | std::ios::trunc) << "truncated";
    auto recovered = ReadModelSource(request);
    ASSERT_TRUE(recovered.document) << recovered.error;
    EXPECT_FALSE(recovered.reusedDocument);
    EXPECT_TRUE(ReadModelSource(request).reusedDocument);
    std::filesystem::remove(buffer);
    EXPECT_FALSE(ReadModelSource(request).document);
}

TEST_F(AnimationFixture, ObjDocumentTracksMaterialLibraryButDoesNotDecodeTexturePixels)
{
    using namespace NLS::Render;
    const auto source = root / "Triangle.obj";
    std::ofstream(source) << "mtllib Triangle.mtl\no T\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl Base\nf 1 2 3\n";
    const auto mtl = root / "Triangle.mtl";
    std::ofstream(mtl) << "newmtl Base\nmap_Kd A.png\n";
    std::ofstream(root / "A.png") << "old pixels";
    ModelReadRequest request{source, NLS::Core::AssetId::New()};
    request.cacheDirectory = root / "Library" / "ModelCache";
    request.sourceHash = NLS::Core::BuildArtifactStorageFileNameFromFile(source);
    auto cold = ReadModelSource(request);
    ASSERT_TRUE(cold.document) << cold.error;
    EXPECT_EQ(cold.document->scene.textures.at(0).uri, "A.png");
    std::ofstream(root / "A.png") << "new pixels";
    EXPECT_TRUE(ReadModelSource(request).reusedDocument);
    std::ofstream(mtl) << "newmtl Base\nmap_Kd B.png\n";
    auto changed = ReadModelSource(request);
    ASSERT_TRUE(changed.document) << changed.error;
    EXPECT_FALSE(changed.reusedDocument);
    EXPECT_EQ(changed.document->scene.textures.at(0).uri, "B.png");
}

TEST_F(AnimationFixture,GltfAndGlbImportSameSkeletonSkinAndAnimation)
{
    for(bool glb:{false,true})
    {
        std::string error;NLS::Animation::ImportSettings settings;settings.sourceId="fixture";
        NLS::Render::ModelReadRequest read{Gltf(glb), {}, settings.sourceId};
        read.settings.globalScale = settings.globalScale;
        auto decoded = NLS::Render::ReadModelSource(read);
        ASSERT_TRUE(decoded.document) << decoded.error;
        EXPECT_EQ(decoded.reader, "gltf-native-2");
        ASSERT_EQ(decoded.document->geometry.size(), 1u);
        auto model = decoded.document->scene.animationData;
        ASSERT_TRUE(model) << error;
        ASSERT_EQ(model->meshes.size(), 1u);
        ASSERT_EQ(model->clips.size(), 1u);
        ASSERT_EQ(model->skeleton.bones.size(), 1u);
        NLS::Animation::Pose pose;NLS::Animation::SamplingContext cache;ASSERT_TRUE(NLS::Animation::Sample(model->skeleton,model->clips[0],.5,pose,cache,error));EXPECT_NEAR(pose[0].translation.x,1,1e-6);
        EXPECT_EQ(model->meshes[0].vertices[0].influence.weights[0],65535u);
    }
}
TEST_F(AnimationFixture,PackagedShaderDependencyLoadsWithoutALooseArtifact)
{
    namespace Assets = NLS::Core;namespace R = NLS::Render;
    R::ShaderArtifact shader;shader.subAssetKey="shader:Pose";shader.sourcePath="Shaders/Pose.hlsl";
    const auto bytes=R::SerializeShaderArtifact(shader);ASSERT_TRUE(R::DeserializeShaderArtifact(bytes));
    const auto artifactPath=ShaderArtifactPath(bytes);
    ScopedArtifactAuthorization authorization(artifactPath);
    NpakWriter writer;std::string error;ASSERT_TRUE(writer.AddFile(artifactPath.generic_string(),bytes,&error))<<error;
    ASSERT_TRUE(writer.Write(root/"content.npak",{},&error))<<error;
    struct MountCleanup{~MountCleanup(){ClearContentMounts();}}cleanup;
    ASSERT_TRUE(MountContentPackage(root/"content.npak",root/"Player",&error))<<error;
    const auto path=root/"Player"/artifactPath;ASSERT_FALSE(std::filesystem::exists(path));
    auto loaded=R::LoadShaderArtifact(path);ASSERT_TRUE(loaded);EXPECT_EQ(loaded->sourcePath,shader.sourcePath);EXPECT_EQ(loaded->subAssetKey,shader.subAssetKey);
}
TEST_F(AnimationFixture,SparseAccessorOverridesAnimationKeys)
{
    std::string error;
    auto decoded = NLS::Render::ReadModelSource({Gltf(false, true)});
    ASSERT_TRUE(decoded.document) << decoded.error;
    auto model = decoded.document->scene.animationData;
    ASSERT_TRUE(model) << error;
    NLS::Animation::Pose pose;NLS::Animation::SamplingContext cache;ASSERT_TRUE(NLS::Animation::Sample(model->skeleton,model->clips[0],.5,pose,cache,error));EXPECT_NEAR(pose[0].translation.x,1.5,1e-6);
}
TEST_F(AnimationFixture,LegacySpirvObjectDrawReflectionLoadsWithTheIndexedObjectAbi)
{
    namespace R=NLS::Render;namespace S=R;  // Resources is not a sub-namespace: the loader and desc types are declared directly in NLS::Render
    R::ShaderArtifact artifact;artifact.sourcePath="Legacy.hlsl";artifact.subAssetKey="shader:Legacy";
    S::ShaderConstantBufferDesc buffer;buffer.name="g_NLSObjectDrawConstants";buffer.bindingSpace=3;buffer.bindingIndex=1;buffer.byteSize=16;
    for(const auto* name:{"objectIndex","objectFlags","objectPadding0","objectPadding1"})buffer.members.push_back({name,S::UniformType::UNIFORM_INT,uint32_t(buffer.members.size()*4),4,1});
    artifact.reflection.constantBuffers.push_back(buffer);
    S::ShaderPropertyDesc objectData;objectData.name="ObjectData";objectData.kind=S::ShaderResourceKind::StructuredBuffer;objectData.bindingSpace=3;objectData.bindingIndex=0;objectData.byteSize=64;artifact.reflection.properties.push_back(objectData);
    const auto bytes=R::SerializeShaderArtifact(artifact);const auto artifactPath=ShaderArtifactPath(bytes);
    ScopedArtifactAuthorization authorization(artifactPath);
    const auto path=root/artifactPath;std::filesystem::create_directories(path.parent_path());
    {std::ofstream file(path,std::ios::binary);file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());}
    auto* shader=S::ShaderLoader::Create(path.string());ASSERT_NE(shader,nullptr);
    EXPECT_TRUE(S::ValidateIndexedObjectDataShader(*shader).IsCompatible());S::ShaderLoader::Destroy(shader);
}
TEST_F(AnimationFixture,AnimatedFbxRetainsMeshWeightsAndTake)
{
    const auto path=std::filesystem::path(NLS_ASSIMP_TEST_MODELS)/"FBX/animation_with_skeleton.fbx";
    ASSERT_TRUE(std::filesystem::exists(path));NLS::Render::AssimpParser parser;
    std::vector<NLS::Render::ParsedMeshData> meshes;std::vector<std::string> materials;
    NLS::Animation::ImportSettings settings;settings.sourceId="fbx-fixture";
    NLS::Render::ModelReadRequest parserRequest{path.string()};
    parserRequest.flags = NLS::Render::EModelParserFlags::TRIANGULATE;
    parserRequest.purpose = NLS::Render::ModelReadPurpose::Scene;
    parserRequest.sceneKey = settings.sourceId;
    parserRequest.settings.importAnimations = settings.importAnimations;
    parserRequest.settings.importSkeleton = settings.importSkeleton;
    parserRequest.settings.animationSampleRate = settings.sampleRate;
    parserRequest.settings.animationTakes = settings.takes;
    parserRequest.settings.globalScale = settings.globalScale;
    parserRequest.targetSkeleton = settings.targetSkeleton;
    auto parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
    meshes = std::move(parserResult.document->geometry);
    materials = std::move(parserResult.document->materials);
    NLS::Render::ImportedScene scene;
    scene = std::move(parserResult.document->scene);
    ASSERT_TRUE(scene.animationData);
    std::string error;ASSERT_TRUE(scene.animationData->Validate(error))<<error;EXPECT_FALSE(scene.animationData->clips.empty());EXPECT_FALSE(scene.animationData->meshes.empty());EXPECT_FALSE(scene.animationData->skins.empty());
}
#if !NLS_HAS_AUTODESK_FBX_SDK
TEST_F(AnimationFixture, ExplicitUnavailableFbxReaderFailsWithoutSilentFallback)
{
    auto meta=NLS::Core::AssetMeta::CreateForAsset("hero.fbx");meta.settings["MODEL_FBX_READER"]="autodesk";
    const auto result = NLS::Render::ReadModelSource({"hero.fbx", meta.id, "hero", NLS::Render::ReadSceneImportSettings(meta.settings)});
    EXPECT_FALSE(result.document);
    EXPECT_NE(result.error.find("Autodesk"), std::string::npos);
}
#endif
TEST_F(AnimationFixture,AsciiFbxSupportsMultipleTakesSelectionAndSampleRate)
{
    const auto path=std::filesystem::path(NLS_ROOT_DIR)/"Templates/Animation/LinearSkinTwoTakes.fbx";
    NLS::Render::AssimpParser parser;std::vector<NLS::Render::ParsedMeshData> meshes;std::vector<std::string> materials;
    NLS::Animation::ImportSettings settings;settings.sourceId="ascii-rig";settings.sampleRate=12;
    NLS::Render::ModelReadRequest parserRequest{path.string()};
    parserRequest.flags = NLS::Render::EModelParserFlags::TRIANGULATE;
    parserRequest.purpose = NLS::Render::ModelReadPurpose::Scene;
    parserRequest.sceneKey = settings.sourceId;
    parserRequest.settings.importAnimations = settings.importAnimations;
    parserRequest.settings.importSkeleton = settings.importSkeleton;
    parserRequest.settings.animationSampleRate = settings.sampleRate;
    parserRequest.settings.animationTakes = settings.takes;
    parserRequest.settings.globalScale = settings.globalScale;
    parserRequest.targetSkeleton = settings.targetSkeleton;
    auto parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document.has_value()) << parserResult.error;
    meshes = std::move(parserResult.document->geometry);
    materials = std::move(parserResult.document->materials);
    NLS::Render::ImportedScene scene;
    scene = std::move(parserResult.document->scene);
    ASSERT_TRUE(scene.animationData);
    ASSERT_EQ(scene.animationData->clips.size(),2u);EXPECT_FALSE(scene.animationData->skins.empty());EXPECT_EQ(scene.animationData->clips[0].tracks[0].translation.times.size(),13u);
    settings.takes = {scene.animationData->clips[0].name};
    parserRequest.settings.animationTakes = settings.takes;
    parserResult = parser.Read(parserRequest);
    ASSERT_TRUE(parserResult.document) << parserResult.error;
    scene = std::move(parserResult.document->scene);
    ASSERT_EQ(scene.animationData->clips.size(), 1u);
    EXPECT_EQ(scene.animationData->clips[0].name, settings.takes[0]);
}
TEST_F(AnimationFixture,FbxCentimeterAndMeterSourcesProduceTheSameDeformedVertices)
{
    const auto path=std::filesystem::path(NLS_ROOT_DIR)/"Templates/Animation/LinearSkinTwoTakes.fbx";
    std::ifstream source(path);std::string text{std::istreambuf_iterator<char>(source),std::istreambuf_iterator<char>()};
    auto replace=[&](const std::string& from,const std::string& to){size_t pos=0;while((pos=text.find(from,pos))!=std::string::npos){text.replace(pos,from.size(),to);pos+=to.size();}};
    replace("\"Number\", \"\",100","\"Number\", \"\",1");replace("a: -0.5,0,0,0.5,0,0,0,1,0","a: -50,0,0,50,0,0,0,100,0");
    replace("KeyValueFloat: *2 { a: 0,1 }","KeyValueFloat: *2 { a: 0,100 }");replace("KeyValueFloat: *2 { a: 0,-1 }","KeyValueFloat: *2 { a: 0,-100 }");
    const auto centimeters=root/"Centimeters.fbx";std::ofstream(centimeters)<<text;
    auto load = [&](const std::filesystem::path& input)
    {
        auto result = NLS::Render::AssimpParser{}.Read({input, {}, "rig"});
        return result.document ? result.document->scene.animationData : nullptr;
    };
    auto meters=load(path),cm=load(centimeters);ASSERT_TRUE(meters);ASSERT_TRUE(cm);ASSERT_EQ(cm->meshes.size(),meters->meshes.size());
    EXPECT_EQ(meters->skeleton.Signature(),cm->skeleton.Signature());
    for(double time:{0.,.25,.5,1.})
    {
        std::array<std::vector<NLS::Animation::Vertex>,2> output;size_t index=0;
        for(const auto& model:{meters,cm})
        {NLS::Animation::Pose pose;NLS::Animation::SamplingContext sampling;std::string error;ASSERT_TRUE(NLS::Animation::Sample(model->skeleton,model->clips[0],time,pose,sampling,error));std::vector<NLS::Maths::Matrix4> transforms;ASSERT_TRUE(NLS::Animation::LocalToModel(model->skeleton,pose,transforms,error));NLS::Animation::SkinningPalette palette;ASSERT_TRUE(NLS::Animation::BuildPalette(transforms,model->skins[0],palette,error));NLS::Animation::SkinVertices(model->meshes[0].vertices,palette,output[index++]);}
        ASSERT_EQ(output[0].size(),output[1].size());for(size_t i=0;i<output[0].size();++i)for(size_t axis=0;axis<3;++axis)EXPECT_NEAR(output[0][i].position[axis],output[1][i].position[axis],1e-5);
    }
}
TEST_F(AnimationFixture,AnimationOnlyFbxBindsACompatibleSkeletonAndRejectsChangedProportions)
{
    namespace A=NLS::Animation;namespace P=NLS::Render;  // Parsers is not a sub-namespace: AssimpParser is declared in NLS::Render
    const auto path=std::filesystem::path(NLS_ROOT_DIR)/"Templates/Animation/LinearSkinTwoTakes.fbx";
    std::ifstream source(path);std::string text{std::istreambuf_iterator<char>(source),std::istreambuf_iterator<char>()};
    auto eraseBlock=[&](const std::string& token)
    {const auto begin=text.find(token);if(begin==std::string::npos)return;auto cursor=text.find('{',begin);int depth=0;do{if(text[cursor]=='{')++depth;else if(text[cursor]=='}')--depth;++cursor;}while(depth&&cursor<text.size());text.erase(begin,cursor-begin);};
    eraseBlock("Geometry: 200,");eraseBlock("Deformer: 300,");eraseBlock("Deformer: 301,");eraseBlock("Model: 101,");
    std::istringstream lines(text);std::string line,animationOnly;while(std::getline(lines,line))
    {if(line.find("C: ")!=std::string::npos&&(line.find(",200,")!=std::string::npos||line.find(",300,")!=std::string::npos||line.find(",301,")!=std::string::npos||line.find(",101,")!=std::string::npos||line.ends_with(",101")||line.ends_with(",300")))continue;animationOnly+=line+"\n";}
    const auto onlyPath=root/"AnimationOnly.fbx";std::ofstream(onlyPath)<<animationOnly;
    auto load = [&](const std::filesystem::path& input, const A::ImportSettings& settings)
    {
        P::ModelReadRequest request{input};
        request.settings.importSkeleton = settings.importSkeleton;
        request.targetSkeleton = settings.targetSkeleton;
        auto result = P::AssimpParser{}.Read(request);
        return result.document ? result.document->scene.animationData : nullptr;
    };
    auto character=load(path,{});ASSERT_TRUE(character);A::ImportSettings settings;settings.importSkeleton=false;settings.targetSkeleton=std::make_shared<A::Skeleton>(character->skeleton);
    auto animation=load(onlyPath,settings);ASSERT_TRUE(animation);EXPECT_TRUE(animation->meshes.empty());EXPECT_EQ(animation->clips.size(),2u);EXPECT_EQ(animation->skeleton.Signature(),character->skeleton.Signature());
    auto changed=std::make_shared<A::Skeleton>(character->skeleton);changed->bones[1].reference.translation.x=20;settings.targetSkeleton=changed;EXPECT_FALSE(load(onlyPath,settings));
}
TEST_F(AnimationFixture,DuplicateSkeletalPathsAreRejected)
{
    const auto path=Gltf();std::ifstream input(path);Json json;input>>json;input.close();json["nodes"].push_back({{"name","root"}});std::ofstream(path)<<json.dump();
    const auto result = NLS::Render::ReadModelSource({path});
    EXPECT_FALSE(result.document);
    EXPECT_NE(result.error.find("Ambiguous"), std::string::npos);
}
TEST_F(AnimationFixture,ReimportPreservesClipReferencesWhenTakesAreInsertedAndReordered)
{
    namespace R = NLS::Render;namespace C=NLS::Core;  // Assets is not a sub-namespace: AssetId is declared in NLS::Core
    R::ImportedScene scene;scene.sourceAssetId=C::AssetId::New();scene.animationData=std::make_shared<NLS::Animation::Model>();
    for(const auto& [id,name]:std::vector<std::pair<std::string,std::string>>{{"animation/0","Run"},{"animation/1","Walk"},{"animation/2","Idle"}})
    {NLS::Animation::Clip clip;clip.id=id;clip.name=name;scene.animationData->clips.push_back(clip);}
    C::ArtifactManifest previous;previous.subAssets={{scene.sourceAssetId,"animation:animation/0",C::ArtifactType::AnimationClip,"animation","editor","","","Idle"},
        {scene.sourceAssetId,"animation:animation/1",C::ArtifactType::AnimationClip,"animation","editor","","","Walk"}};
    std::string error;ASSERT_TRUE(R::StabilizeModelSubAssetIdentities(scene,&previous,error))<<error;
    EXPECT_EQ(scene.animationData->clips[1].id,"animation/1");EXPECT_EQ(scene.animationData->clips[2].id,"animation/0");EXPECT_NE(scene.animationData->clips[0].id,"animation/0");
}
TEST_F(AnimationFixture,MeshNodeMatrixAndGlobalScaleUseTheSameSkinningSpace)
{
    const auto path=Gltf();std::ifstream input(path);Json json;input>>json;input.close();
    json["nodes"][1]["matrix"]={1,0,0,0,0,1,0,0,0,0,1,0,3,0,0,1};std::ofstream(path)<<json.dump();
    auto meta=NLS::Core::AssetMeta::CreateForAsset(path);meta.settings["MODEL_GLOBAL_SCALE"]="2";
    NLS::Render::ImportedScene scene;std::vector<NLS::Render::ParsedMeshData> meshes;std::vector<std::string> materials,dependencies;std::string error;
    auto document = NLS::Render::ReadModelSource({path, meta.id, {}, NLS::Render::ReadSceneImportSettings(meta.settings)});
    ASSERT_TRUE(document.document) << document.error;
    scene = std::move(document.document->scene);
    meshes = std::move(document.document->geometry);
    materials = std::move(document.document->materials);
    dependencies = std::move(document.document->externalFiles);
    auto node=std::find_if(scene.nodes.begin(),scene.nodes.end(),[](const auto& n){return n.sourceKey=="node/1";});ASSERT_NE(node,scene.nodes.end());ASSERT_EQ(node->translation.size(),3u);EXPECT_DOUBLE_EQ(node->translation[0],6);
    ASSERT_TRUE(scene.animationData);EXPECT_NEAR(scene.animationData->skins[0].meshFromSkeleton.data[3],-6,1e-6);
}
}
