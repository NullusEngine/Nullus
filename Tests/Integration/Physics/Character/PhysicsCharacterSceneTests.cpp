#include <gtest/gtest.h>
#include <Engine/Components/CharacterControllerComponent.h>
#include <Engine/Components/CharacterController2DComponent.h>
#include <Engine/Components/PhysicsColliderComponent.h>
#include <Engine/Components/PhysicsCollider2DComponent.h>
#include <Engine/Components/TransformComponent.h>
#include <Engine/SceneSystem/Scene.h>
#include <Engine/SceneSystem/ScenePhysicsCollision.h>
#include <Engine/Serialize/ObjectGraphSerializer.h>
#include <Engine/Serialize/ObjectGraphInstantiator.h>
#include <Engine/Serialize/ObjectGraphWriter.h>
#include <Engine/Serialize/ObjectGraphReader.h>

namespace
{
using namespace NLS;
using namespace Physics;
using namespace NLS::Engine;
using namespace NLS::Engine;
namespace Serialize = NLS::Engine;
void Tick(Scene& scene,int count=1) { for(int i=0;i<count;++i) { scene.FixedUpdate(1.f/60); scene.SimulatePhysics(1.f/60); } }
void Floors(Scene& scene)
{
    auto& floor=scene.CreateGameObject("Floor3"); floor.GetTransform()->SetWorldPosition({0,-0.5f,0}); floor.AddComponent<PhysicsColliderComponent>()->SetSize({20,0.5f,10});
    auto& flat=scene.CreateGameObject("Floor2"); flat.GetTransform()->SetWorldPosition({0,-0.5f,0}); flat.AddComponent<PhysicsCollider2DComponent>()->SetSize({40,1});
}
CharacterControllerComponent* Spatial(Scene& scene,const char* name="Character3",Maths::Vector3 position={})
{ auto& object=scene.CreateGameObject(name); object.GetTransform()->SetWorldPosition(position); return object.AddComponent<CharacterControllerComponent>(); }
CharacterController2DComponent* Planar(Scene& scene,const char* name="Character2",Maths::Vector3 position={4,0,0})
{ auto& object=scene.CreateGameObject(name); object.GetTransform()->SetWorldPosition(position); return object.AddComponent<CharacterController2DComponent>(); }
}

