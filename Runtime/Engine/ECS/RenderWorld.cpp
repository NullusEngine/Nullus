#include "RenderWorld.h"
#include <Engine/Assets/AssetLoadService.h>
#include <Engine/Serialize/PathNamePersistentManager.h>
#include <Engine/Assets/SpriteAsset.h>
#include <Engine/Assets/SpriteProjectSettings.h>
#include <Engine/SceneSystem/Scene.h>
#include <Core/ServiceLocator.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <unordered_set>

namespace NLS::Engine
{
namespace
{
using namespace Core;
std::mutex framesMutex;
std::map<uint64_t, std::map<uint64_t, std::shared_ptr<const RenderSnapshot>>> sceneFrames;

template<class T, class Owner> std::shared_ptr<T> Retain(std::shared_ptr<T> value, std::shared_ptr<Owner> owner)
{
    if (!value) return {};
    struct Owners { std::shared_ptr<T> value; std::shared_ptr<Owner> owner; };
    auto lifetime = std::make_shared<Owners>(Owners{std::move(value), std::move(owner)});
    return std::shared_ptr<T>(lifetime, lifetime->value.get());
}
struct OwnerIdentity
{
    const InstanceID id = Object::ReserveInstanceID();
    ~OwnerIdentity() { Object::ReleaseReservedInstanceID(id); }
};
Scene* ResolveScene(InstanceID id)
{ return dynamic_cast<Scene*>(Object::IDToPointerNoThreadCheck(id)); }
void Publish(InstanceID sceneId, uint64_t world, std::shared_ptr<const RenderSnapshot> frame)
{
    auto* scene = ResolveScene(sceneId); if (!scene) return;
    {
        std::lock_guard lock(framesMutex);
        if (frame) sceneFrames[uint64_t(sceneId)][world] = std::move(frame);
        else if (auto found = sceneFrames.find(uint64_t(sceneId)); found != sceneFrames.end())
        {
            found->second.erase(world);
            if (found->second.empty()) sceneFrames.erase(found);
        }
    }
    scene->MarkRenderContentChanged();
}
RuntimeAssetRef Asset(const RenderAssetReference& reference)
{
    if (const auto* player = PathNamePersistentManager::Active())
    {
        const auto* entry = player->ResolvePrimary({{}, FileType::SerializedAssetType, reference.guid});
        if (!entry || (!reference.subAssetKey.empty() && reference.subAssetKey != entry->subAssetKey))
            throw std::invalid_argument("Invalid packaged ECS resource " + reference.guid);
        return entry->Reference();
    }
    const auto guid = Guid::TryParse(reference.guid);
    if (!guid || !guid->IsValid()) throw std::invalid_argument("Invalid native ECS render GUID");
    return {Core::AssetId(*guid), reference.subAssetKey};
}
class ResourceResolver final : public IRenderResourceResolver
{
public:
    explicit ResourceResolver(AssetLoadService* service) : m_service(service) {}

