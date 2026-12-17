#include "Panels/IconBrowser.h"
#include "Panels/EditorPanelPrimitives.h"

#include "Icons/IconService.h"
#include "UI/Controls/Button.h"
#include "UI/Controls/Image.h"
#include "UI/Controls/Label.h"
#include "UI/Controls/ScrollView.h"
#include "UI/Controls/TextField.h"
#include "UI/Core/IdentityScope.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string_view>
#include <utility>
#include <vector>

namespace NLS::Editor
{
namespace
{
constexpr std::array tokenNames{"Tiny (12)", "Small (16)", "Default (20)", "Medium (24)", "Large (32)", "Huge (48)"};
constexpr std::array stateNames{"Normal", "Hovered", "Pressed", "Selected", "Disabled", "Danger"};
constexpr std::array usageNames{"Usage: all", "Usage: used", "Usage: unused"};
constexpr float lineHeight = 20.0f;
constexpr float gap = 4.0f;

std::string Lower(std::string_view text)
{
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return result;
}

const char* KindName(IconKind kind)
{
    switch (kind)
    {
    case IconKind::Monochrome: return "Monochrome";
    case IconKind::Color: return "Color";
    case IconKind::Glyph: return "Glyph";
    case IconKind::Generated: return "Generated";
    case IconKind::Raster: return "Raster";
    }
    return "Unknown";
}

Maths::Color Tint(IconState state, bool tintable)
{
    const uint32_t rgba = IconStateColor(state, tintable);
    const auto channel = [rgba](unsigned shift) { return float((rgba >> shift) & 255u) / 255.0f; };
    return {channel(0), channel(8), channel(16), channel(24)};
}

void Place(UI::UIElement& element, float x, float y, float width, float height, bool clip = false)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {width, height};
    layout.clipChildren = clip;
    element.SetLayout(layout);
}

void AddLabel(UI::UIElement& parent, const std::string& name, std::string text,
    float x, float y, float width, float height, Maths::Color color = {0.82f, 0.84f, 0.88f, 1.0f})
{
    auto label = std::make_unique<UI::Label>(name);
    label->SetText(std::move(text));
    auto style = label->GetStyle();
    style.color = color;
    label->SetStyle(style);
    Place(*label, x, y, width, height, true);
    parent.AddChild(std::move(label));
}

std::string DiagnosticsText(const IconDiagnostics& diagnostics)
{
    return "Textures: " + std::to_string(diagnostics.loadedTextureCount) + " (" + std::to_string(diagnostics.estimatedTextureBytes / 1024) + " KB)   Unused: " + std::to_string(diagnostics.unusedDefinitionCount) + "   Resolutions: " + std::to_string(diagnostics.resolutionCount) + "   Fallbacks: " + std::to_string(diagnostics.fallbackCount) + "   Hits: " + std::to_string(diagnostics.cacheHitCount);
}

std::string Join(const std::vector<std::string>& words)
{
    std::string joined;
    for (const auto& word : words)
    {
        if (!joined.empty()) joined += ", ";
        joined += word;
    }
    return joined;
}

const char* StatusName(IconResolveStatus status)
{
    switch (status)
    {
    case IconResolveStatus::Resolved: return "Resolved";
    case IconResolveStatus::Fallback: return "Fallback";
    case IconResolveStatus::Missing: return "Missing";
    }
    return "Missing";
}
}

IconBrowser::IconBrowser(const std::string& title, bool opened, const IconRegistry& registry, IconService& icons)
    : UI::Panel({title, "icon-browser", UI::EPanelDock::Right, opened, true, {320.0f, 240.0f}}),
      m_registry(registry), m_icons(icons)
{
}

void IconBrowser::SetRasterScale(float pixelsPerPoint)
{
    m_rasterScale = std::isfinite(pixelsPerPoint) && pixelsPerPoint > 0.0f ? pixelsPerPoint : 1.0f;
}

bool IconBrowser::MatchesFilter(const IconDefinition& definition, std::string_view query, uint32_t pixels) const
{
    const bool used = m_icons.GetUsageCount(definition.id) != 0;
    if ((m_usageFilter == 1 && !used) || (m_usageFilter == 2 && (used || definition.kind == IconKind::Generated)))
        return false;

    if (!query.empty())
    {
        const auto matches = [query](std::string_view value) { return Lower(value).find(query) != std::string::npos; };
        if (!matches(definition.id) && !std::any_of(definition.tags.begin(), definition.tags.end(), matches) &&
            !std::any_of(definition.aliases.begin(), definition.aliases.end(), matches))
            return false;
    }
    if (!m_missingOnly) return true;
    const IconId id{definition.id};
    if (definition.kind == IconKind::Glyph) return !m_icons.ResolveGlyph(id, float(pixels), false).valid;
    return m_icons.Resolve(id, pixels, false).status == IconResolveStatus::Missing;
}

