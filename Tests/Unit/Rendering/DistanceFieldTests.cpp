#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include "Rendering/Assets/DistanceFieldBuilder.h"
#include "Rendering/Assets/DistanceFieldBuildService.h"
#include "Rendering/Assets/DistanceFieldArtifact.h"
#include "Rendering/Assets/SceneImportPipeline.h"
#include "Rendering/DistanceField/DistanceFieldSceneData.h"
#include "Rendering/RHI/Utils/UploadContext/TextureUploadRegion.h"
#include "Rendering/DistanceField/DistanceFieldSystem.h"
#include "Rendering/Context/RhiCommandListExecutor.h"
#include "Rendering/RHI/Backends/RHIDeviceFactory.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Rendering/Entities/Camera.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Resources/ShaderBindingLayoutUtils.h"
#include "Rendering/Resources/SpirvShaderReflection.h"
#if defined(_WIN32)
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <wrl/client.h>
#endif

namespace
{
    NLS::Render::MeshArtifactData Box()
    {
        NLS::Render::MeshArtifactData mesh;
        for(int i=0;i<8;++i)
        {
            NLS::Render::Vertex v{};
            v.position[0]=(i&1)?1.f:-1.f; v.position[1]=(i&2)?1.f:-1.f; v.position[2]=(i&4)?1.f:-1.f;
            mesh.vertices.push_back(v);
        }
        mesh.indices={0,2,3,0,3,1,4,5,7,4,7,6,0,4,6,0,6,2,1,3,7,1,7,5,0,1,5,0,5,4,2,6,7,2,7,3};
        return mesh;
    }
    NLS::Render::DistanceFieldBuildSettings Settings()
    {
        NLS::Render::DistanceFieldBuildSettings settings;
        settings.mode=NLS::Render::GenerationMode::Enabled;
        settings.maxResolution=21; return settings;
    }
    const NLS::Render::MeshDistanceFieldArtifact& BoxField()
    {
        static auto field=[] { const auto box=Box(); return NLS::Render::BuildMeshDistanceField({&box,1},Settings()).asset; }();
        return *field;
    }
    NLS::Render::MeshArtifactData Sphere()
    {
        using V=NLS::Maths::Vector3;
        std::vector<V> positions{{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
        std::vector<uint32_t> triangles{0,2,4,0,4,3,0,3,5,0,5,2,1,4,2,1,3,4,1,5,3,1,2,5};
        for(int level=0;level<2;++level)
        {
            std::map<std::pair<uint32_t,uint32_t>,uint32_t> edges;
            const auto middle=[&](uint32_t a,uint32_t b)
            {
                const auto key=std::minmax(a,b);
                if(const auto found=edges.find(key);found!=edges.end()) return found->second;
                auto p=positions[a]+positions[b]; p.Normalise();
                const auto index=static_cast<uint32_t>(positions.size()); positions.push_back(p); edges[key]=index; return index;
            };
            std::vector<uint32_t> next;
            for(size_t i=0;i<triangles.size();i+=3)
            {
                const auto a=triangles[i],b=triangles[i+1],c=triangles[i+2];
                const auto ab=middle(a,b),bc=middle(b,c),ca=middle(c,a);
                next.insert(next.end(),{a,ab,ca,ab,b,bc,ca,bc,c,ab,bc,ca});
            }
            triangles=std::move(next);
        }
        NLS::Render::MeshArtifactData mesh; mesh.indices=std::move(triangles);
        for(const auto& p:positions)
        { NLS::Render::Vertex vertex{}; std::copy_n(p.array,3,vertex.position); mesh.vertices.push_back(vertex); }
        return mesh;
    }
}

using namespace NLS::Render;

TEST(DistanceFieldBuildTests, BuildsSignedBoxAndIndependentSparseMips)
{
    const auto& asset=BoxField();
    for(uint32_t level=0;level<3;++level)
    {
        EXPECT_TRUE(ValidateDistanceFieldMip(asset.mips[level]));
        EXPECT_LT(SampleMeshDistanceField(asset,{0,0,0},level).distance,0);
        const auto sample=SampleMeshDistanceField(asset,{1.08f,0,0},level);
        ASSERT_TRUE(sample.valid);
        EXPECT_NEAR(sample.distance,.08f,sample.voxelSize*std::sqrt(3.f)+asset.mips[level].maxDistance/127.f);
        for(int z=-6;z<=6;++z) for(int y=-6;y<=6;++y) for(int x=-6;x<=6;++x)
        {
            const NLS::Maths::Vector3 p{x*.2f,y*.2f,z*.2f};
            const NLS::Maths::Vector3 q{std::abs(p.x)-1,std::abs(p.y)-1,std::abs(p.z)-1};
            const NLS::Maths::Vector3 outside{(std::max)(q.x,0.f),(std::max)(q.y,0.f),(std::max)(q.z,0.f)};
            const float reference=outside.Length()+(std::min)((std::max)({q.x,q.y,q.z}),0.f);
            if(std::abs(reference)>=asset.mips[level].maxDistance) continue;
            const auto actual=SampleMeshDistanceField(asset,p,level);
            ASSERT_TRUE(actual.valid);
            EXPECT_NEAR(actual.distance,reference,actual.voxelSize*std::sqrt(3.f)+asset.mips[level].maxDistance/255.f);
        }
    }
    EXPECT_GT(asset.mips[0].grid[0],asset.mips[2].grid[0]);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(DistanceFieldBuildOptimizationTests, OptimizedQueriesPreserveTheLegacySignedSurface)
{
    for(const auto& mesh:std::array{Box(),Sphere()})
    {
        const auto settings=Settings();
        const auto reference=BuildReferenceMeshDistanceField({&mesh,1},settings);ASSERT_TRUE(reference.success);
        DistanceFieldBuildOptions options;options.backend=DistanceFieldQueryBackend::BuiltIn;
        DistanceFieldBuildStats stats;options.stats=&stats;std::vector<uint32_t> ready;
        options.mipReady=[&](uint32_t mip,const auto& asset){ready.push_back(mip);EXPECT_TRUE(ValidateDistanceFieldMip(asset.mips[2]));};
        const auto optimized=BuildMeshDistanceField({&mesh,1},settings,nullptr,nullptr,&options);ASSERT_TRUE(optimized.success);
        EXPECT_EQ(ready,(std::vector<uint32_t>{2,1,0}));EXPECT_GT(stats.sharedSamples,0u);
        EXPECT_GT(stats.signRays,0u);EXPECT_LT(stats.signRays,32u*(stats.sampledVoxels+stats.constantBricks));
        for(uint32_t mip=0;mip<3;++mip)
            for(int z=-6;z<=6;++z)for(int y=-6;y<=6;++y)for(int x=-6;x<=6;++x)
            {
                const NLS::Maths::Vector3 p{x*.2f,y*.2f,z*.2f};
                const auto a=SampleMeshDistanceField(*reference.asset,p,mip),b=SampleMeshDistanceField(*optimized.asset,p,mip);
                ASSERT_TRUE(a.valid && b.valid);
                EXPECT_NEAR(a.distance,b.distance,reference.asset->mips[mip].maxDistance*2/255.f+1.e-5f);
            }
    }
}
#endif

TEST(DistanceFieldBuildOptimizationTests, PersistentMipsResumeWithoutRebuildingCoarseGeometry)
{
    const auto mesh=Sphere();const auto settings=Settings();
    DistanceFieldBuildOptions options;options.backend=DistanceFieldQueryBackend::BuiltIn;
    options.cacheRoot=std::filesystem::path(NLS_ROOT_DIR)/"build/distance-field-cache-tests"/NLS::Guid::New().ToString();
    DistanceFieldBuildStats stats;options.stats=&stats;options.mipMask=4;
    auto coarse=BuildMeshDistanceField({&mesh,1},settings,nullptr,nullptr,&options);ASSERT_TRUE(coarse.success);
    EXPECT_EQ(stats.builtMips,1u);EXPECT_TRUE(coarse.asset->mips[0].indirection.empty());
    options.mipMask=7;
    auto complete=BuildMeshDistanceField({&mesh,1},settings,nullptr,nullptr,&options);ASSERT_TRUE(complete.success);
    EXPECT_EQ(stats.builtMips,2u);EXPECT_EQ(stats.cachedMips,1u);EXPECT_EQ(stats.bvhBuilds,0u);
    const auto warm=BuildMeshDistanceField({&mesh,1},settings,nullptr,nullptr,&options);ASSERT_TRUE(warm.success);
    EXPECT_EQ(stats.builtMips,0u);EXPECT_EQ(stats.cachedMips,3u);EXPECT_EQ(stats.distanceQueries,0u);EXPECT_EQ(stats.signRays,0u);
    EXPECT_EQ(warm.asset->mips[0].bricks,complete.asset->mips[0].bricks);
    auto shaded=mesh;shaded.vertices.front().normals[0]=.37f;
    EXPECT_EQ(ComputeDistanceFieldGeometryIdentity({&mesh,1}),ComputeDistanceFieldGeometryIdentity({&shaded,1}));
    const auto damaged=options.cacheRoot/complete.asset->buildIdentity.substr(0,2)/complete.asset->buildIdentity/"mip0.nldf";
    {std::ofstream file(damaged,std::ios::binary|std::ios::trunc);file<<"corrupted";}
    const auto repaired=BuildMeshDistanceField({&mesh,1},settings,nullptr,nullptr,&options);ASSERT_TRUE(repaired.success);
    EXPECT_EQ(stats.builtMips,1u);EXPECT_EQ(stats.cachedMips,2u);
    ASSERT_TRUE(BuildMeshDistanceField({&mesh,1},settings,nullptr,nullptr,&options).success);EXPECT_EQ(stats.builtMips,0u);
}

TEST(DistanceFieldBuildOptimizationTests, SubMeshesExcludeTransparentTrianglesFromBakedGeometry)
{
    NLS::Render::ImportedScene scene;
    scene.materials.resize(2);
    scene.materials[0].alphaMode = "BLEND";
    auto mesh = Box();
    const auto size = static_cast<uint32_t>(mesh.indices.size());
    mesh.subMeshes = {{0, 3, 0, 1}, {3, size - 3, 1, 0}};
    const auto descriptor = DescribeDistanceFieldSource(scene, {{"mesh:glass", mesh}});
    const auto restored = DeserializeDistanceFieldSource(SerializeDistanceFieldSource(descriptor));
    ASSERT_TRUE(restored);
    ASSERT_EQ(restored->meshes.size(), 1u);
    EXPECT_TRUE(restored->meshes.front().participates);
    EXPECT_EQ(restored->meshes.front().sections, std::vector<uint32_t>{0u});
    mesh.indices.resize(3u);
    mesh.subMeshes.clear();
    EXPECT_EQ(restored->meshes.front().geometryIdentity, ComputeDistanceFieldGeometryIdentity({&mesh, 1}));
}

TEST(DistanceFieldBuildOptimizationTests, CoarseJointFieldWorksBeforeFallbackArtifactsExist)
{
    namespace ca=NLS::Core;
    const auto root=std::filesystem::path(NLS_ROOT_DIR)/"build/distance-field-group-tests"/NLS::Guid::New().ToString();
    std::filesystem::create_directories(root);
    const std::string a="mesh:mesh/0/primitive/0",b="mesh:mesh/0/primitive/1";
    NLS::Render::ImportedScene scene;
    scene.meshes.emplace_back().sourceKey = "mesh/0";
    scene.meshes.front().primitives.resize(2);
    const auto input=DescribeDistanceFieldSource(scene,{{a,Box()},{b,Box()}});
    ASSERT_EQ(input.groups.size(),1u);
    const auto sourceBytes=SerializeDistanceFieldSource(input);
    const auto sourcePath=root/"source.ndfi";
    {std::ofstream file(sourcePath,std::ios::binary);file.write(reinterpret_cast<const char*>(sourceBytes.data()),sourceBytes.size());}
    ca::ArtifactManifest manifest;manifest.sourceAssetId=ca::AssetId::New();manifest.targetPlatform="editor";
    manifest.subAssets.push_back({manifest.sourceAssetId,a,ca::ArtifactType::Mesh,"mesh","editor",(root/"a.mesh").generic_string(),"a","A"});
    manifest.subAssets.push_back({manifest.sourceAssetId,b,ca::ArtifactType::Mesh,"mesh","editor",(root/"b.mesh").generic_string(),"b","B"});
    const auto joint=(root/"joint.nldf").generic_string();
    manifest.subAssets.push_back({manifest.sourceAssetId,DistanceFieldSubAssetKey("mesh:mesh/0"),ca::ArtifactType::MeshDistanceField,"mesh-distance-field","editor",joint,"joint","Joint"});
    manifest.subAssets.push_back({manifest.sourceAssetId,DistanceFieldSourceKey,ca::ArtifactType::MeshDistanceFieldSource,"mesh-distance-field-source","editor",sourcePath.generic_string(),"source","Source"});
    RegisterDistanceFieldManifest(manifest);
    DistanceFieldObjectInput first,second;first.sceneId=second.sceneId=1;first.index=1;second.index=2;
    first.meshArtifactPath=(root/"a.mesh").generic_string();second.meshArtifactPath=(root/"b.mesh").generic_string();
    auto grouped=GroupDistanceFieldObjects({first,second});ASSERT_EQ(grouped.size(),1u);EXPECT_EQ(grouped.front().meshArtifactPath,joint);
    const auto fallback=FindMeshDistanceFieldSource(first.meshArtifactPath);ASSERT_TRUE(fallback);EXPECT_TRUE(fallback->mainPath.empty());
    grouped=GroupDistanceFieldObjects({first});ASSERT_EQ(grouped.size(),1u);
    EXPECT_EQ(grouped.front().meshArtifactPath,first.meshArtifactPath);
}
TEST(DistanceFieldBuildTests, SphereApproximationPreservesSignAndMeetsAnalyticalErrorBound)
{
    const auto mesh=Sphere();
    const auto built=BuildMeshDistanceField({&mesh,1},Settings()); ASSERT_TRUE(built.success); ASSERT_TRUE(built.asset);
    EXPECT_TRUE(built.diagnostics.empty());
    // Every triangle lies between the inscribed and unit spheres. This gives
    // an independent signed-distance bound without reusing the builder's BVH.
    float inradius=1;
    for(size_t i=0;i<mesh.indices.size();i+=3)
    {
        const auto point=[&](uint32_t index){const auto* p=mesh.vertices[index].position;return NLS::Maths::Vector3{p[0],p[1],p[2]};};
        const auto a=point(mesh.indices[i]),b=point(mesh.indices[i+1]),c=point(mesh.indices[i+2]);
        auto normal=NLS::Maths::Vector3::Cross(b-a,c-a); normal.Normalise();
        inradius=(std::min)(inradius,std::abs(NLS::Maths::Vector3::Dot(normal,a)));
    }
    for(uint32_t mip=0;mip<3;++mip)
        for(int i=0;i<32;++i) for(float radius:{.1f,.6f,.9f,1.02f,1.15f})
        {
            const float z=1-2*(i+.5f)/32,r=std::sqrt(1-z*z),phi=i*2.39996323f;
            const auto sample=SampleMeshDistanceField(*built.asset,{radius*r*std::cos(phi),radius*r*std::sin(phi),radius*z},mip);
            ASSERT_TRUE(sample.valid);
            const float tolerance=sample.voxelSize*std::sqrt(3.f)+built.asset->mips[mip].maxDistance/255.f;
            if(std::abs(radius-1)>=built.asset->mips[mip].maxDistance-tolerance) continue;
            EXPECT_GE(sample.distance,radius-1-tolerance);
            EXPECT_LE(sample.distance,radius-inradius+tolerance);
            if(radius<.6f) EXPECT_LT(sample.distance,0);
        }
}
TEST(DistanceFieldBuildTests, DegenerateTrianglesAreDiagnosedAndSettingsInvalidateIdentity)
{
    auto mesh=Box(); mesh.indices.insert(mesh.indices.end(),{0,0,0});
    const auto built=BuildMeshDistanceField({&mesh,1},Settings());
    ASSERT_TRUE(built.success); ASSERT_TRUE(built.asset); EXPECT_FALSE(built.diagnostics.empty());
    EXPECT_EQ(built.asset->mips[0].bricks,BoxField().mips[0].bricks);
    auto changed=Settings(); changed.twoSided=true;
    const auto surface=BuildMeshDistanceField({&mesh,1},changed); ASSERT_TRUE(surface.asset);
    EXPECT_NE(surface.asset->buildIdentity,built.asset->buildIdentity);
    changed=Settings(); changed.resolutionScale=.5f;
    const auto lower=BuildMeshDistanceField({&mesh,1},changed); ASSERT_TRUE(lower.asset);
    EXPECT_NE(lower.asset->buildIdentity,built.asset->buildIdentity);
}
TEST(DistanceFieldBuildTests, RetainsInteriorAndExteriorConstantBricks)
{
    const auto& mip=BoxField().mips[0];
    EXPECT_NE(mip.indirection.size(),0u);
    EXPECT_LT(SampleMeshDistanceField(BoxField(),{0,0,0}).distance,0);
    EXPECT_GT(SampleMeshDistanceField(BoxField(),{4,0,0}).distance,0);
}
TEST(DistanceFieldBuildTests, RejectsInvalidIndicesAndNonFiniteGeometry)
{
    auto box=Box(); box.indices[0]=999;
    EXPECT_FALSE(BuildMeshDistanceField({&box,1},Settings()).success);
    box=Box(); box.vertices[0].position[0]=NAN;
    EXPECT_FALSE(BuildMeshDistanceField({&box,1},Settings()).success);
}
TEST(DistanceFieldBuildTests, SupportsCancellationAndDisabledGeneration)
{
    const auto box=Box(); std::atomic_bool cancelled{true};
    EXPECT_FALSE(BuildMeshDistanceField({&box,1},Settings(),&cancelled).success);
    auto settings=Settings(); settings.mode=GenerationMode::Disabled;
    const auto build=BuildMeshDistanceField({&box,1},settings);
    EXPECT_TRUE(build.success); EXPECT_FALSE(build.asset);
}
TEST(DistanceFieldBuildTests, TwoSidedOpenSurfaceHasNoNegativeInterior)
{
    auto box=Box(); box.indices.resize(6);
    auto settings=Settings(); settings.twoSided=true;
    const auto build=BuildMeshDistanceField({&box,1},settings);
    ASSERT_TRUE(build.success); ASSERT_TRUE(build.asset);
    EXPECT_FALSE(build.diagnostics.empty());
    EXPECT_GE(SampleMeshDistanceField(*build.asset,{0,0,-.8f}).distance,0);
}
TEST(DistanceFieldBuildTests, CombinesMaterialSectionsAndHasDeterministicIdentity)
{
    auto first=Box(),second=Box(); first.indices.resize(18);
    second.indices.erase(second.indices.begin(),second.indices.begin()+18);
    std::array sections{first,second};
    const auto combined=BuildMeshDistanceField(sections,Settings());
    ASSERT_TRUE(combined.success);
    EXPECT_EQ(combined.asset->buildIdentity,BoxField().buildIdentity);
    EXPECT_EQ(combined.asset->mips[0].bricks,BoxField().mips[0].bricks);
}
TEST(DistanceFieldArtifactTests, MainContainsOnlyMandatoryMipAndDetailsLoadIndependently)
{
    auto asset=BoxField(); asset.mipPaths[0]="distancefield:mesh:box:mip0";
    const auto bytes=SerializeDistanceFieldArtifact(asset);
    ASSERT_FALSE(bytes.empty());
    auto loaded=DeserializeDistanceFieldArtifact(bytes);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_TRUE(loaded->mips[0].bricks.empty()); EXPECT_TRUE(loaded->mips[0].indirection.empty());
    EXPECT_EQ(loaded->mipPaths[0],asset.mipPaths[0]);
    EXPECT_EQ(loaded->mips[2].bricks,asset.mips[2].bricks);
    auto detail=DeserializeDistanceFieldMip(SerializeDistanceFieldMip(asset.mips[0]));
    ASSERT_TRUE(detail.has_value()); loaded->mips[0]=std::move(*detail);
    EXPECT_FLOAT_EQ(SampleMeshDistanceField(*loaded,{0,0,0}).distance,SampleMeshDistanceField(asset,{0,0,0}).distance);
}
TEST(DistanceFieldArtifactTests, RejectsCorruptionAndInvalidBrickIndices)
{
    auto bytes=SerializeDistanceFieldArtifact(BoxField()); bytes.back()^=1;
    EXPECT_FALSE(DeserializeDistanceFieldArtifact(bytes).has_value());
    auto mip=BoxField().mips[0]; mip.indirection[0]=mip.BrickCount()+10;
    EXPECT_FALSE(ValidateDistanceFieldMip(mip)); EXPECT_TRUE(SerializeDistanceFieldMip(mip).empty());
}
TEST(DistanceFieldTextureUploadTests, ValidatesVolumeRegionAndPaddedSlices)
{
    using namespace NLS::Render;
    RHITextureDesc desc; desc.dimension=TextureDimension::Texture3D; desc.format=TextureFormat::R8;
    desc.extent={16,16,16}; desc.mipLevels=3;
    TextureUploadRegionLayout layout; std::string error;
    EXPECT_TRUE(ValidateTextureUploadRegion(desc,1,0,{1,2,3},{3,2,4},8,24,83,layout,error));
    EXPECT_EQ(layout.requiredBytes,83u);
    EXPECT_FALSE(ValidateTextureUploadRegion(desc,1,0,{1,2,3},{3,2,4},8,24,82,layout,error));
    EXPECT_FALSE(ValidateTextureUploadRegion(desc,1,0,{1,2,7},{3,2,4},8,24,1024,layout,error));
    EXPECT_FALSE(ValidateTextureUploadRegion(desc,1,0,{0,0,0},{3,2,4},2,24,1024,layout,error));
}

TEST(DistanceFieldSceneTests, IncrementalUpdatesClearOldBoundsAndKeepSceneIdentitiesSeparate)
{
    DistanceFieldSceneData scene;
    DistanceFieldObjectInput a,b;
    a.sceneId=1; a.index=3; a.generation=1; a.asset=std::make_shared<MeshDistanceFieldArtifact>(BoxField());
    b=a; b.sceneId=2; b.localToWorld=NLS::Maths::Matrix4::Translation({8,0,0});
    std::array objects{a,b}; scene.Synchronize(objects);
    ASSERT_EQ(scene.Objects().size(),2u);
    const auto before=scene.Revision(); scene.Synchronize(objects);
    EXPECT_EQ(scene.Revision(),before);
    EXPECT_LT(scene.SampleReference({0,0,0},0).distance,0);
    EXPECT_LT(scene.SampleReference({8,0,0},0).distance,0);
    objects[0].localToWorld=NLS::Maths::Matrix4::Translation({4,0,0}); scene.Synchronize(objects);
    std::vector<DistanceFieldDirtyBounds> changed;
    ASSERT_TRUE(scene.ChangesSince(before,changed)); EXPECT_EQ(changed.size(),2u);
    EXPECT_GT(scene.SampleReference({0,0,0},0).distance,0);
    scene.Synchronize({}); EXPECT_TRUE(scene.Objects().empty()); EXPECT_FALSE(scene.SampleReference({0,0,0}).valid);
}
TEST(DistanceFieldSceneTests, MirroredNonUniformScaleIsConservativeAndSingularTransformIsExcluded)
{
    DistanceFieldObjectInput object; object.sceneId=1; object.generation=1;
    object.asset=std::make_shared<MeshDistanceFieldArtifact>(BoxField());
    object.localToWorld.data[0]=-2; object.localToWorld.data[5]=3; object.localToWorld.data[10]=4;
    DistanceFieldSceneData scene(1); scene.Synchronize({&object,1});
    ASSERT_EQ(scene.Objects().size(),1u); EXPECT_NEAR(scene.Objects()[0].distanceScale,2,1e-5);
    EXPECT_LT(scene.SampleReference({0,0,0},0).distance,0);
    object.localToWorld.data[0]=0; scene.Synchronize({&object,1}); EXPECT_TRUE(scene.Objects().empty());
}
TEST(DistanceFieldSceneTests, StationaryViewDoesNoPageWorkAndCameraScrollOnlyExposesSlabs)
{
    DistanceFieldSceneData scene;
    DistanceFieldViewState view;
    EXPECT_EQ(view.Update(scene,{0,0,0}).size(),DistanceFieldViewState::PageTableEntries);
    EXPECT_TRUE(view.Update(scene,{0,0,0}).empty());
    const auto scrolled=view.Update(scene,{1.61f,0,0});
    EXPECT_GT(scrolled.size(),0u); EXPECT_LT(scrolled.size(),DistanceFieldViewState::PageTableEntries);
    EXPECT_EQ(view.Update(scene,{10000,10000,10000}).size(),DistanceFieldViewState::PageTableEntries);
}

namespace
{
    // Exhaustive reference: test the complete new window against the previous
    // window and world-space dirty bounds, independently of slab enumeration.
    std::vector<DistanceFieldDirtyPage> ReferencePageUpdate(const DistanceFieldSceneData& scene,
        const DistanceFieldViewState& previous, NLS::Maths::Vector3 camera, bool force = false)
    {
        std::vector<DistanceFieldDirtyBounds> bounds;
        const bool full = force || !previous.Revision() || !scene.ChangesSince(previous.Revision(), bounds);
        std::vector<DistanceFieldDirtyPage> result;
        constexpr int32_t grid = DistanceFieldViewState::GridResolution;
        const float radii[] = {16, 64, 256, 1024};
        for (uint32_t level = 0; level < 4; ++level)
        {
            const float voxel = radii[level] * 2 / (grid * BrickIntervals), size = voxel * BrickIntervals;
            int32_t origin[3];
            for (int axis = 0; axis < 3; ++axis) origin[axis] = int32_t(std::floor(camera.array[axis] / size)) - grid / 2;
            const auto& old = previous.clipmaps[level].origin;
            for (int32_t z = 0; z < grid; ++z) for (int32_t y = 0; y < grid; ++y) for (int32_t x = 0; x < grid; ++x)
            {
                const int32_t position[] = {origin[0] + x, origin[1] + y, origin[2] + z};
                const NLS::Maths::Vector3 minimum{position[0] * size, position[1] * size, position[2] * size};
                bool dirty = full;
                for (int axis = 0; axis < 3; ++axis)
                    dirty = dirty || position[axis] < old[axis] || position[axis] >= old[axis] + grid;
                for (const auto& box : bounds)
                {
                    bool overlap = true;
                    for (int axis = 0; axis < 3; ++axis)
                        overlap = overlap && minimum.array[axis] <= box.max.array[axis] + size &&
                            minimum.array[axis] + size >= box.min.array[axis] - size;
                    dirty = dirty || overlap;
                }
                if (!dirty) continue;
                uint32_t wrapped[3];
                for (int axis = 0; axis < 3; ++axis) wrapped[axis] = uint32_t((position[axis] % grid + grid) % grid);
                const auto index = (wrapped[2] * grid + wrapped[1]) * grid + wrapped[0];
                for (uint32_t cache = 0; cache < 2; ++cache)
                    result.push_back({(cache * 4 + level) * DistanceFieldViewState::PagesPerClipmap + index, level, cache, 0, minimum, voxel});
            }
        }
        return result;
    }

    void ExpectIncrementalPageUpdate(const DistanceFieldSceneData& scene, DistanceFieldViewState& view,
        NLS::Maths::Vector3 camera, bool force = false)
    {
        const auto reference = ReferencePageUpdate(scene, view, camera, force);
        const auto actual = view.Update(scene, camera, force);
        ASSERT_EQ(actual.size(), reference.size());
        for (size_t index = 0; index < actual.size(); ++index)
        {
            ASSERT_EQ(actual[index].tableIndex, reference[index].tableIndex) << index;
            ASSERT_EQ(actual[index].clipmap, reference[index].clipmap) << index;
            ASSERT_EQ(actual[index].cache, reference[index].cache) << index;
            for (int axis = 0; axis < 3; ++axis) ASSERT_FLOAT_EQ(actual[index].min.array[axis], reference[index].min.array[axis]);
            ASSERT_FLOAT_EQ(actual[index].voxelSize, reference[index].voxelSize);
        }
    }
}

TEST(DistanceFieldSceneTests, CameraMovementInspectsOnlyExposedSlabsAndPreservesPageOrder)
{
    DistanceFieldSceneData scene;
    DistanceFieldViewState view;
    ExpectIncrementalPageUpdate(scene, view, {.25f, .25f, .25f});
    ExpectIncrementalPageUpdate(scene, view, {.75f, .5f, 1.f});
    EXPECT_EQ(view.GetLastPageInspectionCountForTesting(), 0u);
    ExpectIncrementalPageUpdate(scene, view, {1.61f, .5f, 1.f});
    EXPECT_EQ(view.GetLastPageInspectionCountForTesting(), 400u);
    ExpectIncrementalPageUpdate(scene, view, {.25f, .25f, .25f});
    ExpectIncrementalPageUpdate(scene, view, {1.61f, 1.61f, 1.61f});
    EXPECT_EQ(view.GetLastPageInspectionCountForTesting(), 8000u - 19u * 19u * 19u);
    for (const auto camera : {NLS::Maths::Vector3{-.01f, -6.4f, -25.6f}, {-32.f, 0.f, 31.99f},
        {-102.4f, 102.4f, -409.6f}, {10000.f, -10000.f, 10000.f}})
        ExpectIncrementalPageUpdate(scene, view, camera);
    EXPECT_EQ(view.GetLastPageInspectionCountForTesting(), 32000u);
}

TEST(DistanceFieldSceneTests, CameraScrollAndObjectEditsMatchExhaustiveReference)
{
    DistanceFieldSceneData scene;
    DistanceFieldViewState view;
    DistanceFieldObjectInput object;
    object.sceneId = 1; object.generation = 1;
    object.asset = std::make_shared<MeshDistanceFieldArtifact>(BoxField());
    uint32_t random = 0x51dfe123u;
    const auto next = [&]() { random = random * 1664525u + 1013904223u; return float(int32_t(random % 1601u) - 800) / 10.f; };
    NLS::Maths::Vector3 camera{.25f, .25f, .25f};
    scene.Synchronize({&object, 1});
    ExpectIncrementalPageUpdate(scene, view, camera);
    for (uint32_t step = 0; step < 100; ++step)
    {
        SCOPED_TRACE(step);
        if (step % 3 == 0)
        {
            object.localToWorld = NLS::Maths::Matrix4::Translation({next(), next(), next()});
            object.mostlyStatic = step % 2 == 0;
            scene.Synchronize({&object, 1});
        }
        if (step % 5 == 0) scene.Synchronize({});
        if (step % 2 == 0) camera = {next(), next(), next()};
        else camera += NLS::Maths::Vector3{.05f, -.05f, .1f};
        ExpectIncrementalPageUpdate(scene, view, camera, step % 17 == 0);
    }
    scene.Synchronize({});
    ExpectIncrementalPageUpdate(scene, view, camera);
    EXPECT_TRUE(view.Update(scene, camera).empty());
    EXPECT_EQ(view.GetLastPageInspectionCountForTesting(), 0u);
}

TEST(DistanceFieldSceneTests, DirtyBoundsAtPageBoundariesAndExpiredHistoryMatchReference)
{
    DistanceFieldSceneData scene;
    DistanceFieldViewState view;
    DistanceFieldObjectInput object;
    object.sceneId = 1; object.generation = 1;
    object.asset = std::make_shared<MeshDistanceFieldArtifact>(BoxField());
    ExpectIncrementalPageUpdate(scene, view, {0, 0, 0});
    for (const float x : {-25.6f, -6.4f, -1.6f, 0.f, 1.6f, 6.4f, 25.6f, 102.4f})
    {
        object.localToWorld = NLS::Maths::Matrix4::Translation({x, -x, x});
        scene.Synchronize({&object, 1});
        ExpectIncrementalPageUpdate(scene, view, {0, 0, 0});
        EXPECT_LT(view.GetLastPageInspectionCountForTesting(), 32000u);
    }
    for (int step = 0; step < 130; ++step)
    {
        object.localToWorld = NLS::Maths::Matrix4::Translation({float(step), 0, 0});
        scene.Synchronize({&object, 1});
    }
    ExpectIncrementalPageUpdate(scene, view, {-.1f, -.1f, -.1f});
    EXPECT_EQ(view.GetLastPageInspectionCountForTesting(), 32000u);
    view.Invalidate();
    ExpectIncrementalPageUpdate(scene, view, {1, 1, 1});
    EXPECT_EQ(view.GetLastPageInspectionCountForTesting(), 32000u);
}

TEST(DistanceFieldSceneTests, MaterialSectionsShareAClosedFieldAndSplitWhenTheirTransformsDiverge)
{
    namespace assets = NLS::Render;
    const std::string logical="mesh/sections";
    const auto firstKey="mesh:"+assets::BuildPrimitiveMeshSourceKey(logical,0);
    const auto secondKey="mesh:"+assets::BuildPrimitiveMeshSourceKey(logical,1);
    auto first=Box(),second=Box(); first.indices.resize(18);
    second.indices.erase(second.indices.begin(),second.indices.begin()+18); second.materialIndex=1;
    std::map<std::string,assets::MeshArtifactData> parts{{firstKey,first},{secondKey,second}};
    assets::ImportedScene scene; scene.materials.resize(2);
    scene.meshes.emplace_back().sourceKey = logical;
    scene.meshes.front().primitives.resize(2);
    std::vector<NLS::Core::ArtifactPayload> payloads; std::vector<std::string> diagnostics;
    ASSERT_TRUE(AppendDistanceFieldModelPayloads(scene,parts,Settings(),payloads,diagnostics));
    EXPECT_EQ(std::count_if(payloads.begin(),payloads.end(),[](const auto& p)
        {return p.artifactType==NLS::Core::ArtifactType::MeshDistanceField;}),9);
    const auto source=std::find_if(payloads.begin(),payloads.end(),[](const auto& p){return p.subAssetKey==DistanceFieldSourceKey;});
    ASSERT_NE(source,payloads.end());EXPECT_TRUE(DeserializeDistanceFieldSourcePayload(source->payload));
    NLS::Core::ArtifactManifest manifest;
    const auto root = std::filesystem::temp_directory_path() / NLS::Guid::New().ToString();
    for(const auto& [key,part]:parts)
    {
        NLS::Core::ImportedArtifact mesh;
        mesh.subAssetKey=key; mesh.artifactType=NLS::Core::ArtifactType::Mesh;
        mesh.artifactPath=(root/(key==firstKey?"first.nmesh":"second.nmesh")).generic_string();
        manifest.subAssets.push_back(mesh);
    }
    for(const auto& payload:payloads)
    {
        NLS::Core::ImportedArtifact artifact;
        artifact.subAssetKey=payload.subAssetKey; artifact.artifactType=payload.artifactType;
        artifact.loaderId=payload.loaderId; artifact.artifactPath=(root/payload.relativePath).generic_string();
        manifest.subAssets.push_back(artifact);
    }
    const auto* description = manifest.FindSubAsset(DistanceFieldSourceKey);
    ASSERT_NE(description, nullptr);
    const std::filesystem::path descriptionPath = description->artifactPath;
    std::filesystem::create_directories(descriptionPath.parent_path());
    const auto bytes = SerializeDistanceFieldSource(*DeserializeDistanceFieldSourcePayload(source->payload));
    std::ofstream(descriptionPath, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    RegisterDistanceFieldManifest(manifest);
    std::filesystem::remove(descriptionPath);
    std::vector<DistanceFieldObjectInput> objects(2);
    for(uint32_t i=0;i<2;++i)
    { objects[i].sceneId=1; objects[i].index=i; objects[i].generation=1; objects[i].meshArtifactPath=manifest.subAssets[i].artifactPath; }
    auto grouped=GroupDistanceFieldObjects(objects);
    ASSERT_EQ(grouped.size(),1u);
    EXPECT_EQ(grouped[0].meshArtifactPath,manifest.FindSubAsset(DistanceFieldSubAssetKey("mesh:"+logical))->artifactPath);
    objects[1].localToWorld=NLS::Maths::Matrix4::Translation({3,0,0});
    EXPECT_EQ(GroupDistanceFieldObjects(objects).size(),2u);
    objects.resize(1);
    auto incomplete=GroupDistanceFieldObjects(objects); ASSERT_EQ(incomplete.size(),1u);
    EXPECT_EQ(incomplete[0].meshArtifactPath,manifest.subAssets[0].artifactPath);
}

TEST(DistanceFieldSceneTests, LargeMaterialGroupMatchesPortablePathsAndKeepsSceneTransformAndCompletenessBoundaries)
{
    namespace ca=NLS::Core;
    constexpr uint32_t count=64;
    ca::ArtifactManifest manifest; manifest.sourceAssetId=ca::AssetId::New(); manifest.targetPlatform="editor";
    struct Cleanup
    {
        ca::ArtifactManifest& manifest;
        ~Cleanup(){manifest.subAssets.clear(); RegisterDistanceFieldManifest(manifest);}
    } cleanup{manifest};
    std::vector<DistanceFieldObjectInput> objects;
    const auto installRoot=std::filesystem::temp_directory_path()/NLS::Guid::New().ToString();
    for(uint32_t index=0;index<count;++index)
    {
        std::string hash(64,'a'); const char* hex="0123456789abcdef";
        hash[62]=hex[index/16]; hash[63]=hex[index%16];
        const auto portable="Artifacts/aa/"+hash;
        ASSERT_TRUE(ca::IsContentStorageArtifactPath(portable));
        auto fieldHash=hash; fieldHash[0]=fieldHash[1]='c';
        const auto key="mesh:mesh/large-group/primitive/"+std::to_string(index);
        manifest.subAssets.push_back({manifest.sourceAssetId,key,ca::ArtifactType::Mesh,"mesh","editor",portable,hash,"Section"});
        manifest.subAssets.push_back({manifest.sourceAssetId,DistanceFieldSubAssetKey(key),ca::ArtifactType::MeshDistanceField,
            "mesh-distance-field","editor","Artifacts/cc/"+fieldHash,fieldHash,"Field"});
        DistanceFieldObjectInput object; object.sceneId=101; object.index=index; object.generation=3;
        object.meshArtifactPath=index%2 ? portable : (installRoot/"Artifacts/aa/./unused/.."/hash).generic_string();
        object.mostlyStatic=index!=count-1;
        objects.push_back(std::move(object));
    }
    DistanceFieldSourceDescription description;
    auto& group = description.groups.emplace_back();
    group.key = "mesh:mesh/large-group";
    for (const auto& entry : manifest.subAssets)
    {
        if (entry.artifactType != ca::ArtifactType::Mesh)
            continue;
        group.members.push_back(entry.subAssetKey);
        description.meshes.push_back({entry.subAssetKey, group.key, entry.contentHash, true});
    }
    const auto descriptor = SerializeDistanceFieldSource(description);
    const auto source = std::filesystem::temp_directory_path() / (NLS::Guid::New().ToString() + ".ndfi");
    std::ofstream(source, std::ios::binary).write(reinterpret_cast<const char*>(descriptor.data()), descriptor.size());
    manifest.subAssets.push_back({manifest.sourceAssetId, DistanceFieldSourceKey, ca::ArtifactType::MeshDistanceFieldSource, "mesh-distance-field-source", "editor", source.generic_string(), "source", "Source"});
    const auto joint="Artifacts/bb/"+std::string(64,'b');
    manifest.subAssets.push_back({manifest.sourceAssetId,DistanceFieldSubAssetKey("mesh:mesh/large-group"),
        ca::ArtifactType::MeshDistanceField,"mesh-distance-field","editor",joint,"joint","Joint"});
    RegisterDistanceFieldManifest(manifest);
    std::reverse(objects.begin(),objects.end());
    std::filesystem::remove(source);
    const auto originalSource=FindMeshDistanceFieldSourceSnapshot(objects.front().meshArtifactPath);
    ASSERT_TRUE(originalSource); ASSERT_EQ(originalSource->groupMembers.size(),count);
    auto grouped=GroupDistanceFieldObjects(objects);
    ASSERT_EQ(grouped.size(),1u);
    EXPECT_EQ(grouped.front().meshArtifactPath,joint);
    EXPECT_EQ(grouped.front().sceneId,101u);
    EXPECT_EQ(grouped.front().index,objects.front().index);
    EXPECT_EQ(grouped.front().generation,3u);
    EXPECT_FALSE(grouped.front().mostlyStatic);

    auto changed=objects;
    changed.back().meshArtifactPath=changed.front().meshArtifactPath;
    EXPECT_EQ(GroupDistanceFieldObjects(changed).size(),count) << "A duplicate section cannot replace a missing member.";
    changed=objects; changed.back().enabled=false;
    EXPECT_EQ(GroupDistanceFieldObjects(changed).size(),count);
    changed=objects; changed.back().localToWorld=NLS::Maths::Matrix4::Translation({1,2,3});
    EXPECT_EQ(GroupDistanceFieldObjects(changed).size(),count);
    changed=objects; changed.back().sceneId=202;
    EXPECT_EQ(GroupDistanceFieldObjects(changed).size(),count);

    changed=objects;
    for(auto object:objects){object.sceneId=202; object.mostlyStatic=true; changed.push_back(std::move(object));}
    grouped=GroupDistanceFieldObjects(changed);
    ASSERT_EQ(grouped.size(),2u);
    EXPECT_EQ(grouped[0].sceneId,101u); EXPECT_EQ(grouped[1].sceneId,202u);
    EXPECT_FALSE(grouped[0].mostlyStatic); EXPECT_TRUE(grouped[1].mostlyStatic);
    for(const auto& object:grouped) EXPECT_EQ(object.meshArtifactPath,joint);

    // Reimport can remove the joint field while preserving individual sections.
    manifest.subAssets.pop_back(); RegisterDistanceFieldManifest(manifest);
    EXPECT_EQ(originalSource->groupMainPath,joint);
    EXPECT_EQ(originalSource->groupMembers.size(),count);
    const auto replacedSource=FindMeshDistanceFieldSourceSnapshot(objects.front().meshArtifactPath);
    ASSERT_TRUE(replacedSource); EXPECT_TRUE(replacedSource->groupMembers.empty());
    grouped=GroupDistanceFieldObjects(objects);
    ASSERT_EQ(grouped.size(),count);
    for(size_t index=0;index<objects.size();++index)
    {
        EXPECT_EQ(grouped[index].index,objects[index].index);
        EXPECT_EQ(grouped[index].meshArtifactPath,objects[index].meshArtifactPath);
        EXPECT_EQ(std::memcmp(grouped[index].localToWorld.data,objects[index].localToWorld.data,sizeof(objects[index].localToWorld.data)),0);
    }
}

TEST(DistanceFieldSceneTests, SourceSnapshotsRemainImmutableAcrossManifestReplacementAndRemoval)
{
    namespace ca=NLS::Core;
    ca::ArtifactManifest manifest; manifest.sourceAssetId=ca::AssetId::New(); manifest.targetPlatform="editor";
    struct Cleanup
    {
        ca::ArtifactManifest& manifest;
        ~Cleanup(){manifest.subAssets.clear(); RegisterDistanceFieldManifest(manifest);}
    } cleanup{manifest};
    const auto root=std::filesystem::temp_directory_path()/NLS::Guid::New().ToString();
    const auto mesh=(root/"mesh.nmesh").generic_string();
    const auto first=(root/"first.nldf").generic_string(),second=(root/"second.nldf").generic_string();
    const std::string key="mesh:mesh/snapshot/primitive/0";
    manifest.subAssets.push_back({manifest.sourceAssetId,key,ca::ArtifactType::Mesh,"mesh","editor",mesh,"mesh","Mesh"});
    manifest.subAssets.push_back({manifest.sourceAssetId,DistanceFieldSubAssetKey(key),ca::ArtifactType::MeshDistanceField,
        "mesh-distance-field","editor",first,"first","Field"});
    RegisterDistanceFieldManifest(manifest);
    auto original=FindMeshDistanceFieldSourceSnapshot(mesh);
    ASSERT_TRUE(original); EXPECT_EQ(original->mainPath,first); EXPECT_EQ(original->contentHash,"first");
    const auto revision=GetDistanceFieldSourceRevision();
    RegisterDistanceFieldManifest(manifest);
    EXPECT_EQ(GetDistanceFieldSourceRevision(),revision);
    EXPECT_EQ(FindMeshDistanceFieldSourceSnapshot(mesh),original);
    auto copy=FindMeshDistanceFieldSource(mesh);
    ASSERT_TRUE(copy); copy->contentHash="caller-owned copy";
    EXPECT_EQ(original->contentHash,"first");

    manifest.subAssets.back().artifactPath=second; manifest.subAssets.back().contentHash="second";
    RegisterDistanceFieldManifest(manifest);
    auto current=FindMeshDistanceFieldSourceSnapshot(mesh);
    ASSERT_TRUE(current); EXPECT_NE(current,original);
    EXPECT_GT(GetDistanceFieldSourceRevision(),revision);
    EXPECT_EQ(current->mainPath,second); EXPECT_EQ(current->contentHash,"second");
    EXPECT_EQ(original->mainPath,first); EXPECT_EQ(original->contentHash,"first");

    manifest.subAssets.clear(); RegisterDistanceFieldManifest(manifest);
    EXPECT_FALSE(FindMeshDistanceFieldSourceSnapshot(mesh));
    EXPECT_FALSE(FindMeshDistanceFieldSource(mesh));
    EXPECT_EQ(current->mainPath,second); EXPECT_EQ(original->mainPath,first);
    const std::weak_ptr<const MeshDistanceFieldSource> retired=original;
    original.reset(); EXPECT_TRUE(retired.expired());
}

TEST(DistanceFieldGpuTests, Dx12SparsePagesMatchCpuAndDeletionLeavesNoSurface)
{
#if !defined(_WIN32)
    GTEST_SKIP() << "DX12 distance field validation runs on Windows";
#else
    namespace rhi = NLS::Render;
    namespace context = NLS::Render;
    auto& executor=context::RhiCommandListExecutor::Get();
    if(executor.IsInitialized()) GTEST_SKIP() << "Another suite owns the RHI executor";
    executor.ResetForTesting();
    executor.Initialize(context::RhiThreadMode::None,{});
    struct Shutdown { context::RhiCommandListExecutor& executor; ~Shutdown(){executor.Shutdown();executor.ResetForTesting();} } shutdown{executor};
    NLS::Render::DriverSettings settings;
    settings.debugMode=true; settings.graphicsBackend=NLS::Render::EGraphicsBackend::DX12;
    auto device=NLS::Render::CreateRhiDevice(settings);
    if (!device || !device->IsBackendReady())
        GTEST_SKIP() << "No DX12 device is available for distance field validation.";
    executor.SetTargets(context::RhiCommandListExecutor::CreateDeviceTargets(device));
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> messages;
    auto* native=static_cast<ID3D12Device*>(device->GetNativeDeviceInfo().device);
    if(native) native->QueryInterface(IID_PPV_ARGS(&messages));
    if(messages) messages->ClearStoredMessages();
    auto system=DistanceFieldSystem::Get(device);
    DistanceFieldFrameInput input;
    input.viewId=DistanceFieldSystem::AllocateViewId(); input.viewLifetime=std::make_shared<int>(1);
    input.debug.visualization=DistanceFieldVisualization::Global;
    DistanceFieldObjectInput object;
    object.sceneId=1; object.index=3; object.generation=1;
    object.asset=std::make_shared<MeshDistanceFieldArtifact>(BoxField());
    input.objects={object}; input.probePositions={{0,0,0,1},{1.5f,0,0,1},{4,0,0,1},{10000,0,0,1}};
    const auto execute=[&](DistanceFieldFrameInput frame,std::vector<NLS::Maths::Vector4>& values)
    {
        auto built=system->BuildFrame(std::move(frame));
        EXPECT_TRUE(built.stats.diagnostic.empty()) << built.stats.diagnostic;
        if(!built.probeResults) { ADD_FAILURE() << "Probe result buffer was not produced"; return built.stats; }
        auto pool=device->CreateCommandPool(rhi::QueueType::Graphics,"DistanceFieldValidation");
        auto commands=pool->CreateCommandBuffer("DistanceFieldValidation");
        commands->Begin();
        for(const auto& pass:built.passes) context::RecordComputeDispatchInputs(*commands,pass.computeDispatchInputs);
        commands->End();
        auto fence=device->CreateFence("DistanceFieldValidationComplete"); fence->Reset();
        rhi::RHISubmitDesc submit; submit.commandBuffers={commands}; submit.signalFence=fence;
        const auto submitted=device->GetQueue(rhi::QueueType::Graphics)->SubmitChecked(submit);
        EXPECT_TRUE(submitted.Succeeded()) << submitted.message;
        if(!submitted.Succeeded()) return built.stats;
        EXPECT_TRUE(fence->Wait(30000000000ull));
        if(built.timingReadback)
        {
            const auto timing=device->BeginReadBuffer(built.timingReadback->desc);
            std::lock_guard lock(built.timingReadback->state->mutex);
            built.timingReadback->state->beginAttempted=true;
            built.timingReadback->state->beginSucceeded=timing.Succeeded();
            built.timingReadback->state->completion=timing.completion;
            if(timing.completion) EXPECT_TRUE(timing.completion->Wait(30000000000ull).Succeeded());
        }
        values.resize(4);
        rhi::RHIBufferReadbackDesc read;
        read.source=built.probeResults; read.sourceState=built.probeResults->GetState();
        read.data=values.data(); read.size=values.size()*sizeof(values[0]);
        const auto readback=device->BeginReadBuffer(read);
        EXPECT_TRUE(readback.Succeeded()) << readback.message;
        if(readback.completion) EXPECT_TRUE(readback.completion->Wait(30000000000ull).Succeeded());
        return built.stats;
    };
    std::vector<NLS::Maths::Vector4> values;
    input.frameSerial=1;
    const auto first=execute(input,values);
    EXPECT_FALSE(first.CanReuseVisualization());
    ASSERT_EQ(values.size(),4u);
    DistanceFieldSceneData reference; reference.Synchronize(input.objects);
    for(uint32_t i=0;i<3;++i)
    {
        EXPECT_EQ(values[i].z,1) << i;
        const auto expected=reference.SampleReference({input.probePositions[i].x,input.probePositions[i].y,input.probePositions[i].z},0);
        EXPECT_NEAR(values[i].x,expected.distance,values[i].y*std::sqrt(3.f)+.03f) << i;
    }
    EXPECT_LT(values[0].x,0); EXPECT_GT(values[1].x,0); EXPECT_EQ(values[3].z,0);
    input.frameSerial=2;
    const auto stationary=execute(input,values);
    EXPECT_EQ(stationary.dirtyPages,0u);
    EXPECT_EQ(stationary.uploadedBytes,0u);
    EXPECT_TRUE(stationary.gpuUpdateMs.has_value());
    if(stationary.gpuUpdateMs) EXPECT_GT(*stationary.gpuUpdateMs,0);
    EXPECT_TRUE(stationary.CanReuseVisualization());
    const auto originalObjects = input.objects;
    input.objectSnapshot = std::make_shared<const std::vector<DistanceFieldObjectInput>>(originalObjects);
    input.objects.clear();
    for (const auto position : {NLS::Maths::Vector3{.25f, .25f, .25f}, {.75f, .5f, .5f},
        {1.61f, 0.f, 0.f}, {8.f, -6.4f, -1.61f}, {-1.61f, 2.f, 3.f}, {40.f, 0.f, 0.f}})
    {
        SCOPED_TRACE(position.x);
        input.cameraPosition = position;
        ++input.frameSerial;
        const auto moving = execute(input, values);
        EXPECT_TRUE(moving.maintenanceActive);
        EXPECT_LT(moving.dirtyPages, DistanceFieldViewState::PageTableEntries);
        ASSERT_EQ(values.size(), 4u);
        for (uint32_t index = 0; index < 3; ++index)
        {
            EXPECT_EQ(values[index].z, 1.f) << index;
            const auto& point = input.probePositions[index];
            const auto expected = reference.SampleReference({point.x, point.y, point.z}, 0);
            EXPECT_NEAR(values[index].x, expected.distance, values[index].y * std::sqrt(3.f) + .03f) << index;
        }
    }
    input.objects = originalObjects;
    input.objectSnapshot.reset();
    NLS::Render::Camera camera; camera.CacheProjectionMatrix(64,64);
    input.inverseViewProjection=NLS::Maths::Matrix4::Inverse(camera.GetProjectionMatrix()*NLS::Maths::Matrix4::Translation({0,0,-5}));
    input.cameraPosition={0,0,5}; input.width=input.height=64; input.traceDistance=64;
    rhi::RHITextureDesc viewTarget; viewTarget.extent={64,64,1}; viewTarget.format=rhi::TextureFormat::RGBA8;
    viewTarget.usage=rhi::TextureUsageFlags::Sampled|rhi::TextureUsageFlags::CopyDst|rhi::TextureUsageFlags::CopySrc;
    input.outputTexture=device->CreateTexture(viewTarget); ASSERT_TRUE(input.outputTexture);
    execute(input,values);
    std::vector<uint8_t> image(64*64*4);
    const auto picture=device->ReadPixelsChecked(input.outputTexture,0,0,64,64,
        NLS::Render::EPixelDataFormat::RGBA,NLS::Render::EPixelDataType::UNSIGNED_BYTE,image.data());
    ASSERT_TRUE(picture.Succeeded()) << picture.message;
    EXPECT_GT(image[(32*64+32)*4],30);
    EXPECT_LT(image[0],30);

    const auto picturePath=std::filesystem::current_path()/"build/distance-field-tests/global-distance-field.ppm";
    { std::ofstream file(picturePath,std::ios::binary); file << "P6\n64 64\n255\n";
      for(size_t i=0;i<image.size();i+=4) file.write(reinterpret_cast<const char*>(image.data()+i),3); }

    // Cost colors must retain the shape of the traced surface, with dark
    // misses. View three faces so a bright flat fill cannot pass this check.
    const auto oldInverse=input.inverseViewProjection;
    const NLS::Maths::Vector3 eye{4,3,5};
    const auto z=NLS::Maths::Vector3::Normalize(eye);
    const auto x=NLS::Maths::Vector3::Normalize(NLS::Maths::Vector3::Cross({0,1,0},z));
    const auto y=NLS::Maths::Vector3::Cross(z,x);
    auto view=NLS::Maths::Matrix4::Identity;
    const std::array axes{x,y,z};
    for(uint32_t row=0;row<3;++row)
    {
        for(uint32_t column=0;column<3;++column) view.data[row*4+column]=axes[row].array[column];
        view.data[row*4+3]=-NLS::Maths::Vector3::Dot(axes[row],eye);
    }
    const auto viewProjection=camera.GetProjectionMatrix()*view;
    input.inverseViewProjection=NLS::Maths::Matrix4::Inverse(viewProjection);
    input.cameraPosition=eye;
    const auto pixelAt=[&](NLS::Maths::Vector3 p)
    {
        const auto clip=viewProjection*NLS::Maths::Vector4(p.x,p.y,p.z,1);
        const auto px=std::clamp(int((clip.x/clip.w*.5f+.5f)*64),0,63);
        const auto py=std::clamp(int((.5f-clip.y/clip.w*.5f)*64),0,63);
        return size_t(py*64+px)*4;
    };
    const auto top=pixelAt({0,1,0}),front=pixelAt({0,0,1});
    const auto luminance=[&](size_t pixel)
    {return image[pixel]*.2126f+image[pixel+1]*.7152f+image[pixel+2]*.0722f;};
    for(const auto mode:{DistanceFieldVisualization::Global,DistanceFieldVisualization::Mesh})
    {
        input.debug.visualization=mode;
        input.debug.channel=DistanceFieldDebugChannel::Steps;
        input.debug.traceStepsMax=64;
        execute(input,values);
        ASSERT_TRUE(device->ReadPixelsChecked(input.outputTexture,0,0,64,64,
            NLS::Render::EPixelDataFormat::RGBA,NLS::Render::EPixelDataType::UNSIGNED_BYTE,image.data()).Succeeded());
        EXPECT_LT((std::max)({image[0],image[1],image[2]}),16) << "A missed ray must stay dark";
        EXPECT_GT(luminance(top),luminance(front)*1.4f) << "Heat colors must preserve face lighting";
        EXPECT_GT(luminance(top),60);
        const auto frontRed=image[front];
        const auto path=picturePath.parent_path()/(mode==DistanceFieldVisualization::Global?"global-trace-steps.ppm":"mesh-trace-steps.ppm");
        {std::ofstream file(path,std::ios::binary);file<<"P6\n64 64\n255\n";
         for(size_t i=0;i<image.size();i+=4)file.write(reinterpret_cast<const char*>(image.data()+i),3);}
        input.debug.traceStepsMax=8;
        execute(input,values);
        ASSERT_TRUE(device->ReadPixelsChecked(input.outputTexture,0,0,64,64,
            NLS::Render::EPixelDataFormat::RGBA,NLS::Render::EPixelDataType::UNSIGNED_BYTE,image.data()).Succeeded());
        EXPECT_GT(image[front],frontRed+5) << "The view's display range must reach the shader";
    }
    input.inverseViewProjection=oldInverse;
    input.debug.traceStepsMax=64;
    // Bounds pruning must compare the encoded conservative distance under
    // nonuniform scale, rather than the much larger world-space box distance.
    auto bounded=input;
    auto nearer=object,stretched=object;
    nearer.index=42;nearer.localToWorld=NLS::Maths::Matrix4::Translation({152,0,0});
    stretched.index=43;stretched.localToWorld.data[0]=100;
    bounded.objects={nearer,stretched};bounded.debug.visualization=DistanceFieldVisualization::Mesh;
    bounded.width=bounded.height=0;bounded.outputTexture.reset();
    bounded.probePositions={{150,0,0,1},{150,0,0,1},{150,0,0,1},{150,0,0,1}};
    execute(bounded,values);
    DistanceFieldSceneData scaledReference;scaledReference.Synchronize(bounded.objects);
    EXPECT_NEAR(values[0].x,scaledReference.SampleReference({150,0,0},0).distance,.03);
    EXPECT_LT(values[0].x,.8);
    // A one-pixel view produces a ray exactly parallel to two slab axes.
    bounded.objects={object};bounded.width=bounded.height=1;
    bounded.cameraPosition={0,0,5};bounded.debug.channel=DistanceFieldDebugChannel::Surface;
    viewTarget.extent={1,1,1};bounded.outputTexture=device->CreateTexture(viewTarget);
    ASSERT_TRUE(bounded.outputTexture);
    std::array<uint8_t,4> axisPixel{};
    for(const bool inside:{false,true})
    {
        bounded.inverseViewProjection=inside?NLS::Maths::Matrix4::Inverse(camera.GetProjectionMatrix()):oldInverse;
        bounded.cameraPosition=inside?NLS::Maths::Vector3{0,0,0}:NLS::Maths::Vector3{0,0,5};
        execute(bounded,values);
        ASSERT_TRUE(device->ReadPixelsChecked(bounded.outputTexture,0,0,1,1,
            NLS::Render::EPixelDataFormat::RGBA,NLS::Render::EPixelDataType::UNSIGNED_BYTE,axisPixel.data()).Succeeded());
        EXPECT_GT((std::max)({axisPixel[0],axisPixel[1],axisPixel[2]}),30) << "Ray from inside=" << inside;
    }
    input.cameraPosition={0,0,0};
    input.debug.channel=DistanceFieldDebugChannel::Residency;
    for(const auto mode:{DistanceFieldVisualization::Global,DistanceFieldVisualization::Mesh})
    {
        input.debug.visualization=mode; execute(input,values);
        ASSERT_TRUE(device->ReadPixelsChecked(input.outputTexture,0,0,64,64,
            NLS::Render::EPixelDataFormat::RGBA,NLS::Render::EPixelDataType::UNSIGNED_BYTE,image.data()).Succeeded());
        EXPECT_GT(image[(32*64+32)*4+1],image[(32*64+32)*4]);
    }
    input.debug.visualization=DistanceFieldVisualization::Global; input.debug.channel=DistanceFieldDebugChannel::Surface;
    input.outputTexture.reset(); input.width=input.height=0; input.cameraPosition={0,0,0};
    input.frameSerial=3;
    input.objects[0].localToWorld=NLS::Maths::Matrix4::Translation({4,0,0});
    input.objects[0].localToWorld.data[0]=-2; input.objects[0].localToWorld.data[5]=3; input.objects[0].localToWorld.data[10]=.5f;
    input.objects[0].mostlyStatic=false;
    execute(input,values);
    EXPECT_GT(values[0].x,0); EXPECT_LT(values[2].x,0);
    auto second=input; second.viewId=DistanceFieldSystem::AllocateViewId(); second.viewLifetime=std::make_shared<int>(2);
    second.objects={object}; second.frameSerial=4;
    const auto duplicate=execute(second,values);
    EXPECT_LT(values[0].x,0); EXPECT_EQ(duplicate.residentBricks,first.residentBricks);
    second.viewLifetime.reset();
    input.frameSerial=5; input.objects.clear();
    execute(input,values);
    for(const auto& value:values) EXPECT_EQ(value.z,0);
    // Recycled primitive slots and replacement meshes invalidate both caches.
    auto replacement=object; replacement.sceneId=2; replacement.generation=2;
    input.objects={replacement}; input.frameSerial=6; execute(input,values);
    EXPECT_LT(values[0].x,0); EXPECT_TRUE(values[2].z==0 || values[2].x>0);
    auto smallBox=Box(); for(auto& vertex:smallBox.vertices) for(float& coordinate:vertex.position) coordinate*=.5f;
    const auto rebuilt=BuildMeshDistanceField({&smallBox,1},Settings()); ASSERT_TRUE(rebuilt.asset);
    input.objects[0].asset=rebuilt.asset; input.frameSerial=7; execute(input,values);
    EXPECT_LT(values[0].x,0); EXPECT_TRUE(values[1].z==0 || values[1].x>0);
    input.objects[0].enabled=false; input.frameSerial=8; execute(input,values);
    for(const auto& value:values) EXPECT_EQ(value.z,0);
    input.objects[0].enabled=true; input.cameraPosition={2,0,0}; input.frameSerial=9; execute(input,values);
    EXPECT_EQ(values[0].z,1); EXPECT_LT(values[0].x,0);
    input.cameraPosition={10000,10000,10000}; input.frameSerial=10; execute(input,values);
    for(const auto& value:values) EXPECT_EQ(value.z,0);
    input.cameraPosition={0,0,0}; input.frameSerial=11; execute(input,values);
    EXPECT_EQ(values[0].z,1); EXPECT_LT(values[0].x,0);
    input.objects.clear(); input.frameSerial=12; execute(input,values);
    for(const auto& value:values) EXPECT_EQ(value.z,0);
    // Identical artifacts can be mounted under different project/install roots.
    // Their content identity, rather than their host path, owns the atlas data.
    namespace coreAssets=NLS::Core;
    const auto sharedRoot=std::filesystem::current_path()/"build/tmp"/("distance-field-shared-"+NLS::Guid::New().ToString());
    const auto mainBytes=SerializeDistanceFieldArtifact(BoxField());
    const auto contentHash=coreAssets::ToHexString(coreAssets::ComputeSha256(mainBytes.data(),mainBytes.size()));
    std::array<std::string,2> meshPaths;
    for(uint32_t copy=0;copy<2;++copy)
    {
        const auto directory=sharedRoot/std::to_string(copy); std::filesystem::create_directories(directory);
        coreAssets::ArtifactManifest manifest; manifest.sourceAssetId=coreAssets::AssetId::New(); manifest.targetPlatform="win64-dx12";
        coreAssets::ImportedArtifact mesh; mesh.subAssetKey="mesh:shared"; mesh.artifactType=coreAssets::ArtifactType::Mesh;
        mesh.artifactPath=(directory/"shared.nmesh").generic_string(); meshPaths[copy]=mesh.artifactPath; manifest.subAssets.push_back(mesh);
        for(uint32_t mip=0;mip<3;++mip)
        {
            const auto bytes=mip==2?mainBytes:SerializeDistanceFieldMip(BoxField().mips[mip]);
            const auto path=directory/("field-"+std::to_string(mip)+".nldf");
            { std::ofstream file(path,std::ios::binary); file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size()); }
            coreAssets::ImportedArtifact field; field.subAssetKey=DistanceFieldSubAssetKey(mesh.subAssetKey,mip==2?MipCount:mip);
            field.artifactType=coreAssets::ArtifactType::MeshDistanceField; field.artifactPath=path.generic_string();
            field.loaderId=mip==2?"mesh-distance-field":"mesh-distance-field-mip";
            if(mip==2) field.contentHash=contentHash;
            manifest.subAssets.push_back(std::move(field));
        }
        RegisterDistanceFieldManifest(manifest);
    }
    uint64_t nextDiskFrame=13;
    const auto settle=[&]()
    {
        DistanceFieldStats stats;
        for(int attempt=0;attempt<64;++attempt)
        {
            input.frameSerial=nextDiskFrame++; stats=execute(input,values);
            if(values[0].z!=0 && !DistanceFieldSystem::HasPendingWork()) return stats;
        }
        ADD_FAILURE() << "Artifact-backed field did not finish loading";
        return stats;
    };
    auto diskObject=object; diskObject.asset.reset(); diskObject.meshArtifactPath=meshPaths[0];
    input.objects={diskObject}; const auto oneArtifact=settle();
    diskObject.index++; diskObject.meshArtifactPath=meshPaths[1]; input.objects.push_back(diskObject);
    const auto sharedArtifacts=settle();
    EXPECT_EQ(sharedArtifacts.objects,2u); EXPECT_EQ(sharedArtifacts.residentBricks,oneArtifact.residentBricks);
    input.objects.clear(); input.frameSerial=nextDiskFrame++; execute(input,values);
    // An empty second view must not hide another view's unfinished uploads
    // from the frame-cache invalidation signal.
    auto largeField=std::make_shared<MeshDistanceFieldArtifact>(BoxField());
    largeField->buildIdentity+="-upload-budget";
    auto& largeMip=largeField->mips[0]; largeMip.grid={32,32,32};
    largeMip.indirection.resize(32*32*32); largeMip.bricks.assign(32*32*32*512,128);
    for(uint32_t brick=0;brick<largeMip.indirection.size();++brick) largeMip.indirection[brick]=brick;
    auto largeObject=object; largeObject.asset=largeField;
    input.objects={largeObject}; input.frameSerial=nextDiskFrame++;
    const auto partialUpload=execute(input,values);
    EXPECT_LE(partialUpload.uploadedBytes,8u*1024u*1024u);
    ASSERT_TRUE(DistanceFieldSystem::HasPendingWork());
    auto emptyView=input; emptyView.objects.clear(); emptyView.viewId=DistanceFieldSystem::AllocateViewId();
    emptyView.viewLifetime=DistanceFieldSystem::CreateViewLifetime(); execute(emptyView,values);
    EXPECT_TRUE(DistanceFieldSystem::HasPendingWork());
    emptyView.viewLifetime.reset();
    for(int attempt=0;attempt<4 && DistanceFieldSystem::HasPendingWork();++attempt)
    { input.frameSerial=nextDiskFrame++; execute(input,values); }
    EXPECT_FALSE(DistanceFieldSystem::HasPendingWork());
    input.objects.clear(); input.frameSerial=nextDiskFrame++; execute(input,values);
    // Three views of a very large object exceed the shared page pool. Invalid
    // pages must remain invalid, and releasing views must make retries succeed.
    std::array<DistanceFieldFrameInput,3> pressure;
    uint64_t frameSerial=nextDiskFrame;
    for(auto& view:pressure)
    {
        view=input; view.viewId=DistanceFieldSystem::AllocateViewId(); view.viewLifetime=DistanceFieldSystem::CreateViewLifetime();
        view.objects={object}; view.objects[0].localToWorld.data[0]=4096;
        view.objects[0].localToWorld.data[5]=4096; view.objects[0].localToWorld.data[10]=4096;
        view.frameSerial=frameSerial++; execute(view,values);
        for(uint32_t i=0;i<3;++i) if(values[i].z!=0) { EXPECT_TRUE(std::isfinite(values[i].x)); EXPECT_LT(values[i].x,0); }
    }
    DistanceFieldStats exhausted;
    for(int i=0;i<10;++i) { pressure[2].frameSerial=frameSerial++; exhausted=execute(pressure[2],values); }
    EXPECT_GT(exhausted.allocationFailures,0u);
    EXPECT_GT(exhausted.allocationRetries,0u);
    EXPECT_LE(exhausted.residentPages,131072u);
    pressure[0].viewLifetime.reset(); pressure[1].viewLifetime.reset();
    pressure[2].debug.forceRebuild=true; pressure[2].frameSerial=frameSerial++;
    execute(pressure[2],values);
    for(uint32_t i=0;i<3;++i) { EXPECT_EQ(values[i].z,1); EXPECT_LT(values[i].x,0); }
    if(messages)
        for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i)
        {
            SIZE_T size=0; if(FAILED(messages->GetMessage(i,nullptr,&size))) continue;
            std::vector<uint8_t> storage(size); auto* message=reinterpret_cast<D3D12_MESSAGE*>(storage.data());
            if(SUCCEEDED(messages->GetMessage(i,message,&size)) && message->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)
                ADD_FAILURE() << message->pDescription;
        }
#endif
}

TEST(DistanceFieldGpuTests, Dx12FrameBufferReusePreservesImmutableSnapshotsAndViewLifetime)
{
#if !defined(_WIN32)
    GTEST_SKIP() << "DX12 distance field validation runs on Windows";
#else
    namespace rhi = NLS::Render;
    namespace context = NLS::Render;
    auto& executor=context::RhiCommandListExecutor::Get();
    if(executor.IsInitialized()) GTEST_SKIP() << "Another suite owns the RHI executor";
    executor.ResetForTesting();
    executor.Initialize(context::RhiThreadMode::None,{});
    struct Shutdown
    {
        context::RhiCommandListExecutor& executor;
        ~Shutdown() { executor.Shutdown(); executor.ResetForTesting(); }
    } shutdown{executor};
    NLS::Render::DriverSettings settings;
    settings.debugMode=true; settings.graphicsBackend=NLS::Render::EGraphicsBackend::DX12;
    auto device=NLS::Render::CreateRhiDevice(settings);
    if(!device || !device->IsBackendReady()) GTEST_SKIP() << "No DX12 device is available";
    executor.SetTargets(context::RhiCommandListExecutor::CreateDeviceTargets(device));
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> messages;
    auto* native=static_cast<ID3D12Device*>(device->GetNativeDeviceInfo().device);
    if(native) native->QueryInterface(IID_PPV_ARGS(&messages));
    if(messages) messages->ClearStoredMessages();
    auto system=DistanceFieldSystem::Get(device);
    const auto execute=[&](const DistanceFieldFrameResources& built)
    {
        ASSERT_TRUE(built.stats.diagnostic.empty()) << built.stats.diagnostic;
        if(built.passes.empty()) return;
        auto pool=device->CreateCommandPool(rhi::QueueType::Graphics,"DistanceFieldCacheValidation");
        auto commands=pool->CreateCommandBuffer("DistanceFieldCacheValidation");
        commands->Begin();
        for(const auto& pass:built.passes) context::RecordComputeDispatchInputs(*commands,pass.computeDispatchInputs);
        commands->End();
        auto fence=device->CreateFence("DistanceFieldCacheComplete"); fence->Reset();
        rhi::RHISubmitDesc submit; submit.commandBuffers={commands}; submit.signalFence=fence;
        const auto submitted=device->GetQueue(rhi::QueueType::Graphics)->SubmitChecked(submit);
        ASSERT_TRUE(submitted.Succeeded()) << submitted.message;
        ASSERT_TRUE(fence->Wait(30000000000ull));
    };
    const auto uploadBytes=[](const std::shared_ptr<rhi::RHIBuffer>& buffer)
    {
        std::vector<uint8_t> bytes;
        if(!buffer) { ADD_FAILURE() << "Missing immutable buffer"; return bytes; }
        EXPECT_EQ(buffer->GetDesc().memoryUsage,rhi::MemoryUsage::CPUToGPU);
        auto* resource=static_cast<ID3D12Resource*>(buffer->GetNativeBufferHandle().handle);
        if(!resource) { ADD_FAILURE() << "Missing DX12 upload resource"; return bytes; }
        void* mapped=nullptr;
        const D3D12_RANGE readRange{0,static_cast<SIZE_T>(buffer->GetDesc().size)};
        if(FAILED(resource->Map(0,&readRange,&mapped))) { ADD_FAILURE() << "Upload buffer map failed"; return bytes; }
        bytes.resize(readRange.End); std::memcpy(bytes.data(),mapped,bytes.size());
        const D3D12_RANGE noWrites{0,0}; resource->Unmap(0,&noWrites);
        return bytes;
    };
    const auto scratch=[](const DistanceFieldFrameResources& built,const char* name)
    {
        for(const auto& pass:built.passes)
            for(const auto& access:pass.bufferResourceAccesses)
                if(access.buffer && access.buffer->GetDesc().debugName==name) return access.buffer;
        return std::shared_ptr<rhi::RHIBuffer>{};
    };
    const auto readProbe=[&](const DistanceFieldFrameResources& built)
    {
        NLS::Maths::Vector4 value{};
        rhi::RHIBufferReadbackDesc read;
        read.source=built.probeResults; read.sourceState=built.probeResults->GetState();
        read.data=&value; read.size=sizeof(value);
        const auto readback=device->BeginReadBuffer(read);
        EXPECT_TRUE(readback.Succeeded()) << readback.message;
        if(readback.completion) EXPECT_TRUE(readback.completion->Wait(30000000000ull).Succeeded());
        return value;
    };
    std::weak_ptr<const void> retiredView;
    {
        DistanceFieldFrameInput input;
        input.viewId=DistanceFieldSystem::AllocateViewId();
        input.viewLifetime=DistanceFieldSystem::CreateViewLifetime(); retiredView=input.viewLifetime;
        DistanceFieldObjectInput object;
        object.sceneId=1; object.index=3; object.generation=1;
        object.asset=std::make_shared<MeshDistanceFieldArtifact>(BoxField()); input.objects={object};
        auto initial=system->BuildFrame(input); ASSERT_TRUE(initial.gpuResources); execute(initial);
        auto idle=system->BuildFrame(input); ASSERT_TRUE(idle.gpuResources);
        ASSERT_TRUE(idle.passes.empty()); ASSERT_EQ(idle.stats.dirtyPages,0u);
        EXPECT_FALSE(idle.probeResults);
        auto unchanged=system->BuildFrame(input); ASSERT_TRUE(unchanged.gpuResources);
        EXPECT_TRUE(unchanged.passes.empty());
        EXPECT_NE(unchanged.gpuResources,idle.gpuResources);
        EXPECT_NE(unchanged.gpuResources->lifetime,idle.gpuResources->lifetime);
        EXPECT_EQ(unchanged.gpuResources->objects,idle.gpuResources->objects);
        EXPECT_EQ(unchanged.gpuResources->meshIndirection,idle.gpuResources->meshIndirection);
        EXPECT_EQ(unchanged.gpuResources->samplingConstants,idle.gpuResources->samplingConstants);
        const auto oldObjects=uploadBytes(idle.gpuResources->objects);
        const auto oldConstants=uploadBytes(idle.gpuResources->samplingConstants);
        ASSERT_FALSE(oldObjects.empty()); ASSERT_FALSE(oldConstants.empty());

        input.traceDistance+=1;
        auto constantsChanged=system->BuildFrame(input); ASSERT_TRUE(constantsChanged.gpuResources);
        EXPECT_TRUE(constantsChanged.passes.empty());
        EXPECT_EQ(constantsChanged.gpuResources->objects,idle.gpuResources->objects);
        EXPECT_EQ(constantsChanged.gpuResources->meshIndirection,idle.gpuResources->meshIndirection);
        EXPECT_NE(constantsChanged.gpuResources->samplingConstants,idle.gpuResources->samplingConstants);
        EXPECT_EQ(uploadBytes(idle.gpuResources->samplingConstants),oldConstants);
        EXPECT_NE(uploadBytes(constantsChanged.gpuResources->samplingConstants),oldConstants);

        input.objects[0].localToWorld=NLS::Maths::Matrix4::Translation({4,0,0});
        auto moved=system->BuildFrame(input); ASSERT_TRUE(moved.gpuResources);
        EXPECT_NE(moved.gpuResources->objects,idle.gpuResources->objects);
        EXPECT_EQ(moved.gpuResources->meshIndirection,idle.gpuResources->meshIndirection);
        EXPECT_EQ(uploadBytes(idle.gpuResources->objects),oldObjects);
        EXPECT_NE(uploadBytes(moved.gpuResources->objects),oldObjects);
        std::shared_ptr<rhi::RHIBindingSet> resetBindings;
        std::vector<std::shared_ptr<rhi::RHIBindingSet>> composeBindings;
        for(const auto& pass:moved.passes)
        {
            const auto binding=pass.computeDispatchInputs.front().bindingSets.front().bindingSet;
            if(pass.debugName=="DistanceField.ResetWork") resetBindings=binding;
            if(pass.debugName=="DistanceField.CullPages" || pass.debugName=="DistanceField.AllocatePages")
                EXPECT_EQ(binding,resetBindings) << "Unchanged per-frame bindings should be shared across kernels";
            if(pass.debugName=="DistanceField.ComposePages") composeBindings.push_back(binding);
        }
        ASSERT_TRUE(resetBindings); ASSERT_EQ(composeBindings.size(),2u);
        EXPECT_EQ(composeBindings.front(),resetBindings);
        EXPECT_NE(composeBindings.front(),composeBindings.back()) << "Static and dynamic cache filters need distinct constants";
        execute(moved);

        // Build both frames before executing either: an update of shared probe
        // positions or scratch would change the first frame's queued result.
        input.probePositions={{4,0,0,1}};
        auto inside=system->BuildFrame(input); ASSERT_TRUE(inside.probeResults);
        input.probePositions={{0,0,0,1}};
        auto outside=system->BuildFrame(input); ASSERT_TRUE(outside.probeResults);
        EXPECT_NE(inside.probeResults,outside.probeResults);
        for(const auto* name:{"DistanceField.Candidates","DistanceField.ComposeWork","DistanceField.DispatchArguments"})
        {
            ASSERT_TRUE(scratch(inside,name)) << name;
            ASSERT_TRUE(scratch(outside,name)) << name;
            EXPECT_NE(scratch(inside,name),scratch(outside,name)) << name;
        }
        execute(inside); execute(outside);
        const auto insideValue=readProbe(inside),outsideValue=readProbe(outside);
        EXPECT_EQ(insideValue.z,1); EXPECT_LT(insideValue.x,0);
        EXPECT_TRUE(outsideValue.z==0 || outsideValue.x>0);

        std::weak_ptr<rhi::RHIBuffer> retiredProbe=inside.probeResults;
        inside={};
        input.probePositions={{4,0,0,1}};
        auto reusedProbe=system->BuildFrame(input); ASSERT_TRUE(reusedProbe.probeResults);
        EXPECT_EQ(retiredProbe.lock(),reusedProbe.probeResults)
            << "Completed work buffers should be reused once their frame is released";
        input.probePositions.assign(9,{0,0,0,1});
        auto largerProbe=system->BuildFrame(input); ASSERT_TRUE(largerProbe.probeResults);
        EXPECT_GE(largerProbe.probeResults->GetDesc().size,9u*sizeof(NLS::Maths::Vector4));
        EXPECT_NE(reusedProbe.probeResults,largerProbe.probeResults);
        execute(reusedProbe); execute(largerProbe);
        EXPECT_LT(readProbe(reusedProbe).x,0);
        const auto largerValue=readProbe(largerProbe);
        EXPECT_TRUE(largerValue.z==0 || largerValue.x>0);

        // Keep more work frames than the pool can retain. The fallback must
        // remain independent, and releasing all frames must not pin their view.
        std::vector<DistanceFieldFrameResources> queuedProbes;
        std::weak_ptr<rhi::RHIBuffer> fallbackProbe;
        for(int frameIndex=0;frameIndex<16;++frameIndex)
        {
            input.probePositions={{frameIndex%2 ? 0.f : 4.f,0,0,1}};
            auto queued=system->BuildFrame(input); ASSERT_TRUE(queued.probeResults);
            for(const auto& previous:queuedProbes) EXPECT_NE(previous.probeResults,queued.probeResults);
            fallbackProbe=queued.probeResults;
            queuedProbes.push_back(std::move(queued));
        }
        for(size_t frameIndex=0;frameIndex<queuedProbes.size();++frameIndex)
        {
            execute(queuedProbes[frameIndex]);
            const auto value=readProbe(queuedProbes[frameIndex]);
            if(frameIndex%2) EXPECT_TRUE(value.z==0 || value.x>0);
            else { EXPECT_EQ(value.z,1); EXPECT_LT(value.x,0); }
        }
        queuedProbes.clear();
        EXPECT_TRUE(fallbackProbe.expired()) << "The bounded pool must not retain overflow allocations";

        input.probePositions.clear(); input.debug.visualization=DistanceFieldVisualization::Global;
        input.width=input.height=8;
        auto visualA=system->BuildFrame(input),visualB=system->BuildFrame(input);
        ASSERT_FALSE(visualA.passes.empty()); ASSERT_FALSE(visualB.passes.empty());
        for(const auto* name:{"DistanceField.Candidates","DistanceField.ComposeWork","DistanceField.DispatchArguments"})
        {
            ASSERT_TRUE(scratch(visualA,name)) << name;
            ASSERT_TRUE(scratch(visualB,name)) << name;
            EXPECT_NE(scratch(visualA,name),scratch(visualB,name)) << name;
        }
        execute(visualA); execute(visualB);
        EXPECT_FALSE(retiredView.expired());
    }
    // Cached buffers must not retain FrameOwner, whose input pins the view.
    ASSERT_TRUE(retiredView.expired());
    DistanceFieldFrameInput other;
    other.viewId=DistanceFieldSystem::AllocateViewId(); other.viewLifetime=DistanceFieldSystem::CreateViewLifetime();
    auto released=system->BuildFrame(other);
    EXPECT_TRUE(std::any_of(released.passes.begin(),released.passes.end(),[](const auto& pass)
        { return pass.debugName=="DistanceField.ReleaseView"; }));
    std::shared_ptr<rhi::RHIBindingSet> releasedViewBindings;
    for(const auto& pass:released.passes)
    {
        const auto binding=pass.computeDispatchInputs.front().bindingSets.front().bindingSet;
        if(pass.debugName=="DistanceField.ReleaseView") releasedViewBindings=binding;
        else if(releasedViewBindings) EXPECT_NE(binding,releasedViewBindings)
            << "Releasing an older view must bind its own page table";
    }
    execute(released);
    releasedViewBindings.reset();
    released={};
    std::weak_ptr<rhi::RHIBuffer> exclusiveConstants;
    {
        auto stable=system->BuildFrame(other); ASSERT_TRUE(stable.gpuResources);
        ASSERT_TRUE(stable.passes.empty());
        exclusiveConstants=stable.gpuResources->samplingConstants;
    }
    other.traceDistance+=1;
    auto exclusiveChanged=system->BuildFrame(other); ASSERT_TRUE(exclusiveChanged.gpuResources);
    EXPECT_EQ(exclusiveConstants.lock(),exclusiveChanged.gpuResources->samplingConstants)
        << "A buffer whose only owner is the cache can be updated without allocating";
    const auto exclusiveBytes=uploadBytes(exclusiveChanged.gpuResources->samplingConstants);
    other.traceDistance+=1;
    auto retainedChanged=system->BuildFrame(other); ASSERT_TRUE(retainedChanged.gpuResources);
    EXPECT_NE(exclusiveChanged.gpuResources->samplingConstants,retainedChanged.gpuResources->samplingConstants);
    EXPECT_EQ(uploadBytes(exclusiveChanged.gpuResources->samplingConstants),exclusiveBytes)
        << "Keeping a snapshot must prevent its buffer from being rewritten";
    if(messages) for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i)
    {
        SIZE_T size=0; if(FAILED(messages->GetMessage(i,nullptr,&size))) continue;
        std::vector<uint8_t> storage(size); auto* message=reinterpret_cast<D3D12_MESSAGE*>(storage.data());
        if(SUCCEEDED(messages->GetMessage(i,message,&size)) && message->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)
            ADD_FAILURE() << message->pDescription;
    }
#endif
}

TEST(DistanceFieldGpuTests, VolumeMipRegionAndStorageImageReflectionRoundTrip)
{
#if !defined(_WIN32)
    GTEST_SKIP() << "DX12 volume validation runs on Windows";
#else
    namespace rhi = NLS::Render;
    namespace shader = NLS::Render;
    namespace resources = NLS::Render;
    namespace context = NLS::Render;
    auto& executor=context::RhiCommandListExecutor::Get();
    if(executor.IsInitialized()) GTEST_SKIP() << "Another suite owns the RHI executor";
    executor.ResetForTesting();
    executor.Initialize(context::RhiThreadMode::None,{});
    struct Shutdown { context::RhiCommandListExecutor& executor; ~Shutdown(){executor.Shutdown();executor.ResetForTesting();} } shutdown{executor};
    NLS::Render::DriverSettings settings; settings.debugMode=true;
    settings.graphicsBackend=NLS::Render::EGraphicsBackend::DX12;
    auto device=NLS::Render::CreateRhiDevice(settings);
    if (!device || !device->IsBackendReady())
        GTEST_SKIP() << "No DX12 device is available for distance field validation.";
    executor.SetTargets(context::RhiCommandListExecutor::CreateDeviceTargets(device));
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> messages;
    auto* native=static_cast<ID3D12Device*>(device->GetNativeDeviceInfo().device);
    if(native) native->QueryInterface(IID_PPV_ARGS(&messages));
    if(messages) messages->ClearStoredMessages();
    rhi::RHITextureDesc desc; desc.dimension=rhi::TextureDimension::Texture3D;
    desc.extent={16,16,16}; desc.mipLevels=3; desc.format=rhi::TextureFormat::R8;
    desc.usage=rhi::TextureUsageFlags::Sampled|rhi::TextureUsageFlags::CopyDst;
    auto volume=device->CreateTexture(desc); ASSERT_TRUE(volume);
    std::vector<uint8_t> data(20);
    for(uint32_t z=0;z<2;++z) for(uint32_t y=0;y<2;++y) for(uint32_t x=0;x<2;++x)
        data[z*13+y*5+x]=uint8_t(50+40*z+10*y+x);
    rhi::RHITextureUpdateDesc update; update.texture=volume; update.data=data.data(); update.dataSize=data.size();
    update.mipLevel=2; update.x=update.y=update.z=1; update.extent={2,2,2}; update.rowPitch=5; update.slicePitch=13;
    ASSERT_TRUE(device->UpdateTexture(update).Succeeded());
    update.z=3; EXPECT_FALSE(device->UpdateTexture(update).Succeeded());
    const auto root=std::filesystem::current_path()/"build/tmp/distance-field-volume";
    std::filesystem::create_directories(root);
    const auto source=root/"volume.hlsl";
    { std::ofstream file(source); file << R"(
Texture3D<float> Input : register(t0);
RWStructuredBuffer<uint> Output : register(u0);
RWTexture3D<float> OutputVolume : register(u1);
[numthreads(2,2,2)] void Main(uint3 p:SV_DispatchThreadID)
{
    float value=Input.Load(int4(p+1,2));
    Output[(p.z*2+p.y)*2+p.x]=(uint)round(value*255);
    OutputVolume[p]=value;
}
)"; }
    shader::ShaderCompiler compiler;
    shader::ShaderCompilationInput input; input.assetPath=source.string(); input.stage=shader::ShaderCompilationStage::Compute;
    input.options.targetPlatform=shader::ShaderTargetPlatform::DXIL; input.options.targetProfile="cs_6_0";
    input.options.entryPoint="Main"; input.options.artifactDirectory=(root/"cache").string();
    const auto compiled=compiler.Compile(input);
    ASSERT_EQ(compiled.status,shader::ShaderCompilationStatus::Succeeded) << compiled.diagnostics;
    const auto reflection=compiler.Reflect(input,compiled);
    const auto checkReflection=[](const resources::ShaderReflection& reflection)
    {
        for(const auto& name:{"Input","OutputVolume"})
        {
            const auto property=std::find_if(reflection.properties.begin(),reflection.properties.end(),[&](const auto& p){return p.name==name;});
            ASSERT_NE(property,reflection.properties.end()) << name;
            EXPECT_EQ(property->textureDimension,rhi::TextureDimension::Texture3D);
            EXPECT_EQ(property->kind,std::string_view(name)=="Input"?resources::ShaderResourceKind::SampledTexture:resources::ShaderResourceKind::StorageTexture);
        }
    };
    checkReflection(reflection);
    NLS::Render::ShaderArtifact artifact; artifact.sourcePath=source.string(); artifact.subAssetKey="shader:volume";
    artifact.reflection=reflection; artifact.stages.push_back({shader::ShaderCompilationStage::Compute,shader::ShaderTargetPlatform::DXIL,"Main","cs_6_0",compiled,0});
    const auto loaded=NLS::Render::DeserializeShaderArtifact(NLS::Render::SerializeShaderArtifact(artifact));
    ASSERT_TRUE(loaded); checkReflection(loaded->reflection);
    auto spirvInput=input; spirvInput.options.targetPlatform=shader::ShaderTargetPlatform::SPIRV;
    const auto spirv=compiler.Compile(spirvInput);
    ASSERT_EQ(spirv.status,shader::ShaderCompilationStatus::Succeeded) << spirv.diagnostics;
    resources::ShaderReflection spirvReflection; std::string spirvError;
    ASSERT_TRUE(resources::ReflectSpirvShader(spirv.bytecode,shader::ShaderCompilationStage::Compute,spirvReflection,spirvError)) << spirvError;
    checkReflection(spirvReflection);
    const auto samplingSource=root/"sampling.hlsl";
    { std::ofstream file(samplingSource); file << R"(
#include "DistanceFieldSampling.hlsli"
[numthreads(1,1,1)] void Main(uint3 id:SV_DispatchThreadID)
{
    DistanceFieldSample result=SampleGlobalDistanceField(float3(0,0,0));
    ProbeResults[0]=float4(result.Distance,result.Gradient);
}
)"; }
    auto samplingInput=input; samplingInput.assetPath=samplingSource.string();
    samplingInput.options.includeDirectories.push_back((std::filesystem::current_path()/"App/Assets/Engine/Shaders/HLSL").string());
    const auto samplingCompiled=compiler.Compile(samplingInput);
    EXPECT_EQ(samplingCompiled.status,shader::ShaderCompilationStatus::Succeeded) << samplingCompiled.diagnostics;
    auto layoutDescs=resources::BuildExplicitBindingLayoutDescsBySet(reflection,"Volume");
    ASSERT_FALSE(layoutDescs.empty());
    auto layout=device->CreateBindingLayout(layoutDescs[0]); ASSERT_TRUE(layout);
    rhi::RHIPipelineLayoutDesc pipelineLayoutDesc; pipelineLayoutDesc.bindingLayouts={layout};
    auto pipelineLayout=device->CreatePipelineLayout(pipelineLayoutDesc);
    rhi::RHIShaderModuleDesc module; module.stage=rhi::ShaderStage::Compute; module.targetBackend=rhi::NativeBackendType::DX12;
    module.entryPoint="Main"; module.bytecode=compiled.bytecode;
    rhi::RHIComputePipelineDesc pipelineDesc; pipelineDesc.pipelineLayout=pipelineLayout; pipelineDesc.computeShader=device->CreateShaderModule(module);
    auto pipeline=device->CreateComputePipeline(pipelineDesc); ASSERT_TRUE(pipeline);
    rhi::RHIBufferDesc outputDesc; outputDesc.size=32; outputDesc.usage=rhi::BufferUsageFlags::Storage|rhi::BufferUsageFlags::CopySrc;
    auto output=device->CreateBuffer(outputDesc); ASSERT_TRUE(output);
    desc.mipLevels=1; desc.extent={2,2,2}; desc.format=rhi::TextureFormat::R32F;
    desc.usage=rhi::TextureUsageFlags::Storage|rhi::TextureUsageFlags::Sampled;
    auto resultVolume=device->CreateTexture(desc); ASSERT_TRUE(resultVolume);
    rhi::RHITextureViewDesc viewDesc; viewDesc.viewType=rhi::TextureViewType::Texture3D;
    rhi::RHIBindingSetDesc bindings; bindings.layout=layout;
    rhi::RHIBindingSetEntry sampled; sampled.type=rhi::BindingType::Texture; sampled.binding=0;
    viewDesc.subresourceRange.mipLevelCount=3;
    sampled.textureView=device->CreateTextureView(volume,viewDesc); bindings.entries.push_back(sampled);
    rhi::RHIBindingSetEntry stored; stored.type=rhi::BindingType::StorageBuffer; stored.binding=0; stored.buffer=output; stored.elementStride=4;
    bindings.entries.push_back(stored);
    rhi::RHIBindingSetEntry image; image.type=rhi::BindingType::RWTexture; image.binding=1;
    viewDesc.subresourceRange.mipLevelCount=1;
    image.textureView=device->CreateTextureView(resultVolume,viewDesc); bindings.entries.push_back(image);
    auto bindingSet=device->CreateBindingSet(bindings); ASSERT_TRUE(bindingSet);
    auto pool=device->CreateCommandPool(rhi::QueueType::Graphics,"VolumeValidation");
    auto commands=pool->CreateCommandBuffer("VolumeValidation"); commands->Begin();
    rhi::RHIBarrierDesc barrier;
    barrier.bufferBarriers.push_back({output,rhi::ResourceState::Unknown,rhi::ResourceState::ShaderWrite});
    barrier.textureBarriers.push_back({resultVolume,rhi::ResourceState::Unknown,rhi::ResourceState::ShaderWrite});
    commands->Barrier(barrier); commands->BindComputePipeline(pipeline); commands->BindBindingSet(0,bindingSet); commands->Dispatch(1,1,1); commands->End();
    auto fence=device->CreateFence("VolumeValidationComplete"); fence->Reset();
    rhi::RHISubmitDesc submit; submit.commandBuffers={commands}; submit.signalFence=fence;
    ASSERT_TRUE(device->GetQueue(rhi::QueueType::Graphics)->SubmitChecked(submit).Succeeded()); ASSERT_TRUE(fence->Wait(30000000000ull));
    std::array<uint32_t,8> values{}; rhi::RHIBufferReadbackDesc read;
    read.source=output; read.sourceState=rhi::ResourceState::ShaderWrite; read.size=sizeof(values); read.data=values.data();
    const auto readback=device->BeginReadBuffer(read); ASSERT_TRUE(readback.Succeeded());
    if(readback.completion) ASSERT_TRUE(readback.completion->Wait(30000000000ull).Succeeded());
    for(uint32_t z=0;z<2;++z) for(uint32_t y=0;y<2;++y) for(uint32_t x=0;x<2;++x)
        EXPECT_EQ(values[(z*2+y)*2+x],50+40*z+10*y+x);
    if(messages) for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i)
    {
        SIZE_T size=0; if(FAILED(messages->GetMessage(i,nullptr,&size))) continue;
        std::vector<uint8_t> storage(size); auto* message=reinterpret_cast<D3D12_MESSAGE*>(storage.data());
        if(SUCCEEDED(messages->GetMessage(i,message,&size)) && message->Severity<=D3D12_MESSAGE_SEVERITY_ERROR) ADD_FAILURE()<<message->pDescription;
    }
#endif
}
