#include "PointerClickTracker.h"

#ifdef _WIN32
    #include <Windows.h>
#endif

namespace NLS::Windowing
{
uint32_t PointerClickTracker::Press(double seconds, Maths::Vector2 position, uint32_t button)
{
    const auto ms = static_cast<uint64_t>(seconds * 1000.0);
#ifdef _WIN32
    const Maths::Vector2 tolerance{GetSystemMetrics(SM_CXDOUBLECLK) * 0.5f, GetSystemMetrics(SM_CYDOUBLECLK) * 0.5f};
    return Press(ms, position, button, GetDoubleClickTime(), tolerance);
#else
    return Press(ms, position, button, 400u, {4.0f, 4.0f});
#endif
}
} // namespace NLS::Windowing
