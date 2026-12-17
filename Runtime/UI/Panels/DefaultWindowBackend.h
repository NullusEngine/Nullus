#pragma once

#include "UI/Panels/IWindowBackend.h"
#include "UI/Core/VisualPanel.h"

#include <memory>

namespace NLS::UI
{
    // The default view backend: one VisualPanel, one snapshot, one entity identity. It is the baseline every other backend
    // (a game view, a preview, an editor panel) can derive from or replace.
    class NLS_UI_API DefaultWindowBackend final : public IWindowBackend
    {
    public:
        explicit DefaultWindowBackend(EntityId entityId = EntityId::Invalid());
        ~DefaultWindowBackend() override = default;

        DefaultWindowBackend(const DefaultWindowBackend&) = delete;
        DefaultWindowBackend& operator=(const DefaultWindowBackend&) = delete;

        void SetEntityId(EntityId entityId) { m_entityId = entityId; }
        [[nodiscard]] EntityId GetEntityId() const override { return m_entityId; }

        void SetRoot(std::unique_ptr<UIElement> root, bool refreshDeclaredListeners = false);
        void SetSettings(const PanelSettings& settings);

        [[nodiscard]] VisualPanel* GetPanel() override { return &m_panel; }
        [[nodiscard]] const VisualPanel* GetPanel() const { return &m_panel; }
        [[nodiscard]] const UIDrawSnapshot& GetSnapshot() const override { return m_snapshot; }
        [[nodiscard]] UIRenderTreeManager& GetRenderTree() override { return m_panel.GetRenderTree(); }
        [[nodiscard]] const UIDrawSnapshotDiagnostics& GetDiagnostics() const { return m_snapshot.diagnostics; }

        void SetViewport(float width, float height, float dpiScale, uint64_t frameId) override;
        bool Repaint() override;
        void Render(const std::function<void(const UIRenderCommand&)>& visitor) override;

    private:
        VisualPanel m_panel;
        UIDrawSnapshot m_snapshot;
        EntityId m_entityId;
    };
}
