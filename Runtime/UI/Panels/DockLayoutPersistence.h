#pragma once

#include "UI/Panels/DockLayout.h"
#include "UI/Panels/Panel.h"
#include "UI/UIDef.h"

#include <string>
#include <string_view>
#include <vector>

namespace NLS::UI
{
// What one panel's saved state is: which panel, where it was docked, whether it was open, and how much space
// its dock took.
//
// Saved as a ratio rather than a pixel rectangle, because a split stored as a fraction survives a window resize
// and one stored as an offset does not. That is the whole reason this exists as a type rather than a
// hand-formatted line.
struct SavedPanelState
{
    // The panel's identity, not its name: the name is shown and can be translated, while the identity must not
    // change for a saved layout to keep finding the panel it was written for.
    std::string identity;
    EPanelDock dock = EPanelDock::Center;
    bool opened = true;
    // The ratio its dock took, or zero when the panel was floating.
    float splitRatio = 0.0f;
    // A floating panel's rectangle, preserved as a fraction of the surface for the same reason a split is.
    NLS::Maths::Rect floatingFraction {};
    // Panels that share this key are tabs of one floating window. Empty means the panel floats alone.
    std::string floatingGroup;
};

// Saves and restores a dock arrangement.
//
// The target architecture named this as part of UIManager, which was a set of unrelated facilities under one
// name: font loading, layout persistence, canvas ownership, render-stage timing, texture-view lifetime and scale.
// Everything else in that set already has a home -- UIFontAtlas loads fonts, UITextureRegistry retires texture
// views at a safe frame, YogaLayoutEngine knows the scale -- and layout persistence did not. It is the one part
// worth rebuilding, and it is a small, testable thing on its own.
//
// What it does NOT do: touch the filesystem beyond the one path it is given, run on a timer, or decide when a
// save is worth doing. A host that wants an autosave calls HasPendingChange() each frame and saves when the
// interval it chose has elapsed. Reaching for a clock here would make the type untestable by making its
// behaviour depend on when it was called.
class NLS_UI_API DockLayoutPersistence
{
public:
    DockLayoutPersistence() = default;
    ~DockLayoutPersistence() = default;

    DockLayoutPersistence(const DockLayoutPersistence&) = delete;
    DockLayoutPersistence& operator=(const DockLayoutPersistence&) = delete;

    // Captures the arrangement the registry currently holds, together with the layout's side ratios.
    //
    // Closed panels are recorded too, with `opened = false`: a panel the user closed must reopen closed after a
    // reload, or every restart quietly undoes the user's decision.
    [[nodiscard]] std::vector<SavedPanelState> Capture(const PanelRegistry& registry, const DockLayout& layout) const;

    // Restores a saved arrangement onto a registry and layout.
    //
    // Panels the save does not name are left as they are rather than being closed: a panel added in a later build
    // of the editor -- or by a plugin -- has no entry in a layout written before it existed, and closing it would
    // make it invisible until the user found the menu that reopens it.
    //
    // Returns how many panels the saved state found. A caller that restores a layout referring to panels this
    // build does not have learns how much of it was applied, which is the difference between "the layout was
    // restored" and "the layout was restored as far as it could be".
    uint32_t Restore(const std::vector<SavedPanelState>& saved, PanelRegistry& registry, DockLayout& layout);

    // Serialises the states to the format the file holds.
    //
    // One line per panel, tab-separated: identity, dock, opened, ratio, the floating rect's four
    // fractions, then the floating window group. A text format rather than a binary one because a
    // layout file is the one thing a user might want to hand-edit to fix an editor window that
    // opened somewhere unusable.
    [[nodiscard]] static std::string Serialise(const std::vector<SavedPanelState>& saved);

    // Parses what Serialise wrote.
    //
    // A malformed line is skipped rather than failing the whole file: a layout whose last line was truncated by a
    // crash should still restore the panels before it, and a caller that got an empty result would have no way to
    // tell that from a layout with no panels.
    [[nodiscard]] static std::vector<SavedPanelState> Deserialise(std::string_view text);

    // Reads a layout from a file. Returns false when the file is absent, which is the ordinary first-run case and
    // not an error.
    [[nodiscard]] static bool LoadFromFile(const std::string& path, std::vector<SavedPanelState>& out);

    // Writes a layout to a file. Creates the parent directory if it is missing, so a first run does not fail on a
    // path the host computed rather than one the user made.
    [[nodiscard]] static bool SaveToFile(const std::string& path, const std::vector<SavedPanelState>& saved);

    // Whether the arrangement differs from the one last captured or recorded as saved.
    //
    // For a host that autosaves: it calls this each frame and writes only when something actually moved. A save
    // that ran every frame would rewrite the file on every pointer drag that resized a split.
    [[nodiscard]] bool HasPendingChange(const std::vector<SavedPanelState>& current) const;

    // Marks the arrangement as saved, so HasPendingChange stops reporting until it changes again.
    void MarkSaved(std::vector<SavedPanelState> saved);

private:
    std::vector<SavedPanelState> m_lastSaved {};
};
} // namespace NLS::UI