    SceneProxyResourceBinding ResolveMesh(const RenderAssetReference& mesh, const RenderAssetReference& material, std::string& error) override
    {
        SceneProxyResourceBinding result;
        try
        {
            result.meshHandle = Load<Render::Mesh>(mesh);
            result.mesh = result.meshHandle->Get();
            result.meshPath = result.meshHandle->Id().normalizedPath;
            result.meshContentRevision = result.mesh->GetContentRevision();
            if (!material.IsNull())
            {
                result.materialHandle = Load<Render::Material>(material);
                result.material = result.materialHandle->Get();
                result.materialPath = result.materialHandle->Id().normalizedPath;
                if (!result.material->IsValid())
                    throw std::runtime_error("Native ECS material could not be initialized: " + result.materialPath);
                result.materialInstanceId = result.material->GetInstanceId();
                result.materialParameterRevision = result.material->GetParameterRevision();
                result.materialRenderStateRevision = result.material->GetRenderStateRevision();
            }
            result.hasExplicitMaterialPath = !material.IsNull(); result.requestedMaterialPath = result.materialPath;
            result.materialResolved = result.material && result.material->IsValid();
            result.requestedMaterialInstanceId = result.materialInstanceId;
            result.valid = result.mesh && result.materialResolved; error.clear();
        }
        catch (const std::exception& exception) { error = exception.what(); return {}; }
        return result;
    }
    std::shared_ptr<const SpriteRenderProxy> ResolveSprite(const RenderAssetReference& sprite,
        const RenderAssetReference& material, std::string& error) override
    {
        try
        {
            auto asset = Load<SpriteAsset>(sprite);
            SpriteRenderInput input;
            input.sprite = asset->Get()->Capture();
            std::shared_ptr<SceneProxyResourceBinding::MaterialHandle> materialOwner;
            if (!material.IsNull())
            {
                materialOwner = Load<Render::Material>(material);
                input.material = materialOwner->Get();
            }
            auto captured = CaptureSpriteRenderProxy(input, error);
            if (!captured) return {};
            auto owned = std::make_shared<SpriteRenderProxy>(*captured);
            if (materialOwner)
                owned->materialOwner = std::move(materialOwner);
            owned->program = Retain(owned->program, std::move(asset));
            return owned;
        }
        catch (const std::exception& exception) { error = exception.what(); return {}; }
    }
private:
    template<class T>
    std::shared_ptr<Core::ResourceHandle<T>> Load(const RenderAssetReference& reference) const
    {
        auto* service = m_service;
        if (!service && Core::ServiceLocator::Contains<AssetLoadService>())
            service = &Core::ServiceLocator::Get<AssetLoadService>();
        const auto* player = PathNamePersistentManager::Active();
        if (!service && !player)
            throw std::runtime_error("Native ECS rendering requires an active asset loading session");
        AssetLoadError error;
        auto handle = player ? player->Load<T>(Asset(reference), {}, error, ResourceLifetimeOwnerKind::RenderSnapshot) :
                               service->Load<T>(Asset(reference), {}, error, ResourceLifetimeOwnerKind::RenderSnapshot);
        if (!handle)
            throw std::runtime_error(error.message);
        return std::make_shared<Core::ResourceHandle<T>>(std::move(handle));
    }

