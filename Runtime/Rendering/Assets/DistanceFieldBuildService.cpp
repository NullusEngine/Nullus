#include "Rendering/Assets/DistanceFieldBuildService.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <fstream>
#include <unordered_map>
#include <unordered_set>
#include "Assets/SerializedFile.h"
#include "Json/json.hpp"
#include "Rendering/Assets/DistanceFieldArtifact.h"
#include "Rendering/Assets/SceneImportPipeline.h"

namespace NLS::Render
{
namespace
{
using Json = nlohmann::json;
using namespace NLS::Core;
std::string Digest(std::string_view text)
{return ToHexString(ComputeSha256(reinterpret_cast<const uint8_t*>(text.data()),text.size()));}
Json SourceJson(const DistanceFieldSourceDescription& source)
{
    Json j; j["version"]=1; j["meshes"]=Json::array();j["groups"]=Json::array();
    for (const auto& m : source.meshes)
    {
        j["meshes"].push_back({{"key", m.key}, {"logical", m.logicalKey}, {"geometry", m.geometryIdentity}, {"participates", m.participates}});
        if (!m.sections.empty())
            j["meshes"].back()["sections"] = m.sections;
    }
    for(const auto& g:source.groups)j["groups"].push_back({{"key",g.key},{"geometry",g.geometryIdentity},{"members",g.members}});
    return j;
}
bool SelectSections(MeshArtifactData& mesh, const std::vector<uint32_t>& sections)
{
    if (!ValidSubMeshRanges(mesh.subMeshes, static_cast<uint32_t>(mesh.indices.size())))
        return false;
    size_t count = 0;
    for (const auto ordinal : sections)
    {
        if (ordinal >= mesh.subMeshes.size())
            return false;
        const auto& part = mesh.subMeshes[ordinal];
        if (count > part.firstIndex)
            return false;
        for (uint32_t i = 0; i < part.indexCount; ++i)
            mesh.indices[count++] = mesh.indices[part.firstIndex + i];
    }
    mesh.indices.resize(count);
    mesh.subMeshes.clear();
    return true;
}

void Sum(DistanceFieldBuildStats& a,const DistanceFieldBuildStats& b)
{
    a.triangles+=b.triangles;a.builtMips+=b.builtMips;a.cachedMips+=b.cachedMips;a.bvhBuilds+=b.bvhBuilds;
    a.distanceQueries+=b.distanceQueries;a.signRays+=b.signRays;a.triangleTests+=b.triangleTests;
    a.sampledVoxels+=b.sampledVoxels;a.sharedSamples+=b.sharedSamples;a.candidateBricks+=b.candidateBricks;a.constantBricks+=b.constantBricks;
    a.scratchBytes=(std::max)(a.scratchBytes,b.scratchBytes);a.geometryMs+=b.geometryMs;a.bvhMs+=b.bvhMs;a.distanceMs+=b.distanceMs;
    a.signMs+=b.signMs;a.cacheMs+=b.cacheMs;a.totalMs+=b.totalMs;a.backend=b.backend;
}
std::vector<uint8_t> ReadCache(const std::filesystem::path& path)
{
    std::ifstream file(path,std::ios::binary|std::ios::ate);if(!file)return {};
    const auto size=file.tellg();if(size<=0 || size>std::streamoff(1024ull*1024*1024))return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(size));file.seekg(0);file.read(reinterpret_cast<char*>(bytes.data()),size);return file?bytes:std::vector<uint8_t>{};
}
std::shared_ptr<MeshDistanceFieldArtifact> Cached(const std::string& identity,const DistanceFieldBuildOptions& options,uint32_t level)
{
    if(options.cacheRoot.empty() || options.forceRebuild)return {};
    const auto root=options.cacheRoot/identity.substr(0,2)/identity;
    auto asset=DeserializeDistanceFieldArtifact(ReadCache(root/"main.nldf"));
    if(!asset || asset->buildIdentity!=identity)return {};
    if(level!=2)
    {auto mip=DeserializeDistanceFieldMip(ReadCache(root/("mip"+std::to_string(level)+".nldf")));if(!mip)return {};asset->mips[level]=std::move(*mip);}
    return std::make_shared<MeshDistanceFieldArtifact>(std::move(*asset));
}
struct Task
{
    std::vector<std::string> keys,members;
    std::string geometry,identity;
    bool fallback=false;
    uint32_t available=0;
    std::shared_ptr<MeshDistanceFieldArtifact> seed;
};
std::shared_ptr<MeshDistanceFieldArtifact> CoarseOnly(const MeshDistanceFieldArtifact& asset)
{
    auto result=std::make_shared<MeshDistanceFieldArtifact>();
    result->boundsMin=asset.boundsMin;result->boundsMax=asset.boundsMax;result->twoSided=asset.twoSided;result->buildIdentity=asset.buildIdentity;
    result->mips[2]=asset.mips[2];result->mipPaths=asset.mipPaths;
    for(uint32_t mip=0;mip<2;++mip){result->mips[mip].grid=asset.mips[mip].grid;result->mips[mip].maxDistance=asset.mips[mip].maxDistance;}
    return result;
}
std::vector<ArtifactPayload> Payloads(const Task& task,const MeshDistanceFieldArtifact& asset,uint32_t available,uint32_t level)
{
    std::vector<ArtifactPayload> result;
    for(const auto& key:task.keys)
    {
        auto main=CoarseOnly(asset);
        // Availability lives in the manifest. Keep the mandatory artifact stable
        // while detail payloads arrive so the GPU reuses its resident coarse mip.
        for(uint32_t i=0;i<2;++i)main->mipPaths[i]=DistanceFieldSubAssetKey(key,i);
        if(level!=2)
            result.push_back({DistanceFieldSubAssetKey(key,level),ArtifactType::MeshDistanceField,"mesh-distance-field-mip",
                key+" Distance Field Mip "+std::to_string(level),std::filesystem::path("distancefields")/(asset.buildIdentity+"-mip"+std::to_string(level)+".nldf"),SerializeDistanceFieldMipPayload(asset.mips[level])});
        result.push_back({DistanceFieldSubAssetKey(key),ArtifactType::MeshDistanceField,"mesh-distance-field",key+" Distance Field",
            std::filesystem::path("distancefields")/(asset.buildIdentity+"-main.nldf"),SerializeDistanceFieldArtifactPayload(*main)});
    }
    return result;
}

constexpr std::string_view kFieldInput = "model-distance-field-sections-v1";

template<typename ResolveSections>
DistanceFieldSourceDescription DescribeGeometry(const std::map<std::string, MeshArtifactData>& meshes, ResolveSections resolveSections)
{
    DistanceFieldSourceDescription result;
    std::map<std::string, std::vector<MeshArtifactData>> groups;
    std::map<std::string, std::vector<std::string>> members;
    for (const auto& [key, mesh] : meshes)
    {
        const auto name = key.starts_with("mesh:") ? key.substr(5) : key;
        const auto primitive = ParsePrimitiveMeshSourceKey(name);
        const auto logical = primitive ? primitive->first : name;
        auto [participates, sections] = resolveSections(key, logical, mesh);
        auto geometry = [&]()
        {
            if (sections.empty())
                return ComputeDistanceFieldGeometryIdentity({&mesh, 1});
            auto selected = mesh;
            if (!SelectSections(selected, sections))
                return std::string{};
            return ComputeDistanceFieldGeometryIdentity({&selected, 1});
        }();
        result.meshes.push_back({key, "mesh:" + logical, std::move(geometry), participates, std::move(sections)});
        if (participates && primitive)
        {
            groups["mesh:" + logical].push_back(mesh);
            members["mesh:" + logical].push_back(key);
        }
    }
    for (const auto& [key, sections] : groups)
        result.groups.push_back({key, ComputeDistanceFieldGeometryIdentity(sections), members[key]});
    result.identity = Digest(SourceJson(result).dump());
    return result;
}
} // namespace

