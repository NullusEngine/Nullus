#pragma once
#include "Components/Component.h"
#include <Physics/PhysicsWorld2D.h>
#include <Physics/PhysicsPoseHistory.h>
#include <memory>
#include "Components/CharacterController2DComponent.generated.h"

namespace NLS::Engine
{
CLASS(NLS_ENGINE_API CharacterController2DComponent, Scriptable, ComponentMenu("Physics 2D/Character Controller"), Tag("DisallowMultipleComponent")) : public Component
{
public:
    GENERATED_BODY()
    CharacterController2DComponent();
    ~CharacterController2DComponent() override;
    void OnDestroy() override;
    void OnDisable() override;
    void Synchronize();
    void ReadSimulationPose();
    void ApplyPendingCommands();
    void Release();
    void ReleaseToScene(Scene& scene);
    void ResetSimulation();
    void ResetInterpolation();
    void RefreshInterpolation();
    bool TryGetPresentationPose(double alpha,Physics::PhysicsPose& authoring,Physics::PhysicsPose& presented) const;
    Physics::CharacterSettings GetConfiguration() const;
    bool SetConfiguration(const Physics::CharacterSettings& settings,std::string& error);
    Physics::CharacterHandle2D GetCharacterHandle() const;
    Physics::BodyHandle2D GetBodyHandle() const;
    Physics::ShapeHandle2D GetShapeHandle() const;
    const std::string& LastError() const { return m_error; }
    FUNCTION(Scriptable) void Move(Maths::Vector2 horizontalVelocity);
    FUNCTION(Scriptable) void Jump(float speed=-1);
    FUNCTION(Scriptable) void DropThrough(float seconds=0.2f);
    FUNCTION(Scriptable) void Teleport(Maths::Vector2 foot,bool keepVelocity=false);
    FUNCTION(Scriptable) bool IsGrounded() const;
    FUNCTION(Scriptable) bool IsCeilingBlocked() const;
    FUNCTION(Scriptable) bool IsSideBlocked() const;
    FUNCTION(Scriptable) Maths::Vector2 GetVelocity() const;
private:
    void ReleaseWithContext(Scene* scene);
    PROPERTY() float radius=0.35f;
    PROPERTY() float height=1.8f;
    PROPERTY() float contactOffset=0.05f;
    PROPERTY() float stepOffset=0.3f;
    PROPERTY() float maxSlopeDegrees=45;
    PROPERTY() float groundSnapDistance=0.15f;
    PROPERTY() float gravityScale=1;
    PROPERTY() float maxFallSpeed=55;
    PROPERTY() float jumpSpeed=5;
    PROPERTY() float maxSpeed=30;
    PROPERTY() float pushForce=50;
    PROPERTY() uint32_t layers=1;
    PROPERTY() uint32_t collisionMask=0xffffffffu;
    PROPERTY() bool inheritPlatformMotion=true;
    struct RuntimeState;
    std::unique_ptr<RuntimeState> m_runtime;
    std::string m_error;
};
}
