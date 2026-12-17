#include "ScenePhysicsCollision.h"
#include "Scene.h"
#include <Physics/PhysicsCommandBuffer.h>
#include <map>
#include <mutex>
#include "Components/PhysicsJointComponent.h"
#include "Components/PhysicsJoint2DComponent.h"
#include "Components/CharacterControllerComponent.h"
#include "Components/CharacterController2DComponent.h"

namespace NLS::Engine
{
namespace
{
struct CollisionState
{
    uint64_t identity=0,revision=1,applied3D=0,applied2D=0;
    SceneCollisionSettings settings;
    std::shared_ptr<ScenePhysicsEvents> events=std::make_shared<ScenePhysicsEvents>();
    std::weak_ptr<Physics::PhysicsWorld> spatial;
    std::weak_ptr<Physics::PhysicsWorld2D> planar;
    template<class Handle> struct Ignore { Handle first,second; bool ignored; };
    std::vector<Ignore<Physics::BodyHandle>> ignore3D;
    std::vector<Ignore<Physics::BodyHandle2D>> ignore2D;
};
std::mutex registryMutex;
std::map<const Scene*,std::shared_ptr<CollisionState>> registry;
std::shared_ptr<CollisionState> State(const Scene& scene,bool create=true)
{
    std::lock_guard lock(registryMutex); auto found=registry.find(&scene);
    if(found!=registry.end() && found->second->identity==uint64_t(scene.GetInstanceID())) return found->second;
    if(!create) return {};
    auto state=std::make_shared<CollisionState>(); state->identity=uint64_t(scene.GetInstanceID()); registry[&scene]=state; return state;
}
template<class Component>
bool OwnerAlive(const Scene& scene,uint64_t id)
{
    if(!id) return true;
    const auto* object=dynamic_cast<Component*>(NLS::Object::IDToPointerNoThreadCheck(static_cast<NLS::InstanceID>(id)));
    return object && object->gameobject() && object->gameobject()->GetScene()==&scene && object->IsActiveAndEnabled();
}
}
std::shared_ptr<ScenePhysicsEvents> GetPhysicsEvents(Scene& scene) { return State(scene)->events; }
SceneCollisionSettings GetSceneCollisionSettings(const Scene& scene)
{ const auto state=State(scene,false); return state?state->settings:SceneCollisionSettings{}; }
bool SetSceneCollisionSettings(Scene& scene,const SceneCollisionSettings& settings,std::string& error)
{
    if(!settings.IsValid()) { error="Scene collision matrices must be symmetric 32-layer masks."; return false; }
    auto state=State(scene); if(settings!=state->settings) { state->settings=settings; ++state->revision; scene.NotifyPhysicsChanged(); }
    error.clear(); return true;
}
bool IgnoreSceneCollision(Scene& scene,Physics::BodyHandle first,Physics::BodyHandle second,bool ignored)
{
    const auto world=scene.PeekPhysicsWorld();
    if(!world || !first.IsValid() || !second.IsValid() || first==second || first.world!=world->GetIdentity() || second.world!=world->GetIdentity()) return false;
    State(scene)->ignore3D.push_back({first,second,ignored}); return true;
}
bool IgnoreSceneCollision(Scene& scene,Physics::BodyHandle2D first,Physics::BodyHandle2D second,bool ignored)
{
    const auto world=scene.PeekPhysicsWorld2D();
    if(!world || !first.IsValid() || !second.IsValid() || first==second || first.world!=world->GetIdentity() || second.world!=world->GetIdentity()) return false;
    State(scene)->ignore2D.push_back({first,second,ignored}); return true;
}
namespace PhysicsDetail
{
void CommitCollisionSettings(Scene& scene)
{
    auto state=State(scene,false); if(!state) return;
    if(const auto world=scene.PeekPhysicsWorld())
    {
        Physics::PhysicsCommandBuffer commands(world);
        if(state->spatial.lock()!=world || state->applied3D!=state->revision)
        { commands.SetCollisionLayers(state->settings.layers3D); state->spatial=world; state->applied3D=state->revision; }
        for(const auto& pair:state->ignore3D) if(world->IsValid(pair.first) && world->IsValid(pair.second)) commands.SetCollisionIgnored(pair.first,pair.second,pair.ignored);
        commands.Commit();
        state->ignore3D.clear();
    }
    if(const auto world=scene.PeekPhysicsWorld2D())
    {
        Physics::PhysicsCommandBuffer commands(world);
        if(state->planar.lock()!=world || state->applied2D!=state->revision)
        { commands.SetCollisionLayers(state->settings.layers2D); state->planar=world; state->applied2D=state->revision; }
        for(const auto& pair:state->ignore2D) if(world->IsValid(pair.first) && world->IsValid(pair.second)) commands.SetCollisionIgnored(pair.first,pair.second,pair.ignored);
        commands.Commit();
        state->ignore2D.clear();
    }
}
void ResetCollisionRuntime(Scene& scene)
{
    if(auto state=State(scene,false)) { state->spatial.reset(); state->planar.reset(); state->applied3D=0; state->applied2D=0; state->ignore3D.clear(); state->ignore2D.clear(); }
}
void ReleaseCollisionState(Scene& scene)
{
    std::shared_ptr<CollisionState> state;
    { std::lock_guard lock(registryMutex); const auto found=registry.find(&scene); if(found!=registry.end()) { state=found->second; registry.erase(found); } }
    if(state) { state->events->closed=true; state->events->contacts2D.RemoveAllListeners(); state->events->activation3D.RemoveAllListeners(); state->events->activation2D.RemoveAllListeners(); state->events->jointBreaks3D.RemoveAllListeners(); state->events->jointBreaks2D.RemoveAllListeners(); }
    if(state) { state->events->characterHits3D.RemoveAllListeners(); state->events->characterHits2D.RemoveAllListeners(); }
}
bool ContactOwnerAlive(const Scene& scene,uint64_t owner,bool twoDimensional)
{
    return twoDimensional?
        (OwnerAlive<PhysicsCollider2DComponent>(scene,owner) || OwnerAlive<CharacterController2DComponent>(scene,owner)):
        (OwnerAlive<PhysicsColliderComponent>(scene,owner) || OwnerAlive<CharacterControllerComponent>(scene,owner));
}
void DispatchCharacterEvents(Scene& scene,const std::vector<Physics::CharacterHit3D>& spatial,const std::vector<Physics::CharacterHit2D>& planar)
{
    const auto state=State(scene,false); if(!state) return; const auto hub=state->events;
    for(const auto& event:spatial)
        hub->characterHits3D.InvokeGuarded([&]{return !hub->closed && !scene.IsPhysicsStopPending() && OwnerAlive<CharacterControllerComponent>(scene,event.owner) && ContactOwnerAlive(scene,event.otherOwner,false);},event);
    for(const auto& event:planar)
        hub->characterHits2D.InvokeGuarded([&]{return !hub->closed && !scene.IsPhysicsStopPending() && OwnerAlive<CharacterController2DComponent>(scene,event.owner) && ContactOwnerAlive(scene,event.otherOwner,true);},event);
}
void DispatchJointEvents(Scene& scene,const std::vector<Physics::JointState3D>& spatial,const std::vector<Physics::JointState2D>& planar)
{
    const auto state=State(scene,false); if(!state) return; const auto hub=state->events;
    for(const auto& event:spatial)
        hub->jointBreaks3D.InvokeGuarded([&]{return !hub->closed && !scene.IsPhysicsStopPending() && OwnerAlive<PhysicsJointComponent>(scene,event.owner);},event);
    for(const auto& event:planar)
        hub->jointBreaks2D.InvokeGuarded([&]{return !hub->closed && !scene.IsPhysicsStopPending() && OwnerAlive<PhysicsJoint2DComponent>(scene,event.owner);},event);
}
void DispatchPhysicsEvents(Scene& scene,const std::vector<Physics::ContactEvent2D>& contacts,
    const std::vector<Physics::ActivationEvent<Physics::BodyHandle>>& spatial,
    const std::vector<Physics::ActivationEvent<Physics::BodyHandle2D>>& planar)
{
    const auto state=State(scene,false); if(!state) return; const auto hub=state->events;
    for(const auto& event:contacts)
        hub->contacts2D.InvokeGuarded([&]{return !hub->closed && !scene.IsPhysicsStopPending() && ContactOwnerAlive(scene,event.firstOwner,true) && ContactOwnerAlive(scene,event.secondOwner,true);},event);
    for(const auto& event:spatial)
    {
        uint64_t owner=0; for(const auto* body:scene.GetFastAccessComponents().rigidbodies) if(body && body->GetBodyHandle()==event.body) { owner=uint64_t(body->GetInstanceID()); break; }
        if(!owner) continue; const SceneActivationEvent<Physics::BodyHandle> value{event.body,owner,event.stepIndex,event.awake};
        hub->activation3D.InvokeGuarded([&]{return !hub->closed && !scene.IsPhysicsStopPending() && OwnerAlive<RigidbodyComponent>(scene,owner);},value);
    }
    for(const auto& event:planar)
    {
        uint64_t owner=0; for(const auto* body:scene.GetFastAccessComponents().rigidbodies2D) if(body && body->GetBodyHandle()==event.body) { owner=uint64_t(body->GetInstanceID()); break; }
        if(!owner) continue; const SceneActivationEvent<Physics::BodyHandle2D> value{event.body,owner,event.stepIndex,event.awake};
        hub->activation2D.InvokeGuarded([&]{return !hub->closed && !scene.IsPhysicsStopPending() && OwnerAlive<Rigidbody2DComponent>(scene,owner);},value);
    }
}
}
}
