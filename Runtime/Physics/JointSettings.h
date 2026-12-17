#pragma once

#include "PhysicsDef.h"
#include <Math/Vector2.h>
#include <Math/Vector3.h>
#include <Math/Quaternion.h>
#include <array>
#include <compare>
#include <cstdint>
#include <limits>
#include <string>

namespace NLS::Physics
{
struct JointHandle
{
    uint64_t world=0;
    uint32_t index=~0u,generation=0;
    bool IsValid() const { return world && index!=~0u && generation; }
    auto operator<=>(const JointHandle&) const = default;
};
struct JointHandle2D
{
    uint64_t world=0;
    uint32_t index=~0u,generation=0;
    bool IsValid() const { return world && index!=~0u && generation; }
    auto operator<=>(const JointHandle2D&) const = default;
};
enum class JointType3D : uint8_t { Fixed,Hinge,Distance,Slider,Point,ConeTwist,SixDof,Spring };
enum class JointMotion : uint8_t { Locked,Limited,Free };
struct JointDrive3D
{
    float stiffness=0,damping=0,forceLimit=1000;
    bool enabled=false,acceleration=false;
    bool operator==(const JointDrive3D&) const = default;
};
struct JointSettings3D
{
    JointType3D type=JointType3D::Fixed;
    Maths::Vector3 anchor,connectedAnchor;
    Maths::Quaternion rotation=Maths::Quaternion::Identity,connectedRotation=Maths::Quaternion::Identity;
    uint64_t owner=0;
    bool collideConnected=false,enableLimit=false,enableMotor=false,motorFreeSpin=false;
    float lowerLimit=-1,upperLimit=1,motorSpeed=0,maxMotorForce=1000;
    float distance=1,minDistance=0,maxDistance=1,tolerance=0.01f;
    float stiffness=100,damping=10;
    float swingY=0.7853982f,swingZ=0.7853982f,twistLower=-0.7853982f,twistUpper=0.7853982f;
    // Parenthesised to survive the Windows `max` macro; see the rest of the repo.
    float breakForce=(std::numeric_limits<float>::max)(),breakTorque=(std::numeric_limits<float>::max)();
    // X,Y,Z,Twist,SwingY,SwingZ. Drives add SLERP as index 6.
    std::array<JointMotion,6> motion{};
    std::array<JointDrive3D,7> drives{};
    Maths::Vector3 linearLower{-1,-1,-1},linearUpper{1,1,1};
    Maths::Vector3 drivePosition,linearVelocity,angularVelocity;
    Maths::Quaternion driveRotation=Maths::Quaternion::Identity;
    bool operator==(const JointSettings3D&) const = default;
};
enum class JointType2D : uint8_t { Distance,Revolute,Prismatic,Weld,Motor,Wheel,Drag,Rope };
struct JointSettings2D
{
    JointType2D type=JointType2D::Distance;
    Maths::Vector2 anchor,connectedAnchor;
    float rotation=0,connectedRotation=0; // local frame angles, radians
    uint64_t owner=0;
    bool collideConnected=false,enableLimit=false,enableMotor=false,enableSpring=false;
    float distance=1,minDistance=0.005f,maxDistance=1;
    float lowerLimit=-1,upperLimit=1,motorSpeed=0,maxMotorForce=1000,maxMotorTorque=1000;
    float hertz=5,dampingRatio=0.7f,target=0;
    Maths::Vector2 linearVelocity;
    float angularVelocity=0;
    float linearHertz=5,angularHertz=5,linearDampingRatio=0.7f,angularDampingRatio=0.7f;
    float maxSpringForce=1000,maxSpringTorque=1000;
    // Parenthesised to survive the Windows `max` macro; see the rest of the repo.
    float breakForce=(std::numeric_limits<float>::max)(),breakTorque=(std::numeric_limits<float>::max)();
    bool operator==(const JointSettings2D&) const = default;
};

// Reactions are snapshots of the last completed fixed step. Check validity;
// sleeping, newly created and restored constraints have no fresh sample.
template<class Handle,class Body,class Vector,class Torque>
struct JointStateSnapshot
{
    Handle joint;
    Body first,second;
    uint64_t owner=0,stepIndex=0;
    Vector anchor,connectedAnchor,force;
    Torque torque{};
    bool broken=false,hasReactionData=false;
};
NLS_PHYSICS_API bool ValidateJointSettings(const JointSettings3D& settings,std::string& error);
NLS_PHYSICS_API bool ValidateJointSettings(const JointSettings2D& settings,std::string& error);
}
