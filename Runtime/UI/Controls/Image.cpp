#include "UI/Controls/Image.h"

#include <algorithm>
#include <array>

namespace NLS::UI
{
NLS::Maths::Rect FitImageRect(
    const NLS::Maths::Vector2 boxSize,
    const NLS::Maths::Vector2 textureSize,
    const EImageFit fit)
{
    // A box with no extent draws nothing, and a texture with no extent has no ratio to preserve. Both fall back
    // to the box itself so a caller that has not loaded the texture yet still gets a rectangle it can lay out --
    // returning an empty rect would make a preview collapse to nothing the frame before the image arrived.
    if (boxSize.x <= 0.0f || boxSize.y <= 0.0f)
        return { 0.0f, 0.0f, 0.0f, 0.0f };
    if (textureSize.x <= 0.0f || textureSize.y <= 0.0f || fit == EImageFit::Stretch)
        return { 0.0f, 0.0f, boxSize.x, boxSize.y };

    const float boxAspect = boxSize.x / boxSize.y;
    const float textureAspect = textureSize.x / textureSize.y;

    if (fit == EImageFit::Contain)
    {
        // Fit entirely inside: the limiting axis is the one where the image is relatively larger. Comparing
        // ratios rather than multiplying avoids the overflow a caller with very large dimensions would hit.
        if (textureAspect > boxAspect)
        {
            // Wider than the box: width limits, height follows.
            const float height = boxSize.x / textureAspect;
            return { 0.0f, (boxSize.y - height) * 0.5f, boxSize.x, height };
        }

        // Taller than the box: height limits, width follows.
        const float width = boxSize.y * textureAspect;
        return { (boxSize.x - width) * 0.5f, 0.0f, width, boxSize.y };
    }

    // Cover: fill the box, cropping the axis that would otherwise overflow.
    if (textureAspect > boxAspect)
    {
        // Wider than the box: height fills, width overflows and is cropped from both sides.
        const float width = boxSize.y * textureAspect;
        return { (boxSize.x - width) * 0.5f, 0.0f, width, boxSize.y };
    }

    // Taller than the box: width fills, height overflows.
    const float height = boxSize.x / textureAspect;
    return { 0.0f, (boxSize.y - height) * 0.5f, boxSize.x, height };
}




ControlResult Image::Synchronize(const ImageOptions& options)
{
    ControlResult result{};

    // Compared field by field rather than with a defaulted operator== so the comparison does not depend on how
    // the nested maths types compare. A host calls this every frame; reporting `changed` on every frame would
    // make the element re-upload its UVs continuously.
    const bool changed = m_options.textureId != options.textureId ||
        m_options.textureGeneration != options.textureGeneration ||
        m_options.textureWidth != options.textureWidth ||
        m_options.textureHeight != options.textureHeight ||
        m_options.uvTopLeft != options.uvTopLeft ||
        m_options.uvBottomRight != options.uvBottomRight ||
        m_options.nineSlice != options.nineSlice ||
        m_options.fit != options.fit;

    // Tint updates paint but does not change the reported texture state.
    const bool tintChanged = m_options.tint.r != options.tint.r || m_options.tint.g != options.tint.g ||
        m_options.tint.b != options.tint.b || m_options.tint.a != options.tint.a;
    const bool sizeChanged = m_options.textureWidth != options.textureWidth ||
        m_options.textureHeight != options.textureHeight;
    m_options = options;
    if (sizeChanged)
        MarkLayoutDirty();
    if (changed || tintChanged)
        MarkPaintDirtyForElement();

    if (changed)
        result.changed = true;
    result.active = true;
    return result;
}

NLS::Maths::Rect Image::GetFittedRect(const NLS::Maths::Vector2 boxSize) const
{
    return FitImageRect(boxSize,
        { static_cast<float>(m_options.textureWidth), static_cast<float>(m_options.textureHeight) },
        m_options.fit);
}

NLS::Maths::Vector2 Image::GetLetterboxOffset(const NLS::Maths::Vector2 boxSize) const
{
    // Only Contain letterboxes: it is the one mode that leaves part of the box unused, and a caller that draws a
    // background behind the image needs to know where the image actually starts.
    const auto rect = GetFittedRect(boxSize);
    return { rect.x, rect.y };
}

bool Image::HasTextureUv() const
{
    return m_options.hasTextureUv;
}

void Image::SetTextureUv(const NLS::Maths::Vector2& topLeft, const NLS::Maths::Vector2& bottomRight)
{
    const auto clampedTop = NLS::Maths::Vector2{
        std::clamp(topLeft.x, 0.0f, 1.0f), std::clamp(topLeft.y, 0.0f, 1.0f)};
    const auto clampedBottom = NLS::Maths::Vector2{
        std::clamp(bottomRight.x, 0.0f, 1.0f), std::clamp(bottomRight.y, 0.0f, 1.0f)};
    if (m_options.hasTextureUv && m_options.uvTopLeft == clampedTop && m_options.uvBottomRight == clampedBottom)
        return;
    m_options.uvTopLeft = clampedTop;
    m_options.uvBottomRight = clampedBottom;
    m_options.hasTextureUv = true;
    MarkPaintDirtyForElement();
}

void Image::ClearTextureUv()
{
    if (!m_options.hasTextureUv)
        return;
    m_options.uvTopLeft = {0.0f, 0.0f};
    m_options.uvBottomRight = {1.0f, 1.0f};
    m_options.hasTextureUv = false;
    MarkPaintDirtyForElement();
}

float Image::GetAspectRatio() const
{
    // Zero rather than one for an unknown size: a caller reserving a box can tell "I do not know yet" from "this
    // is square", and a square guess would be wrong for every icon atlas.
    if (m_options.textureWidth == 0u || m_options.textureHeight == 0u)
        return 0.0f;
    return static_cast<float>(m_options.textureWidth) / static_cast<float>(m_options.textureHeight);
}

Image::Image(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Image, std::move(name), nodeGuid)
{
}

NLS::Maths::Vector2 Image::MeasureContent(const NLS::Maths::Vector2 availableContentSize) const
{
    (void)availableContentSize;

    // The texture's own pixel size. Zero when it has not loaded, which the base reads as "no opinion" and falls back
    // to the space available -- a preview reserving a box before its texture arrives would otherwise collapse.
    return { static_cast<float>(m_options.textureWidth), static_cast<float>(m_options.textureHeight) };
}

bool Image::IsNineSlice() const
{
    // Both conditions are needed: the insets say where to slice, and the texture size says where those insets are in
    // the source. Without the size the slicing arithmetic divides by zero.
    return !m_options.nineSlice.IsZero() && m_options.textureWidth > 0u && m_options.textureHeight > 0u;
}

void Image::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid() || !HasTexture())
        return;

    const auto surfaceRect = context.ToSurface(GetLayoutRect());
    if (surfaceRect.width <= 0.0f || surfaceRect.height <= 0.0f)
        return;

    // A no-op when the image is not a nine-slice, so the two paths do not have to be chosen by the caller.
    if (IsNineSlice())
    {
        PaintNineSlice(context, surfaceRect);
        return;
    }

    const auto clipIndex = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth());
    const std::array<float, 4> paintColor{ m_options.tint.r, m_options.tint.g, m_options.tint.b,
        std::clamp(m_options.tint.a * GetStyle().opacity, 0.0f, 1.0f) };

    // The fit mode decides the quad, as it does for a texture draw: Stretch takes the whole
    // box, Contain letterboxes inside it, and Cover fills it and crops the overflow through the
    // UVs. Only the nine-slice path above ignores the fit, which is its own scaling rule. The
    // arithmetic was already here (FitImageRect, used for layout offsets) -- the paint simply
    // never consulted it, so Contain and Cover both drew stretched boxes.
    const bool hasTextureSize = m_options.textureWidth > 0u && m_options.textureHeight > 0u;
    if (!hasTextureSize || m_options.fit == EImageFit::Stretch)
    {
        context.Snapshot().AddTexturedQuad(
            surfaceRect.x,
            surfaceRect.y,
            surfaceRect.x + surfaceRect.width,
            surfaceRect.y + surfaceRect.height,
            { m_options.uvTopLeft.x, m_options.uvTopLeft.y },
            { m_options.uvBottomRight.x, m_options.uvBottomRight.y },
            paintColor,
            clipIndex,
            m_options.textureId,
            depth,
            m_options.textureGeneration);
        return;
    }

    const auto fitted = FitImageRect(
        { surfaceRect.width, surfaceRect.height },
        { static_cast<float>(m_options.textureWidth), static_cast<float>(m_options.textureHeight) },
        m_options.fit);
    if (fitted.width <= 0.0f || fitted.height <= 0.0f)
        return;

    if (m_options.fit == EImageFit::Contain)
    {
        context.Snapshot().AddTexturedQuad(
            surfaceRect.x + fitted.x,
            surfaceRect.y + fitted.y,
            surfaceRect.x + fitted.x + fitted.width,
            surfaceRect.y + fitted.y + fitted.height,
            { m_options.uvTopLeft.x, m_options.uvTopLeft.y },
            { m_options.uvBottomRight.x, m_options.uvBottomRight.y },
            paintColor,
            clipIndex,
            m_options.textureId,
            depth,
            m_options.textureGeneration);
        return;
    }

    // Cover: the fitted rect overflows the box symmetrically; the visible slice of it is what
    // the UVs must span, so the quad stays the box and the crop happens in UV space.
    const float spanU = m_options.uvBottomRight.x - m_options.uvTopLeft.x;
    const float spanV = m_options.uvBottomRight.y - m_options.uvTopLeft.y;
    const float leftFraction = (std::clamp)(-fitted.x / fitted.width, 0.0f, 1.0f);
    const float rightFraction = (std::clamp)((surfaceRect.width - fitted.x) / fitted.width, 0.0f, 1.0f);
    const float topFraction = (std::clamp)(-fitted.y / fitted.height, 0.0f, 1.0f);
    const float bottomFraction = (std::clamp)((surfaceRect.height - fitted.y) / fitted.height, 0.0f, 1.0f);
    context.Snapshot().AddTexturedQuad(
        surfaceRect.x,
        surfaceRect.y,
        surfaceRect.x + surfaceRect.width,
        surfaceRect.y + surfaceRect.height,
        { m_options.uvTopLeft.x + spanU * leftFraction, m_options.uvTopLeft.y + spanV * topFraction },
        { m_options.uvTopLeft.x + spanU * rightFraction, m_options.uvTopLeft.y + spanV * bottomFraction },
        paintColor,
        clipIndex,
        m_options.textureId,
        depth,
        m_options.textureGeneration);
}

