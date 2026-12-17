#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/ToolbarSpacer.generated.h"

namespace NLS::UI
{
    // Fixed-width empty space in a toolbar row. Flexible spacers are layout (a growing child),
    // this is the constant kind a toolbar inserts between groups.
    CLASS(NLS_UI_API ToolbarSpacer final, ElementType("ToolbarSpacer")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new ToolbarSpacer(std::move(name), nodeGuid);
        }

        explicit ToolbarSpacer(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~ToolbarSpacer() override = default;

        ToolbarSpacer(const ToolbarSpacer&) = delete;
        ToolbarSpacer& operator=(const ToolbarSpacer&) = delete;

        void SetSpacerWidth(float width) { m_width = width; MarkLayoutDirty(); }
        [[nodiscard]] float GetSpacerWidth() const { return m_width; }

    protected:
        [[nodiscard]] Maths::Vector2 MeasureContent(Maths::Vector2 availableContentSize) const override;

    private:
        float m_width = 8.0f;
    };
}
