#pragma once
#include "PhysicsDef.h"
#include <Math/Vector2.h>
#include <cstdint>
#include <string>

namespace NLS::Physics
{
struct OneWaySurface2D
{
    bool enabled=false;
    Maths::Vector2 normal{0,1}; // shape-local direction toward the supported side
    float margin=0.05f,minimumNormalDot=0.1f;
    bool operator==(const OneWaySurface2D&) const = default;
};
struct OneWayDiagnostics2D
{
    uint64_t preSolveCalls=0,preContinuousCalls=0,rejectedContacts=0,rejectedContinuous=0;
    uint32_t surfaceCount=0,recyclingDisabledBodies=0;
};
NLS_PHYSICS_API bool ValidateOneWaySurface(const OneWaySurface2D& settings,std::string& error);
}
