#include "UI/Rendering/UIShaderInfoAllocator.h"

#include <cmath>
#include <cstring>

namespace NLS::UI
{
void UIShaderInfoAllocator::Write(UIShaderInfo& target, const UITransform2D& transform,
    const NLS::Maths::Rect& clip, const float opacity)
{
    const float cosine = std::cos(transform.rotation);
    const float sine = std::sin(transform.rotation);
    target.transform[0] = cosine * transform.scale.x;
    target.transform[1] = -sine * transform.scale.y;
    target.transform[2] = transform.translation.x;
    target.transform[3] = sine * transform.scale.x;
    target.transform[4] = cosine * transform.scale.y;
    target.transform[5] = transform.translation.y;
    target.clip[0] = clip.x;
    target.clip[1] = clip.y;
    target.clip[2] = clip.x + clip.width;
    target.clip[3] = clip.y + clip.height;
    target.opacity = opacity;
}

uint64_t UIShaderInfoAllocator::Hash(const UIShaderInfo& info)
{
    const auto* bytes = reinterpret_cast<const uint8_t*>(&info);
    uint64_t hash = 1469598103934665603ull;
    for (size_t index = 0u; index < sizeof(UIShaderInfo); ++index)
    {
        hash ^= bytes[index];
        hash *= 1099511628211ull;
    }
    return hash;
}

uint32_t UIShaderInfoAllocator::Add(const UITransform2D& transform, const NLS::Maths::Rect& clip, const float opacity)
{
    UIShaderInfo info;
    Write(info, transform, clip, opacity);
    const uint64_t hash = Hash(info);
    auto& candidates = m_indexByHash[hash];
    for (const auto index : candidates)
    {
        const auto& existing = m_infos[index];
        if (std::memcmp(&existing, &info, sizeof(UIShaderInfo)) == 0)
            return index;
    }
    const uint32_t index = static_cast<uint32_t>(m_infos.size());
    m_infos.push_back(info);
    candidates.push_back(index);
    return index;
}

bool UIShaderInfoAllocator::Update(const uint32_t index, const UITransform2D& transform,
    const NLS::Maths::Rect& clip, const float opacity)
{
    if (index >= m_infos.size())
        return false;
    Write(m_infos[index], transform, clip, opacity);
    return true;
}

void UIShaderInfoAllocator::Reset()
{
    m_infos.clear();
    m_indexByHash.clear();
}

const UIShaderInfo* UIShaderInfoAllocator::Get(const uint32_t index) const
{
    return index < m_infos.size() ? &m_infos[index] : nullptr;
}
}
