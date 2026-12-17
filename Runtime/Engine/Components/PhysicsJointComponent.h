#pragma once

#include "Components/Component.h"
#include "Components/RigidbodyComponent.h"
#include "Serialize/ObjectRef.h"
#include <Physics/PhysicsWorld.h>
#include <memory>
#include "Components/PhysicsJointComponent.generated.h"

namespace NLS::Engine
{
CLASS(NLS_ENGINE_API PhysicsJointComponent, Scriptable, ComponentMenu("Physics/Joint")) : public Component
{
public:
    GENERATED_BODY()
    PhysicsJointComponent();
    ENUM(EJointType) { FIXED=0,HINGE=1,DISTANCE=2,SLIDER=3,POINT=4,CONE_TWIST=5,SIX_DOF=6,SPRING=7 };
    ENUM(EMotion) { LOCKED=0,LIMITED=1,FREE=2 };
    ~PhysicsJointComponent() override;
    void OnDestroy() override;
    void OnDisable() override;
    void Synchronize();
    void Release();
    void ReleaseToScene(Scene& scene);
    Physics::JointSettings3D GetConfiguration() const;
    bool SetConfiguration(const Physics::JointSettings3D& settings,std::string& error);
    void SetConnectedBody(RigidbodyComponent* body);
    RigidbodyComponent* GetConnectedBody() const { return connectedBody.Get(); }
    Physics::JointHandle GetJointHandle() const;
    const std::string& LastError() const { return m_error; }
    FUNCTION(Scriptable) bool IsBroken() const;
    FUNCTION(Scriptable) void Repair();
private:
    void ReleaseWithContext(Scene* scene);
    PROPERTY() EJointType jointType=EJointType::FIXED;
    PROPERTY() ObjectRef<RigidbodyComponent> connectedBody;
    PROPERTY() bool useWorldAnchor=true;
    PROPERTY() Maths::Vector3 anchor;
    PROPERTY() Maths::Vector3 connectedAnchor;
    PROPERTY() Maths::Quaternion rotation=Maths::Quaternion::Identity;
    PROPERTY() Maths::Quaternion connectedRotation=Maths::Quaternion::Identity;
    PROPERTY() bool collideConnected=false;
    PROPERTY() bool enableLimit=false;
    PROPERTY() bool enableMotor=false;
    PROPERTY() bool motorFreeSpin=false;
    PROPERTY() float lowerLimit=-1;
    PROPERTY() float upperLimit=1;
    PROPERTY() float motorSpeed=0;
    PROPERTY() float maxMotorForce=1000;
    PROPERTY() float distance=1;
    PROPERTY() float minDistance=0;
    PROPERTY() float maxDistance=1;
    PROPERTY() float tolerance=0.01f;
    PROPERTY() float stiffness=100;
    PROPERTY() float damping=10;
    PROPERTY() float swingY=0.7853982f;
    PROPERTY() float swingZ=0.7853982f;
    PROPERTY() float twistLower=-0.7853982f;
    PROPERTY() float twistUpper=0.7853982f;
    PROPERTY() float breakForce=3.402823466e+38F;
    PROPERTY() float breakTorque=3.402823466e+38F;
    PROPERTY() EMotion motionX=EMotion::LOCKED;
    PROPERTY() EMotion motionY=EMotion::LOCKED;
    PROPERTY() EMotion motionZ=EMotion::LOCKED;
    PROPERTY() EMotion motionTwist=EMotion::LOCKED;
    PROPERTY() EMotion motionSwingY=EMotion::LOCKED;
    PROPERTY() EMotion motionSwingZ=EMotion::LOCKED;
    PROPERTY() Maths::Vector3 linearLower{-1,-1,-1};
    PROPERTY() Maths::Vector3 linearUpper{1,1,1};
    PROPERTY() Maths::Vector3 drivePosition;
    PROPERTY() Maths::Quaternion driveRotation=Maths::Quaternion::Identity;
    PROPERTY() Maths::Vector3 linearVelocity;
    PROPERTY() Maths::Vector3 angularVelocity;
    PROPERTY() uint32_t driveEnabled=0;
    PROPERTY() uint32_t driveAcceleration=0;
    PROPERTY() Maths::Vector3 linearDriveStiffness;
    PROPERTY() Maths::Vector3 linearDriveDamping;
    PROPERTY() Maths::Vector3 linearDriveForceLimit{1000,1000,1000};
    PROPERTY() Maths::Vector3 angularDriveStiffness;
    PROPERTY() Maths::Vector3 angularDriveDamping;
    PROPERTY() Maths::Vector3 angularDriveForceLimit{1000,1000,1000};
    PROPERTY() float slerpStiffness=0;
    PROPERTY() float slerpDamping=0;
    PROPERTY() float slerpForceLimit=1000;
    struct RuntimeState;
    std::unique_ptr<RuntimeState> m_runtime;
    std::string m_error;
};
}
