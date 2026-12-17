#include "IMGUI/GUIClip.h"

#include <algorithm>

namespace NLS::IMGUI
{
namespace
{
    NLS::Maths::Rect Intersect(const NLS::Maths::Rect& a, const NLS::Maths::Rect& b)
    {
        const float left = (std::max)(a.x, b.x);
        const float top = (std::max)(a.y, b.y);
        const float right = (std::min)(a.x + a.width, b.x + b.width);
        const float bottom = (std::min)(a.y + a.height, b.y + b.height);
        return { left, top, (std::max)(0.0f, right - left), (std::max)(0.0f, bottom - top) };
    }
}

GUIClip& GUIClip::Current()
{
    static thread_local GUIClip clip;
    return clip;
}

void GUIClip::Push(const NLS::Maths::Rect& rect)
{
    if (m_stack.empty())
        m_stack.push_back(rect);
    else
        m_stack.push_back(Intersect(m_stack.back(), rect));
}

void GUIClip::Pop()
{
    if (!m_stack.empty())
        m_stack.pop_back();
}

void GUIClip::Clear()
{
    m_stack.clear();
}

const NLS::Maths::Rect& GUIClip::GetTopRect() const
{
    static const NLS::Maths::Rect empty{};
    return m_stack.empty() ? empty : m_stack.back();
}

NLS::Maths::Rect GUIClip::GetVisibleRect() const
{
    return m_stack.empty() ? NLS::Maths::Rect{} : m_stack.back();
}
}
