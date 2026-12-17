#pragma once
#include "PhysicsCollider2DComponent.h"

namespace NLS::Engine
{
// The retained view supplies the committed snapshot and filters. These adapters
// query one real collider part at a time and never synchronize the scene.
inline Physics::ShapeQueryBufferResult SweepPart(const PhysicsCollider2DComponent& collider,
    const Physics::PhysicsWorld2D::ReadAccess& read,size_t part,Maths::Vector2 direction,float distance,
    std::span<Physics::ShapeQueryHit2D> output)
{
    const auto& shapes=collider.GetShapeHandles();
    if(part>=shapes.size()) return {{},Physics::ShapeQueryStatus::InvalidShape};
    Maths::Vector2 position; float rotation;
    if(!read.GetShapeWorldPose(shapes[part],position,rotation)) return {{},Physics::ShapeQueryStatus::InvalidShape};
    Physics::QueryGeometry2D geometry; geometry.type=Physics::QueryGeometryType2D::Shape; geometry.shape=shapes[part];
    return read.SweepShapeNonAlloc(geometry,position,rotation,direction,distance,output);
}
inline Physics::ShapeQueryBufferResult OverlapPart(const PhysicsCollider2DComponent& collider,
    const Physics::PhysicsWorld2D::ReadAccess& read,size_t part,std::span<Physics::ShapeQueryHit2D> output)
{
    const auto& shapes=collider.GetShapeHandles();
    if(part>=shapes.size()) return {{},Physics::ShapeQueryStatus::InvalidShape};
    Maths::Vector2 position; float rotation;
    if(!read.GetShapeWorldPose(shapes[part],position,rotation)) return {{},Physics::ShapeQueryStatus::InvalidShape};
    Physics::QueryGeometry2D geometry; geometry.type=Physics::QueryGeometryType2D::Shape; geometry.shape=shapes[part];
    return read.OverlapShapeNonAlloc(geometry,position,rotation,output);
}
}
