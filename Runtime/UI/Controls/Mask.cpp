#include "UI/Controls/Mask.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace NLS::UI
{
namespace
{
    UIClipRect RectToMaskClip(const NLS::Maths::Rect& rect)
    {
        return { rect.x, rect.y, rect.x + rect.width, rect.y + rect.height };
    }

    NLS::Maths::Vector4 ResolveCornerRadii(const UIStyle& style)
    {
        NLS::Maths::Vector4 radii = style.cornerRadii;
        if (radii.x <= 0.0f && radii.y <= 0.0f && radii.z <= 0.0f && radii.w <= 0.0f)
            radii = { style.cornerRadius, style.cornerRadius, style.cornerRadius, style.cornerRadius };
        return radii;
    }

    // Emits the stencil shape. The caller marks the resulting batch as a mask-write draw; colour writes are disabled by
    // the renderer's mask pipeline, so the colour here is irrelevant.
    void AddMaskShape(UIDrawSnapshot& snapshot, const NLS::Maths::Rect& rect,
        const NLS::Maths::Vector4& requestedRadii, const uint32_t clipIndex, const uint64_t depth)
    {
        const float maxRadius = (std::min)(rect.width, rect.height) * 0.5f;
        const float topLeft = (std::min)(requestedRadii.x, maxRadius);
        const float topRight = (std::min)(requestedRadii.y, maxRadius);
        const float bottomRight = (std::min)(requestedRadii.z, maxRadius);
        const float bottomLeft = (std::min)(requestedRadii.w, maxRadius);
        if (topLeft <= 0.0f && topRight <= 0.0f && bottomRight <= 0.0f && bottomLeft <= 0.0f)
        {
            snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height,
                { 1.0f, 1.0f, 1.0f, 1.0f }, clipIndex, 0u, depth);
            return;
        }

        constexpr int segments = 6;
        std::vector<std::array<float, 2>> points;
        points.reserve(static_cast<size_t>(segments + 1) * 4u);
        constexpr float pi = 3.14159265358979323846f;
        const auto arc = [&](const float centerX, const float centerY, const float radius,
            const float start, const float end)
        {
            if (radius <= 0.0f)
            {
                points.push_back({ centerX, centerY });
                return;
            }
            for (int step = 0; step <= segments; ++step)
            {
                const float angle = start + (end - start) * static_cast<float>(step) / static_cast<float>(segments);
                points.push_back({ centerX + radius * std::cos(angle), centerY + radius * std::sin(angle) });
            }
        };
        arc(rect.x + topLeft, rect.y + topLeft, topLeft, pi, pi * 1.5f);
        arc(rect.x + rect.width - topRight, rect.y + topRight, topRight, pi * 1.5f, pi * 2.0f);
        arc(rect.x + rect.width - bottomRight, rect.y + rect.height - bottomRight,
            bottomRight, 0.0f, pi * 0.5f);
        arc(rect.x + bottomLeft, rect.y + rect.height - bottomLeft, bottomLeft, pi * 0.5f, pi);
        snapshot.AddTriangleFan(points, { 1.0f, 1.0f, 1.0f, 1.0f }, clipIndex, depth);
    }
}

Mask::Mask(std::string name, NLS::Guid nodeGuid)
    : UIElement(UIElementType::Panel, std::move(name), nodeGuid)
{
    AddClass("ui-mask");
}

void Mask::SetShowMaskGraphic(const bool show)
{
    if (m_showMaskGraphic == show)
        return;
    m_showMaskGraphic = show;
    MarkPaintDirty();
}

void Mask::SetMaskType(const EMaskType type)
{
    if (m_maskType == type)
        return;
    m_maskType = type;
    MarkPaintDirty();
}

void Mask::SetMaskImage(const uint64_t textureId, const uint32_t generation)
{
    if (m_maskImageTextureId == textureId && m_maskImageGeneration == generation)
        return;
    m_maskImageTextureId = textureId;
    m_maskImageGeneration = generation;
    MarkPaintDirty();
}

void Mask::SetMaskImageTextureId(const uint64_t textureId)
{
    SetMaskImage(textureId, 0u);
}

void Mask::SetInverted(const bool inverted)
{
    if (m_inverted == inverted)
        return;
    m_inverted = inverted;
    MarkPaintDirty();
}

bool Mask::PaintsBackground() const
{
    return m_showMaskGraphic;
}

uint32_t Mask::OnPaintChildrenBegin(UiPaintContext& context, const NLS::Maths::Rect& surfaceRect) const
{
    const NLS::Maths::Vector4 radii = ResolveCornerRadii(GetStyle());
    const uint32_t parentStack = context.GetMaskStackIndex();
    const bool clearFirst = context.GetStencilLayerCount() == 0u;

    const bool imageAlpha = m_maskType == EMaskType::ImageAlpha && m_maskImageTextureId != 0u;
    UIDrawMaskLayer layer;
    layer.kind = UIMaskKind::Stencil;
    layer.rect = RectToMaskClip(surfaceRect);
    layer.cornerRadii = radii;
    layer.inverted = m_inverted;
    if (imageAlpha)
    {
        layer.textureId = m_maskImageTextureId;
        layer.textureGeneration = m_maskImageGeneration;
    }
    uint32_t stencilDepth = 0u;
    if (!context.PushMaskLayer(context.Snapshot(), layer, stencilDepth) || stencilDepth == 0u)
        return 0u;

    auto& snapshot = context.Snapshot();
    const uint32_t clipIndex = context.GetClipIndex();
    const uint64_t depth = static_cast<uint64_t>(context.GetDepth());
    if (clearFirst)
    {
        snapshot.AddQuad(surfaceRect.x, surfaceRect.y, surfaceRect.x + surfaceRect.width,
            surfaceRect.y + surfaceRect.height, { 0.0f, 0.0f, 0.0f, 0.0f }, clipIndex, 0u, depth);
        auto& clear = snapshot.batches.back();
        clear.stencilClear = true;
        clear.maskStackIndex = parentStack;
    }

    if (imageAlpha)
    {
        // The template itself is the write: texels below half alpha are discarded by the
        // renderer's mask-write path, so only the image's opaque region enters the stencil.
        snapshot.AddTexturedQuad(
            surfaceRect.x, surfaceRect.y, surfaceRect.x + surfaceRect.width,
            surfaceRect.y + surfaceRect.height,
            { 0.0f, 0.0f }, { 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f },
            clipIndex, m_maskImageTextureId, depth, m_maskImageGeneration);
    }
    else
    {
        AddMaskShape(snapshot, surfaceRect, radii, clipIndex, depth);
    }
    auto& write = snapshot.batches.back();
    write.stencilWriteRef = stencilDepth;
    write.maskStackIndex = parentStack;
    return stencilDepth;
}

void Mask::OnPaintChildrenEnd(UiPaintContext& context, const NLS::Maths::Rect&, const uint32_t token) const
{
    if (token != 0u)
        context.PopMaskLayer();
}
}
