#pragma once

#include <Math/Color.h>

#include <algorithm>

namespace NLS::LauncherDesign
{
inline const NLS::Maths::Color kColorTransparent{ 0.0f, 0.0f, 0.0f, 0.0f };
inline const NLS::Maths::Color kColorTitleBar{ 24.0f / 255.0f, 24.0f / 255.0f, 24.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorMain{ 30.0f / 255.0f, 30.0f / 255.0f, 30.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorSidebar{ 37.0f / 255.0f, 37.0f / 255.0f, 38.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorControl{ 45.0f / 255.0f, 45.0f / 255.0f, 45.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorHover{ 51.0f / 255.0f, 51.0f / 255.0f, 51.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorNavigationSelected{ 56.0f / 255.0f, 56.0f / 255.0f, 56.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorBadge{ 70.0f / 255.0f, 72.0f / 255.0f, 74.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorSelected{ 28.0f / 255.0f, 48.0f / 255.0f, 66.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorBorder{ 56.0f / 255.0f, 56.0f / 255.0f, 56.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorText{ 228.0f / 255.0f, 228.0f / 255.0f, 228.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorTextSecondary{ 176.0f / 255.0f, 176.0f / 255.0f, 176.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorTextDisabled{ 102.0f / 255.0f, 102.0f / 255.0f, 102.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorAccent{ 22.0f / 255.0f, 140.0f / 255.0f, 224.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorSuccess{ 76.0f / 255.0f, 175.0f / 255.0f, 112.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorWarning{ 215.0f / 255.0f, 166.0f / 255.0f, 91.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorWarningSurface{ 45.0f / 255.0f, 39.0f / 255.0f, 29.0f / 255.0f, 1.0f };
inline const NLS::Maths::Color kColorError{ 224.0f / 255.0f, 92.0f / 255.0f, 92.0f / 255.0f, 1.0f };

inline constexpr float kTitleBarHeight = 36.0f;
inline constexpr float kTitleBarHorizontalPadding = 24.0f;
inline constexpr float kTitleBarWindowControlsWidth = 138.0f;
inline constexpr float kTitleBarWindowControlButtonWidth = 46.0f;
inline constexpr float kTitleBarDragRightInset = kTitleBarHorizontalPadding + kTitleBarWindowControlsWidth;
inline constexpr float kSidebarWidth = 264.0f;
inline constexpr float kSidebarBrandHeight = 112.0f;
inline constexpr float kStatusBarHeight = 58.0f;
inline constexpr float kPageHeaderHeight = 124.0f;
inline constexpr float kToolbarHeight = 64.0f;
inline constexpr float kListHeaderHeight = 52.0f;
inline constexpr float kProjectRowHeight = 72.0f;
inline constexpr float kProjectHeaderOpenButtonWidth = 140.0f;
inline constexpr float kProjectHeaderNewButtonWidth = 180.0f;
inline constexpr float kProjectSearchWidth = 360.0f;
inline constexpr float kProjectSearchViewGap = 20.0f;
inline constexpr float kProjectRecentFilterWidth = 104.0f;
inline constexpr float kProjectAllFilterWidth = 128.0f;
inline constexpr float kProjectStarredFilterWidth = 112.0f;
inline constexpr float kProjectRecentFilterLabelWidth = 48.0f;
inline constexpr float kProjectAllFilterLabelWidth = 80.0f;
inline constexpr float kProjectStarredFilterLabelWidth = 48.0f;
inline constexpr float kProjectFilterBadgeWidth = 24.0f;
inline constexpr float kProjectFilterIconSize = 16.0f;
inline constexpr float kProjectFilterItemGap = 10.0f;
inline constexpr float kProjectSearchIconSize = 18.0f;
inline constexpr float kProjectEditorColumnWidth = 166.0f;
inline constexpr float kProjectModifiedColumnWidth = 160.0f;
inline constexpr float kProjectNameHeaderLabelWidth = 52.0f;
inline constexpr float kProjectModifiedHeaderLabelWidth = 60.0f;
inline constexpr float kProjectEditorHeaderLabelWidth = 92.0f;
inline constexpr float kProjectPathHeaderLabelWidth = 44.0f;
inline constexpr float kProjectActionsColumnWidth = 40.0f;
inline constexpr float kProjectMoreButtonWidth = 40.0f;
inline constexpr float kProjectFavoriteButtonWidth = 36.0f;
inline constexpr float kProjectViewToggleWidth = 40.0f;
inline constexpr float kProjectRowIconTileSize = 44.0f;
inline constexpr float kProjectRowCornerRadius = 9.0f;
inline constexpr float kProjectListColumnGap = 12.0f;
inline constexpr float kProjectRowHorizontalPadding = 16.0f;
inline constexpr float kProjectNameColumnMaximumWidth = 480.0f;
inline constexpr float kNavigationItemCornerRadius = 8.0f;
inline constexpr float kProjectRowIconDetailsExtraGap = 12.0f;
inline constexpr float kProjectRowFavoriteExtraGap = 28.0f;
inline constexpr float kStatusVersionLabelWidth = 96.0f;
inline constexpr float kInstallRowHeight = 76.0f;
inline constexpr float kTemplateCardHeight = 104.0f;
inline constexpr float kTemplateEmptyMessageHeight = 44.0f;
inline constexpr float kWizardFooterHeight = 58.0f;
inline constexpr float kWizardHeaderHeight = 84.0f;
inline constexpr float kWizardPanelPadding = 16.0f;
inline constexpr float kWizardPanelCornerRadius = 8.0f;
inline constexpr float kWizardPanelBorderWidth = 1.0f;
inline constexpr float kWizardFormFieldHeight = 38.0f;
inline constexpr float kWizardTemplateColumnRatio = 0.46f;
inline constexpr float kWizardDetailsColumnRatio = 0.54f;
inline constexpr float kPagePadding = 24.0f;
inline constexpr float kControlHeight = 40.0f;
inline constexpr float kPageHeaderLeadingPadding = 28.0f;
inline constexpr float kStatusBarLeadingPadding = 28.0f;
inline constexpr float kGapSmall = 8.0f;
inline constexpr float kGapMedium = 16.0f;
inline constexpr float kGapLarge = 24.0f;
inline constexpr float kCompactPageBreakpoint = 920.0f;
// The page area is the window minus the sidebar, so a window narrower than this cannot show the
// non-compact layout at all. Keeping the minimum at that width stops the toolbar from reflowing
// just because the window was resized to its smallest allowed size.
inline constexpr float kMinimumWindowWidth = kSidebarWidth + kCompactPageBreakpoint;
inline constexpr float kMinimumWindowHeight = 640.0f;
inline constexpr float kWizardStackBreakpoint = 1000.0f;
inline constexpr float kWizardShortPageBreakpoint = 840.0f;
inline constexpr float kWizardDetailsContentExtent = 600.0f;
inline constexpr float kWizardShortDetailsContentExtent = 560.0f;

struct ProjectColumns
{
    float name = 0.0f;
    float editor = 0.0f;
    float modified = 0.0f;
    float path = 0.0f;
    float actions = 0.0f;
};

inline ProjectColumns CalculateProjectColumns(const float width)
{
    constexpr float columnGap = kProjectListColumnGap;
    constexpr float minimumNameWidth = 220.0f;
    constexpr float minimumPathWidth = 160.0f;
    constexpr float minimumEditorWidth = 120.0f;
    constexpr float minimumModifiedWidth = 144.0f;

    const float available = (std::max)(0.0f, width - 4.0f * columnGap);
    const float actions = kProjectActionsColumnWidth;
    const float flexibleAndMetadata = (std::max)(0.0f, available - actions);
    float editor = (std::min)(kProjectEditorColumnWidth, flexibleAndMetadata * 0.22f);
    float modified = (std::min)(kProjectModifiedColumnWidth, flexibleAndMetadata * 0.23f);
    editor = (std::max)(minimumEditorWidth, editor);
    modified = (std::max)(minimumModifiedWidth, modified);

    const float metadataBudget = (std::max)(0.0f,
        flexibleAndMetadata - minimumNameWidth - minimumPathWidth);
    if (editor + modified > metadataBudget)
    {
        const float metadataTotal = editor + modified;
        const float scale = metadataTotal > 0.0f ? metadataBudget / metadataTotal : 0.0f;
        editor *= scale;
        modified *= scale;
    }

    const float flexible = (std::max)(0.0f, flexibleAndMetadata - editor - modified);
    const float name = (std::min)(flexible - minimumPathWidth,
        (std::min)(kProjectNameColumnMaximumWidth,
            (std::max)(minimumNameWidth, flexible * 0.675f)));
    const float path = (std::max)(0.0f, flexible - name);
    return { name, editor, modified, path, actions };
}

struct WizardColumns
{
    float templates = 0.0f;
    float configuration = 0.0f;
};

inline WizardColumns CalculateWizardColumns(const float width)
{
    const float available = (std::max)(0.0f, width - 2.0f * kPagePadding - kGapLarge);
    return { available * kWizardTemplateColumnRatio, available * kWizardDetailsColumnRatio };
}
} // namespace NLS::LauncherDesign
