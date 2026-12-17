#include <Engine/ECS/RuntimeWorld.h>
#include <Engine/ECS/PhysicsWorldBridge.h>
#include <Engine/ECS/TransformHierarchy.h>
#include <Engine/SceneSystem/Scene.h>
#include <Engine/Components/PhysicsColliderComponent.h>
#include <iostream>

int main()
{
    using namespace NLS;
    using namespace NLS::Engine;
    try
    {
        Engine::Scene scene;
        auto& floor = scene.CreateGameObject("Legacy 3D floor");
        floor.GetTransform()->SetLocalPosition({0, -0.5f, 0});
        floor.AddComponent<Engine::PhysicsColliderComponent>()->SetSize({5, 0.5f, 5});
        RuntimeWorld runtime; runtime.AttachScene(scene); runtime.EnablePhysics();
        auto& world = runtime.GetWorld();
        const auto spatial = world.CreateEntity(); AddTransform(world, spatial, {{0, 2, 0}});
        world.AddComponent<RigidBody3D>(spatial); world.AddComponent<PhysicsVelocity3D>(spatial);
        Collider3D sphere; sphere.shapes[0].shape = PhysicsShape3D::Sphere;
        sphere.shapes[0].restitution = 0;
        world.AddComponent<Collider3D>(spatial, sphere);
        const auto planar = world.CreateEntity(); AddTransform(world, planar, {{4, 2, 0}});
        world.AddComponent<RigidBody2D>(planar); world.AddComponent<PhysicsVelocity2D>(planar); world.AddComponent<Collider2D>(planar);
        const auto ground = world.CreateEntity(); AddTransform(world, ground, {{4, -0.5f, 0}});
        Collider2D box; box.shapes[0].halfExtents = {5, 0.5f}; world.AddComponent<Collider2D>(ground, box);
        scene.Play();
        size_t contacts3D = 0, contacts2D = 0;
        for (uint64_t step = 1; step <= 180; ++step)
        {
            ECS::SystemTime time; time.deltaTime = time.fixedDeltaTime = 1.0 / 60; time.fixedFrameIndex = step;
            runtime.RunPhase(ECS::SystemPhase::FixedSimulation, time);
            scene.SimulatePhysics(float(time.fixedDeltaTime));
            runtime.RunPhase(ECS::SystemPhase::PostPhysics, time);
            const auto& events = world.ReadResource<PhysicsEvents>();
            contacts3D += events.spatial.size(); contacts2D += events.planar.size();
        }
        const auto y3 = world.ReadComponent<LocalTransform>(spatial).position[1];
        const auto y2 = world.ReadComponent<LocalTransform>(planar).position[1];
        std::cout << "legacy_objects=" << scene.GetGameObjects().size() << " native_entities=" << world.GetEntityCount()
            << " physx_y=" << y3 << " box2d_y=" << y2 << " contacts3d=" << contacts3D << " contacts2d=" << contacts2D << '\n';
        if (y3 < 0.35f || y3 > 0.65f || y2 < 0.35f || y2 > 0.65f || !contacts3D || !contacts2D)
            throw std::runtime_error("Native ECS bodies did not settle on their real legacy/native floors");
        if (!runtime.GetPhysics()->Diagnostics().empty()) throw std::runtime_error(runtime.GetPhysics()->Diagnostics().front());
        runtime.Stop(); scene.Stop();
        return 0;
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
