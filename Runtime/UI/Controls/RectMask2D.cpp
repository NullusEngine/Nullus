#include "UI/Controls/RectMask2D.h"

#include <algorithm>
#include <utility>

namespace NLS::UI
{
namespace
{
    UIClipRect RectToMaskClip(const NLS::Maths::Rect& rect)
    {
        return { rect.x, rect.y, rect.x + rect.width, rect.y + rect.height };
    }

    NLS::Maths::Vector4 ResolveCornerRadii(const UIStyle& style, const NLS::Maths::Vector4& authored)
    {
        if (authored.x > 0.0f || authored.y > 0.0f || authored.z > 0.0f || authored.w > 0.0f)
            return authored;
        if (style.cornerRadii.x > 0.0f || style.cornerRadii.y > 0.0f ||
            style.cornerRadii.z > 0.0f || style.cornerRadii.w > 0.0f)
            return style.cornerRadii;
        return { style.cornerRadius, style.cornerRadius, style.cornerRadius, style.cornerRadius };
    }
}

RectMask2D::RectMask2D(std::string name, NLS::Guid nodeGuid)
    : UIElement(UIElementType::Panel, std::move(name), nodeGuid)
{
    AddClass("ui-rect-mask");
}

void RectMask2D::SetPadding(const UIRectMaskPadding& padding)
{
    m_paddingLeft = padding.left;
    m_paddingTop = padding.top;
    m_paddingRight = padding.right;
    m_paddingBottom = padding.bottom;
    MarkPaintDirty();
    MarkLayoutDirty();
}

UIRectMaskPadding RectMask2D::GetPadding() const
{
    return { m_paddingLeft, m_paddingTop, m_paddingRight, m_paddingBottom };
}

void RectMask2D::SetPaddingLeft(const float value)
{
    if (m_paddingLeft == value)
        return;
    m_paddingLeft = value;
    MarkPaintDirty();
    MarkLayoutDirty();
}

void RectMask2D::SetPaddingTop(const float value)
{
    if (m_paddingTop == value)
        return;
    m_paddingTop = value;
    MarkPaintDirty();
    MarkLayoutDirty();
}

void RectMask2D::SetPaddingRight(const float value)
{
    if (m_paddingRight == value)
        return;
    m_paddingRight = value;
    MarkPaintDirty();
    MarkLayoutDirty();
}

void RectMask2D::SetPaddingBottom(const float value)
{
    if (m_paddingBottom == value)
        return;
    m_paddingBottom = value;
    MarkPaintDirty();
    MarkLayoutDirty();
}

void RectMask2D::SetCornerRadii(const NLS::Maths::Vector4& radii)
{
    m_cornerRadiusTopLeft = radii.x;
    m_cornerRadiusTopRight = radii.y;
    m_cornerRadiusBottomRight = radii.z;
    m_cornerRadiusBottomLeft = radii.w;
    MarkPaintDirty();
}

NLS::Maths::Vector4 RectMask2D::GetCornerRadii() const
{
    return { m_cornerRadiusTopLeft, m_cornerRadiusTopRight,
        m_cornerRadiusBottomRight, m_cornerRadiusBottomLeft };
}

void RectMask2D::SetCornerRadiusTopLeft(const float value)
{
    if (m_cornerRadiusTopLeft == value)
        return;
    m_cornerRadiusTopLeft = value;
    MarkPaintDirty();
}

void RectMask2D::SetCornerRadiusTopRight(const float value)
{
    if (m_cornerRadiusTopRight == value)
        return;
    m_cornerRadiusTopRight = value;
    MarkPaintDirty();
}

void RectMask2D::SetCornerRadiusBottomRight(const float value)
{
    if (m_cornerRadiusBottomRight == value)
        return;
    m_cornerRadiusBottomRight = value;
    MarkPaintDirty();
}

void RectMask2D::SetCornerRadiusBottomLeft(const float value)
{
    if (m_cornerRadiusBottomLeft == value)
        return;
    m_cornerRadiusBottomLeft = value;
    MarkPaintDirty();
}

void RectMask2D::SetSoftness(const float softness)
{
    const float clamped = (std::max)(0.0f, softness);
    if (m_softness == clamped)
        return;
    m_softness = clamped;
    MarkPaintDirty();
}

NLS::Maths::Rect RectMask2D::GetChildClipRect(const NLS::Maths::Rect& surfaceRect) const
{
    NLS::Maths::Rect result = surfaceRect;
    result.x += m_paddingLeft;
    result.y += m_paddingTop;
    result.width -= m_paddingLeft + m_paddingRight;
    result.height -= m_paddingTop + m_paddingBottom;
    if (result.width < 0.0f)
        result.width = 0.0f;
    if (result.height < 0.0f)
        result.height = 0.0f;
    return result;
}

uint32_t RectMask2D::OnPaintChildrenBegin(UiPaintContext& context, const NLS::Maths::Rect& surfaceRect) const
{
    UIDrawMaskLayer layer;
    layer.kind = UIMaskKind::Rect;
    layer.rect = RectToMaskClip(GetChildClipRect(surfaceRect));
    layer.cornerRadii = ResolveCornerRadii(GetStyle(), GetCornerRadii());
    layer.softness = m_softness;
    uint32_t stencilDepth = 0u;
    return context.PushMaskLayer(context.Snapshot(), layer, stencilDepth) ? 1u : 0u;
}

void RectMask2D::OnPaintChildrenEnd(UiPaintContext& context, const NLS::Maths::Rect&, const uint32_t token) const
{
    if (token != 0u)
        context.PopMaskLayer();
}
}
