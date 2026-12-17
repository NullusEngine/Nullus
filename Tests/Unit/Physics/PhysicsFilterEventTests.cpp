#include <gtest/gtest.h>
#include <Physics/PhysicsCommandBuffer.h>
#include <Eventing/Event.h>
#include <array>
#include <cmath>
#include <future>
#include <chrono>

namespace
{
using namespace NLS::Physics;
std::shared_ptr<PhysicsWorld> SpatialWorld()
{ std::string error; auto world=PhysicsWorld::Create(error); EXPECT_TRUE(world)<<error; return world; }
std::shared_ptr<PhysicsWorld2D> PlanarWorld()
{ std::string error; auto world=PhysicsWorld2D::Create(error); EXPECT_TRUE(world)<<error; return world; }
BodyHandle Box3D(const std::shared_ptr<PhysicsWorld>& world,bool dynamic,NLS::Maths::Vector3 position,uint32_t layers,uint64_t owner,bool trigger=false)
{
    BodySettings body; body.dynamic=dynamic; body.kinematic=false; body.position=position; body.useGravity=dynamic;
    const auto handle=world->CreateBody(body); ShapeSettings shape; shape.layer=layers; shape.owner=owner; shape.trigger=trigger; shape.restitution=0; shape.subShapeId=uint32_t(owner);
    EXPECT_TRUE(world->AttachBox(handle,{0.5f,0.5f,0.5f},shape).IsValid()); return handle;
}
BodyHandle2D Box2D(const std::shared_ptr<PhysicsWorld2D>& world,bool dynamic,NLS::Maths::Vector2 position,uint32_t layers,uint64_t owner,bool trigger=false)
{
    BodySettings2D body; body.type=dynamic?BodyType2D::Dynamic:BodyType2D::Static; body.position=position;
    const auto handle=world->CreateBody(body); ShapeSettings2D shape; shape.layers=layers; shape.owner=owner; shape.trigger=trigger; shape.subShapeId=uint32_t(owner);
    EXPECT_TRUE(world->AddBox(handle,{0.5f,0.5f},shape).IsValid()); return handle;
}
}

TEST(PhysicsFilterEventTests, MatrixDefaultsSymmetryBit31AndMultipleCategoriesHaveDefinedSemantics)
{
    CollisionLayerMatrix matrix; EXPECT_TRUE(matrix.IsValid()); EXPECT_TRUE(matrix.Allows(1,0x80000000u)); EXPECT_FALSE(matrix.Allows(0,1));
    ASSERT_TRUE(matrix.Set(0,31,false)); EXPECT_FALSE(matrix.Allows(1,0x80000000u)); EXPECT_FALSE(matrix.Allows(0x80000000u,1));
    EXPECT_TRUE(matrix.Allows(3,0x80000000u)); const auto before=matrix; EXPECT_FALSE(matrix.Set(32,0,false)); EXPECT_EQ(matrix,before);
    matrix.rows[0]=0; EXPECT_FALSE(matrix.IsValid());
}

TEST(PhysicsFilterEventTests, SpatialLayerChangesRefilterExistingContactsWakeBodiesAndKeepQueriesCompatible)
{
    auto world=SpatialWorld(); ASSERT_TRUE(world); Box3D(world,false,{0,-0.5f,0},1,900); const auto body=Box3D(world,true,{0,0.49f,0},2,20);
    world->Step(1.f/60); auto events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Enter);
    ASSERT_TRUE(world->SetAwake(body,false)); world->Step(1.f/60); world->TakeContactEvents(); world->TakeActivationEvents();
    CollisionLayerMatrix matrix; ASSERT_TRUE(matrix.Set(0,1,false)); ASSERT_TRUE(world->SetCollisionLayers(matrix)); world->Step(1.f/60);
    events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Exit);
    const auto wakes=world->TakeActivationEvents(); ASSERT_EQ(wakes.size(),1u); EXPECT_TRUE(wakes[0].awake); EXPECT_EQ(wakes[0].body,body);
    for(int i=0;i<60;++i) { world->Step(1.f/60); world->TakeContactEvents(); } BodyState state; ASSERT_TRUE(world->GetState(body,state)); EXPECT_LT(state.position.y,-1);
    QueryHit hit; QueryFilter filter; filter.layers=1; ASSERT_TRUE(world->Read(filter)->Raycast({0,3,0},{0,-1,0},5,hit)); EXPECT_EQ(hit.owner,900u);
    ASSERT_TRUE(world->SetCollisionLayers(CollisionLayerMatrix{})); ASSERT_TRUE(world->SetTransform(body,{0,0.49f,0},NLS::Maths::Quaternion::Identity)); ASSERT_TRUE(world->SetVelocity(body,{0,0,0}));
    world->Step(1.f/60); events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Enter);
}

