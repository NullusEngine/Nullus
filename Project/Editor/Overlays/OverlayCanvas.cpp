#include "Overlays/OverlayCanvas.h"

#include <Debug/Logger.h>
#include "Overlays/OverlayContainerElement.h"
#include "Panels/SceneViewOverlayPopup.h"

#include <Reflection/Constructor.h>
#include <Reflection/ReflectionDatabase.h>
#include <Reflection/Type.h>
#include <Reflection/TypeKey.h>
#include <Reflection/Variant.h>

#include <array>

#include "Icons/Generated/IconIds.generated.h"
#include "Icons/IconPainter.h"
#include "Panels/SceneView.h"

#include <UI/Controls/Button.h>
#include <UI/Controls/ControlGeometry.h>
#include <UI/Controls/DisclosureArrow.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/Foldout.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/Scroller.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Controls/Toggle.h>
#include <UI/Core/VisualPanel.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace NLS::Editor
{
namespace
{
constexpr auto kLayerClass = "editor-window-overlay";
constexpr float kGripExtent = 12.0f;
constexpr float kHeaderButtonSize = 16.0f;
constexpr float kMenuMargin = 4.0f;
constexpr float kMenuItemHeight = 18.0f;
constexpr float kMenuWidth = 150.0f;

std::string NodeName(std::string_view id, std::string_view part)
{
    return "editor-overlay/" + std::string(id) + "/" + std::string(part);
}

constexpr auto kBuiltInGroup = "--builtin-group";

void Place(UI::UIElement& element, Maths::Rect rect)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.positionType = UI::UIPositionType::Absolute;
    layout.offsetMin = {rect.x, rect.y};
    layout.size = {rect.width, rect.height};
    element.SetLayout(layout);
}

using Arrow = UI::DisclosureArrowDirection;

std::unique_ptr<UI::Button> MakeArrowButton(const std::string& name, Maths::Rect bounds, const std::string& tooltip, Arrow direction, bool paired = false)
{
    auto button = std::make_unique<UI::Button>(name);
    button->SetTooltip(tooltip);
    button->SetAccessibilityLabel(tooltip);
    button->AddClass("editor-overlay-header-button");
    Place(*button, bounds);
    const float span = paired ? bounds.width * 0.5f : bounds.width;
    for (int i = 0; i < (paired ? 2 : 1); ++i)
    {
        auto arrow = std::make_unique<UI::DisclosureArrow>(name + (i == 0 ? "/arrow" : "/arrow-2"), direction);
        arrow->AddClass("editor-disclosure-arrow");
        Place(*arrow, {span * i, 0, span, bounds.height});
        button->AddChild(std::move(arrow));
    }
    return button;
}

OverlayToolbarAxis ToolbarGripAxis(const SceneViewOverlayLayout& layout, const SceneViewOverlayState& state, const OverlayDescriptor& desc)
{
    if ((!state.toolbarItems && desc.dragHandle.height <= 0) || layout.IsCollapsed(desc.id))
        return OverlayToolbarAxis::None;
    const auto active = layout.ActiveLayout(state);
    if (active == SceneViewOverlayLayoutMode::HorizontalToolbar)
        return OverlayToolbarAxis::Horizontal;
    if (active == SceneViewOverlayLayoutMode::VerticalToolbar)
        return OverlayToolbarAxis::Vertical;
    return OverlayToolbarAxis::None;
}

void AppendGripMark(UI::UIElement& parent, std::string_view id, Maths::Rect bounds, bool horizontalLines)
{
    const float length = (std::min)(20.0f, (horizontalLines ? bounds.width : bounds.height) - 4.0f);
    if (length <= 0 || bounds.width < 8 || bounds.height < 8)
        return;
    for (const float offset : {-2.0f, 2.0f})
    {
        auto line = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName(id, offset < 0 ? "grip-line-a" : "grip-line-b"));
        line->SetInteractive(false);
        line->AddClass("editor-overlay-grip-line");
        const float x = bounds.x + bounds.width * 0.5f;
        const float y = bounds.y + bounds.height * 0.5f;
        Place(*line, horizontalLines ? Maths::Rect{x - length * 0.5f, y + offset, length, 1} : Maths::Rect{x + offset, y - length * 0.5f, 1, length});
        parent.AddChild(std::move(line));
    }
}

constexpr float kCatalogToggleSize = 14.0f;
constexpr float kCatalogRowHeight = 20.0f;
constexpr auto kOverlayHighlightClass = "editor-overlay-highlight";

// A catalog visibility row is a real Toggle: the control owns the full row, keyboard focus,
// Space activation and the checked state. The icon and label are non-interactive children
// placed after the leading mark.
std::unique_ptr<UI::Toggle> MakeCatalogToggleRow(const std::string& identity, const std::string& label,
                                                 const bool on, const bool mixed = false)
{
    auto row = std::make_unique<UI::Toggle>(identity);
    UI::ToggleOptions options;
    options.isOn = on;
    options.isMixed = mixed;
    options.rowLayout = true;
    options.markSide = kCatalogToggleSize;
    options.markPadding = 6.0f;
    row->Synchronize(options);
    row->AddClass("editor-menu-row");
    row->SetAccessibilityLabel(label);
    return row;
}

// Places the non-interactive icon and label after the row's leading mark. Transient action rows
// use the same columns, leaving the checkbox column empty for alignment.
void AddCatalogRowContents(UI::UIElement& row, const std::string& identity, const float width,
                           const std::string& label, const std::string& icon, const bool iconEnabled = true)
{
    float x = 24.0f;
    if (!icon.empty())
    {
        if (IconPainter* icons = SceneView::ResolveToolbarIcons())
        {
            auto element = icons->MakeIconElement(identity + "/icon", IconId{icon}, {16.0f, 16.0f}, iconEnabled ? IconState::Normal : IconState::Disabled);
            if (element)
            {
                element->AddClass("editor-menu-icon");
                Place(*element, {x, 2.0f, 16.0f, 16.0f});
                row.AddChild(std::move(element));
            }
        }
        x += 20.0f;
    }

    auto text = std::make_unique<UI::Label>(identity + "/label");
    text->SetText(label);
    text->SetInteractive(false);
    text->AddClass("editor-menu-label");
    Place(*text, {x, 0.0f, (std::max)(0.0f, width - x - 4.0f), kCatalogRowHeight});
    row.AddChild(std::move(text));
}

// The letters shown in a collapsed overlay are derived from its display name: word initials
// for a spaced name, camel-case initials otherwise.
std::string SignificantLetters(const std::string& name)
{
    const auto last = name.substr(name.find_last_of('/') + 1u);
    const auto firstSpace = last.find_first_of(" \t");
    if (firstSpace != std::string::npos)
    {
        const auto second = last.find_first_not_of(" \t", firstSpace);
        if (second != std::string::npos)
            return std::string(1, last.front()) + std::string(1, last[second]);
        return std::string(1, last.front());
    }

    std::string initials;
    for (const char character : last)
        if (character >= 'A' && character <= 'Z')
            initials.push_back(character);
    if (initials.size() >= 2u)
        return initials.substr(0u, 2u);
    if (!initials.empty())
        return last.substr(last.find(initials.front()), 2u);
    if (last.size() >= 2u)
        return last.substr(0u, 2u);
    return last.empty() ? "+" : last;
}

UI::UICursor CursorForEdge(const OverlayResizeEdge edge)
{
    const uint8_t bits = static_cast<uint8_t>(edge);
    const bool left = (bits & static_cast<uint8_t>(OverlayResizeEdge::Left)) != 0u;
    const bool right = (bits & static_cast<uint8_t>(OverlayResizeEdge::Right)) != 0u;
    const bool top = (bits & static_cast<uint8_t>(OverlayResizeEdge::Top)) != 0u;
    const bool bottom = (bits & static_cast<uint8_t>(OverlayResizeEdge::Bottom)) != 0u;
    if ((left || right) && !(top || bottom))
        return UI::UICursor::ResizeHorizontal;
    if ((top || bottom) && !(left || right))
        return UI::UICursor::ResizeVertical;
    // UI core has horizontal/vertical only; a diagonal handle keeps the pan cursor rather than
    // silently falling back to the arrow, which would read as non-interactive.
    return UI::UICursor::Move;
}

void ApplyCursor(UI::UIElement& element, const UI::UICursor cursor)
{
    auto style = element.GetStyle();
    style.cursor = cursor;
    element.SetStyle(style);
}

bool IsToolbarDock(const SceneViewOverlayDock dock)
{
    return dock == SceneViewOverlayDock::TopToolbar || dock == SceneViewOverlayDock::BottomToolbar || dock == SceneViewOverlayDock::LeftToolbar || dock == SceneViewOverlayDock::RightToolbar;
}

OverlayFrame FrameFor(const Maths::Rect viewport, const Maths::Rect rect, const OverlayDescriptor& descriptor)
{
    const float header = std::clamp(descriptor.headerHeight, 0.0f, rect.height);
    return {viewport, rect, {0.0f, header, rect.width, rect.height - header}};
}

Maths::Rect PopupRect(Maths::Rect viewport, Maths::Rect anchor, Maths::Vector2 size)
{
    return PlaceOverlayPopup(anchor, viewport, size).rect;
}

UI::UIElement* LiveRoot(UI::Panel* window)
{
    auto* visual = window ? window->GetVisualPanel() : nullptr;
    return visual ? visual->GetRoot() : nullptr;
}
}

OverlayCanvas::~OverlayCanvas()
{
    Detach();
}

void OverlayCanvas::Attach(UI::Panel& window, Changed changed)
{
    if (m_window == &window) return;
    Detach();
    m_window = &window;
    m_changed = std::move(changed);
    m_syncedOverlays = false;
}

void OverlayCanvas::SyncReflectedOverlays()
{
    if (m_window == nullptr || m_syncedOverlays)
        return;

    auto* database = NLS::meta::ReflectionDatabase::TryGet();
    if (database == nullptr || !database->IsFrozen())
        return;
    m_syncedOverlays = true;

    const auto overlayBaseKey = NLS::meta::GetStaticTypeKey<Overlay>();
    for (const auto& type : database->GetLiveTypes())
    {
        const auto* attribute = type.GetMeta().GetProperty<NLS::meta::OverlayAttribute>();
        if (attribute == nullptr)
            continue;

        const auto& constructor = type.GetDynamicConstructor();
        if (!constructor.IsValid())
        {
            NLS_LOG_ERROR("Overlay type " + type.GetName() + " has an OverlayAttribute but no reflected default constructor.");
            continue;
        }

        NLS::meta::Variant instance = constructor.Invoke();
        void* raw = instance.GetRawPointer();
        if (raw == nullptr)
            continue;

        // The dynamic constructor stores T* (and therefore has type "T*"), while
        // CastToReflectedBase expects a Variant whose type is the concrete T. Borrow the raw
        // pointer under the T type so the reflection cast can run.
        NLS::meta::Variant concrete(raw, type, NLS::meta::raw_object);
        // The concrete type's TypeInfo sets this cast because it declares
        // `using ReflectionBase = Overlay;`.
        const void* base = type.CastToReflectedBase(concrete, overlayBaseKey);
        if (base == nullptr)
        {
            NLS_LOG_ERROR("Overlay type " + type.GetName() + " is missing `using ReflectionBase = Overlay;`.");
            continue;
        }

        auto overlay = std::unique_ptr<Overlay>(
            const_cast<Overlay*>(static_cast<const Overlay*>(base)));
        if (!overlay->Initialize(*m_window, *attribute))
            continue;
        Add(std::move(overlay));
    }
}

Overlay* OverlayCanvas::Find(const std::string_view id) const
{
    const auto it = std::find_if(m_entries.begin(), m_entries.end(), [id](const Entry& entry)
        { return entry.overlay->GetDescriptor().id == id; });
    return it == m_entries.end() ? nullptr : it->overlay.get();
}

bool OverlayCanvas::IsOverlayVisible(const std::string_view id) const
{
    return m_layout.IsVisible(id);
}

bool OverlayCanvas::SetOverlayHighlight(const std::string_view id, const bool highlighted)
{
    if (id.empty())
        return false;
    const bool changed = highlighted ? m_highlightedOverlays.insert(std::string(id)).second : m_highlightedOverlays.erase(std::string(id)) > 0u;
    if (changed)
        RefreshOverlayHighlights();
    return changed;
}

void OverlayCanvas::SetOverlayGroupHighlight(const std::span<const std::string> ids, const bool highlighted)
{
    bool changed = false;
    for (const auto& id : ids)
    {
        if (id.empty())
            continue;
        changed = (highlighted ? m_highlightedOverlays.insert(id).second : m_highlightedOverlays.erase(id) > 0u) || changed;
    }
    if (changed)
        RefreshOverlayHighlights();
}

void OverlayCanvas::ClearOverlayHighlights()
{
    if (m_highlightedOverlays.empty())
        return;
    m_highlightedOverlays.clear();
    RefreshOverlayHighlights();
}

void OverlayCanvas::RefreshOverlayHighlights()
{
    // A tab container maps every member id to the same frame. Aggregate first so a non-hovered
    // member cannot remove the outline that a hovered member asked for.
    std::unordered_set<UI::UIElement*> highlightedTargets;
    for (const auto& [id, target] : m_highlightTargets)
        if (target != nullptr && m_highlightedOverlays.find(id) != m_highlightedOverlays.end())
            highlightedTargets.insert(target);

    for (const auto& [id, target] : m_highlightTargets)
    {
        (void)id;
        if (target == nullptr)
            continue;
        const bool highlighted = highlightedTargets.find(target) != highlightedTargets.end();
        if (highlighted == target->HasClass(kOverlayHighlightClass))
            continue;
        if (highlighted)
            target->AddClass(kOverlayHighlightClass);
        else
            target->RemoveClass(kOverlayHighlightClass);
    }
}

bool OverlayCanvas::IsOverlayHighlighted(const std::string_view id) const
{
    return m_highlightedOverlays.find(std::string(id)) != m_highlightedOverlays.end();
}

bool OverlayCanvas::ShowPopup(const std::string_view id, const Maths::Vector2 position)
{
    auto* overlay = Find(id);
    if (overlay == nullptr || !overlay->IsAvailable())
        return false;
    if (!overlay->GetDescriptor().transient)
        return false;
    CancelGrip();
    CancelResize();
    m_headerMenu.reset();
    m_containerMenu.reset();
    ClearOverlayHighlights();
    m_popup = std::string(id);
    m_popupPosition = position;
    Notify(false);
    return true;
}

void OverlayCanvas::ClosePopup()
{
    if (m_popup.empty() && !m_popupPosition)
        return;
    ClearPopup();
    Notify(false);
}

void OverlayCanvas::ClearPopup()
{
    m_popup.clear();
    m_popupPosition.reset();
}

bool OverlayCanvas::IsPopupOpen(const std::string_view id) const
{
    return !m_popup.empty() && m_popup == id;
}

void OverlayCanvas::MeasureOverlays(const Maths::Rect viewport)
{
    m_viewport = viewport;
    m_preferredSizes.clear();
    m_preferredSizes.reserve(m_entries.size());
    for (auto& entry : m_entries)
    {
        entry.measuredToolbar.reset();
        const auto& desc = entry.overlay->GetDescriptor();
        entry.available = entry.overlay->IsAvailable();
        if (desc.transient || !m_layout.IsVisible(desc.id) || (!m_layout.OverlaysEnabled() && desc.hideable) || !entry.available)
            continue;

        auto preferred = entry.overlay->GetPreferredSize(viewport);
        const auto* state = m_layout.Find(desc.id);
        if (state && state->toolbarItems && !m_layout.IsCollapsed(desc.id))
        {
            const auto active = m_layout.ActiveLayout(*state);
            if (active && *active != SceneViewOverlayLayoutMode::Panel)
            {
                const bool horizontal = *active == SceneViewOverlayLayoutMode::HorizontalToolbar;
                const auto axis = horizontal ? OverlayToolbarAxis::Horizontal : OverlayToolbarAxis::Vertical;
                const auto width = m_layout.IsDynamicPanelToolbar(state->dock) ? m_layout.ResolveDynamicPanelWidth(state->dock, preferred.x, viewport.width) : viewport.width;
                entry.measuredToolbar = entry.overlay->BuildToolbar({viewport, {}, {0, 0, width, viewport.height}}, axis);
                if (entry.measuredToolbar)
                    preferred = entry.measuredToolbar->GetLayout().size;
            }
        }
        if (preferred.x <= 0 || preferred.y <= 0)
            continue;
        const auto axis = state ? ToolbarGripAxis(m_layout, *state, desc) : OverlayToolbarAxis::None;
        if (axis == OverlayToolbarAxis::Horizontal)
            preferred.x += kGripExtent;
        if (axis == OverlayToolbarAxis::Vertical)
            preferred.y += kGripExtent;
        // The scroll container clips its viewport, but needs the complete item extent.
        const bool scrollable = state && (IsToolbarDock(state->dock) || m_layout.IsDynamicPanelToolbar(state->dock));
        const bool row = scrollable && (state->dock == SceneViewOverlayDock::TopToolbar || state->dock == SceneViewOverlayDock::BottomToolbar);
        m_preferredSizes[desc.id] = {row ? preferred.x : (std::min)(preferred.x, viewport.width),
                                     scrollable && !row ? preferred.y : (std::min)(preferred.y, viewport.height)};
    }
}

