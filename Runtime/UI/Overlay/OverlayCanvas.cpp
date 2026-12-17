#include "UI/Overlay/OverlayCanvas.h"

#include "UI/Core/UIElement.h"

#include <algorithm>

namespace NLS::UI
{
std::size_t UIOverlayCanvas::AddLayer(UIElement& content, const NLS::Maths::Rect rect,
    const uint64_t sortKey, const bool modal)
{
    UIOverlayLayer layer;
    layer.content = &content;
    layer.rect = rect;
    layer.sortKey = sortKey;
    layer.modal = modal;
    m_layers.push_back(layer);
    return m_layers.size() - 1u;
}

bool UIOverlayCanvas::RemoveLayer(const std::size_t index)
{
    if (index >= m_layers.size())
        return false;
    m_layers.erase(m_layers.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

void UIOverlayCanvas::Clear()
{
    m_layers.clear();
}

void UIOverlayCanvas::SetLayerVisible(const std::size_t index, const bool visible)
{
    if (index < m_layers.size())
        m_layers[index].visible = visible;
}

void UIOverlayCanvas::SetLayerRect(const std::size_t index, const NLS::Maths::Rect rect)
{
    if (index < m_layers.size())
        m_layers[index].rect = rect;
}

const UIOverlayLayer* UIOverlayCanvas::GetLayer(const std::size_t index) const
{
    return index < m_layers.size() ? &m_layers[index] : nullptr;
}

UIOverlayLayer* UIOverlayCanvas::GetLayer(const std::size_t index)
{
    return index < m_layers.size() ? &m_layers[index] : nullptr;
}

std::size_t UIOverlayCanvas::GetTopmostIndex() const
{
    std::size_t top = static_cast<std::size_t>(-1);
    uint64_t best = 0u;
    for (std::size_t index = 0u; index < m_layers.size(); ++index)
    {
        if (!m_layers[index].visible)
            continue;
        if (top == static_cast<std::size_t>(-1) || m_layers[index].sortKey >= best)
        {
            best = m_layers[index].sortKey;
            top = index;
        }
    }
    return top;
}

UIElement* UIOverlayCanvas::HitTest(const NLS::Maths::Vector2 point) const
{
    std::size_t modalIndex = static_cast<std::size_t>(-1);
    for (std::size_t index = 0u; index < m_layers.size(); ++index)
    {
        if (m_layers[index].visible && m_layers[index].modal)
        {
            if (modalIndex == static_cast<std::size_t>(-1) || m_layers[index].sortKey >= m_layers[modalIndex].sortKey)
                modalIndex = index;
        }
    }
    std::vector<std::size_t> candidates;
    for (std::size_t index = 0u; index < m_layers.size(); ++index)
    {
        if (m_layers[index].visible && (modalIndex == static_cast<std::size_t>(-1) || index == modalIndex))
            candidates.push_back(index);
    }
    std::stable_sort(candidates.begin(), candidates.end(),
        [this](const std::size_t left, const std::size_t right)
        {
            return m_layers[left].sortKey > m_layers[right].sortKey;
        });

    for (const auto index : candidates)
    {
        const auto& layer = m_layers[index];
        const NLS::Maths::Vector2 local{ point.x - layer.rect.x, point.y - layer.rect.y };
        if (local.x < 0.0f || local.y < 0.0f || local.x > layer.rect.width || local.y > layer.rect.height)
            continue;
        if (layer.content != nullptr)
        {
            if (auto* hit = layer.content->HitTest(local))
                return hit;
            if (layer.content->GetStyle().interactive)
                return layer.content;
        }
    }
    return nullptr;
}
}
