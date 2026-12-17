#include "UI/Rendering/UiPaintContext.h"

#include <algorithm>

namespace NLS::UI
{
namespace
{
    UIClipRect Intersect(const UIClipRect& left, const UIClipRect& right)
    {
        UIClipRect result;
        result.left = (std::max)(left.left, right.left);
        result.top = (std::max)(left.top, right.top);
        result.right = (std::min)(left.right, right.right);
        result.bottom = (std::min)(left.bottom, right.bottom);
        // A clip whose right edge crossed its left is empty rather than negative: keeping the negative extents
        // would make every later intersection with it compute from a rect that claims to extend backwards.
        if (result.right < result.left)
            result.right = result.left;
        if (result.bottom < result.top)
            result.bottom = result.top;
        return result;
    }
} // namespace

NLS::Maths::Rect UiPaintContext::ToSurface(const NLS::Maths::Rect& rect) const
{
    const float left = rect.x + m_layoutOrigin.x;
    const float top = rect.y + m_layoutOrigin.y;
    if (!m_hasTransform)
        return {left, top, rect.width, rect.height};

    // Both corners are mapped and the rectangle is rebuilt from them rather than mapping the origin and scaling the
    // size. Under a positive zoom the two agree; stating it from both corners is what keeps it correct if a future
    // transform ever flips an axis, where mapping only the origin would produce a negative size.
    const NLS::Maths::Vector2 topLeft = m_transform.Apply({ left, top });
    const NLS::Maths::Vector2 bottomRight =
        m_transform.Apply({ left + rect.width, top + rect.height });

    NLS::Maths::Rect mapped;
    mapped.x = topLeft.x;
    mapped.y = topLeft.y;
    mapped.width = bottomRight.x - topLeft.x;
    mapped.height = bottomRight.y - topLeft.y;
    return mapped;
}

bool UiPaintContext::PushMaskLayer(UIDrawSnapshot& snapshot, const UIDrawMaskLayer& layer,
    uint32_t& stencilDepth)
{
    stencilDepth = 0u;
    if (m_maskLayerCount >= MaxMaskDepth)
        return false;
    UIDrawMaskLayer layerData = layer;
    layerData.stencilDepth = layer.kind == UIMaskKind::Stencil ? m_stencilLayerCount + 1u : 0u;
    const uint32_t layerIndex = snapshot.AddMaskLayer(layerData);
    uint32_t layers[MaxMaskDepth] {};
    for (uint32_t index = 0u; index < m_maskLayerCount; ++index)
        layers[index] = m_maskLayerIndices[index];
    layers[m_maskLayerCount] = layerIndex;
    const uint32_t nextStack = snapshot.InternMaskStack(layers, m_maskLayerCount + 1u);
    m_maskStackHistory[m_maskLayerCount] = m_maskStackIndex;
    m_maskStencilHistory[m_maskLayerCount] = m_stencilLayerCount;
    m_maskLayerIndices[m_maskLayerCount] = layerIndex;
    ++m_maskLayerCount;
    if (layer.kind == UIMaskKind::Stencil)
        ++m_stencilLayerCount;
    m_maskStackIndex = nextStack;
    stencilDepth = layerData.stencilDepth;
    return true;
}

void UiPaintContext::PopMaskLayer()
{
    if (m_maskLayerCount == 0u)
        return;
    --m_maskLayerCount;
    m_maskStackIndex = m_maskStackHistory[m_maskLayerCount];
    m_stencilLayerCount = m_maskStencilHistory[m_maskLayerCount];
}

UiPaintContext UiPaintContext::ForChild(
    const UIClipRect* const localClip,
    const float ownOpacity,
    const bool accumulates,
    const Transform* const childTransform, const NLS::Maths::Vector2 parentOffset) const
{
    UiPaintContext child = *this;
    child.m_layoutOrigin += parentOffset;

    // Depth increases by one for every level, whether or not the parent painted anything: an invisible parent
    // still occupies a level, and a sort key that skipped it would put two siblings in the same bucket.
    child.m_depth = m_depth + 1u;

    // Opacity multiplies down the tree. A container at 50% has to composite its children at 50% too, or a
    // half-transparent panel would show opaque rows inside it.
    if (accumulates && ownOpacity < 1.0f)
        child.m_inheritedOpacity = m_inheritedOpacity * (std::max)(0.0f, ownOpacity);

    if (localClip != nullptr)
    {
        child.m_hasInheritedClip = true;
        child.m_inheritedClip = m_hasInheritedClip
            ? Intersect(m_inheritedClip, *localClip)
            : *localClip;
    }

    // Replaced rather than composed. A canvas's root sets the transform and every descendant inherits it unchanged;
    // composing a nested one would apply a mapping to coordinates that another mapping had already produced, and
    // neither was expressed in terms of the other's space.
    if (childTransform != nullptr)
    {
        child.m_transform = *childTransform;
        child.m_hasTransform = true;
    }

    return child;
}
} // namespace NLS::UI