DistanceFieldSourceDescription DescribeDistanceFieldSource(const ImportedScene& scene,
                                                           const std::map<std::string, MeshArtifactData>& meshes)
{
    std::unordered_set<std::string_view> deformed;
    for (const auto& mesh : scene.meshes)
        if (mesh.morphTargetCount)
            deformed.emplace(mesh.sourceKey);
    for (const auto& node : scene.nodes)
        if (!node.skinKey.empty())
            deformed.emplace(node.meshKey);

    const auto resolve = [&](const auto&, const auto& logical, const auto& mesh)
    {
        const auto opaque = [&](uint32_t material)
        {
            return material >= scene.materials.size() || scene.materials[material].alphaMode != "BLEND";
        };
        std::vector<uint32_t> sections;
        for (uint32_t i = 0; i < mesh.subMeshes.size(); ++i)
            if (opaque(mesh.subMeshes[i].sourceMaterialIndex))
                sections.push_back(i);
        const bool participates = !deformed.contains(logical) && (mesh.subMeshes.empty() ? opaque(mesh.materialIndex) : !sections.empty());
        if (!participates || sections.size() == mesh.subMeshes.size())
            sections.clear();
        return std::pair{participates, std::move(sections)};
    };
    return DescribeGeometry(meshes, resolve);
}

