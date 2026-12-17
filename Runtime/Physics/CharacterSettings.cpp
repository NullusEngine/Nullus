#include "CharacterSettings.h"
#include <cmath>
namespace NLS::Physics
{
bool ValidateCharacterSettings(const CharacterSettings& s,std::string& error)
{
    if(!std::isfinite(s.radius) || s.radius<0.01f || s.radius>1000 || !std::isfinite(s.height) || s.height<2*s.radius+0.01f || s.height>10000 ||
        !std::isfinite(s.contactOffset) || s.contactOffset<0.001f || s.contactOffset>s.radius ||
        !std::isfinite(s.stepOffset) || s.stepOffset<0 || s.stepOffset>s.height ||
        !std::isfinite(s.maxSlopeDegrees) || s.maxSlopeDegrees<0 || s.maxSlopeDegrees>89 ||
        !std::isfinite(s.groundSnapDistance) || s.groundSnapDistance<0 || s.groundSnapDistance>10 ||
        !std::isfinite(s.gravityScale) || s.gravityScale<0 || s.gravityScale>100 ||
        !std::isfinite(s.maxFallSpeed) || s.maxFallSpeed<=0 || s.maxFallSpeed>1000 ||
        !std::isfinite(s.jumpSpeed) || s.jumpSpeed<0 || s.jumpSpeed>1000 ||
        !std::isfinite(s.maxSpeed) || s.maxSpeed<=0 || s.maxSpeed>1000 ||
        !std::isfinite(s.pushForce) || s.pushForce<0 || s.pushForce>1e8f)
    { error="Invalid capsule dimensions, contact/step/slope settings, ground snap, gravity, speed or push force."; return false; }
    error.clear(); return true;
}
}
