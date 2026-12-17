#pragma once

#include "UI/Panels/IWindowBackend.h"

namespace NLS::UI
{
class Panel;

// Backend for a retained Panel. Repaint builds the panel's content/layout/command stream;
// Render replays it. The panel keeps ownership of its content, so this backend never
// reparents or copies the tree.
class NLS_UI_API PanelWindowBackend : public IWindowBackend
{
public:
    PanelWindowBackend(Panel& panel, EntityId entityId = EntityId::Invalid());
    ~PanelWindowBackend() override = default;

    PanelWindowBackend(const PanelWindowBackend&) = delete;
    PanelWindowBackend& operator=(const PanelWindowBackend&) = delete;

    [[nodiscard]] EntityId GetEntityId() const override { return m_entityId; }
    [[nodiscard]] VisualPanel* GetPanel() override;
    [[nodiscard]] const UIDrawSnapshot& GetSnapshot() const override { return m_snapshot; }
    [[nodiscard]] UIRenderTreeManager& GetRenderTree() override;

    void SetViewport(float width, float height, float dpiScale, uint64_t frameId) override;
    bool Repaint() override;
    bool RepaintCurrentContent() override;
    void Render(const std::function<void(const UIRenderCommand&)>& visitor) override;

    [[nodiscard]] Panel& GetSourcePanel() const { return m_panel; }

protected:
    [[nodiscard]] float GetViewportWidth() const { return m_width; }
    [[nodiscard]] float GetViewportHeight() const { return m_height; }
    [[nodiscard]] uint64_t GetViewportFrameId() const { return m_frameId; }

private:
    Panel& m_panel;
    UIDrawSnapshot m_snapshot;
    EntityId m_entityId;
    float m_width = 0.0f;
    float m_height = 0.0f;
    float m_dpiScale = 1.0f;
    uint64_t m_frameId = 0u;
};
}
