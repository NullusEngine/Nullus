#pragma once
#include <UI/Panels/Panel.h>
#include <Input/InputAction.h>
#include <Input/InputRecorder.h>
#include <filesystem>
#include <unordered_set>

namespace NLS::Editor
{
class InputAssetEditor final : public UI::Panel
{
public:
    InputAssetEditor(const std::string& title, bool opened);
    bool HasCurrentKeyboardFocus() const { return IsOpened() && IsFocused(); }
    /// @brief Observes input asset edits, live devices and recording progress.
    void PrepareContent() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
    bool OpenDocument(const std::filesystem::path& path);
    bool Save();
    bool StartRecording(Input::InputDomain& domain);
    void StopRecording() { m_recorder.Stop(); }
    bool SaveRecording(const std::filesystem::path& path);
    bool LoadRecording(const std::filesystem::path& path);
    bool ReplayRecording();
    const std::vector<std::string>& GetReplayDiagnostics() const { return m_replayDiagnostics; }
private:
    uint64_t m_revision = 1;
    unsigned m_currentTab = 0;
    std::unordered_set<std::string> m_expanded;
    Input::InputDomain* RecordingDomain() const;
    std::span<const Input::InputReplayRecord> Recording() const;
    Input::InputDefinition m_definition;
    std::filesystem::path m_path;
    std::vector<std::string> m_diagnostics;
    bool m_dirty = false;
    Input::InputRecorder m_recorder;
    std::vector<Input::InputReplayRecord> m_loadedReplay;
    std::vector<Input::InputReplayBatch> m_replaySnapshots;
    std::vector<std::string> m_replayDiagnostics;
    std::string m_recordingPath;
    bool m_useLoadedReplay = false;
    int m_recordSource = 0;
    uint64_t m_replayBatches = 0, m_replayDynamicEvents = 0, m_replayFixedEvents = 0;
};
}