void RecordDistanceFieldSections(const DistanceFieldSourceDescription& source, std::vector<Core::ArtifactPayload>& payloads)
{
    std::unordered_map<std::string_view, const DistanceFieldSourceMesh*> records;
    for (const auto& mesh : source.meshes)
        records.emplace(mesh.key, &mesh);
    for (auto& payload : payloads)
    {
        if (payload.artifactType != Core::ArtifactType::Mesh)
            continue;
        const auto found = records.find(payload.subAssetKey);
        if (found == records.end())
            continue;
        const auto& record = *found->second;
        payload.dependencies.push_back({Core::AssetDependencyKind::RuntimeComponentCapability,
                                        std::string(kFieldInput),
                                        Json::array({record.participates, record.sections}).dump()});
    }
}

std::optional<DistanceFieldSourceDescription> RecoverDistanceFieldSource(
    const Core::ArtifactManifest& manifest, const std::map<std::string, MeshArtifactData>& meshes)
{
    using Selection = std::pair<bool, std::vector<uint32_t>>;
    std::map<std::string, Selection> bindings;
    try
    {
        for (const auto& entry : manifest.subAssets)
        {
            if (entry.artifactType != Core::ArtifactType::Mesh || entry.loaderId == "hlod-proxy")
                continue;
            const auto mesh = meshes.find(entry.subAssetKey);
            if (mesh == meshes.end() || !entry.dependencies)
                return {};
            const auto matches = [](const auto& item)
            {
                return item.kind == Core::AssetDependencyKind::RuntimeComponentCapability && item.value == kFieldInput;
            };
            const auto& dependencies = *entry.dependencies;
            const auto dependency = std::find_if(dependencies.begin(), dependencies.end(), matches);
            if (dependency == dependencies.end() || std::any_of(dependency + 1, dependencies.end(), matches))
                return {};
            const auto data = Json::parse(dependency->hashOrVersion);
            if (!data.is_array() || data.size() != 2 || !data[0].is_boolean() || !data[1].is_array())
                return {};
            Selection selection{data[0].get<bool>(), {}};
            for (const auto& item : data[1])
            {
                if (!selection.first || !item.is_number_unsigned())
                    return {};
                const auto ordinal = item.get<uint64_t>();
                if (ordinal >= mesh->second.subMeshes.size() || (!selection.second.empty() && ordinal <= selection.second.back()))
                    return {};
                selection.second.push_back(static_cast<uint32_t>(ordinal));
            }
            if (!bindings.emplace(entry.subAssetKey, std::move(selection)).second)
                return {};
        }
    }
    catch (const Json::exception&)
    {
        return {};
    }
    if (bindings.size() != meshes.size() || bindings.empty())
        return {};
    auto result = DescribeGeometry(meshes, [&](const auto& key, const auto&, const auto&)
                                   { return std::move(bindings.at(key)); });
    if (std::any_of(result.meshes.begin(), result.meshes.end(), [](const auto& mesh)
                    { return mesh.geometryIdentity.empty(); }))
        return {};
    return result;
}

