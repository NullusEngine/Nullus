#include "UI/Styling/UITheme.h"

#include <utility>

namespace NLS::UI
{
namespace
{
    size_t RoleIndex(const UIThemeRole role)
    {
        const size_t index = static_cast<size_t>(role);
        return index < static_cast<size_t>(UIThemeRole::Count) ? index : 0u;
    }

    // The dark table. Values chosen so that each pair that can appear against another has enough contrast to
    // read: a muted text on a panel background is still legible, and a separator on a surface is visible without
    // being a rule.
    UITheme MakeDarkTheme()
    {
        UITheme theme;
        theme.isDark = true;

        theme.Set(UIThemeRole::WindowBackground, { 0.09f, 0.09f, 0.10f, 1.0f });
        theme.Set(UIThemeRole::PanelBackground, { 0.12f, 0.12f, 0.13f, 1.0f });
        theme.Set(UIThemeRole::SurfaceBackground, { 0.16f, 0.16f, 0.18f, 1.0f });
        theme.Set(UIThemeRole::SurfaceHovered, { 0.21f, 0.21f, 0.23f, 1.0f });
        theme.Set(UIThemeRole::SurfacePressed, { 0.26f, 0.26f, 0.29f, 1.0f });

        theme.Set(UIThemeRole::FieldBackground, { 0.13f, 0.13f, 0.15f, 1.0f });
        theme.Set(UIThemeRole::FieldBackgroundFocused, { 0.16f, 0.17f, 0.19f, 1.0f });
        theme.Set(UIThemeRole::FieldBorder, { 0.26f, 0.26f, 0.29f, 1.0f });
        theme.Set(UIThemeRole::FieldBorderFocused, { 0.36f, 0.55f, 0.80f, 1.0f });

        theme.Set(UIThemeRole::TextPrimary, { 0.92f, 0.93f, 0.95f, 1.0f });
        theme.Set(UIThemeRole::TextSecondary, { 0.70f, 0.72f, 0.75f, 1.0f });
        theme.Set(UIThemeRole::TextMuted, { 0.52f, 0.54f, 0.57f, 1.0f });
        // A disabled label is dimmed rather than hidden: it still has to be readable, or the row it explains
        // becomes a mystery.
        theme.Set(UIThemeRole::TextDisabled, { 0.42f, 0.43f, 0.45f, 1.0f });
        theme.Set(UIThemeRole::TextOnAccent, { 1.00f, 1.00f, 1.00f, 1.0f });

        theme.Set(UIThemeRole::Accent, { 0.36f, 0.62f, 0.90f, 1.0f });
        theme.Set(UIThemeRole::AccentMuted, { 0.24f, 0.36f, 0.52f, 1.0f });
        theme.Set(UIThemeRole::Success, { 0.44f, 0.78f, 0.52f, 1.0f });
        theme.Set(UIThemeRole::Warning, { 0.94f, 0.76f, 0.36f, 1.0f });
        theme.Set(UIThemeRole::Error, { 0.92f, 0.42f, 0.42f, 1.0f });

        theme.Set(UIThemeRole::Border, { 0.22f, 0.22f, 0.25f, 1.0f });
        theme.Set(UIThemeRole::BorderStrong, { 0.34f, 0.34f, 0.38f, 1.0f });
        theme.Set(UIThemeRole::Separator, { 0.28f, 0.28f, 0.31f, 1.0f });

        return theme;
    }

    // Which role an element of one type takes as its background.
    //
    // This table is the definition of "what a panel looks like". A type missing from it keeps whatever
    // background its caller set, which is correct for shape-only elements and for an element a document styled
    // itself.
    std::optional<UIThemeRole> BackgroundRoleFor(const UIElementType type)
    {
        switch (type)
        {
        case UIElementType::Panel: return UIThemeRole::PanelBackground;
        case UIElementType::Button: return UIThemeRole::SurfaceBackground;
        case UIElementType::Toggle:
        case UIElementType::Slider:
        case UIElementType::Dropdown:
        case UIElementType::TextField:
        case UIElementType::TextArea:
        case UIElementType::ToolbarSearchField:
        case UIElementType::Scrollbar: return UIThemeRole::FieldBackground;
        case UIElementType::GroupBox:
        case UIElementType::ToolbarButton:
        case UIElementType::ToolbarToggle:
        case UIElementType::ToolbarMenu: return UIThemeRole::SurfaceBackground;
        case UIElementType::ListView:
        case UIElementType::TreeNode:
        case UIElementType::ScrollView: return UIThemeRole::SurfaceBackground;
        default: return std::nullopt;
        }
    }

