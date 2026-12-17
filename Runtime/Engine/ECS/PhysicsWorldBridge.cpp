#include "PhysicsWorldBridge.h"
#include "TransformHierarchy.h"
#include <Engine/SceneSystem/Scene.h>
#include <Engine/SceneSystem/ScenePhysicsCollision.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <thread>

namespace NLS::Engine
{
namespace
{
using ECS::Entity;
using Maths::Vector2;
using Maths::Vector3;
using Maths::Quaternion;
using Maths::Matrix4;
Vector3 V3(const std::array<float, 3>& v) { return {v[0], v[1], v[2]}; }
Vector2 V2(const std::array<float, 2>& v) { return {v[0], v[1]}; }
std::array<float, 3> Array(Vector3 v) { return {v.x, v.y, v.z}; }
std::array<float, 2> Array(Vector2 v) { return {v.x, v.y}; }
std::array<float, 4> Array(Quaternion q) { return {q.x, q.y, q.z, q.w}; }
Quaternion Q(const std::array<float, 4>& values)
{
    double length = 0;
    for (float v : values) { if (!std::isfinite(v)) throw std::invalid_argument("Nonfinite physics quaternion"); length += double(v) * v; }
    if (length < 1e-12) throw std::invalid_argument("Zero physics quaternion");
    const float inverse = float(1 / std::sqrt(length));
    return {values[0] * inverse, values[1] * inverse, values[2] * inverse, values[3] * inverse};
}
bool Near(float a, float b) { return std::abs(a - b) <= 1e-5f * (1 + std::max(std::abs(a), std::abs(b))); }
template<size_t N> bool Near(const std::array<float, N>& a, const std::array<float, N>& b)
{ for (size_t i = 0; i < N; ++i) if (!Near(a[i], b[i])) return false; return true; }
template<size_t N> bool Finite(const std::array<float, N>& values)
{ return std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); }); }
struct Pose
{
    Vector3 position, scale{1, 1, 1};
    Quaternion rotation;
};
Matrix4 Matrix(const WorldTransform& value)
{ Matrix4 result; std::copy(value.matrix.begin(), value.matrix.end(), result.data); return result; }
Pose Decompose(const Matrix4& matrix)
{
    for (float value : matrix.data) if (!std::isfinite(value)) throw std::invalid_argument("Nonfinite physics transform");
    Pose result; result.position = {matrix.data[3], matrix.data[7], matrix.data[11]};
    auto rotation = Matrix4::Identity;
    float lengths[3]{};
    for (size_t col = 0; col < 3; ++col)
    {
        for (size_t row = 0; row < 3; ++row) lengths[col] += matrix.data[row * 4 + col] * matrix.data[row * 4 + col];
        lengths[col] = std::sqrt(lengths[col]);
        if (lengths[col] < 1e-6f) throw std::invalid_argument("Singular ECS physics scale");
        for (size_t row = 0; row < 3; ++row) rotation.data[row * 4 + col] = matrix.data[row * 4 + col] / lengths[col];
    }
    for (size_t a = 0; a < 3; ++a) for (size_t b = a + 1; b < 3; ++b)
    {
        float dot = 0;
        for (size_t row = 0; row < 3; ++row) dot += rotation.data[row * 4 + a] * rotation.data[row * 4 + b];
        if (std::abs(dot) > 1e-4f) throw std::invalid_argument("Sheared ECS physics transforms are unsupported");
    }
    const auto* m = rotation.data;
    const float determinant = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]);
    if (determinant < 0) throw std::invalid_argument("Reflected ECS physics transforms are unsupported");
    result.scale = {lengths[0], lengths[1], lengths[2]}; result.rotation = Q(Array(Quaternion(rotation)));
    return result;
}
float Angle(const Quaternion& rotation)
{
    if (std::abs(rotation.x) > 1e-4f || std::abs(rotation.y) > 1e-4f)
        throw std::invalid_argument("2D physics requires rotation in the XY plane");
    return 2 * std::atan2(rotation.z, rotation.w);
}
Quaternion Planar(float angle) { return {0, 0, std::sin(angle * 0.5f), std::cos(angle * 0.5f)}; }
struct Shape3
{
    Entity source;
    ColliderShape3D original, value;
    bool Same(const Shape3& other) const
    {
        return source == other.source && original == other.original && Near(value.center, other.value.center) &&
            Near(value.rotation, other.value.rotation) && Near(value.halfExtents, other.value.halfExtents) &&
            Near(value.radius, other.value.radius) && Near(value.halfHeight, other.value.halfHeight);
    }
};
struct Shape2
{
    Entity source;
    ColliderShape2D original, value;
    bool Same(const Shape2& other) const
    {
        if (source != other.source || original != other.original || !Near(value.center, other.value.center) ||
            !Near(value.rotation, other.value.rotation) || !Near(value.halfExtents, other.value.halfExtents) ||
            !Near(value.radius, other.value.radius) || !Near(value.halfHeight, other.value.halfHeight) || value.vertices.size() != other.value.vertices.size()) return false;
        for (size_t i = 0; i < value.vertices.size(); ++i) if (!Near(value.vertices[i], other.value.vertices[i])) return false;
        return true;
    }
};
template<class Shape> bool Same(const std::vector<Shape>& a, const std::vector<Shape>& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) if (!a[i].Same(b[i])) return false;
    return true;
}
template<class Body, class Velocity, class Shape> struct Desired
{
    Entity entity;
    Body settings;
    Velocity velocity;
    bool hasVelocity = false;
    Pose pose;
    std::vector<Shape> shapes;
};
using Desired3 = Desired<RigidBody3D, PhysicsVelocity3D, Shape3>;
using Desired2 = Desired<RigidBody2D, PhysicsVelocity2D, Shape2>;
template<class D, class World, class Handle, class ShapeHandle> struct Entry
{
    D source;
    std::shared_ptr<World> world;
    Handle body;
    std::vector<ShapeHandle> shapes;
    bool awake = false;
};
using Entry3 = Entry<Desired3, Physics::PhysicsWorld, Physics::BodyHandle, Physics::ShapeHandle>;
using Entry2 = Entry<Desired2, Physics::PhysicsWorld2D, Physics::BodyHandle2D, Physics::ShapeHandle2D>;
template<class T> using EntityMap = std::unordered_map<Entity, T, ECS::EntityHash>;
template<class Handle> struct HandleHash
{
    size_t operator()(Handle handle) const noexcept
    { return std::hash<uint64_t>{}(handle.world) ^ std::hash<uint64_t>{}((uint64_t(handle.index) << 32) | handle.generation); }
};
template<class E> struct ContactIndex
{
    using BodyHandle = decltype(std::declval<E>().body);
    using ShapeHandle = typename decltype(std::declval<E>().shapes)::value_type;
    std::unordered_map<BodyHandle, Entity, HandleHash<BodyHandle>> bodies;
    std::unordered_map<ShapeHandle, Entity, HandleHash<ShapeHandle>> colliders;
    ContactIndex(const EntityMap<E>& entries, const std::vector<E>& retired)
    {
        const auto insert = [&](const E& entry) {
            bodies.emplace(entry.body, entry.source.entity);
            for (size_t i = 0; i < entry.shapes.size(); ++i) colliders.emplace(entry.shapes[i], entry.source.shapes[i].source);
        };
        for (const auto& entry : retired) insert(entry);
        for (const auto& [entity, entry] : entries) insert(entry);
    }
    Entity Body(BodyHandle handle) const
    { const auto found = bodies.find(handle); return found == bodies.end() ? Entity{} : found->second; }
    Entity Collider(ShapeHandle handle) const
    { const auto found = colliders.find(handle); return found == colliders.end() ? Entity{} : found->second; }
};
bool EntityOrder(Entity a, Entity b)
{ return std::tie(a.world, a.index, a.generation) < std::tie(b.world, b.index, b.generation); }
Physics::BodySettings Settings(const Desired3& d)
{
    const auto& s = d.settings; Physics::BodySettings value;
    value.position = d.pose.position; value.rotation = d.pose.rotation;
    value.dynamic = s.motion != PhysicsMotion::Static; value.kinematic = s.motion == PhysicsMotion::Kinematic;
    value.mass = s.mass; value.useGravity = s.useGravity; value.continuousCollision = s.continuousCollision;
    value.linearDamping = s.linearDamping; value.angularDamping = s.angularDamping; value.startAwake = s.startAwake;
    value.lockPositionX = s.constraints & 1; value.lockPositionY = s.constraints & 2; value.lockPositionZ = s.constraints & 4;
    value.lockRotationX = s.constraints & 8; value.lockRotationY = s.constraints & 16; value.lockRotationZ = s.constraints & 32;
    value.autoMassProperties = s.autoMassProperties; value.centerOfMass = V3(s.centerOfMass);
    value.inertiaTensor = V3(s.inertiaTensor); value.massFrameRotation = Q(s.massFrameRotation); value.sleepThreshold = s.sleepThreshold;
    if (s.motion == PhysicsMotion::Dynamic) { value.velocity = V3(d.velocity.linear); value.angularVelocity = V3(d.velocity.angular); }
    return value;
}
Physics::BodySettings2D Settings(const Desired2& d)
{
    const auto& s = d.settings; Physics::BodySettings2D value;
    value.type = Physics::BodyType2D(s.motion); value.position = {d.pose.position.x, d.pose.position.y}; value.rotation = Angle(d.pose.rotation);
    value.mass = s.mass; value.autoMass = s.autoMass; value.gravityScale = s.gravityScale;
    value.linearDamping = s.linearDamping; value.angularDamping = s.angularDamping;
    value.allowSleep = s.allowSleep; value.startAwake = s.startAwake;
    value.bullet = s.bullet; value.lockPositionX = s.constraints & 1; value.lockPositionY = s.constraints & 2; value.lockRotation = s.constraints & 4;
    if (s.motion == PhysicsMotion::Dynamic) { value.velocity = V2(d.velocity.linear); value.angularVelocity = d.velocity.angular; }
    return value;
}
Physics::ShapeHandle Attach(Physics::PhysicsWorld& world, Physics::BodyHandle body, const ColliderShape3D& s, uint32_t index)
{
    Physics::ShapeSettings settings; settings.localPosition = V3(s.center); settings.localRotation = Q(s.rotation);
    settings.layer = s.layers; settings.collisionMask = s.collisionMask; settings.trigger = s.trigger; settings.subShapeId = index;
    settings.staticFriction = s.staticFriction; settings.dynamicFriction = s.dynamicFriction; settings.restitution = s.restitution;
    switch (s.shape)
    {
    case PhysicsShape3D::Box: return world.AttachBox(body, V3(s.halfExtents), settings);
    case PhysicsShape3D::Sphere: return world.AttachSphere(body, s.radius, settings);
    case PhysicsShape3D::Capsule:
        settings.localRotation = settings.localRotation * Quaternion{0, 0, 0.70710678f, 0.70710678f};
        return world.AttachCapsule(body, s.radius, s.halfHeight, settings);
    case PhysicsShape3D::Cylinder: return world.AttachCylinder(body, s.radius, s.halfHeight, settings);
    }
    return {};
}
Physics::ShapeHandle2D Attach(Physics::PhysicsWorld2D& world, Physics::BodyHandle2D body, const ColliderShape2D& s, uint32_t index)
{
    Physics::ShapeSettings2D settings; settings.offset = V2(s.center); settings.rotation = s.rotation;
    settings.layers = s.layers; settings.collisionMask = s.collisionMask; settings.trigger = s.trigger; settings.subShapeId = index;
    settings.density = s.density; settings.friction = s.friction; settings.restitution = s.restitution;
    switch (s.shape)
    {
    case PhysicsShape2D::Box: return world.AddBox(body, V2(s.halfExtents), settings);
    case PhysicsShape2D::Circle: return world.AddCircle(body, s.radius, settings);
    case PhysicsShape2D::Capsule: return world.AddCapsule(body, s.radius, s.halfHeight, settings);
    case PhysicsShape2D::Polygon: {
        std::vector<Vector2> vertices; for (const auto& v : s.vertices) vertices.push_back(V2(v));
        return world.AddConvexPolygon(body, vertices, settings); }
    case PhysicsShape2D::Segment: return world.AddSegment(body, V2(s.vertices[0]), V2(s.vertices[1]), settings);
    }
    return {};
}
}