std::vector<uint8_t> SerializeDistanceFieldSourcePayload(const DistanceFieldSourceDescription& source)
{
    auto json=SourceJson(source);json["identity"]=Digest(json.dump());const auto text=json.dump();
    return {text.begin(),text.end()};
}
std::vector<uint8_t> SerializeDistanceFieldSource(const DistanceFieldSourceDescription& source)
{
    SerializedFileMetadata metadata;metadata.artifactType=ArtifactType::MeshDistanceFieldSource;metadata.schemaName="mesh-distance-field-source";metadata.schemaVersion=1;
    return WriteSerializedFile(std::move(metadata),SerializeDistanceFieldSourcePayload(source));
}
std::optional<DistanceFieldSourceDescription> DeserializeDistanceFieldSourcePayload(const std::span<const uint8_t> bytes)
{
    try
    {
        auto j=Json::parse(bytes.data(),bytes.data()+bytes.size());
        if(j.at("version").get<uint32_t>()!=1)return {};
        DistanceFieldSourceDescription source;source.identity=j.at("identity").get<std::string>();j.erase("identity");
        if(source.identity!=Digest(j.dump()) || j.at("meshes").size()>1000000 || j.at("groups").size()>1000000)return {};
        std::unordered_map<std::string,bool> keys;
        for(const auto& m:j.at("meshes"))
        {
            DistanceFieldSourceMesh mesh{m.at("key").get<std::string>(),m.at("logical").get<std::string>(),m.at("geometry").get<std::string>(),m.at("participates").get<bool>()};
            mesh.sections = m.value("sections", std::vector<uint32_t>{});
            if (!std::is_sorted(mesh.sections.begin(), mesh.sections.end()) || std::adjacent_find(mesh.sections.begin(), mesh.sections.end()) != mesh.sections.end())
                return {};
            if(mesh.key.empty() || !keys.emplace(mesh.key,mesh.participates).second)return {};
            source.meshes.push_back(std::move(mesh));
        }
        for(const auto& g:j.at("groups"))
        {
            DistanceFieldSourceGroup group{g.at("key").get<std::string>(),g.at("geometry").get<std::string>(),g.at("members").get<std::vector<std::string>>()};
            if(group.key.empty() || group.members.empty())return {};
            for(const auto& member:group.members)if(!keys.contains(member) || !keys[member])return {};
            source.groups.push_back(std::move(group));
        }
        return source;
    }
    catch(const Json::exception&){return {};}
}
std::optional<DistanceFieldSourceDescription> DeserializeDistanceFieldSource(const std::span<const uint8_t> bytes)
{
    const auto view=ReadSerializedFileView(bytes,ArtifactType::MeshDistanceFieldSource,1,NLS::Core::SerializedFilePayloadValidation::VerifyHash);if(!view)return {};
    return DeserializeDistanceFieldSourcePayload({view->payloadData,view->payloadSize});
}
ArtifactPayload DistanceFieldSourcePayload(const DistanceFieldSourceDescription& source)
{
    return {DistanceFieldSourceKey,ArtifactType::MeshDistanceFieldSource,"mesh-distance-field-source","Distance Field Build Input",
        std::filesystem::path("distancefields")/(source.identity+"-source.ndfi"),SerializeDistanceFieldSourcePayload(source)};
}
std::string DistanceFieldSourceManifestIdentity(const ArtifactManifest& manifest)
{
    std::map<std::string,std::string> entries;
    for(const auto& a:manifest.subAssets)
        if(a.artifactType==ArtifactType::Mesh || a.artifactType==ArtifactType::MeshDistanceFieldSource ||
            a.artifactType==ArtifactType::Skin || a.artifactType==ArtifactType::MorphTarget || a.artifactType==ArtifactType::SkeletalMesh)
            entries[a.subAssetKey]=a.contentHash;
    std::string value=manifest.sourceAssetId.ToString()+"/"+manifest.targetPlatform;
    for(const auto& [key,hash]:entries)value+="\n"+key+"="+hash;
    return Digest(value);
}

