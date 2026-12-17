#pragma once

#include "UI/Controls/BaseSlider.h"

#include "Controls/Scroller.generated.h"
#include "Reflection/Macros.h"

namespace NLS::UI
{
    // Scrollbar position as a 0..1 value. The content offset is the caller's business; a Scroller only says where
    // in the range the thumb sits and when the user moved it.
    CLASS(NLS_UI_API Scroller final, ElementType("Scrollbar")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new Scroller(std::move(name), nodeGuid);
        }
        Scroller(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void SetFieldValue(float value);
        [[nodiscard]] float GetValue() const { return m_value; }
        void SetPageSize(float pageSize);
        [[nodiscard]] float GetPageSize() const { return m_pageSize; }
        void SetDirection(UISliderDirection direction);
        [[nodiscard]] UISliderDirection GetDirection() const { return m_direction; }

        void OnPaint(UiPaintContext& context) const override;
        void OnDefaultAction(UIEvent& event) override;

        std::function<void(float value)> OnValueChanged;

        // Links the scrollbar to a scroll region: dragging the thumb moves the
        // region, and the region's wheel/offset changes move the thumb.
        void BindScrollView(class ScrollView* scrollView);
        [[nodiscard]] class ScrollView* GetBoundScrollView() const { return m_scrollView; }
        void RefreshFromScrollView();

    private:
        [[nodiscard]] float ButtonLength(float length) const;
        [[nodiscard]] float ThumbLength(float travel) const;
        float m_value = 0.0f;
        float m_pageSize = 0.1f;
        UISliderDirection m_direction = UISliderDirection::Vertical;
        class ScrollView* m_scrollView = nullptr;
        bool m_dragging = false;
        float m_dragGrabOffset = 0.0f;
        float m_pointerAlong = -1.0f;
        bool m_syncingScrollView = false;
    };
}
