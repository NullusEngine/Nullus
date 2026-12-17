#include "CharacterControllerComponent.h"
#include "CharacterController2DComponent.h"
#include "RigidbodyComponent.h"
#include "Rigidbody2DComponent.h"
#include "Physics3DTransform.h"
#include "Physics2DTransform.h"
#include "GameObject.h"
#include "SceneSystem/Scene.h"
#include <cmath>
#include <type_traits>

namespace NLS::Engine
{
namespace
{
enum class CharacterCommandKind { Move, Jump, Teleport, Drop };
template<class Vector> struct CharacterCommand
{
    CharacterCommandKind kind;
    Vector value{};
    float scalar=-1;
    bool keepVelocity=false;
};
template<class WorldType,class HandleType,class SnapshotType,class VectorType>
struct CharacterRuntime
{
    using World=WorldType;
    using Handle=HandleType;
    using Snapshot=SnapshotType;
    using Vector=VectorType;
    std::weak_ptr<World> world;
    Handle handle;
    decltype(Snapshot{}.body) body;
    decltype(Snapshot{}.shape) shape;
    std::vector<CharacterCommand<Vector>> commands;
    Physics::PhysicsPoseHistory history;
    Maths::Vector3 lastLocalPosition;
    Maths::Quaternion lastLocalRotation,rotation;
    bool hasPose=false,simulated=false;
};
template<class Runtime> typename Runtime::Vector Foot(Maths::Vector3 position)
{
    if constexpr(std::is_same_v<typename Runtime::Vector,Maths::Vector2>) return {position.x,position.y};
    else return position;
}
Maths::Vector3 Position(Maths::Vector3 p,const TransformComponent&) { return p; }
Maths::Vector3 Position(Maths::Vector2 p,const TransformComponent& transform)
{ return {p.x,p.y,transform.GetWorldPosition().z}; }
template<class Runtime> auto WorldFor(Scene& scene)
{
    if constexpr(std::is_same_v<typename Runtime::World,Physics::PhysicsWorld>) return scene.GetPhysicsWorld();
    else return scene.GetPhysicsWorld2D();
}
template<class ComponentType,class Runtime> void CachePose(ComponentType& component,Runtime& runtime)
{
    const auto* transform=component.gameobject()->GetTransform();
    runtime.lastLocalPosition=transform->GetLocalPosition(); runtime.lastLocalRotation=transform->GetLocalRotation(); runtime.hasPose=true;
}
template<class ComponentType,class Runtime> bool Authored(const ComponentType& component,const Runtime& runtime)
{
    const auto* transform=component.gameobject()->GetTransform();
    return runtime.hasPose && (!PhysicsSame3D(transform->GetLocalPosition(),runtime.lastLocalPosition) ||
        !PhysicsSame3D(transform->GetLocalRotation(),runtime.lastLocalRotation));
}
template<class ComponentType,class Runtime> bool Snapshot(const ComponentType&,const Runtime& runtime,typename Runtime::Snapshot& state)
{ const auto world=runtime.world.lock(); return world && world->GetCharacterState(runtime.handle,state); }
template<class ComponentType,class Runtime> void ResetHistory(const ComponentType& component,Runtime& runtime)
{
    typename Runtime::Snapshot state;
    if(!runtime.simulated || !component.gameobject() || !Snapshot(component,runtime,state)) { runtime.history.Clear(); return; }
    runtime.history.Reset({Position(state.position,*component.gameobject()->GetTransform()),runtime.rotation},state.stepIndex,state.poseRevision);
}
template<class ComponentType,class Runtime> void ReleaseRuntime(ComponentType& component,Runtime& runtime,Scene* context)
{
    if(auto world=runtime.world.lock(); world && runtime.body.IsValid())
    {
        auto* scene=context?context:(component.gameobject()?component.gameobject()->GetScene():nullptr);
        // Body removal also owns native controller teardown, including deferred
        // removal from a callback and final cleanup after owner detachment.
        if(scene) scene->QueuePhysicsRemoval(world,runtime.body); else world->Remove(runtime.body);
    }
    runtime.handle={}; runtime.body={}; runtime.shape={}; runtime.world.reset(); runtime.history.Clear(); runtime.hasPose=false; runtime.simulated=false;
}
template<class ComponentType,class Runtime> bool CaptureFrame(const ComponentType& component,const Runtime&,
    Physics::PhysicsPose& pose,Maths::Vector3& scale,std::string& error)
{
    const auto* owner=component.gameobject();
    if constexpr(std::is_same_v<typename Runtime::Vector,Maths::Vector2>)
    {
        PhysicsFrame2D frame;
        if(!PhysicsCapture2D(*owner->GetTransform(),frame,error)) return false;
        pose={owner->GetTransform()->GetWorldPosition(),owner->GetTransform()->GetWorldRotation()};
        scale={std::hypot(frame.xAxis.x,frame.xAxis.y),std::hypot(frame.yAxis.x,frame.yAxis.y),1};
    }
    else
    {
        PhysicsFrame3D frame;
        if(!PhysicsCapture3D(*owner->GetTransform(),frame,error)) return false;
        if(frame.reflected || std::abs(frame.scale.x-frame.scale.z)>1e-5f*(1+frame.scale.x))
        { error="A 3D character capsule requires positive scale and equal X/Z radial scale."; return false; }
        pose={frame.position,frame.rotation}; scale=frame.scale;
    }
    for(auto* object=owner;object;object=object->GetParent())
    {
        const auto local=object->GetTransform()->GetLocalScale();
        if(local.x<=0 || local.y<=0 || local.z<=0 || (object!=owner &&
            (std::abs(local.x-local.y)>1e-5f || (std::is_same_v<typename Runtime::Vector,Maths::Vector3> && std::abs(local.x-local.z)>1e-5f))))
        { error="Characters require positive scale and uniformly scaled ancestors for world-pose writeback."; return false; }
    }
    return true;
}
template<class ComponentType> bool ExclusiveMotion(const ComponentType& component)
{
    for(const auto& other:component.gameobject()->GetComponents())
    {
        if(!other || other.get()==&component || !other->IsActiveAndEnabled()) continue;
        if(dynamic_cast<RigidbodyComponent*>(other.get()) || dynamic_cast<Rigidbody2DComponent*>(other.get()) ||
            dynamic_cast<CharacterControllerComponent*>(other.get()) || dynamic_cast<CharacterController2DComponent*>(other.get())) return false;
    }
    return true;
}
template<class ComponentType,class Runtime> void WritePose(ComponentType& component,Runtime& runtime,bool publish)
{
    typename Runtime::Snapshot state;
    if(!runtime.simulated || !component.gameobject() || !Snapshot(component,runtime,state)) return;
    auto* transform=component.gameobject()->GetTransform(); const auto position=Position(state.position,*transform);
    if(publish) runtime.history.Publish({position,runtime.rotation},state.stepIndex,state.poseRevision);
    transform->SetWorldPosition(position); transform->SetWorldRotation(runtime.rotation); CachePose(component,runtime);
}
template<class ComponentType,class Runtime> void SynchronizeCharacter(ComponentType& component,Runtime& runtime,std::string& error)
{
    auto* owner=component.gameobject(); auto* scene=owner?owner->GetScene():nullptr;
    if(!scene || !component.IsActiveAndEnabled()) { component.Release(); return; }
    if(scene->IsPhysicsMutationDeferred() || (scene->IsPlaying() && !scene->IsPhysicsSynchronizing())) return;
    if(!ExclusiveMotion(component)) { component.Release(); error="Only one enabled Rigidbody or Character Controller may control an object's Transform across both dimensions."; return; }
    Physics::PhysicsPose pose; Maths::Vector3 scale;
    if(!CaptureFrame(component,runtime,pose,scale,error)) { component.Release(); return; }
    auto settings=component.GetConfiguration(); settings.radius*=scale.x; settings.height*=scale.y; settings.contactOffset*=scale.x;
    settings.stepOffset*=scale.y; settings.groundSnapDistance*=scale.y; settings.owner=uint64_t(component.GetInstanceID());
    if(!Physics::ValidateCharacterSettings(settings,error)) return;
    const auto world=WorldFor<Runtime>(*scene); if(!world) { component.Release(); return; }
    const bool authored=Authored(component,runtime);
    typename Runtime::Snapshot old;
    const bool live=runtime.world.lock()==world && world->GetCharacterState(runtime.handle,old);
    if(!live)
    {
        const auto handle=world->CreateCharacter(Foot<Runtime>(pose.position),settings,error); if(!handle.IsValid()) return;
        component.Release(); runtime.world=world; runtime.handle=handle;
        world->GetCharacterState(handle,old); runtime.body=old.body; runtime.shape=old.shape; runtime.rotation=pose.rotation;
        runtime.simulated=scene->IsPlaying(); CachePose(component,runtime); ResetHistory(component,runtime); scene->NotifyPhysicsChanged(); error.clear(); return;
    }
    Physics::CharacterSettings previous; world->GetCharacterSettings(runtime.handle,previous);
    const bool changed=previous!=settings;
    if(changed && !world->UpdateCharacter(runtime.handle,settings,error)) return;
    const bool modeChanged=runtime.simulated!=scene->IsPlaying(); runtime.simulated=scene->IsPlaying();
    if(!runtime.simulated || authored || modeChanged)
    {
        runtime.rotation=pose.rotation;
        if(authored || modeChanged || old.position!=Foot<Runtime>(pose.position))
            world->TeleportCharacter(runtime.handle,Foot<Runtime>(pose.position),!modeChanged);
    }
    else WritePose(component,runtime,false);
    CachePose(component,runtime);
    if(changed || authored || modeChanged) { ResetHistory(component,runtime); scene->NotifyPhysicsChanged(); }
    error.clear();
}
template<class ComponentType,class Runtime> void QueueCharacter(ComponentType& component,Runtime& runtime,CharacterCommand<typename Runtime::Vector> command)
{
    auto* scene=component.gameobject()?component.gameobject()->GetScene():nullptr;
    if(scene && scene->IsPlaying() && component.IsActiveAndEnabled()) runtime.commands.push_back(command);
}
template<class ComponentType,class Runtime> void ApplyCharacterCommands(ComponentType& component,Runtime& runtime,std::string& error)
{
    const auto* scene=component.gameobject()?component.gameobject()->GetScene():nullptr;
    if(scene && scene->IsPhysicsMutationDeferred()) return;
    const auto world=runtime.world.lock();
    if(!world || !runtime.simulated || !world->IsValid(runtime.handle)) { runtime.commands.clear(); return; }
    auto pending=std::move(runtime.commands); runtime.commands.clear();
    for(const auto& command:pending)
    {
        bool applied=false;
        switch(command.kind)
        {
        case CharacterCommandKind::Move: applied=world->SetCharacterVelocity(runtime.handle,command.value); break;
        case CharacterCommandKind::Jump: applied=world->JumpCharacter(runtime.handle,command.scalar); break;
        case CharacterCommandKind::Teleport:
            applied=world->TeleportCharacter(runtime.handle,command.value,command.keepVelocity);
            if(applied) { ResetHistory(component,runtime); WritePose(component,runtime,false); }
            break;
        case CharacterCommandKind::Drop:
            if constexpr(std::is_same_v<typename Runtime::Vector,Maths::Vector2>) applied=world->DropCharacter(runtime.handle,command.scalar);
            break;
        }
        if(!applied) error="Character command rejected: invalid value, speed limit or stale runtime identity.";
    }
}
template<class ComponentType,class Runtime> void RefreshHistory(const ComponentType& component,Runtime& runtime)
{
    typename Runtime::Snapshot state;
    if(!runtime.simulated || !Snapshot(component,runtime,state)) { runtime.history.Clear(); return; }
    if(!runtime.history.Tracks(state.stepIndex,state.poseRevision))
    { ResetHistory(component,runtime); if(auto* scene=component.gameobject()->GetScene()) scene->MarkRenderContentChanged(); }
}
template<class ComponentType,class Runtime> bool Presentation(const ComponentType& component,const Runtime& runtime,double alpha,Physics::PhysicsPose& authoring,Physics::PhysicsPose& presented)
{
    if(!runtime.simulated || !component.IsActiveAndEnabled() || !component.gameobject() || !runtime.hasPose || Authored(component,runtime)) return false;
    Maths::Vector3 scale; std::string error; if(!CaptureFrame(component,runtime,authoring,scale,error)) return false;
    typename Runtime::Snapshot state; if(!Snapshot(component,runtime,state)) return false;
    if(!runtime.history.Tracks(state.stepIndex,state.poseRevision) || !runtime.history.Interpolate(alpha,presented))
        presented={Position(state.position,*component.gameobject()->GetTransform()),runtime.rotation};
    return true;
}
}

struct CharacterControllerComponent::RuntimeState : CharacterRuntime<Physics::PhysicsWorld,Physics::CharacterHandle,Physics::CharacterState3D,Maths::Vector3> {};
struct CharacterController2DComponent::RuntimeState : CharacterRuntime<Physics::PhysicsWorld2D,Physics::CharacterHandle2D,Physics::CharacterState2D,Maths::Vector2> {};

CharacterControllerComponent::CharacterControllerComponent():m_runtime(std::make_unique<RuntimeState>()) {}
CharacterControllerComponent::~CharacterControllerComponent() { Release(); }
void CharacterControllerComponent::OnDestroy() { ResetSimulation(); }
void CharacterControllerComponent::OnDisable() { ResetSimulation(); }
void CharacterControllerComponent::Release() { ReleaseWithContext(nullptr); }
void CharacterControllerComponent::ReleaseToScene(Scene& scene) { ReleaseWithContext(&scene); }
void CharacterControllerComponent::ReleaseWithContext(Scene* scene) { ReleaseRuntime(*this,*m_runtime,scene); }
void CharacterControllerComponent::ResetSimulation() { Release(); m_runtime->commands.clear(); }
void CharacterControllerComponent::Synchronize() { SynchronizeCharacter(*this,*m_runtime,m_error); }
void CharacterControllerComponent::ReadSimulationPose() { WritePose(*this,*m_runtime,true); }
void CharacterControllerComponent::ApplyPendingCommands() { ApplyCharacterCommands(*this,*m_runtime,m_error); }
void CharacterControllerComponent::ResetInterpolation() { ResetHistory(*this,*m_runtime); }
void CharacterControllerComponent::RefreshInterpolation() { RefreshHistory(*this,*m_runtime); }
bool CharacterControllerComponent::TryGetPresentationPose(double alpha,Physics::PhysicsPose& authoring,Physics::PhysicsPose& presented) const
{ return Presentation(*this,*m_runtime,alpha,authoring,presented); }
Physics::CharacterHandle CharacterControllerComponent::GetCharacterHandle() const { return m_runtime->handle; }
Physics::BodyHandle CharacterControllerComponent::GetBodyHandle() const { return m_runtime->body; }
Physics::ShapeHandle CharacterControllerComponent::GetShapeHandle() const { return m_runtime->shape; }
Physics::CharacterSettings CharacterControllerComponent::GetConfiguration() const
{
    Physics::CharacterSettings s; s.radius=radius; s.height=height; s.contactOffset=contactOffset; s.stepOffset=stepOffset;
    s.maxSlopeDegrees=maxSlopeDegrees; s.groundSnapDistance=groundSnapDistance; s.gravityScale=gravityScale; s.maxFallSpeed=maxFallSpeed;
    s.jumpSpeed=jumpSpeed; s.maxSpeed=maxSpeed; s.pushForce=pushForce; s.layers=layers; s.collisionMask=collisionMask; s.inheritPlatformMotion=inheritPlatformMotion; return s;
}
bool CharacterControllerComponent::SetConfiguration(const Physics::CharacterSettings& s,std::string& error)
{
    if(!Physics::ValidateCharacterSettings(s,error)) return false;
    radius=s.radius; height=s.height; contactOffset=s.contactOffset; stepOffset=s.stepOffset; maxSlopeDegrees=s.maxSlopeDegrees;
    groundSnapDistance=s.groundSnapDistance; gravityScale=s.gravityScale; maxFallSpeed=s.maxFallSpeed; jumpSpeed=s.jumpSpeed;
    maxSpeed=s.maxSpeed; pushForce=s.pushForce; layers=s.layers; collisionMask=s.collisionMask; inheritPlatformMotion=s.inheritPlatformMotion; return true;
}
void CharacterControllerComponent::Move(Maths::Vector3 value) { QueueCharacter(*this,*m_runtime,{CharacterCommandKind::Move,value}); }
void CharacterControllerComponent::Jump(float speed) { QueueCharacter(*this,*m_runtime,{CharacterCommandKind::Jump,{},speed}); }
void CharacterControllerComponent::Teleport(Maths::Vector3 foot,bool keepVelocity) { QueueCharacter(*this,*m_runtime,{CharacterCommandKind::Teleport,foot,-1,keepVelocity}); }
bool CharacterControllerComponent::IsGrounded() const { Physics::CharacterState3D state; return Snapshot(*this,*m_runtime,state) && state.grounded; }
bool CharacterControllerComponent::IsCeilingBlocked() const { Physics::CharacterState3D state; return Snapshot(*this,*m_runtime,state) && state.hitCeiling; }
bool CharacterControllerComponent::IsSideBlocked() const { Physics::CharacterState3D state; return Snapshot(*this,*m_runtime,state) && state.blockedSides; }
Maths::Vector3 CharacterControllerComponent::GetVelocity() const { Physics::CharacterState3D state; return Snapshot(*this,*m_runtime,state)?state.velocity:Maths::Vector3{}; }

CharacterController2DComponent::CharacterController2DComponent():m_runtime(std::make_unique<RuntimeState>()) {}
CharacterController2DComponent::~CharacterController2DComponent() { Release(); }
void CharacterController2DComponent::OnDestroy() { ResetSimulation(); }
void CharacterController2DComponent::OnDisable() { ResetSimulation(); }
void CharacterController2DComponent::Release() { ReleaseWithContext(nullptr); }
void CharacterController2DComponent::ReleaseToScene(Scene& scene) { ReleaseWithContext(&scene); }
void CharacterController2DComponent::ReleaseWithContext(Scene* scene) { ReleaseRuntime(*this,*m_runtime,scene); }
void CharacterController2DComponent::ResetSimulation() { Release(); m_runtime->commands.clear(); }
void CharacterController2DComponent::Synchronize() { SynchronizeCharacter(*this,*m_runtime,m_error); }
void CharacterController2DComponent::ReadSimulationPose() { WritePose(*this,*m_runtime,true); }
void CharacterController2DComponent::ApplyPendingCommands() { ApplyCharacterCommands(*this,*m_runtime,m_error); }
void CharacterController2DComponent::ResetInterpolation() { ResetHistory(*this,*m_runtime); }
void CharacterController2DComponent::RefreshInterpolation() { RefreshHistory(*this,*m_runtime); }
bool CharacterController2DComponent::TryGetPresentationPose(double alpha,Physics::PhysicsPose& authoring,Physics::PhysicsPose& presented) const
{ return Presentation(*this,*m_runtime,alpha,authoring,presented); }
Physics::CharacterHandle2D CharacterController2DComponent::GetCharacterHandle() const { return m_runtime->handle; }
Physics::BodyHandle2D CharacterController2DComponent::GetBodyHandle() const { return m_runtime->body; }
Physics::ShapeHandle2D CharacterController2DComponent::GetShapeHandle() const { return m_runtime->shape; }
Physics::CharacterSettings CharacterController2DComponent::GetConfiguration() const
{
    Physics::CharacterSettings s; s.radius=radius; s.height=height; s.contactOffset=contactOffset; s.stepOffset=stepOffset;
    s.maxSlopeDegrees=maxSlopeDegrees; s.groundSnapDistance=groundSnapDistance; s.gravityScale=gravityScale; s.maxFallSpeed=maxFallSpeed;
    s.jumpSpeed=jumpSpeed; s.maxSpeed=maxSpeed; s.pushForce=pushForce; s.layers=layers; s.collisionMask=collisionMask; s.inheritPlatformMotion=inheritPlatformMotion; return s;
}
bool CharacterController2DComponent::SetConfiguration(const Physics::CharacterSettings& s,std::string& error)
{
    if(!Physics::ValidateCharacterSettings(s,error)) return false;
    radius=s.radius; height=s.height; contactOffset=s.contactOffset; stepOffset=s.stepOffset; maxSlopeDegrees=s.maxSlopeDegrees;
    groundSnapDistance=s.groundSnapDistance; gravityScale=s.gravityScale; maxFallSpeed=s.maxFallSpeed; jumpSpeed=s.jumpSpeed;
    maxSpeed=s.maxSpeed; pushForce=s.pushForce; layers=s.layers; collisionMask=s.collisionMask; inheritPlatformMotion=s.inheritPlatformMotion; return true;
}
void CharacterController2DComponent::Move(Maths::Vector2 value) { QueueCharacter(*this,*m_runtime,{CharacterCommandKind::Move,value}); }
void CharacterController2DComponent::Jump(float speed) { QueueCharacter(*this,*m_runtime,{CharacterCommandKind::Jump,{},speed}); }
void CharacterController2DComponent::DropThrough(float seconds) { QueueCharacter(*this,*m_runtime,{CharacterCommandKind::Drop,{},seconds}); }
void CharacterController2DComponent::Teleport(Maths::Vector2 foot,bool keepVelocity) { QueueCharacter(*this,*m_runtime,{CharacterCommandKind::Teleport,foot,-1,keepVelocity}); }
bool CharacterController2DComponent::IsGrounded() const { Physics::CharacterState2D state; return Snapshot(*this,*m_runtime,state) && state.grounded; }
bool CharacterController2DComponent::IsCeilingBlocked() const { Physics::CharacterState2D state; return Snapshot(*this,*m_runtime,state) && state.hitCeiling; }
bool CharacterController2DComponent::IsSideBlocked() const { Physics::CharacterState2D state; return Snapshot(*this,*m_runtime,state) && state.blockedSides; }
Maths::Vector2 CharacterController2DComponent::GetVelocity() const { Physics::CharacterState2D state; return Snapshot(*this,*m_runtime,state)?state.velocity:Maths::Vector2{}; }
}
