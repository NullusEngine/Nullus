#pragma once
#include "Geometry2D.h"

namespace NLS::Physics
{
inline constexpr size_t MaxCompositeInputVertices2D=16384;
inline constexpr size_t MaxCompositeOutputShapes2D=4096;
inline constexpr double CompositeGrid2D=0.0001; // meters

struct CompositePolygon2D
{
    std::vector<Maths::Vector2> outer;
    std::vector<std::vector<Maths::Vector2>> holes;
};

// Union of filled polygons, each with strictly contained, disjoint holes.
// Rings are simple and accept either winding. No repeated closing vertex.
// Output is deterministic for reordered polygons/rings. Failures retain output.
// Quantization uses a 0.1 mm grid; slivers unsupported by Box2D are rejected.
NLS_PHYSICS_API bool BuildComposite2D(std::span<const CompositePolygon2D> polygons,
    const ShapeSettings2D& settings,std::vector<PhysicsShapeDescription2D>& output,std::string& error,
    size_t maximumShapes=MaxCompoundShapes2D);
}
