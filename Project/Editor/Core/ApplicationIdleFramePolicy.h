#pragma once

#include <cstdint>

namespace NLS::Editor
{
/**
 * @brief Allows a bounded input wait while the entire editing workspace is minimized.
 * @param minimized Whether the main native window is minimized.
 * @param editing Whether the editor is in edit mode.
 * @param hasFloatingWindows Whether a detached editor window is open.
 * @param draggingTab Whether a native tab drag proxy is active.
 * @return True when neither playback nor another editor window needs continuous polling.
 */
inline bool CanWaitForMinimizedEditorInput(bool minimized, bool editing, bool hasFloatingWindows, bool draggingTab)
{
    return minimized && editing && !hasFloatingWindows && !draggingTab;
}

inline bool ShouldPaceIdleEditorFrame(
    const bool powerSavingEnabled,
    const bool hasTransientInput,
    const bool hasMouseButtonDown,
    const bool hasPendingResizeTick,
    const bool isResizeTicking,
    const bool profilerRecording)
{
    return powerSavingEnabled &&
        !hasTransientInput &&
        !hasMouseButtonDown &&
        !hasPendingResizeTick &&
        !isResizeTicking &&
        !profilerRecording;
}

inline uint32_t GetIdleEditorFramePacingMilliseconds()
{
    return 2u;
}
} // namespace NLS::Editor
