#include <Engine/ECS/PhysicsWorldBridge.h>
#include <Engine/ECS/RuntimeWorld.h>
#include <Engine/ECS/TransformHierarchy.h>
#include <Engine/ECS/Baking.h>
#include <Engine/SceneSystem/Scene.h>
#include <Engine/SceneSystem/ScenePhysicsCollision.h>
#include <Engine/Components/RigidbodyComponent.h>
#include <Engine/Components/Rigidbody2DComponent.h>
#include <Engine/Components/PhysicsColliderComponent.h>
#include <Engine/Components/PhysicsCollider2DComponent.h>
#include <ECS/Serialization/WorldArchive.h>
#include <Scripting/RuntimePlaySession.h>
#include <gtest/gtest.h>
#include "JobTestSupport.h"
#include <future>

namespace
{
using namespace NLS;
using namespace NLS::ECS;
using namespace NLS::Engine;
using Scene = NLS::Engine::Scene;
struct Simulation
{
    Scene scene;
    RuntimeWorld runtime;
    World& world = runtime.GetWorld();
    Simulation() { runtime.AttachScene(scene); runtime.EnablePhysics(); scene.Play(); }
    ~Simulation() { runtime.Stop(); scene.Stop(); }
    Entity Add3D(std::array<float, 3> position = {}, PhysicsMotion motion = PhysicsMotion::Dynamic)
    {
        const auto entity = world.CreateEntity(); AddTransform(world, entity, {position});
        RigidBody3D body; body.motion = motion;
        world.AddComponent<RigidBody3D>(entity, body); world.AddComponent<PhysicsVelocity3D>(entity);
        world.AddComponent<Collider3D>(entity); return entity;
    }
    Entity Add2D(std::array<float, 3> position = {}, PhysicsMotion motion = PhysicsMotion::Dynamic)
    {
        const auto entity = world.CreateEntity(); AddTransform(world, entity, {position});
        RigidBody2D body; body.motion = motion;
        world.AddComponent<RigidBody2D>(entity, body); world.AddComponent<PhysicsVelocity2D>(entity);
        world.AddComponent<Collider2D>(entity); return entity;
    }
    void Prepare() { runtime.RunPhase(SystemPhase::FixedSimulation, {}); }
    void Tick(float delta = 1.f / 60)
    {
        Prepare(); scene.SimulatePhysics(delta); runtime.RunPhase(SystemPhase::PostPhysics, {});
    }
    PhysicsWorldBridge& Bridge() { return *runtime.GetPhysics(); }
};

TEST(ECSPhysics, PortableCodecsRoundTripBodiesCompoundsVelocitiesAndEnablement)
{
    World source; RegisterTransformComponents(source); RegisterPhysicsComponents(source);
    const auto spatial = source.CreateEntity(); AddTransform(source, spatial, {{2, 3, 4}});
    RigidBody3D body; body.mass = 7; body.constraints = 10;
    source.AddComponent<RigidBody3D>(spatial, body); source.SetEnabled<RigidBody3D>(spatial, false);
    Collider3D compound; compound.shapes.push_back({}); compound.shapes[1].shape = PhysicsShape3D::Sphere;
    compound.shapes[1].center = {3, 0, 0}; compound.shapes[1].layers = 0x80000000u;
    source.AddComponent<Collider3D>(spatial, compound);
    source.AddComponent<PhysicsVelocity3D>(spatial, {{1, 2, 3}, {4, 5, 6}});
    const auto planar = source.CreateEntity(); AddTransform(source, planar);
    source.AddComponent<RigidBody2D>(planar); source.AddComponent<Collider2D>(planar);
    source.AddComponent<PhysicsVelocity2D>(planar, {{2, 1}, 0.5f});
    const auto text = WorldArchive::Encode(WorldArchive::CaptureAll(source));
    World target; RegisterTransformComponents(target); RegisterPhysicsComponents(target);
    const auto loaded = WorldArchive::Instantiate(target, WorldArchive::Parse(text));
    ASSERT_EQ(loaded.entities.size(), 2u);
    const auto copied = target.Query<Read<Collider3D>>().Count(); EXPECT_EQ(copied, 1u);
    target.Query<Read<Collider3D>, Read<RigidBody3D>>().IncludeDisabled().Each([&](Entity entity, const Collider3D& value, const RigidBody3D& copy) {
        EXPECT_EQ(value, compound); EXPECT_EQ(copy, body);
        EXPECT_FALSE(target.IsEnabled<RigidBody3D>(entity));
    });
    EXPECT_EQ(text.find("body_handle"), std::string::npos);
}
TEST(ECSPhysics, MalformedPhysicsValuesAreRejectedWithoutCreatingEntities)
{
    World world; RegisterPhysicsComponents(world);
    const auto entity = world.CreateEntity(); world.AddComponent<RigidBody3D>(entity);
    auto document = WorldArchive::CaptureAll(world);
    document.entities[0].components[0].value["motion"] = 256;
    World target; RegisterPhysicsComponents(target);
    EXPECT_THROW(WorldArchive::Instantiate(target, document), std::invalid_argument);
    EXPECT_EQ(target.GetEntityCount(), 0u);
    RigidBody3D body; body.mass = -1; EXPECT_THROW(ValidatePhysics(body), std::invalid_argument);
    Collider2D collider; collider.shapes[0].shape = PhysicsShape2D::Polygon;
    EXPECT_THROW(ValidatePhysics(collider), std::invalid_argument);
    collider.shapes[0].shape = PhysicsShape2D::Circle;
    collider.shapes[0].radius = std::numeric_limits<float>::infinity();
    EXPECT_THROW(ValidatePhysics(collider), std::invalid_argument);
}
TEST(ECSPhysics, RealPhysXAndBox2DStepExactlyOnceAndPublishNativePoseAndVelocity)
{
    Simulation sim;
    const auto spatial = sim.Add3D({0, 5, 0}), planar = sim.Add2D({3, 5, 7});
    sim.Prepare();
    ASSERT_TRUE(sim.Bridge().GetBody3D(spatial).IsValid()); ASSERT_TRUE(sim.Bridge().GetBody2D(planar).IsValid());
    EXPECT_EQ(sim.scene.PeekPhysicsWorld()->GetStatistics().stepIndex, 0u);
    EXPECT_EQ(sim.scene.PeekPhysicsWorld2D()->GetStatistics().stepIndex, 0u);
    for (int i = 0; i < 20; ++i) sim.Tick();
    EXPECT_EQ(sim.scene.PeekPhysicsWorld()->GetStatistics().stepIndex, 20u);
    EXPECT_EQ(sim.scene.PeekPhysicsWorld2D()->GetStatistics().stepIndex, 20u);
    EXPECT_LT(sim.world.ReadComponent<LocalTransform>(spatial).position[1], 4.8f);
    EXPECT_LT(sim.world.ReadComponent<LocalTransform>(planar).position[1], 4.8f);
    EXPECT_FLOAT_EQ(sim.world.ReadComponent<LocalTransform>(planar).position[2], 7);
    EXPECT_LT(sim.world.ReadComponent<PhysicsVelocity3D>(spatial).linear[1], -1);
    EXPECT_LT(sim.world.ReadComponent<PhysicsVelocity2D>(planar).linear[1], -1);
    EXPECT_TRUE(sim.scene.GetGameObjects().empty()); EXPECT_TRUE(sim.Bridge().Diagnostics().empty());
}
TEST(ECSPhysics, RealContactsMapBothDimensionsToEntitiesAndPreserveContactSamples)
{
    Simulation sim;
    const auto floor3 = sim.Add3D({0, -0.5f, 0}, PhysicsMotion::Static), body3 = sim.Add3D({0, 0.49f, 0});
    const auto floor2 = sim.Add2D({5, -0.5f, 0}, PhysicsMotion::Static), body2 = sim.Add2D({5, 0.49f, 0});
    sim.Tick();
    const auto& events = sim.world.ReadResource<PhysicsEvents>();
    ASSERT_EQ(events.spatial.size(), 1u); ASSERT_EQ(events.planar.size(), 1u);
    const auto pair = [](Entity first, Entity second, Entity a, Entity b) { return (first == a && second == b) || (first == b && second == a); };
    EXPECT_TRUE(pair(events.spatial[0].first, events.spatial[0].second, floor3, body3));
    EXPECT_TRUE(pair(events.planar[0].first, events.planar[0].second, floor2, body2));
    EXPECT_EQ(events.spatial[0].contact.phase, Physics::ContactPhase::Enter);
    EXPECT_EQ(events.planar[0].contact.phase, Physics::ContactPhase::Enter);
    EXPECT_TRUE(events.spatial[0].contact.hasContactData); EXPECT_TRUE(events.planar[0].contact.hasContactData);
    EXPECT_EQ(events.spatial[0].firstCollider, events.spatial[0].first);
    EXPECT_EQ(events.planar[0].firstCollider, events.planar[0].first);
    sim.Tick(); EXPECT_EQ(sim.world.ReadResource<PhysicsEvents>().spatial[0].contact.phase, Physics::ContactPhase::Stay);
}
TEST(ECSPhysics, TriggerEnterStayExitUsesDeferredTeleportsAndDoesNotReplayOldEvents)
{
    Simulation sim;
    const auto trigger3 = sim.Add3D({}, PhysicsMotion::Static), body3 = sim.Add3D();
    const auto trigger2 = sim.Add2D({5, 0, 0}, PhysicsMotion::Static), body2 = sim.Add2D({5, 0, 0});
    sim.world.WriteComponent<Collider3D>(trigger3).shapes[0].trigger = true;
    sim.world.WriteComponent<Collider2D>(trigger2).shapes[0].trigger = true;
    sim.world.WriteComponent<RigidBody3D>(body3).useGravity = false;
    sim.world.WriteComponent<RigidBody2D>(body2).gravityScale = 0;
    sim.Tick();
    ASSERT_EQ(sim.world.ReadResource<PhysicsEvents>().spatial.size(), 1u);
    ASSERT_EQ(sim.world.ReadResource<PhysicsEvents>().planar.size(), 1u);
    EXPECT_TRUE(sim.world.ReadResource<PhysicsEvents>().spatial[0].contact.trigger);
    EXPECT_TRUE(sim.world.ReadResource<PhysicsEvents>().planar[0].contact.trigger);
    sim.Tick(); EXPECT_EQ(sim.world.ReadResource<PhysicsEvents>().planar[0].contact.phase, Physics::ContactPhase::Stay);
    auto& commands = sim.world.WriteResource<PhysicsCommands>();
    commands.spatial.push_back({body3, PhysicsCommandKind::Teleport, {10, 0, 0}});
    commands.planar.push_back({body2, PhysicsCommandKind::Teleport, {10, 0}});
    sim.Tick();
    ASSERT_EQ(sim.world.ReadResource<PhysicsEvents>().spatial.size(), 1u);
    ASSERT_EQ(sim.world.ReadResource<PhysicsEvents>().planar.size(), 1u);
    EXPECT_EQ(sim.world.ReadResource<PhysicsEvents>().spatial[0].contact.phase, Physics::ContactPhase::Exit);
    EXPECT_EQ(sim.world.ReadResource<PhysicsEvents>().planar[0].contact.phase, Physics::ContactPhase::Exit);
    sim.Tick(); EXPECT_TRUE(sim.world.ReadResource<PhysicsEvents>().spatial.empty()); EXPECT_TRUE(sim.world.ReadResource<PhysicsEvents>().planar.empty());
}
TEST(ECSPhysics, StaticAndKinematicAuthorityFollowsEntitiesWhileDynamicPoseRequiresTeleport)
{
    Simulation sim;
    const auto fixed = sim.Add3D({}, PhysicsMotion::Static), moving = sim.Add3D({3, 0, 0}, PhysicsMotion::Kinematic);
    const auto dynamic = sim.Add2D({6, 0, 0}); sim.world.WriteComponent<RigidBody2D>(dynamic).gravityScale = 0;
    sim.Tick();
    sim.world.WriteComponent<LocalTransform>(fixed).position[0] = 10;
    sim.world.WriteComponent<LocalTransform>(moving).position[0] = 13;
    sim.world.WriteComponent<LocalTransform>(dynamic).position[0] = 99;
    sim.Tick();
    Physics::BodyState fixedState, movingState; Physics::BodyState2D dynamicState;
    ASSERT_TRUE(sim.scene.PeekPhysicsWorld()->GetState(sim.Bridge().GetBody3D(fixed), fixedState));
    ASSERT_TRUE(sim.scene.PeekPhysicsWorld()->GetState(sim.Bridge().GetBody3D(moving), movingState));
    ASSERT_TRUE(sim.scene.PeekPhysicsWorld2D()->GetState(sim.Bridge().GetBody2D(dynamic), dynamicState));
    EXPECT_NEAR(fixedState.position.x, 10, 0.001f); EXPECT_NEAR(movingState.position.x, 13, 0.001f);
    EXPECT_NEAR(dynamicState.position.x, 6, 0.001f); EXPECT_NEAR(sim.world.ReadComponent<LocalTransform>(dynamic).position[0], 6, 0.001f);
}
TEST(ECSPhysics, CompoundChildCollidersAttachToTheNearestBodyAndRemainStableAcrossMotion)
{
    Simulation sim;
    const auto parent = sim.world.CreateEntity(); AddTransform(sim.world, parent, {{10, 3, 0}});
    RigidBody3D config; config.useGravity = false; sim.world.AddComponent<RigidBody3D>(parent, config);
    sim.world.AddComponent<PhysicsVelocity3D>(parent, {{1, 0, 0}, {}});
    for (float x : {-2.f, 2.f})
    {
        const auto child = sim.world.CreateEntity(); AddTransform(sim.world, child, {{x, 0, 0}}, parent);
        sim.world.AddComponent<Collider3D>(child);
    }
    sim.Prepare(); const auto handle = sim.Bridge().GetBody3D(parent); ASSERT_TRUE(handle.IsValid());
    EXPECT_EQ(sim.scene.PeekPhysicsWorld()->GetStatistics().bodyCount, 1u);
    EXPECT_EQ(sim.scene.PeekPhysicsWorld()->GetStatistics().shapeCount, 2u);
    Physics::QueryHit hit;
    ASSERT_TRUE(sim.scene.PeekPhysicsWorld()->Read()->Raycast({8, 7, 0}, {0, -1, 0}, 6, hit)); EXPECT_EQ(hit.body, handle);
    for (int i = 0; i < 8; ++i) { sim.Tick(); EXPECT_EQ(sim.Bridge().GetBody3D(parent), handle); }
    EXPECT_GT(sim.world.ReadComponent<LocalTransform>(parent).position[0], 10);
}
TEST(ECSPhysics, ParentFirstWritebackHandlesMixedDimensionsAndUniformParentScale)
{
    Simulation sim;
    const auto parent = sim.Add3D({0, 3, 0}); sim.world.WriteComponent<RigidBody3D>(parent).useGravity = false;
    sim.world.WriteComponent<LocalTransform>(parent).scale = {2, 2, 2};
    sim.world.WriteComponent<PhysicsVelocity3D>(parent).linear = {1, 0, 0};
    const auto child = sim.Add2D({3, 0, 0}); sim.world.WriteComponent<RigidBody2D>(child).gravityScale = 0;
    SetTransformParent(sim.world, child, parent);
    sim.Tick();
    const auto& local = sim.world.ReadComponent<LocalTransform>(child);
    const auto& global = sim.world.ReadComponent<WorldTransform>(child);
    EXPECT_LT(local.position[0], 3); EXPECT_NEAR(global.matrix[3], 6, 0.001f);
    EXPECT_NEAR(global.matrix[7], 3, 0.001f);
}
TEST(ECSPhysics, EnablementAndGenerationReuseWithdrawActorsWithoutAffectingAnotherWorld)
{
    Simulation sim; const auto entity = sim.Add3D(); sim.Prepare();
    const auto old = sim.Bridge().GetBody3D(entity);
    World other; PhysicsWorldBridge otherBridge(other); otherBridge.AttachScene(sim.scene);
    const auto otherEntity = other.CreateEntity(); AddTransform(other, otherEntity, {{10, 0, 0}});
    other.AddComponent<Collider3D>(otherEntity); otherBridge.BeforeStep();
    const auto otherBody = otherBridge.GetBody3D(otherEntity); ASSERT_TRUE(otherBody.IsValid());
    sim.world.SetEnabled<RigidBody3D>(entity, false); sim.Prepare();
    EXPECT_FALSE(sim.scene.PeekPhysicsWorld()->IsValid(old)); EXPECT_TRUE(sim.scene.PeekPhysicsWorld()->IsValid(otherBody));
    sim.world.SetEnabled<RigidBody3D>(entity, true); sim.Prepare();
    const auto renewed = sim.Bridge().GetBody3D(entity); EXPECT_NE(renewed, old);
    sim.world.DestroyEntity(entity); sim.runtime.RunPhase(SystemPhase::Cleanup, {});
    EXPECT_FALSE(sim.scene.PeekPhysicsWorld()->IsValid(renewed));
    const auto replacement = sim.Add3D(); sim.Prepare();
    EXPECT_NE(replacement, entity); EXPECT_FALSE(sim.Bridge().FindEntity(old).IsValid());
    EXPECT_FALSE(sim.Bridge().GetBody3D(otherEntity).IsValid()); EXPECT_EQ(otherBridge.FindEntity(otherBody), otherEntity);
}
TEST(ECSPhysics, ShapeRebuildPreservesDynamicMotionAndDynamicsChangesKeepTheActor)
{
    Simulation sim; const auto entity = sim.Add3D();
    sim.world.WriteComponent<RigidBody3D>(entity).useGravity = false;
    sim.world.WriteComponent<PhysicsVelocity3D>(entity).linear = {2, 0, 0}; sim.Tick();
    const auto initial = sim.Bridge().GetBody3D(entity);
    sim.world.WriteComponent<RigidBody3D>(entity).mass = 5; sim.Prepare();
    EXPECT_EQ(sim.Bridge().GetBody3D(entity), initial);
    sim.world.WriteComponent<Collider3D>(entity).shapes[0].halfExtents = {1, 1, 1}; sim.Prepare();
    const auto changed = sim.Bridge().GetBody3D(entity); EXPECT_NE(changed, initial);
    Physics::BodyState state; ASSERT_TRUE(sim.scene.PeekPhysicsWorld()->GetState(changed, state));
    EXPECT_NEAR(state.velocity.x, 2, 0.001f); EXPECT_GT(state.position.x, 0); EXPECT_NEAR(state.mass, 5, 0.001f);
    EXPECT_FALSE(sim.scene.PeekPhysicsWorld()->IsValid(initial));
}
TEST(ECSPhysics, RejectedNativeGeometryRetainsThePreviousActorWithoutLeakingACandidate)
{
    Simulation sim; const auto entity = sim.Add2D(); sim.world.WriteComponent<RigidBody2D>(entity).gravityScale = 0;
    sim.Prepare(); const auto native = sim.scene.PeekPhysicsWorld2D(); ASSERT_TRUE(native);
    const auto original = sim.Bridge().GetBody2D(entity); ASSERT_TRUE(original.IsValid());
    auto& shape = sim.world.WriteComponent<Collider2D>(entity).shapes[0];
    shape.shape = PhysicsShape2D::Polygon; shape.vertices = {{0, 0}, {1, 0}, {2, 0}};
    sim.Prepare(); EXPECT_FALSE(sim.Bridge().Diagnostics().empty());
    EXPECT_EQ(sim.Bridge().GetBody2D(entity), original); EXPECT_TRUE(native->IsValid(original));
    EXPECT_EQ(native->GetStatistics().bodyCount, 1u); EXPECT_EQ(native->GetStatistics().shapeCount, 1u);
}
TEST(ECSPhysics, InvalidSettingsAndNonuniformDynamicParentsProduceDiagnosticsAndNoActor)
{
    Simulation sim;
    const auto entity = sim.Add3D(); sim.world.WriteComponent<RigidBody3D>(entity).mass = -1;
    const auto parent = sim.world.CreateEntity(); AddTransform(sim.world, parent, {{}, {0, 0, 0, 1}, {2, 1, 1}});
    const auto child = sim.Add2D(); SetTransformParent(sim.world, child, parent);
    sim.Prepare(); EXPECT_FALSE(sim.Bridge().GetBody3D(entity).IsValid()); EXPECT_FALSE(sim.Bridge().GetBody2D(child).IsValid());
    EXPECT_GE(sim.Bridge().Diagnostics().size(), 2u);
}
TEST(ECSPhysics, SceneSwitchStopAndSceneDestructionReleaseOnlyOwnedActors)
{
    World world; Scene first, second; PhysicsWorldBridge bridge(world); bridge.AttachScene(first);
    const auto entity = world.CreateEntity(); AddTransform(world, entity); world.AddComponent<Collider2D>(entity);
    bridge.BeforeStep(); const auto native = first.PeekPhysicsWorld2D(); const auto old = bridge.GetBody2D(entity);
    const auto external = native->CreateBody();
    bridge.AttachScene(second); EXPECT_FALSE(native->IsValid(old)); EXPECT_TRUE(native->IsValid(external));
    bridge.BeforeStep(); EXPECT_NE(bridge.GetBody2D(entity).world, old.world);
    bridge.Stop(); EXPECT_EQ(second.PeekPhysicsWorld2D()->GetStatistics().bodyCount, 0u);
    auto temporary = std::make_unique<Scene>(); bridge.AttachScene(*temporary); bridge.BeforeStep();
    temporary.reset(); EXPECT_NO_THROW(bridge.BeforeStep()); EXPECT_FALSE(bridge.GetBody2D(entity).IsValid());
}
class PhysicsImpulseSystem final : public System
{
public:
    explicit PhysicsImpulseSystem(Entity target) : entity(target) {}
    void OnUpdate(SystemContext& context) override
    {
        PhysicsCommand3D command; command.entity = entity; command.value = {4, 0, 0}; command.mode = Physics::ForceMode::VelocityChange;
        context.world.WriteResource<PhysicsCommands>().spatial.push_back(command);
    }
    Entity entity;
};
TEST(ECSPhysics, WorkerSystemsQueueCommandsThroughDeclaredResourcesAndStaleTargetsAreRejected)
{
    ECSTest::JobSystemScope jobs;
    Simulation sim; const auto entity = sim.Add3D(); sim.world.WriteComponent<RigidBody3D>(entity).useGravity = false;
    SystemDescription description; description.name = "Physics impulse"; description.phase = SystemPhase::FixedSimulation;
    description.mainThread = false; description.WritesResource<PhysicsCommands>(sim.world);
    sim.world.Systems().RegisterSystem<PhysicsImpulseSystem>(description, entity);
    sim.Prepare();
    EXPECT_TRUE(sim.world.ReadResource<PhysicsCommands>().spatial.empty());
    EXPECT_EQ(sim.scene.PeekPhysicsWorld()->GetStatistics().stepIndex, 0u);
    sim.scene.SimulatePhysics(1.f / 60); sim.runtime.RunPhase(SystemPhase::PostPhysics, {});
    EXPECT_NEAR(sim.scene.PeekPhysicsWorld()->GetVelocity(sim.Bridge().GetBody3D(entity)).x, 4, 0.001f);
    sim.world.DestroyEntity(entity); sim.Prepare();
    EXPECT_FALSE(sim.Bridge().Diagnostics().empty());
    EXPECT_EQ(sim.scene.PeekPhysicsWorld()->GetStatistics().bodyCount, 0u);
}
TEST(ECSPhysics, WorkerThreadsAndActiveQueriesCannotMutateTheHostPhysicsWorld)
{
    Simulation sim; const auto entity = sim.Add3D(); sim.Prepare();
    auto future = std::async(std::launch::async, [&] { EXPECT_THROW(sim.Bridge().BeforeStep(), std::logic_error); }); future.get();
    sim.world.Query<Read<LocalTransform>>().Each([&](Entity, const LocalTransform&) { EXPECT_THROW(sim.Bridge().BeforeStep(), std::logic_error); });
    EXPECT_TRUE(sim.Bridge().GetBody3D(entity).IsValid());
}
TEST(ECSPhysics, CallbackDeferralQueuesRemovalAndOwnerSafePointsRejectNestedSynchronization)
{
    Simulation sim; const auto entity = sim.Add3D(); sim.Prepare();
    auto native = sim.scene.PeekPhysicsWorld(); const auto handle = sim.Bridge().GetBody3D(entity);
    {
        Scene::PhysicsMutationDeferral deferral(sim.scene);
        EXPECT_THROW(sim.Bridge().BeforeStep(), std::logic_error);
        sim.world.DestroyEntity(entity); sim.Bridge().Prune();
        EXPECT_TRUE(native->IsValid(handle)); EXPECT_GT(sim.scene.GetPendingPhysicsCommandCount(), 0u);
    }
    sim.scene.SimulatePhysics(1.f / 60); EXPECT_FALSE(native->IsValid(handle));
    auto future = std::async(std::launch::async, [&] { EXPECT_THROW(sim.Bridge().Stop(), std::logic_error); }); future.get();
}
TEST(ECSPhysics, RealAuthoringBakesCompoundsDynamicsVelocitiesAndDisabledBodies)
{
    World schemas; RegisterTransformComponents(schemas); RegisterPhysicsComponents(schemas);
    BakingPipeline pipeline(schemas.GetRegistryLifetime()); RegisterTransformBaker(pipeline); RegisterPhysicsBakers(pipeline);
    Scene authoring;
    auto& spatial = authoring.CreateGameObject("3D");
    auto* body = spatial.AddComponent<Engine::RigidbodyComponent>(); body->SetMass(7); body->SetUseGravity(false); body->SetVelocity({2, 0, 0});
    spatial.AddComponent<Engine::PhysicsColliderComponent>();
    auto& child = authoring.CreateGameObject("compound child"); child.SetParent(spatial);
    child.GetTransform()->SetLocalPosition({3, 0, 0}); child.AddComponent<Engine::PhysicsColliderComponent>();
    auto& planar = authoring.CreateGameObject("2D");
    auto* body2 = planar.AddComponent<Engine::Rigidbody2DComponent>(); body2->SetMass(4); body2->SetEnabled(false);
    planar.AddComponent<Engine::PhysicsCollider2DComponent>()->SetSize({4, 2});
    const auto result = pipeline.Bake(CaptureSceneBakingSources(authoring));
    ASSERT_TRUE(result.succeeded) << testing::PrintToString(result.diagnostics);
    Simulation sim;
    const auto loaded = WorldArchive::Instantiate(sim.world, *result.artifact); ASSERT_EQ(loaded.entities.size(), 3u);
    sim.Prepare();
    EXPECT_EQ(sim.scene.PeekPhysicsWorld()->GetStatistics().bodyCount, 1u);
    EXPECT_EQ(sim.scene.PeekPhysicsWorld()->GetStatistics().shapeCount, 2u);
    EXPECT_FALSE(sim.scene.PeekPhysicsWorld2D());
    sim.world.Query<Read<Collider2D>, OptionalRead<RigidBody2D>>().Each([&](Entity entity, const Collider2D& collider, const RigidBody2D*) {
        EXPECT_FALSE(sim.world.IsEnabled<RigidBody2D>(entity)); EXPECT_FLOAT_EQ(collider.shapes[0].halfExtents[0], 2);
    });
}
TEST(ECSPhysics, SleepingBodiesPublishActivationOnlyAfterTheirNativeStateChanges)
{
    Simulation sim; const auto a = sim.Add3D(), b = sim.Add2D({3, 0, 0});
    auto& body3 = sim.world.WriteComponent<RigidBody3D>(a); body3.useGravity = false; body3.startAwake = false;
    auto& body2 = sim.world.WriteComponent<RigidBody2D>(b); body2.gravityScale = 0; body2.startAwake = false;
    sim.Tick(); EXPECT_TRUE(sim.world.ReadResource<PhysicsEvents>().activation3D.empty());
    EXPECT_TRUE(sim.world.ReadResource<PhysicsEvents>().activation2D.empty());
    PhysicsCommand3D wake3; wake3.entity = a; wake3.value = {2, 0, 0}; wake3.mode = Physics::ForceMode::VelocityChange;
    PhysicsCommand2D wake2; wake2.entity = b; wake2.value = {2, 0}; wake2.mode = Physics::ForceMode2D::VelocityChange;
    sim.world.WriteResource<PhysicsCommands>().spatial.push_back(wake3);
    sim.world.WriteResource<PhysicsCommands>().planar.push_back(wake2); sim.Tick();
    ASSERT_EQ(sim.world.ReadResource<PhysicsEvents>().activation3D.size(), 1u);
    ASSERT_EQ(sim.world.ReadResource<PhysicsEvents>().activation2D.size(), 1u);
    EXPECT_TRUE(sim.world.ReadResource<PhysicsEvents>().activation3D[0].awake);
    EXPECT_EQ(sim.world.ReadResource<PhysicsEvents>().activation2D[0].entity, b);
}
TEST(ECSPhysics, ActualPlaySessionPauseStepStopAndRestartUseTheSameSceneSimulationClock)
{
    NLS::Scripting::ScriptRuntime scripts; ASSERT_TRUE(scripts.Initialize({}).Succeeded());
    NLS::Engine::SceneManager scenes;
    NLS::Scripting::RuntimePlaySession session; Entity entity;
    session.EnableECS([&](RuntimeWorld& runtime, Scene&) {
        runtime.EnablePhysics(); auto& world = runtime.GetWorld(); entity = world.CreateEntity();
        AddTransform(world, entity, {{0, 5, 0}}); world.AddComponent<RigidBody2D>(entity); world.AddComponent<Collider2D>(entity);
    });
    std::string error; ASSERT_TRUE(session.ConfigurePhysicsTiming({0.02, 8, 0.25}, error)) << error;
    ASSERT_TRUE(session.Begin(scripts, scenes, 8801).Succeeded()); scenes.GetCurrentScene()->Play();
    session.Tick(0.04f);
    auto native = scenes.GetCurrentScene()->PeekPhysicsWorld2D(); ASSERT_TRUE(native);
    const auto oldBody = session.GetECS()->GetPhysics()->GetBody2D(entity);
    const auto firstWorld = entity.world;
    EXPECT_EQ(native->GetStatistics().stepIndex, 2u);
    session.SetPaused(true); session.Tick(1); EXPECT_EQ(native->GetStatistics().stepIndex, 2u);
    session.Step(); EXPECT_EQ(native->GetStatistics().stepIndex, 3u);
    ASSERT_TRUE(session.End().Succeeded()); EXPECT_FALSE(native->IsValid(oldBody));
    scenes.LoadEmptyScene(); ASSERT_TRUE(session.Begin(scripts, scenes, 8802).Succeeded());
    EXPECT_NE(entity.world, firstWorld); EXPECT_TRUE(session.End().Succeeded());
}
}
