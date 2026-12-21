#pragma once
#include "ScriptRuntime.h"
#include <Engine/UI/UIRuntimeService.h>
#include <UI/Events/GamepadUIInput.h>
#include <UI/Events/UIWindowInput.h>
#include <Engine/SceneSystem/SceneManager.h>
#include <Engine/Audio/AudioDevice.h>
#include <Input/InputDomain.h>
#include <Physics/FixedStepClock.h>
#include <Engine/ECS/RuntimeWorld.h>
namespace NLS::Windowing { class PlatformInputBackend; }
namespace NLS::ECS { class WorldBinding; }

namespace NLS::Scripting
{
// Simulation belongs to a session, never to a camera or an editor repaint.
class NLS_SCRIPTING_API RuntimePlaySession final
{
public:
    RuntimePlaySession();
    ~RuntimePlaySession();
    ScriptStatus Begin(ScriptRuntime& scripts, Engine::SceneManager& scenes, uint64_t sessionId,
        std::shared_ptr<Engine::AudioDevice> audio = {});
    void Tick(float unscaledDeltaTime);
    void Step();
    using ECSSetup = std::function<void(Engine::RuntimeWorld&, Engine::Scene&)>;
    void EnableECS(ECSSetup setup = {}, ECS::WorldConfig config = {});
    void DisableECS();
    Engine::RuntimeWorld* GetECS() { return m_ecs.get(); }
    const Engine::RuntimeWorld* GetECS() const { return m_ecs.get(); }
    bool ConfigurePhysicsTiming(const Physics::FixedStepSettings& settings, std::string& error);
    void ConfigureInput(Input::InputSystem& system, Windowing::PlatformInputBackend* textBackend = nullptr);
    std::shared_ptr<Input::InputUser> GetInputUser() const { return m_inputUser; }
    Input::InputDomain* GetInputDomain() { return m_inputDomain.get(); }
    void SetPaused(bool paused);
    void NotifyFocus(bool focused);
    void SetMuted(bool muted) { if(m_audio)m_audio->SetMuted(m_sessionId,muted); }
    size_t GetAudioVoiceCount() const { return m_audio ? m_audio->GetVoiceCount(m_sessionId) : 0; }
    ScriptStatus End(bool restoreScriptHost = true);
    void PrepareToStop();
    [[nodiscard]] bool IsActive() const { return m_scripts != nullptr; }
    [[nodiscard]] uint64_t GetSessionId() const { return m_sessionId; }
    [[nodiscard]] const ScriptFrameContext& GetFrame() const { return m_frame; }
    [[nodiscard]] double GetLastTickMilliseconds() const { return m_lastTickMilliseconds; }
    [[nodiscard]] const Physics::FixedStepClock& GetPhysicsClock() const { return m_fixedClock; }
    [[nodiscard]] double GetPhysicsInterpolationAlpha() const { return m_physicsInterpolationAlpha; }
    [[nodiscard]] double GetDroppedPhysicsTime() const { return m_fixedClock.GetDroppedTime() + m_frameClippedPhysicsTime; }
    Engine::UIRuntimeService& GetUI() { return m_ui; }
    NLS::UI::GamepadUIInput* GetUIInput() { return m_uiGamepad.get(); }
    void ConfigureUI(uint32_t width,uint32_t height,float dpi=1,uint32_t display=0);
private:
    void TickFrame(float unscaledDeltaTime, bool singleStep);
    void RunECSPhase(ECS::SystemPhase phase, const ScriptFrameContext& frame);
    bool m_ecsEnabled = false, m_ecsStarted = false;
    ECS::WorldConfig m_ecsConfig;
    ECSSetup m_ecsSetup;
    std::unique_ptr<Engine::RuntimeWorld> m_ecs;
    std::unique_ptr<ECS::WorldBinding> m_ecsScriptBinding;
    void PumpInput();
    /** @brief Releases text positioning and native pointer capture owned by this session. */
    void ReleaseWindowInput();
    Input::InputSystem* m_inputSystem = nullptr;
    Windowing::PlatformInputBackend* m_textBackend = nullptr;
    std::weak_ptr<const void> m_textBackendLifetime;
    uint64_t m_compositionSequence = 0;
    Input::WindowId m_textInputWindow;
    std::unique_ptr<Input::InputDomain> m_inputDomain;
    std::shared_ptr<Input::InputUser> m_inputUser;
    uint64_t m_inputFrame = UINT64_MAX;
    bool m_stepInputActive = false;
    NLS::UI::UIWindowInput m_windowInput;
    void RunPhase(ScriptCallback callback, const ScriptFrameContext& frame, const std::function<void()>& body);
    void DispatchEvent(Engine::GameObject* owner, ScriptCallback callback, const ScriptFrameContext& frame,
        NativeObjectHandle other = {}, bool value = false);
    void DispatchContacts(Engine::Scene& scene, const std::vector<Physics::ContactEvent>& contacts, const ScriptFrameContext& frame);
    ScriptRuntime* m_scripts = nullptr;
    Engine::SceneManager* m_scenes = nullptr;
    ScriptFrameContext m_frame;
    Physics::FixedStepClock m_fixedClock;
    bool m_physicsTimingConfigured = false;
    double m_physicsInterpolationAlpha = 0;
    double m_frameClippedPhysicsTime = 0;
    double m_fixedTime = 0;
    uint64_t m_sessionId = 0;
    Engine::UIRuntimeService m_ui;
    std::shared_ptr<NLS::UI::GamepadUIInput> m_uiGamepad;
    std::shared_ptr<Engine::AudioDevice> m_audio;
    bool m_paused=false;
    bool m_focused=false;
    bool m_endStarted=false;
    uint32_t m_uiWidth=1,m_uiHeight=1;
    float m_uiDpi=1;
    double m_lastTickMilliseconds=0;
};
}
