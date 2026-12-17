#include <gtest/gtest.h>
#include <Physics/PhysicsCommandBuffer.h>
#include <future>
#include <chrono>
#include <cmath>
#include <limits>

namespace
{
using namespace NLS;
using namespace Physics;
// Preserve the pre-joint result ABI for existing same-configuration DLL clients.
static_assert(offsetof(PhysicsCommandResult,shapes)==72);
static_assert(offsetof(PhysicsCommandResult,shapes2D)==72+sizeof(std::vector<ShapeHandle>));
static_assert(sizeof(PhysicsCommandResult)==72+sizeof(std::vector<ShapeHandle>)+sizeof(std::vector<ShapeHandle2D>));
std::shared_ptr<PhysicsWorld> Spatial()
{ std::string error; WorldSettings s; s.gravity={}; auto world=PhysicsWorld::Create(s,error); EXPECT_TRUE(world)<<error; return world; }
std::shared_ptr<PhysicsWorld2D> Planar()
{ std::string error; WorldSettings2D s; s.gravity={}; auto world=PhysicsWorld2D::Create(s,error); EXPECT_TRUE(world)<<error; return world; }
BodyHandle Body3(const std::shared_ptr<PhysicsWorld>& world,Maths::Vector3 position={},bool dynamic=true)
{
    BodySettings s; s.dynamic=dynamic; s.kinematic=false; s.useGravity=false; s.position=position;
    return world->AddBox({0.25f,0.25f,0.25f},s);
}
BodyHandle2D Body2(const std::shared_ptr<PhysicsWorld2D>& world,Maths::Vector2 position={},bool dynamic=true)
{
    BodySettings2D s; s.type=dynamic?BodyType2D::Dynamic:BodyType2D::Static; s.position=position;
    auto body=world->CreateBody(s); EXPECT_TRUE(world->AddBox(body,{0.25f,0.25f}).IsValid()); return body;
}
template<class World> void Steps(const std::shared_ptr<World>& world,int count=120)
{ for(int i=0;i<count;++i) world->Step(1.f/60); }
}