void IconBrowser::PrepareContent()
{
    ObserveContent(m_registry.Generation(), m_icons.GetTextureRevision(), m_rasterScale, m_query, m_token, m_state);
    ObserveContent(m_usageFilter, m_missingOnly, m_selectedId, m_scrollY);
    if (!m_selectedId.empty())
        ObserveContent(m_icons.GetUsageCount(m_selectedId));
    if (m_usageFilter != 0)
        for (const auto& definition : m_registry.GetDefinitions())
            ObserveContent(m_icons.GetUsageCount(definition.id) != 0);
}

void IconBrowser::UpdateContent(UI::UIElement& root, float, float)
{
    if (auto* label = root.FindByName("diagnostics"))
        label->SetText(DiagnosticsText(m_icons.GetDiagnostics()));
}

std::unique_ptr<UI::UIElement> IconBrowser::BuildContent(float width, float height)
{
    if (!IsOpened() || !(width > 0 && height > 0) || !std::isfinite(width) || !std::isfinite(height))
        return nullptr;

    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "icon-browser");
    Place(*root, 0, 0, width, height, true);
    const auto identity = [](std::string_view name) { return UI::IdentityScope::CombineName(name); };
    float x = gap, y = gap;
    const float fieldWidth = std::min(260.0f, std::max(1.0f, width - 2 * gap));
    auto search = std::make_unique<UI::TextField>("search");
    search->SetIdentity(identity("search"));
    UI::TextFieldOptions options;
    options.placeholder = "Search icons";
    options.commitMode = UI::ETextFieldCommitMode::Continuous;
    search->Synchronize(m_query, options);
    ApplyPanelSearchField(*search);
    Place(*search, x, y, fieldWidth, 24);
    search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
        const auto& value = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        if (value == m_query) return;
        m_query = value;
        m_scrollY = 0;
    });
    root->AddChild(std::move(search));
    x += fieldWidth + gap;
    const auto addTool = [&](std::string name, std::string text, float requestedWidth, auto action) {
        const float w = std::min(requestedWidth, std::max(1.0f, width - 2 * gap));
        if (x > gap && x + w > width) { x = gap; y += 28; }
        auto button = std::make_unique<UI::Button>(name);
        button->SetIdentity(identity(name));
        button->SetText(std::move(text));
        ApplyPanelControl(*button);
        Place(*button, x, y, w, 24);
        button->AddEventListener(UI::UIEventType::Click, [action](UI::UIEvent&) { action(); });
        root->AddChild(std::move(button));
        x += w + gap;
    };
    addTool("size", tokenNames[static_cast<size_t>(m_token)], 100, [this] {
        m_token = static_cast<IconToken>((static_cast<size_t>(m_token) + 1) % tokenNames.size());
        m_scrollY = 0;
    });
    addTool("state", stateNames[static_cast<size_t>(m_state)], 90, [this] {
        m_state = static_cast<IconState>((static_cast<size_t>(m_state) + 1) % stateNames.size());
    });
    addTool("usage", usageNames[m_usageFilter], 112, [this] { m_usageFilter = (m_usageFilter + 1) % 3; m_scrollY = 0; });
    addTool("missing", m_missingOnly ? "Missing only: on" : "Missing only: off", 132,
        [this] { m_missingOnly = !m_missingOnly; m_scrollY = 0; });
    addTool("reload", "Reload editor icons", 150, [this] { m_icons.InvalidateModule("editor"); });
    addTool("reset", "Reset usage", 96, [this] { m_icons.ResetUsageCounts(); });

    y += 28;
    AddLabel(*root, "diagnostics", DiagnosticsText(m_icons.GetDiagnostics()), gap, y, width - gap, lineHeight);
    y += lineHeight + gap;
    const float available = height - y;
    if (available <= 0) return root;

    const float points = static_cast<float>(IconTokenToLogicalPixels(m_token));
    const auto pixels = static_cast<uint32_t>(std::max(1L, std::lround(points * m_rasterScale)));
    const float cellWidth = points + 36.0f, cellHeight = points + 44.0f;
    const size_t columns = static_cast<size_t>(std::max(1.0f, std::floor(width / cellWidth)));
    std::vector<const IconDefinition*> visible;
    const auto query = Lower(m_query);
    for (const auto& definition : m_registry.GetDefinitions())
        if (MatchesFilter(definition, query, pixels)) visible.push_back(&definition);

    std::vector<std::string> details;
    if (const auto* selected = m_registry.Find(m_selectedId))
    {
        details.push_back("ID: " + selected->id);
        details.push_back(std::string(KindName(selected->kind)) + "   Module: " + selected->module +
            "   Themeable: " + (selected->themeable ? "yes" : "no"));
        if (!selected->tags.empty()) details.push_back("Tags: " + Join(selected->tags));
        if (!selected->aliases.empty()) details.push_back("Aliases: " + Join(selected->aliases));
        std::string tiers;
        for (auto tier : selected->tiers) tiers += " " + std::to_string(tier) + "px";
        if (!tiers.empty()) details.push_back("Tiers:" + tiers);
        const IconId id{selected->id};
        auto status = IconResolveStatus::Missing;
        std::string resolvedId;
        if (selected->kind == IconKind::Glyph)
        {
            if (m_icons.ResolveGlyph(id, points, false).valid) { status = IconResolveStatus::Resolved; resolvedId = selected->id; }
        }
        else
        {
            auto resolved = m_icons.Resolve(id, static_cast<uint32_t>(std::max(1L, std::lround(48 * m_rasterScale))), false);
            status = resolved.status;
            resolvedId = std::move(resolved.resolvedId);
        }
        details.push_back(std::string("Resolve: ") + StatusName(status) + "   ID: " + resolvedId +
            "   Used: " + std::to_string(m_icons.GetUsageCount(selected->id)));
    }
    else details.emplace_back("Select an icon to inspect it.");

    const auto rows = (visible.size() + columns - 1) / columns;
    const float gridHeight = static_cast<float>(rows) * cellHeight;
    m_scrollLimit = std::max(0.0f, gridHeight + gap + static_cast<float>(details.size()) * lineHeight - available);
    m_rowHeight = cellHeight;
    m_scrollY = std::clamp(m_scrollY, 0.0f, m_scrollLimit);
    auto scroll = std::make_unique<UI::ScrollView>("results");
    scroll->SetIdentity(identity("results"));
    UI::UILayoutParams region;
    region.mode = UI::UILayoutMode::Scroll;
    region.size = {width, available};
    region.offsetMin = {0, y};
    region.clipChildren = true;
    scroll->SetLayout(region);
    // The view virtualizes rows using m_scrollY. Consume wheel travel here and keep the viewport itself fixed.
    scroll->AddEventListener(UI::UIEventType::Scroll, [this](UI::UIEvent& event) {
        m_scrollY = std::clamp(m_scrollY + event.wheel * m_rowHeight, 0.0f, m_scrollLimit);
        event.currentTarget->SetScrollOffset({});
        event.StopPropagation();
    });
    const size_t first = std::min(rows, static_cast<size_t>(m_scrollY / cellHeight));
    const size_t end = std::min(rows, first + static_cast<size_t>(std::ceil(available / cellHeight)) + 1);
    for (size_t row = first; row < end; ++row)
    {
        const float top = row * cellHeight - m_scrollY;
        for (size_t column = 0; column < columns && row * columns + column < visible.size(); ++column)
        {
            const auto& definition = *visible[row * columns + column];
            const IconId id{definition.id};
            const float left = column * cellWidth;
            auto cell = std::make_unique<UI::Button>(definition.id);
            cell->SetIdentity(identity(definition.id));
            ApplyPanelControl(*cell, definition.id == m_selectedId);
            cell->AddEventListener(UI::UIEventType::Click, [this, key = definition.id](UI::UIEvent&) { m_selectedId = key; });
            Place(*cell, left, top, cellWidth - gap, cellHeight - gap, true);
            const float iconX = (cellWidth - gap - points) * 0.5f;
            IconResolveStatus status = IconResolveStatus::Missing;
            if (definition.kind == IconKind::Glyph)
            {
                const auto glyph = m_icons.ResolveGlyph(id, points, false);
                if (glyph.valid)
                {
                    status = IconResolveStatus::Resolved;
                    auto label = std::make_unique<UI::Label>("glyph");
                    label->SetText(glyph.utf8);
                    label->SetFont(0u, static_cast<uint16_t>(points));
                    auto style = label->GetStyle();
                    style.color = Tint(m_state, true);
                    label->SetStyle(style);
                    Place(*label, iconX, gap, points, points + gap);
                    cell->AddChild(std::move(label));
                }
            }
            else
            {
                const auto resolved = m_icons.Resolve(id, pixels, false);
                status = resolved.status;
                if (resolved.icon.texture.IsValid())
                {
                    auto image = std::make_unique<UI::Image>("preview");
                    UI::ImageOptions options;
                    options.textureId = resolved.icon.texture.value;
                    options.textureGeneration = resolved.icon.texture.generation;
                    options.textureWidth = options.textureHeight = static_cast<uint32_t>(resolved.icon.pixelSize);
                    options.uvTopLeft = resolved.icon.uvMin;
                    options.uvBottomRight = resolved.icon.uvMax;
                    options.hasTextureUv = true;
                    options.tint = Tint(m_state, resolved.icon.tintable);
                    (void)image->Synchronize(options);
                    Place(*image, iconX, gap, points, points);
                    cell->AddChild(std::move(image));
                }
            }
            if (status != IconResolveStatus::Resolved)
                AddLabel(*cell, "status", StatusName(status), gap, points, cellWidth - 2 * gap, lineHeight, {0.95f,0.45f,0.40f,1});
            const auto dot = definition.id.rfind('.');
            AddLabel(*cell, "name", definition.id.substr(dot == std::string::npos ? 0 : dot + 1), gap,
                cellHeight - gap - lineHeight, cellWidth - 2 * gap, lineHeight);
            scroll->AddChild(std::move(cell));
        }
    }
    float detailY = gridHeight + gap - m_scrollY;
    for (const auto& line : details)
    {
        if (detailY + lineHeight > 0 && detailY < available)
            AddLabel(*scroll, "detail", line, gap, detailY, width - gap, lineHeight);
        detailY += lineHeight;
    }
    root->AddChild(std::move(scroll));
    return root;
}
}
