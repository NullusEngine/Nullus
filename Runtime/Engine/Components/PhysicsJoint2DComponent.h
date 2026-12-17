#pragma once

#include "Components/Component.h"
#include "Components/Rigidbody2DComponent.h"
#include "Serialize/ObjectRef.h"
#include <Physics/PhysicsWorld2D.h>
#include <memory>
#include "Components/PhysicsJoint2DComponent.generated.h"

namespace NLS::Engine
{
CLASS(NLS_ENGINE_API PhysicsJoint2DComponent, Scriptable, ComponentMenu("Physics 2D/Joint")) : public Component
{
public:
    GENERATED_BODY()
    PhysicsJoint2DComponent();
    ENUM(EJointType) { DISTANCE=0,REVOLUTE=1,PRISMATIC=2,WELD=3,MOTOR=4,WHEEL=5,DRAG=6,ROPE=7 };
    ~PhysicsJoint2DComponent() override;
    void OnDestroy() override;
    void OnDisable() override;
    void Synchronize();
    void Release();
    void ReleaseToScene(Scene& scene);
    Physics::JointSettings2D GetConfiguration() const;
    bool SetConfiguration(const Physics::JointSettings2D& settings,std::string& error);
    void SetConnectedBody(Rigidbody2DComponent* body);
    Rigidbody2DComponent* GetConnectedBody() const { return connectedBody.Get(); }
    Physics::JointHandle2D GetJointHandle() const;
    const std::string& LastError() const { return m_error; }
    FUNCTION(Scriptable) bool IsBroken() const;
    FUNCTION(Scriptable) void Repair();
private:
    void ReleaseWithContext(Scene* scene);
    PROPERTY() EJointType jointType=EJointType::DISTANCE;
    PROPERTY() ObjectRef<Rigidbody2DComponent> connectedBody;
    PROPERTY() bool useWorldAnchor=true;
    PROPERTY() Maths::Vector2 anchor;
    PROPERTY() Maths::Vector2 connectedAnchor;
    PROPERTY() float rotation=0;
    PROPERTY() float connectedRotation=0;
    PROPERTY() bool collideConnected=false;
    PROPERTY() bool enableLimit=false;
    PROPERTY() bool enableMotor=false;
    PROPERTY() bool enableSpring=false;
    PROPERTY() float distance=1;
    PROPERTY() float minDistance=0.005f;
    PROPERTY() float maxDistance=1;
    PROPERTY() float lowerLimit=-1;
    PROPERTY() float upperLimit=1;
    PROPERTY() float motorSpeed=0;
    PROPERTY() float maxMotorForce=1000;
    PROPERTY() float maxMotorTorque=1000;
    PROPERTY() float hertz=5;
    PROPERTY() float dampingRatio=0.7f;
    PROPERTY() float target=0;
    PROPERTY() Maths::Vector2 linearVelocity;
    PROPERTY() float angularVelocity=0;
    PROPERTY() float linearHertz=5;
    PROPERTY() float angularHertz=5;
    PROPERTY() float linearDampingRatio=0.7f;
    PROPERTY() float angularDampingRatio=0.7f;
    PROPERTY() float maxSpringForce=1000;
    PROPERTY() float maxSpringTorque=1000;
    PROPERTY() float breakForce=3.402823466e+38F;
    PROPERTY() float breakTorque=3.402823466e+38F;
    struct RuntimeState;
    std::unique_ptr<RuntimeState> m_runtime;
    std::string m_error;
};
}
