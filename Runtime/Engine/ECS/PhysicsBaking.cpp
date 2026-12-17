#include "PhysicsComponents.h"
#include "Baking.h"
#include <Engine/GameObject.h>
#include <Engine/Components/RigidbodyComponent.h>
#include <Engine/Components/Rigidbody2DComponent.h>
#include <Engine/Components/PhysicsColliderComponent.h>
#include <Engine/Components/PhysicsCollider2DComponent.h>
#include <numbers>

namespace NLS::Engine
{
namespace
{
using ECS::ComponentJson;
std::array<float, 3> Array(Maths::Vector3 value) { return {value.x, value.y, value.z}; }
std::array<float, 2> Array(Maths::Vector2 value) { return {value.x, value.y}; }
std::array<float, 4> Array(Maths::Quaternion value) { return {value.x, value.y, value.z, value.w}; }
template<class T> ComponentJson Encode(const ECS::ComponentRegistry& registry, const T& value)
{
    std::unordered_map<ECS::Entity, std::string, ECS::EntityHash> entities;
    std::vector<ECS::ResourceDependency> resources;
    const ECS::EntityWriteContext context(entities, resources);
    return registry.GetCodec(registry.Get<T>().id)->encode(&value, context);
}
}
void RegisterPhysicsBakers(BakingPipeline& pipeline)
{
    auto registry = pipeline.GetRegistry();
    // Require schemas up front, rather than producing an unloadable artifact.
    const auto body3 = registry->Get<RigidBody3D>().id, body2 = registry->Get<RigidBody2D>().id;
    const auto colliders3 = registry->Get<Collider3D>().id, colliders2 = registry->Get<Collider2D>().id;
    const auto velocity3 = registry->Get<PhysicsVelocity3D>().id, velocity2 = registry->Get<PhysicsVelocity2D>().id;
    pipeline.RegisterBaker({"Nullus.RigidBody3DBaker", 1,
        [registry](const GameObject& object, const BakingCaptureContext&) -> std::optional<ComponentJson>
        {
            const auto* source = object.GetComponent<RigidbodyComponent>();
            if (!source) return std::nullopt;
            RigidBody3D body;
            body.motion = source->IsKinematic() ? PhysicsMotion::Kinematic : PhysicsMotion::Dynamic;
            body.mass = source->GetMass(); body.useGravity = source->GetUseGravity();
            body.linearDamping = source->GetLinearDamping(); body.angularDamping = source->GetAngularDamping();
            body.continuousCollision = source->GetContinuousCollision(); body.constraints = source->GetConstraints();
            body.startAwake = source->GetStartAwake(); body.autoMassProperties = source->GetAutoMassProperties();
            body.centerOfMass = Array(source->GetCenterOfMass()); body.inertiaTensor = Array(source->GetInertiaTensor());
            body.massFrameRotation = Array(source->GetMassFrameRotation()); body.sleepThreshold = source->GetSleepThreshold();
            const PhysicsVelocity3D velocity{Array(source->GetVelocity()), Array(source->GetAngularVelocity())};
            return ComponentJson{{"body", Encode(*registry, body)}, {"velocity", Encode(*registry, velocity)},
                {"enabled", object.IsActive() && source->IsSelfEnabled()}};
        }, [body3, velocity3](const ComponentJson& input, BakingOutput& output) {
            output.AddComponent(output.Primary(), body3, input.at("body"), input.at("enabled").get<bool>());
            output.AddComponent(output.Primary(), velocity3, input.at("velocity"));
        }});
    pipeline.RegisterBaker({"Nullus.RigidBody2DBaker", 1,
        [registry](const GameObject& object, const BakingCaptureContext&) -> std::optional<ComponentJson>
        {
            const auto* source = object.GetComponent<Rigidbody2DComponent>();
            if (!source) return std::nullopt;
            RigidBody2D body;
            body.motion = PhysicsMotion(source->GetMotionTypeValue()); body.mass = source->GetMass();
            body.autoMass = source->GetAutoMass(); body.gravityScale = source->GetGravityScale();
            body.linearDamping = source->GetLinearDamping(); body.angularDamping = source->GetAngularDamping();
            body.constraints = source->GetFreezeRotation() ? 4 : 0; body.bullet = source->GetBullet();
            const PhysicsVelocity2D velocity{Array(source->GetVelocity()), source->GetAngularVelocity()};
            return ComponentJson{{"body", Encode(*registry, body)}, {"velocity", Encode(*registry, velocity)},
                {"enabled", object.IsActive() && source->IsSelfEnabled()}};
        }, [body2, velocity2](const ComponentJson& input, BakingOutput& output) {
            output.AddComponent(output.Primary(), body2, input.at("body"), input.at("enabled").get<bool>());
            output.AddComponent(output.Primary(), velocity2, input.at("velocity"));
        }});
    pipeline.RegisterBaker({"Nullus.Collider3DBaker", 1,
        [registry](const GameObject& object, const BakingCaptureContext&) -> std::optional<ComponentJson>
        {
            Collider3D collider; collider.shapes.clear(); bool present = false;
            for (const auto& component : object.GetComponents())
            {
                const auto* source = dynamic_cast<const PhysicsColliderComponent*>(component.get());
                if (!source) continue;
                present = true;
                if (!source->IsSelfEnabled()) continue;
                if (source->GetShapeValue() > 3 || source->GetPhysicsMaterial().GetInstanceID() != InstanceID_None)
                    throw std::invalid_argument("ECS physics Baking currently requires inline 3D shapes and material coefficients");
                ColliderShape3D shape;
                shape.shape = PhysicsShape3D(source->GetShapeValue()); shape.halfExtents = Array(source->GetSize());
                shape.radius = source->GetRadius(); shape.halfHeight = source->GetHalfHeight(); shape.center = Array(source->GetCenter());
                shape.layers = source->GetLayers(); shape.collisionMask = source->GetCollisionMask(); shape.trigger = source->IsTrigger();
                shape.staticFriction = shape.dynamicFriction = source->GetFriction(); shape.restitution = source->GetRestitution();
                collider.shapes.push_back(std::move(shape));
            }
            if (!present) return std::nullopt;
            return ComponentJson{{"data", Encode(*registry, collider)}, {"enabled", object.IsActive()}};
        }, [colliders3](const ComponentJson& input, BakingOutput& output) {
            output.AddComponent(output.Primary(), colliders3, input.at("data"), input.at("enabled").get<bool>());
        }});
    pipeline.RegisterBaker({"Nullus.Collider2DBaker", 1,
        [registry](const GameObject& object, const BakingCaptureContext&) -> std::optional<ComponentJson>
        {
            Collider2D collider; collider.shapes.clear(); bool present = false;
            for (const auto& component : object.GetComponents())
            {
                const auto* source = dynamic_cast<const PhysicsCollider2DComponent*>(component.get());
                if (!source) continue;
                present = true;
                if (!source->IsSelfEnabled()) continue;
                if (source->GetShapeValue() > 4 || source->GetPhysicsMaterial().GetInstanceID() != InstanceID_None)
                    throw std::invalid_argument("ECS physics Baking currently requires inline 2D primitives, convex polygons or edges");
                ColliderShape2D shape;
                shape.shape = PhysicsShape2D(source->GetShapeValue()); shape.halfExtents = Array(source->GetSize());
                for (auto& value : shape.halfExtents) value *= 0.5f;
                shape.radius = source->GetRadius(); shape.halfHeight = source->GetHalfHeight(); shape.center = Array(source->GetCenter());
                shape.rotation = source->GetLocalRotation() * std::numbers::pi_v<float> / 180;
                shape.layers = source->GetLayers(); shape.collisionMask = source->GetCollisionMask(); shape.trigger = source->IsTrigger();
                shape.density = source->GetDensity(); shape.friction = source->GetFriction(); shape.restitution = source->GetRestitution();
                if (shape.shape == PhysicsShape2D::Polygon || shape.shape == PhysicsShape2D::Segment)
                    for (const auto& vertex : source->GetVertices()) shape.vertices.push_back(Array(vertex));
                collider.shapes.push_back(std::move(shape));
            }
            if (!present) return std::nullopt;
            return ComponentJson{{"data", Encode(*registry, collider)}, {"enabled", object.IsActive()}};
        }, [colliders2](const ComponentJson& input, BakingOutput& output) {
            output.AddComponent(output.Primary(), colliders2, input.at("data"), input.at("enabled").get<bool>());
        }});
}
}