struct PhysicsWorldBridge::Impl
{
    ECS::World& world;
    explicit Impl(ECS::World& value) : world(value) {}
    std::thread::id owner = std::this_thread::get_id();
    InstanceID sceneId = InstanceID_None;
    uint64_t listener3D = 0, listener2D = 0;
    std::shared_ptr<ScenePhysicsEvents> hub;
    TransformHierarchySystem transforms;
    EntityMap<Entry3> spatial;
    EntityMap<Entry2> planar;
    std::vector<Entry3> retired3D;
    std::vector<Entry2> retired2D;
    std::vector<Physics::ContactEvent> contacts3D;
    std::vector<Physics::ContactEvent2D> contacts2D;
    std::vector<std::string> diagnostics;
    void Check() const
    {
        if (std::this_thread::get_id() != owner) throw std::logic_error("ECS physics bridge requires its owner thread");
        (void)world.GetChangeToken();
    }
    class Scene* Scene() const
    { return hub && hub->closed ? nullptr : dynamic_cast<class Scene*>(Object::IDToPointerNoThreadCheck(sceneId)); }
    template<class E> void Remove(E& entry)
    {
        if (const auto* scene = Scene(); scene && (scene->IsPhysicsMutationDeferred() || scene->IsPhysicsSynchronizing()))
            const_cast<class Scene*>(scene)->QueuePhysicsRemoval(entry.world, entry.body);
        else entry.world->Remove(entry.body);
    }
    template<class Body> std::optional<Entity> Owner(Entity collider) const
    {
        auto entity = collider;
        while (world.IsAlive(entity))
        {
            if (world.HasComponent<Body>(entity)) return world.IsEnabled<Body>(entity) ? std::optional(entity) : std::nullopt;
            const auto* parent = world.TryGetComponent<Parent>(entity);
            if (!parent || !world.IsAlive(parent->entity)) break;
            entity = parent->entity;
        }
        return collider; // A collider with no rigidbody ancestor owns a static actor.
    }
    template<class D, class Body, class Velocity> D DesiredBody(Entity entity)
    {
        D value; value.entity = entity;
        if (!world.HasComponent<LocalTransform>(entity)) throw std::invalid_argument("ECS physics body requires LocalTransform");
        if (const auto* data = world.TryGetComponent<Body>(entity)) value.settings = *data;
        else value.settings.motion = PhysicsMotion::Static;
        ValidatePhysics(value.settings);
        if (const auto* velocity = world.TryGetComponent<Velocity>(entity))
        { ValidatePhysics(*velocity); value.velocity = *velocity; value.hasVelocity = true; }
        value.pose = Decompose(Matrix(world.ReadComponent<WorldTransform>(entity)));
        if (world.HasComponent<RigidBody3D>(entity) && world.IsEnabled<RigidBody3D>(entity) &&
            world.HasComponent<RigidBody2D>(entity) && world.IsEnabled<RigidBody2D>(entity))
            throw std::invalid_argument("One ECS entity cannot have both 3D and 2D rigidbody authority");
        // A dynamic child needs an invertible uniform parent basis so converting
        // a simulated world rotation back to local TRS does not introduce shear.
        if (value.settings.motion == PhysicsMotion::Dynamic)
            if (const auto* link = world.TryGetComponent<Parent>(entity); link && world.IsAlive(link->entity))
            {
                const auto parent = Decompose(Matrix(world.ReadComponent<WorldTransform>(link->entity)));
                if (!Near(parent.scale.x, parent.scale.y) || !Near(parent.scale.x, parent.scale.z))
                    throw std::invalid_argument("Dynamic ECS bodies require uniform parent scale");
            }
        return value;
    }
    void Error(Entity entity, const std::exception& error)
    { diagnostics.push_back("Entity " + std::to_string(entity.index) + ": " + error.what()); }
    template<class D, class Body, class Velocity, class Collider, class Shape> EntityMap<D> Collect()
    {
        EntityMap<D> result;
        std::vector<Entity> bodies, colliders;
        world.Query<ECS::Read<Body>>().Each([&](Entity entity, const Body&) { bodies.push_back(entity); });
        world.Query<ECS::Read<Collider>>().Each([&](Entity entity, const Collider&) { colliders.push_back(entity); });
        // Resolve ancestors and optional components only after query leases end.
        // Each query declares precisely the storage it borrows.
        for (const auto entity : bodies)
        {
            try {
                result.emplace(entity, DesiredBody<D, Body, Velocity>(entity));
            }
            catch (const std::exception& error) { Error(entity, error); }
        }
        for (const auto entity : colliders)
        {
            try
            {
                const auto& collider = world.ReadComponent<Collider>(entity);
                const auto* matrix = world.TryGetComponent<WorldTransform>(entity);
                ValidatePhysics(collider);
                if (!matrix || !world.HasComponent<LocalTransform>(entity)) throw std::invalid_argument("ECS collider requires LocalTransform");
                const auto owner = Owner<Body>(entity);
                if (!owner) continue;
                auto found = result.find(*owner);
                if (found == result.end()) found = result.emplace(*owner, DesiredBody<D, Body, Velocity>(*owner)).first;
                auto& body = found->second;
                const auto inverse = Quaternion::Inverse(body.pose.rotation);
                std::vector<Shape> shapes;
                for (const auto& original : collider.shapes)
                {
                    Shape value; value.source = entity; value.original = original; value.value = original;
                    if constexpr (std::is_same_v<Shape, Shape3>)
                    {
                        const auto shapePose = Decompose(Matrix(*matrix) * Matrix4::Translation(V3(original.center)) * Matrix4::Rotation(Q(original.rotation)));
                        value.value.center = Array(Quaternion::RotatePoint(shapePose.position - body.pose.position, inverse));
                        value.value.rotation = Array(Q(Array(inverse * shapePose.rotation)));
                        const std::array scale{shapePose.scale.x, shapePose.scale.y, shapePose.scale.z};
                        for (size_t i = 0; i < 3; ++i) value.value.halfExtents[i] *= scale[i];
                        value.value.radius *= original.shape == PhysicsShape3D::Sphere ?
                            std::max({shapePose.scale.x, shapePose.scale.y, shapePose.scale.z}) : std::max(shapePose.scale.x, shapePose.scale.z);
                        value.value.halfHeight *= shapePose.scale.y;
                    }
                    else
                    {
                        const auto shapePose = Decompose(Matrix(*matrix) * Matrix4::Translation({original.center[0], original.center[1], 0}) * Matrix4::Rotation(Planar(original.rotation)));
                        const auto center = Quaternion::RotatePoint(shapePose.position - body.pose.position, inverse);
                        value.value.center = {center.x, center.y};
                        value.value.rotation = Angle(Q(Array(inverse * shapePose.rotation)));
                        value.value.halfExtents[0] *= shapePose.scale.x; value.value.halfExtents[1] *= shapePose.scale.y;
                        value.value.radius *= std::max(shapePose.scale.x, shapePose.scale.y); value.value.halfHeight *= shapePose.scale.y;
                        for (auto& vertex : value.value.vertices) { vertex[0] *= shapePose.scale.x; vertex[1] *= shapePose.scale.y; }
                        (void)Angle(body.pose.rotation);
                    }
                    shapes.push_back(std::move(value));
                }
                if (body.shapes.size() + shapes.size() > 256) throw std::invalid_argument("Compound ECS body exceeds 256 shapes");
                body.shapes.insert(body.shapes.end(), std::make_move_iterator(shapes.begin()), std::make_move_iterator(shapes.end()));
            }
            catch (const std::exception& error) { Error(entity, error); }
        }
        for (auto& [entity, body] : result)
            std::stable_sort(body.shapes.begin(), body.shapes.end(), [](const auto& a, const auto& b) { return EntityOrder(a.source, b.source); });
        return result;
    }
    template<class E, class D> void Synchronize(EntityMap<E>& entries, EntityMap<D> desired, std::vector<E>& retired)
    {
        auto* scene = Scene();
        std::erase_if(entries, [&](auto& pair) {
            if (desired.contains(pair.first)) return false;
            retired.push_back(pair.second); Remove(retired.back()); return true;
        });
        std::vector<Entity> order; for (const auto& [entity, value] : desired) order.push_back(entity);
        std::sort(order.begin(), order.end(), EntityOrder);
        for (Entity entity : order)
        {
            auto& source = desired.at(entity);
            try
            {
                auto found = entries.find(entity);
                bool recreate = found == entries.end() || !found->second.world->IsValid(found->second.body) ||
                    !Same(found->second.source.shapes, source.shapes);
                if (found != entries.end())
                {
                    recreate |= (found->second.source.settings.motion == PhysicsMotion::Static) != (source.settings.motion == PhysicsMotion::Static);
                    if constexpr (std::is_same_v<E, Entry3>) recreate |= found->second.world != scene->PeekPhysicsWorld();
                    else recreate |= found->second.world != scene->PeekPhysicsWorld2D();
                }
                if (recreate)
                {
                    E candidate; candidate.source = source;
                    if constexpr (std::is_same_v<E, Entry3>) candidate.world = scene->GetPhysicsWorld();
                    else candidate.world = scene->GetPhysicsWorld2D();
                    if (!candidate.world) throw std::runtime_error("Host Scene physics backend is unavailable");
                    auto settings = Settings(source);
                    if (found != entries.end() && source.settings.motion == PhysicsMotion::Dynamic &&
                        found->second.source.settings.motion == PhysicsMotion::Dynamic)
                    {
                        if constexpr (std::is_same_v<E, Entry3>)
                        {
                            Physics::BodyState old;
                            if (found->second.world->GetState(found->second.body, old))
                            { settings.position = old.position; settings.rotation = old.rotation;
                              if (!source.hasVelocity || source.velocity == found->second.source.velocity) { settings.velocity = old.velocity; settings.angularVelocity = old.angularVelocity; } }
                        }
                        else
                        {
                            Physics::BodyState2D old;
                            if (found->second.world->GetState(found->second.body, old))
                            { settings.position = old.position; settings.rotation = old.rotation;
                              if (!source.hasVelocity || source.velocity == found->second.source.velocity) { settings.velocity = old.velocity; settings.angularVelocity = old.angularVelocity; } }
                        }
                    }
                    candidate.body = candidate.world->CreateBody(settings);
                    if (!candidate.body.IsValid()) throw std::runtime_error("Cannot create native ECS physics body");
                    struct Rollback
                    {
                        decltype(candidate.world) world;
                        decltype(candidate.body) body;
                        bool committed = false;
                        ~Rollback() { if (!committed) world->Remove(body); }
                    } rollback{candidate.world, candidate.body};
                    {
                        for (size_t i = 0; i < source.shapes.size(); ++i)
                        {
                            const auto shape = Attach(*candidate.world, candidate.body, source.shapes[i].value, uint32_t(i));
                            if (!shape.IsValid()) throw std::runtime_error("Cannot attach native ECS collider shape");
                            candidate.shapes.push_back(shape);
                        }
                        if (!candidate.world->UpdateDynamics(candidate.body, settings)) throw std::runtime_error("Cannot configure native ECS body dynamics");
                        if (source.settings.motion == PhysicsMotion::Dynamic && !source.settings.startAwake)
                            candidate.world->SetAwake(candidate.body, false);
                    }
                    candidate.awake = source.settings.startAwake;
                    if (found != entries.end())
                    {
                        retired.push_back(found->second);
                        Remove(retired.back());
                        found->second = std::move(candidate);
                    }
                    else entries.emplace(entity, std::move(candidate));
                    rollback.committed = true;
                }
                else
                {
                    auto& entry = found->second;
                    if (entry.source.settings != source.settings && !entry.world->UpdateDynamics(entry.body, Settings(source)))
                        throw std::runtime_error("Cannot update native ECS body dynamics");
                    if (source.settings.motion != PhysicsMotion::Dynamic)
                    {
                        if constexpr (std::is_same_v<E, Entry3>)
                        {
                            if (source.settings.motion == PhysicsMotion::Kinematic) entry.world->SetKinematicTarget(entry.body, source.pose.position, source.pose.rotation);
                            else entry.world->SetTransform(entry.body, source.pose.position, source.pose.rotation);
                        }
                        else entry.world->SetTransform(entry.body, {source.pose.position.x, source.pose.position.y}, Angle(source.pose.rotation), false);
                    }
                    if (source.settings.motion == PhysicsMotion::Dynamic && source.hasVelocity &&
                        (!entry.source.hasVelocity || source.velocity != entry.source.velocity))
                    {
                        if constexpr (std::is_same_v<E, Entry3>)
                        { entry.world->SetVelocity(entry.body, V3(source.velocity.linear)); entry.world->SetAngularVelocity(entry.body, V3(source.velocity.angular)); }
                        else entry.world->SetVelocity(entry.body, V2(source.velocity.linear), source.velocity.angular);
                    }
                    entry.source = std::move(source);
                }
            }
            catch (const std::exception& error) { Error(entity, error); }
        }
    }
    void WritePose(Entity entity, Vector3 position, Quaternion rotation)
    {
        auto local = world.ReadComponent<LocalTransform>(entity);
        if (const auto* link = world.TryGetComponent<Parent>(entity); link && world.IsAlive(link->entity))
        {
            const auto parent = Decompose(Matrix(world.ReadComponent<WorldTransform>(link->entity)));
            const auto relative = Quaternion::RotatePoint(position - parent.position, Quaternion::Inverse(parent.rotation));
            position = {relative.x / parent.scale.x, relative.y / parent.scale.y, relative.z / parent.scale.z};
            rotation = Q(Array(Quaternion::Inverse(parent.rotation) * rotation));
        }
        local.position = Array(position); local.rotation = Array(rotation);
        if (local != world.ReadComponent<LocalTransform>(entity)) world.SetComponent<LocalTransform>(entity, local);
    }
    template<class E, class Handle> Entity Lookup(const EntityMap<E>& entries, const std::vector<E>& retired, Handle handle, bool includeRetired) const
    {
        for (const auto& [entity, entry] : entries) if (entry.body == handle && entry.world->IsValid(handle)) return entity;
        if (includeRetired) for (const auto& entry : retired) if (entry.body == handle) return entry.source.entity;
        return {};
    }
};