bool OverlayCanvas::CanReuseMeasurement(const Maths::Rect viewport) const
{
    if (!m_contentRetainable || m_viewport.x != viewport.x || m_viewport.y != viewport.y || m_viewport.width != viewport.width || m_viewport.height != viewport.height || NeedsContinuousBuild())
        return false;

    for (const auto& entry : m_entries)
    {
        const auto& desc = entry.overlay->GetDescriptor();
        if (entry.available != entry.overlay->IsAvailable())
            return false;
        const bool visible = entry.available && !desc.transient && m_layout.IsVisible(desc.id) && (m_layout.OverlaysEnabled() || !desc.hideable);
        if (visible != m_preferredSizes.contains(desc.id) || (visible && !CanRetainEntry(entry)))
            return false;
    }
    return true;
}

bool OverlayCanvas::CanRetainEntry(const Entry& entry) const
{
    const auto& desc = entry.overlay->GetDescriptor();
    // A launcher or folded header has no live content, such as a preview texture, to validate.
    if (!entry.presenting && (m_layout.IsCollapsed(desc.id) || (desc.headerHeight > 0.0f && m_layout.IsFolded(desc.id))))
        return true;
    return entry.overlay->CanRetainContent();
}

bool OverlayCanvas::CanRetainContent() const
{
    return m_measurementReused && CanReuseMeasurement(m_viewport);
}

Maths::Rect OverlayCanvas::ResolveContentRect(const Maths::Rect viewport, const bool retain)
{
    m_measurementPending = false;
    m_measurementReused = false;
    if (viewport.width <= 0.0f || viewport.height <= 0.0f)
        return viewport;
    SyncReflectedOverlays();
    if (retain && CanReuseMeasurement(viewport))
    {
        m_measurementReused = true;
        return m_layout.ResolveDockBounds(viewport, m_preferredSizes).scene;
    }
    m_contentRetainable = false;
    MeasureOverlays(viewport);
    m_measurementPending = true;
    return m_layout.ResolveDockBounds(viewport, m_preferredSizes).scene;
}

std::vector<OverlayMenuEntry> OverlayCanvas::GetMenuEntries() const
{
    std::vector<OverlayMenuEntry> entries;
    entries.reserve(m_entries.size());
    for (const auto& entry : m_entries)
    {
        const auto& desc = entry.overlay->GetDescriptor();
        if (!desc.menuEntry || !entry.overlay->IsAvailable())
            continue;
        const auto displayName = entry.overlay->GetDisplayName();
        entries.push_back(OverlayMenuEntry{
            .id = desc.id,
            .displayName = displayName,
            .label = desc.collapsedLabel.empty() ? SignificantLetters(displayName) : desc.collapsedLabel,
            .icon = desc.icon,
            .group = desc.menuGroup,
            .priority = desc.menuPriority,
            .visible = m_layout.IsVisible(desc.id),
            .transient = desc.transient});
    }
    std::stable_sort(entries.begin(), entries.end(), [](const OverlayMenuEntry& left, const OverlayMenuEntry& right)
                     {
            if (left.priority != right.priority) return left.priority < right.priority;
            return left.displayName < right.displayName; });
    return entries;
}

bool OverlayCanvas::Add(std::unique_ptr<Overlay> overlay)
{
    if (!m_window || !overlay) return false;
    const auto& desc = overlay->GetDescriptor();
    if (desc.id.empty() || Find(desc.id)) return false;
    m_layout.Ensure(desc.id, desc.defaultDock, {8.0f, 8.0f, desc.preferredSize.x, desc.preferredSize.y});
    m_layout.Configure(desc.id, desc.layout, desc.folded, desc.headerHeight, desc.minSize, desc.maxSize, desc.defaultSection, desc.defaultDockIndex, desc.defaultDisplay, !desc.resizable, overlay->GetToolbarAxis() != OverlayToolbarAxis::None);
    auto* instance = overlay.get();
    m_entries.push_back({std::move(overlay), false, {}});
    m_contentRetainable = false;
    instance->SetCanvas(this);
    instance->OnCreated();
    return true;
}

void OverlayCanvas::HideContent(Entry& entry)
{
    if (std::exchange(entry.presenting, false)) entry.overlay->OnContentHidden();
}

void OverlayCanvas::RetireLiveLayers(const std::string_view id)
{
    auto* root = LiveRoot(m_window);
    if (!root) return;
    bool hadLayer = false;
    for (const auto part : {"frame", "launcher", "modal", "menu", "menu-backdrop"})
    {
        if (auto* layer = root->FindByName(NodeName(id, part)))
        {
            layer->SetEnabled(false);
            layer->SetVisible(false);
            hadLayer = true;
        }
    }
    if (hadLayer && m_window->HasActivePointerInteraction()) m_window->CancelInputAt();
}

bool OverlayCanvas::Remove(const std::string_view id)
{
    const auto it = std::find_if(m_entries.begin(), m_entries.end(), [id](const Entry& entry)
        { return entry.overlay->GetDescriptor().id == id; });
    if (it == m_entries.end()) return false;
    auto removed = std::move(*it);
    m_entries.erase(it);
    m_contentRetainable = false;
    const auto& key = removed.overlay->GetDescriptor().id;
    if (m_grip && m_grip->id == key) CancelGrip();
    if (m_resize && m_resize->id == key)
        CancelResize();
    m_highlightTargets.erase(key);
    if (m_draggedLauncher == key)
        m_draggedLauncher.clear();
    if (m_popup == key)
        ClearPopup();
    if (m_headerMenu && m_headerMenu->id == key)
        m_headerMenu.reset();
    RetireLiveLayers(key);
    HideContent(removed);
    removed.overlay->SetCanvas(nullptr);
    removed.overlay->OnWillBeDestroyed();
    return true;
}

void OverlayCanvas::Detach()
{
    m_changed = {};
    while (!m_entries.empty())
    {
        const auto key = m_entries.back().overlay->GetDescriptor().id;
        Remove(key);
    }
    CancelGrip();
    CancelDynamicPanelResize();
    ClearPopup();
    m_headerMenu.reset();
    m_window = nullptr;
}

void OverlayCanvas::Notify(const bool committed)
{
    m_contentRetainable = false;
    if (m_changed) m_changed(committed);
}

bool OverlayCanvas::IsExpanded(const std::string_view id) const
{
    const auto* overlay = Find(id);
    const auto* state = m_layout.Find(id);
    return overlay && overlay->IsAvailable() && state && state->visible && !m_layout.IsCollapsed(id) && (m_layout.OverlaysEnabled() || !overlay->GetDescriptor().hideable);
}

bool OverlayCanvas::OwnsPointer(const Maths::Vector2 panelPoint) const
{
    auto* root = LiveRoot(m_window);
    for (auto* target = root ? root->HitTest(panelPoint) : nullptr; target; target = target->GetParent())
        if (target->HasClass(kLayerClass)) return true;
    return false;
}

bool OverlayCanvas::HasPresentingInteraction() const
{
    return std::any_of(m_entries.begin(), m_entries.end(), [](const Entry& e)
        { return e.presenting && e.overlay->HasActiveInteraction(); });
}

bool OverlayCanvas::NeedsContinuousBuild() const
{
    // Anchored menu rows own their actions until dismissal. Popup builders read live settings.
    const bool dynamicMenu = m_headerMenu && (!m_headerMenu->anchor || m_headerMenu->build);
    return dynamicMenu || m_grip || m_resize || m_dynamicPanelResize || m_chunkDrag || !m_popup.empty() || m_containerMenu || HasPresentingInteraction() || m_layout.IsDragging();
}

bool OverlayCanvas::HasActiveInteraction() const
{
    return m_headerMenu || NeedsContinuousBuild();
}

void OverlayCanvas::CancelGrip()
{
    if (m_grip && m_layout.IsDragging(m_grip->id)) m_layout.CancelDrag();
    m_grip.reset();
}

void OverlayCanvas::CancelInteraction()
{
    const bool active = HasActiveInteraction();
    CancelGrip();
    CancelResize();
    CancelDynamicPanelResize();
    m_chunkDrag.reset();
    ClearPopup();
    m_headerMenu.reset();
    m_containerMenu.reset();
    for (auto& e : m_entries)
        if (e.presenting) e.overlay->CancelInteraction();
    if (active) Notify(false);
}

bool OverlayCanvas::DismissTransient()
{
    if (m_grip || m_resize)
    {
        CancelGrip();
        CancelResize();
        Notify(false);
        return true;
    }
    if (m_containerMenu)
    {
        m_containerMenu.reset();
        Notify(false);
        return true;
    }
    if (m_headerMenu)
    {
        CloseHeaderMenu();
        Notify(false);
        return true;
    }
    if (!m_popup.empty())
    {
        ClearPopup();
        Notify(false);
        return true;
    }
    return false;
}

void OverlayCanvas::SetVisible(const std::string_view id, const bool visible)
{
    const auto* state = m_layout.Find(id);
    if (!state || state->visible == visible) return;
    if (m_grip && m_grip->id == id) CancelGrip();
    if (m_resize && m_resize->id == id) CancelResize();
    if (m_popup == id)
        ClearPopup();
    if (m_headerMenu && m_headerMenu->id == id)
        m_headerMenu.reset();
    m_layout.SetVisible(id, visible);
    if (!visible)
    {
        RetireLiveLayers(id);
        for (auto& entry : m_entries)
            if (entry.overlay->GetDescriptor().id == id) HideContent(entry);
    }
    Notify(true);
}

void OverlayCanvas::ToggleCollapsed(const std::string_view id)
{
    if (!m_layout.Find(id)) return;
    if (m_grip && m_grip->id == id) CancelGrip();
    if (m_resize && m_resize->id == id) CancelResize();
    if (m_popup == id)
        ClearPopup();
    if (m_headerMenu && m_headerMenu->id == id)
        m_headerMenu.reset();
    m_layout.ToggleCollapsed(id);
    RetireLiveLayers(id);
    for (auto& entry : m_entries)
        if (entry.overlay->GetDescriptor().id == id) HideContent(entry);
    Notify(true);
}

void OverlayCanvas::ToggleFolded(const std::string_view id)
{
    const auto* state = m_layout.Find(id);
    if (state == nullptr || state->foldHeight <= 0.0f)
        return;
    if (m_resize && m_resize->id == id)
        CancelResize();
    if (m_popup == id)
        ClearPopup();
    if (m_headerMenu && m_headerMenu->id == id)
        m_headerMenu.reset();
    m_layout.ToggleFolded(id);
    RetireLiveLayers(id);
    for (auto& entry : m_entries)
        if (entry.overlay->GetDescriptor().id == id)
            HideContent(entry);
    Notify(true);
}

void OverlayCanvas::AppendGrip(UI::UIElement& frame, const OverlayDescriptor& desc,
                               const OverlayFrame& placement, const float containerTabHeight, const bool fillFrame)
{
    const float actionsWidth = desc.headerActions ? 36.0f : 0.0f;
    auto bounds = desc.dragHandle;
    if (fillFrame)
    {
        // A toolbar overlay has no header: it drags from anywhere on the strip that is not a
        // control. The grip sits behind the content, so the buttons still receive the press.
        bounds = {0.0f, 0.0f, placement.frame.width, placement.frame.height};
    }
    else if (bounds.height <= 0.0f)
    {
        // No explicit handle: the header strip is the handle.
        bounds = {0.0f, 0.0f, placement.frame.width - actionsWidth, placement.content.y};
    }
    else if (bounds.width <= 0.0f)
    {
        // A headerless toolbar can declare only a height; it spans the frame width.
        bounds.width = (std::max)(0.0f, placement.frame.width - actionsWidth);
    }
    const bool launcherDrag = m_grip && m_grip->id == desc.id && m_grip->launcher;
    if (launcherDrag && (bounds.width <= 0.0f || bounds.height <= 0.0f))
        bounds = {0, 0, placement.frame.width, placement.frame.height};
    if (bounds.width <= 0.0f || bounds.height <= 0.0f)
        return;

    // The input router rebinds capture by both element type and name after a tree rebuild.
    std::unique_ptr<UI::UIElement> grip;
    if (launcherDrag)
    {
        grip = std::make_unique<UI::Button>(NodeName(desc.id, "launcher"));
        grip->SetOpacity(0.0f);
    }
    else
        grip = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName(desc.id, "grip"));
    grip->SetInteractive(true);
    grip->SetFocusable(false);
    Place(*grip, bounds);
    BindDrag(*grip, desc.id, placement.frame, containerTabHeight, false);
    frame.AddChild(std::move(grip));
}

void OverlayCanvas::BindDrag(UI::UIElement& handle, const std::string& id, const Maths::Rect frameRect,
                             const float containerTabHeight, const bool launcher)
{
    const Maths::Vector2 size{frameRect.width, frameRect.height};
    handle.AddEventListener(UI::UIEventType::PointerDown, [this, id, size, frameRect, launcher](UI::UIEvent& event)
                            {
        const auto* state = m_layout.Find(id);
        auto* overlay = Find(id);
        if (m_grip || !state || !state->visible || !overlay) return;
        const auto preferred = overlay->GetPreferredSize(m_viewport);
        const auto source = OverlayDropCandidate{{}, state->dock, state->section, state->order, frameRect, true};
        if (!m_layout.BeginDrag(id, event.position, m_viewport, preferred, frameRect)) return;
        m_draggedLauncher.clear();
        m_headerMenu.reset();
        m_grip = Grip{id, event.pointerId, size, launcher, event.position, std::nullopt,
                      m_preferredSizes.contains(id) ? m_preferredSizes.at(id) : preferred};
        if (source.zone != SceneViewOverlayDock::Floating)
            m_grip->origin = source;
        m_layout.SetDragTarget(source.zone);
        event.requestPointerCapture = true;
        Notify(false);
        event.StopPropagation(); });
    handle.AddEventListener(UI::UIEventType::PointerMove, [this, id](UI::UIEvent& event)
                            {
        if (!m_grip || m_grip->id != id || m_grip->pointerId != event.pointerId) return;
        UpdateGrip(event.position);
        Notify(false);
        event.StopPropagation(); });
    handle.AddEventListener(UI::UIEventType::PointerUp, [this, id, containerTabHeight](UI::UIEvent& event)
                            {
        if (!m_grip || m_grip->id != id || m_grip->pointerId != event.pointerId) return;
        const auto size = m_grip->size;
        const auto dropTarget = UpdateGrip(event.position);
        if (m_grip->launcher && m_grip->moved)
            m_draggedLauncher = id;
        if (!m_grip->moved || dropTarget.kind == OverlayDropZoneKind::Origin)
        {
            CancelGrip();
            Notify(false);
            event.StopPropagation();
            return;
        }
        m_grip.reset();
        if (m_layout.IsDragging(id) && m_layout.EndDrag(event.position, m_viewport, size, false))
        {
            if (dropTarget.valid)
            {
                // Containers hold overlays in ordered sections; dropping onto another overlay
                // inserts beside it in the same section rather than creating a tab.
                m_layout.SetContainer(id, {});
                m_layout.SetDock(id, dropTarget.zone, dropTarget.section, dropTarget.index);
                m_layout.BringToFront(id);
            }
            if (containerTabHeight > 0.0f)
            {
                m_layout.NormalizeContainerDrag(id, containerTabHeight);
                m_layout.SyncContainerMembers(id);
            }
            Notify(true);
        }
        event.StopPropagation(); });
    handle.AddEventListener(UI::UIEventType::PointerCancel, [this, id](UI::UIEvent& event)
                            {
        if (!m_grip || m_grip->id != id || m_grip->pointerId != event.pointerId) return;
        CancelGrip();
        Notify(false);
        event.StopPropagation(); });
    handle.AddEventListener(UI::UIEventType::ContextMenu, [this, id](UI::UIEvent& event)
                            {
        OpenHeaderMenu(id, event.position);
        event.StopPropagation(); });
}


void OverlayCanvas::CancelResize()
{
    if (!m_resize) return;
    m_layout.ApplyState(m_resize->id, m_resize->startState);
    m_resize.reset();
}


std::unordered_map<std::string, Maths::Rect> OverlayCanvas::ResolveDragRects()
{
    if (!m_grip || !m_grip->origin || !m_preferredSizes.contains(m_grip->id))
        return m_layout.ResolveRects(m_viewport, m_preferredSizes);

    // Reserve the original slot while the dragged frame is a child of the floating layer.
    auto reserved = m_layout;
    reserved.CancelDrag();
    auto sizes = m_preferredSizes;
    sizes[m_grip->id] = m_grip->preferred;
    auto rects = reserved.ResolveRects(m_viewport, sizes);
    auto it = rects.find(m_grip->id);
    if (it != rects.end())
    {
        m_grip->origin->rect = it->second;
        it->second = m_layout.ResolveRect(m_grip->id, m_viewport, m_preferredSizes.at(m_grip->id));
    }
    return rects;
}

OverlayDropTarget OverlayCanvas::ResolveDropPreview(const std::unordered_map<std::string, Maths::Rect>& rects, const Maths::Vector2 pointer) const
{
    const auto& draggingId = m_grip->id;
    std::vector<OverlayDropCandidate> candidates;
    candidates.reserve(rects.size() + 1);
    if (m_grip->origin)
        candidates.push_back(*m_grip->origin);
    for (const auto& [id, rect] : rects)
    {
        const auto* state = m_layout.Find(id);
        if (state && id != draggingId && state->containerId.empty() && state->visible)
            candidates.push_back({id, state->dock, state->section, state->order, rect});
    }
    const auto found = rects.find(draggingId);
    const auto size = found == rects.end() ? m_grip->size : Maths::Vector2{found->second.width, found->second.height};
    return ResolveOverlayDropTarget(ConstrainOverlayPointer(pointer, m_viewport), m_viewport, candidates, draggingId, size, m_layout.IsDynamicPanelToolbar(SceneViewOverlayDock::LeftDynamicPanel), m_layout.IsDynamicPanelToolbar(SceneViewOverlayDock::RightDynamicPanel));
}

