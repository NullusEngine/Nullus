#include "PhysicsComponents.h"
#include <ECS/Serialization/ComponentCodec.h>
#include <cmath>

namespace NLS::Engine
{
namespace
{
using ECS::ComponentJson;
void Require(bool valid, const char* message)
{ if (!valid) throw std::invalid_argument(message); }
void Finite(float value) { Require(std::isfinite(value), "Nonfinite ECS physics value"); }
template<size_t N> void Finite(const std::array<float, N>& value)
{ for (float item : value) Finite(item); }
template<size_t N> void Positive(const std::array<float, N>& value)
{ for (float item : value) Require(std::isfinite(item) && item > 0, "ECS physics dimensions must be positive"); }
void Nonnegative(float value)
{ Require(std::isfinite(value) && value >= 0, "ECS physics coefficient must be nonnegative"); }
void Quaternion(const std::array<float, 4>& value)
{
    Finite(value);
    double length = 0;
    for (float item : value) length += double(item) * item;
    Require(length >= 1e-12, "Zero ECS physics quaternion");
}
uint32_t UInt(const ComponentJson& json)
{
    Require(json.is_number_integer() && (json.is_number_unsigned() || json.get<int64_t>() >= 0) &&
        json.get<uint64_t>() <= UINT32_MAX, "Invalid ECS physics unsigned integer");
    return json.get<uint32_t>();
}
PhysicsMotion Motion(const ComponentJson& json)
{
    const auto value = UInt(json);
    Require(value <= uint32_t(PhysicsMotion::Kinematic), "Invalid ECS physics motion type");
    return PhysicsMotion(value);
}
template<class T, class Encode, class Decode>
void Codec(ECS::World& world, const char* name, ECS::ComponentKind kind, Encode encode, Decode decode)
{
    const auto id = world.RegisterComponent<T>(name, kind).id;
    if (world.GetRegistry().GetCodec(id)) return;
    ECS::RegisterComponentCodec<T>(world.GetRegistry(),
        [encode](const T& value, const auto&) { ValidatePhysics(value); return encode(value); },
        [decode](T& value, const ComponentJson& json, const auto&) { decode(value, json); ValidatePhysics(value); });
}
}
void ValidatePhysics(const RigidBody3D& value)
{
    Require(value.motion <= PhysicsMotion::Kinematic && value.constraints <= 63, "Invalid ECS 3D body flags");
    Require(std::isfinite(value.mass) && value.mass > 0, "ECS body mass must be positive");
    Nonnegative(value.linearDamping); Nonnegative(value.angularDamping); Nonnegative(value.sleepThreshold);
    Finite(value.centerOfMass); Positive(value.inertiaTensor); Quaternion(value.massFrameRotation);
}
void ValidatePhysics(const RigidBody2D& value)
{
    Require(value.motion <= PhysicsMotion::Kinematic && value.constraints <= 7, "Invalid ECS 2D body flags");
    Require(std::isfinite(value.mass) && value.mass > 0, "ECS body mass must be positive");
    Nonnegative(value.linearDamping); Nonnegative(value.angularDamping); Finite(value.gravityScale);
}
void ValidatePhysics(const PhysicsVelocity3D& value) { Finite(value.linear); Finite(value.angular); }
void ValidatePhysics(const PhysicsVelocity2D& value) { Finite(value.linear); Finite(value.angular); }
void ValidatePhysics(const Collider3D& value)
{
    Require(value.shapes.size() <= 256, "ECS 3D collider exceeds 256 shapes");
    for (const auto& shape : value.shapes)
    {
        Require(shape.shape <= PhysicsShape3D::Cylinder, "Invalid ECS 3D collider kind");
        Positive(shape.halfExtents); Finite(shape.center); Quaternion(shape.rotation);
        Require(std::isfinite(shape.radius) && shape.radius > 0, "ECS collider radius must be positive");
        Nonnegative(shape.halfHeight); Nonnegative(shape.staticFriction); Nonnegative(shape.dynamicFriction);
        Require(std::isfinite(shape.restitution) && shape.restitution >= 0 && shape.restitution <= 1, "Invalid ECS restitution");
    }
}
void ValidatePhysics(const Collider2D& value)
{
    Require(value.shapes.size() <= 256, "ECS 2D collider exceeds 256 shapes");
    for (const auto& shape : value.shapes)
    {
        Require(shape.shape <= PhysicsShape2D::Segment, "Invalid ECS 2D collider kind");
        Positive(shape.halfExtents); Finite(shape.center); Finite(shape.rotation);
        Require(std::isfinite(shape.radius) && shape.radius > 0, "ECS collider radius must be positive");
        Nonnegative(shape.halfHeight); Nonnegative(shape.density); Nonnegative(shape.friction);
        Require(std::isfinite(shape.restitution) && shape.restitution >= 0 && shape.restitution <= 1, "Invalid ECS restitution");
        Require(shape.vertices.size() <= 8, "ECS inline 2D polygons support at most 8 vertices");
        if (shape.shape == PhysicsShape2D::Polygon) Require(shape.vertices.size() >= 3, "ECS polygon needs at least 3 vertices");
        if (shape.shape == PhysicsShape2D::Segment) Require(shape.vertices.size() == 2 && !shape.trigger, "ECS segment needs 2 vertices and cannot be a trigger");
        for (const auto& vertex : shape.vertices) Finite(vertex);
    }
}
void RegisterPhysicsComponents(ECS::World& world)
{
    constexpr auto Enabled = ECS::ComponentKind::Enableable;
    constexpr auto Data = ECS::ComponentKind::Data;
    Codec<RigidBody3D>(world, "Nullus.ECS.RigidBody3D", Enabled,
        [](const RigidBody3D& v) { return ComponentJson{{"motion", uint32_t(v.motion)}, {"mass", v.mass},
            {"linear_damping", v.linearDamping}, {"angular_damping", v.angularDamping}, {"gravity", v.useGravity},
            {"ccd", v.continuousCollision}, {"awake", v.startAwake}, {"constraints", v.constraints},
            {"auto_mass", v.autoMassProperties}, {"center_of_mass", v.centerOfMass}, {"inertia", v.inertiaTensor},
            {"mass_rotation", v.massFrameRotation}, {"sleep_threshold", v.sleepThreshold}}; },
        [](RigidBody3D& v, const ComponentJson& j) {
            v.motion = Motion(j.at("motion")); v.mass = j.at("mass").get<float>();
            v.linearDamping = j.at("linear_damping").get<float>(); v.angularDamping = j.at("angular_damping").get<float>();
            v.useGravity = j.at("gravity").get<bool>(); v.continuousCollision = j.at("ccd").get<bool>();
            v.startAwake = j.at("awake").get<bool>(); v.constraints = UInt(j.at("constraints"));
            v.autoMassProperties = j.at("auto_mass").get<bool>(); v.centerOfMass = j.at("center_of_mass").get<std::array<float, 3>>();
            v.inertiaTensor = j.at("inertia").get<std::array<float, 3>>(); v.massFrameRotation = j.at("mass_rotation").get<std::array<float, 4>>();
            v.sleepThreshold = j.at("sleep_threshold").get<float>(); });
    Codec<RigidBody2D>(world, "Nullus.ECS.RigidBody2D", Enabled,
        [](const RigidBody2D& v) { return ComponentJson{{"motion", uint32_t(v.motion)}, {"mass", v.mass},
            {"linear_damping", v.linearDamping}, {"angular_damping", v.angularDamping}, {"gravity_scale", v.gravityScale},
            {"auto_mass", v.autoMass}, {"sleep", v.allowSleep}, {"awake", v.startAwake}, {"bullet", v.bullet}, {"constraints", v.constraints}}; },
        [](RigidBody2D& v, const ComponentJson& j) {
            v.motion = Motion(j.at("motion")); v.mass = j.at("mass").get<float>();
            v.linearDamping = j.at("linear_damping").get<float>(); v.angularDamping = j.at("angular_damping").get<float>();
            v.gravityScale = j.at("gravity_scale").get<float>(); v.autoMass = j.at("auto_mass").get<bool>();
            v.allowSleep = j.at("sleep").get<bool>(); v.startAwake = j.at("awake").get<bool>();
            v.bullet = j.at("bullet").get<bool>(); v.constraints = UInt(j.at("constraints")); });
    Codec<PhysicsVelocity3D>(world, "Nullus.ECS.PhysicsVelocity3D", Data,
        [](const PhysicsVelocity3D& v) { return ComponentJson{{"linear", v.linear}, {"angular", v.angular}}; },
        [](PhysicsVelocity3D& v, const ComponentJson& j) { v.linear = j.at("linear").get<std::array<float, 3>>(); v.angular = j.at("angular").get<std::array<float, 3>>(); });
    Codec<PhysicsVelocity2D>(world, "Nullus.ECS.PhysicsVelocity2D", Data,
        [](const PhysicsVelocity2D& v) { return ComponentJson{{"linear", v.linear}, {"angular", v.angular}}; },
        [](PhysicsVelocity2D& v, const ComponentJson& j) { v.linear = j.at("linear").get<std::array<float, 2>>(); v.angular = j.at("angular").get<float>(); });
    Codec<Collider3D>(world, "Nullus.ECS.Collider3D", Enabled,
        [](const Collider3D& v) {
            auto json = ComponentJson::array();
            for (const auto& s : v.shapes) json.push_back({{"shape", uint32_t(s.shape)}, {"half_extents", s.halfExtents},
                {"center", s.center}, {"rotation", s.rotation}, {"radius", s.radius}, {"half_height", s.halfHeight},
                {"static_friction", s.staticFriction}, {"dynamic_friction", s.dynamicFriction}, {"restitution", s.restitution},
                {"layers", s.layers}, {"mask", s.collisionMask}, {"trigger", s.trigger}});
            return ComponentJson{{"shapes", std::move(json)}}; },
        [](Collider3D& v, const ComponentJson& j) {
            const auto& shapes = j.at("shapes"); Require(shapes.is_array() && shapes.size() <= 256, "Invalid ECS collider shapes");
            v.shapes.clear();
            for (const auto& s : shapes) {
                const auto kind = UInt(s.at("shape")); Require(kind <= 3, "Invalid ECS 3D shape");
                ColliderShape3D value; value.shape = PhysicsShape3D(kind);
                value.halfExtents = s.at("half_extents").get<std::array<float, 3>>(); value.center = s.at("center").get<std::array<float, 3>>();
                value.rotation = s.at("rotation").get<std::array<float, 4>>(); value.radius = s.at("radius").get<float>();
                value.halfHeight = s.at("half_height").get<float>(); value.staticFriction = s.at("static_friction").get<float>();
                value.dynamicFriction = s.at("dynamic_friction").get<float>(); value.restitution = s.at("restitution").get<float>();
                value.layers = UInt(s.at("layers")); value.collisionMask = UInt(s.at("mask")); value.trigger = s.at("trigger").get<bool>();
                v.shapes.push_back(std::move(value));
            } });
    Codec<Collider2D>(world, "Nullus.ECS.Collider2D", Enabled,
        [](const Collider2D& v) {
            auto json = ComponentJson::array();
            for (const auto& s : v.shapes) json.push_back({{"shape", uint32_t(s.shape)}, {"half_extents", s.halfExtents},
                {"center", s.center}, {"rotation", s.rotation}, {"radius", s.radius}, {"half_height", s.halfHeight},
                {"density", s.density}, {"friction", s.friction}, {"restitution", s.restitution}, {"layers", s.layers},
                {"mask", s.collisionMask}, {"trigger", s.trigger}, {"vertices", s.vertices}});
            return ComponentJson{{"shapes", std::move(json)}}; },
        [](Collider2D& v, const ComponentJson& j) {
            const auto& shapes = j.at("shapes"); Require(shapes.is_array() && shapes.size() <= 256, "Invalid ECS collider shapes");
            v.shapes.clear();
            for (const auto& s : shapes) {
                const auto kind = UInt(s.at("shape")); Require(kind <= 4, "Invalid ECS 2D shape");
                ColliderShape2D value; value.shape = PhysicsShape2D(kind);
                value.halfExtents = s.at("half_extents").get<std::array<float, 2>>(); value.center = s.at("center").get<std::array<float, 2>>();
                value.rotation = s.at("rotation").get<float>(); value.radius = s.at("radius").get<float>(); value.halfHeight = s.at("half_height").get<float>();
                value.density = s.at("density").get<float>(); value.friction = s.at("friction").get<float>(); value.restitution = s.at("restitution").get<float>();
                value.layers = UInt(s.at("layers")); value.collisionMask = UInt(s.at("mask")); value.trigger = s.at("trigger").get<bool>();
                const auto& vertices = s.at("vertices"); Require(vertices.is_array() && vertices.size() <= 8, "Invalid ECS polygon size");
                value.vertices = vertices.get<std::vector<std::array<float, 2>>>(); v.shapes.push_back(std::move(value));
            } });
}
}