    // And which role an element of one type takes as its text colour.
    std::optional<UIThemeRole> TextRoleFor(const UIElementType type)
    {
        switch (type)
        {
        case UIElementType::Text:
        case UIElementType::RichText: return UIThemeRole::TextPrimary;
        case UIElementType::Button:
        case UIElementType::Toggle:
        case UIElementType::Slider:
        case UIElementType::Dropdown:
        case UIElementType::TextArea:
        case UIElementType::ToolbarButton:
        case UIElementType::ToolbarToggle:
        case UIElementType::ToolbarMenu:
        case UIElementType::ToolbarSearchField:
        case UIElementType::TextField: return UIThemeRole::TextPrimary;
        default: return std::nullopt;
        }
    }
} // namespace

NLS::Maths::Color UITheme::Get(const UIThemeRole role) const
{
    return colours[RoleIndex(role)];
}

void UITheme::Set(const UIThemeRole role, const NLS::Maths::Color colour)
{
    colours[RoleIndex(role)] = colour;
}

const UITheme& GetDefaultDarkTheme()
{
    // Built once rather than per call: a theme is read by every rule generation and by any panel that asks for a
    // colour, and rebuilding a 21-entry table per frame would be work with no visible effect.
    static const UITheme theme = MakeDarkTheme();
    return theme;
}

UIStyleSheet BuildThemeStyleSheet(const UITheme& theme)
{
    UIStyleSheet sheet;

    // A sheet's rules are private and built from JSON, so the rules are assembled through the same structures a
    // loaded sheet would produce. That keeps one representation: a theme-generated rule and a designer-authored
    // one are the same kind of thing to the resolver, which is what lets a project override the theme with a
    // file rather than being stuck with what the code generated.
    std::vector<UIStyleRule> rules;
    uint32_t order = 0u;

    for (const auto type : { UIElementType::Panel, UIElementType::Button, UIElementType::Toggle,
             UIElementType::Slider, UIElementType::Dropdown,
             UIElementType::TextField, UIElementType::TextArea, UIElementType::GroupBox,
             UIElementType::ToolbarButton, UIElementType::ToolbarToggle,
             UIElementType::ToolbarMenu, UIElementType::ToolbarSearchField,
             UIElementType::ListView, UIElementType::TreeNode,
             UIElementType::ScrollView, UIElementType::Scrollbar })
    {
        UIStyleSelector selector;
        selector.type = type;

        UIStylePatch patch;
        if (const auto background = BackgroundRoleFor(type); background.has_value())
            patch.backgroundColor = theme.Get(*background);
        if (const auto text = TextRoleFor(type); text.has_value())
            patch.color = theme.Get(*text);

        // Nothing to say about this type, so no rule rather than an empty one -- an empty rule would match and
        // count toward specificity without changing anything.
        if (!patch.backgroundColor.has_value() && !patch.color.has_value())
            continue;

        rules.push_back({ selector, patch, order++ });
    }

    // Text elements are their own rule because UITextSpan colours are per-span: the sheet sets the element's
    // base colour, and a span that names its own still wins.
    {
        UIStyleSelector selector;
        selector.type = UIElementType::Text;
        UIStylePatch patch;
        patch.color = theme.Get(UIThemeRole::TextPrimary);
        rules.push_back({ selector, patch, order++ });
    }

    // The sheet's rules are its private state; this is how they get in without a JSON round trip. Expressed as a
    // friend-style accessor rather than by making UIStyleSheet mutable from outside.
    return UIStyleSheet::FromRules(std::move(rules));
}
} // namespace NLS::UI
