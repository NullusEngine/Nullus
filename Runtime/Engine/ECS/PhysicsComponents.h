#pragma once
#include "EngineDef.h"
#include <ECS/Core/World.h>
#include <array>
#include <vector>

namespace NLS::Engine
{
class BakingPipeline;
enum class PhysicsMotion : uint8_t { Static, Dynamic, Kinematic };
enum class PhysicsShape3D : uint8_t { Box, Sphere, Capsule, Cylinder };
enum class PhysicsShape2D : uint8_t { Box, Circle, Capsule, Polygon, Segment };

// Portable configuration. Runtime backend handles belong to PhysicsWorldBridge.
struct RigidBody3D
{
    PhysicsMotion motion = PhysicsMotion::Dynamic;
    float mass = 1, linearDamping = 0, angularDamping = 0.05f, sleepThreshold = 0.005f;
    bool useGravity = true, continuousCollision = false, startAwake = true, autoMassProperties = true;
    uint32_t constraints = 0;
    std::array<float, 3> centerOfMass{}, inertiaTensor{1, 1, 1};
    std::array<float, 4> massFrameRotation{0, 0, 0, 1};
    bool operator==(const RigidBody3D&) const = default;
};
struct RigidBody2D
{
    PhysicsMotion motion = PhysicsMotion::Dynamic;
    float mass = 1, linearDamping = 0, angularDamping = 0, gravityScale = 1;
    bool autoMass = true, allowSleep = true, startAwake = true, bullet = false;
    uint32_t constraints = 0; // Position X, Position Y, Rotation Z.
    bool operator==(const RigidBody2D&) const = default;
};
struct PhysicsVelocity3D
{
    std::array<float, 3> linear{}, angular{};
    bool operator==(const PhysicsVelocity3D&) const = default;
};
struct PhysicsVelocity2D
{
    std::array<float, 2> linear{};
    float angular = 0;
    bool operator==(const PhysicsVelocity2D&) const = default;
};
struct ColliderShape3D
{
    PhysicsShape3D shape = PhysicsShape3D::Box;
    std::array<float, 3> halfExtents{0.5f, 0.5f, 0.5f}, center{};
    std::array<float, 4> rotation{0, 0, 0, 1};
    float radius = 0.5f, halfHeight = 0.5f;
    float staticFriction = 0.5f, dynamicFriction = 0.5f, restitution = 0.5f;
    uint32_t layers = 1, collisionMask = ~0u;
    bool trigger = false;
    bool operator==(const ColliderShape3D&) const = default;
};
struct ColliderShape2D
{
    PhysicsShape2D shape = PhysicsShape2D::Box;
    std::array<float, 2> halfExtents{0.5f, 0.5f}, center{};
    float rotation = 0, radius = 0.5f, halfHeight = 0.5f;
    float density = 1, friction = 0.5f, restitution = 0;
    uint32_t layers = 1, collisionMask = ~0u;
    bool trigger = false;
    std::vector<std::array<float, 2>> vertices;
    bool operator==(const ColliderShape2D&) const = default;
};
struct Collider3D
{
    std::vector<ColliderShape3D> shapes{ColliderShape3D{}};
    bool operator==(const Collider3D&) const = default;
};
struct Collider2D
{
    std::vector<ColliderShape2D> shapes{ColliderShape2D{}};
    bool operator==(const Collider2D&) const = default;
};
NLS_ENGINE_API void RegisterPhysicsComponents(ECS::World& world);
NLS_ENGINE_API void RegisterPhysicsBakers(BakingPipeline& pipeline);
NLS_ENGINE_API void ValidatePhysics(const RigidBody3D& value);
NLS_ENGINE_API void ValidatePhysics(const RigidBody2D& value);
NLS_ENGINE_API void ValidatePhysics(const PhysicsVelocity3D& value);
NLS_ENGINE_API void ValidatePhysics(const PhysicsVelocity2D& value);
NLS_ENGINE_API void ValidatePhysics(const Collider3D& value);
NLS_ENGINE_API void ValidatePhysics(const Collider2D& value);
}