TEST(PhysicsCharacterSceneTests, CharacterOnlyObjectsCreateIndependentQueryWorldsAndSimulateOnlyInPlay)
{
    Scene scene; auto* spatial=Spatial(scene); auto* planar=Planar(scene); scene.SyncTransforms();
    const auto world=scene.GetPhysicsWorld(); const auto flat=scene.GetPhysicsWorld2D();
    ASSERT_TRUE(world->IsValid(spatial->GetCharacterHandle()))<<spatial->LastError(); ASSERT_TRUE(flat->IsValid(planar->GetCharacterHandle()))<<planar->LastError();
    scene.Update(1); EXPECT_EQ(world->GetStatistics().stepIndex,0u); EXPECT_EQ(flat->GetStatistics().stepIndex,0u);
    QueryHit hit; QueryHit2D hit2; ASSERT_TRUE(world->Read()->Raycast({-2,1,0},{1,0,0},4,hit)); ASSERT_TRUE(flat->Read()->Raycast({2,1},{1,0},4,hit2));
    EXPECT_EQ(hit.owner,uint64_t(spatial->GetInstanceID())); EXPECT_EQ(hit2.owner,uint64_t(planar->GetInstanceID()));
    scene.Play(); spatial->Move({2,0,0}); planar->Move({2,0}); Tick(scene,30);
    EXPECT_NEAR(spatial->gameobject()->GetTransform()->GetWorldPosition().x,1,0.05f); EXPECT_NEAR(planar->gameobject()->GetTransform()->GetWorldPosition().x,5,0.05f);
    EXPECT_EQ(world->GetStatistics().stepIndex,30u); EXPECT_EQ(flat->GetStatistics().stepIndex,30u);
}
TEST(PhysicsCharacterSceneTests, ConflictingMotionOwnersAreRejectedAndIntrinsicCapsulesSuppressDuplicateSolids)
{
    Scene scene; auto* character=Spatial(scene); auto* flat=character->gameobject()->AddComponent<CharacterController2DComponent>();
    scene.SyncTransforms(); EXPECT_FALSE(character->GetCharacterHandle().IsValid()); EXPECT_FALSE(flat->GetCharacterHandle().IsValid());
    flat->SetEnabled(false); auto* rigidbody=character->gameobject()->AddComponent<RigidbodyComponent>(); scene.SyncTransforms();
    EXPECT_FALSE(character->GetCharacterHandle().IsValid()); EXPECT_FALSE(rigidbody->GetBodyHandle().IsValid()); rigidbody->SetEnabled(false);
    auto* solid=character->gameobject()->AddComponent<PhysicsColliderComponent>(); auto& child=scene.CreateGameObject("ChildCollider"); child.SetParent(*character->gameobject()); auto* childSolid=child.AddComponent<PhysicsColliderComponent>();
    scene.SyncTransforms(); ASSERT_TRUE(character->GetCharacterHandle().IsValid())<<character->LastError(); EXPECT_FALSE(solid->IsQueryReady()); EXPECT_FALSE(childSolid->IsQueryReady()); EXPECT_FALSE(solid->LastError().empty());
    character->SetEnabled(false); scene.SyncTransforms(); EXPECT_TRUE(solid->IsQueryReady()); EXPECT_TRUE(childSolid->IsQueryReady());
}
TEST(PhysicsCharacterSceneTests, RemovalDuringRetainedReadsDefersNativeCapsuleAndControllerRelease)
{
    Scene scene; auto* spatial=Spatial(scene); auto* planar=Planar(scene); scene.Play(); scene.SyncTransforms();
    const auto world=scene.GetPhysicsWorld(); const auto flat=scene.GetPhysicsWorld2D(); const auto a=spatial->GetCharacterHandle(); const auto b=planar->GetCharacterHandle();
    {
        const Scene::PhysicsMutationDeferral deferred(scene); const auto read=world->Read(); const auto view=flat->Read();
        ASSERT_TRUE(spatial->gameobject()->RemoveComponent(spatial)); ASSERT_TRUE(planar->gameobject()->RemoveComponent(planar)); EXPECT_FALSE(scene.TrySyncTransforms());
        EXPECT_EQ(read->OverlapSphere(3,{}).size(),1u); EXPECT_EQ(view->OverlapCircle({4,0},3).size(),1u);
    }
    scene.SyncTransforms(); EXPECT_FALSE(world->IsValid(a)); EXPECT_FALSE(flat->IsValid(b)); EXPECT_EQ(world->GetCharacterCount(),0u); EXPECT_EQ(flat->GetStatistics().shapeCount,0u);
}
TEST(PhysicsCharacterSceneTests, RepeatedDisablePlayStopAndFinalOwnerCleanupReleaseBothBackends)
{
    auto scene=std::make_unique<Scene>(); auto* spatial=Spatial(*scene); auto* planar=Planar(*scene);
    for(int i=0;i<6;++i)
    {
        scene->Play(); scene->SyncTransforms(); const auto world=scene->GetPhysicsWorld(); const auto flat=scene->GetPhysicsWorld2D();
        ASSERT_EQ(world->GetCharacterCount(),1u); ASSERT_EQ(flat->GetCharacterCount(),1u);
        spatial->SetEnabled(false); planar->SetEnabled(false); scene->SyncTransforms(); EXPECT_EQ(world->GetCharacterCount(),0u); EXPECT_EQ(flat->GetCharacterCount(),0u);
        spatial->SetEnabled(true); planar->SetEnabled(true); scene->SyncTransforms(); EXPECT_EQ(world->GetCharacterCount(),1u); EXPECT_EQ(flat->GetCharacterCount(),1u);
        scene->Stop(); EXPECT_EQ(world->GetStatistics().bodyCount,0u); EXPECT_EQ(flat->GetStatistics().shapeCount,0u); EXPECT_EQ(scene->GetPendingPhysicsCommandCount(),0u);
    }
    scene->SyncTransforms(); const auto world=scene->GetPhysicsWorld(); const auto flat=scene->GetPhysicsWorld2D();
    EXPECT_EQ(world->GetCharacterCount(),1u); EXPECT_EQ(flat->GetCharacterCount(),1u); scene.reset(); EXPECT_EQ(world->GetCharacterCount(),0u); EXPECT_EQ(flat->GetCharacterCount(),0u);
}
TEST(PhysicsCharacterSceneTests, ExplicitTransformEditsTeleportWithVelocityWhileParentMotionPreservesWorldAuthority)
{
    Scene scene; Floors(scene); auto& parent=scene.CreateGameObject("Parent"); parent.AddComponent<RigidbodyComponent>()->SetUseGravity(false);
    auto* character=Spatial(scene); character->gameobject()->SetParent(parent); auto* planar=Planar(scene); planar->gameobject()->SetParent(parent);
    scene.Play(); character->Move({2,0,0}); planar->Move({2,0}); Tick(scene,30);
    const auto original=character->gameobject()->GetTransform()->GetWorldPosition(); const auto original2=planar->gameobject()->GetTransform()->GetWorldPosition(); const auto handle=character->GetCharacterHandle();
    parent.GetTransform()->SetWorldPosition({100,0,0}); scene.SyncTransforms();
    EXPECT_NEAR(character->gameobject()->GetTransform()->GetWorldPosition().x,original.x,1e-4f); EXPECT_NEAR(planar->gameobject()->GetTransform()->GetWorldPosition().x,original2.x,1e-4f);
    character->gameobject()->GetTransform()->SetWorldPosition({8,2,0}); planar->gameobject()->GetTransform()->SetWorldPosition({10,2,0}); scene.SyncTransforms();
    EXPECT_EQ(character->GetCharacterHandle(),handle); CharacterState3D a; CharacterState2D b;
    ASSERT_TRUE(scene.GetPhysicsWorld()->GetCharacterState(handle,a)); ASSERT_TRUE(scene.GetPhysicsWorld2D()->GetCharacterState(planar->GetCharacterHandle(),b)); EXPECT_NEAR(a.position.x,8,1e-4f); EXPECT_NEAR(b.position.x,10,1e-4f);
    Tick(scene); EXPECT_GT(character->gameobject()->GetTransform()->GetWorldPosition().x,8.02f); EXPECT_GT(planar->gameobject()->GetTransform()->GetWorldPosition().x,10.02f);
}
TEST(PhysicsCharacterSceneTests, InterpolationChangesPresentationWithoutRewritingTheAuthoritativeTransform)
{
    Scene scene; Floors(scene); auto* spatial=Spatial(scene); auto* planar=Planar(scene,"Planar",{4,0,3}); auto settings=scene.GetPhysicsSettings(); settings.interpolate=true; std::string error; ASSERT_TRUE(scene.SetPhysicsSettings(settings,error)); scene.Play(); spatial->Move({3,0,0}); planar->Move({3,0}); Tick(scene,4);
    const auto a=spatial->gameobject()->GetTransform()->GetWorldPosition(); const auto b=planar->gameobject()->GetTransform()->GetWorldPosition(); scene.SetPhysicsInterpolationAlpha(0.5);
    const auto presented=scene.CapturePhysicsPresentationTransform(*spatial->gameobject()); const auto flat=scene.CapturePhysicsPresentationTransform(*planar->gameobject());
    EXPECT_TRUE(presented.usesPhysicsPose); EXPECT_TRUE(flat.usesPhysicsPose); EXPECT_NEAR(presented.worldPosition.x,a.x-0.025f,0.002f); EXPECT_NEAR(flat.worldPosition.x,b.x-0.025f,0.002f); EXPECT_EQ(flat.worldPosition.z,3);
    EXPECT_EQ(spatial->gameobject()->GetTransform()->GetWorldPosition(),a); EXPECT_EQ(planar->gameobject()->GetTransform()->GetWorldPosition(),b);
    spatial->Teleport({10,2,0}); Tick(scene); scene.SetPhysicsInterpolationAlpha(0); EXPECT_GT(scene.CapturePhysicsPresentationTransform(*spatial->gameobject()).worldPosition.x,9.99f);
}
TEST(PhysicsCharacterSceneTests, EveryAuthoringFieldRoundTripsWithoutHandlesAndLegacyFieldsUseDefaults)
{
    Scene scene; auto* spatial=Spatial(scene); auto* planar=Planar(scene); auto& platform=scene.CreateGameObject("Platform"); auto* collider=platform.AddComponent<PhysicsCollider2DComponent>();
    CharacterSettings settings; settings.radius=0.4f; settings.height=2; settings.contactOffset=0.04f; settings.stepOffset=0.25f; settings.maxSlopeDegrees=38; settings.groundSnapDistance=0.2f; settings.gravityScale=0.8f;
    settings.maxFallSpeed=40; settings.jumpSpeed=6; settings.maxSpeed=12; settings.pushForce=80; settings.layers=8; settings.collisionMask=17; settings.inheritPlatformMotion=false; std::string error;
    ASSERT_TRUE(spatial->SetConfiguration(settings,error)); ASSERT_TRUE(planar->SetConfiguration(settings,error)); OneWaySurface2D oneWay{true,{0.2f,1},0.03f,0.25f}; ASSERT_TRUE(collider->SetOneWaySurface(oneWay,error)); scene.SyncTransforms();
    const auto saved=ObjectGraphSerializer::SerializeScene(scene); const auto text=ObjectGraphWriter::Write(saved); EXPECT_EQ(text.find("m_runtime"),std::string::npos); EXPECT_EQ(text.find("characterGenerations"),std::string::npos);
    const auto document=ObjectGraphReader::Read(text); ASSERT_TRUE(document); auto copy=ObjectGraphInstantiator::InstantiateScene(*document); ASSERT_TRUE(copy);
    auto* a=copy->FindGameObjectByName("Character3")->GetComponent<CharacterControllerComponent>(); auto* b=copy->FindGameObjectByName("Character2")->GetComponent<CharacterController2DComponent>(); ASSERT_TRUE(a); ASSERT_TRUE(b);
    EXPECT_EQ(a->GetConfiguration(),settings); EXPECT_EQ(b->GetConfiguration(),settings); EXPECT_FALSE(a->GetCharacterHandle().IsValid()); EXPECT_FALSE(b->GetCharacterHandle().IsValid()); EXPECT_EQ(copy->FindGameObjectByName("Platform")->GetComponent<PhysicsCollider2DComponent>()->GetOneWaySurface(),oneWay);
    auto legacy=saved; for(auto& object:legacy.objects) if(object.typeName.find("CharacterController")!=std::string::npos) object.properties.clear();
    auto old=ObjectGraphInstantiator::InstantiateScene(legacy); ASSERT_TRUE(old); EXPECT_EQ(old->FindGameObjectByName("Character3")->GetComponent<CharacterControllerComponent>()->GetConfiguration(),CharacterSettings{});
}
TEST(PhysicsCharacterSceneTests, PrefabInstancesHaveIndependentControllersAndDoNotCloneMovementCommands)
{
    Scene source; auto* author=Planar(source); const auto prefab=ObjectGraphSerializer::SerializePrefab(*author->gameobject()); Scene scene; Floors(scene); scene.Play();
    auto first=ObjectGraphInstantiator::InstantiatePrefab(prefab,scene); auto second=ObjectGraphInstantiator::InstantiatePrefab(prefab,scene); ASSERT_TRUE(first.root); ASSERT_TRUE(second.root); second.root->GetTransform()->SetWorldPosition({8,0,0}); scene.SyncTransforms();
    auto* a=first.root->GetComponent<CharacterController2DComponent>(); auto* b=second.root->GetComponent<CharacterController2DComponent>(); ASSERT_TRUE(a); ASSERT_TRUE(b); EXPECT_NE(a->GetCharacterHandle(),b->GetCharacterHandle()); a->Move({2,0}); Tick(scene,30);
    EXPECT_NEAR(first.root->GetTransform()->GetWorldPosition().x,5,0.05f); EXPECT_NEAR(second.root->GetTransform()->GetWorldPosition().x,8,0.01f);
}
TEST(PhysicsCharacterSceneTests, OneWayAuthoringUpdatesAtSafeSyncAndTheCharacterDropsOnItsNextFixedStep)
{
    Scene scene; Floors(scene); auto& platform=scene.CreateGameObject("Platform"); platform.GetTransform()->SetWorldPosition({4,1.9f,0}); auto* collider=platform.AddComponent<PhysicsCollider2DComponent>(); collider->SetSize({6,0.2f}); collider->SetOneWay(true);
    auto* character=Planar(scene,"Planar",{4,2,0}); scene.Play(); Tick(scene,20); ASSERT_TRUE(character->IsGrounded()); EXPECT_NEAR(character->gameobject()->GetTransform()->GetWorldPosition().y,2,0.06f);
    const auto world=scene.GetPhysicsWorld2D(); const auto shape=collider->GetShapeHandle(); auto surface=collider->GetOneWaySurface(); surface.margin=0.08f; std::string error;
    {
        const Scene::PhysicsMutationDeferral deferred(scene); const auto read=world->Read(); ASSERT_TRUE(collider->SetOneWaySurface(surface,error)); EXPECT_FALSE(scene.TrySyncTransforms()); OneWaySurface2D native; ASSERT_TRUE(world->GetOneWaySurface(shape,native)); EXPECT_NE(native.margin,surface.margin);
        character->DropThrough(0.5f); character->ApplyPendingCommands(); EXPECT_NEAR(character->gameobject()->GetTransform()->GetWorldPosition().y,2,0.06f);
    }
    Tick(scene,60); EXPECT_EQ(collider->GetShapeHandle(),shape); EXPECT_TRUE(character->IsGrounded()); EXPECT_NEAR(character->gameobject()->GetTransform()->GetWorldPosition().y,0,0.06f);
    OneWaySurface2D native; ASSERT_TRUE(world->GetOneWaySurface(shape,native)); EXPECT_EQ(native.margin,surface.margin); EXPECT_GT(world->GetOneWayDiagnostics().surfaceCount,0u);
}
TEST(PhysicsCharacterSceneTests, HitCallbacksObserveCommittedPosesAndDeletingTheOwnerSkipsRemainingListeners)
{
    Scene scene; Floors(scene); auto* character=Planar(scene); const auto id=character->GetInstanceID(); const auto hub=GetPhysicsEvents(scene); int calls=0;
    const auto listener=[&](const CharacterHit2D& event)
    {
        ++calls; EXPECT_EQ(event.owner,uint64_t(id)); EXPECT_TRUE(scene.IsPhysicsMutationDeferred()); EXPECT_TRUE(event.hasPointAndNormal); EXPECT_GT(event.stepIndex,0u);
        const auto read=scene.GetPhysicsWorld2D()->Read(); CharacterState2D state; ASSERT_TRUE(scene.GetPhysicsWorld2D()->GetCharacterState(character->GetCharacterHandle(),state)); EXPECT_NEAR(character->gameobject()->GetTransform()->GetWorldPosition().y,state.position.y,1e-5f);
        ASSERT_TRUE(scene.DestroyGameObject(*character->gameobject())); EXPECT_FALSE(scene.TrySyncTransforms()); EXPECT_FALSE(read->OverlapCircle({4,0},2).empty());
    };
    hub->characterHits2D.AddListener(listener); hub->characterHits2D.AddListener(listener); scene.Play(); Tick(scene,4); EXPECT_EQ(calls,1); scene.SyncTransforms(); EXPECT_EQ(scene.GetPhysicsWorld2D()->GetCharacterCount(),0u);
}
TEST(PhysicsCharacterSceneTests, MirroredAndRotatedColliderOneWayNormalsControlRealRigidBodyContacts)
{
    Scene scene; auto& platform=scene.CreateGameObject("Wall"); platform.GetTransform()->SetWorldRotation({0,0,0.70710678f,0.70710678f}); platform.GetTransform()->SetLocalScale({1,-1,1});
    auto* surface=platform.AddComponent<PhysicsCollider2DComponent>(); surface->SetSize({4,0.2f}); surface->SetOneWay(true);
    auto& visitor=scene.CreateGameObject("Visitor"); visitor.GetTransform()->SetWorldPosition({-2,0,0}); auto* body=visitor.AddComponent<Rigidbody2DComponent>(); body->SetGravityScale(0); body->SetBullet(true); body->SetVelocity({12,0});
    auto* circle=visitor.AddComponent<PhysicsCollider2DComponent>(); circle->SetShape(PhysicsCollider2DComponent::EColliderShape::CIRCLE); circle->SetRadius(0.2f);
    scene.Play(); Tick(scene,30); EXPECT_GT(visitor.GetTransform()->GetWorldPosition().x,3.5f); EXPECT_TRUE(surface->LastError().empty());
    body->SetVelocity({-6,0}); Tick(scene,90); EXPECT_NEAR(visitor.GetTransform()->GetWorldPosition().x,0.3f,0.035f);
}
TEST(PhysicsCharacterSceneTests, HitCallbackStopAndSceneDestructionCloseRetainedCharacterEventHubs)
{
    auto scene=std::make_unique<Scene>(); Floors(*scene); Spatial(*scene); const auto hub=GetPhysicsEvents(*scene); int calls=0;
    hub->characterHits3D.AddListener([&](const CharacterHit3D&){++calls; const auto read=scene->GetPhysicsWorld()->Read(); scene->Stop(); EXPECT_TRUE(scene->IsPhysicsStopPending()); EXPECT_FALSE(read->OverlapSphere(2,{}).empty());});
    scene->Play(); Tick(*scene); EXPECT_GT(calls,0); scene->SyncTransforms(); EXPECT_FALSE(scene->IsPlaying()); scene.reset(); EXPECT_TRUE(hub->closed); EXPECT_EQ(hub->characterHits3D.GetListenerCount(),0u);
}
TEST(PhysicsCharacterSceneTests, OverlappingResizeAndUnsupportedScaleKeepTheLastSafeNativeGeometry)
{
    Scene scene; Floors(scene); auto* character=Planar(scene); auto& ceiling=scene.CreateGameObject("Ceiling"); ceiling.GetTransform()->SetWorldPosition({4,2.3f,0}); ceiling.AddComponent<PhysicsCollider2DComponent>()->SetSize({4,0.2f}); scene.Play(); Tick(scene,5);
    const auto handle=character->GetCharacterHandle(); const auto shape=character->GetShapeHandle(); auto settings=character->GetConfiguration(); settings.height=3; std::string error; ASSERT_TRUE(character->SetConfiguration(settings,error)); scene.SyncTransforms();
    EXPECT_EQ(character->GetCharacterHandle(),handle); EXPECT_EQ(character->GetShapeHandle(),shape); EXPECT_FALSE(character->LastError().empty()); CharacterSettings native; ASSERT_TRUE(scene.GetPhysicsWorld2D()->GetCharacterSettings(handle,native)); EXPECT_NE(native.height,settings.height);
    settings.height=1.2f; ASSERT_TRUE(character->SetConfiguration(settings,error)); scene.SyncTransforms(); EXPECT_TRUE(character->LastError().empty()); EXPECT_EQ(character->GetShapeHandle(),shape);
    character->gameobject()->GetTransform()->SetLocalScale({-1,1,1}); scene.SyncTransforms(); EXPECT_FALSE(character->GetCharacterHandle().IsValid()); EXPECT_FALSE(character->LastError().empty()); EXPECT_EQ(scene.GetPhysicsWorld2D()->GetCharacterCount(),0u);
}
