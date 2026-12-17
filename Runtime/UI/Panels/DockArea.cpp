#include "UI/Panels/DockArea.h"

#include "UI/Panels/DockWindow.h"
#include "UI/Panels/PanelView.h"
#include "UI/Panels/Panel.h"
#include "UI/Core/UIModalState.h"
#include "UI/Text/UITextMeasure.h"

#include <Math/Vector2.h>
#include <Debug/Logger.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>

namespace NLS::UI
{
namespace
{
float TabWidthFor(const GUIView& view, const uint16_t fontSize)
{
    //  sizes a tab from its title between 50 and 150 points. A fixed equal division makes a
    // short title take as much room as a long one and clips the long one; measuring is what keeps
    // both usable. An icon adds its width plus the gap before the label.
    const float iconWidth = view.HasTabIcon() ? view.GetTabIcon().width + 6.0f : 0.0f;
    return (std::clamp)(MeasureTextWidth(view.GetTitle(), fontSize) + 22.0f + iconWidth, 50.0f, 150.0f);
}

constexpr float kTabScrollerWidth = 16.0f;
constexpr float kWindowMenuButtonWidth = 16.0f;
constexpr float kTabExtraButtonWidth = 16.0f;
constexpr float kWindowControlButtonWidth = 18.0f;
constexpr float kWindowControlsWidth = kWindowControlButtonWidth * 3.0f;
constexpr float kTabScrollStep = 20.0f;
constexpr float kTabHoldScrollSpeed = 250.0f;
// Only drop targeting extends below the visible tab strip.
constexpr float kDockHeight = 39.0f;
// kMinViewDropDestinationThickness / kMaxViewDropZoneThickness.
constexpr float kMinViewDropDestinationThickness = 100.0f;
constexpr float kMaxViewDropZoneThickness = 300.0f;
constexpr int kTabTextCacheLimit = 256;

bool PointInside(const NLS::Maths::Rect& rect, const NLS::Maths::Vector2 point)
{
    return point.x >= rect.x && point.x < rect.x + rect.width && point.y >= rect.y && point.y < rect.y + rect.height;
}

DockDropZone DropZoneForBounds(const NLS::Maths::Rect& bounds, const NLS::Maths::Vector2 point)
{
    if (!PointInside(bounds, point))
        return DockDropZone::None;
    const float borderWidth = (std::min)(std::round(bounds.width / 3.0f), kMaxViewDropZoneThickness);
    const float borderHeight = (std::min)(std::round(bounds.height / 3.0f), kMaxViewDropZoneThickness);
    const bool left = point.x < bounds.x + borderWidth;
    const bool right = point.x >= bounds.x + bounds.width - borderWidth;
    const bool top = point.y < bounds.y + borderHeight;
    const bool bottom = point.y >= bounds.y + bounds.height - borderHeight;

    const bool horizontal = left || right;
    const bool vertical = top || bottom;
    if (!horizontal && !vertical)
        return DockDropZone::None;

    if (left && bottom)
    {
        const NLS::Maths::Vector2 toCorner{bounds.x - point.x, bounds.y + bounds.height - point.y};
        const NLS::Maths::Vector2 opposite{-borderWidth, borderHeight};
        return (toCorner.x * opposite.y - toCorner.y * opposite.x) < 0.0f ? DockDropZone::Bottom : DockDropZone::Left;
    }
    if (right && bottom)
    {
        const NLS::Maths::Vector2 toCorner{bounds.x + bounds.width - point.x, bounds.y + bounds.height - point.y};
        const NLS::Maths::Vector2 opposite{borderWidth, borderHeight};
        return (toCorner.x * opposite.y - toCorner.y * opposite.x) < 0.0f ? DockDropZone::Right : DockDropZone::Bottom;
    }
    if (left && top)
    {
        const NLS::Maths::Vector2 toCorner{bounds.x - point.x, bounds.y - point.y};
        const NLS::Maths::Vector2 opposite{-borderWidth, -borderHeight};
        return (toCorner.x * opposite.y - toCorner.y * opposite.x) < 0.0f ? DockDropZone::Left : DockDropZone::Top;
    }
    if (right && top)
    {
        const NLS::Maths::Vector2 toCorner{bounds.x + bounds.width - point.x, bounds.y - point.y};
        const NLS::Maths::Vector2 opposite{borderWidth, -borderHeight};
        return (toCorner.x * opposite.y - toCorner.y * opposite.x) < 0.0f ? DockDropZone::Top : DockDropZone::Right;
    }
    if (left)
        return DockDropZone::Left;
    if (right)
        return DockDropZone::Right;
    if (top)
        return DockDropZone::Top;
    return DockDropZone::Bottom;
}

} // namespace

DockArea::DockArea(std::string identity)
    : m_identity(std::move(identity))
{
    //  docks a HostView no smaller than 100x56 points. A panel can raise the floor but it
    // cannot lower it; the dock has to keep its tab strip and content usable.
    SetMinSize({100.0f, 56.0f});
}

void DockArea::SetRect(const NLS::Maths::Rect& rect)
{
    DockView::SetRect(rect);
    UpdatePaneRects();
}

void DockArea::UpdatePaneRects()
{
    const auto& bounds = GetRect();
    const float contentTop = m_tabStripVisible ? m_tabHeight : 0.0f;
    const NLS::Maths::Rect contentRect{bounds.x, bounds.y + contentTop, bounds.width, (std::max)(0.0f, bounds.height - contentTop)};
    for (auto* pane : m_panes)
        if (pane != nullptr)
            pane->SetRect(contentRect);
}

GUIView& DockArea::AddPane(std::unique_ptr<GUIView> pane)
{
    GUIView& reference = *pane;
    m_ownedPanes.push_back(std::move(pane));
    m_panes.push_back(&reference);
    if (m_selected != m_panes.size() - 1u)
        m_lastSelected = m_selected;
    m_selected = m_panes.size() - 1u;
    UpdatePaneSizeConstraints(reference);
    UpdatePaneRects();
    if (m_tabAddedHandler)
        m_tabAddedHandler(reference);
    return reference;
}

void DockArea::AddPane(GUIView& pane)
{
    if (ContainsPane(pane))
        return;
    m_panes.push_back(&pane);
    if (m_selected != m_panes.size() - 1u)
        m_lastSelected = m_selected;
    m_selected = m_panes.size() - 1u;
    UpdatePaneSizeConstraints(pane);
    UpdatePaneRects();
    if (m_tabAddedHandler)
        m_tabAddedHandler(pane);
}

void DockArea::UpdatePaneSizeConstraints(const GUIView& pane)
{
    const auto* panelView = dynamic_cast<const PanelView*>(&pane);
    if (panelView == nullptr)
        return;
    const auto& spec = panelView->GetSourcePanel().GetSpec();
    SetMinSize({(std::max)(GetMinSize().x, spec.minSize.x),
                (std::max)(GetMinSize().y, spec.minSize.y)});
    if (spec.maxSize.x > 0.0f && spec.maxSize.y > 0.0f)
        SetMaxSize(spec.maxSize);
}

bool DockArea::DetachPane(GUIView& view)
{
    const auto found = std::find(m_panes.begin(), m_panes.end(), &view);
    if (found == m_panes.end())
        return false;
    const std::size_t index = static_cast<std::size_t>(found - m_panes.begin());
    if (m_tabRemovedHandler)
        m_tabRemovedHandler(view);
    const bool menuOnView = m_tabMenuPane < m_panes.size() && m_panes[m_tabMenuPane] == &view;
    // Clear window maximize before the pane leaves, because ToggleMaximize validates membership.
    if (m_window != nullptr && m_window->GetMaximizedView() == &view)
        m_window->ToggleMaximize(view);
    m_panes.erase(found);
    if (dynamic_cast<PanelView*>(&view))
    {
        SetMinSize({100.0f, 56.0f});
        SetMaxSize({});
        for (const auto* remaining : m_panes)
            UpdatePaneSizeConstraints(*remaining);
    }
    if (m_panes.empty())
        m_selected = 0u;
    else
    {
        if (index == m_lastSelected)
            m_lastSelected = m_panes.size() - 1u;
        else if (index < m_lastSelected)
            --m_lastSelected;
        if (m_selected == index)
            m_selected = m_lastSelected;
        else
        {
            if (index < m_selected)
                --m_selected;
            m_selected = (std::min)(m_selected, m_panes.size() - 1u);
        }
    }
    if (m_maximizedView == &view)
        m_maximizedView = nullptr;
    if (m_pendingClose == &view)
        m_pendingClose = nullptr;
    if (m_dragView == &view)
        ResetDragState();
    if (menuOnView)
    {
        m_tabMenu.Close();
        m_tabMenuPane = static_cast<std::size_t>(-1);
    }
    return true;
}

std::unique_ptr<GUIView> DockArea::TakePane(GUIView& view)
{
    const auto ownedIt = std::find_if(m_ownedPanes.begin(), m_ownedPanes.end(), [&view](const auto& candidate)
                                      { return candidate.get() == &view; });
    if (ownedIt == m_ownedPanes.end())
        return nullptr;
    auto owned = std::move(*ownedIt);
    m_ownedPanes.erase(ownedIt);
    (void)DetachPane(view);
    return owned;
}

GUIView* DockArea::GetPane(const std::size_t index) const
{
    return index < m_panes.size() ? m_panes[index] : nullptr;
}

std::size_t DockArea::IndexOfPane(const GUIView& view) const
{
    const auto found = std::find(m_panes.begin(), m_panes.end(), &view);
    return found == m_panes.end() ? static_cast<std::size_t>(-1) : static_cast<std::size_t>(found - m_panes.begin());
}

bool DockArea::ContainsPane(const GUIView& view) const
{
    return std::find(m_panes.begin(), m_panes.end(), &view) != m_panes.end();
}

bool DockArea::Select(const std::size_t index)
{
    if (index >= m_panes.size())
        return false;
    if (m_selected != index)
        m_lastSelected = m_selected;
    m_selected = index;
    EnsureTabVisible(index);
    return true;
}

void DockArea::EnsureTabVisible(const std::size_t index)
{
    if (!m_tabStripVisible || index >= m_panes.size() || GetRect().width <= 0.0f)
        return;
    const auto layout = ComputeTabStrip(false);
    const auto& bounds = GetRect();
    float tabX = bounds.x;
    for (std::size_t previous = 0u; previous < index; ++previous)
        tabX += TabWidth(previous);
    const float tabWidth = TabWidth(index);
    const float visibleLeft = bounds.x;
    const float visibleRight = bounds.x + layout.visibleWidth;
    const float drawnLeft = tabX - m_tabScrollOffset;
    const float drawnRight = drawnLeft + tabWidth;
    if (drawnLeft < visibleLeft)
        m_tabScrollOffset = (std::max)(0.0f, m_tabScrollOffset - (visibleLeft - drawnLeft));
    else if (drawnRight > visibleRight)
        m_tabScrollOffset = (std::min)(layout.maxScrollOffset,
                                       m_tabScrollOffset + (drawnRight - visibleRight));
    NormalizeTabScrollOffset();
}

GUIView* DockArea::GetSelected() const
{
    return m_panes.empty() ? nullptr : m_panes[(std::min)(m_selected, m_panes.size() - 1u)];
}

GUIView* DockArea::GetSelectedAt(const NLS::Maths::Vector2 point) const
{
    return PointInside(GetRect(), point) ? GetSelected() : nullptr;
}

GUIView* DockArea::FindPointerInteractionPane(const uint32_t pointerId) const
{
    for (const auto* pane : m_panes)
    {
        if (pane == nullptr)
            continue;
        auto* panelView = dynamic_cast<PanelView*>(const_cast<GUIView*>(pane));
        if (panelView != nullptr && panelView->GetSourcePanel().HasActivePointerInteraction(pointerId))
            return const_cast<GUIView*>(pane);
    }
    return nullptr;
}

bool DockArea::HasActivePointerInteraction(const uint32_t pointerId) const
{
    // A held tab scroller keeps receiving moves/up even when the pointer leaves the strip; the
    // host uses this to route the release back to this area.
    return m_holdScrollDirection != 0.0f || FindPointerInteractionPane(pointerId) != nullptr;
}

void DockArea::SetTabStripVisible(const bool visible)
{
    m_tabStripVisible = visible;
    UpdatePaneRects();
}

void DockArea::SetTabHeight(const float height)
{
    m_tabHeight = (std::max)(0.0f, height);
    UpdatePaneRects();
}

void DockArea::SetTabFontSize(const uint16_t pixelSize)
{
    m_tabFontSize = (std::max)(uint16_t{1u}, pixelSize);
}

float DockArea::TabWidth(const std::size_t index) const
{
    if (index >= m_panes.size() || m_panes[index] == nullptr)
        return 50.0f;
    return TabWidthFor(*m_panes[index], m_tabFontSize);
}

float DockArea::TabContentWidth() const
{
    float width = 0.0f;
    for (const auto* view : m_panes)
        width += view != nullptr ? TabWidthFor(*view, m_tabFontSize) : 50.0f;
    return width;
}

float DockArea::ExtraButtonsWidth() const
{
    float width = 0.0f;
    for (const auto& button : m_tabExtraButtons)
        width += (std::max)(1.0f, button.width);
    return width;
}

std::string DockArea::TabDisplayText(const GUIView& view, const float availableWidth) const
{
    const bool unsaved = view.HasUnsavedChanges();
    const std::string& title = view.GetTitle();
    const std::string key = title + '\x1f' + (unsaved ? '1' : '0') + '\x1f' + std::to_string(static_cast<int>(std::round(availableWidth)));
    const auto cached = m_tabTextCache.find(key);
    if (cached != m_tabTextCache.end())
        return cached->second;

    std::string display = title + (unsaved ? "*" : "");
    if (MeasureTextWidth(display, m_tabFontSize) > availableWidth && !title.empty())
    {
        if (unsaved)
        {
            // Reserve room for the marker: a truncated title keeps the '*' at the end, exactly
            // like GetTruncatedTabContent.
            const float markerWidth = MeasureTextWidth("*", m_tabFontSize);
            const float titleWidth = (std::max)(1.0f, availableWidth - markerWidth);
            display = ElideToWidth(title, titleWidth, m_tabFontSize) + "*";
        }
        else
        {
            display = ElideToWidth(title, availableWidth, m_tabFontSize);
        }
    }

    if (m_tabTextCache.size() >= static_cast<std::size_t>(kTabTextCacheLimit))
        m_tabTextCache.clear();
    m_tabTextCache.emplace(key, display);
    return display;
}

DockArea::TabStripLayout DockArea::ComputeTabStrip(const bool includePreview) const
{
    TabStripLayout layout;
    const NLS::Maths::Rect& bounds = GetRect();
    const bool dragging = includePreview && m_draggingTab && m_dragView != nullptr && ContainsPane(*m_dragView);
    const bool external = m_externalDropPreview;
    const float dragWidth = dragging ? TabWidthFor(*m_dragView, m_tabFontSize) : (external ? m_externalDragTabWidth : 0.0f);
    const bool hasPlaceholder = includePreview && m_hasPreviewTab && m_previewTabIndex != static_cast<std::size_t>(-1) && (dragging || external);

    float content = hasPlaceholder ? dragWidth : 0.0f;
    for (const auto* view : m_panes)
    {
        if (dragging && view == m_dragView)
            continue;
        content += view != nullptr ? TabWidthFor(*view, m_tabFontSize) : 50.0f;
    }

    const float controlsWidth = m_showWindowControls ? kWindowControlsWidth : 0.0f;
    const float menuWidth = m_showWindowMenuButton ? kWindowMenuButtonWidth : 0.0f;
    const float extraWidth = ExtraButtonsWidth();
    const float tabAreaWidth = (std::max)(0.0f, bounds.width - menuWidth - extraWidth - controlsWidth);
    layout.overflow = content > tabAreaWidth;
    layout.visibleWidth = tabAreaWidth;
    layout.maxScrollOffset = (std::max)(0.0f, content - layout.visibleWidth);
    const float offset = (std::clamp)(m_tabScrollOffset, 0.0f, layout.maxScrollOffset);
    float x = bounds.x - offset;
    layout.hasPlaceholder = hasPlaceholder;
    std::size_t drawn = 0u;
    for (std::size_t index = 0u; index < m_panes.size(); ++index)
    {
        const auto* view = m_panes[index];
        if (dragging && view == m_dragView)
            continue;
        if (hasPlaceholder && drawn == m_previewTabIndex)
        {
            layout.placeholder = {x, bounds.y, dragWidth, m_tabHeight};
            x += dragWidth;
        }
        const float width = view != nullptr ? TabWidthFor(*view, m_tabFontSize) : 50.0f;
        layout.tabs.push_back({x, bounds.y, width, m_tabHeight});
        layout.viewIndices.push_back(index);
        x += width;
        ++drawn;
    }
    if (hasPlaceholder && m_previewTabIndex >= drawn)
    {
        layout.placeholder = {x, bounds.y, dragWidth, m_tabHeight};
        x += dragWidth;
    }
    if (m_showWindowMenuButton)
        layout.menuButton = {bounds.x + bounds.width - controlsWidth - kWindowMenuButtonWidth, bounds.y, kWindowMenuButtonWidth, m_tabHeight};
    if (offset > 0.0f)
        layout.previousArrow = {bounds.x, bounds.y, kTabScrollerWidth, m_tabHeight};
    if (offset < layout.maxScrollOffset)
        layout.nextArrow = {bounds.x + tabAreaWidth - kTabScrollerWidth, bounds.y, kTabScrollerWidth, m_tabHeight};
    return layout;
}

bool DockArea::HandleTabScrollerClick(const NLS::Maths::Vector2 point)
{
    if (!HandleTabScrollerPress(point))
        return false;
    m_holdScrollDirection = 0.0f;
    return true;
}

bool DockArea::HandleTabScrollerPress(const NLS::Maths::Vector2 point)
{
    if (!m_tabStripVisible || m_panes.empty())
        return false;
    const auto layout = ComputeTabStrip();
    const auto inside = [point](const NLS::Maths::Rect& rect)
    {
        return rect.width > 0.0f && point.x >= rect.x && point.x < rect.x + rect.width && point.y >= rect.y && point.y < rect.y + rect.height;
    };
    if (inside(layout.nextArrow) && m_tabScrollOffset < layout.maxScrollOffset)
    {
        m_tabScrollOffset = (std::min)(layout.maxScrollOffset, m_tabScrollOffset + kTabScrollStep);
        m_holdScrollDirection = 2.0f;
        m_holdScrollTimestamp = std::chrono::steady_clock::now();
        return true;
    }
    if (inside(layout.previousArrow) && m_tabScrollOffset > 0.0f)
    {
        m_tabScrollOffset = (std::max)(0.0f, m_tabScrollOffset - kTabScrollStep);
        m_holdScrollDirection = -2.0f;
        m_holdScrollTimestamp = std::chrono::steady_clock::now();
        return true;
    }
    return false;
}

void DockArea::AdvanceHeldTabScroll()
{
    if (m_holdScrollDirection == 0.0f)
        return;
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::chrono::duration<float>(now - m_holdScrollTimestamp).count();
    m_holdScrollTimestamp = now;
    if (dt <= 0.0f)
        return;
    const auto layout = ComputeTabStrip();
    m_tabScrollOffset = (std::clamp)(m_tabScrollOffset + m_holdScrollDirection * dt * kTabHoldScrollSpeed,
                                     0.0f,
                                     layout.maxScrollOffset);
    if (layout.maxScrollOffset <= 0.0f || (m_holdScrollDirection < 0.0f && m_tabScrollOffset <= 0.0f) || (m_holdScrollDirection > 0.0f && m_tabScrollOffset >= layout.maxScrollOffset))
        m_holdScrollDirection = 0.0f;
}

void DockArea::NormalizeTabScrollOffset()
{
    if (!m_tabStripVisible)
    {
        m_tabScrollOffset = 0.0f;
        m_holdScrollDirection = 0.0f;
        return;
    }
    const auto bounds = GetRect();
    const float controlsWidth = m_showWindowControls ? kWindowControlsWidth : 0.0f;
    const float menuWidth = m_showWindowMenuButton ? kWindowMenuButtonWidth : 0.0f;
    const float extraWidth = ExtraButtonsWidth();
    const float visible = (std::max)(0.0f, bounds.width - menuWidth - extraWidth - controlsWidth);
    const float maxOffset = (std::max)(0.0f, TabContentWidth() - visible);
    m_tabScrollOffset = (std::clamp)(m_tabScrollOffset, 0.0f, maxOffset);
    if (maxOffset <= 0.0f)
        m_holdScrollDirection = 0.0f;
}

NLS::Maths::Rect DockArea::GetTabRect(const std::size_t index) const
{
    if (!m_tabStripVisible || index >= m_panes.size() || GetRect().width <= 0.0f)
        return {};
    const auto layout = ComputeTabStrip(false);
    return layout.tabs[index];
}

std::size_t DockArea::HitTestTab(const NLS::Maths::Vector2 point) const
{
    if (!m_tabStripVisible || m_panes.empty())
        return static_cast<std::size_t>(-1);
    const auto& bounds = GetRect();
    if (!PointInside(bounds, point) || point.y >= bounds.y + m_tabHeight)
        return static_cast<std::size_t>(-1);
    const auto layout = ComputeTabStrip();
    const auto inside = [point](const NLS::Maths::Rect& rect)
    {
        return rect.width > 0.0f && point.x >= rect.x && point.x < rect.x + rect.width && point.y >= rect.y && point.y < rect.y + rect.height;
    };
    if (inside(layout.menuButton) || inside(layout.previousArrow) || inside(layout.nextArrow))
        return static_cast<std::size_t>(-1);
    for (std::size_t extra = 0u; extra < m_tabExtraButtons.size(); ++extra)
        if (inside(GetTabExtraButtonRect(extra)))
            return static_cast<std::size_t>(-1);
    if (m_showWindowControls)
    {
        for (int control = 0; control < 3; ++control)
            if (inside(GetWindowControlRect(static_cast<WindowControl>(control))))
                return static_cast<std::size_t>(-1);
    }
    for (std::size_t index = 0u; index < layout.tabs.size(); ++index)
    {
        const auto& tab = layout.tabs[index];
        if (point.x >= tab.x && point.x < tab.x + tab.width && point.y >= tab.y && point.y < tab.y + tab.height)
            return index < layout.viewIndices.size() ? layout.viewIndices[index] : static_cast<std::size_t>(-1);
    }
    return static_cast<std::size_t>(-1);
}

bool DockArea::SelectAt(const NLS::Maths::Vector2 point)
{
    const auto index = HitTestTab(point);
    if (index == static_cast<std::size_t>(-1) || index >= m_panes.size())
        return false;
    return Select(index);
}

void DockArea::SetTabExtraButtons(std::vector<TabExtraButton> buttons)
{
    const bool sameLayout = std::equal(buttons.begin(), buttons.end(), m_tabExtraButtons.begin(), m_tabExtraButtons.end(), [](const auto& next, const auto& current)
                                       { return next.id == current.id && next.width == current.width; });
    m_tabExtraButtons = std::move(buttons);
    if (sameLayout)
        return;
    m_tabTextCache.clear();
    NormalizeTabScrollOffset();
}

NLS::Maths::Rect DockArea::GetTabExtraButtonRect(const std::size_t index) const
{
    if (index >= m_tabExtraButtons.size() || !m_tabStripVisible)
        return {};
    const auto& bounds = GetRect();
    const float controlsWidth = m_showWindowControls ? kWindowControlsWidth : 0.0f;
    const float menuWidth = m_showWindowMenuButton ? kWindowMenuButtonWidth : 0.0f;
    const float right = bounds.x + bounds.width - controlsWidth - menuWidth;
    // WindowAction.width: each button reserves its own width, laid out left-to-right and
    // ending at the window menu button.
    const float extraWidth = ExtraButtonsWidth();
    float left = right - extraWidth;
    for (std::size_t slot = 0u; slot < m_tabExtraButtons.size(); ++slot)
    {
        const float width = (std::max)(1.0f, m_tabExtraButtons[slot].width);
        if (slot == index)
            return {left, bounds.y, width, m_tabHeight};
        left += width;
    }
    return {};
}

NLS::Maths::Rect DockArea::GetWindowControlRect(const WindowControl control) const
{
    if (!m_showWindowControls || GetRect().width <= 0.0f)
        return {};
    const auto& bounds = GetRect();
    const float left = bounds.x + bounds.width - kWindowControlsWidth + kWindowControlButtonWidth * static_cast<float>(static_cast<int>(control));
    return {left, bounds.y, kWindowControlButtonWidth, m_tabHeight};
}

bool DockArea::HandleWindowControlPress(const NLS::Maths::Vector2 point)
{
    if (!m_showWindowControls || !m_windowControlHandler)
        return false;
    for (int index = 0; index < 3; ++index)
    {
        const auto rect = GetWindowControlRect(static_cast<WindowControl>(index));
        if (rect.width <= 0.0f || point.x < rect.x || point.x >= rect.x + rect.width || point.y < rect.y || point.y >= rect.y + rect.height)
            continue;
        m_windowControlHandler(static_cast<WindowControl>(index));
        return true;
    }
    return false;
}

void DockArea::CollectTitleBarInteractiveRects(std::vector<NLS::Maths::Rect>& out) const
{
    if (!m_tabStripVisible || GetRect().width <= 0.0f)
        return;
    const auto layout = ComputeTabStrip();
    const auto& bounds = GetRect();
    const float visibleLeft = bounds.x;
    const float visibleRight = bounds.x + layout.visibleWidth;
    out.reserve(out.size() + layout.tabs.size() + m_tabExtraButtons.size() + 3u);
    for (const auto& tab : layout.tabs)
    {
        // A scrolled-off tab keeps its absolute rect; clip it to the visible tab area so the host
        // never publishes a native hit region outside the strip.
        const float left = (std::max)(tab.x, visibleLeft);
        const float right = (std::min)(tab.x + tab.width, visibleRight);
        if (right > left)
            out.push_back({left, tab.y, right - left, tab.height});
    }
    for (std::size_t index = 0u; index < m_tabExtraButtons.size(); ++index)
        out.push_back(GetTabExtraButtonRect(index));
    if (layout.previousArrow.width > 0.0f)
        out.push_back(layout.previousArrow);
    if (layout.nextArrow.width > 0.0f)
        out.push_back(layout.nextArrow);
    if (layout.menuButton.width > 0.0f)
        out.push_back(layout.menuButton);
    if (m_showWindowControls)
    {
        for (int index = 0; index < 3; ++index)
            out.push_back(GetWindowControlRect(static_cast<WindowControl>(index)));
    }
}

bool DockArea::HandleTabExtraButtonPress(const NLS::Maths::Vector2 point)
{
    for (std::size_t index = 0u; index < m_tabExtraButtons.size(); ++index)
    {
        const auto rect = GetTabExtraButtonRect(index);
        if (rect.width <= 0.0f || point.x < rect.x || point.x >= rect.x + rect.width || point.y < rect.y || point.y >= rect.y + rect.height)
            continue;
        if (m_tabExtraButtons[index].onClick)
            m_tabExtraButtons[index].onClick();
        return true;
    }
    return false;
}

void DockArea::UpdateExternalTabHover(const NLS::Maths::Vector2 point, const bool dragging)
{
    if (!dragging || !m_tabStripVisible || UI::UIModalState::IsModal())
    {
        ClearExternalTabHover();
        return;
    }
    const auto tab = HitTestTab(point);
    if (tab == static_cast<std::size_t>(-1) || tab == m_selected)
    {
        ClearExternalTabHover();
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (tab != m_pendingExternalTab)
    {
        m_pendingExternalTab = tab;
        m_pendingExternalTabSince = now;
        return;
    }
    if (now - m_pendingExternalTabSince >= std::chrono::milliseconds(250))
    {
        (void)Select(tab);
        ClearExternalTabHover();
    }
}

void DockArea::ClearExternalTabHover()
{
    m_pendingExternalTab = static_cast<std::size_t>(-1);
    m_pendingExternalTabSince = {};
}

void DockArea::DrawTabStripChrome(NLS::UI::UIDrawSnapshot& snapshot,
                                  std::vector<NLS::UI::UIDrawTextRun>& textRuns) const
{
    if (!m_tabStripVisible || m_tabHeight <= 0.0f || GetRect().width <= 0.0f)
        return;
    const auto& bounds = GetRect();
    snapshot.AddQuad(bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + m_tabHeight, {0.145f, 0.15f, 0.17f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 0u);
    snapshot.AddQuad(bounds.x, bounds.y + m_tabHeight - 1.0f, bounds.x + bounds.width, bounds.y + m_tabHeight, {0.06f, 0.06f, 0.07f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 2u);
    const auto layout = ComputeTabStrip();
    const float stripLeft = bounds.x;
    const float stripRight = bounds.x + layout.visibleWidth;
    for (std::size_t index = 0u; index < layout.tabs.size(); ++index)
    {
        const auto& tab = layout.tabs[index];
        const std::size_t viewIndex = index < layout.viewIndices.size() ? layout.viewIndices[index] : static_cast<std::size_t>(-1);
        if (viewIndex >= m_panes.size() || m_panes[viewIndex] == nullptr)
            continue;
        const float visibleLeft = (std::max)(tab.x, stripLeft);
        const float visibleRight = (std::min)(tab.x + tab.width, stripRight);
        if (visibleRight - visibleLeft < 2.0f)
            continue;
        const bool fullyVisible = tab.x >= stripLeft - 0.5f && tab.x + tab.width <= stripRight + 0.5f;
        const bool selected = viewIndex == (std::min)(m_selected, m_panes.size() - 1u);
        const bool active = m_panes[viewIndex]->IsFocused();
        const float shade = selected ? (active ? 0.265f : 0.235f) : 0.185f;
        snapshot.AddQuad(visibleLeft, tab.y, visibleRight, tab.y + tab.height, {shade, shade, shade, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 1u);
        if (index == 0u && fullyVisible)
            snapshot.AddQuad(visibleLeft, tab.y, visibleLeft + 2.0f, tab.y + tab.height, {0.30f, 0.31f, 0.34f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 2u);
        snapshot.AddQuad(visibleLeft, tab.y + tab.height - 2.0f, visibleRight, tab.y + tab.height, {0.28f, 0.52f, 0.86f, (selected || active) ? 1.0f : 0.35f}, NLS::UI::UIClipIndexNone, 0u, 2u);
        if (fullyVisible)
            snapshot.AddQuad(visibleRight - 1.0f, tab.y, visibleRight, tab.y + tab.height, {0.10f, 0.10f, 0.12f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 2u);
        if (!fullyVisible)
            continue;

        float textLeft = tab.x + 8.0f;
        float textAvailable = tab.width - 18.0f;
        if (const auto& icon = m_panes[viewIndex]->GetTabIcon(); m_panes[viewIndex]->HasTabIcon())
        {
            const float iconX = tab.x + 6.0f;
            const float iconY = tab.y + (m_tabHeight - icon.height) * 0.5f;
            snapshot.AddTexturedQuad(iconX, iconY, iconX + icon.width, iconY + icon.height, icon.uvMin, icon.uvMax, {1.0f, 1.0f, 1.0f, 1.0f}, NLS::UI::UIClipIndexNone, icon.textureId, 3u, icon.textureGeneration);
            textLeft = iconX + icon.width + 4.0f;
            textAvailable = (std::max)(1.0f, tab.x + tab.width - 8.0f - textLeft);
        }

        NLS::UI::UIDrawTextRun run;
        run.text = TabDisplayText(*m_panes[viewIndex], (std::max)(1.0f, textAvailable));
        run.x = textLeft;
        run.y = tab.y + 4.0f;
        run.width = (std::max)(1.0f, textAvailable);
        run.height = m_tabHeight;
        run.fontSize = static_cast<float>(m_tabFontSize);
        run.fontPixelSize = m_tabFontSize;
        run.color = (selected || active) ? std::array<float, 4>{0.95f, 0.95f, 0.96f, 1.0f} : std::array<float, 4>{0.74f, 0.75f, 0.77f, 1.0f};
        run.clipIndex = NLS::UI::UIClipIndexNone;
        run.sortKey = 3u;
        run.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
        textRuns.push_back(std::move(run));
    }

    for (std::size_t extra = 0u; extra < m_tabExtraButtons.size(); ++extra)
    {
        const auto rect = GetTabExtraButtonRect(extra);
        if (rect.width <= 0.0f)
            continue;
        const auto& button = m_tabExtraButtons[extra];
        const std::array<float, 4> background = button.active ? std::array<float, 4>{0.28f, 0.52f, 0.86f, 1.0f} : std::array<float, 4>{0.20f, 0.205f, 0.23f, 1.0f};
        snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height, background, NLS::UI::UIClipIndexNone, 0u, 1u);
        if (const auto& icon = button.icon; icon.textureId != 0u)
        {
            const float size = (std::min)({14.0f, rect.width, rect.height});
            const float x = rect.x + (rect.width - size) * 0.5f;
            const float y = rect.y + (rect.height - size) * 0.5f;
            snapshot.AddTexturedQuad(x, y, x + size, y + size, {icon.uvMin.x, icon.uvMin.y}, {icon.uvMax.x, icon.uvMax.y}, {icon.tint.r, icon.tint.g, icon.tint.b, icon.tint.a}, UIClipIndexNone, icon.textureId, 4u, icon.textureGeneration);
        }
        else if (!button.glyph.empty())
        {
            NLS::UI::UIDrawTextRun glyph;
            glyph.text = button.glyph;
            glyph.x = rect.x + 4.0f;
            glyph.y = rect.y + 4.0f;
            glyph.width = rect.width - 6.0f;
            glyph.height = m_tabHeight;
            glyph.fontSize = static_cast<float>(m_tabFontSize);
            glyph.fontPixelSize = m_tabFontSize;
            glyph.color = {0.92f, 0.92f, 0.94f, 1.0f};
            glyph.clipIndex = NLS::UI::UIClipIndexNone;
            glyph.sortKey = 4u;
            glyph.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
            textRuns.push_back(std::move(glyph));
        }
    }

    if (m_showWindowMenuButton && layout.menuButton.width > 0.0f)
    {
        const std::array<float, 4> button{0.20f, 0.205f, 0.23f, 1.0f};
        const auto& rect = layout.menuButton;
        snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height, button, NLS::UI::UIClipIndexNone, 0u, 1u);
        // Three 2px dots keep the glyph independent of font coverage
        // menu button's compact vertical ellipsis.
        const float dotX = rect.x + rect.width * 0.5f - 1.0f;
        for (int dot = 0; dot < 3; ++dot)
        {
            const float dotY = rect.y + rect.height * 0.5f - 5.0f + dot * 4.0f;
            snapshot.AddQuad(dotX, dotY, dotX + 2.0f, dotY + 2.0f, {0.80f, 0.81f, 0.83f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 2u);
        }
    }

    if (m_showWindowControls)
    {
        const std::array<float, 4> icon{0.80f, 0.81f, 0.83f, 1.0f};
        for (int index = 0; index < 3; ++index)
        {
            const auto rect = GetWindowControlRect(static_cast<WindowControl>(index));
            if (rect.width <= 0.0f)
                continue;
            const float centreX = rect.x + rect.width * 0.5f;
            const float centreY = rect.y + rect.height * 0.5f;
            if (index == static_cast<int>(WindowControl::Minimize))
            {
                snapshot.AddQuad(centreX - 4.0f, centreY, centreX + 4.0f, centreY + 1.0f, icon, NLS::UI::UIClipIndexNone, 0u, 2u);
            }
            else if (index == static_cast<int>(WindowControl::Maximize))
            {
                snapshot.AddQuad(centreX - 4.0f, centreY - 4.0f, centreX + 4.0f, centreY - 3.0f, icon, NLS::UI::UIClipIndexNone, 0u, 2u);
                snapshot.AddQuad(centreX - 4.0f, centreY + 3.0f, centreX + 4.0f, centreY + 4.0f, icon, NLS::UI::UIClipIndexNone, 0u, 2u);
                snapshot.AddQuad(centreX - 4.0f, centreY - 4.0f, centreX - 3.0f, centreY + 4.0f, icon, NLS::UI::UIClipIndexNone, 0u, 2u);
                snapshot.AddQuad(centreX + 3.0f, centreY - 4.0f, centreX + 4.0f, centreY + 4.0f, icon, NLS::UI::UIClipIndexNone, 0u, 2u);
            }
            else
            {
                // The close mark uses the atlas glyph rather than diagonals, which the quad-only
                // snapshot cannot express without a rotated shape.
                NLS::UI::UIDrawTextRun close;
                close.text = "x";
                close.x = centreX - 3.0f;
                close.y = rect.y + 3.0f;
                close.width = 8.0f;
                close.height = m_tabHeight;
                close.fontSize = static_cast<float>(m_tabFontSize);
                close.fontPixelSize = m_tabFontSize;
                close.color = {0.90f, 0.90f, 0.92f, 1.0f};
                close.clipIndex = NLS::UI::UIClipIndexNone;
                close.sortKey = 4u;
                close.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
                textRuns.push_back(std::move(close));
            }
        }
    }

    {
        const std::array<float, 4> button{0.20f, 0.205f, 0.23f, 1.0f};
        const std::array<float, 4> border{0.30f, 0.31f, 0.34f, 1.0f};
        for (const auto* arrow : {&layout.previousArrow, &layout.nextArrow})
        {
            if (arrow->width <= 0.0f)
                continue;
            snapshot.AddQuad(arrow->x, arrow->y, arrow->x + arrow->width, arrow->y + arrow->height, button, NLS::UI::UIClipIndexNone, 0u, 1u);
            snapshot.AddQuad(arrow->x, arrow->y, arrow->x + arrow->width, arrow->y + 1.0f, border, NLS::UI::UIClipIndexNone, 0u, 2u);
            snapshot.AddQuad(arrow->x, arrow->y + arrow->height - 1.0f, arrow->x + arrow->width, arrow->y + arrow->height, border, NLS::UI::UIClipIndexNone, 0u, 2u);
            NLS::UI::UIDrawTextRun glyph;
            glyph.text = arrow == &layout.previousArrow ? "<" : ">";
            glyph.x = arrow->x + 5.0f;
            glyph.y = arrow->y + 4.0f;
            glyph.width = arrow->width - 8.0f;
            glyph.height = m_tabHeight;
            glyph.fontSize = static_cast<float>(m_tabFontSize);
            glyph.fontPixelSize = m_tabFontSize;
            glyph.color = {0.78f, 0.79f, 0.81f, 1.0f};
            glyph.clipIndex = NLS::UI::UIClipIndexNone;
            glyph.sortKey = 4u;
            glyph.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
            textRuns.push_back(std::move(glyph));
        }
    }
}

bool DockArea::BuildTabStrip(NLS::UI::UIDrawSnapshot& snapshot) const
{
    if (!m_tabStripVisible || m_panes.empty() || GetRect().width <= 0.0f || m_tabHeight <= 0.0f)
        return false;
    std::vector<NLS::UI::UIDrawTextRun> textRuns;
    DrawTabStripChrome(snapshot, textRuns);
    for (auto& run : textRuns)
        snapshot.AddTextRun(std::move(run));
    return true;
}

bool DockArea::BuildPaneFrame(GUIView& view, const NLS::Maths::Rect& contentRect,
                              NLS::UI::UIDrawSnapshot& snapshot, const uint64_t frameId)
{
    const auto previousRect = view.GetRect();
    NLS::Maths::Rect previousPanelRect{};
    Panel* sourcePanel = nullptr;
    if (auto* panelView = dynamic_cast<PanelView*>(&view))
    {
        sourcePanel = &panelView->GetSourcePanel();
        previousPanelRect = sourcePanel->GetRect();
        sourcePanel->SetRect(contentRect);
    }
    view.SetRect({0.0f, 0.0f, contentRect.width, contentRect.height});
    NLS::UI::UIDrawSnapshot pane;
    const bool built = view.BuildFrame(pane, frameId);
    view.SetRect(previousRect);
    if (sourcePanel != nullptr)
        sourcePanel->SetRect(previousPanelRect);
    if (!built)
        return false;

    const uint32_t vertexBase = static_cast<uint32_t>(snapshot.vertices.size());
    const uint32_t indexBase = static_cast<uint32_t>(snapshot.indices.size());
    const uint32_t batchBase = static_cast<uint32_t>(snapshot.batches.size());
    const uint32_t clipBase = static_cast<uint32_t>(snapshot.clips.size());
    snapshot.vertices.insert(snapshot.vertices.end(), pane.vertices.begin(), pane.vertices.end());
    for (size_t i = vertexBase; i < snapshot.vertices.size(); ++i)
    {
        auto& vertex = snapshot.vertices[i];
        vertex.position[0] += contentRect.x;
        vertex.position[1] += contentRect.y;
    }
    snapshot.indices.insert(snapshot.indices.end(), pane.indices.begin(), pane.indices.end());
    snapshot.clips.insert(snapshot.clips.end(), pane.clips.begin(), pane.clips.end());
    for (size_t i = clipBase; i < snapshot.clips.size(); ++i)
    {
        auto& clip = snapshot.clips[i];
        clip.left += contentRect.x;
        clip.right += contentRect.x;
        clip.top += contentRect.y;
        clip.bottom += contentRect.y;
    }
    const auto maskBases = NLS::UI::AppendMaskData(snapshot, pane);
    for (size_t layerIndex = maskBases.layerBase; layerIndex < snapshot.maskLayers.size(); ++layerIndex)
    {
        auto& layer = snapshot.maskLayers[layerIndex];
        layer.rect.left += contentRect.x;
        layer.rect.right += contentRect.x;
        layer.rect.top += contentRect.y;
        layer.rect.bottom += contentRect.y;
    }
    snapshot.batches.insert(snapshot.batches.end(), pane.batches.begin(), pane.batches.end());
    for (size_t i = batchBase; i < snapshot.batches.size(); ++i)
    {
        auto& batch = snapshot.batches[i];
        batch.firstVertex += vertexBase;
        batch.firstIndex += indexBase;
        if (batch.clipIndex != NLS::UI::UIClipIndexNone)
            batch.clipIndex += clipBase;
        batch.maskStackIndex = NLS::UI::RemapMaskStackIndex(batch.maskStackIndex, maskBases.stackBase);
    }
    for (auto& run : pane.textRuns)
    {
        run.batchAnchor += batchBase;
        run.x += contentRect.x;
        run.y += contentRect.y;
        if (run.clipIndex != NLS::UI::UIClipIndexNone)
            run.clipIndex += clipBase;
        run.maskStackIndex = NLS::UI::RemapMaskStackIndex(run.maskStackIndex, maskBases.stackBase);
        snapshot.textRuns.push_back(std::move(run));
    }
    snapshot.diagnostics.nodeCount += pane.diagnostics.nodeCount;
    snapshot.diagnostics.visibleNodeCount += pane.diagnostics.visibleNodeCount;
    snapshot.diagnostics.batchCount = static_cast<uint32_t>(snapshot.batches.size());
    snapshot.diagnostics.clipCount = static_cast<uint32_t>(snapshot.clips.size());
    snapshot.diagnostics.maskLayerCount = static_cast<uint32_t>(snapshot.maskLayers.size());
    snapshot.diagnostics.maskStackCount = static_cast<uint32_t>(snapshot.maskStacks.size());
    return true;
}

bool DockArea::BuildMaximizedFrame(GUIView& view, NLS::UI::UIDrawSnapshot& snapshot,
                                   const uint64_t frameId)
{
    const auto& bounds = GetRect();
    const float tabHeight = m_tabStripVisible ? m_tabHeight : 0.0f;
    std::vector<NLS::UI::UIDrawTextRun> tabTextRuns;
    if (tabHeight > 0.0f)
    {
        snapshot.AddQuad(bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + tabHeight, {0.145f, 0.15f, 0.17f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 0u);
        snapshot.AddQuad(bounds.x, bounds.y + tabHeight - 1.0f, bounds.x + bounds.width, bounds.y + tabHeight, {0.06f, 0.06f, 0.07f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 2u);
        const float width = TabWidthFor(view, m_tabFontSize);
        snapshot.AddQuad(bounds.x, bounds.y, bounds.x + width, bounds.y + tabHeight, {0.235f, 0.235f, 0.235f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 1u);
        snapshot.AddQuad(bounds.x, bounds.y + tabHeight - 2.0f, bounds.x + width, bounds.y + tabHeight, {0.28f, 0.52f, 0.86f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 2u);
        NLS::UI::UIDrawTextRun run;
        run.text = TabDisplayText(view, (std::max)(1.0f, width - 16.0f));
        run.x = bounds.x + 8.0f;
        run.y = bounds.y + 4.0f;
        run.width = (std::max)(1.0f, width - 16.0f);
        run.height = tabHeight;
        run.fontSize = static_cast<float>(m_tabFontSize);
        run.fontPixelSize = m_tabFontSize;
        run.color = {0.95f, 0.95f, 0.96f, 1.0f};
        run.clipIndex = NLS::UI::UIClipIndexNone;
        run.sortKey = 3u;
        run.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
        tabTextRuns.push_back(std::move(run));
    }

    const NLS::Maths::Rect contentRect{bounds.x, bounds.y + tabHeight, bounds.width, (std::max)(0.0f, bounds.height - tabHeight)};
    const bool built = BuildPaneFrame(view, contentRect, snapshot, frameId);
    for (auto& run : tabTextRuns)
    {
        run.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
        uint64_t highestSortKey = 0u;
        for (const auto& batch : snapshot.batches)
            highestSortKey = (std::max)(highestSortKey, batch.sortKey);
        run.sortKey = highestSortKey == (std::numeric_limits<uint64_t>::max)() ? highestSortKey : highestSortKey + 1u;
        snapshot.AddTextRun(std::move(run));
    }
    if (m_tabMenu.IsOpen())
        DrawTabMenu(snapshot);
    return built;
}

bool DockArea::BuildFrame(NLS::UI::UIDrawSnapshot& snapshot, const uint64_t frameId)
{
    m_tabMenu.Tick();
    if (m_panes.empty())
    {
        if (!m_tabStripVisible || m_tabHeight <= 0.0f)
            return false;
        const auto& bounds = GetRect();
        snapshot.AddQuad(bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + m_tabHeight, {0.145f, 0.15f, 0.17f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 0u);
        const float width = (std::min)(100.0f, bounds.width);
        snapshot.AddQuad(bounds.x, bounds.y, bounds.x + width, bounds.y + m_tabHeight - 1.0f, {0.235f, 0.235f, 0.235f, 1.0f}, NLS::UI::UIClipIndexNone, 0u, 1u);
        NLS::UI::UIDrawTextRun run;
        run.text = "Failed to load";
        run.x = bounds.x + 8.0f;
        run.y = bounds.y + 4.0f;
        run.width = (std::max)(1.0f, width - 16.0f);
        run.height = m_tabHeight;
        run.fontSize = static_cast<float>(m_tabFontSize);
        run.fontPixelSize = m_tabFontSize;
        run.color = {0.82f, 0.82f, 0.84f, 1.0f};
        run.clipIndex = NLS::UI::UIClipIndexNone;
        run.sortKey = 3u;
        run.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
        snapshot.AddTextRun(std::move(run));
        return true;
    }
    if (m_maximizedView != nullptr && ContainsPane(*m_maximizedView))
        return BuildMaximizedFrame(*m_maximizedView, snapshot, frameId);

    AdvanceHeldTabScroll();
    NormalizeTabScrollOffset();
    const auto& bounds = GetRect();
    const float tabHeight = m_tabStripVisible ? m_tabHeight : 0.0f;
    std::vector<NLS::UI::UIDrawTextRun> tabTextRuns;
    if (tabHeight > 0.0f)
        DrawTabStripChrome(snapshot, tabTextRuns);

    GUIView* selected = GetSelected();
    if (selected == nullptr)
        return false;
    const NLS::Maths::Rect contentRect{bounds.x, bounds.y + tabHeight, bounds.width, (std::max)(0.0f, bounds.height - tabHeight)};
    const bool built = BuildPaneFrame(*selected, contentRect, snapshot, frameId);

    for (auto& run : tabTextRuns)
    {
        run.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
        run.clipIndex = NLS::UI::UIClipIndexNone;
        uint64_t highestSortKey = 0u;
        for (const auto& batch : snapshot.batches)
            highestSortKey = (std::max)(highestSortKey, batch.sortKey);
        run.sortKey = highestSortKey == (std::numeric_limits<uint64_t>::max)() ? highestSortKey : highestSortKey + 1u;
        snapshot.AddTextRun(std::move(run));
    }

    DrawDragFeedback(snapshot);
    DrawTabMenu(snapshot);
    return built || tabHeight > 0.0f;
}

bool DockArea::BuildComposite(NLS::UI::UIDrawSnapshot& snapshot, const uint64_t frameId)
{
    return BuildFrame(snapshot, frameId);
}

bool DockArea::BeginTabDrag(const NLS::Maths::Vector2 point)
{
    if (UI::UIModalState::IsModal())
        return false;
    const auto index = HitTestTab(point);
    if (index == static_cast<std::size_t>(-1))
        return false;
    (void)Select(index);
    if (!IsTabActionAllowed())
        return false;
    m_tabDragArmed = true;
    m_dragPointerId = 0u;
    m_draggingTab = false;
    ClearTransientDragPreview();
    m_dragSource = index;
    m_dragTarget = index;
    m_dragStart = point;
    m_dragPoint = point;
    m_dragView = m_panes[index];
    return true;
}

bool DockArea::UpdateTabDrag(const NLS::Maths::Vector2 point)
{
    if (!m_tabDragArmed || m_dragView == nullptr)
        return false;
    m_dragPoint = point;
    if (!m_draggingTab)
    {
        const float dx = point.x - m_dragStart.x;
        const float dy = point.y - m_dragStart.y;
        if (dx * dx + dy * dy <= 99.0f)
            return true;
        m_draggingTab = true;
        m_lastTabPress = {};
        if (m_tabDraggingHandler && m_dragView != nullptr)
            m_tabDraggingHandler(*m_dragView);
        if (!m_draggingTab || m_dragView == nullptr)
            return true;
    }

    ClearTransientDragPreview();
    NLS::Maths::Rect slot{};
    std::size_t insert = 0u;
    if (GetTabInsertionAt(point, insert, slot))
    {
        // The hit index comes from the original strip and is applied after lifting the pane.
        m_previewTabIndex = (std::min)(insert, m_panes.size() - 1u);
        m_dragTarget = m_previewTabIndex;
        const float width = GetDragTabWidth();
        m_previewTabRect = {point.x - width * 0.25f, slot.y, width, slot.height};
        m_hasPreviewTab = true;
        m_dragTabPreviewSlot = true;
        return true;
    }

    const bool draggingOverOwnPane = ContainsPane(*m_dragView);
    if (draggingOverOwnPane && m_panes.size() <= 1u)
        return true;

    m_previewZone = HitTestPaneDropZone(point);
    if (m_previewZone != DockDropZone::None)
        m_previewRect = GetPaneDropPreviewRect(m_previewZone);
    return true;
}

bool DockArea::EndTabDrag(const NLS::Maths::Vector2 point)
{
    if (!m_tabDragArmed)
        return false;
    m_dragPoint = point;
    if (!m_draggingTab || m_dragView == nullptr)
    {
        ResetDragState();
        return false;
    }

    UpdateTabDrag(point);
    GUIView* dragged = m_dragView;
    if (m_hasPreviewTab && m_previewTabIndex != static_cast<std::size_t>(-1))
    {
        const auto source = IndexOfPane(*dragged);
        const auto insertIndex = m_previewTabIndex;
        if (source != static_cast<std::size_t>(-1) && insertIndex < m_panes.size() && source != insertIndex)
        {
            if (m_tabDetachedHandler)
                m_tabDetachedHandler(*dragged);
            DetachPane(*dragged);
            InsertPane(*dragged, insertIndex);
            ResetDragState();
            return true;
        }
        ResetDragState();
        return false;
    }

    const auto zone = m_previewZone;
    ResetDragState();
    if (zone == DockDropZone::None)
    {
        m_externalDrop.view = dragged;
        m_externalDrop.point = point;
        m_hasExternalDrop = true;
        return true;
    }
    if (m_window == nullptr)
        return false;
    if (m_tabDetachedHandler)
        m_tabDetachedHandler(*dragged);
    const bool docked = m_window->DockPane(*dragged, zone, this);
    if (docked && m_tabAddedHandler)
        m_tabAddedHandler(*dragged);
    return docked;
}

void DockArea::CancelTabDrag()
{
    ResetDragState();
}

void DockArea::ResetDragState()
{
    m_tabDragArmed = false;
    m_draggingTab = false;
    m_dragSource = static_cast<std::size_t>(-1);
    m_dragView = nullptr;
    m_suppressDragGhost = false;
    ClearTransientDragPreview();
}

bool DockArea::GetDragFeedbackRect(NLS::Maths::Rect& out) const
{
    if (!m_draggingTab || m_dragView == nullptr)
        return false;
    if (m_hasPreviewTab)
    {
        out = m_previewTabRect;
        return true;
    }
    if (m_previewZone != DockDropZone::None && m_previewRect.width > 0.0f && m_previewRect.height > 0.0f)
    {
        out = m_previewRect;
        return true;
    }
    return false;
}

bool DockArea::ConsumeExternalDrop(ExternalDropRequest& out)
{
    if (!m_hasExternalDrop)
        return false;
    out = m_externalDrop;
    m_hasExternalDrop = false;
    m_externalDrop = {};
    return true;
}

void DockArea::SetTabMenuHost(std::function<std::vector<std::string>()> addTabProvider,
                              std::function<void(const std::string&)> addTabHandler,
                              std::function<void(Panel&, GenericMenu&)> extendMenu)
{
    m_addTabProvider = std::move(addTabProvider);
    m_addTabHandler = std::move(addTabHandler);
    m_extendTabMenu = std::move(extendMenu);
}

bool DockArea::ConsumeCloseRequest(GUIView*& view)
{
    if (m_pendingClose == nullptr)
        return false;
    view = m_pendingClose;
    m_pendingClose = nullptr;
    return true;
}

void DockArea::ToggleMaximize(GUIView& view)
{
    if (!ContainsPane(view) || (GetMaximizedView() != &view && m_paneCanMaximize && !m_paneCanMaximize(view)))
        return;
    if (m_window != nullptr)
    {
        m_window->ToggleMaximize(view);
        return;
    }
    m_maximizedView = m_maximizedView == &view ? nullptr : &view;
    m_maximizeChanged = true;
}

bool DockArea::IsMaximized() const
{
    if (m_window != nullptr)
        return m_window->IsMaximized();
    return m_maximizedView != nullptr;
}

GUIView* DockArea::GetMaximizedView() const
{
    if (m_window != nullptr)
        return m_window->GetMaximizedView();
    return m_maximizedView;
}

bool DockArea::ConsumeMaximizeChange()
{
    if (m_window != nullptr)
        return m_window->ConsumeMaximizeChange();
    const bool changed = m_maximizeChanged;
    m_maximizeChanged = false;
    return changed;
}

std::vector<std::string> DockArea::GetTabMenuLabels() const
{
    std::vector<std::string> labels;
    for (std::size_t index = 0u; index < m_tabMenu.GetItemCount(); ++index)
        if (const auto* item = m_tabMenu.GetItem(index); item != nullptr && !item->separator)
            labels.push_back(item->label);
    return labels;
}

NLS::Maths::Rect DockArea::GetTabMenuRect() const
{
    return m_tabMenu.GetRect();
}

std::vector<NLS::Maths::Rect> DockArea::GetTabMenuItemRects() const
{
    return m_tabMenu.GetItemRects();
}

std::vector<NLS::Maths::Rect> DockArea::GetTabMenuSubmenuItemRects() const
{
    return m_tabMenu.GetSubmenuItemRects();
}

bool DockArea::IsTabMenuItemEnabled(const std::size_t index) const
{
    return m_tabMenu.IsItemEnabled(index);
}

bool DockArea::IsTabMenuItemChecked(const std::size_t index) const
{
    return m_tabMenu.IsItemChecked(index);
}

bool DockArea::OpenTabMenuAt(const NLS::Maths::Vector2 point)
{
    if (!m_tabStripVisible || UI::UIModalState::IsModal())
        return false;
    const auto pane = HitTestTab(point);
    if (pane == static_cast<std::size_t>(-1))
        return false;
    OpenTabMenuForPane(pane, point);
    return true;
}

void DockArea::OpenTabMenuForPane(const std::size_t pane, const NLS::Maths::Vector2 point)
{
    m_tabMenuPane = pane;
    m_tabMenu.Clear();
    m_tabMenu.SetFontSize(m_tabFontSize);

    const auto addTabs = m_addTabProvider ? m_addTabProvider() : std::vector<std::string>{};
    if (pane < m_panes.size() && m_panes[pane] != nullptr)
    {
        const bool maximized = GetMaximizedView() == m_panes[pane];
        //  disables Maximize for a pane whose parent is a SplitView, and asks the window's
        // CanMaximize() hook before offering the row.
        const bool canMaximizeByLayout = m_window == nullptr || m_window->IsMainWindow();
        const bool canMaximizeByPanel = !m_paneCanMaximize || m_paneCanMaximize(*m_panes[pane]);
        const bool canMaximize = canMaximizeByLayout && canMaximizeByPanel;
        m_tabMenu.AddItem(maximized ? "Restore" : "Maximize", [this, pane]
                          {
                if (pane < m_panes.size() && m_panes[pane] != nullptr)
                    ToggleMaximize(*m_panes[pane]); },
                          maximized,
                          canMaximize);

        const bool closable = IsTabActionAllowed() && IsPaneClosable(*m_panes[pane]);
        m_tabMenu.AddItem("Close Tab", [this, pane]
                          {
                if (pane < m_panes.size() && m_panes[pane] != nullptr &&
                    IsPaneClosable(*m_panes[pane]))
                    m_pendingClose = m_panes[pane]; },
                          false,
                          closable);
        m_tabMenu.AddSeparator();
    }

    if (!addTabs.empty())
    {
        //  groups the available pane types under an "Add Tab" submenu instead of flattening
        // them into the root list.
        std::vector<GenericMenuItem> items;
        items.reserve(addTabs.size());
        for (const auto& name : addTabs)
        {
            GenericMenuItem item;
            item.label = name;
            item.action = [this, name]
            {
                if (m_addTabHandler)
                    m_addTabHandler(name);
            };
            items.push_back(std::move(item));
        }
        m_tabMenu.AddSubmenu("Add Tab", std::move(items));
        m_tabMenu.AddSeparator();
    }

    if (pane < m_panes.size() && m_panes[pane] != nullptr)
    {
        if (auto* panelView = dynamic_cast<PanelView*>(m_panes[pane]))
        {
            // AddWindowActionMenu: each window action with a menuPath contributes a row,
            // ordered by priority and filtered by its validate handler.
            auto actions = panelView->GetSourcePanel().GetWindowActions();
            std::stable_sort(actions.begin(), actions.end(), [](const Panel::WindowActionButton& lhs, const Panel::WindowActionButton& rhs)
                             { return lhs.priority < rhs.priority; });
            bool added = false;
            for (const auto& action : actions)
            {
                if (action.menuPath.empty())
                    continue;
                if (action.validate && !action.validate())
                    continue;
                if (!added)
                {
                    m_tabMenu.AddSeparator();
                    added = true;
                }
                m_tabMenu.AddItem(action.menuPath, action.onClick);
            }
            panelView->GetSourcePanel().OnDisplayWindowMenu(m_tabMenu);
            if (m_extendTabMenu)
                m_extendTabMenu(panelView->GetSourcePanel(), m_tabMenu);
        }
    }

    m_tabMenu.ShowAt(point, GetRect());
}

bool DockArea::OpenWindowMenuAt(const NLS::Maths::Vector2 point)
{
    if (!m_tabStripVisible || !m_showWindowMenuButton || m_panes.empty() || UI::UIModalState::IsModal())
        return false;
    const auto layout = ComputeTabStrip();
    const auto& rect = layout.menuButton;
    if (rect.width <= 0.0f || point.x < rect.x || point.x >= rect.x + rect.width || point.y < rect.y || point.y >= rect.y + rect.height)
        return false;
    OpenTabMenuForPane((std::min)(m_selected, m_panes.size() - 1u), point);
    return true;
}

std::string DockArea::GetTabTooltip(const std::size_t index) const
{
    if (index >= m_panes.size() || m_panes[index] == nullptr)
        return {};
    const std::string& tooltip = m_panes[index]->GetTooltip();
    return tooltip.empty() ? m_panes[index]->GetTitle() : tooltip;
}

void DockArea::DrawTabMenu(NLS::UI::UIDrawSnapshot& snapshot) const
{
    m_tabMenu.Draw(snapshot);
}

void DockArea::DrawDragFeedback(NLS::UI::UIDrawSnapshot& snapshot) const
{
    if ((!m_draggingTab || m_dragView == nullptr) && !m_externalDropPreview)
        return;

    uint64_t overlaySortKey = 1u;
    for (const auto& batch : snapshot.batches)
        overlaySortKey = (std::max)(overlaySortKey, batch.sortKey + 1u);

    if (m_previewZone != DockDropZone::None && m_previewRect.width > 0.0f && m_previewRect.height > 0.0f)
    {
        snapshot.AddQuad(m_previewRect.x, m_previewRect.y, m_previewRect.x + m_previewRect.width, m_previewRect.y + m_previewRect.height, {0.28f, 0.52f, 0.86f, 0.16f}, NLS::UI::UIClipIndexNone, 0u, overlaySortKey);
        const std::array<float, 4> border{0.36f, 0.62f, 0.96f, 0.9f};
        snapshot.AddQuad(m_previewRect.x, m_previewRect.y, m_previewRect.x + m_previewRect.width, m_previewRect.y + 2.0f, border, NLS::UI::UIClipIndexNone, 0u, overlaySortKey + 1u);
        snapshot.AddQuad(m_previewRect.x, m_previewRect.y + m_previewRect.height - 2.0f, m_previewRect.x + m_previewRect.width, m_previewRect.y + m_previewRect.height, border, NLS::UI::UIClipIndexNone, 0u, overlaySortKey + 1u);
        snapshot.AddQuad(m_previewRect.x, m_previewRect.y, m_previewRect.x + 2.0f, m_previewRect.y + m_previewRect.height, border, NLS::UI::UIClipIndexNone, 0u, overlaySortKey + 1u);
        snapshot.AddQuad(m_previewRect.x + m_previewRect.width - 2.0f, m_previewRect.y, m_previewRect.x + m_previewRect.width, m_previewRect.y + m_previewRect.height, border, NLS::UI::UIClipIndexNone, 0u, overlaySortKey + 1u);
    }

    if (!m_draggingTab || m_dragView == nullptr || m_suppressDragGhost)
        return;
    const float width = TabWidthFor(*m_dragView, m_tabFontSize);
    const float left = m_dragPoint.x - width * 0.5f;
    const float top = m_dragPoint.y - m_tabHeight * 0.5f;
    snapshot.AddQuad(left, top, left + width, top + m_tabHeight, {0.22f, 0.23f, 0.26f, 0.95f}, NLS::UI::UIClipIndexNone, 0u, overlaySortKey + 2u);
    const std::array<float, 4> ghostBorder{0.36f, 0.62f, 0.96f, 1.0f};
    snapshot.AddQuad(left, top, left + width, top + 1.0f, ghostBorder, NLS::UI::UIClipIndexNone, 0u, overlaySortKey + 2u);
    snapshot.AddQuad(left, top + m_tabHeight - 1.0f, left + width, top + m_tabHeight, ghostBorder, NLS::UI::UIClipIndexNone, 0u, overlaySortKey + 2u);
    snapshot.AddQuad(left, top, left + 1.0f, top + m_tabHeight, ghostBorder, NLS::UI::UIClipIndexNone, 0u, overlaySortKey + 2u);
    snapshot.AddQuad(left + width - 1.0f, top, left + width, top + m_tabHeight, ghostBorder, NLS::UI::UIClipIndexNone, 0u, overlaySortKey + 2u);

    NLS::UI::UIDrawTextRun run;
    run.text = m_dragView->GetTitle();
    const float available = (std::max)(1.0f, width - 16.0f);
    if (MeasureTextWidth(run.text, m_tabFontSize) > available)
        run.text = ElideToWidth(run.text, available, m_tabFontSize);
    run.x = left + 8.0f;
    run.y = top + 4.0f;
    run.width = width - 16.0f;
    run.height = m_tabHeight;
    run.fontSize = static_cast<float>(m_tabFontSize);
    run.fontPixelSize = m_tabFontSize;
    run.color = {0.95f, 0.95f, 0.96f, 1.0f};
    run.clipIndex = NLS::UI::UIClipIndexNone;
    run.sortKey = overlaySortKey + 3u;
    run.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
    snapshot.AddTextRun(std::move(run));
}

bool DockArea::DockPane(GUIView& view, const DockDropZone zone)
{
    return DockPane(view, zone, nullptr);
}

bool DockArea::DockPane(GUIView& view, const DockDropZone zone, GUIView* target)
{
    if (m_window == nullptr || zone == DockDropZone::None)
        return false;
    auto* targetArea = target != nullptr ? m_window->FindAreaContaining(*target) : this;
    if (targetArea == nullptr)
        targetArea = this;
    return m_window->DockPane(view, zone, targetArea);
}

GUIView& DockArea::AddPaneOwned(std::unique_ptr<GUIView> pane, const DockDropZone zone, GUIView* target)
{
    GUIView& reference = AddPane(std::move(pane));
    if (zone != DockDropZone::Center && m_window != nullptr && target != nullptr && target != &reference)
        (void)m_window->DockPane(reference, zone, m_window->FindAreaContaining(*target));
    return reference;
}

bool DockArea::MovePane(const std::size_t from, const std::size_t to)
{
    if (from >= m_panes.size() || to >= m_panes.size() || from == to)
        return false;
    const std::size_t insertIndex = from < to ? to - 1u : to;
    auto* pane = m_panes[from];
    m_panes.erase(m_panes.begin() + static_cast<std::ptrdiff_t>(from));
    m_panes.insert(m_panes.begin() + static_cast<std::ptrdiff_t>(insertIndex), pane);
    m_selected = insertIndex;
    return true;
}

DockDropZone DockArea::HitTestDropZone(const NLS::Maths::Vector2 point) const
{
    return DropZoneForBounds(GetRect(), point);
}

DockDropZone DockArea::HitTestPaneDropZone(const NLS::Maths::Vector2 point) const
{
    const auto& bounds = GetRect();
    const float contentTop = m_tabStripVisible ? (std::max)(m_tabHeight, kDockHeight) : 0.0f;
    const auto content = NLS::Maths::Rect{bounds.x, bounds.y + contentTop, bounds.width, (std::max)(0.0f, bounds.height - contentTop)};
    return DropZoneForBounds(content, point);
}

NLS::Maths::Rect DockArea::GetPaneDropPreviewRect(const DockDropZone zone) const
{
    const auto& bounds = GetRect();
    const float horizontal = (std::max)(std::round(bounds.width / 3.0f), kMinViewDropDestinationThickness);
    const float vertical = (std::max)(std::round(bounds.height / 3.0f), kMinViewDropDestinationThickness);
    switch (zone)
    {
        case DockDropZone::Left:
            return {bounds.x, bounds.y, horizontal, bounds.height};
        case DockDropZone::Right:
            return {bounds.x + bounds.width - horizontal, bounds.y, horizontal, bounds.height};
        case DockDropZone::Top:
            return {bounds.x, bounds.y, bounds.width, vertical};
        case DockDropZone::Bottom:
            return {bounds.x, bounds.y + bounds.height - vertical, bounds.width, vertical};
        default:
            return {};
    }
}

bool DockArea::GetTabInsertionAt(const NLS::Maths::Vector2 point, std::size_t& index,
                                 NLS::Maths::Rect& slotRect) const
{
    if (!m_tabStripVisible || m_panes.empty() || m_tabHeight <= 0.0f)
        return false;
    const auto& bounds = GetRect();
    if (!PointInside(bounds, point) || point.y >= bounds.y + (std::max)(m_tabHeight, kDockHeight))
        return false;
    const auto layout = ComputeTabStrip(false);
    index = layout.tabs.size();
    float slotX = layout.tabs.back().x + layout.tabs.back().width;
    for (std::size_t tabIndex = 0u; point.y < bounds.y + m_tabHeight && tabIndex < layout.tabs.size(); ++tabIndex)
    {
        const auto& tab = layout.tabs[tabIndex];
        if (PointInside(tab, point) && point.x < bounds.x + layout.visibleWidth)
        {
            index = tabIndex;
            slotX = tab.x;
            break;
        }
    }
    slotRect = {slotX, bounds.y, 0.0f, m_tabHeight};
    return true;
}

float DockArea::GetDragTabWidth() const
{
    return m_dragView != nullptr ? TabWidthFor(*m_dragView, m_tabFontSize) : 0.0f;
}

bool DockArea::InsertPane(GUIView& view, const std::size_t index)
{
    if (view.GetIdentity().empty() || ContainsPane(view))
        return false;
    const std::size_t insert = (std::min)(index, m_panes.size());
    m_panes.insert(m_panes.begin() + static_cast<std::ptrdiff_t>(insert), &view);
    if (m_panes.size() > 1u)
        m_lastSelected = m_selected + (insert <= m_selected ? 1u : 0u);
    m_selected = insert;
    UpdatePaneSizeConstraints(view);
    m_tabTextCache.clear();
    UpdatePaneRects();
    // AddTab marks the new tab for EnsureNewlyAddedTabIsVisible; do it immediately so a
    // drop into an overflowing strip scrolls the inserted tab into view.
    EnsureTabVisible(insert);
    if (m_tabAddedHandler)
        m_tabAddedHandler(view);
    return true;
}

void DockArea::ShowExternalDropPreview(const DockDropZone zone, const NLS::Maths::Rect rect,
                                       const bool tabSlot, const std::size_t tabInsertIndex, const float tabWidth)
{
    m_externalDropPreview = true;
    m_previewZone = zone;
    m_previewRect = rect;
    m_hasPreviewTab = tabSlot;
    m_previewTabIndex = tabSlot ? tabInsertIndex : static_cast<std::size_t>(-1);
    m_externalDragTabWidth = tabWidth;
}

void DockArea::ClearExternalDropPreview()
{
    m_externalDropPreview = false;
    m_externalDragTabWidth = 0.0f;
    m_previewZone = DockDropZone::None;
    m_previewRect = {};
    if (!m_draggingTab)
    {
        m_hasPreviewTab = false;
        m_previewTabIndex = static_cast<std::size_t>(-1);
    }
}

void DockArea::ClearTransientDragPreview()
{
    m_previewZone = DockDropZone::None;
    m_previewRect = {};
    m_previewTabRect = {};
    m_hasPreviewTab = false;
    m_dragTabPreviewSlot = false;
    m_previewTabIndex = static_cast<std::size_t>(-1);
    m_dragTarget = static_cast<std::size_t>(-1);
}

NLS::Maths::Rect DockArea::GetDropPreviewRect(const DockDropZone zone) const
{
    const auto& bounds = GetRect();
    switch (zone)
    {
        case DockDropZone::Left:
            return {bounds.x, bounds.y, bounds.width * 0.5f, bounds.height};
        case DockDropZone::Right:
            return {bounds.x + bounds.width * 0.5f, bounds.y, bounds.width * 0.5f, bounds.height};
        case DockDropZone::Top:
            return {bounds.x, bounds.y, bounds.width, bounds.height * 0.5f};
        case DockDropZone::Bottom:
            return {bounds.x, bounds.y + bounds.height * 0.5f, bounds.width, bounds.height * 0.5f};
        case DockDropZone::Center:
            return {bounds.x + bounds.width * 0.1f, bounds.y + bounds.height * 0.1f, bounds.width * 0.8f, bounds.height * 0.8f};
        default:
            return {};
    }
}

bool DockArea::OwnsTabDragEvent(const UIInputEvent& input) const
{
    if (!IsTabDragActive() || input.pointerId != m_dragPointerId)
        return false;
    return (!m_draggingTab && input.type == UIEventType::PointerDown && input.mouseButton == 0u && input.clickCount == 2u)
           || input.type == UIEventType::PointerMove || input.type == UIEventType::PointerCancel
           || (input.type == UIEventType::PointerUp && input.mouseButton == 0u);
}

bool DockArea::Dispatch(const UIInputEvent& input)
{
    if (m_tabMenu.IsOpen())
        return m_tabMenu.Dispatch(input);

    // ContainerWindow.s_Modal suppresses every dock/tab action while a modal popup owns
    // input; the popup layer has already had the event first.
    if (UI::UIModalState::IsModal())
        return false;

    const auto& bounds = GetRect();
    const float contentTop = m_tabStripVisible ? m_tabHeight : 0.0f;

    //  cancels the drag when the pointer's hot control is cleared (Esc). The key reaches the
    // dragged window, so the dock watches it here rather than in a global shortcut.
    if (input.type == UIEventType::KeyDown && input.keyCode == 27u && m_tabDragArmed)
    {
        ResetDragState();
        return true;
    }

    if (IsTabDragActive() && !OwnsTabDragEvent(input))
        return false;

    if (m_tabStripVisible)
    {
        m_lastPointer = input.position;
        if (input.type == UIEventType::ContextMenu && input.position.y < bounds.y + contentTop)
            return OpenWindowMenuAt(input.position) || OpenTabMenuAt(input.position);
        if (input.type == UIEventType::PointerDown)
        {
            NormalizeTabScrollOffset();
            if (input.mouseButton == 0u && (OpenWindowMenuAt(input.position) || HandleWindowControlPress(input.position) || HandleTabExtraButtonPress(input.position) || HandleTabScrollerPress(input.position)))
                return true;
            const auto pane = HitTestTab(input.position);
            if (pane != static_cast<std::size_t>(-1) && input.mouseButton == 2u)
            {
                if (IsTabActionAllowed() && m_panes[pane] && IsPaneClosable(*m_panes[pane]))
                    m_pendingClose = m_panes[pane];
                return true;
            }

            const bool onHeader = PointInside(bounds, input.position) && input.position.y < bounds.y + contentTop;
            if (onHeader && input.mouseButton == 0u)
            {
                const auto now = std::chrono::steady_clock::now();
                const bool doubleClick = input.clickCount >= 2u
                                         || (pane == m_lastTabPressPane && now - m_lastTabPress < std::chrono::milliseconds(400));
                m_lastTabPressPane = pane;
                m_lastTabPress = now;
                if (doubleClick)
                {
                    m_lastTabPress = {};
                    ResetDragState();
                    auto* selected = pane < m_panes.size() ? m_panes[pane] : GetSelected();
                    if (selected)
                        ToggleMaximize(*selected);
                    return true;
                }
            }
            if (input.mouseButton == 0u && BeginTabDrag(input.position))
            {
                m_dragPointerId = input.pointerId;
                return true;
            }
        }
        if (input.type == UIEventType::PointerMove)
        {
            if (m_holdScrollDirection != 0.0f)
                return true;
            if (UpdateTabDrag(input.position))
                return true;
            m_hoverTab = static_cast<std::size_t>(-1);
            if (input.position.y <= bounds.y + m_tabHeight && input.position.y >= bounds.y)
            {
                const auto local = HitTestTab(input.position);
                if (local != static_cast<std::size_t>(-1) && local < m_panes.size())
                    m_hoverTab = local;
            }
        }
        if (input.type == UIEventType::PointerUp)
        {
            m_holdScrollDirection = 0.0f;
            if (IsDraggingTab() || m_tabDragArmed)
            {
                (void)EndTabDrag(input.position);
                return true;
            }
        }
        if (input.type == UIEventType::PointerCancel)
        {
            m_holdScrollDirection = 0.0f;
            if (IsDraggingTab() || m_tabDragArmed)
            {
                ResetDragState();
                return true;
            }
        }
        if (input.type == UIEventType::Click)
        {
            if (HandleTabScrollerClick(input.position))
                return true;
            if (SelectAt(input.position))
                return true;
        }
    }

    const bool continuation = input.type == UIEventType::PointerUp || input.type == UIEventType::PointerMove || input.type == UIEventType::PointerCancel;
    GUIView* selected = continuation ? FindPointerInteractionPane(input.pointerId) : nullptr;
    if (selected == nullptr)
    {
        if (!continuation && !PointInside(bounds, input.position))
            return false;
        selected = GetSelected();
    }
    if (selected == nullptr)
        return false;

    UIInputEvent forwarded = input;
    if (dynamic_cast<PanelView*>(selected) != nullptr)
        forwarded.position = {input.position.x - bounds.x, input.position.y - bounds.y - contentTop};
    return selected->Dispatch(forwarded);
}

void DockArea::SetDPI(const float pixelsPerPoint)
{
    DockView::SetDPI(pixelsPerPoint);
    for (auto& pane : m_panes)
        if (pane != nullptr)
            pane->SetDPI(pixelsPerPoint);
}
} // namespace NLS::UI