TEST(PhysicsFilterEventTests, PlanarLayerChangesRefilterSleepingContactsAndPreserveQueryLayerMeaning)
{
    auto world=PlanarWorld(); ASSERT_TRUE(world); Box2D(world,false,{0,-0.5f},1,900); const auto body=Box2D(world,true,{0,0.49f},2,20);
    world->Step(1.f/60); auto events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Enter);
    ASSERT_TRUE(world->SetAwake(body,false)); world->Step(1.f/60); world->TakeContactEvents(); world->TakeActivationEvents();
    CollisionLayerMatrix matrix; ASSERT_TRUE(matrix.Set(0,1,false)); ASSERT_TRUE(world->SetCollisionLayers(matrix)); world->Step(1.f/60);
    events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Exit);
    auto activation=world->TakeActivationEvents(); ASSERT_EQ(activation.size(),1u); EXPECT_TRUE(activation[0].awake);
    for(int i=0;i<60;++i) { world->Step(1.f/60); world->TakeContactEvents(); } BodyState2D state; ASSERT_TRUE(world->GetState(body,state)); EXPECT_LT(state.position.y,-1);
    QueryFilter2D filter; filter.layers=1; QueryHit2D hit; ASSERT_TRUE(world->Read(filter)->Raycast({0,3},{0,-1},5,hit)); EXPECT_EQ(hit.owner,900u);
    ASSERT_TRUE(world->SetCollisionLayers(CollisionLayerMatrix{})); ASSERT_TRUE(world->SetTransform(body,{0,0.49f},0)); ASSERT_TRUE(world->SetVelocity(body,{0,0}));
    world->Step(1.f/60); events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Enter);
}

TEST(PhysicsFilterEventTests, PlanarContactsAggregateOwnersCarryRealSamplesAndSleepStayThenExit)
{
    auto world=PlanarWorld(); ASSERT_TRUE(world); BodySettings2D floor; floor.position={0,-0.5f}; ShapeSettings2D surface; surface.owner=900; surface.subShapeId=90;
    ASSERT_TRUE(world->AddBox(world->CreateBody(floor),{5,0.5f},surface).IsValid()); BodySettings2D moving; moving.type=BodyType2D::Dynamic; moving.position={0,0.49f}; const auto body=world->CreateBody(moving);
    ShapeSettings2D shape; shape.owner=20; shape.subShapeId=7; shape.offset={-1,0}; const auto a=world->AddBox(body,{0.5f,0.5f},shape); shape.offset={1,0}; shape.subShapeId=19; const auto b=world->AddBox(body,{0.5f,0.5f},shape); ASSERT_TRUE(a.IsValid()); ASSERT_TRUE(b.IsValid());
    world->Step(1.f/60); auto events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); const auto first=events[0]; EXPECT_EQ(first.phase,ContactPhase::Enter); EXPECT_EQ(first.firstOwner,20u); EXPECT_EQ(first.secondOwner,900u); EXPECT_EQ(first.secondSubShapeId,90u); EXPECT_TRUE(first.firstSubShapeId==7 || first.firstSubShapeId==19);
    ASSERT_TRUE(first.hasContactData); EXPECT_TRUE(first.hasImpulseData); EXPECT_GT(first.pointCount,0u); EXPECT_GT(first.points[0].normal.y,0.9f); EXPECT_TRUE(std::isfinite(first.points[0].position.x)); EXPECT_NEAR(first.points[0].position.y,0,0.03f); EXPECT_GE(first.points[0].impulse.y,0);
    for(int i=0;i<40;++i) { world->Step(1.f/60); events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Stay); }
    ASSERT_TRUE(world->SetAwake(body,false)); world->Step(1.f/60); events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Stay); EXPECT_FALSE(events[0].hasContactData); EXPECT_FALSE(events[0].hasImpulseData); EXPECT_EQ(events[0].pointCount,0u);
    ASSERT_TRUE(world->Remove(a)); world->Step(1.f/60); events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Stay);
    ASSERT_TRUE(world->Remove(body)); world->Step(1.f/60); events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Exit); EXPECT_FALSE(events[0].hasContactData);
}

