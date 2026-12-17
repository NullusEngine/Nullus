#pragma once

#include "UI/Panels/GUIView.h"

namespace NLS::UI
{
    class Panel;

    // Bridges a retained Panel into the GUIView host contract. It owns no content tree: the panel remains the source of
    // its tree and its input state, and this view only gives it a per-view surface.
    class NLS_UI_API PanelView final : public GUIView
    {
    public:
        explicit PanelView(Panel& panel, EntityId entityId = EntityId::Invalid());
        ~PanelView() override = default;

        [[nodiscard]] Panel& GetSourcePanel() const { return m_panel; }

        [[nodiscard]] UIElement* GetHoveredElement() const override;
        [[nodiscard]] bool HasActivePointerInteraction() const override;
        bool Dispatch(const UIInputEvent& input) override;
        void CancelInput() override;

    private:
        Panel& m_panel;
    };
}