PhysicsWorldBridge::PhysicsWorldBridge(ECS::World& world) : m_impl(std::make_unique<Impl>(world))
{
    RegisterTransformComponents(world); RegisterPhysicsComponents(world);
    world.RegisterComponent<PhysicsCommands>("Nullus.ECS.PhysicsCommands");
    world.RegisterComponent<PhysicsEvents>("Nullus.ECS.PhysicsEvents");
    world.GetRegistry().RegisterTransient(world.GetComponentType<PhysicsCommands>().id);
    world.GetRegistry().RegisterTransient(world.GetComponentType<PhysicsEvents>().id);
    if (!world.HasResource<PhysicsCommands>()) world.SetResource(PhysicsCommands{});
    if (!world.HasResource<PhysicsEvents>()) world.SetResource(PhysicsEvents{});
}
PhysicsWorldBridge::~PhysicsWorldBridge() { Stop(); }
void PhysicsWorldBridge::AttachScene(class Scene& scene)
{
    auto& state = *m_impl; state.Check();
    if (state.sceneId == scene.GetInstanceID() && state.hub && !state.hub->closed) return;
    Stop(); state.sceneId = scene.GetInstanceID();
    state.hub = GetPhysicsEvents(scene);
    state.listener3D = scene.PhysicsContactEvent.AddListener([&state](const Physics::ContactEvent& event) { state.contacts3D.push_back(event); });
    state.listener2D = state.hub->contacts2D.AddListener([&state](const Physics::ContactEvent2D& event) { state.contacts2D.push_back(event); });
}
void PhysicsWorldBridge::Stop()
{
    auto& state = *m_impl;
    if (std::this_thread::get_id() != state.owner) throw std::logic_error("ECS physics bridge requires its owner thread");
    if (!state.world.IsClosed()) (void)state.world.GetChangeToken();
    if (auto* scene = state.Scene(); scene && state.listener3D) scene->PhysicsContactEvent.RemoveListener(state.listener3D);
    if (state.hub && state.listener2D) state.hub->contacts2D.RemoveListener(state.listener2D);
    state.listener3D = state.listener2D = 0; state.hub.reset();
    for (auto& [entity, entry] : state.spatial) state.Remove(entry);
    for (auto& [entity, entry] : state.planar) state.Remove(entry);
    state.spatial.clear(); state.planar.clear(); state.retired3D.clear(); state.retired2D.clear();
    state.contacts3D.clear(); state.contacts2D.clear(); state.sceneId = InstanceID_None;
    if (!state.world.IsClosed())
    {
        state.world.WriteResource<PhysicsCommands>() = {};
        state.world.WriteResource<PhysicsEvents>() = {};
    }
}
void PhysicsWorldBridge::Prune()
{
    auto& state = *m_impl; state.Check();
    const auto prune = [&](auto& entries, auto& retired) {
        std::erase_if(entries, [&](auto& pair) {
            if (state.world.IsAlive(pair.first) && state.world.HasComponent<LocalTransform>(pair.first)) return false;
            retired.push_back(pair.second); state.Remove(retired.back()); return true;
        });
    };
    prune(state.spatial, state.retired3D); prune(state.planar, state.retired2D);
}
void PhysicsWorldBridge::BeforeStep()
{
    auto& state = *m_impl; state.Check(); state.diagnostics.clear();
    const auto* scene = state.Scene();
    if (!scene) { Stop(); return; }
    if (scene->IsPhysicsMutationDeferred() || scene->IsPhysicsSynchronizing()) throw std::logic_error("ECS physics synchronization requires a Scene safe point");
    const auto revision3D = scene->PeekPhysicsWorld() ? scene->PeekPhysicsWorld()->GetRevision() : 0;
    const auto revision2D = scene->PeekPhysicsWorld2D() ? scene->PeekPhysicsWorld2D()->GetRevision() : 0;
    const bool sources = state.world.Query<ECS::Read<RigidBody3D>>().Count() || state.world.Query<ECS::Read<RigidBody2D>>().Count() ||
        state.world.Query<ECS::Read<Collider3D>>().Count() || state.world.Query<ECS::Read<Collider2D>>().Count();
    if (sources) state.transforms.Synchronize(state.world);
    auto spatial = state.Collect<Desired3, RigidBody3D, PhysicsVelocity3D, Collider3D, Shape3>();
    auto planar = state.Collect<Desired2, RigidBody2D, PhysicsVelocity2D, Collider2D, Shape2>();
    state.Synchronize(state.spatial, std::move(spatial), state.retired3D);
    state.Synchronize(state.planar, std::move(planar), state.retired2D);
    auto commands = std::move(state.world.WriteResource<PhysicsCommands>());
    state.world.WriteResource<PhysicsCommands>() = {};
    for (const auto& command : commands.spatial)
    {
        try
        {
            if (!Finite(command.value) || command.kind > PhysicsCommandKind::Awake || command.mode > Physics::ForceMode::VelocityChange)
                throw std::invalid_argument("Invalid ECS 3D physics command");
            const auto found = state.spatial.find(command.entity);
            if (found == state.spatial.end() || !state.world.IsAlive(command.entity)) throw std::invalid_argument("Stale or inactive ECS physics command target");
            auto& entry = found->second; bool applied = false;
            switch (command.kind)
            {
            case PhysicsCommandKind::Force: applied = entry.world->ApplyForce(entry.body, V3(command.value), command.mode); break;
            case PhysicsCommandKind::Torque: applied = entry.world->AddTorque(entry.body, V3(command.value), command.mode); break;
            case PhysicsCommandKind::Awake: applied = entry.world->SetAwake(entry.body, command.awake); break;
            case PhysicsCommandKind::Teleport:
                if (entry.source.settings.motion != PhysicsMotion::Dynamic) throw std::invalid_argument("Edit LocalTransform to move a static or kinematic ECS body");
                applied = entry.world->SetTransform(entry.body, V3(command.value), Q(command.rotation));
                if (applied && !command.keepVelocity) { entry.world->SetVelocity(entry.body, {}); entry.world->SetAngularVelocity(entry.body, {}); }
                break;
            }
            if (!applied) throw std::runtime_error("Native ECS 3D physics command was rejected");
        }
        catch (const std::exception& error) { state.Error(command.entity, error); }
    }
    for (const auto& command : commands.planar)
    {
        try
        {
            if (!Finite(command.value) || !std::isfinite(command.scalar) || command.kind > PhysicsCommandKind::Awake || command.mode > Physics::ForceMode2D::VelocityChange)
                throw std::invalid_argument("Invalid ECS 2D physics command");
            const auto found = state.planar.find(command.entity);
            if (found == state.planar.end() || !state.world.IsAlive(command.entity)) throw std::invalid_argument("Stale or inactive ECS physics command target");
            auto& entry = found->second; bool applied = false;
            switch (command.kind)
            {
            case PhysicsCommandKind::Force: applied = entry.world->AddForce(entry.body, V2(command.value), command.mode); break;
            case PhysicsCommandKind::Torque: applied = entry.world->AddTorque(entry.body, command.scalar, command.mode); break;
            case PhysicsCommandKind::Awake: applied = entry.world->SetAwake(entry.body, command.awake); break;
            case PhysicsCommandKind::Teleport:
                if (entry.source.settings.motion != PhysicsMotion::Dynamic) throw std::invalid_argument("Edit LocalTransform to move a static or kinematic ECS body");
                applied = entry.world->SetTransform(entry.body, V2(command.value), command.scalar, command.keepVelocity); break;
            }
            if (!applied) throw std::runtime_error("Native ECS 2D physics command was rejected");
        }
        catch (const std::exception& error) { state.Error(command.entity, error); }
    }
    if ((scene->PeekPhysicsWorld() && scene->PeekPhysicsWorld()->GetRevision() != revision3D) ||
        (scene->PeekPhysicsWorld2D() && scene->PeekPhysicsWorld2D()->GetRevision() != revision2D))
        const_cast<class Scene*>(scene)->NotifyPhysicsChanged();
}
void PhysicsWorldBridge::AfterStep()
{
    auto& state = *m_impl; state.Check();
    if (!state.Scene()) { Stop(); return; }
    Prune();
    const bool hasActors = !state.spatial.empty() || !state.planar.empty();
    if (hasActors) state.transforms.Synchronize(state.world);
    PhysicsEvents events;
    // Parent-first writeback; update the shared transform algorithm after each
    // depth so a child uses its parent's new simulated pose.
    std::vector<std::pair<size_t, Entity>> order;
    const auto depth = [&](Entity entity) {
        size_t result = 0;
        while (const auto* parent = state.world.TryGetComponent<Parent>(entity))
        { if (!state.world.IsAlive(parent->entity)) break; entity = parent->entity; ++result; }
        return result;
    };
    for (const auto& [entity, entry] : state.spatial) order.emplace_back(depth(entity), entity);
    for (const auto& [entity, entry] : state.planar) order.emplace_back(depth(entity), entity);
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first == b.first ? EntityOrder(a.second, b.second) : a.first < b.first; });
    size_t previousDepth = 0;
    for (const auto& [level, entity] : order)
    {
        if (level != previousDepth) { state.transforms.Synchronize(state.world); previousDepth = level; }
        if (auto found = state.spatial.find(entity); found != state.spatial.end())
        {
            auto& entry = found->second; Physics::BodyState body;
            if (!entry.world->GetState(entry.body, body)) continue;
            if (entry.source.settings.motion == PhysicsMotion::Dynamic) state.WritePose(entity, body.position, body.rotation);
            const PhysicsVelocity3D velocity{Array(body.velocity), Array(body.angularVelocity)};
            if (state.world.HasComponent<PhysicsVelocity3D>(entity) && state.world.ReadComponent<PhysicsVelocity3D>(entity) != velocity)
                state.world.SetComponent<PhysicsVelocity3D>(entity, velocity);
            entry.source.velocity = velocity;
            if (entry.awake != body.awake) events.activation3D.push_back({entity, body.awake, body.stepIndex});
            entry.awake = body.awake;
        }
        else if (auto found = state.planar.find(entity); found != state.planar.end())
        {
            auto& entry = found->second; Physics::BodyState2D body;
            if (!entry.world->GetState(entry.body, body)) continue;
            if (entry.source.settings.motion == PhysicsMotion::Dynamic)
            {
                const auto pose = Decompose(Matrix(state.world.ReadComponent<WorldTransform>(entity)));
                state.WritePose(entity, {body.position.x, body.position.y, pose.position.z}, Planar(body.rotation));
            }
            const PhysicsVelocity2D velocity{Array(body.velocity), body.angularVelocity};
            if (state.world.HasComponent<PhysicsVelocity2D>(entity) && state.world.ReadComponent<PhysicsVelocity2D>(entity) != velocity)
                state.world.SetComponent<PhysicsVelocity2D>(entity, velocity);
            entry.source.velocity = velocity;
            if (entry.awake != body.awake) events.activation2D.push_back({entity, body.awake, body.stepIndex});
            entry.awake = body.awake;
        }
    }
    if (hasActors) state.transforms.Synchronize(state.world);
    const ContactIndex<Entry3> spatialIndex(state.spatial, state.retired3D);
    const ContactIndex<Entry2> planarIndex(state.planar, state.retired2D);
    for (const auto& contact : state.contacts3D)
    {
        const auto first = spatialIndex.Body(contact.first);
        const auto second = spatialIndex.Body(contact.second);
        if (first.IsValid() || second.IsValid()) events.spatial.push_back({first, second,
            spatialIndex.Collider(contact.firstShape), spatialIndex.Collider(contact.secondShape), contact});
    }
    for (const auto& contact : state.contacts2D)
    {
        const auto first = planarIndex.Body(contact.first);
        const auto second = planarIndex.Body(contact.second);
        if (first.IsValid() || second.IsValid()) events.planar.push_back({first, second,
            planarIndex.Collider(contact.firstShape), planarIndex.Collider(contact.secondShape), contact});
    }
    state.world.WriteResource<PhysicsEvents>() = std::move(events);
    if (auto* scene = state.Scene(); scene && (!state.spatial.empty() || !state.planar.empty())) scene->NotifyPhysicsChanged();
    state.contacts3D.clear(); state.contacts2D.clear(); state.retired3D.clear(); state.retired2D.clear();
}
Physics::BodyHandle PhysicsWorldBridge::GetBody3D(Entity entity) const
{
    const auto& state = *m_impl; state.Check();
    const auto found = state.spatial.find(entity);
    return state.world.IsAlive(entity) && found != state.spatial.end() && found->second.world->IsValid(found->second.body) ? found->second.body : Physics::BodyHandle{};
}
Physics::BodyHandle2D PhysicsWorldBridge::GetBody2D(Entity entity) const
{
    const auto& state = *m_impl; state.Check();
    const auto found = state.planar.find(entity);
    return state.world.IsAlive(entity) && found != state.planar.end() && found->second.world->IsValid(found->second.body) ? found->second.body : Physics::BodyHandle2D{};
}
Entity PhysicsWorldBridge::FindEntity(Physics::BodyHandle body) const
{
    const auto& state = *m_impl; state.Check();
    const auto entity = state.Lookup(state.spatial, state.retired3D, body, false);
    return state.world.IsAlive(entity) ? entity : Entity{};
}
Entity PhysicsWorldBridge::FindEntity(Physics::BodyHandle2D body) const
{
    const auto& state = *m_impl; state.Check();
    const auto entity = state.Lookup(state.planar, state.retired2D, body, false);
    return state.world.IsAlive(entity) ? entity : Entity{};
}
const std::vector<std::string>& PhysicsWorldBridge::Diagnostics() const
{
    if (std::this_thread::get_id() != m_impl->owner) throw std::logic_error("ECS physics diagnostics require the owner thread");
    return m_impl->diagnostics;
}
}
