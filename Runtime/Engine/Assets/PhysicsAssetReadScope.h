#pragma once
#include "EngineDef.h"
namespace NLS::Engine
{
// One immutable runtime manifest per scene synchronization, shared by nested reads.
// A newly published manifest takes effect after the outermost batch ends.
class NLS_ENGINE_API PhysicsAssetReadScope final
{
public:
    PhysicsAssetReadScope();
    ~PhysicsAssetReadScope();
    PhysicsAssetReadScope(const PhysicsAssetReadScope&)=delete;
    PhysicsAssetReadScope& operator=(const PhysicsAssetReadScope&)=delete;
};
}