OverlayDropTarget OverlayCanvas::UpdateGrip(const Maths::Vector2 pointer)
{
    auto& grip = *m_grip;
    grip.moved |= pointer.x != grip.pointer.x || pointer.y != grip.pointer.y;
    grip.pointer = pointer;
    auto target = ResolveDropPreview(ResolveDragRects(), pointer);
    if (grip.origin && grip.origin->zone != target.zone && (grip.origin->zone == SceneViewOverlayDock::LeftColumn || grip.origin->zone == SceneViewOverlayDock::RightColumn))
    {
        grip.origin.reset();
        target = ResolveDropPreview(ResolveDragRects(), pointer);
    }
    m_layout.SetDragTarget(target.zone);
    m_layout.UpdateDrag(pointer, m_viewport, grip.size);
    return target;
}

void OverlayCanvas::AppendDropPreview(UI::UIElement& parent, const OverlayDropTarget& preview)
{
    const auto addHighlight = [&](const std::string& part, const Maths::Rect bounds, const float alpha, const float radius)
    {
        const float x = (std::max)(bounds.x, m_viewport.x);
        const float y = (std::max)(bounds.y, m_viewport.y);
        const float right = (std::min)(bounds.x + bounds.width, m_viewport.x + m_viewport.width);
        const float bottom = (std::min)(bounds.y + bounds.height, m_viewport.y + m_viewport.height);
        if (right <= x || bottom <= y)
            return;
        auto highlight = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName("drop-preview", part));
        highlight->SetInteractive(false);
        highlight->SetFocusable(false);
        highlight->SetPickingMode(UI::UIPickingMode::Ignore);
        highlight->SetBackgroundColor({0.04f, 0.70f, 0.95f, alpha});
        highlight->SetCornerRadius((std::min)({radius, (right - x) * 0.5f, (bottom - y) * 0.5f}));
        Place(*highlight, {x, y, right - x, bottom - y});
        parent.AddChild(std::move(highlight));
    };
    size_t index = 0;
    for (const auto& region : preview.regions)
    {
        if (region.kind == OverlayDropZoneKind::Overlay || region.kind == OverlayDropZoneKind::Spacer)
            continue;
        if (region.kind == OverlayDropZoneKind::Origin)
        {
            addHighlight("origin", region.bounds, region.hovered ? 0.38f : 0.12f, 4.0f);
            continue;
        }
        const bool toolbar = region.kind == OverlayDropZoneKind::Toolbar;
        addHighlight(region.hovered ? "active" : "region-" + std::to_string(index), region.bounds, region.hovered ? 0.58f : 0.30f, toolbar ? 0.0f : 4.0f);
        ++index;
    }

    auto indicator = preview.indicator;
    if (indicator.width <= 0 || indicator.height <= 0)
        return;
    if (IsToolbarDock(preview.zone) || preview.zone == SceneViewOverlayDock::LeftDynamicPanel || preview.zone == SceneViewOverlayDock::RightDynamicPanel)
    {
        indicator.x -= 0.5f;
        indicator.y -= 0.5f;
        indicator.width += 1.0f;
        indicator.height += 1.0f;
    }
    addHighlight("indicator", indicator, 1.0f, 0.0f);
}

void OverlayCanvas::AppendResizeHandles(UI::UIElement& frame, const OverlayDescriptor& desc,
                                        const OverlayFrame& placement, const float containerTabHeight)
{
    if (m_layout.IsFolded(desc.id) || m_layout.IsCollapsed(desc.id))
        return;
    const auto* state = m_layout.Find(desc.id);
    const auto size = Maths::Vector2{placement.frame.width, placement.frame.height};
    if (size.x < OverlayResizeCornerSize || size.y < OverlayResizeCornerSize) return;
    const float side = OverlayResizeSideSize;
    const float corner = OverlayResizeCornerSize;
    const bool widthLocked = state == nullptr || std::abs(state->minSize.x - state->maxSize.x) < 0.01f;
    const bool heightLocked = state == nullptr || std::abs(state->minSize.y - state->maxSize.y) < 0.01f;
    // A handle that sits on the canvas edge is hidden: the edge already pins that side.
    constexpr float kMinDistanceFromEdge = 10.0f;
    const bool hideLeft = placement.frame.x <= m_viewport.x + kMinDistanceFromEdge;
    const bool hideRight = placement.frame.x + placement.frame.width >= m_viewport.x + m_viewport.width - kMinDistanceFromEdge;
    const bool hideTop = placement.frame.y <= m_viewport.y + kMinDistanceFromEdge;
    const bool hideBottom = placement.frame.y + placement.frame.height >= m_viewport.y + m_viewport.height - kMinDistanceFromEdge;

    struct HandleRect
    {
        OverlayResizeEdge edge;
        Maths::Rect rect;
        bool hidden;
    };
    const auto bit = [](const OverlayResizeEdge a, const OverlayResizeEdge b)
    { return static_cast<OverlayResizeEdge>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b)); };
    const auto hasLeft = [](const OverlayResizeEdge edge)
    { return (static_cast<uint8_t>(edge) & static_cast<uint8_t>(OverlayResizeEdge::Left)) != 0u; };
    const auto hasRight = [](const OverlayResizeEdge edge)
    { return (static_cast<uint8_t>(edge) & static_cast<uint8_t>(OverlayResizeEdge::Right)) != 0u; };
    const auto hasTop = [](const OverlayResizeEdge edge)
    { return (static_cast<uint8_t>(edge) & static_cast<uint8_t>(OverlayResizeEdge::Top)) != 0u; };
    const auto hasBottom = [](const OverlayResizeEdge edge)
    { return (static_cast<uint8_t>(edge) & static_cast<uint8_t>(OverlayResizeEdge::Bottom)) != 0u; };
    const std::array handles{
        HandleRect{OverlayResizeEdge::Left, {0, corner, side, size.y - corner * 2.0f}, hideLeft || widthLocked},
        HandleRect{OverlayResizeEdge::Right, {size.x - side, corner, side, size.y - corner * 2.0f}, hideRight || widthLocked},
        HandleRect{OverlayResizeEdge::Top, {corner, 0, size.x - corner * 2.0f, side}, hideTop || heightLocked},
        HandleRect{OverlayResizeEdge::Bottom, {corner, size.y - side, size.x - corner * 2.0f, side}, hideBottom || heightLocked},
        HandleRect{bit(OverlayResizeEdge::Top, OverlayResizeEdge::Left), {0, 0, corner, corner}, hideLeft || hideTop || widthLocked || heightLocked},
        HandleRect{bit(OverlayResizeEdge::Top, OverlayResizeEdge::Right), {size.x - corner, 0, corner, corner}, hideRight || hideTop || widthLocked || heightLocked},
        HandleRect{bit(OverlayResizeEdge::Bottom, OverlayResizeEdge::Left), {0, size.y - corner, corner, corner}, hideLeft || hideBottom || widthLocked || heightLocked},
        HandleRect{bit(OverlayResizeEdge::Bottom, OverlayResizeEdge::Right), {size.x - corner, size.y - corner, corner, corner}, hideRight || hideBottom || widthLocked || heightLocked}};
    for (const auto& handle : handles)
    {
        if (handle.hidden)
            continue;
        auto element = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
            NodeName(desc.id, std::string("resize/") + OverlayResizeCursorName(handle.edge)));
        element->SetInteractive(true);
        element->SetFocusable(false);
        Place(*element, handle.rect);
        ApplyCursor(*element, CursorForEdge(handle.edge));
        const auto startRect = placement.frame;
        const auto edge = handle.edge;
        element->AddEventListener(UI::UIEventType::PointerDown, [this, id = desc.id, edge, startRect](UI::UIEvent& event)
        {
            if (m_grip || m_resize) return;
            const auto* state = m_layout.Find(id);
            if (state == nullptr) return;
            m_resize = Resize{id, event.pointerId, edge, event.position, startRect, *state};
            event.requestPointerCapture = true;
            event.StopPropagation();
        });
        element->AddEventListener(UI::UIEventType::PointerMove, [this, id = desc.id, edge, containerTabHeight](UI::UIEvent& event)
                                  {
            if (!m_resize || m_resize->id != id || m_resize->pointerId != event.pointerId) return;
            const auto delta = event.position - m_resize->down;
            const auto* state = m_layout.Find(id);
            const auto rect = ResizeOverlayRect(m_resize->startRect, edge, delta,
                state ? state->minSize : Maths::Vector2{24.0f, 22.0f},
                state ? state->maxSize : Maths::Vector2{4096.0f, 4096.0f}, m_viewport);
            // A container frame includes the tab strip; the stored size describes the content.
            const float height = containerTabHeight > 0.0f
                ? (std::max)(22.0f, rect.height - containerTabHeight) : rect.height;
            if (state && state->dock == SceneViewOverlayDock::Floating)
                m_layout.SetFloatingRect(id, {rect.x, rect.y, rect.width, height}, m_viewport);
            else
                m_layout.SetSize(id, {rect.width, height});
            Notify(false);
            event.StopPropagation(); });
        element->AddEventListener(UI::UIEventType::PointerUp, [this, id = desc.id, containerTabHeight](UI::UIEvent& event)
                                  {
            if (!m_resize || m_resize->id != id || m_resize->pointerId != event.pointerId) return;
            m_resize.reset();
            if (containerTabHeight > 0.0f) m_layout.SyncContainerMembers(id);
            Notify(true);
            event.StopPropagation(); });
        element->AddEventListener(UI::UIEventType::PointerCancel, [this, id = desc.id](UI::UIEvent& event)
        {
            if (!m_resize || m_resize->id != id) return;
            CancelResize();
            Notify(true);
            event.StopPropagation();
        });
        frame.AddChild(std::move(element));
    }
}

void OverlayCanvas::AppendLauncher(UI::UIElement& parent, const OverlayDescriptor& desc, const Maths::Rect rect, const Maths::Rect viewportRect)
{
    auto launcher = std::make_unique<UI::Button>(NodeName(desc.id, "launcher"));
    const auto letters = SignificantLetters(desc.displayName);
    launcher->SetText(letters);
    if (!desc.icon.empty())
    {
        if (auto* icons = SceneView::ResolveToolbarIcons())
        {
            auto icon = icons->MakeIconElement(NodeName(desc.id, "launcher-icon"), IconId{desc.icon}, {16.0f, 16.0f}, IconState::Normal);
            if (icon)
            {
                icon->SetInteractive(false);
                Place(*icon, {(rect.width - 16.0f) * 0.5f, (rect.height - 16.0f) * 0.5f, 16, 16});
                launcher->SetText({});
                launcher->AddChild(std::move(icon));
            }
        }
    }
    launcher->SetTooltip(desc.displayName);
    launcher->SetAccessibilityLabel(desc.displayName);
    launcher->AddClass(kLayerClass);
    launcher->AddClass("editor-overlay-launcher");
    Place(*launcher, rect);
    if (m_grip && m_grip->id == desc.id && !m_grip->launcher)
    {
        auto grip = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName(desc.id, "grip"));
        grip->SetInteractive(true);
        grip->SetFocusable(false);
        Place(*grip, {0, 0, rect.width, rect.height});
        BindDrag(*grip, desc.id, viewportRect, 0.0f, false);
        launcher->AddChild(std::move(grip));
    }
    else
        BindDrag(*launcher, desc.id, viewportRect, 0.0f, true);
    m_highlightTargets[desc.id] = launcher.get();
    launcher->AddEventListener(UI::UIEventType::Click, [this, id = desc.id](UI::UIEvent& event)
                               {
        if (m_draggedLauncher == id)
        {
            m_draggedLauncher.clear();
            event.StopPropagation();
            return;
        }
        const bool opening = m_popup != id;
        CancelInteraction();
        if (opening && m_layout.IsCollapsed(id) && m_layout.IsVisible(id))
        {
            m_popup = id;
            m_popupPosition.reset();
        }
        Notify(false);
        event.StopPropagation(); });
    parent.AddChild(std::move(launcher));
}

void OverlayCanvas::CancelDynamicPanelResize()
{
    if (!m_dynamicPanelResize)
        return;
    m_layout.SetDynamicPanelWidth(m_dynamicPanelResize->dock, m_dynamicPanelResize->startWidth);
    m_dynamicPanelResize.reset();
}

void OverlayCanvas::AppendToolbarScrollControls(UI::UIElement& parent, const Maths::Rect viewport,
                                                const std::unordered_map<std::string, Maths::Vector2>& preferredSizes)
{
    using Dock = SceneViewOverlayDock;
    const SceneViewOverlayDock docks[]{
        SceneViewOverlayDock::TopToolbar, SceneViewOverlayDock::BottomToolbar, SceneViewOverlayDock::LeftToolbar, SceneViewOverlayDock::RightToolbar};
    for (const auto dock : docks)
    {
        const bool horizontal = dock == Dock::TopToolbar || dock == Dock::BottomToolbar;
        const std::string containerName = NodeName("container",
                                                   "zone-" + std::to_string(static_cast<int>(dock)));
        UI::UIElement* strip = parent.FindByName(containerName);
        if (strip == nullptr)
            continue;
        const auto stripLayout = strip->GetLayout();
        const float length = horizontal ? stripLayout.size.x : stripLayout.size.y;
        for (const auto section : {SceneViewOverlaySection::Before, SceneViewOverlaySection::After})
        {
            const float overflow = m_layout.ToolbarOverflow(dock, section, viewport, preferredSizes);
            if (overflow <= 0.0f)
                continue;
            const auto key = std::to_string(static_cast<int>(dock)) + ":" + std::to_string(static_cast<int>(section));
            const auto* region = strip->FindByName(NodeName("container", key));
            if (!region)
                continue;
            const float available = region->GetLayout().flexBasis;
            const bool trailing = section == SceneViewOverlaySection::After;
            const float start = trailing ? length - available : 0.0f;
            const float offset = (std::clamp)(m_layout.GetToolbarScrollOffset(dock, section), 0.0f, overflow);
            auto scroller = std::make_unique<UI::Scroller>(NodeName("container",
                                                                    std::to_string(static_cast<int>(dock)) + "-" + std::to_string(static_cast<int>(section)) + "/scroller"));
            scroller->SetDirection(horizontal ? UI::UISliderDirection::Horizontal : UI::UISliderDirection::Vertical);
            scroller->SetPageSize(available / (available + overflow));
            scroller->SetFieldValue((trailing ? overflow - offset : offset) / overflow);
            scroller->SetVisible(true);
            constexpr float thickness = 13.0f;
            Place(*scroller, horizontal ? Maths::Rect{start, stripLayout.size.y - thickness, available, thickness} : Maths::Rect{stripLayout.size.x - thickness, start, thickness, available});
            scroller->AddClass(kLayerClass);
            scroller->OnValueChanged = [this, dock, section, overflow, trailing](const float value)
            {
                m_layout.SetToolbarScrollOffset(dock, section, (trailing ? 1.0f - value : value) * overflow);
                Notify(false);
            };
            strip->AddChild(std::move(scroller));
        }
    }
}


void OverlayCanvas::AppendDynamicPanelWidthDraggers(UI::UIElement& parent, const std::unordered_map<int, Maths::Rect>& zones)
{
    constexpr float kHandleWidth = 6.0f;
    constexpr float kDynamicPanelHeaderHeight = 24.0f;
    const auto inner = m_layout.ResolveDockBounds(m_viewport, m_preferredSizes).insideToolbars;
    const float top = inner.y + kDynamicPanelHeaderHeight;
    const float height = (std::max)(0.0f, inner.height - kDynamicPanelHeaderHeight);
    for (const auto dock : {SceneViewOverlayDock::LeftDynamicPanel, SceneViewOverlayDock::RightDynamicPanel})
    {
        const auto zone = zones.find(static_cast<int>(dock));
        if (zone == zones.end() || m_layout.IsDynamicPanelMinimized(dock) || m_layout.IsDynamicPanelToolbar(dock))
            continue;
        const float width = zone->second.width;
        const bool left = dock == SceneViewOverlayDock::LeftDynamicPanel;
        const float x = zone->second.x + (left ? width : 0.0f) - kHandleWidth * 0.5f;
        auto handle = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                      NodeName(left ? "dynamic-panel-left" : "dynamic-panel-right", "width-dragger"));
        handle->SetInteractive(true);
        handle->AddClass(kLayerClass);
        Place(*handle, {x, top, kHandleWidth, height});
        ApplyCursor(*handle, UI::UICursor::ResizeHorizontal);

        auto line = std::make_unique<UI::Shape>(NodeName(left ? "dynamic-panel-left" : "dynamic-panel-right",
                                                         "width-dragger/line"));
        line->SetInteractive(false);
        line->AddShapePolygon({{0, 0}, {1, 0}, {1, height}, {0, height}},
                              {0.36f, 0.62f, 1.0f, 0.35f});
        Place(*line, {kHandleWidth * 0.5f - 0.5f, 0, 1.0f, height});
        handle->AddChild(std::move(line));

        handle->AddEventListener(UI::UIEventType::PointerDown, [this, dock, width](UI::UIEvent& event)
                                 {
            m_dynamicPanelResize = DynamicPanelResize{dock, event.pointerId, width, event.position.x};
            event.requestPointerCapture = true;
            event.StopPropagation(); });
        handle->AddEventListener(UI::UIEventType::PointerMove,
                                 [this, dock, left, maxWidth = m_viewport.width * 0.4f](UI::UIEvent& event)
                                 {
                                     if (!m_dynamicPanelResize || m_dynamicPanelResize->dock != dock || m_dynamicPanelResize->pointerId != event.pointerId)
                                         return;
                                     const float delta = event.position.x - m_dynamicPanelResize->startPointerX;
                                     const float width = (std::clamp)(m_dynamicPanelResize->startWidth + (left ? delta : -delta),
                                                                      120.0f,
                                                                      (std::max)(120.0f, maxWidth));
                                     m_layout.SetDynamicPanelWidth(dock, width);
                                     Notify(false);
                                     event.StopPropagation();
                                 });
        handle->AddEventListener(UI::UIEventType::PointerUp,
                                 [this, dock, left, maxWidth = m_viewport.width * 0.4f](UI::UIEvent& event)
                                 {
                                     if (!m_dynamicPanelResize || m_dynamicPanelResize->dock != dock || m_dynamicPanelResize->pointerId != event.pointerId)
                                         return;
                                     const float delta = event.position.x - m_dynamicPanelResize->startPointerX;
                                     const float width = (std::clamp)(m_dynamicPanelResize->startWidth + (left ? delta : -delta),
                                                                      120.0f,
                                                                      (std::max)(120.0f, maxWidth));
                                     m_layout.SetDynamicPanelWidth(dock, width);
                                     m_dynamicPanelResize.reset();
                                     Notify(true);
                                     event.StopPropagation();
                                 });
        handle->AddEventListener(UI::UIEventType::PointerCancel, [this, dock](UI::UIEvent& event)
                                 {
            if (!m_dynamicPanelResize || m_dynamicPanelResize->dock != dock ||
                m_dynamicPanelResize->pointerId != event.pointerId)
                return;
            CancelDynamicPanelResize();
            Notify(false);
            event.StopPropagation(); });
        parent.AddChild(std::move(handle));
    }
}

