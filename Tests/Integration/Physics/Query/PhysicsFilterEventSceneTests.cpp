#include <gtest/gtest.h>
#include <Engine/SceneSystem/Scene.h>
#include <Engine/SceneSystem/SceneManager.h>
#include <Engine/SceneSystem/ScenePhysicsCollision.h>
#include <Engine/Serialize/ObjectGraphSerializer.h>
#include <Engine/Serialize/ObjectGraphWriter.h>
#include <Engine/Serialize/ObjectGraphReader.h>
#include <Engine/Serialize/ObjectGraphInstantiator.h>
#include <Engine/Serialize/SceneCollisionSettingsSerialization.h>

namespace
{
using namespace NLS;
using namespace Physics;
using namespace NLS::Engine;
using Engine::PhysicsCollider2DComponent;
using Engine::PhysicsColliderComponent;
using Engine::Rigidbody2DComponent;
using Engine::RigidbodyComponent;
namespace Serialize = NLS::Engine;
void Tick(Scene& scene) { scene.FixedUpdate(1.f/60); scene.SimulatePhysics(1.f/60); }
void PlanarPair(Scene& scene)
{
    auto& floor=scene.CreateGameObject("Floor"); floor.GetTransform()->SetWorldPosition({0,-0.5f,0}); floor.AddComponent<PhysicsCollider2DComponent>()->SetSize({8,1});
    auto& ball=scene.CreateGameObject("Body"); ball.GetTransform()->SetWorldPosition({0,0.49f,0}); ball.AddComponent<Rigidbody2DComponent>(); ball.AddComponent<PhysicsCollider2DComponent>()->SetLayers(2);
}
}

TEST(PhysicsFilterEventSceneTests, TwoDimensionalEventsDispatchAfterPoseWritebackAndDeferWorldChanges)
{
    Scene scene; PlanarPair(scene); auto* object=scene.FindGameObjectByName("Body"); auto* collider=object->GetComponent<PhysicsCollider2DComponent>(); auto* body=object->GetComponent<Rigidbody2DComponent>();
    auto hub=GetPhysicsEvents(scene); bool delivered=false; scene.Play(); scene.SyncTransforms(); const auto world=scene.GetPhysicsWorld2D(); const auto handle=body->GetBodyHandle();
    hub->contacts2D.AddListener([&](const ContactEvent2D& event)
    {
        if(delivered || event.phase!=ContactPhase::Enter) return; delivered=true;
        EXPECT_TRUE(scene.IsPhysicsMutationDeferred()); EXPECT_TRUE(event.hasContactData); EXPECT_GT(event.stepIndex,0u); EXPECT_TRUE(event.firstOwner==uint64_t(collider->GetInstanceID()) || event.secondOwner==uint64_t(collider->GetInstanceID()));
        BodyState2D state; ASSERT_TRUE(world->GetState(handle,state)); EXPECT_NEAR(object->GetTransform()->GetWorldPosition().y,state.position.y,1e-5f);
        const auto read=world->Read(); auto settings=GetSceneCollisionSettings(scene); ASSERT_TRUE(settings.layers2D.Set(0,1,false)); std::string error; EXPECT_TRUE(SetSceneCollisionSettings(scene,settings,error)); EXPECT_FALSE(scene.TrySyncTransforms());
        EXPECT_TRUE(world->GetCollisionLayers().Allows(1,2)); EXPECT_FALSE(read->OverlapCircle({0,0},4).empty());
    });
    Tick(scene); ASSERT_TRUE(delivered); EXPECT_TRUE(world->GetCollisionLayers().Allows(1,2)); scene.SyncTransforms(); EXPECT_FALSE(world->GetCollisionLayers().Allows(1,2));
}

TEST(PhysicsFilterEventSceneTests, IdentityRecheckedBetweenListenersAndPendingEventsAfterDeletion)
{
    Scene scene; PlanarPair(scene); auto* object=scene.FindGameObjectByName("Body"); auto hub=GetPhysicsEvents(scene); int calls=0;
    const auto listener=[&](const ContactEvent2D& event)
    {
        EXPECT_EQ(event.phase,ContactPhase::Enter); ++calls; const auto read=scene.GetPhysicsWorld2D()->Read(); EXPECT_TRUE(scene.DestroyGameObject(*object)); EXPECT_FALSE(read->OverlapCircle({0,0},4).empty()); hub->contacts2D.RemoveAllListeners();
    };
    hub->contacts2D.AddListener(listener); hub->contacts2D.AddListener(listener); scene.Play(); Tick(scene); EXPECT_EQ(calls,1); scene.SyncTransforms(); EXPECT_EQ(scene.GetPhysicsWorld2D()->GetStatistics().bodyCount,1u);
}

