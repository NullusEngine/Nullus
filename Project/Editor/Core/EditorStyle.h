#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <Math/Color.h>

namespace NLS::UI { class UIStyleSheet; }

namespace NLS::Editor
{
// Editor chrome metrics are logical points. Panels and controls consume these
// values before DPI conversion so the same layout survives framebuffer scaling.
struct EditorMetrics final
{
    float menuHeight = 28.0f;
    float toolbarHeight = 32.0f;
    float statusHeight = 22.0f;
    float controlHeight = 24.0f;
    // The popup MenuItem style is a 16 point row at an 11 point font: text line, one point above
    // and two below. The editor font here is 12, so the row is 18 and the padding keeps the same
    // three point total around the line. See StyleSheets/Popups/common.uss
    // (.imgui-style-MenuItem) and dark.uss for the state colours.
    float popupRowHeight = 18.0f;
    float popupPadding = 2.0f;
    float toolbarGap = 2.0f;
    float panelGap = 4.0f;
    float cornerRadius = 2.0f;
    float borderWidth = 1.0f;
    float iconSize = 16.0f;
    float panelHeaderHeight = 24.0f;
    // The DockArea tab is 25-1 points tall; the tab strip is the one place that must match, or
    // a docked editor reads as a different product.
    float tabHeight = 24.0f;
    float menuFontSize = 13.0f;
    float bodyFontSize = 13.0f;
    float panelHeaderFontSize = 14.0f;
    float tabFontSize = 13.0f;
    // Added after the original fields so an editor that links against a previous build keeps the
    // offsets it was compiled with; these are consumed only by the menu popup.
    float popupFontSize = 12.0f;
    // The MenuItem style reserves 15 points for the check gutter and pads the text 22 from the
    // row edges; the shortcut column is separated from the label by the same slack.
    float popupItemPaddingLeft = 22.0f;
    float popupItemPaddingRight = 22.0f;
    float popupShortcutGap = 24.0f;
    // A hairline separates menu groups; the gap around it is about one third of a row.
    float popupSeparatorHeight = 7.0f;
};

enum class EditorThemeKind : uint8_t
{
    Dark,
    Light
};

void SetEditorThemePersistencePath(std::filesystem::path path);
bool LoadEditorTheme();
bool SaveEditorTheme();

void SetEditorThemeKind(EditorThemeKind kind);
[[nodiscard]] EditorThemeKind GetEditorThemeKind();

[[nodiscard]] std::shared_ptr<const NLS::UI::UIStyleSheet> GetEditorNSSTheme();
[[nodiscard]] const EditorMetrics& GetEditorMetrics();

// The checkmark is baked into a Shape, so it needs the resolved colour rather than a style class.
// Every other menu colour goes through the NSS tokens below.
[[nodiscard]] NLS::Maths::Color GetEditorMenuCheckmarkColor();

// Popup rows are painted by the shared GenericMenu, which resolves no style sheet of its own; the
// editor hands it the same `--editor-menu-highlight` / `--editor-menu-text-hover` values the NSS
// theme uses so a popup row and a selected top-bar category read as the same state.
[[nodiscard]] NLS::Maths::Color GetEditorMenuHighlightColor();
[[nodiscard]] NLS::Maths::Color GetEditorMenuTextHoverColor();

// The status bar's task-progress underline is a bare Panel painted by the host, so its colour
// comes from here rather than a stylesheet rule (a freshly built bar paints before the sheet
// resolution reaches the new element).
[[nodiscard]] NLS::Maths::Color GetEditorStatusProgressColor();
}
