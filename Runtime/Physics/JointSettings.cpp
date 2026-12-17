#include "JointSettings.h"
#include <cmath>

namespace NLS::Physics
{
namespace
{
constexpr float pi=3.14159265358979323846f;
bool Scalar(float value,float limit=1e6f) { return std::isfinite(value) && std::abs(value)<=limit; }
bool Nonnegative(float value) { return std::isfinite(value) && value>=0; }
bool Point(Maths::Vector2 v) { return Scalar(v.x) && Scalar(v.y); }
bool Point(Maths::Vector3 v) { return Scalar(v.x) && Scalar(v.y) && Scalar(v.z); }
bool Rotation(Maths::Quaternion q)
{
    const float norm=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
    return std::isfinite(norm) && norm>1e-12f;
}
}
bool ValidateJointSettings(const JointSettings3D& s,std::string& error)
{
    if(s.type>JointType3D::Spring || !Point(s.anchor) || !Point(s.connectedAnchor) || !Rotation(s.rotation) ||
        !Rotation(s.connectedRotation) || !Point(s.drivePosition) || !Rotation(s.driveRotation) ||
        !Point(s.linearVelocity) || !Point(s.angularVelocity) || !Point(s.linearLower) || !Point(s.linearUpper))
    { error="Invalid 3D joint type, bounded frame, drive pose or velocity."; return false; }
    if(!Scalar(s.lowerLimit) || !Scalar(s.upperLimit) || s.lowerLimit>s.upperLimit ||
        !Scalar(s.motorSpeed) || !Nonnegative(s.maxMotorForce) || !Nonnegative(s.breakForce) || !Nonnegative(s.breakTorque) ||
        !Scalar(s.distance) || s.distance<0 || !Scalar(s.minDistance) || s.minDistance<0 ||
        !Scalar(s.maxDistance) || s.maxDistance<s.minDistance || !Scalar(s.tolerance) || s.tolerance<0 ||
        !Scalar(s.stiffness,1e12f) || s.stiffness<0 || !Scalar(s.damping,1e12f) || s.damping<0)
    { error="Invalid 3D joint limits, spring, motor or break thresholds."; return false; }
    if(!Scalar(s.swingY) || s.swingY<=0 || s.swingY>=pi || !Scalar(s.swingZ) || s.swingZ<=0 || s.swingZ>=pi ||
        !Scalar(s.twistLower) || !Scalar(s.twistUpper) || s.twistLower<=-pi || s.twistUpper>=pi || s.twistLower>s.twistUpper ||
        (s.type==JointType3D::Hinge && (s.lowerLimit<=-pi || s.upperLimit>=pi)))
    { error="Angular joint limits must lie strictly inside (-pi, pi); cone angles must be positive."; return false; }
    if(s.linearLower.x>s.linearUpper.x || s.linearLower.y>s.linearUpper.y || s.linearLower.z>s.linearUpper.z)
    { error="D6 lower translation limits exceed upper limits."; return false; }
    for(auto motion:s.motion) if(motion>JointMotion::Free) { error="Unknown D6 motion mode."; return false; }
    if(s.enableMotor && s.type!=JointType3D::Hinge && s.type!=JointType3D::Slider)
    { error="The scalar motor applies to Hinge/Slider; configure D6 drives for SixDof."; return false; }
    for(const auto& drive:s.drives) if(!Scalar(drive.stiffness,1e12f) || drive.stiffness<0 ||
        !Scalar(drive.damping,1e12f) || drive.damping<0 || !Nonnegative(drive.forceLimit))
    { error="Invalid D6 drive parameters."; return false; }
    if(s.drives[6].enabled && (s.drives[3].enabled || s.drives[4].enabled || s.drives[5].enabled ||
        s.motion[3]==JointMotion::Locked || s.motion[4]==JointMotion::Locked || s.motion[5]==JointMotion::Locked))
    { error="SLERP requires unlocked angular axes and cannot combine with swing/twist drives."; return false; }
    error.clear(); return true;
}
bool ValidateJointSettings(const JointSettings2D& s,std::string& error)
{
    if(s.type>JointType2D::Rope || !Point(s.anchor) || !Point(s.connectedAnchor) || !Scalar(s.rotation) ||
        !Scalar(s.connectedRotation) || !Point(s.linearVelocity) || !Scalar(s.angularVelocity))
    { error="Invalid 2D joint type, bounded local frame or velocity."; return false; }
    if(!Scalar(s.distance) || s.distance<0.005f || !Scalar(s.minDistance) || s.minDistance<0.005f ||
        !Scalar(s.maxDistance) || s.maxDistance<s.minDistance || !Scalar(s.lowerLimit) || !Scalar(s.upperLimit) || s.lowerLimit>s.upperLimit ||
        !Scalar(s.motorSpeed) || !Nonnegative(s.maxMotorForce) || !Nonnegative(s.maxMotorTorque) ||
        !Nonnegative(s.maxSpringForce) || !Nonnegative(s.maxSpringTorque) || !Nonnegative(s.breakForce) || !Nonnegative(s.breakTorque) || !Scalar(s.target))
    { error="Invalid 2D joint distance, limit, motor, spring force or break threshold."; return false; }
    for(float value:{s.hertz,s.linearHertz,s.angularHertz,s.dampingRatio,s.linearDampingRatio,s.angularDampingRatio})
        if(!Scalar(value,1000) || value<0) { error="Joint frequency and damping ratio must be finite and in [0,1000]."; return false; }
    if(s.type==JointType2D::Revolute && (s.lowerLimit<-0.99f*pi || s.upperLimit>0.99f*pi))
    { error="2D revolute limits must lie in [-0.99*pi,0.99*pi]."; return false; }
    if(s.type==JointType2D::Rope && s.maxDistance<=0.005f)
    { error="Rope maximum distance must exceed the native 0.005-meter minimum."; return false; }
    if(s.type==JointType2D::Drag && s.linearHertz<=0)
    { error="Drag requires a positive linear spring frequency."; return false; }
    error.clear(); return true;
}
}
