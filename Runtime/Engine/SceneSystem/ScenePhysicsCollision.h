#pragma once
#include "EngineDef.h"
#include <Eventing/Event.h>
#include <Physics/PhysicsWorld.h>
#include <Physics/PhysicsWorld2D.h>

namespace NLS::Engine
{
class Scene;
struct SceneCollisionSettings
{
    Physics::CollisionLayerMatrix layers3D,layers2D;
    bool operator==(const SceneCollisionSettings&) const = default;
    bool IsValid() const { return layers3D.IsValid() && layers2D.IsValid(); }
};
template<class Handle>
struct SceneActivationEvent
{
    Handle body;
    uint64_t owner=0,stepIndex=0; // Rigidbody component identity; zero when unmapped.
    bool awake=false;
};
struct ScenePhysicsEvents
{
    NLS::Event<const Physics::ContactEvent2D&> contacts2D;
    NLS::Event<const SceneActivationEvent<Physics::BodyHandle>&> activation3D;
    NLS::Event<const SceneActivationEvent<Physics::BodyHandle2D>&> activation2D;
    bool closed=false;
    NLS::Event<const Physics::JointState3D&> jointBreaks3D;
    NLS::Event<const Physics::JointState2D&> jointBreaks2D;
    NLS::Event<const Physics::CharacterHit3D&> characterHits3D;
    NLS::Event<const Physics::CharacterHit2D&> characterHits2D;
};

// Game-thread scene extension. Queues configuration/motion-independent filter
// changes for existing safe sync; it never mutates a world in an event callback.
NLS_ENGINE_API std::shared_ptr<ScenePhysicsEvents> GetPhysicsEvents(Scene& scene);
NLS_ENGINE_API SceneCollisionSettings GetSceneCollisionSettings(const Scene& scene);
NLS_ENGINE_API bool SetSceneCollisionSettings(Scene& scene,const SceneCollisionSettings& settings,std::string& error);
NLS_ENGINE_API bool IgnoreSceneCollision(Scene& scene,Physics::BodyHandle first,Physics::BodyHandle second,bool ignored);
NLS_ENGINE_API bool IgnoreSceneCollision(Scene& scene,Physics::BodyHandle2D first,Physics::BodyHandle2D second,bool ignored);

namespace PhysicsDetail
{
void CommitCollisionSettings(Scene& scene);
void ResetCollisionRuntime(Scene& scene);
void ReleaseCollisionState(Scene& scene);
bool ContactOwnerAlive(const Scene& scene,uint64_t owner,bool twoDimensional);
void DispatchPhysicsEvents(Scene& scene,const std::vector<Physics::ContactEvent2D>& contacts,
    const std::vector<Physics::ActivationEvent<Physics::BodyHandle>>& spatial,
    const std::vector<Physics::ActivationEvent<Physics::BodyHandle2D>>& planar);
void DispatchJointEvents(Scene& scene,const std::vector<Physics::JointState3D>& spatial,const std::vector<Physics::JointState2D>& planar);
void DispatchCharacterEvents(Scene& scene,const std::vector<Physics::CharacterHit3D>& spatial,const std::vector<Physics::CharacterHit2D>& planar);
}
}
