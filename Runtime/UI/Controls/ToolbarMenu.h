#pragma once

#include "UI/Controls/Popup.h"
#include "UI/Controls/ToolbarButton.h"

#include "Controls/ToolbarMenu.generated.h"

#include <functional>

namespace NLS::UI
{
    class PopupManager;

    // A toolbar button with a dropdown arrow that opens a menu popup on click. The menu
    // content is built by the host's builder when the popup opens, and the popup lifecycle
    // (placement, outside-click dismissal) is the shared Popup/PopupManager machinery.
    CLASS(NLS_UI_API ToolbarMenu, ElementType("ToolbarMenu")) : public ToolbarButton
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new ToolbarMenu(std::move(name), nodeGuid);
        }

        explicit ToolbarMenu(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~ToolbarMenu() override = default;

        ToolbarMenu(const ToolbarMenu&) = delete;
        ToolbarMenu& operator=(const ToolbarMenu&) = delete;

        void SetPopupManager(PopupManager& manager) { m_manager = &manager; }
        void SetMenuBuilder(std::function<std::unique_ptr<UIElement>()> builder) { m_menuBuilder = std::move(builder); }
        void SetOwnerToken(uint64_t token) { m_ownerToken = token; }

        [[nodiscard]] bool IsMenuOpen() const { return m_popup.IsOpen(); }
        void ToggleMenu();

        // Reconciler/host sync from a declaration element: the builder captures this frame's
        // host state, so a retained menu must not keep the first frame's closure.
        void Synchronize(const ToolbarMenu& source);

    protected:
        [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;
        void OnPaint(UiPaintContext& context) const override;
        void OnDefaultAction(UIEvent& event) override;

    private:
        Popup m_popup;
        PopupManager* m_manager = nullptr;
        std::function<std::unique_ptr<UIElement>()> m_menuBuilder;
        uint64_t m_ownerToken = 0u;
    };
}
