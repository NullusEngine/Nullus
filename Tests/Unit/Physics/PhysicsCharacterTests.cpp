#include <gtest/gtest.h>
#include <Physics/PhysicsWorld.h>
#include <Physics/PhysicsWorld2D.h>
#include <limits>
#include <cmath>

namespace
{
using namespace NLS;
using namespace Physics;
std::shared_ptr<PhysicsWorld> Space()
{ std::string error; auto world=PhysicsWorld::Create(error); EXPECT_TRUE(world)<<error; return world; }
std::shared_ptr<PhysicsWorld2D> Plane()
{ std::string error; auto world=PhysicsWorld2D::Create(error); EXPECT_TRUE(world)<<error; return world; }
BodyHandle Box3(const std::shared_ptr<PhysicsWorld>& world,Maths::Vector3 p,Maths::Vector3 half,bool dynamic=false,bool kinematic=false)
{ BodySettings b; b.position=p; b.dynamic=dynamic; b.kinematic=kinematic; b.useGravity=false; return world->AddBox(half,b); }
BodyHandle2D Box2(const std::shared_ptr<PhysicsWorld2D>& world,Maths::Vector2 p,Maths::Vector2 half,BodyType2D type=BodyType2D::Static)
{ BodySettings2D b; b.position=p; b.type=type; const auto body=world->CreateBody(b); EXPECT_TRUE(world->AddBox(body,half).IsValid()); return body; }
void Floor3(const std::shared_ptr<PhysicsWorld>& world) { ASSERT_TRUE(Box3(world,{0,-0.5f,0},{20,0.5f,10}).IsValid()); }
void Floor2(const std::shared_ptr<PhysicsWorld2D>& world) { ASSERT_TRUE(Box2(world,{0,-0.5f},{20,0.5f}).IsValid()); }
template<class World> void Ticks(const std::shared_ptr<World>& world,int count=120) { for(int i=0;i<count;++i) world->Step(1.f/60); }
CharacterState3D State(const std::shared_ptr<PhysicsWorld>& world,CharacterHandle handle) { CharacterState3D s; EXPECT_TRUE(world->GetCharacterState(handle,s)); return s; }
CharacterState2D State(const std::shared_ptr<PhysicsWorld2D>& world,CharacterHandle2D handle) { CharacterState2D s; EXPECT_TRUE(world->GetCharacterState(handle,s)); return s; }
}

