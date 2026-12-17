#include <gtest/gtest.h>
#include <Engine/Components/PhysicsJointComponent.h>
#include <Engine/Components/PhysicsJoint2DComponent.h>
#include <Engine/Components/PhysicsColliderComponent.h>
#include <Engine/Components/PhysicsCollider2DComponent.h>
#include <Engine/Components/TransformComponent.h>
#include <Engine/SceneSystem/Scene.h>
#include <Engine/SceneSystem/SceneManager.h>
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
Engine::GameObject& Spatial(Scene& scene,const char* name,Maths::Vector3 position={})
{
    auto& object=scene.CreateGameObject(name); object.GetTransform()->SetWorldPosition(position); object.AddComponent<RigidbodyComponent>()->SetUseGravity(false); object.AddComponent<PhysicsColliderComponent>(); return object;
}
Engine::GameObject& Planar(Scene& scene,const char* name,Maths::Vector3 position={})
{
    auto& object=scene.CreateGameObject(name); object.GetTransform()->SetWorldPosition(position); object.AddComponent<Rigidbody2DComponent>()->SetGravityScale(0); object.AddComponent<PhysicsCollider2DComponent>(); return object;
}
}

TEST(PhysicsJointSceneTests, EditQueriesHaveNoConstraintsAndPlayAssemblesBothDimensionsAfterBodies)
{
    Scene scene; auto& a=Spatial(scene,"Spatial",{0,2,0}); auto& b=Planar(scene,"Planar",{4,2,0});
    auto* first=a.AddComponent<PhysicsJointComponent>(); auto* second=b.AddComponent<PhysicsJoint2DComponent>(); std::string error;
    auto s=first->GetConfiguration(); s.connectedAnchor={0,2,0}; ASSERT_TRUE(first->SetConfiguration(s,error));
    auto p=second->GetConfiguration(); p.type=JointType2D::Weld; p.connectedAnchor={4,2}; ASSERT_TRUE(second->SetConfiguration(p,error));
    scene.SyncTransforms(); EXPECT_FALSE(first->GetJointHandle().IsValid()); EXPECT_FALSE(second->GetJointHandle().IsValid()); EXPECT_EQ(scene.GetPhysicsWorld()->GetJointCount(),0u); EXPECT_EQ(scene.GetPhysicsWorld2D()->GetJointCount(),0u);
    scene.Play(); scene.SyncTransforms(); ASSERT_TRUE(first->GetJointHandle().IsValid())<<first->LastError(); ASSERT_TRUE(second->GetJointHandle().IsValid())<<second->LastError();
    EXPECT_EQ(scene.GetPhysicsWorld()->GetJointCount(),1u); EXPECT_EQ(scene.GetPhysicsWorld2D()->GetJointCount(),1u);
    a.GetComponent<RigidbodyComponent>()->AddImpulse({0,3,0}); b.GetComponent<Rigidbody2DComponent>()->AddImpulse({0,3}); Tick(scene,60);
    EXPECT_NEAR(a.GetTransform()->GetWorldPosition().y,2,0.03f); EXPECT_NEAR(b.GetTransform()->GetWorldPosition().y,2,0.03f);
}
TEST(PhysicsJointSceneTests, ConfigurationEditsDeferWithReadersPreserveBodiesAndReplaceOnlyOnTypeChange)
{
    Scene scene; auto& object=Spatial(scene,"Body"); auto* joint=object.AddComponent<PhysicsJointComponent>(); scene.Play(); scene.SyncTransforms();
    const auto world=scene.GetPhysicsWorld(); const auto body=object.GetComponent<RigidbodyComponent>()->GetBodyHandle(); const auto original=joint->GetJointHandle(); ASSERT_TRUE(world->IsValid(original)); std::string error;
    auto settings=joint->GetConfiguration(); settings.connectedAnchor={2,0,0};
    {
        const Scene::PhysicsMutationDeferral deferred(scene); const auto read=world->Read(); ASSERT_TRUE(joint->SetConfiguration(settings,error)); EXPECT_FALSE(scene.TrySyncTransforms());
        JointSettings3D native; ASSERT_TRUE(world->GetJointSettings(original,native)); EXPECT_NE(native.connectedAnchor,settings.connectedAnchor); EXPECT_EQ(read->OverlapSphere(3,{}).size(),1u);
    }
    scene.SyncTransforms(); EXPECT_EQ(joint->GetJointHandle(),original); EXPECT_EQ(object.GetComponent<RigidbodyComponent>()->GetBodyHandle(),body);
    JointSettings3D native; ASSERT_TRUE(world->GetJointSettings(original,native)); EXPECT_EQ(native.connectedAnchor,settings.connectedAnchor);
    settings.type=JointType3D::Hinge; ASSERT_TRUE(joint->SetConfiguration(settings,error)); scene.SyncTransforms(); EXPECT_NE(joint->GetJointHandle(),original); EXPECT_FALSE(world->IsValid(original)); EXPECT_EQ(world->GetJointCount(),1u); EXPECT_EQ(object.GetComponent<RigidbodyComponent>()->GetBodyHandle(),body);
}
TEST(PhysicsJointSceneTests, InvalidAuthoringAndForeignConnectedBodiesKeepThePreviousCompleteJoint)
{
    Scene scene,foreign; auto& a=Spatial(scene,"A"); auto& b=Spatial(scene,"B",{2,0,0}); auto& outside=Spatial(foreign,"Foreign");
    auto* joint=a.AddComponent<PhysicsJointComponent>(); joint->SetConnectedBody(b.GetComponent<RigidbodyComponent>()); scene.Play(); scene.SyncTransforms(); const auto handle=joint->GetJointHandle(); ASSERT_TRUE(handle.IsValid())<<joint->LastError();
    auto invalid=joint->GetConfiguration(); invalid.rotation={0,0,0,0}; std::string error; EXPECT_FALSE(joint->SetConfiguration(invalid,error)); scene.SyncTransforms(); EXPECT_EQ(joint->GetJointHandle(),handle);
    joint->SetConnectedBody(outside.GetComponent<RigidbodyComponent>()); scene.SyncTransforms(); EXPECT_FALSE(joint->LastError().empty()); EXPECT_EQ(joint->GetJointHandle(),handle);
    JointState3D state; ASSERT_TRUE(scene.GetPhysicsWorld()->GetJointState(handle,state)); EXPECT_EQ(state.second,b.GetComponent<RigidbodyComponent>()->GetBodyHandle());
    joint->SetConnectedBody(b.GetComponent<RigidbodyComponent>()); scene.SyncTransforms(); EXPECT_TRUE(joint->LastError().empty()); EXPECT_EQ(joint->GetJointHandle(),handle);
}
TEST(PhysicsJointSceneTests, ComponentRemovalWithRetainedQueriesQueuesNativeReleaseForBothDimensions)
{
    Scene scene; auto& a=Spatial(scene,"Spatial"); auto& b=Planar(scene,"Planar");
    auto* first=a.AddComponent<PhysicsJointComponent>(); auto* second=b.AddComponent<PhysicsJoint2DComponent>(); scene.Play(); scene.SyncTransforms();
    const auto world=scene.GetPhysicsWorld(); const auto planar=scene.GetPhysicsWorld2D(); const auto old=first->GetJointHandle(); const auto flat=second->GetJointHandle(); ASSERT_TRUE(old.IsValid()); ASSERT_TRUE(flat.IsValid());
    {
        const Scene::PhysicsMutationDeferral deferred(scene); const auto read=world->Read(); const auto view=planar->Read();
        ASSERT_TRUE(a.RemoveComponent(first)); ASSERT_TRUE(b.RemoveComponent(second)); EXPECT_FALSE(scene.TrySyncTransforms());
        EXPECT_EQ(read->OverlapSphere(2,{}).size(),1u); EXPECT_EQ(view->OverlapCircle({},2).size(),1u);
    }
    scene.SyncTransforms(); EXPECT_FALSE(world->IsValid(old)); EXPECT_FALSE(planar->IsValid(flat)); EXPECT_EQ(world->GetJointCount(),0u); EXPECT_EQ(planar->GetJointCount(),0u);
}
TEST(PhysicsJointSceneTests, RepeatedPlayStopDisableAndReenableDoNotRetainRuntimeConstraints)
{
    Scene scene; auto& a=Spatial(scene,"Spatial"); auto& b=Planar(scene,"Planar"); auto* first=a.AddComponent<PhysicsJointComponent>(); auto* second=b.AddComponent<PhysicsJoint2DComponent>();
    for(int i=0;i<8;++i)
    {
        scene.Play(); scene.SyncTransforms(); const auto world=scene.GetPhysicsWorld(); const auto planar=scene.GetPhysicsWorld2D(); const auto old=first->GetJointHandle(); const auto flat=second->GetJointHandle(); ASSERT_TRUE(world->IsValid(old)); ASSERT_TRUE(planar->IsValid(flat));
        first->SetEnabled(false); second->SetEnabled(false); scene.SyncTransforms(); EXPECT_FALSE(world->IsValid(old)); EXPECT_FALSE(planar->IsValid(flat));
        first->SetEnabled(true); second->SetEnabled(true); scene.SyncTransforms(); EXPECT_EQ(world->GetJointCount(),1u); EXPECT_EQ(planar->GetJointCount(),1u);
        scene.Stop(); EXPECT_EQ(world->GetJointCount(),0u); EXPECT_EQ(planar->GetJointCount(),0u); EXPECT_EQ(world->GetStatistics().bodyCount,0u); EXPECT_EQ(planar->GetStatistics().bodyCount,0u);
        EXPECT_FALSE(first->GetJointHandle().IsValid()); EXPECT_FALSE(second->GetJointHandle().IsValid()); EXPECT_EQ(scene.GetPendingPhysicsCommandCount(),0u);
    }
}
TEST(PhysicsJointSceneTests, AllDriveAndFrameFieldsRoundTripAndConnectedComponentReferencesRemapToTheClone)
{
    Scene scene; auto& a=Spatial(scene,"A"); auto& b=Spatial(scene,"B",{3,0,0}); auto& c=Planar(scene,"C"); auto& d=Planar(scene,"D",{3,0,0});
    auto* first=a.AddComponent<PhysicsJointComponent>(); auto* second=c.AddComponent<PhysicsJoint2DComponent>(); first->SetConnectedBody(b.GetComponent<RigidbodyComponent>()); second->SetConnectedBody(d.GetComponent<Rigidbody2DComponent>());
    auto spatial=first->GetConfiguration(); spatial.type=JointType3D::SixDof; spatial.anchor={1,2,3}; spatial.connectedAnchor={4,5,6}; spatial.rotation={0,0.3f,0,0.95f}; spatial.connectedRotation={0.2f,0,0,0.98f};
    spatial.collideConnected=true; spatial.enableLimit=true; spatial.minDistance=0.25f; spatial.maxDistance=3; spatial.distance=2; spatial.tolerance=0.02f; spatial.stiffness=80; spatial.damping=7;
    spatial.motion={JointMotion::Limited,JointMotion::Free,JointMotion::Locked,JointMotion::Free,JointMotion::Free,JointMotion::Free};
    spatial.linearLower={-2,-3,-4}; spatial.linearUpper={2,3,4}; spatial.drivePosition={0.3f,0.4f,0.5f}; spatial.driveRotation={0.1f,0,0,0.99f}; spatial.linearVelocity={1,2,3}; spatial.angularVelocity={4,5,6};
    spatial.drives[0]={10,2,30,true,true}; spatial.drives[1]={11,3,31,false,true}; spatial.drives[6]={12,4,32,true,false}; spatial.breakForce=123; spatial.breakTorque=456;
    auto planar=second->GetConfiguration(); planar.type=JointType2D::Motor; planar.anchor={1,2}; planar.connectedAnchor={3,4}; planar.rotation=0.1f; planar.connectedRotation=0.2f;
    planar.enableSpring=true; planar.enableMotor=true; planar.enableLimit=true; planar.collideConnected=true; planar.distance=2; planar.minDistance=0.25f; planar.maxDistance=3;
    planar.lowerLimit=-0.4f; planar.upperLimit=0.7f; planar.motorSpeed=1.5f; planar.maxMotorForce=23; planar.maxMotorTorque=24; planar.hertz=8; planar.dampingRatio=0.3f; planar.target=0.5f;
    planar.linearVelocity={1,2}; planar.angularVelocity=3; planar.linearHertz=9; planar.angularHertz=10; planar.linearDampingRatio=0.4f; planar.angularDampingRatio=0.5f; planar.maxSpringForce=25; planar.maxSpringTorque=26; planar.breakForce=27; planar.breakTorque=28;
    std::string error; ASSERT_TRUE(first->SetConfiguration(spatial,error))<<error; ASSERT_TRUE(second->SetConfiguration(planar,error))<<error;
    const auto text=ObjectGraphWriter::Write(ObjectGraphSerializer::SerializeScene(scene)); EXPECT_EQ(text.find("m_runtime"),std::string::npos); EXPECT_EQ(text.find("jointGenerations"),std::string::npos);
    auto document=ObjectGraphReader::Read(text); ASSERT_TRUE(document); auto copy=ObjectGraphInstantiator::InstantiateScene(*document); ASSERT_TRUE(copy);
    auto* clone=copy->FindGameObjectByName("A")->GetComponent<PhysicsJointComponent>(); auto* flat=copy->FindGameObjectByName("C")->GetComponent<PhysicsJoint2DComponent>(); ASSERT_TRUE(clone); ASSERT_TRUE(flat);
    spatial.owner=uint64_t(clone->GetInstanceID()); planar.owner=uint64_t(flat->GetInstanceID()); EXPECT_EQ(clone->GetConfiguration(),spatial); EXPECT_EQ(flat->GetConfiguration(),planar);
    EXPECT_EQ(clone->GetConnectedBody(),copy->FindGameObjectByName("B")->GetComponent<RigidbodyComponent>()); EXPECT_EQ(flat->GetConnectedBody(),copy->FindGameObjectByName("D")->GetComponent<Rigidbody2DComponent>());
    EXPECT_NE(clone->GetConnectedBody(),first->GetConnectedBody()); EXPECT_FALSE(clone->GetJointHandle().IsValid()); EXPECT_FALSE(flat->GetJointHandle().IsValid());
}
TEST(PhysicsJointSceneTests, MissingConfigurationFieldsUseDefaultsAndPrefabInstancesBindTheirOwnBodies)
{
    Scene scene; auto& root=Spatial(scene,"Root"); auto& child=Spatial(scene,"Child",{2,0,0}); child.SetParent(root);
    auto* authored=root.AddComponent<PhysicsJointComponent>(); authored->SetConnectedBody(child.GetComponent<RigidbodyComponent>()); auto config=authored->GetConfiguration(); config.anchor={1,0,0}; config.connectedAnchor={-1,0,0}; std::string error; ASSERT_TRUE(authored->SetConfiguration(config,error));
    const auto document=ObjectGraphSerializer::SerializePrefab(root); Scene runtime; runtime.Play(); auto first=ObjectGraphInstantiator::InstantiatePrefab(document,runtime); auto second=ObjectGraphInstantiator::InstantiatePrefab(document,runtime);
    ASSERT_TRUE(first.root); ASSERT_TRUE(second.root); second.root->GetTransform()->SetWorldPosition({10,0,0}); runtime.SyncTransforms();
    auto* a=first.root->GetComponent<PhysicsJointComponent>(); auto* b=second.root->GetComponent<PhysicsJointComponent>(); ASSERT_TRUE(a); ASSERT_TRUE(b); ASSERT_TRUE(a->GetJointHandle().IsValid())<<a->LastError(); ASSERT_TRUE(b->GetJointHandle().IsValid())<<b->LastError();
    EXPECT_NE(a->GetConnectedBody(),b->GetConnectedBody()); EXPECT_NE(a->GetConnectedBody(),authored->GetConnectedBody()); EXPECT_EQ(a->GetConnectedBody()->gameobject()->GetParent(),first.root); EXPECT_EQ(b->GetConnectedBody()->gameobject()->GetParent(),second.root);
    auto legacy=ObjectGraphSerializer::SerializeScene(scene); for(auto& record:legacy.objects) if(record.typeName=="NLS::Engine::PhysicsJointComponent") record.properties.clear();
    auto copy=ObjectGraphInstantiator::InstantiateScene(legacy); ASSERT_TRUE(copy); auto* joint=copy->FindGameObjectByName("Root")->GetComponent<PhysicsJointComponent>(); ASSERT_TRUE(joint);
    JointSettings3D defaults; defaults.owner=uint64_t(joint->GetInstanceID()); EXPECT_EQ(joint->GetConfiguration(),defaults); EXPECT_EQ(joint->GetConnectedBody(),nullptr);
}
TEST(PhysicsJointSceneTests, BreakCallbacksSeeWrittenPosesDeferRepairAndDoNotReviveUntilExplicitlyRequested)
{
    Scene scene; auto& object=Spatial(scene,"Body"); auto* body=object.GetComponent<RigidbodyComponent>(); body->SetUseGravity(true); auto* joint=object.AddComponent<PhysicsJointComponent>();
    auto settings=joint->GetConfiguration(); settings.breakForce=0.01f; std::string error; ASSERT_TRUE(joint->SetConfiguration(settings,error)); const auto hub=GetPhysicsEvents(scene); int calls=0;
    hub->jointBreaks3D.AddListener([&](const JointState3D& event)
    {
        ++calls; EXPECT_TRUE(scene.IsPhysicsMutationDeferred()); EXPECT_TRUE(joint->IsBroken()); EXPECT_EQ(event.owner,uint64_t(joint->GetInstanceID())); EXPECT_EQ(event.joint,joint->GetJointHandle());
        const auto world=scene.GetPhysicsWorld(); const auto read=world->Read(); BodyState state; ASSERT_TRUE(world->GetState(body->GetBodyHandle(),state)); EXPECT_NEAR(state.position.y,object.GetTransform()->GetWorldPosition().y,1e-5f);
        EXPECT_EQ(read->OverlapSphere(2,{}).size(),1u); EXPECT_FALSE(scene.TrySyncTransforms());
    });
    scene.Play(); Tick(scene,3); ASSERT_EQ(calls,1); ASSERT_TRUE(joint->IsBroken()); const auto broken=joint->GetJointHandle();
    scene.SyncTransforms(); EXPECT_EQ(joint->GetJointHandle(),broken); EXPECT_TRUE(joint->IsBroken()); settings.breakForce=std::numeric_limits<float>::max(); ASSERT_TRUE(joint->SetConfiguration(settings,error)); joint->Repair(); scene.SyncTransforms();
    EXPECT_NE(joint->GetJointHandle(),broken); EXPECT_FALSE(joint->IsBroken()); Tick(scene,5); EXPECT_EQ(calls,1);
}
TEST(PhysicsJointSceneTests, DeletingPlanarOwnerInBreakCallbackSkipsRemainingListenersAndKeepsReadersSafe)
{
    Scene scene; auto& object=Planar(scene,"Body"); object.GetComponent<Rigidbody2DComponent>()->SetGravityScale(1); auto* joint=object.AddComponent<PhysicsJoint2DComponent>();
    auto settings=joint->GetConfiguration(); settings.type=JointType2D::Weld; settings.breakForce=0.01f; std::string error; ASSERT_TRUE(joint->SetConfiguration(settings,error)); const auto hub=GetPhysicsEvents(scene); int calls=0;
    const auto remove=[&](const JointState2D& event)
    {
        ++calls; EXPECT_TRUE(event.broken); const auto read=scene.GetPhysicsWorld2D()->Read(); ASSERT_TRUE(scene.DestroyGameObject(object)); EXPECT_EQ(read->OverlapCircle({},2).size(),1u); EXPECT_FALSE(scene.TrySyncTransforms());
    };
    hub->jointBreaks2D.AddListener(remove); hub->jointBreaks2D.AddListener(remove); scene.Play(); Tick(scene); EXPECT_EQ(calls,1); EXPECT_EQ(hub->jointBreaks2D.GetListenerCount(),2u);
    scene.SyncTransforms(); EXPECT_EQ(scene.GetPhysicsWorld2D()->GetJointCount(),0u); EXPECT_EQ(scene.GetPhysicsWorld2D()->GetStatistics().bodyCount,0u);
}
TEST(PhysicsJointSceneTests, BreakCallbackStopAndSceneDestructionCloseRetainedJointHubs)
{
    auto scene=std::make_unique<Scene>(); auto& object=Planar(*scene,"Body"); object.GetComponent<Rigidbody2DComponent>()->SetGravityScale(1); auto* joint=object.AddComponent<PhysicsJoint2DComponent>();
    auto settings=joint->GetConfiguration(); settings.type=JointType2D::Weld; settings.breakForce=0.01f; std::string error; ASSERT_TRUE(joint->SetConfiguration(settings,error)); const auto hub=GetPhysicsEvents(*scene); int calls=0;
    hub->jointBreaks2D.AddListener([&](const JointState2D&){++calls; const auto read=scene->GetPhysicsWorld2D()->Read(); scene->Stop(); EXPECT_TRUE(scene->IsPhysicsStopPending()); EXPECT_FALSE(read->OverlapCircle({},2).empty());});
    scene->Play(); Tick(*scene); EXPECT_EQ(calls,1); scene->SyncTransforms(); EXPECT_FALSE(scene->IsPlaying()); scene.reset(); EXPECT_TRUE(hub->closed); EXPECT_EQ(hub->jointBreaks2D.GetListenerCount(),0u);
}
TEST(PhysicsJointSceneTests, ChildJointUsesNearestOwningBodyAndConnectedBodyDestructionCannotCreateAWorldAnchor)
{
    Scene scene; auto& parent=Spatial(scene,"Parent"); auto& target=Spatial(scene,"Target",{2,0,0}); auto& child=scene.CreateGameObject("Joint"); child.SetParent(parent);
    auto* joint=child.AddComponent<PhysicsJointComponent>(); joint->SetConnectedBody(target.GetComponent<RigidbodyComponent>()); scene.Play(); scene.SyncTransforms(); const auto world=scene.GetPhysicsWorld(); const auto handle=joint->GetJointHandle(); ASSERT_TRUE(handle.IsValid())<<joint->LastError();
    JointState3D state; ASSERT_TRUE(world->GetJointState(handle,state)); EXPECT_EQ(state.first,parent.GetComponent<RigidbodyComponent>()->GetBodyHandle());
    ASSERT_TRUE(scene.DestroyGameObject(target)); scene.SyncTransforms(); EXPECT_FALSE(world->IsValid(handle)); EXPECT_EQ(world->GetJointCount(),0u); EXPECT_FALSE(joint->LastError().empty());
    const auto saved=ObjectGraphSerializer::SerializeScene(scene); auto copy=ObjectGraphInstantiator::InstantiateScene(saved); ASSERT_TRUE(copy);
    copy->Play(); copy->SyncTransforms(); auto* unresolved=copy->FindGameObjectByName("Joint")->GetComponent<PhysicsJointComponent>(); ASSERT_TRUE(unresolved);
    EXPECT_FALSE(unresolved->GetJointHandle().IsValid()); EXPECT_FALSE(unresolved->LastError().empty()); EXPECT_EQ(copy->GetPhysicsWorld()->GetJointCount(),0u);
    joint->SetConnectedBody(nullptr); scene.SyncTransforms(); EXPECT_TRUE(world->IsValid(joint->GetJointHandle()))<<joint->LastError();
}
TEST(PhysicsJointSceneTests, PlaySandboxOwnsIndependentConstraintsAndRestoresTheUnmodifiedEditingScene)
{
    SceneManager manager; manager.LoadEmptyScene(); auto* edit=manager.GetCurrentScene(); auto& object=Spatial(*edit,"Body"); auto* source=object.AddComponent<PhysicsJointComponent>(); edit->SyncTransforms(); const auto authored=source->GetConfiguration(); std::string error;
    ASSERT_TRUE(manager.BeginPlaySandbox(&error))<<error; auto* runtime=manager.GetCurrentScene(); runtime->Play(); runtime->SyncTransforms(); auto* joint=runtime->FindGameObjectByName("Body")->GetComponent<PhysicsJointComponent>(); ASSERT_TRUE(joint); const auto world=runtime->GetPhysicsWorld(); ASSERT_TRUE(world->IsValid(joint->GetJointHandle()))<<joint->LastError();
    auto changed=joint->GetConfiguration(); changed.connectedAnchor={4,0,0}; ASSERT_TRUE(joint->SetConfiguration(changed,error)); runtime->SyncTransforms(); ASSERT_TRUE(manager.DiscardPlaySandbox(&error))<<error;
    EXPECT_EQ(manager.GetCurrentScene(),edit); EXPECT_EQ(source->GetConfiguration(),authored); EXPECT_FALSE(source->GetJointHandle().IsValid()); EXPECT_EQ(world->GetJointCount(),0u); EXPECT_EQ(world->GetStatistics().bodyCount,0u);
}
