#pragma once
#include "PhysicsComponents.h"
#include <Physics/PhysicsWorld.h>
#include <Physics/PhysicsWorld2D.h>

namespace NLS::Engine { class Scene; }
namespace NLS::Engine
{
enum class PhysicsCommandKind : uint8_t { Force, Torque, Teleport, Awake };
struct PhysicsCommand3D
{
    ECS::Entity entity;
    PhysicsCommandKind kind = PhysicsCommandKind::Force;
    std::array<float, 3> value{};
    std::array<float, 4> rotation{0, 0, 0, 1};
    Physics::ForceMode mode = Physics::ForceMode::Force;
    bool keepVelocity = true, awake = true;
};
struct PhysicsCommand2D
{
    ECS::Entity entity;
    PhysicsCommandKind kind = PhysicsCommandKind::Force;
    std::array<float, 2> value{};
    float scalar = 0; // Torque, or teleport rotation in radians.
    Physics::ForceMode2D mode = Physics::ForceMode2D::Force;
    bool keepVelocity = true, awake = true;
};
// Systems declare WritesResource<PhysicsCommands>; worker systems can then fill
// the exclusively borrowed values. Backend mutation waits for the joined phase.
struct PhysicsCommands
{
    std::vector<PhysicsCommand3D> spatial;
    std::vector<PhysicsCommand2D> planar;
};
struct EntityContact3D
{
    ECS::Entity first, second, firstCollider, secondCollider;
    Physics::ContactEvent contact;
};
struct EntityContact2D
{
    ECS::Entity first, second, firstCollider, secondCollider;
    Physics::ContactEvent2D contact;
};
struct EntityActivation
{
    ECS::Entity entity;
    bool awake = false;
    uint64_t stepIndex = 0;
};
struct PhysicsEvents
{
    std::vector<EntityContact3D> spatial;
    std::vector<EntityContact2D> planar;
    std::vector<EntityActivation> activation3D, activation2D;
};
// Owns only this ECS World's actors in the host Scene's existing PhysX/Box2D
// worlds. Scene::SimulatePhysics remains the sole owner of simulation stepping.
class NLS_ENGINE_API PhysicsWorldBridge final
{
public:
    explicit PhysicsWorldBridge(ECS::World& world);
    ~PhysicsWorldBridge();
    PhysicsWorldBridge(const PhysicsWorldBridge&) = delete;
    PhysicsWorldBridge& operator=(const PhysicsWorldBridge&) = delete;
    void AttachScene(Scene& scene);
    void BeforeStep();
    void AfterStep();
    void Prune();
    void Stop();
    Physics::BodyHandle GetBody3D(ECS::Entity entity) const;
    Physics::BodyHandle2D GetBody2D(ECS::Entity entity) const;
    ECS::Entity FindEntity(Physics::BodyHandle body) const;
    ECS::Entity FindEntity(Physics::BodyHandle2D body) const;
    const std::vector<std::string>& Diagnostics() const;
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
}
