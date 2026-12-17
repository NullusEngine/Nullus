#pragma once

#include "UI/Core/UIElement.h"
#include "UI/UIDef.h"
#include "Reflection/Macros.h"

#include "Math/Rect.h"
#include "Math/Vector4.h"

#include <string>
#include <utility>

#include "Controls/RectMask2D.generated.h"

namespace NLS::UI
{
    // Inset around a RectMask2D's clip rectangle, in surface pixels.
    struct UIRectMaskPadding
    {
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
    };

    // A rectangular / rounded-rectangle mask.
    //
    // Unlike Mask this needs no stencil attachment: it clips children through the existing clip-rect path, and records
    // a Rect mask operation so the SDF shader pass can apply soft or rounded edges. The element's own background is
    // not clipped, matching RectMask2D's behaviour.
    //
    // Padding, corner radii and softness are stored as scalars so NXML can carry each one as an attribute.
    CLASS(NLS_UI_API RectMask2D final) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new RectMask2D(std::move(name), nodeGuid);
        }

        explicit RectMask2D(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~RectMask2D() override = default;

        RectMask2D(const RectMask2D&) = delete;
        RectMask2D& operator=(const RectMask2D&) = delete;

        void SetPadding(const UIRectMaskPadding& padding);
        [[nodiscard]] UIRectMaskPadding GetPadding() const;
        void SetPaddingLeft(float value);
        [[nodiscard]] float GetPaddingLeft() const { return m_paddingLeft; }
        void SetPaddingTop(float value);
        [[nodiscard]] float GetPaddingTop() const { return m_paddingTop; }
        void SetPaddingRight(float value);
        [[nodiscard]] float GetPaddingRight() const { return m_paddingRight; }
        void SetPaddingBottom(float value);
        [[nodiscard]] float GetPaddingBottom() const { return m_paddingBottom; }

        // Corner order matches UIStyle::cornerRadii. All-zero falls back to the style's radius.
        void SetCornerRadii(const NLS::Maths::Vector4& radii);
        [[nodiscard]] NLS::Maths::Vector4 GetCornerRadii() const;
        void SetCornerRadiusTopLeft(float value);
        [[nodiscard]] float GetCornerRadiusTopLeft() const { return m_cornerRadiusTopLeft; }
        void SetCornerRadiusTopRight(float value);
        [[nodiscard]] float GetCornerRadiusTopRight() const { return m_cornerRadiusTopRight; }
        void SetCornerRadiusBottomRight(float value);
        [[nodiscard]] float GetCornerRadiusBottomRight() const { return m_cornerRadiusBottomRight; }
        void SetCornerRadiusBottomLeft(float value);
        [[nodiscard]] float GetCornerRadiusBottomLeft() const { return m_cornerRadiusBottomLeft; }

        // SDF edge softness in surface pixels. Zero is a hard edge.
        void SetSoftness(float softness);
        [[nodiscard]] float GetSoftness() const { return m_softness; }

    protected:
        [[nodiscard]] bool ClipsChildren() const override { return true; }
        [[nodiscard]] NLS::Maths::Rect GetChildClipRect(const NLS::Maths::Rect& surfaceRect) const override;
        uint32_t OnPaintChildrenBegin(UiPaintContext& context, const NLS::Maths::Rect& surfaceRect) const override;
        void OnPaintChildrenEnd(UiPaintContext& context, const NLS::Maths::Rect& surfaceRect,
            uint32_t token) const override;

    private:
        PROPERTY(DisplayName("Padding Left"), Getter(GetPaddingLeft), Setter(SetPaddingLeft))
        float m_paddingLeft = 0.0f;

        PROPERTY(DisplayName("Padding Top"), Getter(GetPaddingTop), Setter(SetPaddingTop))
        float m_paddingTop = 0.0f;

        PROPERTY(DisplayName("Padding Right"), Getter(GetPaddingRight), Setter(SetPaddingRight))
        float m_paddingRight = 0.0f;

        PROPERTY(DisplayName("Padding Bottom"), Getter(GetPaddingBottom), Setter(SetPaddingBottom))
        float m_paddingBottom = 0.0f;

        PROPERTY(DisplayName("Corner Radius Top Left"), Getter(GetCornerRadiusTopLeft),
            Setter(SetCornerRadiusTopLeft))
        float m_cornerRadiusTopLeft = 0.0f;

        PROPERTY(DisplayName("Corner Radius Top Right"), Getter(GetCornerRadiusTopRight),
            Setter(SetCornerRadiusTopRight))
        float m_cornerRadiusTopRight = 0.0f;

        PROPERTY(DisplayName("Corner Radius Bottom Right"), Getter(GetCornerRadiusBottomRight),
            Setter(SetCornerRadiusBottomRight))
        float m_cornerRadiusBottomRight = 0.0f;

        PROPERTY(DisplayName("Corner Radius Bottom Left"), Getter(GetCornerRadiusBottomLeft),
            Setter(SetCornerRadiusBottomLeft))
        float m_cornerRadiusBottomLeft = 0.0f;

        PROPERTY(DisplayName("Softness"), Getter(GetSoftness), Setter(SetSoftness))
        float m_softness = 0.0f;
    };
}