DistanceFieldModelBuildResult DistanceFieldBuildService::Build(const DistanceFieldSourceDescription& source,
    const DistanceFieldBuildSettings& settings,const DistanceFieldModelBuildOptions& options,
    const std::atomic_bool* cancellation,const IArtifactWriteCancellation* importCancellation)
{
    DistanceFieldModelBuildResult result;
    const auto cancelled=[&]{return (cancellation && cancellation->load(std::memory_order_relaxed)) || (importCancellation && importCancellation->IsCancellationRequested());};
    if(!settings.Enabled()){result.success=true;return result;}
    if(!options.loadMesh){result.diagnostics.push_back("Distance field mesh provider is missing");return result;}
    std::unordered_map<std::string, const std::vector<uint32_t>*> selections;
    for (const auto& mesh : source.meshes)
        if (!mesh.sections.empty())
            selections.emplace(mesh.key, &mesh.sections);
    std::vector<Task> tasks;
    std::unordered_map<std::string,bool> grouped;
    for(const auto& group:source.groups)
    {
        Task task;task.keys={group.key};task.members=group.members;task.geometry=group.geometryIdentity;
        if(group.members.size()==1){task.keys.push_back(group.members.front());grouped[group.members.front()]=true;}
        tasks.push_back(std::move(task));
    }
    for(const auto& mesh:source.meshes)if(mesh.participates && !grouped.contains(mesh.key))
    {
        const bool isFallback=std::any_of(source.groups.begin(),source.groups.end(),[&](const auto& g){return g.key==mesh.logicalKey;});
        if(!isFallback || options.includeFallbacks)tasks.push_back({{mesh.key},{mesh.key},mesh.geometryIdentity,{},isFallback,0});
    }
    // Geometry may be shared by different logical meshes as well as instances.
    // Even a forced build computes each unique triangle stream once.
    std::unordered_map<std::string,size_t> geometryTasks;
    std::vector<Task> unique;
    for(auto& task:tasks)
    {
        const auto [it,inserted]=geometryTasks.emplace(task.geometry,unique.size());
        if(inserted)unique.push_back(std::move(task));
        else
        {
            auto& shared=unique[it->second];
            shared.keys.insert(shared.keys.end(),task.keys.begin(),task.keys.end());
            if(shared.fallback && !task.fallback){shared.members=std::move(task.members);shared.fallback=false;}
        }
    }
    tasks=std::move(unique);
    std::stable_sort(tasks.begin(),tasks.end(),[](const Task& a,const Task& b){return a.fallback<b.fallback;});
    for(auto& task:tasks)
    {
        task.identity=ComputeDistanceFieldBuildIdentity(task.geometry,settings,options.kernel.backend);
        if(options.kernel.forceRebuild || !options.previousManifest || !options.readArtifact)continue;
        uint32_t available=7;
        for(const auto& key:task.keys)
        {
            const auto* entry=options.previousManifest->FindSubAsset(DistanceFieldSubAssetKey(key));
            const auto existing=entry?DeserializeDistanceFieldArtifact(options.readArtifact(*entry)):std::nullopt;
            if(!existing || existing->buildIdentity!=task.identity){available=0;break;}
            task.seed=CoarseOnly(*existing);
            for(uint32_t mip=0;mip<2;++mip)
            {
                const auto* detail=options.previousManifest->FindSubAsset(DistanceFieldSubAssetKey(key,mip));
                if(!detail || (options.artifactExists && !options.artifactExists(*detail)))available&=~(1u<<mip);
            }
        }
        task.available=available;
    }
    const uint32_t mipMask=options.kernel.mipMask|4u;
    result.stats.backend=DistanceFieldQueryBackendName(options.kernel.backend);
    uint32_t completed=0,total=0;for(uint32_t mip=0;mip<3;++mip)if(mipMask&(1u<<mip))total+=static_cast<uint32_t>(tasks.size());
    std::map<std::string,ArtifactPayload> latest;
    std::vector<std::pair<size_t,uint32_t>> schedule;
    for(size_t i=0;i<tasks.size();++i)if(!tasks[i].fallback)schedule.emplace_back(i,2);
    // Keep a mesh's detail work adjacent. A level-wide traversal of every
    // fallback evicted useful BVHs before the next mip could reuse them.
    for(size_t i=0;i<tasks.size();++i)if(!tasks[i].fallback)
        for(uint32_t level:{1u,0u})if(mipMask&(1u<<level))schedule.emplace_back(i,level);
    for(size_t i=0;i<tasks.size();++i)if(tasks[i].fallback)
        for(uint32_t level:{2u,1u,0u})if(mipMask&(1u<<level))schedule.emplace_back(i,level);
    for(const auto& [taskIndex,level]:schedule)
    {
            auto& task=tasks[taskIndex];
            if(cancelled()){result.diagnostics.push_back("Distance field build cancelled");return result;}
            DistanceFieldModelBuildProgress progress{task.keys.front(),"Building mesh distance fields",level,completed,total,result.stats};
            if(task.available&(1u<<level))
            {++result.skippedMips;++completed;progress.completed=completed;progress.stage="Distance field already current";if(options.progress)options.progress(progress);continue;}
            if(options.progress)options.progress(progress);
            auto asset=Cached(task.identity,options.kernel,level);
            if(asset)++result.stats.cachedMips;
            else
            {
                std::vector<MeshArtifactData> meshes;meshes.reserve(task.members.size());
                for(const auto& key:task.members)
                {
                    if(cancelled()){result.diagnostics.push_back("Distance field build cancelled");return result;}
                    auto mesh=options.loadMesh(key);++result.meshLoads;
                    if(!mesh){result.diagnostics.push_back("Distance field source mesh could not be loaded: "+key);return result;}
                    const auto selection = selections.find(key);
                    if (selection != selections.end() && !SelectSections(*mesh, *selection->second))
                    {
                        result.diagnostics.push_back("Invalid distance field mesh sections for " + key);
                        return result;
                    }
                    meshes.push_back(std::move(*mesh));
                }
                if(ComputeDistanceFieldGeometryIdentity(meshes)!=task.geometry)
                {result.diagnostics.push_back("Distance field source geometry changed: "+task.keys.front());return result;}
                auto kernel=options.kernel;kernel.mipMask=1u<<level;kernel.mipReady={};kernel.seed=task.seed.get();DistanceFieldBuildStats stats;kernel.stats=&stats;
                auto built=BuildMeshDistanceField(meshes,settings,cancellation,importCancellation,&kernel);Sum(result.stats,stats);
                result.diagnostics.insert(result.diagnostics.end(),built.diagnostics.begin(),built.diagnostics.end());
                if(!built.success || !built.asset)return result;asset=std::move(built.asset);
            }
            if(cancelled()){result.diagnostics.push_back("Distance field build cancelled");return result;}
            const uint32_t available=task.available|(1u<<level)|4u;
            auto payloads=Payloads(task,*asset,available,level);
            if(std::any_of(payloads.begin(),payloads.end(),[](const auto& p){return p.payload.empty();}))
            {result.diagnostics.push_back("Distance field artifact serialization failed");return result;}
            std::vector<std::string> removed;
            if(task.available==0)for(const auto& key:task.keys)for(uint32_t mip=0;mip<2;++mip)
                if(!(available&(1u<<mip)))removed.push_back(DistanceFieldSubAssetKey(key,mip));
            progress.completed=++completed;progress.stats=result.stats;
            if(options.publish && !options.publish(payloads,removed,progress))
            {result.diagnostics.push_back("Distance field publication rejected an obsolete or cancelled job");return result;}
            if(!options.publish)for(auto& payload:payloads)latest.insert_or_assign(payload.subAssetKey,std::move(payload));
            task.available=available;task.seed=CoarseOnly(*asset);if(options.progress)options.progress(progress);
    }
    for(auto& [key,payload]:latest)result.payloads.push_back(std::move(payload));
    result.success=true;return result;
}
}
