#pragma once

#include <Math/Vector3.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace NLS::Editor
{
/// @brief World-space grid geometry shared by Scene View drawing and snapping.
struct SceneGrid
{
    int normal = 1;
    Maths::Vector3 origin{};
    Maths::Vector3 spacing{1, 1, 1};
    float opacity = 1.0f;

    /// @brief Resolves the persistent user controls for a 2D or 3D Scene View.
    /// @param tools Grid and snapping preferences.
    /// @param planarXY Whether the Scene View is in 2D mode.
    /// @return Safe rendering and snapping parameters.
    template<class Settings>
    static SceneGrid FromSettings(const Settings& tools, bool planarXY)
    {
        return {planarXY ? 2 : (std::clamp)(tools.gridNormal, 0, 2), tools.gridOrigin, tools.GridSteps(), (std::clamp)(tools.gridOpacity, 0.0f, 1.0f)};
    }

    /// @brief Rounds only the requested coordinates relative to the grid origin.
    /// @param point World position of the handle.
    /// @param mask Bit 0 selects X, bit 1 selects Y and bit 2 selects Z.
    /// @return Position aligned on the selected axes.
    [[nodiscard]] Maths::Vector3 Align(Maths::Vector3 point, uint8_t mask = 7) const
    {
        for (int axis = 0; axis < 3; ++axis)
        {
            const float step = spacing[axis];
            if ((mask & (1u << axis)) && step > 0 && std::isfinite(step))
                point[axis] = origin[axis] + std::round((point[axis] - origin[axis]) / step) * step;
        }
        return point;
    }

    /// @brief Applies relative steps along a handle axis, or absolute alignment on world axes.
    /// @param pivot Starting world handle position.
    /// @param direction Unit drag axis.
    /// @param distance Signed motion along the axis.
    /// @param step Relative increment for the active handle axis.
    /// @param absolute Whether to use absolute grid snapping on aligned handles.
    /// @return Snapped displacement along the handle axis.
    [[nodiscard]] float SnapMotion(const Maths::Vector3& pivot, const Maths::Vector3& direction, float distance,
                                   float step, bool absolute) const
    {
        int axis = 0;
        for (int i = 1; i < 3; ++i)
            if (std::abs(direction[i]) > std::abs(direction[axis]))
                axis = i;
        if (absolute && std::abs(direction[axis]) > 0.99999f)
        {
            const auto aligned = Align(pivot + direction * distance, static_cast<uint8_t>(1u << axis));
            return (aligned[axis] - pivot[axis]) * direction[axis];
        }
        return step > 0 && std::isfinite(step) ? std::round(distance / step) * step : distance;
    }
};
} // namespace NLS::Editor