    AssetLoadService* m_service;
};
SceneProxyTransformState Transform(const WorldTransform& value)
{
    SceneProxyTransformState result;
    std::copy(value.matrix.begin(), value.matrix.end(), std::begin(result.worldMatrix.data));
    result.worldPosition = {value.matrix[3], value.matrix[7], value.matrix[11]};
    auto rotation = Maths::Matrix4::Identity;
    float scale[3]{};
    for (size_t column = 0; column < 3; ++column)
    {
        for (size_t row = 0; row < 3; ++row) scale[column] += value.matrix[row*4+column]*value.matrix[row*4+column];
        scale[column] = std::sqrt(scale[column]);
        if (scale[column] > 1e-8f) for (size_t row = 0; row < 3; ++row) rotation.data[row*4+column] = value.matrix[row*4+column]/scale[column];
    }
    result.worldScale = {scale[0],scale[1],scale[2]}; result.worldRotation = Maths::Quaternion(rotation);
    result.transformRevision = value.revision; return result;
}
bool Same(const RenderSnapshot& a, const RenderSnapshot& b)
{
    if (a.meshes.size() != b.meshes.size() || a.sprites.size() != b.sprites.size()) return false;
    for (size_t i=0; i<a.meshes.size(); ++i)
    {
        const auto& x=a.meshes[i]; const auto& y=b.meshes[i];
        if (x.entity!=y.entity || !(x.payload.resources==y.payload.resources) ||
            !Maths::Matrix4::AreEquals(x.transform.worldMatrix,y.transform.worldMatrix) ||
            !Maths::Matrix4::AreEquals(x.payload.userMatrix,y.payload.userMatrix) ||
            x.payload.layer!=y.payload.layer || x.payload.frustumBehaviour!=y.payload.frustumBehaviour ||
            x.payload.customBoundingSphere.position!=y.payload.customBoundingSphere.position ||
            x.payload.customBoundingSphere.radius!=y.payload.customBoundingSphere.radius ||
            x.payload.affectDistanceField!=y.payload.affectDistanceField || x.payload.distanceFieldMostlyStatic!=y.payload.distanceFieldMostlyStatic ||
            x.payload.sourceObjectKey!=y.payload.sourceObjectKey ||
            x.payload.hlodScopeRootInstanceId!=y.payload.hlodScopeRootInstanceId ||
            x.payload.hlodScopeMetadata!=y.payload.hlodScopeMetadata) return false;
    }
    for (size_t i=0; i<a.sprites.size(); ++i)
    {
        const auto& x=*a.sprites[i]; const auto& y=*b.sprites[i];
        if (x.ownerId!=y.ownerId || x.sprite!=y.sprite || x.program.get()!=y.program.get() || x.texture!=y.texture ||
            !Maths::Matrix4::AreEquals(x.world,y.world) || x.color!=y.color || x.size!=y.size || x.sortingLayer!=y.sortingLayer ||
            x.layerOrder!=y.layerOrder || x.orderInLayer!=y.orderInLayer || x.visibilityLayer!=y.visibilityLayer ||
            x.flipX!=y.flipX || x.flipY!=y.flipY || x.sliced!=y.sliced || x.tiled!=y.tiled) return false;
    }
    return true;
}
}
struct RenderWorld::Impl
{
    ECS::World& world;
    std::shared_ptr<IRenderResourceResolver> resources;
    std::thread::id owner = std::this_thread::get_id();
    InstanceID scene = InstanceID_None;
    std::unordered_map<ECS::Entity, std::shared_ptr<OwnerIdentity>, ECS::EntityHash> identities;
    std::shared_ptr<const RenderSnapshot> last;
    std::vector<std::string> diagnostics;
    void Check() const { if (owner != std::this_thread::get_id()) throw std::logic_error("ECS render extraction requires its owning thread"); }
};
std::shared_ptr<IRenderResourceResolver> CreateRenderResourceResolver(AssetLoadService* service)
{
    return std::make_shared<ResourceResolver>(service);
}
RenderWorld::RenderWorld(ECS::World& world, std::shared_ptr<IRenderResourceResolver> resources)
    : m_impl(std::make_unique<Impl>(Impl{world,std::move(resources)}))
{
    if (!m_impl->resources) throw std::invalid_argument("ECS rendering needs a resource resolver");
    RegisterTransformComponents(world);
    RegisterRenderComponents(world);
}
RenderWorld::~RenderWorld() { Stop(); }
void RenderWorld::AttachScene(Scene& scene)
{
    auto& state=*m_impl; state.Check();
    if (state.scene==scene.GetInstanceID()) return;
    if (state.scene) Publish(state.scene,state.world.GetId(),{});
    state.scene=scene.GetInstanceID(); state.last.reset();
}
void RenderWorld::Stop()
{
    auto& state=*m_impl; state.Check();
    if (state.scene) Publish(state.scene,state.world.GetId(),{});
    state.scene=InstanceID_None; state.last.reset(); state.identities.clear();
}
const std::vector<std::string>& RenderWorld::Diagnostics() const { return m_impl->diagnostics; }
std::shared_ptr<const RenderSnapshot> RenderWorld::Capture()
{
    auto& state=*m_impl; state.Check(); (void)state.world.GetChangeToken(); state.diagnostics.clear();
    auto frame=std::make_shared<RenderSnapshot>(); frame->world=state.world.GetId();
    std::unordered_set<ECS::Entity,ECS::EntityHash> live;
    const auto identity=[&](ECS::Entity entity)
    {
        live.insert(entity); auto& value=state.identities[entity];
        if (!value) value=std::make_shared<OwnerIdentity>(); return value;
    };
    std::map<std::pair<std::string,std::string>,SceneProxyResourceBinding> meshCache;
    std::map<std::pair<std::string,std::string>,std::shared_ptr<const SpriteRenderProxy>> spriteCache;
    const auto key=[](const RenderAssetReference& value) { return value.guid+"/"+value.subAssetKey; };
    const auto finite=[](const auto& values) { return std::all_of(values.begin(),values.end(),[](float x) { return std::isfinite(x); }); };

    // HLOD scope and transform-parent lookups are collected in the SAME declared
    // query as the primitives. Building extra ad-hoc queries here would exceed the
    // enclosing access lease, so every component this pass reads is declared up
    // front and optional.
    std::unordered_map<ECS::Entity, std::string, ECS::EntityHash> hlodScopeMetadataByEntity;
    std::unordered_map<ECS::Entity, ECS::Entity, ECS::EntityHash> parentByEntity;
    state.world.Query<ECS::Read<WorldTransform>, ECS::OptionalRead<Parent>, ECS::OptionalRead<HlodScope>>()
        .Each([&](ECS::Entity entity, const WorldTransform&, const Parent* parent, const HlodScope* scope)
        {
            if (parent != nullptr) parentByEntity[entity] = parent->entity;
            if (scope != nullptr && !scope->metadata.empty()) hlodScopeMetadataByEntity[entity] = scope->metadata;
        });
    const auto resolveHlodScope = [&](ECS::Entity entity) -> std::optional<std::pair<ECS::Entity, std::string>>
    {
        for (ECS::Entity current = entity; current != ECS::Entity{}; )
        {
            if (const auto found = hlodScopeMetadataByEntity.find(current); found != hlodScopeMetadataByEntity.end())
                return std::make_pair(current, found->second);
            const auto parent = parentByEntity.find(current);
            if (parent == parentByEntity.end()) break;
            if (parent->second == current) break;
            current = parent->second;
        }
        return std::nullopt;
    };

    state.world.Query<ECS::Read<WorldTransform>,ECS::Read<MeshRender>>().Each([&](ECS::Entity entity,const WorldTransform& transform,const MeshRender& value)
    {
        if (!value.visible) return;
        if (value.layer>31 || value.frustumBehaviour>3 || !finite(transform.matrix) || !finite(value.userMatrix) ||
            !finite(value.customSphere) || value.customSphere[3]<0)
        { state.diagnostics.push_back("Invalid live ECS Mesh render data"); return; }
        const auto cacheKey=std::make_pair(key(value.mesh),key(value.material));
        auto found=meshCache.find(cacheKey);
        if (found==meshCache.end())
        {
            std::string error; auto binding=state.resources->ResolveMesh(value.mesh,value.material,error);
            if (!error.empty()) state.diagnostics.push_back(error);
            found=meshCache.emplace(cacheKey,std::move(binding)).first;
        }
        if (!found->second.mesh) return;
        auto owner=identity(entity);
        MeshRenderRecord record; record.entity=entity; record.transform=Transform(transform);
        auto& payload=record.payload;
        payload.kind=SceneProxyKind::Primitive; payload.ownerInstanceId=uint64_t(owner->id);
        payload.sourceObjectKey = value.sourceObjectKey.empty()
            ? "ECS:"+std::to_string(entity.world)+":"+std::to_string(entity.index)+":"+std::to_string(entity.generation)
            : value.sourceObjectKey;
        payload.ownerAlive=payload.ownerActive=true; payload.ownerRenderRevision=transform.revision;
        // Resolve the nearest HLOD scope through the transform parent chain, mirroring
        // the GameObject path so packaged ECS scenes honour the imported cluster metadata.
        if (const auto scope = resolveHlodScope(entity); scope.has_value())
        {
            const auto scopeIdentity = identity(scope->first);
            payload.hlodScopeRootInstanceId = uint64_t(scopeIdentity->id);
            payload.hlodScopeMetadata = scope->second;
        }
        payload.resources=found->second;
        payload.resources.meshHandle=Retain(payload.resources.meshHandle,owner);
        payload.resources.materialHandle=Retain(payload.resources.materialHandle,owner);
        payload.resources.transientMeshOwner=Retain(payload.resources.transientMeshOwner,owner);
        payload.modelBoundingSphere=payload.resources.mesh->GetBoundingSphere(); payload.modelBounds=payload.resources.mesh->GetBounds();
        payload.customBoundingSphere={{value.customSphere[0],value.customSphere[1],value.customSphere[2]},value.customSphere[3]};
        std::copy(value.userMatrix.begin(),value.userMatrix.end(),std::begin(payload.userMatrix.data));
        payload.layer=value.layer; payload.frustumBehaviour=value.frustumBehaviour;
        payload.affectDistanceField=value.affectDistanceField; payload.distanceFieldMostlyStatic=value.distanceFieldMostlyStatic;
        frame->meshes.push_back(std::move(record));
    });
    state.world.Query<ECS::Read<WorldTransform>,ECS::Read<SpriteRender>>().Each([&](ECS::Entity entity,const WorldTransform& transform,const SpriteRender& value)
    {
        if (!value.visible) return;
        if (value.layer>31 || value.drawMode>2 || !finite(transform.matrix) || !finite(value.color) || !finite(value.size) ||
            value.size[0]<=0 || value.size[1]<=0)
        { state.diagnostics.push_back("Invalid live ECS Sprite render data"); return; }
        const auto cacheKey=std::make_pair(key(value.sprite),key(value.material));
        auto found=spriteCache.find(cacheKey);
        if (found==spriteCache.end())
        {
            std::string error; auto sprite=state.resources->ResolveSprite(value.sprite,value.material,error);
            if (!error.empty()) state.diagnostics.push_back(error);
            found=spriteCache.emplace(cacheKey,std::move(sprite)).first;
        }
        if (!found->second) return;
        auto owner=identity(entity); auto proxy=std::make_shared<SpriteRenderProxy>(*found->second);
        proxy->ownerId=uint64_t(owner->id); std::copy(transform.matrix.begin(),transform.matrix.end(),std::begin(proxy->world.data));
        proxy->color={value.color[0],value.color[1],value.color[2],value.color[3]}; proxy->size={value.size[0],value.size[1]};
        proxy->sortingLayer=value.sortingLayer; proxy->layerOrder=CaptureSpriteSortingLayers()->ResolveRank(value.sortingLayer);
        proxy->orderInLayer=value.orderInLayer; proxy->visibilityLayer=value.layer;
        proxy->flipX=value.flipX; proxy->flipY=value.flipY; proxy->sliced=value.drawMode==1; proxy->tiled=value.drawMode==2;
        proxy->textureOwner=Retain(proxy->textureOwner,owner); proxy->materialOwner=Retain(proxy->materialOwner,owner);
        proxy->program=Retain(proxy->program,owner); frame->sprites.push_back(std::move(proxy));
    });
    std::erase_if(state.identities,[&](const auto& value) { return !live.contains(value.first); });
    std::sort(frame->meshes.begin(),frame->meshes.end(),[](const auto& a,const auto& b)
        { return std::tie(a.entity.world,a.entity.index,a.entity.generation)<std::tie(b.entity.world,b.entity.index,b.entity.generation); });
    std::sort(frame->sprites.begin(),frame->sprites.end(),[](const auto& a,const auto& b) { return a->ownerId<b->ownerId; });
    if (state.last && Same(*state.last,*frame)) return state.last;
    frame->revision=state.last ? state.last->revision+1 : 1;
    state.last=frame; if (state.scene) Publish(state.scene,frame->world,frame);
    return frame;
}
std::vector<std::shared_ptr<const RenderSnapshot>> CaptureSceneRenderSnapshots(const Scene& scene)
{
    std::lock_guard lock(framesMutex); std::vector<std::shared_ptr<const RenderSnapshot>> result;
    if (const auto found=sceneFrames.find(uint64_t(scene.GetInstanceID()));found!=sceneFrames.end())
        for (const auto& [world,frame]:found->second) result.push_back(frame);
    return result;
}
void ForgetSceneRenderSnapshots(uint64_t sceneId)
{ std::lock_guard lock(framesMutex); sceneFrames.erase(sceneId); }
}