TEST(PhysicsFilterEventTests, PlanarTriggerCompoundAggregationAndMatrixIgnoreChangesProduceEnterStayExit)
{
    auto world=PlanarWorld(); ASSERT_TRUE(world); BodySettings2D sensor; ShapeSettings2D shape; shape.owner=100; shape.trigger=true; shape.layers=1;
    const auto trigger=world->CreateBody(sensor); shape.offset={-0.25f,0}; ASSERT_TRUE(world->AddBox(trigger,{1,1},shape).IsValid()); shape.offset={0.25f,0}; ASSERT_TRUE(world->AddCircle(trigger,1,shape).IsValid());
    BodySettings2D visitor; visitor.type=BodyType2D::Dynamic; visitor.gravityScale=0; const auto body=world->CreateBody(visitor); shape.trigger=false; shape.owner=200; shape.layers=2; shape.offset={0,0}; ASSERT_TRUE(world->AddCircle(body,0.2f,shape).IsValid());
    world->Step(1.f/60); auto events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_TRUE(events[0].trigger); EXPECT_FALSE(events[0].hasContactData); EXPECT_EQ(events[0].phase,ContactPhase::Enter);
    world->Step(1.f/60); events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Stay);
    ASSERT_TRUE(world->SetCollisionIgnored(trigger,body,true)); world->Step(1.f/60); events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Exit);
    ASSERT_TRUE(world->SetCollisionIgnored(trigger,body,false)); world->Step(1.f/60); events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Enter);
    CollisionLayerMatrix matrix; matrix.Set(0,1,false); ASSERT_TRUE(world->SetCollisionLayers(matrix)); world->Step(1.f/60); events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Exit);
    ASSERT_TRUE(world->SetCollisionLayers(CollisionLayerMatrix{})); world->Step(1.f/60); events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Enter);
}

TEST(PhysicsFilterEventTests, IgnoredPairsRejectForeignStaleAndSameBodiesAndNeverTransferToReusedSlots)
{
    auto spatial=SpatialWorld(),foreign3D=SpatialWorld(); auto planar=PlanarWorld(),foreign2D=PlanarWorld(); ASSERT_TRUE(spatial); ASSERT_TRUE(planar);
    const auto a=spatial->CreateBody(),b=spatial->CreateBody(); ASSERT_TRUE(spatial->SetCollisionIgnored(a,b,true)); EXPECT_TRUE(spatial->IsCollisionIgnored(b,a)); EXPECT_FALSE(spatial->SetCollisionIgnored(a,a,true)); EXPECT_FALSE(spatial->SetCollisionIgnored(a,foreign3D->CreateBody(),true));
    ASSERT_TRUE(spatial->Remove(b)); const auto c=spatial->CreateBody(); EXPECT_EQ(c.index,b.index); EXPECT_NE(c.generation,b.generation); EXPECT_FALSE(spatial->IsCollisionIgnored(a,c)); EXPECT_FALSE(spatial->SetCollisionIgnored(a,b,false));
    const auto x=planar->CreateBody(),y=planar->CreateBody(); ASSERT_TRUE(planar->SetCollisionIgnored(x,y,true)); EXPECT_TRUE(planar->IsCollisionIgnored(y,x)); EXPECT_FALSE(planar->SetCollisionIgnored(x,x,true)); EXPECT_FALSE(planar->SetCollisionIgnored(x,foreign2D->CreateBody(),true));
    ASSERT_TRUE(planar->Remove(y)); const auto z=planar->CreateBody(); EXPECT_EQ(z.index,y.index); EXPECT_NE(z.generation,y.generation); EXPECT_FALSE(planar->IsCollisionIgnored(x,z)); EXPECT_FALSE(planar->SetCollisionIgnored(x,y,false));
}