void Image::PaintNineSlice(UiPaintContext& context, const NLS::Maths::Rect& surfaceRect) const
{
    const float width = surfaceRect.width;
    const float height = surfaceRect.height;
    const float halfWidth = width * 0.5f;
    const float halfHeight = height * 0.5f;

    // The insets are clamped to half the box so the middle does not invert: a caller asking for a 60px border on a
    // 100px box would otherwise produce a negative middle width and the slices would overlap.
    float left = std::clamp(m_options.nineSlice.left, 0.0f, halfWidth);
    float right = std::clamp(m_options.nineSlice.right, 0.0f, halfWidth);
    float top = std::clamp(m_options.nineSlice.top, 0.0f, halfHeight);
    float bottom = std::clamp(m_options.nineSlice.bottom, 0.0f, halfHeight);

    // Scaled down proportionally when the two together exceed the box, which is what keeps an undersized box from
    // drawing overlapping slices while keeping their relative sizes.
    if (left + right > width)
    {
        const float scale = width / (left + right);
        left *= scale;
        right *= scale;
    }
    if (top + bottom > height)
    {
        const float scale = height / (top + bottom);
        top *= scale;
        bottom *= scale;
    }

    // The source insets, in UV. Clamped to half the texture for the same reason as the destination ones.
    const float textureWidth = static_cast<float>(m_options.textureWidth);
    const float textureHeight = static_cast<float>(m_options.textureHeight);
    const float sourceLeft = std::clamp(m_options.nineSlice.left, 0.0f, textureWidth * 0.5f) / textureWidth;
    const float sourceRight = std::clamp(m_options.nineSlice.right, 0.0f, textureWidth * 0.5f) / textureWidth;
    const float sourceTop = std::clamp(m_options.nineSlice.top, 0.0f, textureHeight * 0.5f) / textureHeight;
    const float sourceBottom = std::clamp(m_options.nineSlice.bottom, 0.0f, textureHeight * 0.5f) / textureHeight;

    // The four destination grid lines and the four source ones. Index 0 is the edge, 3 the opposite edge.
    const float x[4] = { surfaceRect.x, surfaceRect.x + left, surfaceRect.x + width - right, surfaceRect.x + width };
    const float y[4] = { surfaceRect.y, surfaceRect.y + top, surfaceRect.y + height - bottom, surfaceRect.y + height };
    const float u[4] = { m_options.uvTopLeft.x, m_options.uvTopLeft.x + sourceLeft,
        m_options.uvBottomRight.x - sourceRight, m_options.uvBottomRight.x };
    const float v[4] = { m_options.uvTopLeft.y, m_options.uvTopLeft.y + sourceTop,
        m_options.uvBottomRight.y - sourceBottom, m_options.uvBottomRight.y };

    const auto clipIndex = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth());
    const std::array<float, 4> color{ m_options.tint.r, m_options.tint.g, m_options.tint.b,
        std::clamp(m_options.tint.a * GetStyle().opacity, 0.0f, 1.0f) };

    uint32_t quadCount = 0u;
    for (uint32_t row = 0u; row < 3u; ++row)
    {
        // A row or column whose destination or source has no extent draws nothing. Skipping it rather than emitting a
        // degenerate quad keeps the vertex count honest and avoids a quad with identical corners.
        if (y[row + 1u] <= y[row] || v[row + 1u] <= v[row])
            continue;

        for (uint32_t column = 0u; column < 3u; ++column)
        {
            if (x[column + 1u] <= x[column] || u[column + 1u] <= u[column])
                continue;

            context.Snapshot().AddTexturedQuad(
                x[column], y[row], x[column + 1u], y[row + 1u],
                { u[column], v[row] },
                { u[column + 1u], v[row + 1u] },
                color,
                clipIndex,
                m_options.textureId,
                depth,
                m_options.textureGeneration);
            ++quadCount;
        }
    }

    // Every slice was degenerate -- a source region of zero extent, or a box too small for its own insets. Falling
    // back to one stretched quad is better than drawing nothing: the caller asked for an image and an image of the
    // right colour in the right rectangle is closer to that than a gap.
    if (quadCount == 0u)
    {
        context.Snapshot().AddTexturedQuad(
            surfaceRect.x, surfaceRect.y,
            surfaceRect.x + width, surfaceRect.y + height,
            { m_options.uvTopLeft.x, m_options.uvTopLeft.y },
            { m_options.uvBottomRight.x, m_options.uvBottomRight.y },
            color,
            clipIndex,
            m_options.textureId,
            depth,
            m_options.textureGeneration);
    }
}

void Image::SetTextureId(const uint64_t textureId)
{
    // A cleared texture reports no size or generation.
    if (m_options.textureId == textureId)
        return;

    m_options.textureId = textureId;
    if (textureId == 0u)
    {
        m_options.textureGeneration = 0u;
        m_options.textureWidth = 0u;
        m_options.textureHeight = 0u;
    }

    MarkPaintDirtyForElement();
    MarkLayoutDirty();
}

} // namespace NLS::UI