TEST(PhysicsJointTests, EverySpatialFamilyCreatesRealNativeConstraintsAndPreservesTypedHandles)
{
    auto world=Spatial(); ASSERT_TRUE(world); const auto a=Body3(world),b=Body3(world,{1,0,0}); std::string error;
    for(auto type:{JointType3D::Fixed,JointType3D::Hinge,JointType3D::Distance,JointType3D::Slider,JointType3D::Point,JointType3D::ConeTwist,JointType3D::SixDof,JointType3D::Spring})
    {
        JointSettings3D s; s.type=type; s.owner=42; const auto joint=world->CreateJoint(a,b,s,error); ASSERT_TRUE(joint.IsValid())<<error;
        EXPECT_TRUE(world->IsValid(joint)); EXPECT_EQ(world->GetJointCount(),1u); JointState3D state; ASSERT_TRUE(world->GetJointState(joint,state));
        EXPECT_EQ(state.first,a); EXPECT_EQ(state.second,b); EXPECT_EQ(state.owner,42u); EXPECT_FALSE(state.hasReactionData);
        JointSettings3D saved; ASSERT_TRUE(world->GetJointSettings(joint,saved)); EXPECT_EQ(saved,s);
        world->Step(1.f/60); EXPECT_TRUE(world->Remove(joint)); EXPECT_FALSE(world->IsValid(joint)); EXPECT_EQ(world->GetJointCount(),0u);
    }
}
TEST(PhysicsJointTests, EveryPlanarFamilyCreatesRealNativeConstraintsIncludingMotorDragAndRope)
{
    auto world=Planar(); ASSERT_TRUE(world); const auto a=Body2(world),b=Body2(world,{1,0}); std::string error;
    for(auto type:{JointType2D::Distance,JointType2D::Revolute,JointType2D::Prismatic,JointType2D::Weld,JointType2D::Motor,JointType2D::Wheel,JointType2D::Drag,JointType2D::Rope})
    {
        JointSettings2D s; s.type=type; s.owner=91; const auto joint=world->CreateJoint(a,b,s,error); ASSERT_TRUE(joint.IsValid())<<error;
        EXPECT_TRUE(world->IsValid(joint)); EXPECT_EQ(world->GetStatistics().jointCount,1u); JointState2D state; ASSERT_TRUE(world->GetJointState(joint,state));
        EXPECT_EQ(state.first,a); EXPECT_EQ(state.second,b); EXPECT_EQ(state.owner,91u); EXPECT_FALSE(state.hasReactionData);
        JointSettings2D saved; ASSERT_TRUE(world->GetJointSettings(joint,saved)); EXPECT_EQ(saved,s);
        world->Step(1.f/60); EXPECT_TRUE(world->Remove(joint)); EXPECT_FALSE(world->IsValid(joint)); EXPECT_EQ(world->GetJointCount(),0u);
    }
}
TEST(PhysicsJointTests, EndpointsRejectForeignStaleSameStaticAndMalformedWorldReferencesBeforeBackendEntry)
{
    auto world=Spatial(),other=Spatial(); auto flat=Planar(),foreign=Planar(); std::string error;
    const auto a=Body3(world),b=Body3(world); const auto x=Body2(flat),y=Body2(flat);
    EXPECT_FALSE(world->CreateJoint(a,Body3(other),{},error).IsValid()); EXPECT_FALSE(world->CreateJoint(a,a,{},error).IsValid());
    EXPECT_FALSE(world->CreateJoint({},b,{},error).IsValid()); EXPECT_FALSE(world->CreateJoint(a,{0,0,0},{},error).IsValid());
    EXPECT_FALSE(world->CreateJoint(Body3(world,{},false),Body3(world,{},false),{},error).IsValid());
    ASSERT_TRUE(world->Remove(b)); EXPECT_FALSE(world->CreateJoint(a,b,{},error).IsValid());
    EXPECT_FALSE(flat->CreateJoint(x,Body2(foreign),{},error).IsValid()); EXPECT_FALSE(flat->CreateJoint(x,x,{},error).IsValid());
    EXPECT_FALSE(flat->CreateJoint({},y,{},error).IsValid()); EXPECT_FALSE(flat->CreateJoint(x,{0,0,0},{},error).IsValid());
    EXPECT_FALSE(flat->CreateJoint(Body2(flat,{},false),Body2(flat,{},false),{},error).IsValid());
    ASSERT_TRUE(flat->Remove(y)); EXPECT_FALSE(flat->CreateJoint(x,y,{},error).IsValid());
}
TEST(PhysicsJointTests, ConnectedBodyRemovalInvalidatesJointsBeforeBackendActorsAndDoesNotTransferSlots)
{
    auto world=Spatial(); auto flat=Planar(); std::string error;
    const auto a=Body3(world),b=Body3(world); const auto c=Body2(flat),d=Body2(flat);
    const auto first=world->CreateJoint(a,b,{},error); const auto second=flat->CreateJoint(c,d,{},error);
    ASSERT_TRUE(first.IsValid()); ASSERT_TRUE(second.IsValid()); ASSERT_TRUE(world->Remove(b)); ASSERT_TRUE(flat->Remove(d));
    EXPECT_FALSE(world->IsValid(first)); EXPECT_FALSE(flat->IsValid(second)); EXPECT_EQ(world->GetJointCount(),0u); EXPECT_EQ(flat->GetJointCount(),0u);
    const auto replacement=world->CreateJoint(a,Body3(world),{},error); const auto planar=flat->CreateJoint(c,Body2(flat),{},error);
    EXPECT_EQ(first.index,replacement.index); EXPECT_NE(first.generation,replacement.generation); EXPECT_FALSE(world->Remove(first));
    EXPECT_EQ(second.index,planar.index); EXPECT_NE(second.generation,planar.generation); EXPECT_FALSE(flat->Remove(second));
    EXPECT_TRUE(world->IsValid(replacement)); EXPECT_TRUE(flat->IsValid(planar));
}
TEST(PhysicsJointTests, FixedAndPointWorldAnchorsHoldTranslationWhilePointAllowsRotation)
{
    auto world=Spatial(); std::string error; const auto fixed=Body3(world,{2,3,4}),point=Body3(world,{-2,0,0});
    JointSettings3D settings; settings.connectedAnchor={2,3,4}; ASSERT_TRUE(world->CreateJoint(fixed,{},settings,error).IsValid())<<error;
    settings.type=JointType3D::Point; settings.connectedAnchor={-2,0,0}; const auto joint=world->CreateJoint(point,{},settings,error); ASSERT_TRUE(joint.IsValid())<<error;
    ASSERT_TRUE(world->ApplyForce(fixed,{4,5,6},ForceMode::Impulse)); ASSERT_TRUE(world->SetAngularVelocity(fixed,{2,3,4})); ASSERT_TRUE(world->SetAngularVelocity(point,{2,3,4})); Steps(world);
    BodyState a,b; ASSERT_TRUE(world->GetState(fixed,a)); ASSERT_TRUE(world->GetState(point,b));
    EXPECT_NEAR(a.position.x,2,0.02f); EXPECT_NEAR(a.position.y,3,0.02f); EXPECT_NEAR(a.position.z,4,0.02f); EXPECT_LT(a.angularVelocity.Length(),0.1f);
    EXPECT_NEAR(b.position.x,-2,0.02f); EXPECT_NEAR(b.position.y,0,0.02f); EXPECT_GT(b.angularVelocity.Length(),0.2f);
    JointState3D state; ASSERT_TRUE(world->GetJointState(joint,state)); EXPECT_NEAR((state.anchor-state.connectedAnchor).Length(),0,0.02f);
}
TEST(PhysicsJointTests, SpatialDistanceAndSpringMaintainLengthAndConvergeToRestLength)
{
    auto world=Spatial(); std::string error; const auto rigid=Body3(world,{2,0,0}),spring=Body3(world,{4,4,0});
    JointSettings3D settings; settings.type=JointType3D::Distance; settings.distance=2;
    ASSERT_TRUE(world->CreateJoint(rigid,{},settings,error).IsValid())<<error;
    settings.type=JointType3D::Spring; settings.connectedAnchor={0,4,0}; settings.distance=1.5f; settings.stiffness=100; settings.damping=20;
    ASSERT_TRUE(world->CreateJoint(spring,{},settings,error).IsValid())<<error;
    ASSERT_TRUE(world->ApplyForce(rigid,{0,2,0},ForceMode::Impulse)); Steps(world,240);
    BodyState a,b; ASSERT_TRUE(world->GetState(rigid,a)); ASSERT_TRUE(world->GetState(spring,b));
    EXPECT_NEAR(a.position.Length(),2,0.04f); EXPECT_NEAR((b.position-Maths::Vector3{0,4,0}).Length(),1.5f,0.08f);
}
TEST(PhysicsJointTests, SpatialHingeMotorReversesInPlaceAndLimitsStopRotation)
{
    auto world=Spatial(); std::string error; const auto a=Body3(world,{},false),b=Body3(world);
    JointSettings3D settings; settings.type=JointType3D::Hinge; settings.enableMotor=true; settings.motorSpeed=2; settings.maxMotorForce=100;
    const auto joint=world->CreateJoint(a,b,settings,error); ASSERT_TRUE(joint.IsValid())<<error; Steps(world,30);
    BodyState state; ASSERT_TRUE(world->GetState(b,state)); EXPECT_GT(state.angularVelocity.x,1.5f);
    settings.motorSpeed=-2; ASSERT_TRUE(world->UpdateJoint(joint,settings,error)); Steps(world,30); ASSERT_TRUE(world->GetState(b,state)); EXPECT_LT(state.angularVelocity.x,-1.5f);
    settings.enableMotor=false; settings.enableLimit=true; settings.lowerLimit=-0.25f; settings.upperLimit=0.25f;
    ASSERT_TRUE(world->UpdateJoint(joint,settings,error)); Steps(world,180); ASSERT_TRUE(world->GetState(b,state));
    EXPECT_LE(2*std::atan2(std::abs(state.rotation.x),std::abs(state.rotation.w)),0.35f); EXPECT_EQ(world->GetJointCount(),1u);
}
TEST(PhysicsJointTests, SpatialSliderMotorRespectsAxisAndLimitsAndD6DrivesARealPose)
{
    auto world=Spatial(); std::string error; const auto a=Body3(world,{},false),slider=Body3(world),driven=Body3(world,{0,3,0});
    JointSettings3D settings; settings.type=JointType3D::Slider; settings.enableLimit=true; settings.lowerLimit=-1; settings.upperLimit=1;
    settings.enableMotor=true; settings.motorSpeed=2; settings.maxMotorForce=100; ASSERT_TRUE(world->CreateJoint(a,slider,settings,error).IsValid())<<error;
    JointSettings3D d6; d6.type=JointType3D::SixDof; d6.motion[0]=JointMotion::Free; d6.connectedAnchor={0,3,0}; d6.drivePosition={-2,0,0}; d6.drives[0]={200,30,1000,true,false};
    const auto joint=world->CreateJoint(driven,{},d6,error); ASSERT_TRUE(joint.IsValid())<<error; Steps(world,240);
    BodyState first,second; ASSERT_TRUE(world->GetState(slider,first)); ASSERT_TRUE(world->GetState(driven,second));
    EXPECT_GT(first.position.x,0.8f); EXPECT_LT(first.position.x,1.05f); EXPECT_NEAR(first.position.y,0,0.02f); EXPECT_NEAR(first.position.z,0,0.02f);
    EXPECT_NEAR(second.position.x,2,0.08f); EXPECT_NEAR(second.position.y,3,0.02f);
    d6.drivePosition={1,0,0}; ASSERT_TRUE(world->UpdateJoint(joint,d6,error)); Steps(world,240); ASSERT_TRUE(world->GetState(driven,second)); EXPECT_NEAR(second.position.x,-1,0.08f);
}
TEST(PhysicsJointTests, ConeTwistRestrictsSwingAndSlerpRejectsConflictingOrLockedAxes)
{
    auto world=Spatial(); std::string error; const auto body=Body3(world); JointSettings3D settings;
    settings.type=JointType3D::ConeTwist; settings.enableLimit=true; settings.swingY=0.2f; settings.swingZ=0.3f;
    ASSERT_TRUE(world->CreateJoint(body,{},settings,error).IsValid())<<error; ASSERT_TRUE(world->SetAngularVelocity(body,{0,3,0})); Steps(world,180);
    BodyState state; ASSERT_TRUE(world->GetState(body,state)); EXPECT_LE(2*std::atan2(std::abs(state.rotation.y),std::abs(state.rotation.w)),0.32f);
    settings.type=JointType3D::SixDof; settings.drives[6]={100,10,1000,true,false}; EXPECT_FALSE(ValidateJointSettings(settings,error));
    settings.motion[3]=settings.motion[4]=settings.motion[5]=JointMotion::Free; EXPECT_TRUE(ValidateJointSettings(settings,error));
    settings.drives[4].enabled=true; EXPECT_FALSE(ValidateJointSettings(settings,error));
}
TEST(PhysicsJointTests, PlanarDistanceSpringAndSlackRopeHaveDistinctPhysicalBehavior)
{
    auto world=Planar(); std::string error; const auto rigid=Body2(world,{2,0}),spring=Body2(world,{4,4}),rope=Body2(world,{0.5f,8});
    JointSettings2D settings; settings.distance=2; ASSERT_TRUE(world->CreateJoint(rigid,{},settings,error).IsValid())<<error;
    settings.enableSpring=true; settings.hertz=3; settings.dampingRatio=1; settings.distance=1.5f; settings.connectedAnchor={0,4};
    ASSERT_TRUE(world->CreateJoint(spring,{},settings,error).IsValid())<<error;
    settings.type=JointType2D::Rope; settings.maxDistance=2; settings.connectedAnchor={0,8}; const auto joint=world->CreateJoint(rope,{},settings,error); ASSERT_TRUE(joint.IsValid())<<error;
    Steps(world,180); BodyState2D a,b,c; ASSERT_TRUE(world->GetState(rigid,a)); ASSERT_TRUE(world->GetState(spring,b)); ASSERT_TRUE(world->GetState(rope,c));
    EXPECT_NEAR(a.position.Length(),2,0.03f); EXPECT_NEAR((b.position-Maths::Vector2{0,4}).Length(),1.5f,0.05f); EXPECT_NEAR(c.position.x,0.5f,0.03f);
    ASSERT_TRUE(world->SetVelocity(rope,{4,0})); Steps(world,90); ASSERT_TRUE(world->GetState(rope,c)); EXPECT_GT((c.position-Maths::Vector2{0,8}).Length(),1.5f); EXPECT_LE((c.position-Maths::Vector2{0,8}).Length(),2.05f);
}
TEST(PhysicsJointTests, PlanarRevoluteAndPrismaticMotorsRespectLimitsAndWheelAllowsSpin)
{
    auto world=Planar(); std::string error; const auto hinge=Body2(world),slider=Body2(world,{0,3}),wheel=Body2(world,{0,6});
    JointSettings2D settings; settings.type=JointType2D::Revolute; settings.enableMotor=true; settings.motorSpeed=3; settings.maxMotorTorque=100;
    const auto joint=world->CreateJoint(hinge,{},settings,error); ASSERT_TRUE(joint.IsValid())<<error; Steps(world,30);
    BodyState2D state; ASSERT_TRUE(world->GetState(hinge,state)); EXPECT_GT(std::abs(state.angularVelocity),2.5f);
    settings.enableMotor=false; settings.enableLimit=true; settings.lowerLimit=-0.3f; settings.upperLimit=0.3f; ASSERT_TRUE(world->UpdateJoint(joint,settings,error));
    settings.type=JointType2D::Prismatic; settings.connectedAnchor={0,3}; settings.enableMotor=true; settings.motorSpeed=-2; settings.lowerLimit=-1; settings.upperLimit=1;
    ASSERT_TRUE(world->CreateJoint(slider,{},settings,error).IsValid())<<error;
    settings.type=JointType2D::Wheel; settings.connectedAnchor={0,6}; settings.enableSpring=true; settings.motorSpeed=3;
    ASSERT_TRUE(world->CreateJoint(wheel,{},settings,error).IsValid())<<error; Steps(world,180);
    ASSERT_TRUE(world->GetState(hinge,state)); EXPECT_LT(std::abs(state.rotation),0.4f);
    ASSERT_TRUE(world->GetState(slider,state)); EXPECT_GT(state.position.x,0.8f); EXPECT_LT(state.position.x,1.05f); EXPECT_NEAR(state.position.y,3,0.03f);
    ASSERT_TRUE(world->GetState(wheel,state)); EXPECT_GT(std::abs(state.angularVelocity),2.5f); EXPECT_NEAR(state.position.y,6,0.03f);
}
TEST(PhysicsJointTests, PlanarWeldPreservesOffsetAndMotorVelocityCanReverseWithoutRebuilding)
{
    auto world=Planar(); std::string error; const auto fixed=Body2(world,{2,0}),motor=Body2(world,{0,4});
    JointSettings2D settings; settings.type=JointType2D::Weld; settings.connectedAnchor={2,0}; ASSERT_TRUE(world->CreateJoint(fixed,{},settings,error).IsValid())<<error;
    ASSERT_TRUE(world->AddForce(fixed,{0,2},ForceMode2D::Impulse)); ASSERT_TRUE(world->SetVelocity(fixed,{0,2},2));
    settings.type=JointType2D::Motor; settings.connectedAnchor={0,4}; settings.enableMotor=true; settings.linearVelocity={-2,0}; settings.angularVelocity=-1;
    const auto joint=world->CreateJoint(motor,{},settings,error); ASSERT_TRUE(joint.IsValid())<<error; Steps(world,90);
    BodyState2D state; ASSERT_TRUE(world->GetState(fixed,state)); EXPECT_NEAR(state.position.x,2,0.03f); EXPECT_NEAR(state.position.y,0,0.03f); EXPECT_NEAR(state.rotation,0,0.03f);
    ASSERT_TRUE(world->GetState(motor,state)); EXPECT_GT(state.velocity.x,1.5f); EXPECT_GT(state.angularVelocity,0.8f);
    settings.linearVelocity={2,0}; settings.angularVelocity=1; ASSERT_TRUE(world->UpdateJoint(joint,settings,error)); Steps(world,60);
    ASSERT_TRUE(world->GetState(motor,state)); EXPECT_LT(state.velocity.x,-1.5f); EXPECT_LT(state.angularVelocity,-0.8f); EXPECT_EQ(world->GetJointCount(),2u);
}
TEST(PhysicsJointTests, DragUsesPositionSpringKeepsRotationFreeAndMovesItsWorldTargetInPlace)
{
    auto world=Planar(); std::string error; const auto body=Body2(world); const auto before=world->GetStatistics().bodyCount;
    ASSERT_TRUE(world->SetVelocity(body,{},2)); JointSettings2D settings; settings.type=JointType2D::Drag; settings.connectedAnchor={3,2}; settings.linearHertz=6;
    const auto joint=world->CreateJoint(body,{},settings,error); ASSERT_TRUE(joint.IsValid())<<error; Steps(world,180);
    JointState2D state; ASSERT_TRUE(world->GetJointState(joint,state)); EXPECT_LT((state.anchor-settings.connectedAnchor).Length(),0.05f);
    BodyState2D motion; ASSERT_TRUE(world->GetState(body,motion)); EXPECT_GT(std::abs(motion.angularVelocity),1.5f); EXPECT_EQ(world->GetStatistics().bodyCount,before);
    const auto saved=world->CaptureState(); ASSERT_TRUE(world->RestoreState(saved,error))<<error;
    settings.connectedAnchor={-2,1}; ASSERT_TRUE(world->UpdateJoint(joint,settings,error)); Steps(world,180);
    ASSERT_TRUE(world->GetJointState(joint,state)); EXPECT_LT((state.anchor-settings.connectedAnchor).Length(),0.05f); EXPECT_EQ(world->GetJointCount(),1u);
}
TEST(PhysicsJointTests, BreakEventsAreOncePerJointAndInvalidateOldSnapshotsWithoutReplayingOnLaterSteps)
{
    std::string error; auto world=PhysicsWorld::Create(error); auto flat=PhysicsWorld2D::Create(error); ASSERT_TRUE(world); ASSERT_TRUE(flat);
    BodySettings spatial; spatial.dynamic=true; spatial.kinematic=false; const auto a=world->AddBox({0.25f,0.25f,0.25f},spatial); const auto b=Body2(flat);
    JointSettings3D settings; settings.breakForce=0.1f; settings.owner=42; const auto first=world->CreateJoint(a,{},settings,error);
    JointSettings2D planar; planar.type=JointType2D::Weld; planar.breakForce=0.01f; planar.owner=91; const auto second=flat->CreateJoint(b,{},planar,error);
    ASSERT_TRUE(first.IsValid()); ASSERT_TRUE(second.IsValid()); const auto saved=world->CaptureState(); const auto saved2=flat->CaptureState(); Steps(world,5); Steps(flat,5);
    const auto one=world->TakeJointBreakEvents(); const auto two=flat->TakeJointBreakEvents(); ASSERT_EQ(one.size(),1u); ASSERT_EQ(two.size(),1u);
    EXPECT_EQ(one[0].joint,first); EXPECT_EQ(one[0].owner,42u); EXPECT_TRUE(one[0].broken); EXPECT_GT(one[0].stepIndex,0u);
    EXPECT_EQ(two[0].joint,second); EXPECT_EQ(two[0].owner,91u); EXPECT_TRUE(two[0].broken); EXPECT_GT(two[0].stepIndex,0u);
    JointState3D s3; JointState2D s2; ASSERT_TRUE(world->GetJointState(first,s3)); ASSERT_TRUE(flat->GetJointState(second,s2)); EXPECT_TRUE(s3.broken); EXPECT_TRUE(s2.broken);
    EXPECT_FALSE(world->RestoreState(saved,error)); EXPECT_FALSE(flat->RestoreState(saved2,error)); EXPECT_FALSE(world->UpdateJoint(first,settings,error)); EXPECT_FALSE(flat->UpdateJoint(second,planar,error));
    Steps(world,5); Steps(flat,5); EXPECT_TRUE(world->TakeJointBreakEvents().empty()); EXPECT_TRUE(flat->TakeJointBreakEvents().empty());
    ASSERT_TRUE(world->Remove(a)); ASSERT_TRUE(flat->Remove(b)); EXPECT_FALSE(world->IsValid(first)); EXPECT_FALSE(flat->IsValid(second));
}
TEST(PhysicsJointTests, InvalidConfigurationRetainsBothNativeConstraintsAndReactionHistoryResetsOnRestore)
{
    const Maths::Quaternion asymmetric{0.1f,0.2f,0.3f,0.9f}; auto different=asymmetric; different.y=0.1f;
    EXPECT_TRUE(asymmetric==asymmetric); EXPECT_FALSE(asymmetric!=asymmetric); EXPECT_FALSE(asymmetric==different); EXPECT_TRUE(asymmetric!=different);
    auto world=Spatial(); auto flat=Planar(); std::string error; const auto body=Body3(world); const auto body2=Body2(flat);
    JointSettings3D a; JointSettings2D b; b.type=JointType2D::Weld;
    const auto first=world->CreateJoint(body,{},a,error); const auto second=flat->CreateJoint(body2,{},b,error); ASSERT_TRUE(first.IsValid()); ASSERT_TRUE(second.IsValid());
    auto bad=a; bad.rotation={0,0,0,0}; EXPECT_FALSE(world->UpdateJoint(first,bad,error)); auto broken=b; broken.lowerLimit=2; broken.upperLimit=-2; EXPECT_FALSE(flat->UpdateJoint(second,broken,error));
    for(float value:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),-1.f})
    { bad=a; bad.breakForce=value; EXPECT_FALSE(world->UpdateJoint(first,bad,error)); broken=b; broken.hertz=value; EXPECT_FALSE(flat->UpdateJoint(second,broken,error)); }
    JointSettings3D current; JointSettings2D current2; ASSERT_TRUE(world->GetJointSettings(first,current)); ASSERT_TRUE(flat->GetJointSettings(second,current2)); EXPECT_EQ(current,a); EXPECT_EQ(current2,b);
    world->Step(1.f/60); flat->Step(1.f/60); const auto saved=world->CaptureState(); const auto saved2=flat->CaptureState(); ASSERT_TRUE(world->RestoreState(saved,error)); ASSERT_TRUE(flat->RestoreState(saved2,error));
    JointState3D state; JointState2D state2; ASSERT_TRUE(world->GetJointState(first,state)); ASSERT_TRUE(flat->GetJointState(second,state2)); EXPECT_FALSE(state.hasReactionData); EXPECT_FALSE(state2.hasReactionData);
}
TEST(PhysicsJointTests, JointCommandsResolveBodyTicketsAndReplaceAtomicallyWithoutChangingLegacyResultLayout)
{
    auto world=Spatial(); PhysicsCommandBuffer commands(world); BodySettings dynamic; dynamic.dynamic=true; dynamic.kinematic=false;
    const auto body=commands.CreateBody(dynamic); commands.AttachShape(body,CollisionGeometry3D{}); JointSettings3D settings;
    const auto created=commands.CreateJoint(body,{},settings); EXPECT_EQ(commands.Commit().applied,3u); const auto old=commands.GetJointResult(created).joint; ASSERT_TRUE(world->IsValid(old));
    settings.type=JointType3D::Hinge; const auto replacement=commands.ReplaceJoint(body,{},created,settings); EXPECT_EQ(commands.Commit().applied,1u);
    const auto live=commands.GetJointResult(replacement).joint; ASSERT_TRUE(world->IsValid(live)); EXPECT_FALSE(world->IsValid(old)); EXPECT_EQ(world->GetJointCount(),1u);
    settings.lowerLimit=5; settings.upperLimit=-5; const auto invalid=commands.ReplaceJoint(body,{},live,settings); EXPECT_EQ(commands.Commit().failed,1u); EXPECT_EQ(commands.GetResult(invalid).error,PhysicsCommandError::BackendRejected); EXPECT_TRUE(world->IsValid(live));
    const auto remove=commands.RemoveJoint(live); EXPECT_EQ(commands.Commit().applied,1u); EXPECT_EQ(commands.GetJointResult(remove).joint,live); EXPECT_FALSE(world->IsValid(live));
    EXPECT_TRUE(commands.Reset()); EXPECT_EQ(commands.GetJointResult(replacement).status,PhysicsCommandStatus::Invalid);
}
TEST(PhysicsJointTests, PlanarJointCommandsWaitForReadersRejectWrongDimensionAndClearOnBodyRemoval)
{
    auto world=Planar(); PhysicsCommandBuffer commands(world); BodySettings2D dynamic; dynamic.type=BodyType2D::Dynamic; const auto body=commands.CreateBody(dynamic);
    commands.AttachShape(body,CollisionGeometry2D{}); JointSettings2D settings; settings.type=JointType2D::Drag;
    const auto joint=commands.CreateJoint(body,{},settings); const auto wrong=commands.CreateJoint(body,{},JointSettings3D{}); const auto report=commands.Commit();
    EXPECT_EQ(report.applied,3u); EXPECT_EQ(report.failed,1u); EXPECT_EQ(commands.GetResult(wrong).error,PhysicsCommandError::WrongDimension); const auto handle=commands.GetJointResult(joint).joint2D; ASSERT_TRUE(world->IsValid(handle));
    settings.connectedAnchor={2,0}; commands.UpdateJoint(joint,settings); auto read=world->Read(); std::promise<void> started;
    auto future=std::async(std::launch::async,[&]{started.set_value(); return commands.Commit();}); started.get_future().wait(); EXPECT_EQ(future.wait_for(std::chrono::milliseconds(25)),std::future_status::timeout);
    read.reset(); EXPECT_EQ(future.get().applied,1u); JointSettings2D actual; ASSERT_TRUE(world->GetJointSettings(handle,actual)); EXPECT_EQ(actual.connectedAnchor,settings.connectedAnchor);
    commands.RemoveBody(body); EXPECT_EQ(commands.Commit().applied,1u); EXPECT_FALSE(world->IsValid(handle)); EXPECT_EQ(world->GetJointCount(),0u);
}
TEST(PhysicsJointTests, RetainedQueriesOwnJointsAfterWrapperDestructionAndExpiredCommandsNeverReenterBackend)
{
    auto world=Planar(); std::string error; const auto body=Body2(world); JointSettings2D settings; settings.type=JointType2D::Weld;
    ASSERT_TRUE(world->CreateJoint(body,{},settings,error).IsValid()); PhysicsCommandBuffer commands(world); const auto ticket=commands.CreateJoint(body,{},settings);
    auto read=world->Read(); world.reset(); EXPECT_EQ(commands.Commit().failed,1u); EXPECT_EQ(commands.GetJointResult(ticket).error,PhysicsCommandError::ExpiredWorld); EXPECT_EQ(read->OverlapCircle({},2).size(),1u); read.reset();
    auto spatial=Spatial(); const auto actor=Body3(spatial); ASSERT_TRUE(spatial->CreateJoint(actor,{},JointSettings3D{},error).IsValid());
    auto retained=spatial->Read(); spatial.reset(); QueryHit hit; EXPECT_TRUE(retained->Raycast({0,2,0},{0,-1,0},4,hit)); retained.reset();
}