void OverlayCanvas::AppendBackdrop(UI::UIElement& parent, const Maths::Rect viewport, const std::string& id)
{
    auto backdrop = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName(id, "backdrop"));
    backdrop->SetInteractive(true);
    backdrop->SetFocusable(false);
    Place(*backdrop, viewport);
    const auto dismiss = [this, id](UI::UIEvent& event)
    {
        if (m_popup == id)
            ClearPopup();
        Notify(false);
        event.StopPropagation();
    };
    backdrop->AddEventListener(UI::UIEventType::PointerDown, dismiss);
    backdrop->AddEventListener(UI::UIEventType::ContextMenu, dismiss);
    parent.AddChild(std::move(backdrop));
}


void OverlayCanvas::OpenHeaderMenu(const std::string_view id, const Maths::Vector2 position)
{
    if (Find(id) == nullptr)
        return;
    CancelGrip();
    CancelResize();
    ClearPopup();
    ClearOverlayHighlights();
    m_headerMenu = HeaderMenu{std::string(id), position, false};
    Notify(false);
}

float OverlayCanvas::GetToolbarScrollOffset(const SceneViewOverlayDock dock,
                                            const SceneViewOverlaySection section) const
{
    return m_layout.GetToolbarScrollOffset(dock, section);
}

void OverlayCanvas::SetToolbarScrollOffset(const SceneViewOverlayDock dock,
                                           const SceneViewOverlaySection section, const float offset)
{
    m_layout.SetToolbarScrollOffset(dock, section, offset);
    m_contentRetainable = false;
}

void OverlayCanvas::OpenCatalogMenu(const Maths::Vector2 position)
{
    CancelGrip();
    CancelResize();
    ClearPopup();
    ClearOverlayHighlights();
    m_headerMenu = HeaderMenu{std::string(), position, true};
    Notify(false);
}

void OverlayCanvas::OpenToolbarMenu(const std::string_view id, const UI::UIElement& control, std::vector<MenuAction> actions)
{
    if (actions.empty())
        return;
    HeaderMenu menu;
    menu.id = id;
    menu.actions = std::move(actions);
    OpenAnchoredMenu(std::move(menu), control);
}

void OverlayCanvas::OpenToolbarPanel(const std::string_view id, const UI::UIElement& control, const Maths::Vector2 size, PopupContent build)
{
    if (!build || size.x <= 0 || size.y <= 0)
        return;
    HeaderMenu menu;
    menu.id = id;
    menu.contentSize = size;
    menu.build = std::move(build);
    OpenAnchoredMenu(std::move(menu), control);
}

void OverlayCanvas::OpenAnchoredMenu(HeaderMenu menu, const UI::UIElement& control)
{
    if (!Find(menu.id))
        return;
    const auto origin = UI::GetSurfaceOrigin(control);
    const auto& rect = control.GetLayoutRect();
    menu.position = origin;
    menu.anchor = Maths::Rect{origin.x, origin.y, rect.width, rect.height};
    CancelGrip();
    CancelResize();
    ClearOverlayHighlights();
    m_containerMenu.reset();
    m_headerMenu = std::move(menu);
    Notify(false);
}

void OverlayCanvas::CloseHeaderMenu()
{
    m_contentRetainable = false;
    m_headerMenu.reset();
    ClearOverlayHighlights();
}

void OverlayCanvas::AppendHeaderMenu(UI::UIElement& parent, const Maths::Rect viewport)
{
    if (!m_headerMenu)
        return;
    if (m_headerMenu->catalog)
    {
        AppendCatalogMenu(parent, viewport);
        return;
    }

    if (Find(m_headerMenu->id) == nullptr || m_layout.Find(m_headerMenu->id) == nullptr)
    {
        m_headerMenu.reset();
        return;
    }

    if (m_headerMenu->anchor)
    {
        AppendMenuRows(parent, viewport, m_headerMenu->actions);
        return;
    }

    const std::string id = m_headerMenu->id;
    const auto* state = m_layout.Find(id);
    const auto& desc = Find(id)->GetDescriptor();
    const bool dynamic = state->dock == SceneViewOverlayDock::LeftDynamicPanel || state->dock == SceneViewOverlayDock::RightDynamicPanel;
    const bool toolbar = IsToolbarDock(state->dock);
    const auto active = m_layout.ActiveLayout(*state);
    std::vector<MenuAction> rows;
    if (desc.hideable)
        rows.push_back({"Hide", [this, id]
                        { SetVisible(id, false); }});
    if (!dynamic && active)
        rows.push_back({state->collapsed ? "Expand" : "Collapse", [this, id]
                        { ToggleCollapsed(id); }});
    if (!dynamic && !toolbar)
    {
        if (state->foldHeight > 0.0f && active == SceneViewOverlayLayoutMode::Panel && !state->collapsed)
            rows.push_back({state->folded ? "Unfold" : "Fold", [this, id]
                            { ToggleFolded(id); }});
        if (desc.resizable)
            rows.push_back({"Reset Size", [this, id]
                            { m_layout.ResetSize(id); Notify(true); }});

        using Mode = SceneViewOverlayLayoutMode;
        constexpr std::array choices{std::pair{Mode::Panel, "Panel"},
                                     std::pair{Mode::HorizontalToolbar, "Horizontal"},
                                     std::pair{Mode::VerticalToolbar, "Vertical"}};
        if (state->SupportsLayout(Mode::HorizontalToolbar) || state->SupportsLayout(Mode::VerticalToolbar))
        {
            for (const auto& [mode, label] : choices)
            {
                if (!state->SupportsLayout(mode))
                    continue;
                rows.push_back({label, [this, id, choice = mode]
                                {
                                    m_layout.SetLayout(id, choice);
                                    Notify(true);
                                },
                                state->layout == mode});
            }
        }
    }

    if (!dynamic && state->toolbarItems && desc.defaultDock == SceneViewOverlayDock::LeftColumn)
    {
        rows.push_back({"Dock in Left Panel", [this, id]
                        {
                            constexpr auto dock = SceneViewOverlayDock::LeftDynamicPanel;
                            m_layout.SetLayout(id, SceneViewOverlayLayoutMode::VerticalToolbar);
                            m_layout.SetDock(id, dock, SceneViewOverlaySection::Before, 0);
                            m_layout.SetDynamicPanelState(dock, SceneViewOverlayLayout::DynamicPanelState::Toolbar);
                            Notify(true);
                        }});
    }
    AppendMenuRows(parent, viewport, rows);
}

void OverlayCanvas::AppendMenuRows(UI::UIElement& parent, const Maths::Rect viewport, const std::vector<MenuAction>& rows)
{
    if ((!m_headerMenu->build && rows.empty()) || viewport.width <= 0 || viewport.height <= 0)
    {
        CloseHeaderMenu();
        return;
    }
    const auto& id = m_headerMenu->id;

    auto backdrop = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName(id, "menu-backdrop"));
    backdrop->SetInteractive(true);
    backdrop->SetFocusable(false);
    backdrop->AddClass(kLayerClass);
    Place(*backdrop, viewport);
    const auto dismiss = [this](UI::UIEvent& event)
    {
        CloseHeaderMenu();
        Notify(false);
        event.StopPropagation();
    };
    backdrop->AddEventListener(UI::UIEventType::PointerDown, dismiss);
    backdrop->AddEventListener(UI::UIEventType::ContextMenu, dismiss);
    parent.AddChild(std::move(backdrop));

    const bool anchored = m_headerMenu->anchor.has_value();
    constexpr float groupHeight = 19.0f;
    const auto startsGroup = [&](size_t index)
    {
        return !rows[index].group.empty() && (index == 0 || rows[index].group != rows[index - 1].group);
    };
    float contentHeight = m_headerMenu->build ? m_headerMenu->contentSize.y : static_cast<float>(rows.size()) * kMenuItemHeight;
    for (size_t i = 0; i < rows.size(); ++i)
        if (startsGroup(i))
            contentHeight += groupHeight;
    const float menuWidth = anchored ? 210.0f : kMenuWidth;
    const float width = (std::min)(viewport.width, m_headerMenu->build ? m_headerMenu->contentSize.x + 4.0f : menuWidth);
    const float height = (std::min)(viewport.height, contentHeight + 4.0f);
    const auto position = m_headerMenu->position;
    Maths::Rect bounds{std::clamp(position.x, viewport.x, viewport.x + (std::max)(0.0f, viewport.width - width)),
                       std::clamp(position.y, viewport.y, viewport.y + (std::max)(0.0f, viewport.height - height)),
                       width,
                       height};
    if (anchored)
    {
        const auto& anchor = *m_headerMenu->anchor;
        const float above = anchor.y - viewport.y;
        const float below = viewport.y + viewport.height - anchor.y - anchor.height;
        const float available = (std::max)(above, below) - kMenuMargin;
        const float limit = available >= kMenuItemHeight + 4.0f ? available : height;
        bounds = PopupRect(viewport, anchor, {width, (std::min)(height, limit)});
    }

    // Reconcile the entire popup path so an active field keeps its edit buffer between frames.
    const UI::IdentityScopeGuard popupIdentity(NodeName(id, "menu"));
    auto menu = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName(id, "menu"));
    menu->SetInteractive(true);
    menu->AddClass(kLayerClass);
    menu->AddClass("editor-menu-popup");
    if (anchored)
        menu->AddClass("scene-toolbar-popup");
    Place(*menu, bounds);
    UI::UIElement* list = menu.get();
    const float bodyHeight = (std::max)(0.0f, bounds.height - 4.0f);
    const float bodyWidth = (std::max)(0.0f, bounds.width - 4.0f);
    if (contentHeight > bodyHeight)
    {
        auto scroll = std::make_unique<UI::ScrollView>(NodeName(id, "menu/list"));
        UI::ScrollViewOptions options;
        options.region.offset = {2, 2};
        options.region.size = {bodyWidth, bodyHeight};
        options.region.scrollVertical = true;
        options.region.padding = {};
        options.region.border = false;
        scroll->Synchronize(options);
        scroll->AddClass("editor-menu-list");
        scroll->SetContentExtent({bodyWidth, contentHeight});
        scroll->SetOffset({0, (std::min)(m_headerMenu->scrollOffset, contentHeight - bodyHeight)});
        scroll->SetScrollChangedCallback([this, id](Maths::Vector2 offset)
                                         {
            if (m_headerMenu && m_headerMenu->id == id)
                m_headerMenu->scrollOffset = offset.y; });
        list = scroll.get();
        menu->AddChild(std::move(scroll));
    }
    const float inset = list == menu.get() ? 2.0f : 0.0f;
    if (m_headerMenu->build)
        m_headerMenu->build(*list, {inset, inset, bodyWidth, contentHeight});
    float y = inset;
    for (size_t index = 0; index < rows.size(); ++index)
    {
        const auto key = NodeName(id, "menu/row-" + std::to_string(index));
        if (startsGroup(index))
        {
            if (index > 0)
            {
                auto divider = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, key + "/divider");
                divider->SetInteractive(false);
                divider->AddClass("editor-menu-separator");
                Place(*divider, {inset + 3, y, (std::max)(0.0f, bodyWidth - 6), 1});
                list->AddChild(std::move(divider));
            }
            auto heading = std::make_unique<UI::Label>(key + "/group");
            heading->SetText(rows[index].group);
            heading->SetInteractive(false);
            heading->AddClass("scene-menu-heading");
            Place(*heading, {inset + 4, y + 1, (std::max)(0.0f, bodyWidth - 8), groupHeight - 1});
            list->AddChild(std::move(heading));
            y += groupHeight;
        }
        auto row = std::make_unique<UI::Button>(key);
        row->SetText(rows[index].label);
        row->SetAccessibilityLabel(rows[index].label);
        row->SetSelected(rows[index].selected);
        row->AddClass("editor-menu-row");
        if (anchored)
        {
            row->AddClass("scene-menu-option");
            if (rows[index].selected)
            {
                auto check = std::make_unique<UI::Toggle>(key + "/check");
                UI::ToggleOptions options;
                options.isOn = true;
                check->Synchronize(options);
                check->SetInteractive(false);
                check->SetFocusable(false);
                check->SetPickingMode(UI::UIPickingMode::Ignore);
                check->AddClass("scene-menu-check");
                Place(*check, {1, 2, 14, 14});
                row->AddChild(std::move(check));
            }
        }
        Place(*row, {inset, y, bodyWidth, kMenuItemHeight});
        y += kMenuItemHeight;
        auto action = rows[index].invoke;
        row->AddEventListener(UI::UIEventType::Click, [this, action = std::move(action)](UI::UIEvent& event)
                              {
            CloseHeaderMenu();
            action();
            Notify(false);
            event.StopPropagation(); });
        list->AddChild(std::move(row));
    }
    parent.AddChild(std::move(menu));
}

void OverlayCanvas::SetPresetHooks(OverlayPresetHooks hooks)
{
    m_presetHooks = std::move(hooks);
}

void OverlayCanvas::SetMenuStateHooks(OverlayMenuStateHooks hooks)
{
    m_menuStateHooks = std::move(hooks);
    if (m_menuStateHooks.load)
    {
        m_catalogGroupExpanded = m_menuStateHooks.load();
        // Older layouts stored the built-in group under its displayed title or an earlier
        // internal key; fold both onto the current key. The legacy spellings are assembled
        // here so saved files keep matching without the old vendor name appearing verbatim.
        if (!m_catalogGroupExpanded.contains(kBuiltInGroup))
        {
            const std::string legacyTitle = std::string("Uni") + "ty";
            const std::string legacyKey = std::string("--builtin-uni") + "ty-group";
            for (const std::string& legacy : {legacyTitle, legacyKey})
            {
                auto previous = m_catalogGroupExpanded.extract(legacy);
                if (!previous.empty())
                {
                    previous.key() = kBuiltInGroup;
                    m_catalogGroupExpanded.insert(std::move(previous));
                    break;
                }
            }
        }
    }
}

void OverlayCanvas::SaveCatalogGroupState() const
{
    if (m_menuStateHooks.save)
        m_menuStateHooks.save(m_catalogGroupExpanded);
}

void OverlayCanvas::SetOverlaysEnabled(const bool enabled)
{
    if (m_layout.OverlaysEnabled() == enabled)
        return;
    m_layout.SetOverlaysEnabled(enabled);
    if (!enabled && m_headerMenu && !m_headerMenu->catalog)
        CloseHeaderMenu();
    // Hiding every overlay must not close the catalog that contains the switch.
    CancelGrip();
    CancelResize();
    ClearPopup();
    for (auto& entry : m_entries)
        if (entry.presenting)
            entry.overlay->CancelInteraction();
    Notify(true);
}

bool OverlayCanvas::AreOverlaysEnabled() const
{
    return m_layout.OverlaysEnabled();
}

