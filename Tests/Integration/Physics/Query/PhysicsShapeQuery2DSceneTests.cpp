#include <gtest/gtest.h>
#include <Engine/SceneSystem/Scene.h>
#include <Engine/Components/PhysicsCollider2DComponent.h>
#include <Engine/Components/PhysicsCollider2DQueries.h>
#include <Engine/Components/Rigidbody2DComponent.h>
#include <array>

namespace
{
using namespace NLS;
using Engine::PhysicsCollider2DComponent;
using Engine::Rigidbody2DComponent;
using Engine::Scene;
using namespace Physics;
using namespace NLS::Engine;
}

TEST(PhysicsShapeQuery2DSceneTests, ColliderSweepUsesCommittedLocalPoseAndDoesNotSynchronizeAuthoredEdits)
{
    Scene scene; auto& source=scene.CreateGameObject("Source"); source.GetTransform()->SetWorldPosition({3,1,0}); source.GetTransform()->SetWorldRotation({0,0,0.70710678f,0.70710678f});
    auto* collider=source.AddComponent<PhysicsCollider2DComponent>(); collider->SetSize({2,1}); collider->SetCenter({1,0});
    auto& wall=scene.CreateGameObject("Wall"); wall.GetTransform()->SetWorldPosition({8,2,0}); wall.AddComponent<PhysicsCollider2DComponent>()->SetSize({1,8});
    scene.SyncTransforms(); ASSERT_TRUE(collider->IsQueryReady())<<collider->LastError(); auto world=scene.GetPhysicsWorld2D(); const auto revision=world->GetRevision(); const auto step=world->GetStatistics().stepIndex;
    source.GetTransform()->SetWorldPosition({30,1,0}); std::array<ShapeQueryHit2D,1> output;
    { auto read=world->Read(); const auto result=SweepPart(*collider,*read,0,{1,0},10,output); EXPECT_EQ(result.status,ShapeQueryStatus::Success); ASSERT_EQ(result.buffer.count,1u); EXPECT_NEAR(output[0].distance,4,0.015f); EXPECT_TRUE(output[0].hasPointAndNormal); }
    EXPECT_EQ(world->GetRevision(),revision); EXPECT_EQ(world->GetStatistics().stepIndex,step); EXPECT_FLOAT_EQ(source.GetTransform()->GetWorldPosition().x,30);
    scene.SyncTransforms(); auto read=world->Read(); const auto result=SweepPart(*collider,*read,0,{1,0},10,output); EXPECT_EQ(result.status,ShapeQueryStatus::Success); EXPECT_EQ(result.buffer.total,0u);
}

TEST(PhysicsShapeQuery2DSceneTests, CompoundPartsUseActualContoursAndExcludeSiblingCollidersOnTheSameBody)
{
    Scene scene; auto& root=scene.CreateGameObject("Body"); root.AddComponent<Rigidbody2DComponent>()->SetGravityScale(0);
    auto* contour=root.AddComponent<PhysicsCollider2DComponent>(); contour->SetShape(PhysicsCollider2DComponent::EColliderShape::POLYGON); contour->SetVertices({{0,0},{4,0},{4,1},{1,1},{1,4},{0,4}});
    auto& child=scene.CreateGameObject("Sibling"); child.SetParent(root); child.AddComponent<PhysicsCollider2DComponent>()->SetSize({20,20});
    auto& hole=scene.CreateGameObject("In notch"); hole.GetTransform()->SetWorldPosition({3,3,0}); auto* inHole=hole.AddComponent<PhysicsCollider2DComponent>(); inHole->SetShape(PhysicsCollider2DComponent::EColliderShape::CIRCLE); inHole->SetRadius(0.1f);
    auto& inside=scene.CreateGameObject("Inside contour"); inside.GetTransform()->SetWorldPosition({0.5f,0.5f,0}); auto* target=inside.AddComponent<PhysicsCollider2DComponent>(); target->SetSize({0.1f,0.1f});
    scene.Play(); scene.SyncTransforms(); ASSERT_GE(contour->GetShapeHandles().size(),2u); const auto targetOwner=uint64_t(target->GetInstanceID());
    auto read=scene.GetPhysicsWorld2D()->Read(); size_t count=0; std::array<ShapeQueryHit2D,4> output;
    for(size_t part=0;part<contour->GetShapeHandles().size();++part)
    {
        const auto result=OverlapPart(*contour,*read,part,output); EXPECT_EQ(result.status,ShapeQueryStatus::Success); count+=result.buffer.count;
        for(size_t i=0;i<result.buffer.count;++i) EXPECT_EQ(output[i].owner,targetOwner);
    }
    EXPECT_GT(count,0u);
}