TEST(PhysicsFilterEventSceneTests, TriggerStayAndCallbackStopUseTheSameSafeLifetimeBoundary)
{
    Scene scene; auto& sensor=scene.CreateGameObject("Sensor"); auto* trigger=sensor.AddComponent<PhysicsCollider2DComponent>(); trigger->SetTrigger(true); trigger->SetSize({4,4});
    auto& visitor=scene.CreateGameObject("Visitor"); visitor.AddComponent<Rigidbody2DComponent>()->SetGravityScale(0); visitor.AddComponent<PhysicsCollider2DComponent>(); auto hub=GetPhysicsEvents(scene); int enter=0,stay=0;
    hub->contacts2D.AddListener([&](const ContactEvent2D& event)
    {
        EXPECT_TRUE(event.trigger); EXPECT_FALSE(event.hasContactData); if(event.phase==ContactPhase::Enter) ++enter;
        if(event.phase==ContactPhase::Stay) { ++stay; const auto read=scene.GetPhysicsWorld2D()->Read(); scene.Stop(); EXPECT_TRUE(scene.IsPlaying()); EXPECT_TRUE(scene.IsPhysicsStopPending()); EXPECT_FALSE(read->OverlapCircle({0,0},4).empty()); }
    });
    scene.Play(); Tick(scene); Tick(scene); EXPECT_EQ(enter,1); EXPECT_EQ(stay,1); EXPECT_TRUE(scene.IsPhysicsStopPending()); scene.SyncTransforms(); EXPECT_FALSE(scene.IsPlaying());
}

TEST(PhysicsFilterEventSceneTests, IndependentMatricesRoundTripCloneAndOldScenesDefaultToAllLayers)
{
    Scene scene; PlanarPair(scene); SceneCollisionSettings settings; settings.layers2D.Set(0,1,false); settings.layers3D.Set(2,31,false); std::string error;
    ASSERT_TRUE(SetSceneCollisionSettings(scene,settings,error)); scene.SyncTransforms(); EXPECT_EQ(scene.GetPhysicsWorld2D()->GetCollisionLayers(),settings.layers2D);
    const auto text=ObjectGraphWriter::Write(ObjectGraphSerializer::SerializeScene(scene)); EXPECT_NE(text.find("collisionFiltering"),std::string::npos);
    auto document=ObjectGraphReader::Read(text); ASSERT_TRUE(document); auto copy=ObjectGraphInstantiator::InstantiateScene(*document); ASSERT_TRUE(copy); EXPECT_EQ(GetSceneCollisionSettings(*copy),settings); copy->SyncTransforms(); EXPECT_EQ(copy->GetPhysicsWorld2D()->GetCollisionLayers(),settings.layers2D);
    auto changed=GetSceneCollisionSettings(*copy); changed.layers2D.Set(0,1,true); ASSERT_TRUE(SetSceneCollisionSettings(*copy,changed,error)); EXPECT_EQ(GetSceneCollisionSettings(scene),settings);
    for(auto& record:document->objects) std::erase_if(record.properties,[](const auto& property){return property.name=="collisionFiltering";});
    auto legacy=ObjectGraphInstantiator::InstantiateScene(*document); ASSERT_TRUE(legacy); EXPECT_EQ(GetSceneCollisionSettings(*legacy),SceneCollisionSettings{});
}