TEST(PhysicsFilterEventTests, SpatialIgnoredPairsSuppressActualContactsAndTriggersWithoutHidingQueryGeometry)
{
    auto world=SpatialWorld(); ASSERT_TRUE(world); const auto floor=Box3D(world,false,{0,-0.5f,0},1,900); const auto body=Box3D(world,true,{0,0.49f,0},1,20);
    ASSERT_TRUE(world->SetCollisionIgnored(floor,body,true)); world->Step(1.f/60); EXPECT_TRUE(world->TakeContactEvents().empty());
    QueryHit hit; ASSERT_TRUE(world->Read()->Raycast({0,3,0},{0,-1,0},5,hit)); EXPECT_EQ(hit.owner,20u);
    ASSERT_TRUE(world->SetCollisionIgnored(floor,body,false)); world->Step(1.f/60); auto events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Enter);
    const auto trigger=Box3D(world,false,{5,0,0},1,100,true); const auto visitor=Box3D(world,true,{5,0,0},1,200); ASSERT_TRUE(world->SetCollisionIgnored(trigger,visitor,true));
    world->Step(1.f/60); events=world->TakeContactEvents(); for(const auto& event:events) EXPECT_FALSE(event.trigger);
}

TEST(PhysicsFilterEventTests, DeferredFilterCommandsOwnMatricesResolveBodyTicketsAndWaitForReaders)
{
    auto world=PlanarWorld(); ASSERT_TRUE(world); PhysicsCommandBuffer commands(world); const auto first=commands.CreateBody(BodySettings2D{}),second=commands.CreateBody(BodySettings2D{});
    CollisionLayerMatrix matrix; matrix.Set(0,31,false); const auto layers=commands.SetCollisionLayers(matrix); const auto ignore=commands.SetCollisionIgnored(first,second,true); matrix.Set(0,31,true);
    const auto report=commands.Commit(); EXPECT_EQ(report.applied,4u); EXPECT_EQ(commands.GetResult(layers).status,PhysicsCommandStatus::Applied); EXPECT_EQ(commands.GetResult(ignore).status,PhysicsCommandStatus::Applied);
    EXPECT_FALSE(world->GetCollisionLayers().Allows(1,0x80000000u)); EXPECT_TRUE(world->IsCollisionIgnored(commands.GetResult(first).body2D,commands.GetResult(second).body2D));
    commands.SetCollisionLayers(CollisionLayerMatrix{}); auto read=world->Read(); std::promise<void> started; auto future=std::async(std::launch::async,[&]{started.set_value(); return commands.Commit();}); started.get_future().wait();
    EXPECT_EQ(future.wait_for(std::chrono::milliseconds(25)),std::future_status::timeout); read.reset(); EXPECT_EQ(future.get().applied,1u); EXPECT_TRUE(world->GetCollisionLayers().Allows(1,0x80000000u));
}

TEST(PhysicsFilterEventTests, InvalidMatricesRetainBothWorldsAndInvalidateSnapshotsOnlyOnRealFilterChange)
{
    auto spatial=SpatialWorld(); auto planar=PlanarWorld(); ASSERT_TRUE(spatial); ASSERT_TRUE(planar); Box3D(spatial,true,{0,1,0},1,10); Box2D(planar,true,{0,1},1,10);
    auto a=spatial->CaptureState(); auto b=planar->CaptureState(); CollisionLayerMatrix bad; bad.rows[0]=0; EXPECT_FALSE(spatial->SetCollisionLayers(bad)); EXPECT_FALSE(planar->SetCollisionLayers(bad));
    std::string error; EXPECT_TRUE(spatial->RestoreState(a,error)); EXPECT_TRUE(planar->RestoreState(b,error)); CollisionLayerMatrix changed; changed.Set(0,1,false);
    ASSERT_TRUE(spatial->SetCollisionLayers(changed)); ASSERT_TRUE(planar->SetCollisionLayers(changed)); EXPECT_FALSE(spatial->RestoreState(a,error)); EXPECT_FALSE(planar->RestoreState(b,error));
}

