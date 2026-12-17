#include "IMGUI/OptimizedGUIBlock.h"

#include <cmath>

namespace NLS::IMGUI
{
bool OptimizedGUIBlock::Begin(const bool changed, const float width, const float height)
{
    const bool sameExtent = m_hasCache && std::abs(m_width - width) < 0.5f && std::abs(m_height - height) < 0.5f;
    if (!changed && sameExtent)
    {
        m_recording = false;
        return false;
    }

    m_width = width;
    m_height = height;
    m_hasCache = false;
    m_recording = true;
    return true;
}

void OptimizedGUIBlock::End(NLS::UI::UIDrawSnapshot& snapshot)
{
    if (!m_recording)
        return;

    m_cache = snapshot;
    m_hasCache = true;
    m_recording = false;
}

bool OptimizedGUIBlock::Replay(NLS::UI::UIDrawSnapshot& output) const
{
    if (!m_hasCache || m_recording)
        return false;

    output = m_cache;
    ++m_replayCount;
    return true;
}

void OptimizedGUIBlock::Invalidate()
{
    m_hasCache = false;
    m_recording = false;
    m_cache = {};
}
}