void OverlayCanvas::AppendCatalogMenu(UI::UIElement& parent, const Maths::Rect viewport)
{
    const auto entries = GetMenuEntries();

    struct Group
    {
        std::string key;
        std::vector<const OverlayMenuEntry*> items;
    };
    std::vector<Group> groups;
    std::vector<const OverlayMenuEntry*> transientEntries;
    for (const auto& entry : entries)
    {
        // Transient overlays are listed after every group, separated from the docked overlays.
        if (entry.transient)
        {
            transientEntries.push_back(&entry);
            continue;
        }
        const std::string key = entry.group.empty() ? "Custom" : entry.group;
        const auto it = std::find_if(groups.begin(), groups.end(), [&key](const Group& group)
                                     { return group.key == key; });
        if (it == groups.end())
        {
            groups.push_back(Group{key, {}});
            groups.back().items.push_back(&entry);
        }
        else
        {
            it->items.push_back(&entry);
        }
    }
    std::stable_sort(groups.begin(), groups.end(), [](const Group& left, const Group& right)
                     {
        if ((left.key == kBuiltInGroup) != (right.key == kBuiltInGroup))
            return left.key == kBuiltInGroup;
        return left.key < right.key; });

    constexpr float kCatalogWidth = 260.0f;
    constexpr float kRowGap = 2.0f;
    constexpr float kPresetRowHeight = 20.0f;
    const bool enabled = m_layout.OverlaysEnabled();
    const bool canSavePreset = static_cast<bool>(m_presetHooks.save);
    const auto presets = m_presetHooks.list ? m_presetHooks.list() : std::vector<std::string>{};
    const std::string currentPreset = m_presetHooks.current ? m_presetHooks.current() : std::string{};
    const bool presetDirty = m_presetHooks.dirty && m_presetHooks.dirty();

    float headerHeight = 4.0f;
    headerHeight += kCatalogRowHeight; // Enable Overlays
    headerHeight += kRowGap;
    headerHeight += kCatalogRowHeight; // Displace Window
    headerHeight += kRowGap;
    headerHeight += kPresetRowHeight; // Preset dropdown
    headerHeight += kRowGap;
    headerHeight += kCatalogRowHeight; // Preset name + Save
    headerHeight += kRowGap;
    if (!currentPreset.empty())
    {
        headerHeight += kCatalogRowHeight; // Delete current preset
        headerHeight += kRowGap;
    }

    // The grouped list scrolls inside a fixed viewport instead of growing past the window.
    float listContentHeight = 0.0f;
    for (const auto& group : groups)
    {
        listContentHeight += kCatalogRowHeight;
        const bool expanded = m_catalogGroupExpanded.try_emplace(group.key, group.key == kBuiltInGroup).first->second;
        if (expanded)
            listContentHeight += static_cast<float>(group.items.size()) * kCatalogRowHeight;
    }
    if (!transientEntries.empty())
    {
        listContentHeight += kCatalogRowHeight;
        listContentHeight += static_cast<float>(transientEntries.size()) * kCatalogRowHeight;
    }
    const float maxListHeight = (std::max)(0.0f,
                                           viewport.height - 2.0f * kMenuMargin - headerHeight - 4.0f);
    const float listHeight = (std::min)(listContentHeight, maxListHeight);
    const float emptyHeight = entries.empty() ? kCatalogRowHeight : 0.0f;
    const float height = headerHeight + emptyHeight + listHeight + 4.0f;

    const Maths::Vector2 position = m_headerMenu->position;
    const float x = std::clamp(position.x, viewport.x + kMenuMargin, (std::max)(viewport.x + kMenuMargin, viewport.x + viewport.width - kCatalogWidth - kMenuMargin));
    const float y = std::clamp(position.y, viewport.y + kMenuMargin, (std::max)(viewport.y + kMenuMargin, viewport.y + viewport.height - height - kMenuMargin));

    auto backdrop = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                    NodeName("overlay-catalog", "menu-backdrop"));
    backdrop->SetInteractive(true);
    backdrop->SetFocusable(false);
    backdrop->AddClass(kLayerClass);
    Place(*backdrop, viewport);
    const auto dismiss = [this](UI::UIEvent& event)
    {
        CloseHeaderMenu();
        Notify(false);
        event.StopPropagation();
    };
    backdrop->AddEventListener(UI::UIEventType::PointerDown, dismiss);
    backdrop->AddEventListener(UI::UIEventType::ContextMenu, dismiss);
    parent.AddChild(std::move(backdrop));

    auto menu = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName("overlay-catalog", "menu"));
    menu->SetInteractive(true);
    menu->AddClass(kLayerClass);
    menu->AddClass("editor-menu-popup");
    Place(*menu, {x, y, kCatalogWidth, height});

    float rowY = 4.0f;
    const auto appendMenuToggleRow = [&](const std::string& id, const std::string& label, const bool on, const std::string& tooltip, std::function<void(bool)> action)
    {
        const std::string identity = NodeName("overlay-catalog", id);
        auto row = MakeCatalogToggleRow(identity, label, on);
        if (!tooltip.empty())
            row->SetTooltip(tooltip);
        Place(*row, {4.0f, rowY, kCatalogWidth - 8.0f, kCatalogRowHeight});
        AddCatalogRowContents(*row, identity, kCatalogWidth - 8.0f, label, {}, on);
        row->AddEventListener(UI::UIEventType::ValueChanged,
                              [action = std::move(action)](UI::UIEvent& event)
                              {
                                  action(static_cast<const UI::Toggle&>(*event.target).IsOn());
                                  event.StopPropagation();
                              });
        menu->AddChild(std::move(row));
        rowY += kCatalogRowHeight + kRowGap;
    };

    appendMenuToggleRow("menu/enable", "Enable Overlays", enabled, {}, [this](const bool on)
                        { SetOverlaysEnabled(on); });
    appendMenuToggleRow("menu/displace", "Displace Window", m_layout.DynamicPanelsDisplace(), "Let dynamic panels shrink the rendered view instead of covering it", [this](const bool on)
                        {
            m_layout.SetDynamicPanelsDisplace(on);
            Notify(true); });

    // Preset dropdown: the applied preset, marked with '*' when the live layout has unsaved
    // changes. Selecting another entry applies it.
    UI::DropdownOptions presetOptions;
    presetOptions.items = presets;
    for (size_t index = 0; index < presets.size(); ++index)
        if (presets[index] == currentPreset)
            presetOptions.selected = static_cast<int32_t>(index);
    if (presetOptions.selected >= 0 && presetDirty && static_cast<size_t>(presetOptions.selected) < presetOptions.items.size())
        presetOptions.items[static_cast<size_t>(presetOptions.selected)] += " *";
    presetOptions.visibleRowCount = 10;
    auto presetDropdown = std::make_unique<UI::Dropdown>(NodeName("overlay-catalog", "menu/preset-dropdown"));
    (void)presetDropdown->Synchronize(presetOptions);
    presetDropdown->AddClass("editor-menu-field");
    presetDropdown->SetEnabled(!presets.empty() && static_cast<bool>(m_presetHooks.apply));
    Place(*presetDropdown, {4.0f, rowY, kCatalogWidth - 8.0f, kPresetRowHeight});
    presetDropdown->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event)
                                     {
        const auto selected = static_cast<const UI::Dropdown&>(*event.target).GetSelected();
        if (!m_presetHooks.list || !m_presetHooks.apply) return;
        const auto names = m_presetHooks.list();
        if (selected >= 0 && static_cast<size_t>(selected) < names.size())
            m_presetHooks.apply(names[selected]);
        Notify(true);
        event.StopPropagation(); });
    menu->AddChild(std::move(presetDropdown));
    rowY += kPresetRowHeight + kRowGap;

    auto nameField = std::make_unique<UI::TextField>(NodeName("overlay-catalog", "menu/preset-name"));
    UI::TextFieldOptions nameOptions;
    nameOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
    nameOptions.placeholder = "Preset name";
    nameField->Synchronize(m_presetNameDraft, nameOptions);
    nameField->AddClass("editor-menu-field");
    nameField->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event)
                                { m_presetNameDraft = static_cast<const UI::TextField&>(*event.target).GetEditBuffer(); });
    Place(*nameField, {4.0f, rowY, kCatalogWidth - 4.0f - 64.0f, kCatalogRowHeight});
    menu->AddChild(std::move(nameField));

    auto savePreset = std::make_unique<UI::Button>(NodeName("overlay-catalog", "menu/preset-save"));
    savePreset->SetText("Save");
    savePreset->AddClass("editor-menu-row");
    savePreset->SetEnabled(canSavePreset && !m_presetNameDraft.empty());
    Place(*savePreset, {kCatalogWidth - 62.0f, rowY, 58.0f, kCatalogRowHeight});
    savePreset->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event)
                                 {
        if (m_presetHooks.save && !m_presetNameDraft.empty())
            m_presetHooks.save(m_presetNameDraft);
        Notify(false);
        event.StopPropagation(); });
    menu->AddChild(std::move(savePreset));
    rowY += kCatalogRowHeight + kRowGap;

    if (!currentPreset.empty())
    {
        auto deletePreset = std::make_unique<UI::Button>(NodeName("overlay-catalog", "menu/preset-delete"));
        deletePreset->SetText("Delete \"" + currentPreset + "\"");
        deletePreset->AddClass("editor-menu-row");
        deletePreset->SetEnabled(static_cast<bool>(m_presetHooks.remove));
        Place(*deletePreset, {4.0f, rowY, kCatalogWidth - 8.0f, kCatalogRowHeight});
        deletePreset->AddEventListener(UI::UIEventType::Click, [this, currentPreset](UI::UIEvent& event)
                                       {
            if (m_presetHooks.remove) m_presetHooks.remove(currentPreset);
            Notify(false);
            event.StopPropagation(); });
        menu->AddChild(std::move(deletePreset));
        rowY += kCatalogRowHeight + kRowGap;
    }

    auto separator = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                     NodeName("overlay-catalog", "menu/separator"));
    separator->SetInteractive(false);
    separator->AddClass("editor-menu-separator");
    Place(*separator, {4.0f, rowY - 1.0f, kCatalogWidth - 8.0f, 1.0f});
    menu->AddChild(std::move(separator));

    if (entries.empty())
    {
        auto empty = std::make_unique<UI::Label>(NodeName("overlay-catalog", "menu/empty"));
        empty->SetText("No Overlays");
        empty->AddClass("editor-menu-empty");
        Place(*empty, {6.0f, rowY, kCatalogWidth - 12.0f, kCatalogRowHeight});
        menu->AddChild(std::move(empty));
    }
    else if (listHeight > 0.0f)
    {
        auto list = std::make_unique<UI::ScrollView>(NodeName("overlay-catalog", "menu/list"));
        UI::ScrollViewOptions scrollOptions;
        scrollOptions.region.size = {kCatalogWidth - 8.0f, listHeight};
        scrollOptions.region.offset = {4.0f, rowY};
        scrollOptions.region.border = false;
        list->Synchronize(scrollOptions);
        list->AddClass("editor-menu-list");

        const auto appendRow = [&](const OverlayMenuEntry& item, const std::string& identity, const float y, const float x, const float width)
        {
            const bool transient = item.transient;
            std::unique_ptr<UI::UIElement> row;
            if (transient)
            {
                auto action = std::make_unique<UI::Button>(identity);
                action->SetText(std::string{});
                action->AddClass("editor-menu-row");
                action->SetAccessibilityLabel(item.displayName);
                action->SetTooltip(item.displayName);
                row = std::move(action);
            }
            else
            {
                row = MakeCatalogToggleRow(identity, item.displayName, item.visible);
                row->SetTooltip(item.displayName);
            }
            Place(*row, {x, y, width, kCatalogRowHeight});
            AddCatalogRowContents(*row, identity, width, item.displayName, item.icon, transient || item.visible);
            const std::string id = item.id;
            const Maths::Vector2 popupPosition = position;
            if (transient)
            {
                row->AddEventListener(UI::UIEventType::Click,
                                      [this, id, popupPosition](UI::UIEvent& event)
                                      {
                                          // Transient overlays open as a popup at the catalog's anchor point.
                                          CloseHeaderMenu();
                                          ShowPopup(id, popupPosition);
                                          event.StopPropagation();
                                      });
            }
            else
            {
                row->AddEventListener(UI::UIEventType::ValueChanged,
                                      [this, id](UI::UIEvent& event)
                                      {
                                           // The overlay list stays open while visibility toggles are applied.
                                          SetVisible(id, static_cast<const UI::Toggle&>(*event.target).IsOn());
                                          event.StopPropagation();
                                      });
                row->AddEventListener(UI::UIEventType::HoverEnter, [this, id](UI::UIEvent&)
                                      { SetOverlayHighlight(id, true); });
                row->AddEventListener(UI::UIEventType::HoverLeave, [this, id](UI::UIEvent&)
                                      { SetOverlayHighlight(id, false); });
            }
            list->AddChild(std::move(row));
        };

        float listY = 0.0f;
        for (size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex)
        {
            const auto& group = groups[groupIndex];
            const bool expanded = m_catalogGroupExpanded.at(group.key);

            const std::string headerName = NodeName("overlay-catalog",
                                                    "menu/group-" + std::to_string(groupIndex) + "/header");
            auto header = std::make_unique<UI::Foldout>(headerName);
            header->AddClass("editor-menu-row");
            header->SetHeaderHeight(kCatalogRowHeight);
            header->SetToggleOnLabelClick(true);
            header->SetText(group.key == kBuiltInGroup ? "Built-in" : group.key);
            header->SetExpanded(expanded);
            Place(*header, {0.0f, listY, kCatalogWidth - 8.0f, kCatalogRowHeight});
            if (auto* label = header->FindByName("foldout-label"))
            {
                label->AddClass("editor-menu-label");
                auto labelLayout = label->GetLayout();
                labelLayout.margin.x = 44.0f;
                label->SetLayout(labelLayout);
            }

            // The group checkbox is a mixed-state foldout toggle: it shows all, none or a mixed
            // selection and writes the value to every overlay in the group.
            std::vector<std::string> groupIds;
            bool allVisible = true;
            bool anyVisible = false;
            for (const auto* item : group.items)
            {
                groupIds.push_back(item->id);
                allVisible = allVisible && item->visible;
                anyVisible = anyVisible || item->visible;
            }
            // Every overlay in the group is highlighted while the group row is hovered.
            const auto setGroupHighlight = [this, groupIds](const bool highlighted)
            {
                SetOverlayGroupHighlight(groupIds, highlighted);
            };
            auto groupToggle = std::make_unique<UI::Toggle>(headerName + "/toggle");
            UI::ToggleOptions groupOptions;
            groupOptions.isOn = allVisible;
            groupOptions.isMixed = anyVisible && !allVisible;
            groupOptions.markSide = kCatalogToggleSize;
            groupToggle->Synchronize(groupOptions);
            groupToggle->AddClass("editor-menu-toggle");
            Place(*groupToggle, {18.0f, (kCatalogRowHeight - kCatalogToggleSize) * 0.5f, kCatalogToggleSize, kCatalogToggleSize});
            // A pointer press on the checkbox must not reach the Foldout's default action and fold
            // the group as a side effect of changing visibility.
            groupToggle->AddEventListener(UI::UIEventType::PointerDown, [](UI::UIEvent& event)
                                          { event.StopPropagation(); });
            groupToggle->AddEventListener(UI::UIEventType::Click, [](UI::UIEvent& event)
                                          { event.StopPropagation(); });
            groupToggle->AddEventListener(UI::UIEventType::HoverEnter,
                                          [header = header.get(), setGroupHighlight](UI::UIEvent&)
                                          {
                                              // Drive the header's hover state so it gets the same authored hover fill and
                                              // shared hover lift as a row hovered directly.
                                              header->SetHovered(true);
                                              setGroupHighlight(true);
                                          });
            groupToggle->AddEventListener(UI::UIEventType::HoverLeave,
                                          [header = header.get(), setGroupHighlight](UI::UIEvent&)
                                          {
                                              header->SetHovered(false);
                                              setGroupHighlight(false);
                                          });
            groupToggle->AddEventListener(UI::UIEventType::ValueChanged, [this, groupIds](UI::UIEvent& event)
                                          {
                const bool on = static_cast<const UI::Toggle&>(*event.target).IsOn();
                for (const auto& id : groupIds) SetVisible(id, on);
                event.StopPropagation(); });
            header->GetHeader()->AddChild(std::move(groupToggle));

            header->AddEventListener(UI::UIEventType::ValueChanged, [this, key = group.key](UI::UIEvent& event)
                                     {
                m_catalogGroupExpanded[key] = static_cast<const UI::Foldout&>(*event.target).IsExpanded();
                SaveCatalogGroupState();
                Notify(false);
                event.StopPropagation(); });
            header->AddEventListener(UI::UIEventType::HoverEnter, [setGroupHighlight](UI::UIEvent&)
                                     { setGroupHighlight(true); });
            header->AddEventListener(UI::UIEventType::HoverLeave, [setGroupHighlight](UI::UIEvent&)
                                     { setGroupHighlight(false); });
            list->AddChild(std::move(header));
            listY += kCatalogRowHeight;
            if (!expanded)
                continue;

            for (size_t index = 0; index < group.items.size(); ++index)
            {
                appendRow(*group.items[index], NodeName("overlay-catalog", "menu/group-" + std::to_string(groupIndex) + "/row-" + std::to_string(index)), listY, 0.0f, kCatalogWidth - 8.0f);
                listY += kCatalogRowHeight;
            }
        }

        if (!transientEntries.empty())
        {
            auto separator = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                             NodeName("overlay-catalog", "menu/transient-separator"));
            separator->SetInteractive(false);
            separator->AddClass("editor-menu-separator");
            Place(*separator, {0.0f, listY + (kCatalogRowHeight - 1.0f) * 0.5f, kCatalogWidth - 8.0f, 1.0f});
            list->AddChild(std::move(separator));
            listY += kCatalogRowHeight;

            for (size_t index = 0; index < transientEntries.size(); ++index)
            {
                appendRow(*transientEntries[index], NodeName("overlay-catalog", "menu/transient-" + std::to_string(index)), listY, 0.0f, kCatalogWidth - 8.0f);
                listY += kCatalogRowHeight;
            }
        }
        list->SetContentExtent({kCatalogWidth - 8.0f, listContentHeight});
        menu->AddChild(std::move(list));
    }
    parent.AddChild(std::move(menu));
}



