#pragma once

namespace NLS::Editor
{
// Editor-local validation switches, set from launch arguments and read by the editor.
//
// They deliberately live here instead of in the shared engine diagnostics struct: that struct is part
// of the runtime ABI, so adding a debug-only flag to it would force every runtime module to rebuild
// (and any stale module to read the wrong offsets). A validation boolean has no business doing that.
inline bool& ValidationDockDragReplay()
{
    static bool requested = false;
    return requested;
}
}
