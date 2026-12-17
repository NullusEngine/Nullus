#pragma once

#include "Panels/AnalysisPanel.h"
#include "Panels/FrameDebugInspection.h"
#include <UI/Rendering/UITextureRegistry.h>
#include <UI/Rendering/UiDrawDataSnapshot.h>

#include "Rendering/Context/FrameDebugCapture.h"

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace NLS::Editor
{
/// @brief Inspects captured RHI events and their render targets.
class FrameDebuggerPanel final : public AnalysisPanel
{
public:
    FrameDebuggerPanel(const std::string& title, bool opened);
    ~FrameDebuggerPanel() override;

    /// @brief Refreshes capture availability and the current inspection state.
    void PrepareContent() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

    void CaptureNextFrame();
    // Re-arms with the per-event snapshot budget focused at the selected
    // event, so the next capture spends its budget on exact snapshots from
    // that draw onward.
    void RecaptureFromSelectedEvent();
    // Exact replay: re-issues the captured command stream up to the
    // selected event and caches the resulting framebuffer for preview.
    void ReplayToSelectedEvent();
    void SetContinuousCaptureEnabled(bool enabled);
    [[nodiscard]] bool IsContinuousCaptureEnabled() const;
    void SelectEvent(size_t index);
    void StepNextEvent();
    void StepPreviousEvent();
    void TogglePassCollapsed(size_t passOrdinal);

    [[nodiscard]] size_t GetEventCount() const { return m_events.size(); }
    [[nodiscard]] size_t GetSelectedEventIndex() const { return m_selectedIndex; }
    [[nodiscard]] bool HasCapture() const { return m_hasCapture; }

private:
    void PollCapture();
    void ReleasePreviews();
    void OnOpenChanged(bool opened) override;
    void BuildEventTree(UI::UIElement& root, float width, float height);
    void BuildPreview(RetainedEditorForm& form, float width);
    void BuildOutputControls(RetainedEditorForm& form, float width);
    void RefreshReplayPreview();
    void ResetInspection();
    int32_t m_attachment = 0;
    uint8_t m_channels = 7;
    float m_black = 0.0f;
    float m_white = 1.0f;
    FrameDebugPixels m_pixels;
    std::shared_ptr<Render::RHITexture> m_rawReplay;
    std::vector<FrameDebugProperty> m_mesh;
    std::vector<FrameDebugProperty> m_parameters;
    bool m_readBuffers = false;
    std::set<std::string> m_collapsedSections;
    std::string m_search;
    bool m_selectLastOnCapture = false;
    bool m_revealSelection = false;
    bool m_resizing = false;
    float m_dragOrigin = 0.0f;
    float m_treeWidth = 0.0f;
    float m_treeOffset = 0.0f;

    std::vector<NLS::Render::FrameDebugEvent> m_events;
    size_t m_selectedIndex = 0u;
    bool m_hasCapture = false;
    std::string m_statusText;
    // Registered UI preview for the current pass target (re-registered only
    // when the previewed view changes).
    const void* m_previewViewToken = nullptr;
    std::shared_ptr<NLS::Render::RHITextureView> m_previewView;
    NLS::UI::UiTextureId m_previewTextureId{};
    std::map<const void*, NLS::UI::UiTextureId> m_boundPreviewIds;
    std::vector<std::shared_ptr<NLS::Render::RHITextureView>> m_boundPreviewKeepAlive;
    std::vector<NLS::Render::FrameReplayCommand> m_replayStream;
    std::shared_ptr<NLS::Render::RHITexture> m_replayTexture;
    std::shared_ptr<NLS::Render::RHITextureView> m_replayView;
    int64_t m_replayEventIndex = -1;
    std::set<size_t> m_collapsedPasses;
};
}
