#pragma once
#include "PhysicsDef.h"
#include <Math/Vector2.h>
#include <Math/Vector3.h>
#include <compare>
#include <cstdint>
#include <string>

namespace NLS::Physics
{
struct CharacterHandle
{
    uint64_t world=0; uint32_t index=~0u,generation=0;
    bool IsValid() const { return world && index!=~0u && generation; }
    auto operator<=>(const CharacterHandle&) const = default;
};
struct CharacterHandle2D
{
    uint64_t world=0; uint32_t index=~0u,generation=0;
    bool IsValid() const { return world && index!=~0u && generation; }
    auto operator<=>(const CharacterHandle2D&) const = default;
};
struct CharacterSettings
{
    float radius=0.35f,height=1.8f,contactOffset=0.05f;
    float stepOffset=0.3f,maxSlopeDegrees=45,groundSnapDistance=0.15f;
    float gravityScale=1,maxFallSpeed=55,jumpSpeed=5,maxSpeed=30,pushForce=50;
    uint32_t layers=1,collisionMask=~0u;
    uint64_t owner=0;
    bool inheritPlatformMotion=true;
    bool operator==(const CharacterSettings&) const = default;
};
template<class Handle,class Body,class Shape,class Vector>
struct CharacterStateSnapshot
{
    Handle character;
    Body body,groundBody;
    Shape shape,groundShape;
    Vector position,velocity,groundPoint,groundNormal; // position is the foot
    uint64_t owner=0,stepIndex=0,poseRevision=1;
    bool grounded=false,blockedSides=false,hitCeiling=false,hasGroundData=false;
    bool lastMoveValid=true,hitsTruncated=false;
};
template<class Handle,class Body,class Shape,class Vector>
struct CharacterHitSnapshot
{
    Handle character;
    Body other;
    Shape shape;
    uint64_t owner=0,otherOwner=0,stepIndex=0;
    uint32_t subShapeId=0;
    Vector position,normal;
    bool hasPointAndNormal=false;
};
NLS_PHYSICS_API bool ValidateCharacterSettings(const CharacterSettings& settings,std::string& error);
}