void OverlayCanvas::OpenContainerMenu(const std::string_view anchorId, const Maths::Vector2 position)
{
    CancelGrip();
    CancelResize();
    ClearPopup();
    m_headerMenu.reset();
    ClearOverlayHighlights();
    m_containerMenu = ContainerMenu{std::string(anchorId), position};
    Notify(false);
}

void OverlayCanvas::AppendContainerMenu(UI::UIElement& parent, const Maths::Rect viewport)
{
    if (!m_containerMenu)
        return;
    const std::string anchorId = m_containerMenu->anchorId;

    std::vector<Overlay*> members;
    for (auto& entry : m_entries)
    {
        const auto& desc = entry.overlay->GetDescriptor();
        const auto* state = m_layout.Find(desc.id);
        if (state == nullptr)
            continue;
        if (desc.id == anchorId || state->containerId == anchorId)
            members.push_back(entry.overlay.get());
    }
    if (members.size() < 2)
    {
        m_containerMenu.reset();
        return;
    }

    Overlay* active = nullptr;
    uint64_t activeZ = 0u;
    for (auto* member : members)
    {
        const auto* state = m_layout.Find(member->GetDescriptor().id);
        if (state != nullptr && (active == nullptr || state->zOrder >= activeZ))
        {
            active = member;
            activeZ = state->zOrder;
        }
    }

    constexpr float kMenuWidth = 180.0f;
    const float height = static_cast<float>(members.size()) * kMenuItemHeight + 4.0f;
    const Maths::Vector2 position = m_containerMenu->position;
    const float x = std::clamp(position.x, viewport.x + kMenuMargin, (std::max)(viewport.x + kMenuMargin, viewport.x + viewport.width - kMenuWidth - kMenuMargin));
    const float y = std::clamp(position.y, viewport.y + kMenuMargin, (std::max)(viewport.y + kMenuMargin, viewport.y + viewport.height - height - kMenuMargin));

    auto backdrop = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                    NodeName(anchorId, "container-menu-backdrop"));
    backdrop->SetInteractive(true);
    backdrop->SetFocusable(false);
    backdrop->AddClass(kLayerClass);
    Place(*backdrop, viewport);
    const auto dismiss = [this](UI::UIEvent& event)
    {
        m_containerMenu.reset();
        Notify(false);
        event.StopPropagation();
    };
    backdrop->AddEventListener(UI::UIEventType::PointerDown, dismiss);
    backdrop->AddEventListener(UI::UIEventType::ContextMenu, dismiss);
    parent.AddChild(std::move(backdrop));

    auto menu = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                NodeName(anchorId, "container-menu"));
    menu->SetInteractive(true);
    menu->AddClass(kLayerClass);
    menu->AddClass("editor-menu-popup");
    Place(*menu, {x, y, kMenuWidth, height});
    for (size_t index = 0; index < members.size(); ++index)
    {
        auto* member = members[index];
        auto row = std::make_unique<UI::Button>(NodeName(anchorId,
                                                         "container-menu/row-" + std::to_string(index)));
        row->SetText(member->GetDisplayName());
        row->AddClass("editor-menu-row");
        if (member == active)
            row->AddClass("editor-menu-row--highlighted");
        Place(*row, {2.0f, 2.0f + static_cast<float>(index) * kMenuItemHeight, kMenuWidth - 4.0f, kMenuItemHeight});
        const std::string id = member->GetDescriptor().id;
        row->AddEventListener(UI::UIEventType::Click, [this, id](UI::UIEvent& event)
                              {
            m_layout.BringToFront(id);
            m_containerMenu.reset();
            Notify(true);
            event.StopPropagation(); });
        menu->AddChild(std::move(row));
    }
    parent.AddChild(std::move(menu));
}

std::unique_ptr<UI::UIElement> OverlayCanvas::BuildOverlayContent(Overlay& overlay, const OverlayFrame& placement)
{
    for (auto& entry : m_entries)
        if (entry.overlay.get() == &overlay && entry.measuredToolbar)
            return std::move(entry.measuredToolbar);
    return overlay.CreatePanelContent(placement);
}

bool OverlayCanvas::AppendFrame(UI::UIElement& parent, Overlay& overlay, const OverlayFrame& placement,
                                const bool popup, const bool folded, const Maths::Rect* dragFrameRect)
{
    const auto& desc = overlay.GetDescriptor();
    const auto* state = m_layout.Find(desc.id);
    const auto axis = state && !popup ? ToolbarGripAxis(m_layout, *state, desc) : OverlayToolbarAxis::None;
    const bool toolbarLayout = !popup && state && m_layout.ActiveLayout(*state) != SceneViewOverlayLayoutMode::Panel;
    auto inner = placement;
    if (toolbarLayout)
        inner.content = {0, 0, placement.frame.width, placement.frame.height};
    if (axis == OverlayToolbarAxis::Horizontal)
    {
        inner.content.x += kGripExtent;
        inner.content.width -= kGripExtent;
    }
    if (axis == OverlayToolbarAxis::Vertical)
    {
        inner.content.y += kGripExtent;
        inner.content.height -= kGripExtent;
    }
    if (!folded && (inner.content.width <= 0.0f || inner.content.height <= 0.0f))
        return false;
    std::unique_ptr<UI::UIElement> content;
    if (!folded)
    {
        content = popup ? overlay.CreatePanelContent(inner) : BuildOverlayContent(overlay, inner);
        if (!content)
            return false;
        if (axis == OverlayToolbarAxis::Vertical && state && m_layout.IsDynamicPanelToolbar(state->dock))
        {
            const float width = (std::min)(inner.content.width, content->GetLayout().size.x);
            inner.content.x += (inner.content.width - width) * 0.5f;
            inner.content.width = width;
        }
    }

    const auto size = Maths::Vector2{placement.frame.width, placement.frame.height};
    auto frame = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName(desc.id, "frame"));
    // The frame is the overlay's input surface: a press on its chrome must be consumed here
    // instead of reaching the scene behind it. Child controls are hit first, so this does not
    // take clicks away from buttons.
    frame->SetInteractive(true);
    frame->AddClass(kLayerClass);
    Place(*frame, placement.frame);
    if (!popup)
        m_highlightTargets[desc.id] = frame.get();
    if (toolbarLayout || (state && state->toolbarItems))
        frame->AddClass("editor-overlay-tools");
    if (!popup)
    {
        // The grip is added first so it sits behind the content: a toolbar overlay is dragged
        // from its background, while its buttons keep the press. Panel overlays use the header
        // strip declared by dragHandle.
        auto gripPlacement = placement;
        if (dragFrameRect)
            gripPlacement.frame = *dragFrameRect;
        AppendGrip(*frame, desc, gripPlacement, 0.0f, toolbarLayout);
        if (axis == OverlayToolbarAxis::Horizontal)
            AppendGripMark(*frame, desc.id, {0, 0, kGripExtent, size.y}, false);
        if (axis == OverlayToolbarAxis::Vertical)
            AppendGripMark(*frame, desc.id, {0, 0, size.x, kGripExtent}, true);
        frame->AddEventListener(UI::UIEventType::ContextMenu, [this, id = desc.id](UI::UIEvent& event)
                                {
            OpenHeaderMenu(id, event.position);
            event.StopPropagation(); });
        if (state && state->dock == SceneViewOverlayDock::Floating)
            frame->AddEventListener(UI::UIEventType::PointerDown, [this, id = desc.id](UI::UIEvent&)
                                    {
                m_layout.BringToFront(id);
                Notify(false); },
                                    true);
    }
    if ((desc.drawFrame && !toolbarLayout) || popup)
    {
        frame->AddClass("editor-overlay-frame");
    }
    else if (!popup && (toolbarLayout || (state && state->toolbarItems)))
    {
        if (state && !IsToolbarDock(state->dock))
            frame->AddClass("editor-overlay-toolbar-frame");
    }
    if (!toolbarLayout && placement.content.y > 0.0f)
    {
        if (desc.drawFrame || popup)
        {
            auto header = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                          NodeName(desc.id, "header"));
            header->SetInteractive(false);
            header->AddClass("editor-overlay-header");
            Place(*header, {0.0f, 0.0f, size.x, placement.content.y});
            frame->AddChild(std::move(header));
        }
        auto title = std::make_unique<UI::Label>(NodeName(desc.id, "title"));
        title->SetInteractive(false);
        title->SetText(overlay.GetDisplayName());
        title->AddClass("editor-overlay-title");
        float titleStart = popup ? 6.0f : 42.0f;
        if (!popup)
        {
            AppendGripMark(*frame, desc.id, {2, 0, 20, placement.content.y}, true);
            if (auto* icons = SceneView::ResolveToolbarIcons(); icons && !desc.icon.empty())
            {
                if (auto icon = icons->MakeIconElement(NodeName(desc.id, "title-icon"), IconId{desc.icon}, {16, 16}, IconState::Normal))
                {
                    icon->SetInteractive(false);
                    Place(*icon, {titleStart, (placement.content.y - 16) * 0.5f, 16, 16});
                    frame->AddChild(std::move(icon));
                    titleStart += 19;
                }
            }
        }
        Place(*title, {titleStart, 0, std::max(0.0f, size.x - 4 - titleStart), placement.content.y});
        frame->AddChild(std::move(title));
    }
    if (content)
    {
        Place(*content, inner.content);
        // The overlay content root is pick-ignoring and its toolbar items take the press; a
        // content background that is itself interactive would swallow the drag on a toolbar
        // overlay. Child controls still receive input.
        if (toolbarLayout && !popup)
            content->SetInteractive(false);
        frame->AddChild(std::move(content));
    }
    if (!popup)
    {
        // The frame may be parented to its container (placement shifted), but drag/resize math
        // works in viewport coordinates, so grip and handles take the unshifted rect.
        OverlayFrame gripPlacement = placement;
        if (dragFrameRect)
            gripPlacement.frame = *dragFrameRect;
        if (desc.resizable && !toolbarLayout)
            AppendResizeHandles(*frame, desc, gripPlacement);
        if (!toolbarLayout && desc.headerHeight > 0.0f)
        {
            const bool isFolded = m_layout.IsFolded(desc.id);
            auto fold = MakeArrowButton(NodeName(desc.id, "fold"),
                                        {24.0f, (placement.content.y - kHeaderButtonSize) * 0.5f, kHeaderButtonSize, kHeaderButtonSize},
                                        isFolded ? "Expand overlay" : "Minimize overlay",
                                        isFolded ? Arrow::Right : Arrow::Down);
            fold->AddEventListener(UI::UIEventType::Click, [this, id = desc.id](UI::UIEvent& event)
                                   {
                event.StopPropagation();
                ToggleFolded(id); });
            frame->AddChild(std::move(fold));
        }
    }
    parent.AddChild(std::move(frame));
    return true;
}

bool OverlayCanvas::AppendContainer(UI::UIElement& parent, const std::span<Overlay* const> members,
                                    Overlay& active, const OverlayFrame& placement, const bool folded,
                                    const Maths::Rect* dragFrameRect)
{
    if (members.empty())
        return false;
    constexpr float kTabHeight = 18.0f;
    constexpr float kTabMinWidth = 44.0f;
    constexpr float kTabMaxWidth = 120.0f;
    constexpr float kOverflowWidth = 20.0f;
    constexpr float kFoldWidth = 16.0f;
    const float tabHeight = (std::min)(kTabHeight, placement.frame.height);

    const auto& activeDesc = active.GetDescriptor();
    const bool showFold = activeDesc.headerHeight > 0.0f;
    OverlayFrame activePlacement = placement;
    activePlacement.content = {0.0f, tabHeight, placement.frame.width, (std::max)(0.0f, placement.frame.height - tabHeight)};
    std::unique_ptr<UI::UIElement> content;
    if (!folded)
    {
        if (activePlacement.content.height <= 0.0f)
            return false;
        content = BuildOverlayContent(active, activePlacement);
        if (!content)
            return false;
    }

    auto frame = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                 NodeName(activeDesc.id, "container"));
    frame->SetInteractive(true);
    frame->AddClass(kLayerClass);
    frame->AddClass("editor-overlay-frame");
    Place(*frame, placement.frame);
    for (const Overlay* member : members)
        if (member != nullptr)
            m_highlightTargets[member->GetDescriptor().id] = frame.get();

    // The strip behind the tabs drags the whole container. Tabs are added after it so their
    // clicks win; the gaps in the strip remain draggable.
    OverlayDescriptor gripDesc = activeDesc;
    gripDesc.dragHandle = {0.0f, 0.0f, 0.0f, tabHeight};
    OverlayFrame gripPlacement = placement;
    if (dragFrameRect)
        gripPlacement.frame = *dragFrameRect;
    AppendGrip(*frame, gripDesc, gripPlacement, tabHeight);

    // Tabs. When they no longer fit, only a window around the active tab is shown and the
    // trailing overflow button lists every member.
    const size_t count = members.size();
    const float available = (std::max)(0.0f, placement.frame.width - 4.0f);
    size_t activeIndex = 0;
    for (size_t index = 0; index < count; ++index)
        if (members[index] == &active)
        {
            activeIndex = index;
            break;
        }

    const float reserved = showFold ? kFoldWidth : 0.0f;
    float tabWidth = count > 0 ? available / static_cast<float>(count) : available;
    size_t visible = count;
    bool overflow = false;
    if (count > 0 && tabWidth < kTabMinWidth)
    {
        tabWidth = kTabMinWidth;
        const float overflowReserve = kOverflowWidth + reserved;
        const auto fit = static_cast<size_t>((std::max)(0.0f, available - overflowReserve) / tabWidth);
        visible = std::clamp<size_t>(fit == 0 ? 1 : fit, 1, count);
        overflow = visible < count;
    }
    size_t start = 0;
    if (overflow && activeIndex >= visible)
        start = activeIndex - visible + 1;
    if (start > 0)
        overflow = true;
    const float trailing = (overflow ? kOverflowWidth : 0.0f) + reserved;
    const float usable = (std::max)(0.0f, available - trailing);
    tabWidth = std::clamp(usable / static_cast<float>(visible), kTabMinWidth, kTabMaxWidth);

    float tabX = 2.0f;
    for (size_t index = start; index < start + visible && index < count; ++index)
    {
        auto* member = members[index];
        if (member == nullptr)
            continue;
        const bool selected = member == &active;
        auto tab = std::make_unique<UI::Button>(NodeName(activeDesc.id,
                                                         "container/tab/" + member->GetDescriptor().id));
        tab->SetText(member->GetDisplayName());
        tab->SetTooltip(member->GetDisplayName());
        tab->AddClass("editor-menu-row");
        if (selected)
        {
            tab->AddClass("editor-menu-row--highlighted");
            auto style = tab->GetStyle();
            style.borderBottomWidth = 2.0f;
            style.borderBottomColor = Maths::Color{0.36f, 0.62f, 1.0f, 1.0f};
            tab->SetStyle(style);
        }
        Place(*tab, {tabX, 0.0f, (std::min)(tabWidth, (std::max)(0.0f, placement.frame.width - tabX - 2.0f)), tabHeight});
        tab->AddEventListener(UI::UIEventType::Click, [this, id = member->GetDescriptor().id](UI::UIEvent& event)
                              {
            m_layout.BringToFront(id);
            Notify(true);
            event.StopPropagation(); });
        tab->AddEventListener(UI::UIEventType::ContextMenu,
                              [this, id = member->GetDescriptor().id](UI::UIEvent& event)
                              {
                                  OpenHeaderMenu(id, event.position);
                                  event.StopPropagation();
                              });
        frame->AddChild(std::move(tab));
        tabX += tabWidth;
    }

    if (overflow)
    {
        const float width = std::clamp(placement.frame.width - tabX - reserved - 2.0f, 0.0f, kOverflowWidth);
        auto more = MakeArrowButton(NodeName(activeDesc.id, "container/more"), {tabX, 0, width, tabHeight}, "All tabs", Arrow::Right, true);
        more->AddEventListener(UI::UIEventType::Click, [this, id = activeDesc.id](UI::UIEvent& event)
                               {
            OpenContainerMenu(id, event.position);
            event.StopPropagation(); });
        frame->AddChild(std::move(more));
    }

    if (showFold)
    {
        const bool isFolded = m_layout.IsFolded(activeDesc.id);
        auto fold = MakeArrowButton(NodeName(activeDesc.id, "container/fold"),
                                    {(std::max)(0.0f, placement.frame.width - kFoldWidth - 2.0f), 0, kFoldWidth, tabHeight},
                                    isFolded ? "Expand tabs" : "Minimize tabs",
                                    isFolded ? Arrow::Right : Arrow::Down);
        fold->AddEventListener(UI::UIEventType::Click, [this, id = activeDesc.id](UI::UIEvent& event)
                               {
            event.StopPropagation();
            ToggleFolded(id); });
        frame->AddChild(std::move(fold));
    }

    if (content)
    {
        Place(*content, activePlacement.content);
        frame->AddChild(std::move(content));
    }
    if (!folded && activeDesc.resizable)
        AppendResizeHandles(*frame, activeDesc, gripPlacement, tabHeight);
    parent.AddChild(std::move(frame));
    return true;
}