TEST(PhysicsJointTests, SlerpDriveUsesTheNativeAngularConfigurationAndReachesItsTarget)
{
    auto world=Spatial(); std::string error; const auto a=Body3(world,{},false),b=Body3(world);
    JointSettings3D settings; settings.type=JointType3D::SixDof;
    settings.motion[3]=settings.motion[4]=settings.motion[5]=JointMotion::Free;
    settings.drives[6]={100,10,1000,true,false}; settings.driveRotation={0,std::sin(0.25f),0,std::cos(0.25f)};
    ASSERT_TRUE(world->CreateJoint(a,b,settings,error).IsValid())<<error; Steps(world,180);
    BodyState state; ASSERT_TRUE(world->GetState(b,state));
    const float dot=state.rotation.x*settings.driveRotation.x+state.rotation.y*settings.driveRotation.y+state.rotation.z*settings.driveRotation.z+state.rotation.w*settings.driveRotation.w;
    EXPECT_GT(std::abs(dot),0.995f);
}

TEST(PhysicsJointTests, ConnectedCollisionChangesRefilterBothBackendsWithoutHidingQueryGeometry)
{
    auto world=Spatial(); auto flat=Planar(); std::string error;
    const auto a=Body3(world,{},false),b=Body3(world); const auto c=Body2(flat,{},false),d=Body2(flat);
    JointSettings3D spatial; JointSettings2D planar; planar.type=JointType2D::Weld;
    const auto first=world->CreateJoint(a,b,spatial,error); const auto second=flat->CreateJoint(c,d,planar,error); ASSERT_TRUE(first.IsValid()); ASSERT_TRUE(second.IsValid());
    world->Step(1.f/60); flat->Step(1.f/60); EXPECT_TRUE(world->TakeContactEvents().empty()); EXPECT_TRUE(flat->TakeContactEvents().empty());
    EXPECT_EQ(world->Read()->OverlapSphere(2,{}).size(),2u); EXPECT_EQ(flat->Read()->OverlapCircle({},2).size(),2u);
    spatial.collideConnected=true; planar.collideConnected=true; ASSERT_TRUE(world->UpdateJoint(first,spatial,error)); ASSERT_TRUE(flat->UpdateJoint(second,planar,error));
    world->Step(1.f/60); flat->Step(1.f/60); EXPECT_FALSE(world->TakeContactEvents().empty()); EXPECT_FALSE(flat->TakeContactEvents().empty());
    spatial.collideConnected=false; planar.collideConnected=false; ASSERT_TRUE(world->UpdateJoint(first,spatial,error)); ASSERT_TRUE(flat->UpdateJoint(second,planar,error));
    world->Step(1.f/60); flat->Step(1.f/60); auto spatialExit=world->TakeContactEvents(); auto planarExit=flat->TakeContactEvents();
    ASSERT_EQ(spatialExit.size(),1u); EXPECT_EQ(spatialExit[0].phase,ContactPhase::Exit); ASSERT_EQ(planarExit.size(),1u); EXPECT_EQ(planarExit[0].phase,ContactPhase::Exit);
    ASSERT_TRUE(world->Remove(first)); ASSERT_TRUE(flat->Remove(second)); world->Step(1.f/60); flat->Step(1.f/60);
    EXPECT_FALSE(world->TakeContactEvents().empty()); EXPECT_FALSE(flat->TakeContactEvents().empty());
}

