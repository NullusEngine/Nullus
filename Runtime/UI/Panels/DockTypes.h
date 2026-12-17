#pragma once

#include "UI/UIDef.h"

#include <cstdint>

namespace NLS::UI
{
// Where a released pane would go relative to the pane under the pointer. The values are kept
// separate from the layout tree so a host can report a drop target without exposing the tree.
enum class DockDropZone : uint8_t
{
    None,
    Left,
    Right,
    Top,
    Bottom,
    Center
};

// Axis a SplitView divides. Horizontal lays children out left to right; Vertical lays them out
// top to bottom, matching the orientation names the editor code already uses.
enum class DockSplitOrientation : uint8_t
{
    Horizontal,
    Vertical
};
} // namespace NLS::UI