TEST(PhysicsFilterEventSceneTests, InvalidDuplicateOrAsymmetricCollisionSettingsNeverReplaceValidConfiguration)
{
    SceneCollisionSettings valid; valid.layers2D.Set(0,1,false); auto output=valid; std::string error; auto data=WriteSceneCollisionSettings(valid);
    auto duplicate=data; duplicate.GetMutableObject().push_back({"version",PropertyValue::Integer(1)}); EXPECT_FALSE(ReadSceneCollisionSettings(duplicate,output,error)); EXPECT_EQ(output,valid);
    auto bad=SceneCollisionSettings{}; bad.layers3D.rows[0]=0; EXPECT_FALSE(ReadSceneCollisionSettings(WriteSceneCollisionSettings(bad),output,error)); EXPECT_EQ(output,valid);
    Scene scene; ASSERT_TRUE(SetSceneCollisionSettings(scene,valid,error)); EXPECT_FALSE(SetSceneCollisionSettings(scene,bad,error)); EXPECT_EQ(GetSceneCollisionSettings(scene),valid);
    auto document=ObjectGraphSerializer::SerializeScene(scene); for(auto& record:document.objects) if(record.id==document.root) record.properties.push_back({"collisionFiltering",data});
    EXPECT_FALSE(ObjectGraphInstantiator::InstantiateScene(document));
}

TEST(PhysicsFilterEventSceneTests, IgnoredBodyCommandsWaitForSyncAndDoNotSerializeOrSurviveStop)
{
    Scene scene; PlanarPair(scene); scene.Play(); scene.SyncTransforms(); auto* dynamic=scene.FindGameObjectByName("Body")->GetComponent<Rigidbody2DComponent>();
    const auto a=dynamic->GetBodyHandle(),b=scene.FindGameObjectByName("Floor")->GetComponent<PhysicsCollider2DComponent>()->GetBodyHandle(); auto world=scene.GetPhysicsWorld2D();
    { const Scene::PhysicsMutationDeferral deferred(scene); const auto read=world->Read(); EXPECT_TRUE(IgnoreSceneCollision(scene,a,b,true)); EXPECT_FALSE(world->IsCollisionIgnored(a,b)); EXPECT_FALSE(scene.TrySyncTransforms()); }
    scene.SyncTransforms(); EXPECT_TRUE(world->IsCollisionIgnored(a,b)); const auto text=ObjectGraphWriter::Write(ObjectGraphSerializer::SerializeScene(scene)); EXPECT_EQ(text.find("ignore2D"),std::string::npos);
    auto matrix=GetSceneCollisionSettings(scene); matrix.layers3D.Set(0,31,false); std::string error; ASSERT_TRUE(SetSceneCollisionSettings(scene,matrix,error)); scene.Stop(); scene.Play(); scene.SyncTransforms(); EXPECT_EQ(GetSceneCollisionSettings(scene),matrix);
    EXPECT_FALSE(scene.GetPhysicsWorld2D()->IsCollisionIgnored(a,b)); EXPECT_FALSE(IgnoreSceneCollision(scene,a,b,true));
}

TEST(PhysicsFilterEventSceneTests, ActivationEventsCarryStableRigidbodyIdentityAndRespectClosure)
{
    auto scene=std::make_unique<Scene>(); auto& object=scene->CreateGameObject("Body"); auto* body=object.AddComponent<Rigidbody2DComponent>(); body->SetGravityScale(0); object.AddComponent<PhysicsCollider2DComponent>(); auto hub=GetPhysicsEvents(*scene); int calls=0;
    hub->activation2D.AddListener([&](const SceneActivationEvent<BodyHandle2D>& event){++calls; EXPECT_EQ(event.owner,uint64_t(body->GetInstanceID())); EXPECT_FALSE(event.awake); EXPECT_GT(event.stepIndex,0u);});
    scene->Play(); scene->SyncTransforms(); ASSERT_TRUE(scene->GetPhysicsWorld2D()->SetAwake(body->GetBodyHandle(),false)); Tick(*scene); EXPECT_EQ(calls,1); scene.reset(); EXPECT_TRUE(hub->closed); EXPECT_EQ(hub->activation2D.GetListenerCount(),0u);
}

TEST(PhysicsFilterEventSceneTests, PlanarDeletionSkipsRemainingRegisteredListenersWithoutRemovingThem)
{
    Scene scene; PlanarPair(scene); auto* object=scene.FindGameObjectByName("Body");
    const auto hub=GetPhysicsEvents(scene); int calls=0;
    const auto removeOwner=[&](const ContactEvent2D&)
    {
        ++calls; EXPECT_TRUE(scene.DestroyGameObject(*object));
    };
    hub->contacts2D.AddListener(removeOwner); hub->contacts2D.AddListener(removeOwner);
    scene.Play(); Tick(scene); EXPECT_EQ(calls,1); EXPECT_EQ(hub->contacts2D.GetListenerCount(),2u);
    scene.SyncTransforms(); EXPECT_EQ(scene.GetPhysicsWorld2D()->GetStatistics().bodyCount,1u);
}

