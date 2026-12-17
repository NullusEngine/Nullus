#pragma once

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
    enum class UISplitOrientation : uint8_t
    {
        Horizontal,
        Vertical
    };

    // Two panes separated by one draggable divider. The panes are ordinary elements, so a split may contain any
    // retained control or another SplitContainer, which is the nesting a dock area needs.
    class NLS_UI_API SplitContainer final : public UIElement
    {
    public:
        SplitContainer(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~SplitContainer() override = default;

        SplitContainer(const SplitContainer&) = delete;
        SplitContainer& operator=(const SplitContainer&) = delete;

        void SetOrientation(UISplitOrientation orientation);
        [[nodiscard]] UISplitOrientation GetOrientation() const { return m_orientation; }

        void SetRatio(float ratio);
        [[nodiscard]] float GetRatio() const { return m_ratio; }

        [[nodiscard]] UIElement* GetFirstPane() const { return m_first; }
        [[nodiscard]] UIElement* GetSecondPane() const { return m_second; }

        void OnPaint(UiPaintContext& context) const override;
        void OnDefaultAction(UIEvent& event) override;

        [[nodiscard]] bool IsDragging() const { return m_dragging; }
        [[nodiscard]] bool IsOverDivider(NLS::Maths::Vector2 point) const;

    private:
        void ApplyPaneLayouts();

        UISplitOrientation m_orientation = UISplitOrientation::Horizontal;
        float m_ratio = 0.5f;
        UIElement* m_first = nullptr;
        UIElement* m_second = nullptr;
        bool m_dragging = false;
    };
}
