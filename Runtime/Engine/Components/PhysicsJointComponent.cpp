#include "PhysicsJointComponent.h"
#include "PhysicsJoint2DComponent.h"
#include "GameObject.h"
#include "SceneSystem/Scene.h"
#include <Physics/PhysicsCommandBuffer.h>
#include <type_traits>

namespace NLS::Engine
{
namespace
{
template<class World,class Handle,class Settings,class Body>
struct JointRuntime
{
    std::weak_ptr<World> world;
    Handle joint;
    Body first,second;
    Settings applied;
    bool repair=false;
};
template<class Runtime>
void ReleaseJoint(Runtime& state,Scene* scene)
{
    if(const auto world=state.world.lock(); world && state.joint.IsValid())
    {
        if(scene) scene->QueuePhysicsRemoval(world,state.joint);
        else world->Remove(state.joint);
    }
    state.world.reset(); state.joint={}; state.first={}; state.second={}; state.repair=false;
}
template<class Body>
Body* OwningBody(GameObject* object)
{
    for(;object;object=object->GetParent()) if(auto* body=object->GetComponent<Body>(); body && body->IsActiveAndEnabled()) return body;
    return nullptr;
}
template<class Body,class Runtime,class Settings>
void SynchronizeJoint(Component& component,const ObjectRef<Body>& connected,bool useWorldAnchor,Runtime& state,Settings settings,std::string& error)
{
    auto* scene=component.gameobject()?component.gameobject()->GetScene():nullptr;
    if(!scene || !scene->IsPlaying() || !component.IsActiveAndEnabled()) { ReleaseJoint(state,scene); return; }
    // Called after body/shape assembly inside the scene's mutation batch.
    if(!scene->IsPhysicsSynchronizing() || scene->IsPhysicsMutationDeferred()) return;
    if(!Physics::ValidateJointSettings(settings,error)) return;
    auto* first=OwningBody<Body>(component.gameobject());
    auto* second=useWorldAnchor?nullptr:dynamic_cast<Body*>(NLS::Object::IDToPointerNoThreadCheck(connected.GetInstanceID()));
    if(!first || !first->GetBodyHandle().IsValid() || (!useWorldAnchor && (!second || !second->IsActiveAndEnabled())) ||
        (second && (!second->gameobject() || second->gameobject()->GetScene()!=scene || !second->GetBodyHandle().IsValid())))
    { error="Joint requires an active owning Rigidbody and a valid connected Rigidbody in the same scene, or an empty world anchor."; return; }
    const auto world=[&]
    {
        if constexpr(std::is_same_v<Body,RigidbodyComponent>) return scene->GetPhysicsWorld();
        else return scene->GetPhysicsWorld2D();
    }();
    if(!world) { error="Joint physics world is unavailable."; return; }
    const auto a=first->GetBodyHandle(),b=second?second->GetBodyHandle():decltype(a){};
    const auto previousWorld=state.world.lock(); const bool live=previousWorld==world && world->IsValid(state.joint);
    if(live)
    {
        using Snapshot=std::conditional_t<std::is_same_v<Body,RigidbodyComponent>,Physics::JointState3D,Physics::JointState2D>;
        Snapshot snapshot; world->GetJointState(state.joint,snapshot);
        if(snapshot.broken && !state.repair) { error="Joint is broken. Repair it explicitly or restart Play."; return; }
        if(state.first==a && state.second==b && state.applied==settings && !state.repair) { error.clear(); return; }
        if(state.first==a && state.second==b && state.applied.type==settings.type && !state.repair)
        {
            if(world->UpdateJoint(state.joint,settings,error)) state.applied=settings;
            return;
        }
    }
    Physics::PhysicsCommandBuffer commands(world);
    const auto ticket=commands.ReplaceJoint(a,b,live?Physics::PhysicsJointReference(state.joint):Physics::PhysicsJointReference{},settings);
    const auto report=commands.Commit(); const auto result=commands.GetJointResult(ticket);
    if(report.failed || result.status!=Physics::PhysicsCommandStatus::Applied)
    { error="Cannot assemble joint: check endpoints, a dynamic participant and joint settings."; return; }
    if(previousWorld && previousWorld!=world && state.joint.IsValid()) scene->QueuePhysicsRemoval(previousWorld,state.joint);
    if constexpr(std::is_same_v<Body,RigidbodyComponent>) state.joint=result.joint;
    else state.joint=result.joint2D;
    state.world=world; state.first=a; state.second=b; state.applied=settings; state.repair=false; error.clear();
}
template<class Snapshot,class Runtime>
bool Broken(const Runtime* state)
{
    if(!state) return false;
    const auto world=state->world.lock(); Snapshot snapshot;
    return world && world->GetJointState(state->joint,snapshot) && snapshot.broken;
}
}
struct PhysicsJointComponent::RuntimeState : JointRuntime<Physics::PhysicsWorld,Physics::JointHandle,Physics::JointSettings3D,Physics::BodyHandle> {};
struct PhysicsJoint2DComponent::RuntimeState : JointRuntime<Physics::PhysicsWorld2D,Physics::JointHandle2D,Physics::JointSettings2D,Physics::BodyHandle2D> {};
PhysicsJointComponent::PhysicsJointComponent()=default;
PhysicsJoint2DComponent::PhysicsJoint2DComponent()=default;
PhysicsJointComponent::~PhysicsJointComponent() { Release(); }
PhysicsJoint2DComponent::~PhysicsJoint2DComponent() { Release(); }
void PhysicsJointComponent::OnDestroy() { Release(); }
void PhysicsJoint2DComponent::OnDestroy() { Release(); }
void PhysicsJointComponent::OnDisable() { Release(); }
void PhysicsJoint2DComponent::OnDisable() { Release(); }
void PhysicsJointComponent::ReleaseWithContext(Scene* scene) { if(m_runtime) ReleaseJoint(*m_runtime,scene); }
void PhysicsJoint2DComponent::ReleaseWithContext(Scene* scene) { if(m_runtime) ReleaseJoint(*m_runtime,scene); }
void PhysicsJointComponent::Release() { ReleaseWithContext(gameobject()?gameobject()->GetScene():nullptr); }
void PhysicsJoint2DComponent::Release() { ReleaseWithContext(gameobject()?gameobject()->GetScene():nullptr); }
void PhysicsJointComponent::ReleaseToScene(Scene& scene) { ReleaseWithContext(&scene); }
void PhysicsJoint2DComponent::ReleaseToScene(Scene& scene) { ReleaseWithContext(&scene); }
Physics::JointHandle PhysicsJointComponent::GetJointHandle() const { return m_runtime?m_runtime->joint:Physics::JointHandle{}; }
Physics::JointHandle2D PhysicsJoint2DComponent::GetJointHandle() const { return m_runtime?m_runtime->joint:Physics::JointHandle2D{}; }
bool PhysicsJointComponent::IsBroken() const { return Broken<Physics::JointState3D>(m_runtime.get()); }
bool PhysicsJoint2DComponent::IsBroken() const { return Broken<Physics::JointState2D>(m_runtime.get()); }
void PhysicsJointComponent::Repair() { if(!m_runtime) m_runtime=std::make_unique<RuntimeState>(); m_runtime->repair=true; }
void PhysicsJoint2DComponent::Repair() { if(!m_runtime) m_runtime=std::make_unique<RuntimeState>(); m_runtime->repair=true; }
void PhysicsJointComponent::SetConnectedBody(RigidbodyComponent* body) { connectedBody=body; useWorldAnchor=body==nullptr; }
void PhysicsJoint2DComponent::SetConnectedBody(Rigidbody2DComponent* body) { connectedBody=body; useWorldAnchor=body==nullptr; }
void PhysicsJointComponent::Synchronize()
{
    if(!m_runtime) m_runtime=std::make_unique<RuntimeState>();
    if((driveEnabled|driveAcceleration)&~127u) { m_error="D6 drive masks accept only bits 0..6."; return; }
    SynchronizeJoint(*this,connectedBody,useWorldAnchor,*m_runtime,GetConfiguration(),m_error);
}
void PhysicsJoint2DComponent::Synchronize()
{
    if(!m_runtime) m_runtime=std::make_unique<RuntimeState>();
    SynchronizeJoint(*this,connectedBody,useWorldAnchor,*m_runtime,GetConfiguration(),m_error);
}
Physics::JointSettings3D PhysicsJointComponent::GetConfiguration() const
{
    Physics::JointSettings3D result; result.type=static_cast<Physics::JointType3D>(jointType); result.owner=uint64_t(GetInstanceID());
    result.anchor=anchor; result.connectedAnchor=connectedAnchor; result.rotation=rotation; result.connectedRotation=connectedRotation;
    result.collideConnected=collideConnected; result.enableLimit=enableLimit; result.enableMotor=enableMotor; result.motorFreeSpin=motorFreeSpin;
    result.lowerLimit=lowerLimit; result.upperLimit=upperLimit; result.motorSpeed=motorSpeed; result.maxMotorForce=maxMotorForce;
    result.distance=distance; result.minDistance=minDistance; result.maxDistance=maxDistance; result.tolerance=tolerance;
    result.stiffness=stiffness; result.damping=damping; result.swingY=swingY; result.swingZ=swingZ; result.twistLower=twistLower; result.twistUpper=twistUpper;
    result.breakForce=breakForce; result.breakTorque=breakTorque;
    result.motion={static_cast<Physics::JointMotion>(motionX),static_cast<Physics::JointMotion>(motionY),static_cast<Physics::JointMotion>(motionZ),
        static_cast<Physics::JointMotion>(motionTwist),static_cast<Physics::JointMotion>(motionSwingY),static_cast<Physics::JointMotion>(motionSwingZ)};
    result.linearLower=linearLower; result.linearUpper=linearUpper; result.drivePosition=drivePosition; result.driveRotation=driveRotation;
    result.linearVelocity=linearVelocity; result.angularVelocity=angularVelocity;
    const float stiffnesses[]={linearDriveStiffness.x,linearDriveStiffness.y,linearDriveStiffness.z,angularDriveStiffness.x,angularDriveStiffness.y,angularDriveStiffness.z,slerpStiffness};
    const float dampings[]={linearDriveDamping.x,linearDriveDamping.y,linearDriveDamping.z,angularDriveDamping.x,angularDriveDamping.y,angularDriveDamping.z,slerpDamping};
    const float forces[]={linearDriveForceLimit.x,linearDriveForceLimit.y,linearDriveForceLimit.z,angularDriveForceLimit.x,angularDriveForceLimit.y,angularDriveForceLimit.z,slerpForceLimit};
    for(size_t i=0;i<7;++i) result.drives[i]={stiffnesses[i],dampings[i],forces[i],bool(driveEnabled&(1u<<i)),bool(driveAcceleration&(1u<<i))};
    return result;
}
bool PhysicsJointComponent::SetConfiguration(const Physics::JointSettings3D& value,std::string& error)
{
    if(!Physics::ValidateJointSettings(value,error)) return false;
    jointType=static_cast<EJointType>(value.type); anchor=value.anchor; connectedAnchor=value.connectedAnchor; rotation=value.rotation; connectedRotation=value.connectedRotation;
    collideConnected=value.collideConnected; enableLimit=value.enableLimit; enableMotor=value.enableMotor; motorFreeSpin=value.motorFreeSpin;
    lowerLimit=value.lowerLimit; upperLimit=value.upperLimit; motorSpeed=value.motorSpeed; maxMotorForce=value.maxMotorForce;
    distance=value.distance; minDistance=value.minDistance; maxDistance=value.maxDistance; tolerance=value.tolerance;
    stiffness=value.stiffness; damping=value.damping; swingY=value.swingY; swingZ=value.swingZ; twistLower=value.twistLower; twistUpper=value.twistUpper;
    breakForce=value.breakForce; breakTorque=value.breakTorque;
    motionX=static_cast<EMotion>(value.motion[0]); motionY=static_cast<EMotion>(value.motion[1]); motionZ=static_cast<EMotion>(value.motion[2]);
    motionTwist=static_cast<EMotion>(value.motion[3]); motionSwingY=static_cast<EMotion>(value.motion[4]); motionSwingZ=static_cast<EMotion>(value.motion[5]);
    linearLower=value.linearLower; linearUpper=value.linearUpper; drivePosition=value.drivePosition; driveRotation=value.driveRotation;
    linearVelocity=value.linearVelocity; angularVelocity=value.angularVelocity; driveEnabled=0; driveAcceleration=0;
    for(size_t i=0;i<7;++i) { if(value.drives[i].enabled) driveEnabled|=1u<<i; if(value.drives[i].acceleration) driveAcceleration|=1u<<i; }
    linearDriveStiffness={value.drives[0].stiffness,value.drives[1].stiffness,value.drives[2].stiffness};
    linearDriveDamping={value.drives[0].damping,value.drives[1].damping,value.drives[2].damping};
    linearDriveForceLimit={value.drives[0].forceLimit,value.drives[1].forceLimit,value.drives[2].forceLimit};
    angularDriveStiffness={value.drives[3].stiffness,value.drives[4].stiffness,value.drives[5].stiffness};
    angularDriveDamping={value.drives[3].damping,value.drives[4].damping,value.drives[5].damping};
    angularDriveForceLimit={value.drives[3].forceLimit,value.drives[4].forceLimit,value.drives[5].forceLimit};
    slerpStiffness=value.drives[6].stiffness; slerpDamping=value.drives[6].damping; slerpForceLimit=value.drives[6].forceLimit;
    error.clear(); return true;
}
Physics::JointSettings2D PhysicsJoint2DComponent::GetConfiguration() const
{
    Physics::JointSettings2D result; result.type=static_cast<Physics::JointType2D>(jointType); result.owner=uint64_t(GetInstanceID());
    result.anchor=anchor; result.connectedAnchor=connectedAnchor; result.rotation=rotation; result.connectedRotation=connectedRotation;
    result.collideConnected=collideConnected; result.enableLimit=enableLimit; result.enableMotor=enableMotor; result.enableSpring=enableSpring;
    result.distance=distance; result.minDistance=minDistance; result.maxDistance=maxDistance; result.lowerLimit=lowerLimit; result.upperLimit=upperLimit;
    result.motorSpeed=motorSpeed; result.maxMotorForce=maxMotorForce; result.maxMotorTorque=maxMotorTorque;
    result.hertz=hertz; result.dampingRatio=dampingRatio; result.target=target; result.linearVelocity=linearVelocity; result.angularVelocity=angularVelocity;
    result.linearHertz=linearHertz; result.angularHertz=angularHertz; result.linearDampingRatio=linearDampingRatio; result.angularDampingRatio=angularDampingRatio;
    result.maxSpringForce=maxSpringForce; result.maxSpringTorque=maxSpringTorque; result.breakForce=breakForce; result.breakTorque=breakTorque;
    return result;
}
bool PhysicsJoint2DComponent::SetConfiguration(const Physics::JointSettings2D& value,std::string& error)
{
    if(!Physics::ValidateJointSettings(value,error)) return false;
    jointType=static_cast<EJointType>(value.type); anchor=value.anchor; connectedAnchor=value.connectedAnchor; rotation=value.rotation; connectedRotation=value.connectedRotation;
    collideConnected=value.collideConnected; enableLimit=value.enableLimit; enableMotor=value.enableMotor; enableSpring=value.enableSpring;
    distance=value.distance; minDistance=value.minDistance; maxDistance=value.maxDistance; lowerLimit=value.lowerLimit; upperLimit=value.upperLimit;
    motorSpeed=value.motorSpeed; maxMotorForce=value.maxMotorForce; maxMotorTorque=value.maxMotorTorque;
    hertz=value.hertz; dampingRatio=value.dampingRatio; target=value.target; linearVelocity=value.linearVelocity; angularVelocity=value.angularVelocity;
    linearHertz=value.linearHertz; angularHertz=value.angularHertz; linearDampingRatio=value.linearDampingRatio; angularDampingRatio=value.angularDampingRatio;
    maxSpringForce=value.maxSpringForce; maxSpringTorque=value.maxSpringTorque; breakForce=value.breakForce; breakTorque=value.breakTorque;
    error.clear(); return true;
}
}