TEST(PhysicsShapeQuery2DSceneTests, PartFacadeRejectsForeignViewsBadIndicesAndStaleMembersUntilExplicitSync)
{
    Scene scene; auto* collider=scene.CreateGameObject("Source").AddComponent<PhysicsCollider2DComponent>(); scene.SyncTransforms(); auto world=scene.GetPhysicsWorld2D();
    const auto stale=collider->GetShapeHandle(); std::string error; auto foreign=PhysicsWorld2D::Create(error); ASSERT_TRUE(foreign)<<error;
    std::array<ShapeQueryHit2D,1> output; output[0].owner=991;
    EXPECT_EQ(OverlapPart(*collider,*foreign->Read(),0,output).status,ShapeQueryStatus::InvalidShape);
    EXPECT_EQ(SweepPart(*collider,*world->Read(),99,{1,0},5,output).status,ShapeQueryStatus::InvalidShape); EXPECT_EQ(output[0].owner,991u);
    ASSERT_TRUE(world->Remove(stale)); EXPECT_EQ(OverlapPart(*collider,*world->Read(),0,output).status,ShapeQueryStatus::InvalidShape); EXPECT_EQ(output[0].owner,991u);
    scene.SyncTransforms(); ASSERT_TRUE(collider->IsQueryReady()); EXPECT_NE(collider->GetShapeHandle(),stale); EXPECT_EQ(OverlapPart(*collider,*world->Read(),0,output).status,ShapeQueryStatus::Success);
}

TEST(PhysicsShapeQuery2DSceneTests, NonVolumePartsReturnUnsupportedAndCallerFiltersRemainInControl)
{
    Scene scene; auto& edge=scene.CreateGameObject("Edge"); auto* collider=edge.AddComponent<PhysicsCollider2DComponent>(); collider->SetShape(PhysicsCollider2DComponent::EColliderShape::EDGE); collider->SetVertices({{-1,0},{1,0}});
    auto& sensor=scene.CreateGameObject("Sensor"); sensor.GetTransform()->SetWorldPosition({3,0,0}); auto* target=sensor.AddComponent<PhysicsCollider2DComponent>(); target->SetTrigger(true); scene.SyncTransforms();
    std::array<ShapeQueryHit2D,1> output; auto world=scene.GetPhysicsWorld2D();
    EXPECT_EQ(SweepPart(*collider,*world->Read(),0,{1,0},6,output).status,ShapeQueryStatus::UnsupportedGeometry);
    collider->SetShape(PhysicsCollider2DComponent::EColliderShape::CIRCLE); collider->SetRadius(0.25f); scene.SyncTransforms();
    EXPECT_EQ(SweepPart(*collider,*world->Read(),0,{1,0},6,output).buffer.total,0u);
    QueryFilter2D filter; filter.includeTriggers=true; const auto result=SweepPart(*collider,*world->Read(filter),0,{1,0},6,output); EXPECT_EQ(result.status,ShapeQueryStatus::Success); ASSERT_EQ(result.buffer.count,1u); EXPECT_EQ(output[0].owner,uint64_t(target->GetInstanceID()));
}
