#pragma once

#include "UI/UIDef.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"
#include "UI/Panels/IWindowBackend.h"
#include "UI/Panels/DefaultWindowBackend.h"
#include "UI/Events/InputEventQueue.h"
#include "UI/Events/UIInputRouter.h"

#include <Math/Rect.h>
#include <UI/Rendering/UIDrawSnapshot.h>

#include <functional>
#include <array>
#include <memory>
#include <string>

namespace NLS::UI
{
    // GUIView equivalent at the Nullus layer: one independently painted and input-routed surface.
    //
    //  gives every GUIView its own HWND and GfxDeviceWindow. Nullus still has one OS window, so this class owns
    // the parts that matter for UI correctness now: a VisualPanel, an input router, the view rectangle and the DPI.
    // A platform host can later bind one GUIView to one native window without changing this contract.
    class NLS_UI_API GUIView
    {
    public:
        explicit GUIView(std::string identity, std::string title = {});
        virtual ~GUIView();

        GUIView(const GUIView&) = delete;
        GUIView& operator=(const GUIView&) = delete;

        [[nodiscard]] const std::string& GetIdentity() const { return m_identity; }
        // The visible title used by tab strips/hosts. Defaults to the identity,
        // so a view never has to implement a parallel title channel just to be tabbed.
        [[nodiscard]] const std::string& GetTitle() const { return m_title; }
        void SetTitle(std::string title) { m_title = std::move(title); }
        // tab titleContent carries an unsaved marker and a tooltip. The tab strip uses the
        // marker in the visible label and the tooltip when a host exposes hover help.
        [[nodiscard]] bool HasUnsavedChanges() const { return m_hasUnsavedChanges; }
        void SetHasUnsavedChanges(bool value) { m_hasUnsavedChanges = value; }
        [[nodiscard]] const std::string& GetTooltip() const { return m_tooltip; }
        void SetTooltip(std::string tooltip) { m_tooltip = std::move(tooltip); }

        // tab titleContent can carry an icon beside the label. The dock draws it in the tab
        // and measures it into the tab width; a host that has no icon leaves it unset.
        struct TabIcon
        {
            uint64_t textureId = 0u;
            uint32_t textureGeneration = 0u;
            std::array<float, 2> uvMin{ 0.0f, 0.0f };
            std::array<float, 2> uvMax{ 1.0f, 1.0f };
            float width = 14.0f;
            float height = 14.0f;
        };
        [[nodiscard]] bool HasTabIcon() const { return m_tabIcon.textureId != 0u; }
        [[nodiscard]] const TabIcon& GetTabIcon() const { return m_tabIcon; }
        void SetTabIcon(TabIcon icon) { m_tabIcon = icon; }
        void ClearTabIcon() { m_tabIcon = {}; }

        void SetRect(const NLS::Maths::Rect& rect);
        [[nodiscard]] const NLS::Maths::Rect& GetRect() const { return m_rect; }

        void SetDPI(float pixelsPerPoint);
        [[nodiscard]] float GetDPI() const { return m_dpi; }

        void SetRoot(std::unique_ptr<UIElement> root);
        [[nodiscard]] UIElement* GetRoot() const;

        // Builds this view's local snapshot. Coordinates inside are view-local; the host offsets the snapshot when it
        // composes views, the same split the EditorViewHost uses for panels.
        virtual bool BuildFrame(NLS::UI::UIDrawSnapshot& snapshot, uint64_t frameId = 0u,
            bool rebuildContent = true);

        // Input positions are view-local. A host converts screen/window positions before calling this.
        virtual bool Dispatch(const UIInputEvent& input);
        // Rejects an event whose EntityId does not name this view; a valid id uses the same Dispatch path.
        bool ProcessEvent(EntityId entityId, const UIInputEvent& input);
        virtual void CancelInput();

        [[nodiscard]] UIInputRouter& GetInputRouter() { return m_input; }
        [[nodiscard]] const UIInputRouter& GetInputRouter() const { return m_input; }
        // Hosts use these virtual accessors when a view delegates input to a different routing surface.
        [[nodiscard]] virtual UIElement* GetHoveredElement() const { return m_input.GetHoveredElement(); }
        [[nodiscard]] virtual bool HasActivePointerInteraction() const
        {
            return m_input.HasPointerCapture() || m_input.HasPointerDown();
        }

        void SetFocused(bool focused) { m_focused = focused; }
        [[nodiscard]] bool IsFocused() const { return m_focused; }

        [[nodiscard]] IWindowBackend& GetBackend() { return *m_backend; }
        [[nodiscard]] const IWindowBackend& GetBackend() const { return *m_backend; }
        void SetBackend(std::unique_ptr<IWindowBackend> backend);

        [[nodiscard]] VisualPanel* GetPanel() { return m_backend->GetPanel(); }
        [[nodiscard]] const VisualPanel* GetPanel() const { return m_backend->GetPanel(); }

        // The render half of the two-phase panel schedule. A host calls BuildFrame for
        // repaint, then this once the frame's commands have been consumed.
        void Render(const std::function<void(const UIRenderCommand&)>& visitor)
        {
            m_backend->Render(visitor);
        }

    private:
        std::string m_identity;
        std::string m_title;
        std::string m_tooltip;
        TabIcon m_tabIcon;
        bool m_hasUnsavedChanges = false;
        NLS::Maths::Rect m_rect{};
        float m_dpi = 1.0f;
        bool m_focused = false;
        std::unique_ptr<IWindowBackend> m_backend;
        UIInputRouter m_input;
    };
}