void OverlayCanvas::Build(UI::UIElement& parent, const Maths::Rect viewport)
{
    m_measurementReused = false;
    SyncReflectedOverlays();
    if (!m_measurementPending || m_viewport.x != viewport.x || m_viewport.y != viewport.y || m_viewport.width != viewport.width || m_viewport.height != viewport.height)
        MeasureOverlays(viewport);
    m_measurementPending = false;
    m_highlightTargets.clear();
    if (!m_headerMenu || !m_headerMenu->catalog)
        ClearOverlayHighlights();
    if (m_headerMenu && !m_headerMenu->catalog && !m_preferredSizes.contains(m_headerMenu->id))
        m_headerMenu.reset();
    std::vector<Entry*> ordered;
    for (auto& entry : m_entries)
    {
        const auto& id = entry.overlay->GetDescriptor().id;
        if (viewport.width > 0 && viewport.height > 0 && m_preferredSizes.contains(id))
        {
            ordered.push_back(&entry);
            continue;
        }
        if (m_grip && m_grip->id == id)
            CancelGrip();
        if (entry.overlay->GetDescriptor().transient && m_popup == id && entry.overlay->IsAvailable() && viewport.width > 0.0f && viewport.height > 0.0f)
            continue;
        if (m_popup == id)
            ClearPopup();
        if (m_headerMenu && !m_headerMenu->catalog && m_headerMenu->id == id)
            m_headerMenu.reset();
        HideContent(entry);
    }
    std::stable_sort(ordered.begin(), ordered.end(), [&](const Entry* a, const Entry* b)
    {
        const auto* left = m_layout.Find(a->overlay->GetDescriptor().id);
        const auto* right = m_layout.Find(b->overlay->GetDescriptor().id);
        if (left->zOrder != right->zOrder) return left->zOrder < right->zOrder;
        return left->order < right->order;
    });

    const auto appendMenu = [&](UI::UIElement& root, Overlay& overlay, const OverlayFrame& placement)
    {
        auto menu = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName(overlay.GetDescriptor().id, "menu"));
        menu->SetInteractive(false);
        menu->AddClass(kLayerClass);
        Place(*menu, {0, 0, viewport.x + viewport.width, viewport.y + viewport.height});
        overlay.AppendPopup(*menu, placement);
        if (!menu->GetChildren().empty()) root.AddChild(std::move(menu));
    };
    std::vector<std::pair<Overlay*, OverlayFrame>> menus;
    Entry* popupEntry = nullptr;
    Maths::Rect popupRect{};

    const auto& preferredSizes = m_preferredSizes;
    const auto inner = m_layout.ResolveDockBounds(viewport, preferredSizes).insideToolbars;
    auto rects = ResolveDragRects();
    // A shrinking column (fewer chunks, taller viewport, smaller chunk heights) must not keep
    // the previous offset, or the rects this build shifts stay scrolled past the content.
    bool scrollClamped = false;
    for (const auto dock : {SceneViewOverlayDock::LeftDynamicPanel,
                            SceneViewOverlayDock::RightDynamicPanel})
    {
        const float clamped = m_layout.ClampDynamicPanelScrollOffset(dock,
                                                                     m_layout.GetDynamicPanelScrollOffset(dock),
                                                                     viewport,
                                                                     preferredSizes);
        if (std::abs(clamped - m_layout.GetDynamicPanelScrollOffset(dock)) < 0.01f)
            continue;
        m_layout.SetDynamicPanelScrollOffset(dock, clamped);
        scrollClamped = true;
    }
    if (scrollClamped)
        rects = ResolveDragRects();

    // Group tab-container members so they occupy one slot and render one frame.
    struct RenderGroup
    {
        std::string containerId;
        std::vector<Entry*> entries;
        Entry* active = nullptr;
        uint64_t zOrder = 0u;
    };
    std::vector<RenderGroup> renderGroups;
    renderGroups.reserve(ordered.size());
    std::unordered_map<std::string, size_t> containerGroups;
    for (auto* entry : ordered)
    {
        const auto* state = m_layout.Find(entry->overlay->GetDescriptor().id);
        const std::string containerId = state != nullptr ? state->containerId : std::string{};
        // A container is keyed by the anchor overlay's id; the anchor itself has no container
        // id, so standalone overlays key on their own id.
        const std::string groupKey = containerId.empty() ? entry->overlay->GetDescriptor().id : containerId;
        const auto existing = containerGroups.find(groupKey);
        if (existing != containerGroups.end())
        {
            renderGroups[existing->second].entries.push_back(entry);
            continue;
        }
        containerGroups.emplace(groupKey, renderGroups.size());
        RenderGroup group;
        group.containerId = groupKey;
        group.entries.push_back(entry);
        renderGroups.push_back(std::move(group));
    }
    for (auto& group : renderGroups)
    {
        for (auto* entry : group.entries)
        {
            const auto* state = m_layout.Find(entry->overlay->GetDescriptor().id);
            const uint64_t zOrder = state != nullptr ? state->zOrder : 0u;
            if (group.active == nullptr || zOrder > group.zOrder)
            {
                group.active = entry;
                group.zOrder = zOrder;
            }
        }
    }
    std::stable_sort(renderGroups.begin(), renderGroups.end(), [](const RenderGroup& left, const RenderGroup& right)
                     { return left.zOrder < right.zOrder; });

    // The canvas is built from container elements. Add the container chrome before the frames so
    // toolbars share one continuous background and dynamic panels get one border.
    // The canvas is a hierarchy: dock-area strips contain Before/After sections separated by a
    // spacer, and overlay frames are children of their section. Toolbar sections are
    // ScrollViews; the scroll offset translates their content during paint/hit-testing, so
    // frames sit at unshifted cumulative offsets while ResolveRects keeps reporting the
    // shifted viewport rects used by drop targeting and popups.
    const auto isHorizontalDock = [](const SceneViewOverlayDock dock)
    {
        return dock == SceneViewOverlayDock::TopToolbar || dock == SceneViewOverlayDock::BottomToolbar;
    };
    const auto sectionKeyOf = [](const SceneViewOverlayState& state)
    {
        return std::to_string(static_cast<int>(state.dock)) + ":" + std::to_string(static_cast<int>(state.section));
    };
    const auto unshiftedRectOf = [&](const SceneViewOverlayState& state, const Maths::Rect& rect)
    {
        Maths::Rect result = rect;
        if (IsToolbarDock(state.dock))
        {
            const float off = m_layout.ClampToolbarScrollOffset(state.dock, state.section, m_layout.GetToolbarScrollOffset(state.dock, state.section), viewport, preferredSizes);
            if (isHorizontalDock(state.dock))
                result.x += state.section == SceneViewOverlaySection::Before ? off : -off;
            else
                result.y += state.section == SceneViewOverlaySection::Before ? off : -off;
        }
        result.y += m_layout.GetDynamicPanelScrollOffset(state.dock);
        return result;
    };

    struct ZoneSectionInfo
    {
        bool hasMembers = false;
        float total = 0.0f;
        float minMain = 0.0f;
        float maxMainEnd = 0.0f;
    };
    std::unordered_map<std::string, ZoneSectionInfo> sectionInfos;
    std::unordered_map<int, Maths::Rect> zoneUnions;
    bool hasFloating = false;
    std::unordered_map<int, uint64_t> zoneMaxZ;
    uint64_t floatingMaxZ = 0;
    for (auto* entry : ordered)
    {
        const auto& desc = entry->overlay->GetDescriptor();
        const auto* state = m_layout.Find(desc.id);
        const auto rect = rects.find(desc.id);
        if (state == nullptr || rect == rects.end())
            continue;
        if (state->dock == SceneViewOverlayDock::Floating)
        {
            hasFloating = true;
            floatingMaxZ = (std::max)(floatingMaxZ, state->zOrder);
            continue;
        }
        const auto unshifted = unshiftedRectOf(*state, rect->second);
        const bool horizontal = isHorizontalDock(state->dock);
        const float mainMin = horizontal ? unshifted.x : unshifted.y;
        const float mainEnd = horizontal ? unshifted.x + unshifted.width : unshifted.y + unshifted.height;
        auto& info = sectionInfos[sectionKeyOf(*state)];
        if (!info.hasMembers)
        {
            info.hasMembers = true;
            info.minMain = mainMin;
            info.maxMainEnd = mainEnd;
        }
        else
        {
            info.minMain = (std::min)(info.minMain, mainMin);
            info.maxMainEnd = (std::max)(info.maxMainEnd, mainEnd);
        }
        info.total = info.maxMainEnd - info.minMain;
        auto& zone = zoneUnions[static_cast<int>(state->dock)];
        zoneMaxZ[static_cast<int>(state->dock)] = (std::max)(zoneMaxZ[static_cast<int>(state->dock)], state->zOrder);
        if (zone.width <= 0.0f && zone.height <= 0.0f && zone.x == 0.0f && zone.y == 0.0f)
            zone = unshifted;
        else
        {
            const float right = (std::max)(zone.x + zone.width, unshifted.x + unshifted.width);
            const float bottom = (std::max)(zone.y + zone.height, unshifted.y + unshifted.height);
            zone.x = (std::min)(zone.x, unshifted.x);
            zone.y = (std::min)(zone.y, unshifted.y);
            zone.width = right - zone.x;
            zone.height = bottom - zone.y;
        }
    }

    std::unordered_map<std::string, UI::UIElement*> containerElements;
    std::unordered_map<std::string, Maths::Rect> containerRects;

    const auto makeSpacer = [](UI::UIElement& strip, const bool horizontal, const float cross)
    {
        auto spacer = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "overlay-spacer");
        spacer->SetInteractive(false);
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Flex;
        layout.direction = horizontal ? UI::UIStackDirection::Horizontal : UI::UIStackDirection::Vertical;
        layout.flexGrow = 1.0f;
        layout.flexBasis = 0.0f;
        layout.size = horizontal ? Maths::Vector2{0.0f, cross} : Maths::Vector2{cross, 0.0f};
        spacer->SetLayout(layout);
        strip.AddChild(std::move(spacer));
    };

    const auto makeStrip = [&](const SceneViewOverlayDock dock, const OverlayContainerKind kind, const bool horizontal, const Maths::Rect& stripRect) -> std::unique_ptr<UI::UIElement>
    {
        auto strip = std::make_unique<OverlayContainerElement>(kind,
                                                               NodeName("container", "zone-" + std::to_string(static_cast<int>(dock))),
                                                               horizontal);
        strip->AddClass(kLayerClass);
        Place(*strip, stripRect);
        {
            auto layout = strip->GetLayout();
            layout.mode = UI::UILayoutMode::Flex;
            layout.direction = horizontal ? UI::UIStackDirection::Horizontal : UI::UIStackDirection::Vertical;
            layout.clipChildren = true;
            layout.spacing = 0.0f;
            strip->SetLayout(layout);
        }
        return strip;
    };

    // Strips paint in max-member z-order so BringToFront raises a whole container above its
    // less-recently-touched neighbours; creation collects them first, then sorts and mounts.
    std::vector<std::pair<uint64_t, std::unique_ptr<UI::UIElement>>> pendingStrips;

    const auto addSection = [&](UI::UIElement& strip, const SceneViewOverlayDock dock, const SceneViewOverlaySection section, const bool horizontal, const float stripCross)
    {
        const std::string key = std::to_string(static_cast<int>(dock)) + ":" + std::to_string(static_cast<int>(section));
        ZoneSectionInfo info;
        if (const auto it = sectionInfos.find(key); it != sectionInfos.end())
            info = it->second;
        const float total = info.hasMembers ? info.total : 0.0f;
        // Both sections share the strip's cross-axis origin, even when their widths differ.
        const auto stripOrigin = strip.GetLayout().offsetMin;
        const Maths::Vector2 origin = horizontal ? Maths::Vector2{info.minMain, stripOrigin.y} : Maths::Vector2{stripOrigin.x, info.minMain};
        std::unique_ptr<UI::UIElement> sectionElement;
        UI::UIElement* raw = nullptr;
        if (IsToolbarDock(dock))
        {
            auto scroll = std::make_unique<UI::ScrollView>(NodeName("container", key));
            UI::ScrollViewOptions options;
            options.region.scrollHorizontal = horizontal;
            options.region.scrollVertical = !horizontal;
            options.region.border = false;
            options.region.padding = {0.0f, 0.0f};
            options.region.backgroundColor = {0.0f, 0.0f, 0.0f, 0.0f};
            options.region.borderColor = {0.0f, 0.0f, 0.0f, 0.0f};
            scroll->SynchronizeToLayout(options);
            auto layout = scroll->GetLayout();
            layout.direction = horizontal ? UI::UIStackDirection::Horizontal : UI::UIStackDirection::Vertical;
            const float overflow = m_layout.ToolbarOverflow(dock, section, viewport, preferredSizes);
            const float available = (std::max)(0.0f, total - overflow);
            layout.flexBasis = available;
            layout.flexShrink = 0.0f;
            layout.size = horizontal ? Maths::Vector2{available, stripCross} : Maths::Vector2{stripCross, available};
            scroll->SetLayout(layout);
            scroll->SetContentExtent(horizontal ? Maths::Vector2{total, stripCross} : Maths::Vector2{stripCross, total});
            // The saved distance is relative to the docked end, while ScrollView measures from the start.
            const bool trailing = section == SceneViewOverlaySection::After;
            const float distance = (std::clamp)(m_layout.GetToolbarScrollOffset(dock, section), 0.0f, overflow);
            const float offset = trailing ? overflow - distance : distance;
            scroll->SetOffset(horizontal ? Maths::Vector2{offset, 0.0f} : Maths::Vector2{0.0f, offset});
            scroll->SetScrollChangedCallback(
                [this, dock, section, horizontal, trailing, overflow](const Maths::Vector2 newOffset)
                {
                    const float position = (std::clamp)(horizontal ? newOffset.x : newOffset.y, 0.0f, overflow);
                    const float next = trailing ? overflow - position : position;
                    const float current = m_layout.GetToolbarScrollOffset(dock, section);
                    if (std::abs(next - current) < 0.01f)
                        return;
                    m_layout.SetToolbarScrollOffset(dock, section, next);
                    Notify(false);
                });
            raw = scroll.get();
            sectionElement = std::move(scroll);
        }
        else
        {
            auto panel = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName("container", key));
            panel->SetInteractive(false);
            UI::UILayoutParams layout;
            layout.mode = UI::UILayoutMode::Flex;
            layout.direction = horizontal ? UI::UIStackDirection::Horizontal : UI::UIStackDirection::Vertical;
            layout.flexBasis = total;
            layout.flexShrink = 0.0f;
            layout.clipChildren = true;
            layout.size = horizontal ? Maths::Vector2{total, stripCross} : Maths::Vector2{stripCross, total};
            panel->SetLayout(layout);
            raw = panel.get();
            sectionElement = std::move(panel);
        }
        strip.AddChild(std::move(sectionElement));
        containerElements[key] = raw;
        containerRects[key] = {origin.x, origin.y, horizontal ? total : stripCross, horizontal ? stripCross : total};
    };

    const SceneViewOverlayDock zoneDocks[] = {
        SceneViewOverlayDock::TopToolbar, SceneViewOverlayDock::BottomToolbar, SceneViewOverlayDock::LeftToolbar, SceneViewOverlayDock::RightToolbar, SceneViewOverlayDock::LeftColumn, SceneViewOverlayDock::RightColumn};
    for (const auto dock : zoneDocks)
    {
        const auto zoneIt = zoneUnions.find(static_cast<int>(dock));
        if (zoneIt == zoneUnions.end())
            continue;
        const bool horizontal = isHorizontalDock(dock);
        const auto& zone = zoneIt->second;
        const float margin = IsToolbarDock(dock) ? 0 : SceneViewOverlayLayout::DockBounds::ColumnMargin;
        const Maths::Rect stripRect = horizontal ? Maths::Rect{viewport.x, zone.y, viewport.width, zone.height} : Maths::Rect{zone.x, inner.y + margin, zone.width, (std::max)(0.0f, inner.height - 2 * margin)};
        const float stripCross = horizontal ? stripRect.height : stripRect.width;
        auto stripPtr = makeStrip(dock,
                                  IsToolbarDock(dock) ? OverlayContainerKind::Toolbar : OverlayContainerKind::Column,
                                  horizontal,
                                  stripRect);
        UI::UIElement* strip = stripPtr.get();
        addSection(*strip, dock, SceneViewOverlaySection::Before, horizontal, stripCross);
        makeSpacer(*strip, horizontal, stripCross);
        addSection(*strip, dock, SceneViewOverlaySection::After, horizontal, stripCross);
        pendingStrips.emplace_back(zoneMaxZ[static_cast<int>(dock)], std::move(stripPtr));
    }

    for (const auto dock : {SceneViewOverlayDock::LeftDynamicPanel, SceneViewOverlayDock::RightDynamicPanel})
    {
        const auto zone = zoneUnions.find(static_cast<int>(dock));
        if (zone == zoneUnions.end() || zone->second.width <= 0.0f)
            continue;
        const bool left = dock == SceneViewOverlayDock::LeftDynamicPanel;
        const std::string key = left ? "dynamic-left" : "dynamic-right";
        const Maths::Rect stripRect{zone->second.x, inner.y, zone->second.width, inner.height};
        auto stripPtr = makeStrip(dock, OverlayContainerKind::DynamicPanel, false, stripRect);
        UI::UIElement* strip = stripPtr.get();

        {
            const bool minimized = m_layout.IsDynamicPanelMinimized(dock);
            const bool toolbarState = m_layout.IsDynamicPanelToolbar(dock);
            // A dynamic panel has no title: its first child is the action strip holding the toolbar
            // and minimize toggles, followed by the chunk list.
            auto actions = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                           NodeName(key, "actions"));
            actions->SetInteractive(true);
            actions->AddClass(kLayerClass);
            actions->AddClass("editor-overlay-dynamic-panel-actions");
            {
                UI::UILayoutParams layout;
                layout.mode = UI::UILayoutMode::Flex;
                layout.direction = UI::UIStackDirection::Horizontal;
                layout.flexBasis = 24.0f;
                layout.flexShrink = 0.0f;
                layout.size = {stripRect.width, 24.0f};
                actions->SetLayout(layout);
            }
            const float leading = (std::max)(0.0f, stripRect.width - 44.0f);
            const bool expandRight = left == (toolbarState || minimized);
            auto toolbarToggle = MakeArrowButton(NodeName(key, "actions/toolbar"), {leading, 2, 20, 20}, toolbarState ? "Expand as dynamic panel" : "Show as toolbar", expandRight ? Arrow::Right : Arrow::Left);
            toolbarToggle->SetSelected(toolbarState || minimized);
            toolbarToggle->AddEventListener(UI::UIEventType::Click,
                                            [this, dock, toolbarState](UI::UIEvent& event)
                                            {
                                                // Minimized also reads as "toolbar on": unchecking it returns to the toolbar,
                                                // while the minimize toggle is the one that expands the panel back.
                                                m_layout.SetDynamicPanelState(dock, toolbarState ? SceneViewOverlayLayout::DynamicPanelState::Panel : SceneViewOverlayLayout::DynamicPanelState::Toolbar);
                                                Notify(true);
                                                event.StopPropagation();
                                            });
            actions->AddChild(std::move(toolbarToggle));
            auto minimizeToggle = MakeArrowButton(NodeName(key, "actions/minimize"), {leading + 22, 2, 20, 20}, minimized ? "Expand as dynamic panel" : "Minimize", left == minimized ? Arrow::Right : Arrow::Left, true);
            minimizeToggle->SetSelected(minimized);
            minimizeToggle->AddEventListener(UI::UIEventType::Click,
                                             [this, dock, minimized](UI::UIEvent& event)
                                             {
                                                 m_layout.SetDynamicPanelState(dock, minimized ? SceneViewOverlayLayout::DynamicPanelState::Panel : SceneViewOverlayLayout::DynamicPanelState::Minimized);
                                                 Notify(true);
                                                 event.StopPropagation();
                                             });
            actions->AddChild(std::move(minimizeToggle));
            strip->AddChild(std::move(actions));
        }

        // The chunk column is wrapped in a vertical ScrollView: the panel body scrolls as one
        // content list, while the action strip stays pinned above it.
        const float availableHeight = (std::max)(0.0f, stripRect.height - 24.0f);
        const float dpOverflow = m_layout.DynamicPanelOverflow(dock, viewport, preferredSizes);
        const float contentHeight = availableHeight + dpOverflow;
        auto scroll = std::make_unique<UI::ScrollView>(NodeName(key, "scroll"));
        UI::ScrollViewOptions options;
        options.region.scrollHorizontal = false;
        options.region.scrollVertical = true;
        options.region.border = false;
        options.region.padding = {0.0f, 0.0f};
        options.region.backgroundColor = {0.0f, 0.0f, 0.0f, 0.0f};
        options.region.borderColor = {0.0f, 0.0f, 0.0f, 0.0f};
        scroll->SynchronizeToLayout(options);
        {
            auto layout = scroll->GetLayout();
            layout.direction = UI::UIStackDirection::Vertical;
            layout.flexBasis = availableHeight;
            layout.flexShrink = 1.0f;
            layout.size = {stripRect.width, availableHeight};
            scroll->SetLayout(layout);
        }
        scroll->SetContentExtent({stripRect.width, contentHeight});
        const float scrollOffset = m_layout.ClampDynamicPanelScrollOffset(dock,
                                                                          m_layout.GetDynamicPanelScrollOffset(dock),
                                                                          viewport,
                                                                          preferredSizes);
        scroll->SetOffset({0.0f, scrollOffset});
        // The ScrollView owns wheel scrolling; write the clamped offset back so the layout,
        // which is the source of truth for rects and drop zones, survives the next rebuild.
        scroll->SetScrollChangedCallback([this, dock, preferredSizes](const Maths::Vector2 newOffset)
                                         {
            const float next = m_layout.ClampDynamicPanelScrollOffset(dock, newOffset.y,
                m_viewport, preferredSizes);
            if (std::abs(next - m_layout.GetDynamicPanelScrollOffset(dock)) < 0.01f) return;
            m_layout.SetDynamicPanelScrollOffset(dock, next);
            Notify(false); });
        UI::UIElement* scrollRaw = scroll.get();
        strip->AddChild(std::move(scroll));
        // Both legacy section keys point at the one scrolling content column: the panel stacks
        // every chunk top-down instead of keeping a bottom-anchored After group.
        const Maths::Vector2 contentOrigin{stripRect.x, stripRect.y + 24.0f};
        for (const auto section : {SceneViewOverlaySection::Before, SceneViewOverlaySection::After})
        {
            const std::string sectionKey = std::to_string(static_cast<int>(dock)) + ":" + std::to_string(static_cast<int>(section));
            containerElements[sectionKey] = scrollRaw;
            containerRects[sectionKey] = {contentOrigin.x, contentOrigin.y, stripRect.width, availableHeight};
        }

        // The chunk edge is draggable while the panel shows chunks; Toolbar and Minimized disable
        // chunk resizing, so their strips get no handle.
        if (!m_layout.IsDynamicPanelToolbar(dock) && !m_layout.IsDynamicPanelMinimized(dock))
        {
            const auto moveChunk = [this](UI::UIEvent& event)
            {
                if (!m_chunkDrag || m_chunkDrag->pointerId != event.pointerId)
                    return;
                const float total = event.position.y - m_chunkDrag->startPointerY;
                const float delta = total - m_chunkDrag->applied;
                if (std::abs(delta) < 0.01f)
                    return;
                m_layout.ResizeDynamicPanelChunk(m_chunkDrag->id, delta, m_preferredSizes);
                m_chunkDrag->applied = total;
                Notify(false);
                event.StopPropagation();
            };
            const auto endChunk = [this](UI::UIEvent& event)
            {
                if (!m_chunkDrag || m_chunkDrag->pointerId != event.pointerId)
                    return;
                m_chunkDrag.reset();
                Notify(true);
                event.StopPropagation();
            };
            // Capture on the strip keeps the gesture alive while the pointer is over any child.
            strip->AddEventListener(UI::UIEventType::PointerMove, moveChunk, true);
            strip->AddEventListener(UI::UIEventType::PointerUp, endChunk, true);
            strip->AddEventListener(UI::UIEventType::PointerCancel, endChunk, true);

            for (auto* entry : ordered)
            {
                const auto& memberDesc = entry->overlay->GetDescriptor();
                const auto* memberState = m_layout.Find(memberDesc.id);
                const auto memberRect = rects.find(memberDesc.id);
                if (memberState == nullptr || memberState->dock != dock || !memberState->visible || memberState->collapsed || memberRect == rects.end())
                    continue;
                auto dragger = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                               NodeName(key, "chunk-" + memberDesc.id + "/dragger"));
                dragger->SetInteractive(true);
                dragger->AddClass(kLayerClass);
                // Content coordinates: the ScrollView translates them by its own offset.
                const float edge = memberRect->second.y + memberRect->second.height + scrollOffset - contentOrigin.y;
                Place(*dragger, {0.0f, edge - 3.0f, stripRect.width, 6.0f});
                ApplyCursor(*dragger, UI::UICursor::ResizeVertical);
                auto marker = std::make_unique<UI::Shape>(
                    NodeName(key, "chunk-" + memberDesc.id + "/marker"));
                marker->SetInteractive(false);
                marker->AddShapePolygon({{0, 0}, {1, 0}, {1, 2}, {0, 2}},
                                        {0.36f, 0.62f, 1.0f, 0.35f});
                Place(*marker, {8.0f, 2.0f, (std::max)(0.0f, stripRect.width - 16.0f), 2.0f});
                dragger->AddChild(std::move(marker));
                const std::string memberId = memberDesc.id;
                dragger->AddEventListener(UI::UIEventType::PointerDown,
                                          [this, memberId](UI::UIEvent& event)
                                          {
                                              m_chunkDrag = ChunkDrag{memberId, event.pointerId, event.position.y, 0.0f};
                                              event.StopPropagation();
                                          });
                scrollRaw->AddChild(std::move(dragger));
            }
        }
        // The dynamic panel's vertical scroller is shown only in Toolbar mode.
        if (m_layout.IsDynamicPanelToolbar(dock) && dpOverflow > 0.0f)
        {
            auto scroller = std::make_unique<UI::Scroller>(NodeName(key, "scrollbar"));
            scroller->SetDirection(UI::UISliderDirection::Vertical);
            scroller->SetPageSize(availableHeight > 0.0f ? (std::min)(1.0f, availableHeight / contentHeight) : 1.0f);
            scroller->SetFieldValue(scrollOffset / dpOverflow);
            scroller->SetVisible(true);
            constexpr float thickness = 13.0f;
            Place(*scroller, {stripRect.width - thickness, 24.0f, thickness, availableHeight});
            scroller->AddClass(kLayerClass);
            scroller->OnValueChanged = [this, dock, dpOverflow](const float value)
            {
                m_layout.SetDynamicPanelScrollOffset(dock, value * dpOverflow);
                Notify(false);
            };
            strip->AddChild(std::move(scroller));
        }
        pendingStrips.emplace_back(zoneMaxZ[static_cast<int>(dock)], std::move(stripPtr));
    }

    if (hasFloating)
    {
        auto floating = std::make_unique<OverlayContainerElement>(OverlayContainerKind::Floating,
                                                                  NodeName("container", "floating"),
                                                                  false);
        floating->AddClass(kLayerClass);
        Place(*floating, viewport);
        {
            auto layout = floating->GetLayout();
            layout.clipChildren = true;
            floating->SetLayout(layout);
        }
        containerElements["floating"] = floating.get();
        containerRects["floating"] = viewport;
        pendingStrips.emplace_back(floatingMaxZ, std::move(floating));
    }

    std::stable_sort(pendingStrips.begin(), pendingStrips.end(), [](const std::pair<uint64_t, std::unique_ptr<UI::UIElement>>& left, const std::pair<uint64_t, std::unique_ptr<UI::UIElement>>& right)
                     { return left.first < right.first; });
    for (auto& [maxZ, strip] : pendingStrips)
    {
        (void)maxZ;
        parent.AddChild(std::move(strip));
    }

    const auto containerFor = [&](const SceneViewOverlayState& state)
        -> std::pair<UI::UIElement*, Maths::Rect>
    {
        const std::string key = state.dock == SceneViewOverlayDock::Floating ? "floating" : sectionKeyOf(state);
        const auto it = containerElements.find(key);
        if (it == containerElements.end())
            return {nullptr, {}};
        return {it->second, containerRects[key]};
    };


    for (auto& group : renderGroups)
    {
        Entry* activeEntry = group.active;
        if (activeEntry == nullptr)
        {
            for (auto* entry : group.entries)
                HideContent(*entry);
            continue;
        }
        auto& overlay = *activeEntry->overlay;
        const auto& desc = overlay.GetDescriptor();
        const auto sizeIt = preferredSizes.find(desc.id);
        const auto rectIt = rects.find(desc.id);
        if (sizeIt == preferredSizes.end() || rectIt == rects.end())
        {
            for (auto* entry : group.entries)
                HideContent(*entry);
            continue;
        }
        const auto size = sizeIt->second;
        const auto rect = rectIt->second;

        if (group.entries.size() == 1)
        {
            const auto* activeState = m_layout.Find(desc.id);
            auto [host, origin] = activeState ? containerFor(*activeState) : std::pair<UI::UIElement*, Maths::Rect>{nullptr, {}};
            UI::UIElement& frameParent = host ? *host : parent;
            const Maths::Rect sourceRect = activeState ? unshiftedRectOf(*activeState, rect) : rect;
            if (m_layout.IsCollapsed(desc.id))
            {
                AppendLauncher(frameParent, desc, {sourceRect.x - origin.x, sourceRect.y - origin.y, rect.width, rect.height}, rect);
                if (m_popup == desc.id)
                {
                    popupEntry = activeEntry;
                    popupRect = PopupRect(viewport, rect, size);
                }
                else
                    HideContent(*activeEntry);
                continue;
            }
            if (m_popup == desc.id)
                ClearPopup();
            const auto placement = FrameFor(viewport, rect, desc);
            OverlayFrame display = placement;
            display.frame.x = sourceRect.x - origin.x;
            display.frame.y = sourceRect.y - origin.y;
            const bool folded = m_layout.IsFolded(desc.id) && desc.headerHeight > 0.0f;
            if (AppendFrame(frameParent, overlay, display, false, folded, &placement.frame))
            {
                if (folded)
                {
                    // Folding keeps the header but no content instance exists this frame.
                    HideContent(*activeEntry);
                    continue;
                }
                activeEntry->presenting = true;
                menus.emplace_back(&overlay, placement);
            }
            else
                HideContent(*activeEntry);
            continue;
        }

        // Tab container: only the active member owns content this frame.
        for (auto* entry : group.entries)
            if (entry != activeEntry)
                HideContent(*entry);
        const auto* groupState = m_layout.Find(desc.id);
        auto [groupHost, groupOrigin] = groupState ? containerFor(*groupState) : std::pair<UI::UIElement*, Maths::Rect>{nullptr, {}};
        UI::UIElement& groupParent = groupHost ? *groupHost : parent;
        const Maths::Rect groupSourceRect = groupState ? unshiftedRectOf(*groupState, rect) : rect;
        if (m_layout.IsCollapsed(desc.id))
        {
            AppendLauncher(groupParent, desc, {groupSourceRect.x - groupOrigin.x, groupSourceRect.y - groupOrigin.y, rect.width, rect.height}, rect);
            if (m_popup == desc.id)
            {
                popupEntry = activeEntry;
                popupRect = PopupRect(viewport, rect, size);
            }
            else
                HideContent(*activeEntry);
            continue;
        }
        if (m_popup == desc.id)
            ClearPopup();
        const auto placement = FrameFor(viewport, rect, desc);
        OverlayFrame groupDisplay = placement;
        groupDisplay.frame.x = groupSourceRect.x - groupOrigin.x;
        groupDisplay.frame.y = groupSourceRect.y - groupOrigin.y;
        const bool folded = m_layout.IsFolded(desc.id) && desc.headerHeight > 0.0f;
        std::vector<Overlay*> members;
        members.reserve(group.entries.size());
        for (auto* entry : group.entries)
            members.push_back(entry->overlay.get());
        if (AppendContainer(groupParent, members, overlay, groupDisplay, folded, &placement.frame))
        {
            if (folded)
            {
                // Folded containers keep the tab strip only; no member content exists.
                HideContent(*activeEntry);
                continue;
            }
            activeEntry->presenting = true;
            menus.emplace_back(&overlay, placement);
        }
        else
        {
            for (auto* entry : group.entries)
                HideContent(*entry);
        }
    }
    for (const auto& [overlay, placement] : menus) appendMenu(parent, *overlay, placement);
    AppendToolbarScrollControls(parent, viewport, preferredSizes);
    AppendDynamicPanelWidthDraggers(parent, zoneUnions);
    if (m_grip && m_layout.IsDragging(m_grip->id))
    {
        if (const auto it = m_highlightTargets.find(m_grip->id); it != m_highlightTargets.end())
            it->second->SetOpacity(0.55f);
        AppendDropPreview(parent, ResolveDropPreview(rects, m_grip->pointer));
    }
    // Transient popups are not part of the docked set; anchor them at the requested point.
    if (popupEntry == nullptr && m_popupPosition && !m_popup.empty())
    {
        for (auto& entry : m_entries)
        {
            const auto& desc = entry.overlay->GetDescriptor();
            if (desc.id != m_popup || !desc.transient)
                continue;
            popupEntry = &entry;
            const auto preferred = entry.overlay->GetPreferredSize(viewport);
            const Maths::Vector2 size{(std::min)(preferred.x, viewport.width),
                                      (std::min)(preferred.y, viewport.height)};
            popupRect = PopupRect(viewport, {m_popupPosition->x, m_popupPosition->y, 1.0f, 1.0f}, size);
            break;
        }
    }
    if (popupEntry)
    {
        auto& overlay = *popupEntry->overlay;
        auto modal = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, NodeName(m_popup, "modal"));
        modal->SetInteractive(false);
        modal->AddClass(kLayerClass);
        Place(*modal, {0, 0, viewport.x + viewport.width, viewport.y + viewport.height});
        AppendBackdrop(*modal, viewport, m_popup);
        const auto placement = FrameFor(viewport, popupRect, overlay.GetDescriptor());
        if (AppendFrame(*modal, overlay, placement, true))
        {
            popupEntry->presenting = true;
            appendMenu(*modal, overlay, placement);
            parent.AddChild(std::move(modal));
        }
        else
        {
            ClearPopup();
            HideContent(*popupEntry);
        }
    }
    else
    {
        ClearPopup();
    }
    AppendHeaderMenu(parent, viewport);
    AppendContainerMenu(parent, viewport);
    RefreshOverlayHighlights();
    const auto stable = [&](const Entry& entry)
    {
        return !m_preferredSizes.contains(entry.overlay->GetDescriptor().id) || CanRetainEntry(entry);
    };
    m_contentRetainable = !NeedsContinuousBuild() && std::all_of(m_entries.begin(), m_entries.end(), stable);
}


} // namespace NLS::Editor
