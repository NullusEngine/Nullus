#pragma once

#include <Engine/ECS/Baking.h>
#include "Undo/EditorUndoService.h"
#include <chrono>

namespace NLS::Editor
{
// Editor-owned CPU preview. Capture and publication run on the editor thread;
// Play never receives this World or its entities.
class SceneBakingService final
{
public:
    using Clock = std::chrono::steady_clock;
    explicit SceneBakingService(EditorUndoService& undo,
        std::shared_ptr<NLS::ECS::ComponentRegistry> registry = {});
    ~SceneBakingService();
    SceneBakingService(const SceneBakingService&) = delete;
    SceneBakingService& operator=(const SceneBakingService&) = delete;

    // Called once per frame, including while Play is active. A scene switch in
    // Edit resets the cache; a Play sandbox leaves the Edit preview untouched.
    bool Tick(Engine::Scene* scene, bool editing, Clock::time_point now = Clock::now());
    void SetLive(bool live);
    bool IsLive() const { return m_live; }
    void RequestBake(Engine::BakingMode mode);
    void SetResourceRevisionProvider(std::function<std::optional<std::string>(const NLS::Guid&)> provider);
    void SetResourceReferenceRevisionProvider(
        std::function<std::optional<std::string>(const NLS::Guid&, std::string_view)> provider);
    bool BakeNow(Engine::BakingMode mode = Engine::BakingMode::Incremental);
    bool ExportScene(const std::filesystem::path& path,
        const std::function<bool(const std::filesystem::path&)>& import = {});
    std::string GetUnavailableReason() const;
    Engine::BakingPipeline& GetPipeline() { return m_pipeline; }
    Engine::BakingPreview& GetPreview() { return *m_preview; }
    const Engine::BakingResult& GetLastResult() const { return m_result; }
    uint64_t GetBakeCount() const { return m_bakeCount; }

private:
    Engine::Scene* ResolveScene() const;
    void ResetPreview();
    EditorUndoService& m_undo;
    UndoListenerToken m_listener = 0;
    std::shared_ptr<NLS::ECS::ComponentRegistry> m_registry;
    Engine::BakingPipeline m_pipeline;
    std::unique_ptr<Engine::BakingPreview> m_preview;
    Engine::BakingResult m_result;
    InstanceID m_scene = InstanceID_None;
    bool m_editing = true, m_live = false, m_dirty = true;
    std::optional<Engine::BakingMode> m_requested;
    Clock::time_point m_nextPoll {};
    uint64_t m_bakeCount = 0;
    std::function<std::optional<std::string>(const NLS::Guid&)> m_resourceRevision;
    std::function<std::optional<std::string>(const NLS::Guid&, std::string_view)> m_resourceReferenceRevision;
};
}