TEST(PhysicsCharacterTests, SpatialCctOwnsSafeQueryIdentitiesAndProtectsItsNativeCapsule)
{
    auto world=Space(); std::string error; CharacterSettings settings; settings.owner=81; const auto character=world->CreateCharacter({0,1,0},settings,error); ASSERT_TRUE(character.IsValid())<<error;
    const auto state=State(world,character); EXPECT_EQ(state.owner,81u); EXPECT_TRUE(world->IsValid(state.body)); EXPECT_TRUE(world->IsValid(state.shape)); EXPECT_EQ(world->GetCharacterCount(),1u);
    QueryHit hit; ASSERT_TRUE(world->Read()->Raycast({-3,2,0},{1,0,0},6,hit)); EXPECT_EQ(hit.body,state.body); EXPECT_EQ(hit.owner,81u);
    EXPECT_FALSE(world->Remove(state.shape)); EXPECT_FALSE(world->AttachSphere(state.body,1).IsValid()); EXPECT_FALSE(world->UpdateDynamics(state.body,BodySettings{})); EXPECT_FALSE(world->SetTransform(state.body,{},Maths::Quaternion::Identity));
    EXPECT_TRUE(world->Remove(state.body)); EXPECT_FALSE(world->IsValid(character)); EXPECT_FALSE(world->IsValid(state.shape)); EXPECT_EQ(world->GetCharacterCount(),0u);
}
TEST(PhysicsCharacterTests, PlanarMoverOwnsSafeQueryIdentitiesAndProtectsItsNativeCapsule)
{
    auto world=Plane(); std::string error; CharacterSettings settings; settings.owner=82; const auto character=world->CreateCharacter({0,1},settings,error); ASSERT_TRUE(character.IsValid())<<error;
    const auto state=State(world,character); EXPECT_EQ(state.owner,82u); EXPECT_TRUE(world->IsValid(state.body)); EXPECT_TRUE(world->IsValid(state.shape)); EXPECT_EQ(world->GetCharacterCount(),1u);
    QueryHit2D hit; ASSERT_TRUE(world->Read()->Raycast({-3,2},{1,0},6,hit)); EXPECT_EQ(hit.body,state.body); EXPECT_EQ(hit.owner,82u);
    EXPECT_FALSE(world->Remove(state.shape)); EXPECT_FALSE(world->AddCircle(state.body,1).IsValid()); EXPECT_FALSE(world->UpdateDynamics(state.body,BodySettings2D{})); EXPECT_FALSE(world->SetTransform(state.body,{},0)); EXPECT_FALSE(world->SetVelocity(state.body,{2,0}));
    EXPECT_TRUE(world->Remove(state.body)); EXPECT_FALSE(world->IsValid(character)); EXPECT_FALSE(world->IsValid(state.shape)); EXPECT_EQ(world->GetCharacterCount(),0u);
}
TEST(PhysicsCharacterTests, SpatialWalkFallsLandsAndStopsAgainstARealWall)
{
    auto world=Space(); Floor3(world); Box3(world,{2,1,0},{0.1f,1,3}); std::string error; const auto character=world->CreateCharacter({0,2,0},{},error); ASSERT_TRUE(character.IsValid())<<error;
    Ticks(world); auto state=State(world,character); EXPECT_TRUE(state.grounded); EXPECT_NEAR(state.position.y,0,0.08f); EXPECT_TRUE(state.hasGroundData); EXPECT_GT(state.groundNormal.y,0.9f);
    ASSERT_TRUE(world->SetCharacterVelocity(character,{3,0,0})); Ticks(world,90); state=State(world,character); EXPECT_GT(state.position.x,1); EXPECT_LT(state.position.x,1.65f); EXPECT_TRUE(state.blockedSides); EXPECT_TRUE(state.lastMoveValid);
    const auto hits=world->TakeCharacterHits(); EXPECT_FALSE(hits.empty()); for(const auto& hit:hits) { EXPECT_EQ(hit.character,character); EXPECT_GT(hit.stepIndex,0u); }
}
TEST(PhysicsCharacterTests, PlanarWalkFallsLandsAndStopsAgainstARealWall)
{
    auto world=Plane(); Floor2(world); Box2(world,{2,1},{0.1f,1}); std::string error; const auto character=world->CreateCharacter({0,2},{},error); ASSERT_TRUE(character.IsValid())<<error;
    Ticks(world); auto state=State(world,character); EXPECT_TRUE(state.grounded); EXPECT_NEAR(state.position.y,0,0.04f); EXPECT_TRUE(state.hasGroundData); EXPECT_GT(state.groundNormal.y,0.9f);
    ASSERT_TRUE(world->SetCharacterVelocity(character,{3,0})); Ticks(world,90); state=State(world,character); EXPECT_GT(state.position.x,1); EXPECT_LT(state.position.x,1.65f); EXPECT_TRUE(state.blockedSides); EXPECT_TRUE(state.lastMoveValid);
    EXPECT_FALSE(world->TakeCharacterHits().empty());
}
TEST(PhysicsCharacterTests, SpatialJumpConsumesOneRequestAndDetectsTheCeiling)
{
    auto world=Space(); Floor3(world); Box3(world,{0,2.3f,0},{3,0.1f,3}); std::string error; const auto character=world->CreateCharacter({0,0,0},{},error); ASSERT_TRUE(character.IsValid())<<error;
    ASSERT_TRUE(world->JumpCharacter(character,8)); bool ceiling=false; float highest=-1;
    for(int i=0;i<120;++i) { world->Step(1.f/60); const auto state=State(world,character); ceiling|=state.hitCeiling; highest=(std::max)(highest,state.position.y); }
    EXPECT_TRUE(ceiling); EXPECT_GT(highest,0.1f); EXPECT_LT(highest,0.4f); EXPECT_TRUE(State(world,character).grounded); EXPECT_NEAR(State(world,character).position.y,0,0.08f);
}
TEST(PhysicsCharacterTests, PlanarJumpConsumesOneRequestAndDetectsTheCeiling)
{
    auto world=Plane(); Floor2(world); Box2(world,{0,2.3f},{3,0.1f}); std::string error; const auto character=world->CreateCharacter({0,0},{},error); ASSERT_TRUE(character.IsValid())<<error;
    ASSERT_TRUE(world->JumpCharacter(character,8)); bool ceiling=false; float highest=-1;
    for(int i=0;i<120;++i) { world->Step(1.f/60); const auto state=State(world,character); ceiling|=state.hitCeiling; highest=(std::max)(highest,state.position.y); }
    EXPECT_TRUE(ceiling); EXPECT_GT(highest,0.1f); EXPECT_LT(highest,0.4f); EXPECT_TRUE(State(world,character).grounded); EXPECT_NEAR(State(world,character).position.y,0,0.04f);
}
TEST(PhysicsCharacterTests, SpatialStepOffsetClimbsLowGeometryAndRejectsHighObstacles)
{
    std::string error; auto low=Space(),high=Space(); Floor3(low); Floor3(high);
    Box3(low,{1.5f,0.1f,0},{0.4f,0.1f,2}); Box3(high,{1.5f,0.5f,0},{0.4f,0.5f,2});
    const auto a=low->CreateCharacter({0,0,0},{},error); const auto b=high->CreateCharacter({0,0,0},{},error); ASSERT_TRUE(a.IsValid()); ASSERT_TRUE(b.IsValid());
    low->SetCharacterVelocity(a,{2,0,0}); high->SetCharacterVelocity(b,{2,0,0}); Ticks(low,150); Ticks(high,150);
    EXPECT_GT(State(low,a).position.x,3); EXPECT_LT(State(high,b).position.x,1.1f);
}
TEST(PhysicsCharacterTests, PlanarStepOffsetClimbsLowGeometryAndRejectsHighObstacles)
{
    std::string error; auto low=Plane(),high=Plane(); Floor2(low); Floor2(high);
    Box2(low,{1.5f,0.1f},{0.4f,0.1f}); Box2(high,{1.5f,0.5f},{0.4f,0.5f});
    const auto a=low->CreateCharacter({0,0},{},error); const auto b=high->CreateCharacter({0,0},{},error); ASSERT_TRUE(a.IsValid()); ASSERT_TRUE(b.IsValid());
    low->SetCharacterVelocity(a,{2,0}); high->SetCharacterVelocity(b,{2,0});
    Ticks(low,150); Ticks(high,150);
    EXPECT_GT(State(low,a).position.x,3); EXPECT_LT(State(high,b).position.x,1.1f);
}
TEST(PhysicsCharacterTests, SpatialCctFollowsAKinematicPlatformWithoutTransformParenting)
{
    auto world=Space(); const auto platform=Box3(world,{0,0,0},{2,0.2f,2},true,true); std::string error; const auto character=world->CreateCharacter({0,0.2f,0},{},error); ASSERT_TRUE(character.IsValid())<<error; Ticks(world,10);
    for(int i=0;i<90;++i) { ASSERT_TRUE(world->SetKinematicTarget(platform,{float(i+1)/60,0,0},Maths::Quaternion::Identity)); world->Step(1.f/60); }
    const auto state=State(world,character); EXPECT_TRUE(state.grounded); EXPECT_NEAR(state.position.x,1.5f,0.12f); EXPECT_NEAR(state.position.y,0.2f,0.08f); EXPECT_EQ(state.groundBody,platform);
    ASSERT_TRUE(world->Remove(platform)); Ticks(world,30); EXPECT_FALSE(State(world,character).grounded); EXPECT_LT(State(world,character).position.y,0);
}
TEST(PhysicsCharacterTests, PlanarMoverFollowsTranslatedAndRisingPlatformsAndSurvivesRemoval)
{
    auto world=Plane(); const auto platform=Box2(world,{0,0},{2,0.2f},BodyType2D::Kinematic); std::string error; const auto character=world->CreateCharacter({0,0.2f},{},error); ASSERT_TRUE(character.IsValid())<<error; Ticks(world,10);
    ASSERT_TRUE(world->SetVelocity(platform,{1,0.2f})); Ticks(world,90); const auto state=State(world,character); EXPECT_TRUE(state.grounded); EXPECT_NEAR(state.position.x,1.5f,0.06f); EXPECT_NEAR(state.position.y,0.5f,0.06f); EXPECT_EQ(state.groundBody,platform);
    ASSERT_TRUE(world->Remove(platform)); Ticks(world,30); EXPECT_FALSE(State(world,character).grounded); EXPECT_LT(State(world,character).position.y,0);
}
TEST(PhysicsCharacterTests, PlanarMoverFollowsActualPlatformRotationAndPublishesTheRotatedGroundNormal)
{
    auto world=Plane(); const auto platform=Box2(world,{0,0},{2,0.2f},BodyType2D::Kinematic); std::string error;
    const auto character=world->CreateCharacter({1,0.2f},{},error); ASSERT_TRUE(character.IsValid())<<error; Ticks(world,10); ASSERT_TRUE(world->SetVelocity(platform,{},0.1f)); Ticks(world,60);
    const auto state=State(world,character); EXPECT_TRUE(state.grounded); EXPECT_EQ(state.groundBody,platform); EXPECT_GT(state.position.y,0.28f); EXPECT_LT(state.position.x,1); EXPECT_LT(state.groundNormal.x,-0.08f); EXPECT_GT(state.groundNormal.y,0.98f);
}
TEST(PhysicsCharacterTests, SpatialSlopeLimitAllowsWalkableRampsAndRejectsSteepRamps)
{
    for(const float angle:{30.f,60.f})
    {
        auto world=Space(); Floor3(world); const float radians=angle*0.017453292519943295f; const float c=std::cos(radians),s=std::sin(radians);
        BodySettings ramp; ramp.position={3*c+0.1f*s,3*s-0.1f*c,0}; ramp.rotation={0,0,std::sin(radians*0.5f),std::cos(radians*0.5f)}; ASSERT_TRUE(world->AddBox({3,0.1f,2},ramp).IsValid());
        std::string error; CharacterSettings settings; settings.stepOffset=0; const auto character=world->CreateCharacter({-1,0,0},settings,error); ASSERT_TRUE(character.IsValid())<<error; ASSERT_TRUE(world->SetCharacterVelocity(character,{2,0,0})); Ticks(world,120);
        const auto state=State(world,character); EXPECT_TRUE(state.lastMoveValid); if(angle<45) { EXPECT_GT(state.position.x,2); EXPECT_GT(state.position.y,1); EXPECT_TRUE(state.grounded); } else { EXPECT_LT(state.position.x,0.5f); EXPECT_LT(state.position.y,0.4f); }
    }
}
TEST(PhysicsCharacterTests, PlanarSlopeLimitAllowsWalkableRampsAndRejectsSteepRamps)
{
    for(const bool steep:{false,true})
    {
        auto world=Plane(); Floor2(world); const auto body=world->CreateBody(); const std::vector<Maths::Vector2> points=steep?std::vector<Maths::Vector2>{{0,0},{2,0},{2,4}}:std::vector<Maths::Vector2>{{0,0},{4,0},{4,2}};
        ASSERT_TRUE(world->AddConvexPolygon(body,points).IsValid()); CharacterSettings settings; settings.stepOffset=0; std::string error; const auto character=world->CreateCharacter({-1,0},settings,error); ASSERT_TRUE(character.IsValid())<<error;
        ASSERT_TRUE(world->SetCharacterVelocity(character,{2,0})); Ticks(world,120); const auto state=State(world,character); EXPECT_TRUE(state.lastMoveValid);
        if(!steep) { EXPECT_GT(state.position.x,2); EXPECT_GT(state.position.y,0.8f); EXPECT_TRUE(state.grounded); } else { EXPECT_LT(state.position.x,0.5f); EXPECT_LT(state.position.y,0.4f); }
    }
}
TEST(PhysicsCharacterTests, CharacterMasksIgnoreSolidGeometryWhileBothWorldsPublishRealTriggerPhases)
{
    auto world=Space(); auto flat=Plane(); BodySettings wall; wall.position={1,0.9f,0}; ShapeSettings solid; solid.layer=2; ASSERT_TRUE(world->AttachBox(world->CreateBody(wall),{0.1f,1,1},solid).IsValid());
    BodySettings2D wall2; wall2.position={1,0.9f}; const auto body=flat->CreateBody(wall2); ShapeSettings2D solid2; solid2.layers=2; ASSERT_TRUE(flat->AddBox(body,{0.1f,1},solid2).IsValid());
    ShapeSettings trigger; trigger.layer=4; trigger.trigger=true; trigger.owner=91; wall.position={0.5f,0.9f,0}; ASSERT_TRUE(world->AttachBox(world->CreateBody(wall),{0.2f,1,1},trigger).IsValid());
    wall2.position={0.5f,0.9f}; const auto sensor=flat->CreateBody(wall2); ShapeSettings2D trigger2; trigger2.layers=4; trigger2.trigger=true; trigger2.owner=92; ASSERT_TRUE(flat->AddBox(sensor,{0.2f,1},trigger2).IsValid());
    CharacterSettings settings; settings.gravityScale=0; settings.collisionMask=4; settings.owner=81; std::string error; const auto a=world->CreateCharacter({},settings,error); const auto b=flat->CreateCharacter({},settings,error); ASSERT_TRUE(a.IsValid()); ASSERT_TRUE(b.IsValid());
    world->SetCharacterVelocity(a,{2,0,0}); flat->SetCharacterVelocity(b,{2,0}); bool enter=false,exit=false,enter2=false,exit2=false;
    for(int i=0;i<90;++i)
    {
        world->Step(1.f/60); flat->Step(1.f/60);
        for(const auto& event:world->TakeContactEvents()) if(event.trigger) { enter|=event.phase==ContactPhase::Enter; exit|=event.phase==ContactPhase::Exit; EXPECT_TRUE(event.firstOwner==81 || event.secondOwner==81); }
        for(const auto& event:flat->TakeContactEvents()) if(event.trigger) { enter2|=event.phase==ContactPhase::Enter; exit2|=event.phase==ContactPhase::Exit; EXPECT_TRUE(event.firstOwner==81 || event.secondOwner==81); }
    }
    EXPECT_GT(State(world,a).position.x,2.8f); EXPECT_GT(State(flat,b).position.x,2.8f); EXPECT_TRUE(enter); EXPECT_TRUE(exit); EXPECT_TRUE(enter2); EXPECT_TRUE(exit2);
}
TEST(PhysicsCharacterTests, CharactersApplyRealPushForcesToDynamicBodies)
{
    auto spatial=Space(); auto planar=Plane(); Floor3(spatial); Floor2(planar); const auto box=Box3(spatial,{1,0.3f,0},{0.3f,0.3f,0.3f},true); const auto flat=Box2(planar,{1,0.3f},{0.3f,0.3f},BodyType2D::Dynamic);
    std::string error; const auto a=spatial->CreateCharacter({-1,0,0},{},error); const auto b=planar->CreateCharacter({-1,0},{},error); ASSERT_TRUE(a.IsValid()); ASSERT_TRUE(b.IsValid());
    spatial->SetCharacterVelocity(a,{3,0,0}); planar->SetCharacterVelocity(b,{3,0}); Ticks(spatial,60); Ticks(planar,60); BodyState s; BodyState2D p;
    ASSERT_TRUE(spatial->GetState(box,s)); ASSERT_TRUE(planar->GetState(flat,p)); EXPECT_GT(s.position.x,1.2f); EXPECT_GT(p.position.x,1.2f);
}
TEST(PhysicsCharacterTests, ResizingRejectsCeilingOverlapAndPreservesFootAndQueryHandles)
{
    auto world=Space(); auto flat=Plane(); Floor3(world); Floor2(flat); Box3(world,{0,2.3f,0},{3,0.1f,3}); Box2(flat,{0,2.3f},{3,0.1f}); std::string error;
    const auto a=world->CreateCharacter({0,0,0},{},error); const auto b=flat->CreateCharacter({0,0},{},error); ASSERT_TRUE(a.IsValid()); ASSERT_TRUE(b.IsValid()); Ticks(world,5); Ticks(flat,5);
    const auto old=State(world,a); const auto old2=State(flat,b); CharacterSettings settings; settings.height=3;
    EXPECT_FALSE(world->UpdateCharacter(a,settings,error)); EXPECT_FALSE(flat->UpdateCharacter(b,settings,error)); settings.height=1.2f;
    ASSERT_TRUE(world->UpdateCharacter(a,settings,error))<<error; ASSERT_TRUE(flat->UpdateCharacter(b,settings,error))<<error;
    EXPECT_NEAR(State(world,a).position.y,old.position.y,1e-4f); EXPECT_NEAR(State(flat,b).position.y,old2.position.y,1e-4f); EXPECT_EQ(State(world,a).shape,old.shape); EXPECT_EQ(State(flat,b).shape,old2.shape); EXPECT_GT(State(world,a).poseRevision,old.poseRevision); EXPECT_GT(State(flat,b).poseRevision,old2.poseRevision);
}
TEST(PhysicsCharacterTests, TeleportAndStateRestoreSynchronizeNativeGeometryAndClearMovementHistory)
{
    auto world=Space(); auto flat=Plane(); Floor3(world); Floor2(flat); std::string error; const auto a=world->CreateCharacter({0,0,0},{},error); const auto b=flat->CreateCharacter({0,0},{},error); ASSERT_TRUE(a.IsValid()); ASSERT_TRUE(b.IsValid());
    world->SetCharacterVelocity(a,{2,0,0}); flat->SetCharacterVelocity(b,{2,0}); Ticks(world,20); Ticks(flat,20); const auto original=State(world,a); const auto original2=State(flat,b); const auto saved=world->CaptureState(); const auto saved2=flat->CaptureState();
    ASSERT_TRUE(world->TeleportCharacter(a,{8,2,0})); ASSERT_TRUE(flat->TeleportCharacter(b,{8,2})); EXPECT_NEAR(State(world,a).position.x,8,1e-5f); EXPECT_NEAR(State(flat,b).position.x,8,1e-5f);
    QueryFilter f; f.layers=1; QueryHit hit; ASSERT_TRUE(world->Read(f)->Raycast({5,3,0},{1,0,0},6,hit)); EXPECT_EQ(hit.body,State(world,a).body);
    ASSERT_TRUE(world->RestoreState(saved,error))<<error; ASSERT_TRUE(flat->RestoreState(saved2,error))<<error;
    EXPECT_NEAR(State(world,a).position.x,original.position.x,1e-4f); EXPECT_NEAR(State(flat,b).position.x,original2.position.x,1e-4f); EXPECT_EQ(world->GetStatistics().stepIndex,saved.stepIndex); EXPECT_EQ(flat->GetStatistics().stepIndex,saved2.stepIndex); EXPECT_TRUE(world->TakeCharacterHits().empty()); EXPECT_TRUE(flat->TakeCharacterHits().empty());
}
TEST(PhysicsCharacterTests, InvalidInputsForeignHandlesAndRecycledSlotsNeverReachBackendAssertions)
{
    auto world=Space(),other=Space(); auto flat=Plane(),foreign=Plane(); std::string error; CharacterSettings bad; bad.height=0.1f;
    EXPECT_FALSE(world->CreateCharacter({},bad,error).IsValid()); EXPECT_FALSE(flat->CreateCharacter({},bad,error).IsValid());
    const auto a=world->CreateCharacter({},CharacterSettings{},error); const auto b=flat->CreateCharacter({},CharacterSettings{},error); ASSERT_TRUE(a.IsValid()); ASSERT_TRUE(b.IsValid());
    EXPECT_FALSE(other->JumpCharacter(a)); EXPECT_FALSE(foreign->DropCharacter(b)); EXPECT_FALSE(world->SetCharacterVelocity(a,{0,1,0})); EXPECT_FALSE(flat->SetCharacterVelocity(b,{0,1}));
    EXPECT_FALSE(world->TeleportCharacter(a,{std::numeric_limits<float>::infinity(),0,0})); EXPECT_FALSE(flat->TeleportCharacter(b,{std::numeric_limits<float>::quiet_NaN(),0}));
    ASSERT_TRUE(world->Remove(a)); ASSERT_TRUE(flat->Remove(b)); const auto c=world->CreateCharacter({},CharacterSettings{},error); const auto d=flat->CreateCharacter({},CharacterSettings{},error);
    EXPECT_EQ(c.index,a.index); EXPECT_NE(c.generation,a.generation); EXPECT_EQ(d.index,b.index); EXPECT_NE(d.generation,b.generation); EXPECT_FALSE(world->JumpCharacter(a)); EXPECT_FALSE(flat->JumpCharacter(b));
}
TEST(PhysicsCharacterTests, CharacterHitStepIndicesMatchTheStateIncludingTheFirstSimulatedStep)
{
    auto world=Space(); auto flat=Plane(); Floor3(world); Floor2(flat); std::string error; const auto a=world->CreateCharacter({},CharacterSettings{},error); const auto b=flat->CreateCharacter({},CharacterSettings{},error); ASSERT_TRUE(a.IsValid()); ASSERT_TRUE(b.IsValid());
    size_t spatialHits=0,planarHits=0;
    for(uint64_t step=1;step<=6;++step)
    {
        world->Step(1.f/60); flat->Step(1.f/60); EXPECT_EQ(State(world,a).stepIndex,step); EXPECT_EQ(State(flat,b).stepIndex,step);
        const auto hits=world->TakeCharacterHits(); const auto hits2=flat->TakeCharacterHits(); if(step==1) EXPECT_FALSE(hits.empty());
        for(const auto& hit:hits) { ++spatialHits; EXPECT_EQ(hit.stepIndex,step); EXPECT_EQ(hit.character,a); }
        for(const auto& hit:hits2) { ++planarHits; EXPECT_EQ(hit.stepIndex,step); EXPECT_EQ(hit.character,b); }
    }
    EXPECT_GT(spatialHits,0u); EXPECT_GT(planarHits,0u);
}
TEST(PhysicsCharacterTests, RetainedViewsKeepBothCharacterBackendsAliveAfterWrapperDestruction)
{
    std::string error; auto world=Space(); auto flat=Plane(); ASSERT_TRUE(world->CreateCharacter({},CharacterSettings{},error).IsValid()); ASSERT_TRUE(flat->CreateCharacter({},CharacterSettings{},error).IsValid());
    auto read=world->Read(); auto view=flat->Read(); world.reset(); flat.reset(); QueryHit hit; QueryHit2D planar;
    EXPECT_TRUE(read->Raycast({-3,1,0},{1,0,0},6,hit)); EXPECT_TRUE(view->Raycast({-3,1},{1,0},6,planar)); read.reset(); view.reset();
}

