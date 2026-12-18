#include "Core/EditorStyle.h"

#include <UI/Styling/NSSParser.h>
#include <Debug/Logger.h>
#include <UI/Styling/UIStyleSheet.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <utility>
#include <vector>

namespace NLS::Editor
{
namespace
{
struct EditorNSSPalette
{
    NLS::Maths::Color panelBackground, toolbarBackground, fieldBackground, fieldHover, fieldSelected;
    // The fill a field takes when its value cannot be edited. Distinct from both the field and the
    // panel so a read-only row still reads as a field while never being mistaken for an editable one.
    NLS::Maths::Color fieldBackgroundReadOnly;
    // Slider groove and thumb. The skin paints these from its "slider horiz" and "slider
    // thumb" images, not from the field colours: the groove is a mid grey in both skins and the
    // thumb is the pale knob that sits on it.
    NLS::Maths::Color sliderTrack, sliderThumb;
    // Button state fills, from the "btn" skin centres in each skin.
    NLS::Maths::Color buttonBackground, buttonBackgroundHover, buttonBackgroundActive, buttonBackgroundOn;
    // Tab fills from the "tabbar on" (selected) and "toolbar back" (unselected) centres.
    NLS::Maths::Color tabBackground, tabBackgroundOn;
    // Progress track/fill and help-box severity accents, from the skin centres.
    NLS::Maths::Color progressTrack, progressFill;
    NLS::Maths::Color helpBoxBackground, helpBoxWarning, helpBoxError;
    NLS::Maths::Color statusProgress;
    NLS::Maths::Color accent, accentMuted, border, borderStrong, separator;
    NLS::Maths::Color subAssetSlate, subAssetShadow, subAssetSelection, subAssetSelectionText;
    NLS::Maths::Color assetPreviewSelected, assetLabelInactive;
    NLS::Maths::Color subAssetDisclosureBackground, subAssetDisclosureArrow;
    NLS::Maths::Color textPrimary, textMuted, textDisabled;
    // Menu popup tokens are separate from the field tokens: a menu is not a field. The dark
    // values come from the built-in skin (PopupWindowOff background, MenuItem images and the
    // MenuItem styles in StyleSheets/Popups).
    NLS::Maths::Color menuBackground, menuBorder;
    NLS::Maths::Color menuHighlight;
    NLS::Maths::Color menuText, menuTextHover, menuTextMuted, menuTextDisabled;
    NLS::Maths::Color menuSeparator, menuCheckmark;
    // Overlay chrome is separate from the toolbar: the default floating overlay background
    // is the user-overridable colour (black at 80% in the dark skin), not the toolbar grey.
    NLS::Maths::Color overlayBackground, overlayBorder, overlayHeader, overlayText;
    NLS::Maths::Color overlayHighlight;
    // Prefab override language: an added component is a translucent accent tint, overridden rows
    // use the accent line and a brighter accent text.
    NLS::Maths::Color prefabAddedBackground, prefabOverrideAccent, prefabOverrideText;
    // Hierarchy row language (game-object-tree-view styles): alternating rows, the unfocused
    // selection, the scene-visibility utility bar and the scene header background are all
    // distinct paints, not row-state variants.
    NLS::Maths::Color rowAlternate, selectedNoFocus, utilityBarBackground, sceneHeaderBackground;
};

EditorThemeKind g_editorThemeKind = EditorThemeKind::Dark;
std::filesystem::path g_editorThemePath;
std::shared_ptr<const NLS::UI::UIStyleSheet> g_editorNSSTheme;

EditorNSSPalette MakeLightPalette()
{
    EditorNSSPalette colors;
    colors.panelBackground = {0.88f, 0.89f, 0.91f, 1.0f};
    colors.toolbarBackground = {0.82f, 0.83f, 0.85f, 1.0f};
    colors.fieldBackground = {0.94f, 0.94f, 0.95f, 1.0f};
    colors.fieldHover = {0.84f, 0.87f, 0.92f, 1.0f};
    colors.fieldSelected = {0.243f, 0.490f, 0.906f, 1.0f};
    colors.fieldBackgroundReadOnly = {0.90f, 0.905f, 0.915f, 1.0f};
    colors.sliderTrack = {0.62f, 0.62f, 0.62f, 1.0f};
    colors.sliderThumb = {0.96f, 0.96f, 0.96f, 1.0f};
    colors.buttonBackground = {0.851f, 0.851f, 0.851f, 1.0f};
    colors.buttonBackgroundHover = {0.81f, 0.81f, 0.81f, 1.0f};
    colors.buttonBackgroundActive = {0.682f, 0.682f, 0.682f, 1.0f};
    colors.buttonBackgroundOn = {0.447f, 0.447f, 0.447f, 1.0f};
    colors.progressTrack = {0.713f, 0.713f, 0.713f, 1.0f};
    colors.progressFill = {0.424f, 0.616f, 0.969f, 1.0f};
    colors.helpBoxBackground = {0.91f, 0.91f, 0.91f, 1.0f};
    colors.helpBoxWarning = {0.60f, 0.42f, 0.12f, 1.0f};
    colors.helpBoxError = {0.69f, 0.19f, 0.19f, 1.0f};
    colors.statusProgress = {0.16f, 0.45f, 0.85f, 1.0f};
    colors.tabBackground = {0.82f, 0.82f, 0.82f, 1.0f};
    colors.tabBackgroundOn = {0.886f, 0.886f, 0.886f, 1.0f};
    colors.accent = {0.28f, 0.47f, 0.78f, 1.0f};
    colors.accentMuted = {0.28f, 0.47f, 0.78f, 0.35f};
    colors.border = {0.60f, 0.62f, 0.66f, 1.0f};
    colors.borderStrong = {0.40f, 0.44f, 0.52f, 1.0f};
    colors.separator = {0.67f, 0.68f, 0.71f, 1.0f};
    colors.subAssetSlate = {0.78f, 0.79f, 0.82f, 1.0f};
    colors.subAssetShadow = {0.0f, 0.0f, 0.0f, 0.24f};
    colors.assetPreviewSelected = {0.68f, 0.76f, 0.86f, 1.0f};
    colors.assetLabelInactive = {0.74f, 0.75f, 0.77f, 1.0f};
    colors.subAssetSelection = {0.08f, 0.42f, 0.66f, 1.0f};
    colors.subAssetSelectionText = {1.0f, 1.0f, 1.0f, 1.0f};
    colors.subAssetDisclosureBackground = {0.74f, 0.75f, 0.77f, 1.0f};
    colors.subAssetDisclosureArrow = {0.17f, 0.18f, 0.20f, 1.0f};
    colors.textPrimary = {0.12f, 0.13f, 0.15f, 1.0f};
    colors.textMuted = {0.32f, 0.34f, 0.38f, 1.0f};
    colors.textDisabled = {0.52f, 0.53f, 0.56f, 1.0f};
    colors.menuBackground = {0.757f, 0.757f, 0.757f, 1.0f};
    colors.menuBorder = {0.54f, 0.54f, 0.54f, 1.0f};
    colors.menuHighlight = {0.243f, 0.490f, 0.906f, 1.0f};
    colors.menuText = {0.10f, 0.10f, 0.10f, 1.0f};
    colors.menuTextHover = {1.0f, 1.0f, 1.0f, 1.0f};
    colors.menuTextMuted = {0.35f, 0.35f, 0.35f, 1.0f};
    colors.menuTextDisabled = {0.52f, 0.52f, 0.52f, 1.0f};
    colors.menuSeparator = {0.60f, 0.60f, 0.60f, 1.0f};
    colors.menuCheckmark = {0.10f, 0.10f, 0.10f, 1.0f};
    colors.overlayBackground = {0.714f, 0.714f, 0.714f, 0.9f};
    colors.overlayBorder = {0.54f, 0.54f, 0.54f, 0.95f};
    colors.overlayHeader = {0.75f, 0.75f, 0.76f, 0.95f};
    colors.overlayText = {0.10f, 0.10f, 0.10f, 1.0f};
    colors.overlayHighlight = {0.18f, 0.43f, 0.82f, 1.0f};
    colors.prefabAddedBackground = {0.42f, 0.58f, 0.85f, 0.22f};
    colors.prefabOverrideAccent = {0.20f, 0.40f, 0.85f, 1.0f};
    colors.prefabOverrideText = {0.15f, 0.35f, 0.80f, 1.0f};
    colors.rowAlternate = {0.84f, 0.85f, 0.87f, 1.0f};
    colors.selectedNoFocus = {0.62f, 0.70f, 0.82f, 1.0f};
    colors.utilityBarBackground = {0.80f, 0.81f, 0.83f, 1.0f};
    colors.sceneHeaderBackground = {0.78f, 0.79f, 0.82f, 1.0f};
    return colors;
}

EditorNSSPalette MakeDarkPalette()
{
    EditorNSSPalette colors;
    colors.panelBackground = {0.13f, 0.14f, 0.17f, 1.0f};
    colors.toolbarBackground = {0.12f, 0.13f, 0.16f, 1.0f};
    colors.fieldBackground = {0.20f, 0.21f, 0.24f, 1.0f};
    colors.fieldHover = {0.25f, 0.28f, 0.34f, 1.0f};
    colors.fieldSelected = {0.243f, 0.373f, 0.588f, 1.0f};
    colors.fieldBackgroundReadOnly = {0.095f, 0.10f, 0.115f, 1.0f};
    colors.sliderTrack = {0.235f, 0.235f, 0.235f, 1.0f};
    colors.sliderThumb = {0.88f, 0.88f, 0.88f, 1.0f};
    colors.buttonBackground = {0.282f, 0.282f, 0.282f, 1.0f};
    colors.buttonBackgroundHover = {0.31f, 0.31f, 0.31f, 1.0f};
    colors.buttonBackgroundActive = {0.341f, 0.341f, 0.341f, 1.0f};
    colors.buttonBackgroundOn = {0.467f, 0.467f, 0.467f, 1.0f};
    colors.progressTrack = {0.141f, 0.141f, 0.141f, 1.0f};
    colors.progressFill = {0.125f, 0.275f, 0.486f, 1.0f};
    colors.helpBoxBackground = {0.18f, 0.18f, 0.18f, 1.0f};
    colors.helpBoxWarning = {0.91f, 0.64f, 0.24f, 1.0f};
    colors.helpBoxError = {0.88f, 0.32f, 0.32f, 1.0f};
    colors.statusProgress = {0.29f, 0.62f, 0.97f, 1.0f};
    colors.tabBackground = {0.165f, 0.165f, 0.165f, 1.0f};
    colors.tabBackgroundOn = {0.267f, 0.267f, 0.267f, 1.0f};
    colors.accent = {0.20f, 0.34f, 0.52f, 1.0f};
    colors.accentMuted = {0.20f, 0.34f, 0.52f, 0.35f};
    colors.border = {0.25f, 0.27f, 0.31f, 1.0f};
    colors.borderStrong = {0.38f, 0.42f, 0.50f, 1.0f};
    colors.separator = {0.20f, 0.21f, 0.24f, 1.0f};
    colors.subAssetSlate = {0.325f, 0.325f, 0.325f, 1.0f};
    colors.subAssetShadow = {0.0f, 0.0f, 0.0f, 0.40f};
    colors.assetPreviewSelected = {0.27f, 0.29f, 0.32f, 1.0f};
    colors.assetLabelInactive = {0.24f, 0.24f, 0.24f, 1.0f};
    colors.subAssetSelection = {0.055f, 0.325f, 0.53f, 1.0f};
    colors.subAssetSelectionText = {1.0f, 1.0f, 1.0f, 1.0f};
    colors.subAssetDisclosureBackground = {0.76f, 0.76f, 0.76f, 1.0f};
    colors.subAssetDisclosureArrow = {0.20f, 0.20f, 0.20f, 1.0f};
    colors.textPrimary = {0.90f, 0.91f, 0.94f, 1.0f};
    colors.textMuted = {0.62f, 0.64f, 0.68f, 1.0f};
    colors.textDisabled = {0.42f, 0.44f, 0.48f, 1.0f};
    colors.menuBackground = {0.141f, 0.141f, 0.141f, 1.0f};
    colors.menuBorder = {0.239f, 0.239f, 0.239f, 1.0f};
    colors.menuHighlight = {0.243f, 0.373f, 0.588f, 1.0f};
    colors.menuText = {0.706f, 0.706f, 0.706f, 1.0f};
    colors.menuTextHover = {1.0f, 1.0f, 1.0f, 1.0f};
    colors.menuTextMuted = {0.588f, 0.588f, 0.588f, 1.0f};
    colors.menuTextDisabled = {0.44f, 0.44f, 0.44f, 1.0f};
    colors.menuSeparator = {0.239f, 0.239f, 0.239f, 1.0f};
    colors.menuCheckmark = {0.706f, 0.706f, 0.706f, 1.0f};
    colors.overlayBackground = {0.0f, 0.0f, 0.0f, 0.8f};
    colors.overlayBorder = {0.26f, 0.27f, 0.30f, 0.9f};
    colors.overlayHeader = {0.07f, 0.07f, 0.08f, 0.55f};
    colors.overlayText = {0.90f, 0.91f, 0.94f, 1.0f};
    colors.overlayHighlight = {0.36f, 0.62f, 1.0f, 1.0f};
    colors.prefabAddedBackground = {0.24f, 0.43f, 0.66f, 0.18f};
    colors.prefabOverrideAccent = {0.30f, 0.49f, 1.0f, 1.0f};
    colors.prefabOverrideText = {0.43f, 0.66f, 1.0f, 1.0f};
    colors.rowAlternate = {0.16f, 0.17f, 0.20f, 1.0f};
    colors.selectedNoFocus = {0.16f, 0.22f, 0.32f, 1.0f};
    colors.utilityBarBackground = {0.10f, 0.11f, 0.13f, 1.0f};
    colors.sceneHeaderBackground = {0.18f, 0.19f, 0.22f, 1.0f};
    return colors;
}

std::string ColorHex(const NLS::Maths::Color& color)
{
    const auto component = [](const float value) {
        return static_cast<unsigned>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    std::ostringstream output;
    output << '#' << std::hex << std::setfill('0') << std::setw(2) << component(color.r)
        << std::setw(2) << component(color.g) << std::setw(2) << component(color.b)
        << std::setw(2) << component(color.a);
    return output.str();
}
}

EditorThemeKind GetEditorThemeKind() { return g_editorThemeKind; }
void SetEditorThemePersistencePath(std::filesystem::path path) { g_editorThemePath = std::move(path); }

bool LoadEditorTheme()
{
    if (g_editorThemePath.empty()) return false;
    std::ifstream file(g_editorThemePath);
    if (!file) return false;
    std::string value;
    std::getline(file, value);
    if (value == "light") g_editorThemeKind = EditorThemeKind::Light;
    else if (value == "dark") g_editorThemeKind = EditorThemeKind::Dark;
    else return false;
    g_editorNSSTheme.reset();
    return true;
}

bool SaveEditorTheme()
{
    if (g_editorThemePath.empty()) return false;
    std::error_code error;
    if (!g_editorThemePath.parent_path().empty()) std::filesystem::create_directories(g_editorThemePath.parent_path(), error);
    std::ofstream file(g_editorThemePath, std::ios::trunc);
    if (!file) return false;
    file << (g_editorThemeKind == EditorThemeKind::Light ? "light" : "dark") << '\n';
    return static_cast<bool>(file);
}

void SetEditorThemeKind(const EditorThemeKind kind)
{
    g_editorThemeKind = kind;
    g_editorNSSTheme.reset();
}

const EditorMetrics& GetEditorMetrics()
{
    static const EditorMetrics metrics{};
    return metrics;
}

std::shared_ptr<const NLS::UI::UIStyleSheet> GetEditorNSSTheme()
{
    if (g_editorNSSTheme) return g_editorNSSTheme;
    const auto palette = g_editorThemeKind == EditorThemeKind::Light ? MakeLightPalette() : MakeDarkPalette();
    const auto& metrics = GetEditorMetrics();
    std::ostringstream css;
    css << ":root {\n"
        << "--editor-panel: " << ColorHex(palette.panelBackground) << ";\n"
        << "--editor-toolbar: " << ColorHex(palette.toolbarBackground) << ";\n"
        << "--editor-field: " << ColorHex(palette.fieldBackground) << ";\n"
        << "--editor-field-readonly: " << ColorHex(palette.fieldBackgroundReadOnly) << ";\n"
        << "--editor-field-hover: " << ColorHex(palette.fieldHover) << ";\n"
        << "--editor-selected: " << ColorHex(palette.fieldSelected) << ";\n"
        << "--editor-slider-track: " << ColorHex(palette.sliderTrack) << ";\n"
        << "--editor-slider-thumb: " << ColorHex(palette.sliderThumb) << ";\n"
        << "--editor-button: " << ColorHex(palette.buttonBackground) << ";\n"
        << "--editor-button-hover: " << ColorHex(palette.buttonBackgroundHover) << ";\n"
        << "--editor-button-active: " << ColorHex(palette.buttonBackgroundActive) << ";\n"
        << "--editor-button-on: " << ColorHex(palette.buttonBackgroundOn) << ";\n"
        << "--editor-tab: " << ColorHex(palette.tabBackground) << ";\n"
        << "--editor-tab-on: " << ColorHex(palette.tabBackgroundOn) << ";\n"
        << "--editor-progress-track: " << ColorHex(palette.progressTrack) << ";\n"
        << "--editor-progress-fill: " << ColorHex(palette.progressFill) << ";\n"
        << "--editor-helpbox: " << ColorHex(palette.helpBoxBackground) << ";\n"
        << "--editor-helpbox-warning: " << ColorHex(palette.helpBoxWarning) << ";\n"
        << "--editor-helpbox-error: " << ColorHex(palette.helpBoxError) << ";\n"
        << "--editor-status-progress: " << ColorHex(palette.statusProgress) << ";\n"
        << "--editor-accent: " << ColorHex(palette.accent) << ";\n"
        << "--editor-accent-muted: " << ColorHex(palette.accentMuted) << ";\n"
        << "--editor-border: " << ColorHex(palette.border) << ";\n"
        << "--editor-border-strong: " << ColorHex(palette.borderStrong) << ";\n"
        << "--editor-separator: " << ColorHex(palette.separator) << ";\n"
        << "--editor-subasset-slate: " << ColorHex(palette.subAssetSlate) << ";\n"
        << "--editor-subasset-shadow: " << ColorHex(palette.subAssetShadow) << ";\n"
        << "--editor-asset-preview-selected: " << ColorHex(palette.assetPreviewSelected) << ";\n"
        << "--editor-asset-label-inactive: " << ColorHex(palette.assetLabelInactive) << ";\n"
        << "--editor-subasset-selection: " << ColorHex(palette.subAssetSelection) << ";\n"
        << "--editor-subasset-selection-text: " << ColorHex(palette.subAssetSelectionText) << ";\n"
        << "--editor-subasset-disclosure-background: " << ColorHex(palette.subAssetDisclosureBackground) << ";\n"
        << "--editor-subasset-disclosure-arrow: " << ColorHex(palette.subAssetDisclosureArrow) << ";\n"
        << "--editor-text: " << ColorHex(palette.textPrimary) << ";\n"
        << "--editor-text-muted: " << ColorHex(palette.textMuted) << ";\n"
        << "--editor-text-disabled: " << ColorHex(palette.textDisabled) << ";\n"
        << "--editor-menu-bg: " << ColorHex(palette.menuBackground) << ";\n"
        << "--editor-menu-border: " << ColorHex(palette.menuBorder) << ";\n"
        << "--editor-menu-highlight: " << ColorHex(palette.menuHighlight) << ";\n"
        << "--editor-menu-text: " << ColorHex(palette.menuText) << ";\n"
        << "--editor-menu-text-hover: " << ColorHex(palette.menuTextHover) << ";\n"
        << "--editor-menu-text-muted: " << ColorHex(palette.menuTextMuted) << ";\n"
        << "--editor-menu-text-disabled: " << ColorHex(palette.menuTextDisabled) << ";\n"
        << "--editor-menu-separator: " << ColorHex(palette.menuSeparator) << ";\n"
        << "--editor-overlay-bg: " << ColorHex(palette.overlayBackground) << ";\n"
        << "--editor-overlay-border: " << ColorHex(palette.overlayBorder) << ";\n"
        << "--editor-overlay-header: " << ColorHex(palette.overlayHeader) << ";\n"
        << "--editor-overlay-text: " << ColorHex(palette.overlayText) << ";\n"
        << "--editor-overlay-highlight: " << ColorHex(palette.overlayHighlight) << ";\n"
        << "--editor-prefab-added-bg: " << ColorHex(palette.prefabAddedBackground) << ";\n"
        << "--editor-prefab-override-accent: " << ColorHex(palette.prefabOverrideAccent) << ";\n"
        << "--editor-prefab-override-text: " << ColorHex(palette.prefabOverrideText) << ";\n"
        << "--editor-row-alt: " << ColorHex(palette.rowAlternate) << ";\n"
        << "--editor-selected-no-focus: " << ColorHex(palette.selectedNoFocus) << ";\n"
        << "--editor-utility-bar: " << ColorHex(palette.utilityBarBackground) << ";\n"
        << "--editor-scene-header: " << ColorHex(palette.sceneHeaderBackground) << ";\n"
        << "--editor-menu-indent: " << metrics.popupItemPaddingLeft << ";\n"
        << "--editor-font-menu-popup: " << metrics.popupFontSize << ";\n"
        << "--editor-font-menu: " << metrics.menuFontSize << ";\n"
        << "--editor-font-body: " << metrics.bodyFontSize << ";\n"
        << "--editor-font-heading: " << metrics.panelHeaderFontSize << ";\n"
        << "}\n"
        << "Panel.editor-surface, Panel.editor-panel-toolbar { background-color: var(--editor-panel); border-color: var(--editor-border); border-width: 1px; corner-radius: 2; font-size: var(--editor-font-body); }\n"
        << "Panel.editor-topbar { background-color: var(--editor-toolbar); border-color: var(--editor-border-strong); border-width: 1px; corner-radius: 0; font-size: var(--editor-font-menu); }\n"
        << "Button.editor-play-control { background-color: var(--editor-toolbar); color: var(--editor-text); border-color: var(--editor-border); border-width: 1px; corner-radius: 2; font-size: var(--editor-font-menu); }\n"
        << "Panel.editor-overlay { background-color: var(--editor-toolbar); border-color: var(--editor-border-strong); border-width: 1px; corner-radius: 4; font-size: var(--editor-font-body); }\n"
        << "Panel.editor-overlay-frame { background-color: var(--editor-overlay-bg); border-color: var(--editor-overlay-border); border-width: 1px; corner-radius: 4; font-size: var(--editor-font-body); }\n"
        << "Panel.editor-overlay-toolbar-frame { background-color: var(--editor-toolbar); border-color: var(--editor-border-strong); border-width: 1px; corner-radius: 4; }\n"
        << "Panel.editor-overlay-toolbar-container { background-color: var(--editor-toolbar); border-width: 0; corner-radius: 0; }\n"
        << "Panel.scene-toolbar-popup { background-color: var(--editor-menu-bg); border-color: var(--editor-border-strong); border-width: 1px; corner-radius: 0; }\n"
        << "Text.scene-menu-heading { color: var(--editor-menu-text); font-size: var(--editor-font-menu); white-space: nowrap; text-overflow: ellipsis; }\n"
        << "Button.editor-menu-row.scene-menu-option { text-indent: 19; text-align: left; font-size: var(--editor-font-body); }\n"
        << "Toggle.scene-menu-check { background-color: #00000000; border-width: 0; }\n"
        << "Panel.scene-toolbar-split Button.editor-control, Panel.scene-toolbar-split ToolbarToggle.ui-button, Panel.scene-toolbar-split ToolbarMenu.ui-button { corner-radius: 0; }\n"
        << "Panel.scene-toolbar-split Button.editor-control:selected, Panel.scene-toolbar-split ToolbarToggle.ui-button:selected, Panel.scene-toolbar-split ToolbarMenu.ui-button:selected { background-color: var(--editor-selected); border-color: var(--editor-border); }\n"
        << "Panel.scene-menu-alt { background-color: var(--editor-field); border-width: 0; }\n"
        << "Panel.editor-overlay-toolbar-container ScrollView.ui-scroll-view { background-color: #00000000; border-width: 0; corner-radius: 0; }\n"
        << "Panel.editor-overlay-column-container { background-color: #00000000; border-width: 0; }\n"
        << "Panel.editor-overlay-dynamic-panel-container { background-color: var(--editor-overlay-bg); border-color: var(--editor-overlay-border); border-width: 1px; corner-radius: 4; }\n"
        << "Panel.editor-overlay-dynamic-panel-actions { background-color: var(--editor-toolbar); border-bottom-color: var(--editor-overlay-border); border-bottom-width: 1; corner-radius: 4; }\n"
        << "Panel.editor-overlay-floating-container { background-color: #00000000; border-width: 0; }\n"
        << "Panel.editor-overlay-header { background-color: var(--editor-overlay-header); border-bottom-color: var(--editor-overlay-border); border-bottom-width: 1; corner-radius: 4; }\n"
        << "Text.editor-overlay-title { color: var(--editor-overlay-text); font-size: var(--editor-font-body); }\n"
        << "Button.editor-overlay-header-button { background-color: #00000000; color: var(--editor-overlay-text); border-width: 0; corner-radius: 2; font-size: var(--editor-font-body); }\n"
        << "Button.editor-overlay-header-button:selected { background-color: var(--editor-selected); }\n"
        << "Panel.editor-overlay-grip-line { background-color: var(--editor-border-strong); border-width: 0; }\n"
        << "Panel.editor-overlay-tools Button.editor-control:selected { background-color: var(--editor-selected); border-color: var(--editor-accent); }\n"
        << "Button.editor-overlay-launcher { background-color: var(--editor-overlay-bg); color: var(--editor-overlay-text); border-color: var(--editor-overlay-border); border-width: 1px; corner-radius: 4; font-size: var(--editor-font-body); }\n"
        << "Panel.editor-overlay-highlight, Button.editor-overlay-highlight { border-color: var(--editor-overlay-highlight); border-width: 1px; }\n"
        << "Button.editor-control, Button.ui-button, Button.ui-toggle, Button.ui-tab { background-color: var(--editor-field); color: var(--editor-text); border-color: var(--editor-border); border-width: 1px; corner-radius: 2; font-size: var(--editor-font-body); }\n"
        << "Button.ui-button, Button.editor-control { background-color: var(--editor-button); }\n"
        << "Button.ui-button:hover, Button.editor-control:hover { background-color: var(--editor-button-hover); }\n"
        << "Button.ui-button:active, Button.editor-control:active { background-color: var(--editor-button-active); }\n"
        << "Button.ui-button:focus, Button.editor-control:focus { border-color: var(--editor-accent); }\n"
        << "Button.ui-tab { background-color: var(--editor-tab); border-color: var(--editor-border); border-width: 1px; corner-radius: 3; }\n"
        << "Button.ui-tab.tab--selected { background-color: var(--editor-tab-on); border-color: var(--editor-accent); }\n"
        << "Button.tab__close { text-align: center; }\n"
        << "Button.editor-foldout-button { background-color: #00000000; border-width: 0; corner-radius: 0; }\n"
        << "Button.editor-foldout-button:hover, Button.editor-foldout-button:active, Button.editor-foldout-button:focus, Button.editor-foldout-button:disabled { background-color: #00000000; border-width: 0; }\n"
        << "ToolbarButton.ui-button, ToolbarToggle.ui-button, ToolbarMenu.ui-button { background-color: var(--editor-button); border-color: var(--editor-border); border-width: 1px; corner-radius: 3; color: var(--editor-text); }\n"
        << "ToolbarButton.ui-button:hover, ToolbarToggle.ui-button:hover, ToolbarMenu.ui-button:hover { background-color: var(--editor-button-hover); }\n"
        << "ToolbarButton.ui-button:active, ToolbarToggle.ui-button:active, ToolbarMenu.ui-button:active { background-color: var(--editor-button-active); }\n"
        << "ToolbarToggle.ui-button:checked { background-color: var(--editor-button-on); }\n"
        << "ToolbarSearchField.ui-text-field { background-color: var(--editor-field); color: var(--editor-text); border-color: var(--editor-border); border-width: 1px; corner-radius: 2; font-size: var(--editor-font-body); }\n"
        << "ToolbarSearchField.ui-text-field:focus { border-color: var(--editor-accent); }\n"
        << "ProgressBar.progress-bar { background-color: var(--editor-progress-track); color: var(--editor-progress-fill); corner-radius: 3; }\n"
        << "HelpBox.help-box { background-color: var(--editor-helpbox); border-color: var(--editor-border); border-width: 1px; corner-radius: 3; }\n"
        << "HelpBox.help-box--warning { border-color: var(--editor-helpbox-warning); }\n"
        << "HelpBox.help-box--error { border-color: var(--editor-helpbox-error); }\n"
        << "Panel.table-header { background-color: var(--editor-toolbar); border-bottom-color: var(--editor-border); border-bottom-width: 1px; }\n"
        << "Text.table-header-cell { color: var(--editor-text-muted); }\n"
        << "Button.table-header-cell { background-color: #00000000; border-width: 0; color: var(--editor-text-muted); }\n"
        << "Button.table-header-cell:hover { background-color: var(--editor-field-hover); }\n"
        << ".table-row:hover, .tree-row:hover { background-color: var(--editor-field-hover); }\n"
        << ".table-row--selected, .table-row--selected:hover, .tree-row--selected, .tree-row--selected:hover { background-color: var(--editor-selected); }\n"
        << "Panel.split-container { color: var(--editor-separator); }\n"
        << "Panel.generic-dropdown-menu__separator { background-color: var(--editor-separator); }\n"
        << "GroupBox.group-box { background-color: var(--editor-panel); border-color: var(--editor-border); border-width: 1px; corner-radius: 3; }\n"
        << "Text.group-box-title { color: var(--editor-text); }\n"

        << "Button.editor-menu-item { background-color: var(--editor-toolbar); color: var(--editor-text); border-width: 0; corner-radius: 0; font-size: var(--editor-font-menu); }\n"
        << "Button.editor-menu-item.editor-control--selected { background-color: var(--editor-menu-highlight); color: var(--editor-menu-text-hover); }\n"
        << "Panel.editor-menu-popup { background-color: var(--editor-menu-bg); border-color: var(--editor-menu-border); border-width: 1px; corner-radius: 0; font-size: var(--editor-font-menu-popup); }\n"
        << "Button.editor-menu-row { background-color: #00000000; color: var(--editor-menu-text); border-width: 0; corner-radius: 0; font-size: var(--editor-font-menu-popup); text-align: left; text-indent: var(--editor-menu-indent); }\n"
        << "Button.editor-menu-row.editor-menu-row--highlighted { background-color: var(--editor-menu-highlight); color: var(--editor-menu-text-hover); }\n"
        << "Button.editor-menu-row:disabled { background-color: #00000000; color: var(--editor-menu-text-disabled); }\n"
        << "Toggle.editor-menu-row { background-color: #00000000; color: var(--editor-menu-text); border-width: 0; corner-radius: 0; font-size: var(--editor-font-menu-popup); }\n"
        << "Foldout.editor-menu-row { background-color: #00000000; color: var(--editor-menu-text); border-width: 0; corner-radius: 0; font-size: var(--editor-font-menu-popup); }\n"
        << "Text.editor-menu-shortcut { color: var(--editor-menu-text-muted); font-size: var(--editor-font-menu-popup); text-align: right; }\n"
        << "Text.editor-menu-label { color: var(--editor-menu-text); font-size: var(--editor-font-menu-popup); white-space: nowrap; text-overflow: ellipsis; }\n"
        << "Button.editor-menu-row.editor-menu-row--highlighted Text.editor-menu-label { color: var(--editor-menu-text-hover); }\n"
        << "Text.editor-menu-empty { color: var(--editor-menu-text-muted); font-size: var(--editor-font-menu-popup); text-align: center; }\n"
        << "Image.editor-menu-icon { opacity: 0.92; }\n"
        << "Toggle.editor-menu-toggle { opacity: 0.95; }\n"
        << "Dropdown.editor-menu-field, TextField.editor-menu-field { background-color: var(--editor-field); color: var(--editor-menu-text); border-color: var(--editor-menu-border); border-width: 1px; corner-radius: 2; font-size: var(--editor-font-menu-popup); }\n"
        << "Dropdown.editor-menu-field:disabled, TextField.editor-menu-field:disabled { background-color: var(--editor-menu-bg); color: var(--editor-menu-text-disabled); border-color: var(--editor-menu-border); }\n"
        << "ScrollView.editor-menu-list { background-color: #00000000; border-width: 0; }\n"
        << "Panel.editor-menu-separator { background-color: var(--editor-menu-separator); border-width: 0; }\n"
        << "Button.ui-toggle:checked, Button.ui-tab:checked { background-color: var(--editor-selected); border-color: var(--editor-accent); }\n"
        << "Button.editor-control:disabled, Button.ui-button:disabled { background-color: var(--editor-panel); color: var(--editor-text-disabled); }\n"
        << "Dropdown.ui-dropdown, TextField.ui-text-field, Panel.ui-property-field { background-color: var(--editor-field); color: var(--editor-text); border-color: var(--editor-border); border-width: 1px; corner-radius: 2; font-size: var(--editor-font-body); }\n"
        << "Slider.ui-slider { background-color: var(--editor-slider-track); color: var(--editor-slider-thumb); }\n"
        << "TextField.ui-text-field:focus { border-color: var(--editor-accent); }\n"
        << "ScrollView.ui-scroll-view, Panel.ui-tree, Panel.ui-popup { background-color: var(--editor-panel); color: var(--editor-text); }\n"
        << "Panel.editor-row, Panel.editor-property-row { color: var(--editor-text); font-size: var(--editor-font-body); }\n"
        << "Panel.editor-scene-header--active { border-color: var(--editor-border-strong); border-width: 1px; }\n"
        << "Panel.editor-row.editor-row--alt { background-color: var(--editor-row-alt); }\n"
        << "Panel.editor-row.editor-row--selected { background-color: var(--editor-selected); border-color: var(--editor-accent); border-width: 1px; border-left-color: var(--editor-accent); border-left-width: 3; }\n"
        << "Panel.editor-row.editor-row--selected-no-focus { background-color: var(--editor-selected-no-focus); border-color: var(--editor-accent); border-width: 1px; border-left-color: var(--editor-accent); border-left-width: 3; }\n"
        << "Panel.editor-row.editor-row--ping-a { background-color: var(--editor-accent); }\n"
        << "Panel.editor-row.editor-row--ping-b { background-color: var(--editor-accent-muted); }\n"
        << "Panel.editor-utility-bar { background-color: var(--editor-utility-bar); }\n"
        << "Panel.editor-scene-header { background-color: var(--editor-scene-header); }\n"
        << "Panel.editor-column-header { background-color: var(--editor-toolbar); border-bottom-color: var(--editor-border); border-bottom-width: 1; }\n"
        << "Text.editor-column-header { color: var(--editor-text-muted); font-size: var(--editor-font-body); }\n"
        << "Panel.editor-stage-header { background-color: var(--editor-toolbar); border-bottom-color: var(--editor-border); border-bottom-width: 1; }\n"
        << "Text.editor-property-label { color: var(--editor-text-muted); font-size: var(--editor-font-body); }\n"
        << ".editor-inspector Text.editor-property-label { white-space: nowrap; text-overflow: ellipsis; }\n"
        << ".editor-inspector Dropdown.ui-dropdown:focus { z-index: 1; }\n"
        << "Button.editor-constrain-scale-button { background-color: #00000000; color: var(--editor-text-muted); border-width: 0; corner-radius: 2; }\n"
        << "Button.editor-constrain-scale-button:hover { background-color: var(--editor-field-hover); }\n"
        << "Button.editor-constrain-scale-button:selected { background-color: var(--editor-field); color: var(--editor-text); }\n"
        << ".inspector-numeric-scrub { cursor: numeric-drag; }\n"
        << ".inspector-axis { background-color: #00000000; border-width: 0; }\n"
        << ".inspector-channel, .color-field__channel { background-color: #00000000; border-width: 0; }\n"
        << ".inspector-axis-X, .inspector-channel-R, .color-field__channel-R { color: " << (g_editorThemeKind == EditorThemeKind::Light ? "#a13237" : "#f09090") << "; }\n"
        << ".inspector-axis-Y, .inspector-channel-G, .color-field__channel-G { color: " << (g_editorThemeKind == EditorThemeKind::Light ? "#376c20" : "#a1ce78") << "; }\n"
        << ".inspector-axis-Z, .inspector-channel-B, .color-field__channel-B { color: " << (g_editorThemeKind == EditorThemeKind::Light ? "#235b9e" : "#80b4ef") << "; }\n"
        << "Button.inspector-segment, Button.enum-field__segment { background-color: var(--editor-field); color: var(--editor-text); text-align: center; text-indent: 0; border-width: 0; corner-radius: 2; }\n"
        << "Button.inspector-segment.button-strip-field__selected, Button.inspector-segment:selected, Button.enum-field__segment.button-strip-field__selected, Button.enum-field__segment:selected { background-color: var(--editor-selected); color: var(--editor-text); }\n"
        << ".editor-inspector TextField.ui-text-field, .editor-inspector Dropdown.ui-dropdown { background-color: var(--editor-toolbar); }\n"
        << ".editor-inspector TextField.ui-text-field:disabled, .editor-inspector Dropdown.ui-dropdown:disabled { background-color: var(--editor-field-readonly); color: var(--editor-text-disabled); border-color: var(--editor-border); }\n"
        << ".editor-inspector Button.inspector-segment:disabled, .editor-inspector Button.enum-field__segment:disabled { background-color: var(--editor-field-readonly); color: var(--editor-text-disabled); }\n"
        << "ScrollView.editor-menu-popup { background-color: var(--editor-menu-bg); border-color: var(--editor-menu-border); border-width: 1px; corner-radius: 3; }\n"
        << ".editor-inspector Panel.editor-component-titlebar { background-color: var(--editor-field); border-top-color: var(--editor-border); border-top-width: 1; border-bottom-color: var(--editor-toolbar); border-bottom-width: 1; }\n"
        << ".editor-inspector Panel.editor-component-titlebar--prefab-added { background-color: var(--editor-prefab-added-bg); }\n"
        << ".editor-inspector Text.editor-component-titlebar-title { white-space: nowrap; text-overflow: ellipsis; }\n"
        << "Panel.editor-component-titlebar { background-color: var(--editor-toolbar); border-bottom-color: var(--editor-border); border-bottom-width: 1; font-size: var(--editor-font-body); }\n"
        << "Button.editor-component-titlebar-button { background-color: #00000000; color: var(--editor-text); border-width: 0; corner-radius: 0; font-size: var(--editor-font-body); text-align: left; text-indent: 4; }\n"
        << "Button.editor-component-titlebar-button:disabled { background-color: #00000000; color: var(--editor-text-disabled); }\n"
        << "Panel.editor-component-titlebar--prefab-added { background-color: var(--editor-prefab-added-bg); }\n"
        << "Text.editor-component-titlebar-title { color: var(--editor-text); font-size: var(--editor-font-body); }\n"
        << "Text.editor-component-titlebar-title--prefab-added { color: var(--editor-prefab-override-text); font-size: var(--editor-font-body); }\n"
        << "Button.editor-component-titlebar-button--prefab-removed Text.editor-component-titlebar-title { color: var(--editor-text-muted); }\n"
        << "Panel.editor-prefab-override-margin { background-color: var(--editor-prefab-override-accent); }\n"
        << "Text.editor-property-label--read-only { color: var(--editor-text-disabled); font-size: var(--editor-font-body); }\n"
        << "Text.editor-property-label--prefab-override { color: var(--editor-prefab-override-text); font-size: var(--editor-font-body); }\n"
        << "Button.editor-inspector-foldout-button { background-color: #00000000; color: var(--editor-text); border-width: 0; corner-radius: 0; font-size: var(--editor-font-body); text-align: left; }\n"
        << "Button.editor-inspector-foldout-button.editor-array-element--selected { background-color: var(--editor-selected); color: var(--editor-text); }\n"
        << "Button.editor-inspector-foldout-button:disabled { background-color: #00000000; color: var(--editor-text-disabled); }\n"
        << "Button.editor-inspector-foldout-button.editor-breadcrumb-current { font-style: bold; }\n"
        << "Dropdown.editor-flat-tool { background-color: #00000000; border-width: 0; }\n"
        << "Panel.editor-disclosure-arrow { color: var(--editor-text); }\n"
        << "Panel.editor-array-drop-indicator { background-color: var(--editor-accent); }\n"
        << "Panel.editor-component-drop-indicator { background-color: var(--editor-accent); }\n"
        << "Button.editor-object-field { background-color: var(--editor-field); color: var(--editor-text); border-color: var(--editor-border); border-width: 1px; corner-radius: 2; font-size: var(--editor-font-body); text-align: left; text-indent: 4; }\n"
        << "Button.editor-object-field:disabled { background-color: var(--editor-field-readonly); color: var(--editor-text-disabled); }\n"
        << "Panel.editor-object-drop-target { background-color: #3e6ecb24; border-color: var(--editor-accent); border-width: 1px; }\n"
        << "Text.editor-inspector-foldout-label { color: var(--editor-text); font-size: var(--editor-font-body); }\n"
        << "Panel.editor-row.editor-row--drop-target { background-color: var(--editor-accent-muted); border-color: var(--editor-accent); border-width: 1px; }\n"
        << ".analysis-window Button.analysis-tool { background-color: var(--editor-toolbar); border-width: 0; border-right-width: 1; border-right-color: var(--editor-border-strong); corner-radius: 0; text-align: center; text-indent: 0; font-size: 12; }\n"
        << ".analysis-window Button.analysis-tool.editor-control--selected, .analysis-window Button.analysis-row.editor-row--selected { background-color: var(--editor-selected); color: var(--editor-text); }\n"
        << ".analysis-window Button.analysis-tool:disabled { color: var(--editor-text-disabled); background-color: var(--editor-panel); }\n"
        << ".analysis-window Button.analysis-row { background-color: #00000000; border-width: 0; corner-radius: 0; text-align: left; text-indent: 5; font-size: 12; }\n"
        << ".analysis-window Button.analysis-foldout { text-indent: 18; background-color: var(--editor-toolbar); }\n"
        << ".analysis-window Button.analysis-thread { text-indent: 17; }\n"
        << ".analysis-window Text.analysis-value { font-size: 11; text-align: right; text-indent: 0; }\n"
        << ".analysis-window Text.analysis-scale { font-size: 11; color: var(--editor-text-muted); }\n"
        << ".analysis-window Text.analysis-sample { font-size: 11; color: #161616; white-space: nowrap; text-overflow: ellipsis; }\n"
        << ".analysis-window Panel.editor-panel-toolbar { corner-radius: 0; border-width: 0; border-bottom-width: 1; border-bottom-color: var(--editor-border-strong); }\n"
        << ".analysis-window Button.analysis-record { text-indent: 13; }\n"
        << "Panel.editor-splitter { background-color: var(--editor-separator); }\n"
        << "Panel.editor-tab-strip { background-color: var(--editor-toolbar); border-color: var(--editor-border); border-width: 1px; }\n"
        << "Text.editor-panel-header { color: var(--editor-text); font-size: var(--editor-font-heading); font-style: bold; }\n"
        << "Text.editor-empty-state { color: var(--editor-text-muted); }\n"
        << "Text.editor-error-state { color: var(--editor-text); }\n"
        << "TextField.editor-search { background-color: var(--editor-field); color: var(--editor-text); border-color: var(--editor-border); border-width: 1px; corner-radius: 2; font-size: var(--editor-font-body); }\n"
        << "TextField.editor-color-hex { background-color: var(--editor-field); color: var(--editor-text); border-color: var(--editor-border); border-width: 1px; corner-radius: 2; font-size: var(--editor-font-body); }\n"
        << "Text.editor-search-highlight { background-color: var(--editor-selected); color: var(--editor-text); }\n"
        << "Text.settings-group-header { color: var(--editor-text-muted); font-size: var(--editor-font-body); font-style: bold; }\n"
        << "Button.shortcut-keycap { background-color: var(--editor-field); color: var(--editor-text-muted); border-color: var(--editor-border); border-width: 1px; corner-radius: 3; font-size: var(--editor-font-body); }\n"
        << "Button.shortcut-keycap--assigned { background-color: var(--editor-selected); color: var(--editor-text); border-color: var(--editor-accent); }\n"
        << "Button.shortcut-keycap--global { background-color: var(--editor-accent-muted); color: var(--editor-text); border-color: var(--editor-accent); }\n"
        << "Button.shortcut-keycap--mixed { background-color: var(--editor-field-hover); color: var(--editor-text); border-color: var(--editor-border-strong); }\n"
        << "Button.shortcut-keycap--modifier { color: var(--editor-text-muted); }\n"
        << "Button.shortcut-keycap--reserved { color: var(--editor-text-disabled); }\n"
        << "Button.shortcut-keycap--selected { border-color: var(--editor-accent); border-width: 2px; }\n"
        << "Text.shortcut-row-name--overridden { font-style: bold; }\n"
        << "Text.shortcut-context { color: var(--editor-text-muted); font-size: var(--editor-font-body); }\n"
        << "Text.shortcut-warning { color: var(--editor-text); }\n";
    std::vector<NLS::UI::UIStyleDiagnostic> diagnostics;
    const auto parsed = NLS::UI::NSSParser::Parse(css.str(), &diagnostics);
    if (!diagnostics.empty())
        for (const auto& diagnostic : diagnostics)
            NLS_LOG_ERROR("Editor NSS: " + diagnostic.message);
    if (!parsed) return {};
    g_editorNSSTheme = std::make_shared<const NLS::UI::UIStyleSheet>(std::move(*parsed));
    return g_editorNSSTheme;
}

NLS::Maths::Color GetEditorMenuCheckmarkColor()
{
    const auto palette = g_editorThemeKind == EditorThemeKind::Light ? MakeLightPalette() : MakeDarkPalette();
    return palette.menuCheckmark;
}

NLS::Maths::Color GetEditorMenuHighlightColor()
{
    const auto palette = g_editorThemeKind == EditorThemeKind::Light ? MakeLightPalette() : MakeDarkPalette();
    return palette.menuHighlight;
}

NLS::Maths::Color GetEditorMenuTextHoverColor()
{
    const auto palette = g_editorThemeKind == EditorThemeKind::Light ? MakeLightPalette() : MakeDarkPalette();
    return palette.menuTextHover;
}

NLS::Maths::Color GetEditorStatusProgressColor()
{
    const auto palette = g_editorThemeKind == EditorThemeKind::Light ? MakeLightPalette() : MakeDarkPalette();
    return palette.statusProgress;
}
}
