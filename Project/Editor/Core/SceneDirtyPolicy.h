#pragma once

#include "Undo/EditorUndoService.h"

namespace NLS::Editor
{
// Reads the edit scene's undo scope. The revisions recorded against that scope
// are the authoritative record of every edit that a scene save would persist, so
// this is how the Editor learns that the scene has unsaved changes.
//
// A scene that was loaded and never edited has no scope state at all, which
// reads as clean; the scope keeps the save baseline in its savedRevision.
[[nodiscard]] inline bool IsEditSceneScopeDirty(
    const EditorUndoService& p_undo,
    const UndoScopeId& p_editSceneScope)
{
    if (!p_editSceneScope.IsValid())
        return false;
    return p_undo.GetScopeState(p_editSceneScope).IsDirty();
}

// Decides whether the Edit scene must raise its unsaved marker.
//
// The marker is deliberately sticky. It clears only when a save writes the scene
// or a scene load replaces it, because the scene also has dirty producers that
// never enter the undo timeline (asset rename propagation clears a mesh or
// material reference in place). Clearing the marker from the undo timeline alone
// could therefore erase a genuine unsaved change that the user still holds in the
// scene.
[[nodiscard]] inline bool ShouldMarkEditSceneDirty(
    const bool p_playSandboxActive,
    const bool p_editSceneScopeDirty,
    const bool p_alreadyMarkedDirty)
{
    // While Play runs the current scene is the disposable sandbox. Its edits must
    // never mark the saved Edit scene, and leaving Play restores the Edit scene
    // verbatim with the marker it had before Play started.
    if (p_playSandboxActive)
        return false;
    // MarkCurrentSceneDirty already raised the marker, and its event, once.
    if (p_alreadyMarkedDirty)
        return false;
    return p_editSceneScopeDirty;
}
} // namespace NLS::Editor
