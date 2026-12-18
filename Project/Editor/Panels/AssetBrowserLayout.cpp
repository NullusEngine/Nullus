#include "Panels/AssetBrowserLayout.h"

#include "Assets/AssetBrowserPresentation.h"
#include <Debug/Logger.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/Image.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/Scroller.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/Slider.h>
#include <UI/Controls/TextField.h>
#include <UI/Styling/UIStyleSheet.h>

#include <algorithm>
#include <cmath>

namespace NLS::Editor
{
namespace
{
void PaintSubAssetBand(UI::Shape& shape, const Maths::Rect& rect, float scale, bool marginStart, bool continues, const Maths::Color& color)
{
    const float radius = 10.0f * scale;
    const float depth = 9.0f * scale;
    const float middle = rect.height * 0.5f;
    const float halfNotch = 11.0f * scale;

    // Horizontal strips keep the concave continuation cutout open. The same contour casts the shadow.
    Maths::Vector2 previousLeft{rect.x + radius, rect.y};
    Maths::Vector2 previousRight{rect.x + rect.width - radius, rect.y};
    const auto span = [&](float y, float leftInset, float rightInset)
    {
        const Maths::Vector2 left{rect.x + leftInset, rect.y + y};
        const Maths::Vector2 right{rect.x + rect.width - rightInset, rect.y + y};
        shape.AddShapeTriangle(previousLeft, previousRight, right, color);
        shape.AddShapeTriangle(previousLeft, right, left, color);
        previousLeft = left;
        previousRight = right;
    };
    constexpr int steps = 8;
    constexpr float quarterTurn = 1.57079633f;
    for (int i = 1; i <= steps; ++i)
    {
        const float angle = quarterTurn * static_cast<float>(i) / steps;
        const float inset = radius * (1.0f - std::sin(angle));
        span(radius * (1.0f - std::cos(angle)), inset, inset);
    }
    span(middle - halfNotch, 0.0f, 0.0f);
    span(middle, marginStart ? -depth : 0.0f, continues ? depth : 0.0f);
    span(middle + halfNotch, 0.0f, 0.0f);
    span(rect.height - radius, 0.0f, 0.0f);
    for (int i = 1; i <= steps; ++i)
    {
        const float angle = quarterTurn * static_cast<float>(i) / steps;
        const float inset = radius * (1.0f - std::cos(angle));
        span(rect.height - radius * (1.0f - std::sin(angle)), inset, inset);
    }
}

void ShowSection(UI::UIElement& element, bool visible)
{
    // Visibility alone keeps the Yoga slot and leaves a gap.
    element.SetVisible(visible);
    auto layout = element.GetLayout();
    layout.display = visible ? UI::UIDisplay::Flex : UI::UIDisplay::None;
    element.SetLayout(layout);
}
} // namespace

AssetBrowserLayout::AssetBrowserLayout(const std::filesystem::path& editorAssets)
{
    const auto path = editorAssets / "UI" / "AssetBrowser.nxml";
    std::vector<UI::UIDocumentDiagnostic> diagnostics;
    m_document = UI::UIDocument::LoadFromFile(path, &diagnostics);
    for (const auto& diagnostic : diagnostics)
    {
        const auto message = path.string() + " " + diagnostic.path + " " + diagnostic.message;
        if (diagnostic.error)
            NLS_LOG_ERROR(message);
        else
            NLS_LOG_WARNING(message);
    }
    if (!m_document || m_document->GetStyleSheets().empty())
    {
        NLS_LOG_ERROR("Asset browser layout or its style sheet is missing at " + path.string());
        m_document.reset();
    }
}

std::shared_ptr<const UI::UIStyleSheet> AssetBrowserLayout::ResolveStyles(const std::shared_ptr<const UI::UIStyleSheet>& theme)
{
    if (!m_document)
        return theme;
    if (m_styles && (theme == m_styles || theme == m_theme))
        return m_styles;
    m_theme = theme;
    auto sheets = m_document->GetStyleSheets();
    sheets.insert(sheets.begin(), theme);
    m_styles = UI::UIStyleSheet::Combine(sheets);
    return m_styles;
}

AssetBrowserView AssetBrowserLayout::Instantiate(const AssetBrowserLayoutState& state, Maths::Vector2 surface) const
{
    if (!m_document)
        return {};
    auto instance = m_document->Instantiate();
    AssetBrowserView view;
    if (!instance || !(view.root = instance->TakeRoot()))
    {
        NLS_LOG_ERROR("Failed to instantiate AssetBrowser.nxml");
        return {};
    }

    bool valid = true;
    const auto bind = [&]<typename T>(T*& target, const char* name)
    {
        target = dynamic_cast<T*>(view.root->FindByName(name));
        if (!target)
        {
            NLS_LOG_ERROR(std::string("Missing or invalid control in AssetBrowser.nxml ") + name);
            valid = false;
        }
    };
    UI::UIElement* content = nullptr;
    UI::UIElement* range = nullptr;
    UI::UIElement* buttons = nullptr;
    UI::UIElement* editor = nullptr;
    UI::UIElement* footer = nullptr;
    bind(content, "browser-content");
    bind(view.folders, "folders");
    bind(view.splitter, "sidebar-splitter");
    bind(view.create, "create-menu");
    bind(view.search, "search");
    bind(view.clearSearch, "clear-search");
    bind(view.saveSearch, "save-search");
    bind(view.typeFilter, "type-filter");
    bind(view.labelFilter, "label-filter");
    bind(view.breadcrumbs, "breadcrumbs");
    bind(range, "search-range");
    bind(buttons, "search-buttons");
    bind(view.scopeButtons[0], "scope-all");
    bind(view.scopeButtons[1], "scope-packages");
    bind(view.scopeButtons[2], "scope-assets");
    bind(view.scopeButtons[3], "scope-folder");
    bind(view.scopeDropdown, "search-scope");
    bind(editor, "name-editor");
    bind(view.name, "asset-name");
    bind(view.acceptName, "accept-name");
    bind(view.cancelName, "cancel-name");
    bind(view.grid, "asset-grid");
    bind(view.scrollbar, "grid-scrollbar");
    bind(footer, "bottom-bar");
    bind(view.pathSegments, "path-segments");
    bind(view.pathIcon, "selected-path-icon");
    bind(view.pathLabel, "selected-path");
    bind(view.iconSize, "icon-size");
    if (!valid)
        return {};

    view.root->SetAccessibilityRole(UI::UIAccessibilityRole::Panel);
    view.splitter->SetAccessibilityRole(UI::UIAccessibilityRole::Group);
    view.splitter->SetInteractive(true);
    view.grid->SetInteractive(true);
    footer->SetInteractive(true);
    if (!state.twoColumns)
        content->AddClass("ab-single");
    if (state.sidebarWidth > 0.0f)
    {
        auto layout = view.folders->GetAuthoredLayout();
        const float available = (std::max)(0.0f,
                                           surface.x - content->GetLayout().minSize.x - view.splitter->GetLayout().size.x);
        layout.size.x = (std::min)(state.sidebarWidth, available);
        view.folders->SetLayout(layout);
    }
    else
        view.folders->AddClass("ab-auto");

    ShowSection(*view.folders, state.twoColumns);
    ShowSection(*view.splitter, state.twoColumns);
    ShowSection(*view.saveSearch, state.twoColumns);
    ShowSection(*view.clearSearch, state.hasQuery);
    ShowSection(*view.breadcrumbs, state.twoColumns && !state.searching);
    ShowSection(*range, state.searching);
    ShowSection(*view.scopeDropdown, false);
    ShowSection(*editor, state.editingName);
    ShowSection(*footer, state.twoColumns || state.searching);
    ShowSection(*view.scrollbar, false);
    if (m_styles)
        m_styles->Apply(*view.root);
    else
        for (const auto& sheet : m_document->GetStyleSheets())
            sheet->Apply(*view.root);

    UI::ScrollViewOptions options;
    options.region.border = false;
    view.folders->SynchronizeToLayout(options);
    view.root->LayoutWith(surface);
    const auto& group = buttons->GetLayoutRect();
    if (state.searching && group.x + group.width > range->GetLayoutRect().width)
    {
        ShowSection(*buttons, false);
        ShowSection(*view.scopeDropdown, true);
        view.root->LayoutWith(surface);
    }
    return view;
}

void AssetBrowserView::ShowScrollbar(bool visible)
{
    ShowSection(*scrollbar, visible);
    if (visible)
    {
        const auto& surface = root->GetLayoutRect();
        root->LayoutWith({surface.width, surface.height});
    }
}

void AssetBrowserView::AddSubAssetStrip(const AssetBrowserGridLayout& layout, const AssetBrowserGroupSegment& segment,
                                        float scrollOffset, const UI::UIStyleSheet& styles)
{
    const auto begin = segment.range.begin;
    const auto last = begin + segment.range.count - 1u;
    const auto firstCell = AssetBrowserGridLayoutCellRect(layout, begin, scrollOffset);
    const auto lastCell = AssetBrowserGridLayoutCellRect(layout, last, scrollOffset);
    const float scale = layout.cellWidth / 96.0f;
    const bool marginStart = !segment.trueSegmentStart || begin % layout.columns == 0u;
    const bool marginEnd = last % layout.columns == layout.columns - 1u;
    const float left = firstCell.min.x - (marginStart ? 4.0f * scale : layout.horizontalSpacing - 2.0f * scale);
    const float right = lastCell.max.x + (marginEnd ? 10.0f : 4.0f) * scale;
    const float height = layout.cellWidth - 4.0f - 3.5f * scale;
    const float shadowExtent = 5.0f * scale;
    const float padding = 12.0f * scale;

    auto strip = std::make_unique<UI::Shape>("subasset-group-bg/" + std::to_string(begin));
    strip->SetInteractive(false);
    strip->AddClass("ab-subasset-slate");
    UI::UILayoutParams bounds;
    bounds.positionType = UI::UIPositionType::Absolute;
    bounds.offsetMin = {left - padding, std::round(firstCell.min.y + 4.0f)};
    bounds.size = {right - left + 2.0f * padding, height + shadowExtent};
    strip->SetLayout(bounds);
    auto& shape = static_cast<UI::Shape&>(grid->AddChild(std::move(strip)));
    const auto style = styles.Resolve(shape);
    const Maths::Rect face{padding, 0.0f, right - left, height};
    const bool continues = !segment.trueSegmentEnd;
    constexpr int layers = 5;
    for (int i = layers; i > 0; --i)
    {
        const float amount = static_cast<float>(i) / layers;
        const float spread = amount * 2.0f * scale;
        const Maths::Rect shadow{face.x - spread, amount * shadowExtent - spread, face.width + 2.0f * spread, face.height + spread};
        auto color = style.borderColor;
        color.a *= (1.0f - 0.8f * amount) / 2.6f;
        PaintSubAssetBand(shape, shadow, scale, marginStart, continues, color);
    }
    PaintSubAssetBand(shape, face, scale, marginStart, continues, style.color);
}
} // namespace NLS::Editor