TEST(PhysicsFilterEventTests, DynamicActivationTransitionsHaveStepIdentityAndStateRestoreResetsEventHistory)
{
    auto spatial=SpatialWorld(); auto planar=PlanarWorld(); ASSERT_TRUE(spatial); ASSERT_TRUE(planar);
    BodySettings a; a.dynamic=true; a.kinematic=false; a.useGravity=false; const auto body3D=spatial->AddSphere(0.5f,a);
    BodySettings2D b; b.type=BodyType2D::Dynamic; b.gravityScale=0; const auto body2D=planar->CreateBody(b); ASSERT_TRUE(planar->AddCircle(body2D,0.5f).IsValid());
    ASSERT_TRUE(spatial->SetAwake(body3D,false)); ASSERT_TRUE(planar->SetAwake(body2D,false)); spatial->Step(1.f/60); planar->Step(1.f/60);
    auto sleep3D=spatial->TakeActivationEvents(); auto sleep2D=planar->TakeActivationEvents(); ASSERT_EQ(sleep3D.size(),1u); ASSERT_EQ(sleep2D.size(),1u); EXPECT_FALSE(sleep3D[0].awake); EXPECT_FALSE(sleep2D[0].awake); EXPECT_EQ(sleep2D[0].stepIndex,1u);
    spatial->Step(1.f/60); planar->Step(1.f/60); EXPECT_TRUE(spatial->TakeActivationEvents().empty()); EXPECT_TRUE(planar->TakeActivationEvents().empty()); const auto state3D=spatial->CaptureState(); const auto state2D=planar->CaptureState();
    ASSERT_TRUE(spatial->SetAwake(body3D,true)); ASSERT_TRUE(planar->SetAwake(body2D,true)); spatial->Step(1.f/60); planar->Step(1.f/60); auto wake3D=spatial->TakeActivationEvents(); auto wake2D=planar->TakeActivationEvents(); ASSERT_EQ(wake3D.size(),1u); ASSERT_EQ(wake2D.size(),1u); EXPECT_TRUE(wake3D[0].awake); EXPECT_TRUE(wake2D[0].awake);
    std::string error; ASSERT_TRUE(spatial->RestoreState(state3D,error)); ASSERT_TRUE(planar->RestoreState(state2D,error)); spatial->Step(1.f/60); planar->Step(1.f/60); EXPECT_TRUE(spatial->TakeActivationEvents().empty()); EXPECT_TRUE(planar->TakeActivationEvents().empty());
}

TEST(PhysicsFilterEventTests, ContactStateRestoreStartsFreshAndDoesNotReplayPendingNativeEvents)
{
    auto world=PlanarWorld(); ASSERT_TRUE(world); Box2D(world,false,{0,-0.5f},1,900); Box2D(world,true,{0,0.49f},1,20); world->Step(1.f/60); const auto saved=world->CaptureState();
    std::string error; ASSERT_TRUE(world->RestoreState(saved,error)); EXPECT_TRUE(world->TakeContactEvents().empty()); EXPECT_TRUE(world->TakeActivationEvents().empty()); world->Step(1.f/60); auto events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Enter);
}

TEST(PhysicsFilterEventTests, GuardedDispatchRechecksIdentityAndSupportsListenerRemovalDuringCallback)
{
    NLS::Event<int> event; bool alive=true; int delivered=0; const auto callback=[&](int value){EXPECT_EQ(value,7); ++delivered; alive=false; event.RemoveAllListeners();};
    event.AddListener(callback); event.AddListener(callback); event.InvokeGuarded([&]{return alive;},7); EXPECT_EQ(delivered,1); EXPECT_EQ(event.GetListenerCount(),0u);
}
