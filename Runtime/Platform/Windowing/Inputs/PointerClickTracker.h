#pragma once

#include "PlatformDef.h"
#include <Math/Vector2.h>
#include <cmath>
#include <cstdint>

namespace NLS::Windowing
{
// Counts a nearby series of button presses using the host's native timing and
// distance limits. The fourth press starts a new selection gesture.
class PointerClickTracker final
{
public:
    /**
     * @brief Counts native presses using the system's double-click settings.
     * @param seconds Timestamp of the original input sample in seconds.
     * @param position Pointer in native client coordinates.
     * @param button Native mouse button.
     * @return Consecutive press count from one to three.
     */
    NLS_PLATFORM_API uint32_t Press(double seconds, Maths::Vector2 position, uint32_t button);

    uint32_t Press(uint64_t timeMs, Maths::Vector2 position, uint32_t button,
        uint64_t intervalMs, Maths::Vector2 distance)
    {
        const bool continues = m_count != 0u && button == m_button &&
            timeMs >= m_lastTime && timeMs - m_lastTime <= intervalMs &&
            std::abs(position.x - m_origin.x) <= distance.x &&
            std::abs(position.y - m_origin.y) <= distance.y;
        m_count = continues && m_count < 3u ? m_count + 1u : 1u;
        if (m_count == 1u)
            m_origin = position;
        m_lastTime = timeMs;
        m_button = button;
        return m_count;
    }

    void Reset() { m_count = 0u; }

private:
    uint64_t m_lastTime = 0u;
    Maths::Vector2 m_origin{};
    uint32_t m_button = 0u;
    uint32_t m_count = 0u;
};
}