TEST(PhysicsFilterEventSceneTests, SpatialDeletionSkipsRemainingListenersAndPendingActivationForTheRetiredOwner)
{
    Scene scene; auto& floor=scene.CreateGameObject("Floor"); floor.GetTransform()->SetWorldPosition({0,-0.5f,0}); floor.AddComponent<PhysicsColliderComponent>();
    auto& object=scene.CreateGameObject("Body"); object.GetTransform()->SetWorldPosition({0,0.49f,0});
    auto* body=object.AddComponent<RigidbodyComponent>(); object.AddComponent<PhysicsColliderComponent>();
    scene.Play(); Tick(scene); const auto world=scene.GetPhysicsWorld(); ASSERT_TRUE(world->SetAwake(body->GetBodyHandle(),false));
    int contacts=0,activations=0; const auto hub=GetPhysicsEvents(scene);
    const auto removeOwner=[&](const ContactEvent& event)
    {
        ++contacts; EXPECT_EQ(event.phase,ContactPhase::Stay); const auto read=world->Read();
        EXPECT_TRUE(scene.DestroyGameObject(object)); EXPECT_FALSE(read->OverlapSphere(3,{0,0,0}).empty());
    };
    scene.PhysicsContactEvent.AddListener(removeOwner); scene.PhysicsContactEvent.AddListener(removeOwner);
    hub->activation3D.AddListener([&](const SceneActivationEvent<BodyHandle>&){++activations;});
    Tick(scene); EXPECT_EQ(contacts,1); EXPECT_EQ(activations,0); EXPECT_EQ(scene.PhysicsContactEvent.GetListenerCount(),2u);
    scene.SyncTransforms(); EXPECT_EQ(world->GetStatistics().bodyCount,1u);
}

TEST(PhysicsFilterEventSceneTests, PlaySandboxClonesMatricesAndRestoresEditConfigurationWithIndependentEventHubs)
{
    SceneManager manager; manager.LoadEmptyScene(); auto* edit=manager.GetCurrentScene(); ASSERT_TRUE(edit); PlanarPair(*edit);
    SceneCollisionSettings original; original.layers3D.Set(0,31,false); original.layers2D.Set(2,3,false); std::string error;
    ASSERT_TRUE(SetSceneCollisionSettings(*edit,original,error)); edit->SyncTransforms(); const auto editWorld=edit->GetPhysicsWorld2D(); const auto editHub=GetPhysicsEvents(*edit);
    ASSERT_TRUE(manager.BeginPlaySandbox(&error))<<error; auto* play=manager.GetCurrentScene(); ASSERT_NE(play,edit); EXPECT_EQ(GetSceneCollisionSettings(*play),original);
    play->Play(); play->SyncTransforms(); const auto playWorld=play->GetPhysicsWorld2D(); const auto playHub=GetPhysicsEvents(*play);
    EXPECT_NE(playWorld,editWorld); EXPECT_NE(playHub,editHub); EXPECT_EQ(playWorld->GetCollisionLayers(),original.layers2D);
    const auto first=play->FindGameObjectByName("Floor")->GetComponent<PhysicsCollider2DComponent>()->GetBodyHandle();
    const auto second=play->FindGameObjectByName("Body")->GetComponent<Rigidbody2DComponent>()->GetBodyHandle();
    EXPECT_FALSE(playWorld->IsCollisionIgnored(first,second)); ASSERT_TRUE(IgnoreSceneCollision(*play,first,second,true)); play->SyncTransforms(); EXPECT_TRUE(playWorld->IsCollisionIgnored(first,second));
    auto changed=original; changed.layers2D.Set(0,1,false); ASSERT_TRUE(SetSceneCollisionSettings(*play,changed,error));
    ASSERT_TRUE(manager.DiscardPlaySandbox(&error))<<error; EXPECT_EQ(manager.GetCurrentScene(),edit); EXPECT_EQ(GetSceneCollisionSettings(*edit),original);
    EXPECT_EQ(editWorld->GetCollisionLayers(),original.layers2D); EXPECT_TRUE(playHub->closed); EXPECT_FALSE(editHub->closed); EXPECT_EQ(playWorld->GetStatistics().bodyCount,0u);
}
