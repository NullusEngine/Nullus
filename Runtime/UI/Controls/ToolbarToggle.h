#pragma once

#include "UI/Controls/ToolbarButton.h"

#include "Controls/ToolbarToggle.generated.h"

namespace NLS::UI
{
    // A toolbar button with a latched state: ToolbarToggle shows its on-state as a
    // highlighted surface behind the icon, never as a checkbox. The latch is the button
    // controller's toggle mode, shared with ordinary toggle buttons.
    CLASS(NLS_UI_API ToolbarToggle, ElementType("ToolbarToggle")) : public ToolbarButton
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new ToolbarToggle(std::move(name), nodeGuid);
        }

        explicit ToolbarToggle(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~ToolbarToggle() override = default;

        ToolbarToggle(const ToolbarToggle&) = delete;
        ToolbarToggle& operator=(const ToolbarToggle&) = delete;

        void SetToggled(bool toggled);
        [[nodiscard]] bool IsToggled() const;

    protected:
        void OnPaint(UiPaintContext& context) const override;
    };
}