TEST(PhysicsJointTests, MultipleConstraintsKeepCollisionSuppressedUntilTheLastBlockingJointIsRemoved)
{
    auto world=Spatial(); auto flat=Planar(); std::string error;
    const auto a=Body3(world,{},false),b=Body3(world); const auto c=Body2(flat,{},false),d=Body2(flat);
    JointSettings3D settings; JointSettings2D planar; planar.type=JointType2D::Weld;
    const auto first=world->CreateJoint(a,b,settings,error),second=world->CreateJoint(a,b,settings,error);
    const auto one=flat->CreateJoint(c,d,planar,error),two=flat->CreateJoint(c,d,planar,error);
    ASSERT_TRUE(first.IsValid()); ASSERT_TRUE(second.IsValid()); ASSERT_TRUE(one.IsValid()); ASSERT_TRUE(two.IsValid());
    ASSERT_TRUE(world->Remove(first)); ASSERT_TRUE(flat->Remove(one)); world->Step(1.f/60); flat->Step(1.f/60);
    EXPECT_TRUE(world->TakeContactEvents().empty()); EXPECT_TRUE(flat->TakeContactEvents().empty());
    ASSERT_TRUE(world->Remove(second)); ASSERT_TRUE(flat->Remove(two)); world->Step(1.f/60); flat->Step(1.f/60);
    EXPECT_FALSE(world->TakeContactEvents().empty()); EXPECT_FALSE(flat->TakeContactEvents().empty());
}