TEST(PhysicsOneWayTests, OrdinaryContactsPassFromBelowAndLandFromAbove)
{
    auto world=Plane(); BodySettings2D platform; platform.position={0,-0.1f}; const auto body=world->CreateBody(platform); const auto shape=world->AddBox(body,{4,0.1f}); OneWaySurface2D surface; surface.enabled=true; std::string error; ASSERT_TRUE(world->SetOneWaySurface(shape,surface,error));
    BodySettings2D moving; moving.type=BodyType2D::Dynamic; moving.position={0,-2}; moving.velocity={0,12}; moving.gravityScale=0; const auto visitor=world->CreateBody(moving); ASSERT_TRUE(world->AddCircle(visitor,0.2f).IsValid()); Ticks(world,20);
    BodyState2D state; ASSERT_TRUE(world->GetState(visitor,state)); EXPECT_GT(state.position.y,1); EXPECT_GT(world->GetOneWayDiagnostics().rejectedContacts,0u);
    ASSERT_TRUE(world->SetVelocity(visitor,{0,-3})); moving.gravityScale=1; ASSERT_TRUE(world->UpdateDynamics(visitor,moving)); Ticks(world,120); ASSERT_TRUE(world->GetState(visitor,state)); EXPECT_NEAR(state.position.y,0.2f,0.03f);
}
TEST(PhysicsOneWayTests, ContinuousPreprocessingRejectsFastUpwardImpacts)
{
    auto world=Plane(); const auto ground=Box2(world,{0,-0.05f},{4,0.05f}); const auto shape=world->Read()->OverlapCircle({},1).front().shape; OneWaySurface2D surface; surface.enabled=true; std::string error; ASSERT_TRUE(world->SetOneWaySurface(shape,surface,error));
    BodySettings2D moving; moving.type=BodyType2D::Dynamic; moving.position={0,-1}; moving.velocity={0,300}; moving.gravityScale=0; moving.bullet=true; const auto visitor=world->CreateBody(moving); ASSERT_TRUE(world->AddCircle(visitor,0.1f).IsValid()); world->Step(1.f/60);
    BodyState2D state; ASSERT_TRUE(world->GetState(visitor,state)); EXPECT_GT(state.position.y,1); const auto diagnostics=world->GetOneWayDiagnostics(); EXPECT_GT(diagnostics.preContinuousCalls,0u); EXPECT_GT(diagnostics.rejectedContinuous,0u); EXPECT_EQ(diagnostics.recyclingDisabledBodies,2u); EXPECT_TRUE(world->IsValid(ground));
}
TEST(PhysicsOneWayTests, ActiveDropWakesSleepingContactsAndProducesExitImmediately)
{
    auto world=Plane(); const auto platform=Box2(world,{0,-0.1f},{4,0.1f}); const auto shape=world->Read()->OverlapCircle({},1).front().shape; OneWaySurface2D surface; surface.enabled=true; std::string error; ASSERT_TRUE(world->SetOneWaySurface(shape,surface,error));
    BodySettings2D moving; moving.type=BodyType2D::Dynamic; moving.position={0,0.19f}; const auto visitor=world->CreateBody(moving); ASSERT_TRUE(world->AddCircle(visitor,0.2f).IsValid()); Ticks(world,90); world->TakeContactEvents(); ASSERT_TRUE(world->SetAwake(visitor,false));
    ASSERT_TRUE(world->SetOneWayIgnored(visitor,true)); world->Step(1.f/60); const auto events=world->TakeContactEvents(); ASSERT_EQ(events.size(),1u); EXPECT_EQ(events[0].phase,ContactPhase::Exit); Ticks(world,60); BodyState2D state; ASSERT_TRUE(world->GetState(visitor,state)); EXPECT_LT(state.position.y,-1); EXPECT_TRUE(world->IsValid(platform));
}
TEST(PhysicsOneWayTests, NativeCharacterCanJumpThroughLandAndActivelyDropThroughTheSameSurface)
{
    auto world=Plane(); const auto floor=Box2(world,{0,-0.5f},{20,0.5f}); const auto platform=Box2(world,{0,1.9f},{4,0.1f}); const auto shape=world->Read()->OverlapCircle({0,2},0.2f).front().shape; OneWaySurface2D surface; surface.enabled=true; std::string error; ASSERT_TRUE(world->SetOneWaySurface(shape,surface,error));
    CharacterSettings settings; settings.jumpSpeed=9; const auto character=world->CreateCharacter({0,0},settings,error); ASSERT_TRUE(character.IsValid())<<error; Ticks(world,10); EXPECT_TRUE(State(world,character).grounded);
    ASSERT_TRUE(world->JumpCharacter(character)); Ticks(world,150); EXPECT_TRUE(State(world,character).grounded); EXPECT_NEAR(State(world,character).position.y,2,0.05f);
    ASSERT_TRUE(world->DropCharacter(character,0.5f)); Ticks(world,60); EXPECT_LT(State(world,character).position.y,0.2f); EXPECT_TRUE(State(world,character).grounded); EXPECT_EQ(State(world,character).groundBody,floor); EXPECT_TRUE(world->IsValid(platform));
}
TEST(PhysicsOneWayTests, InvalidSettingsQueryCompatibilityAndGenerationCleanupAreExplicit)
{
    auto world=Plane(); const auto body=Box2(world,{0,0},{3,0.1f}); const auto shape=world->Read()->OverlapCircle({},1).front().shape; OneWaySurface2D surface; surface.enabled=true; std::string error; ASSERT_TRUE(world->SetOneWaySurface(shape,surface,error));
    const auto saved=world->CaptureState(); auto invalid=surface; invalid.normal={}; EXPECT_FALSE(world->SetOneWaySurface(shape,invalid,error)); EXPECT_TRUE(world->RestoreState(saved,error));
    QueryHit2D hit; EXPECT_TRUE(world->Read()->Raycast({0,-3},{0,1},6,hit)); EXPECT_EQ(hit.body,body); ASSERT_TRUE(world->SetOneWayIgnored(body,true)); ASSERT_TRUE(world->Remove(body));
    const auto replacement=Box2(world,{0,0},{3,0.1f}); EXPECT_EQ(replacement.index,body.index); EXPECT_FALSE(world->IsOneWayIgnored(replacement)); EXPECT_EQ(world->GetOneWayDiagnostics().surfaceCount,0u); EXPECT_EQ(world->GetOneWayDiagnostics().recyclingDisabledBodies,0u);
}
TEST(PhysicsOneWayTests, DropIgnoresOneWaySurfacesButCanLandAndJumpFromSolidGroundBeforeTheTimerExpires)
{
    auto world=Plane(); const auto floor=Box2(world,{0,-0.5f},{20,0.5f}); const auto platform=Box2(world,{0,0.15f},{4,0.05f}); std::string error; OneWaySurface2D surface; surface.enabled=true;
    const auto hits=world->Read()->OverlapCircle({0,0.2f},0.02f); ASSERT_EQ(hits.size(),1u); ASSERT_EQ(hits[0].body,platform); ASSERT_TRUE(world->SetOneWaySurface(hits[0].shape,surface,error));
    const auto character=world->CreateCharacter({0,0.2f},{},error); ASSERT_TRUE(character.IsValid())<<error; Ticks(world,10); ASSERT_TRUE(State(world,character).grounded);
    ASSERT_TRUE(world->DropCharacter(character,1)); Ticks(world,30); const auto landed=State(world,character); EXPECT_NEAR(landed.position.y,0,0.025f); EXPECT_TRUE(landed.grounded); EXPECT_EQ(landed.groundBody,floor);
    ASSERT_TRUE(world->JumpCharacter(character)); world->Step(1.f/60); EXPECT_GT(State(world,character).position.y,0.04f); EXPECT_FALSE(State(world,character).grounded);
}
