#include "UI/Controls/Dropdown.h"
#include "UI/Controls/ControlGeometry.h"

#include <algorithm>
#include <cstdio>
#include <array>
#include <limits>
#include <UI/Text/UITextMeasure.h>

namespace NLS::UI
{
namespace
{
    Dropdown::PopupStateChanged g_popupStateChanged;
    // The sorted key every row of an open list carries.
    //
    // In the overlay band, so FinalizePaintOrder moves the list past the rows it overlaps. The element's depth cannot
    // do that: a sibling at the same depth would tie with it, and a dropdown whose options tie with the row they cover
    // draws them in whichever order the tree happened to produce that frame.
    //
    // One above the band's edge because the list's border is emitted at `kOpenListSortKey - 1`: that key has to stay
    // inside the band, or the border would remain behind the rows while the fill above it moved to the front.
    constexpr uint64_t kOpenListSortKey = UIDrawOverlaySortKeyBand + 1u;

    // The padding inside a row, and the field's inset for its own text. Named rather than inlined because the row
    // hit test and the row paint both read them, and two numbers drifting apart would put the clickable row
    // somewhere other than the drawn one.
    constexpr float kRowPaddingX = 6.0f;
    constexpr float kRowPaddingY = 4.0f;
    constexpr float kArrowWidth = 12.0f;
    constexpr float kPopupPadding = 2.0f;
    constexpr float kPopupBorder = 1.0f;
    // The popup menu row is one 18px single line; a taller field keeps its own height.
    constexpr float kMinimumRowHeight = 18.0f;
    // The popup colours are the dark menu skin (the same values the editor menu palette uses):
    // a #242424 list on a #3D3D3D border, #B4B4B4 text, and the #3E5F96 hover highlight. The
    // chosen row carries only its checkmark -- the highlight is the hover's, in the skin.
    constexpr std::array<float, 4> kPopupBackground{0.141f, 0.141f, 0.141f, 1.0f};
    constexpr std::array<float, 4> kPopupBorderColor{0.239f, 0.239f, 0.239f, 1.0f};
    constexpr std::array<float, 4> kHoverColor{0.243f, 0.373f, 0.588f, 1.0f};
    constexpr std::array<float, 4> kRowTextColor{0.706f, 0.706f, 0.706f, 1.0f};
    constexpr std::array<float, 4> kCheckColor{0.706f, 0.706f, 0.706f, 1.0f};

    float RowHeight(const UIElement& element)
    {
        return (std::max)(kMinimumRowHeight, element.GetLayoutRect().height);
    }

    float PopupWidth(const Dropdown& dropdown, const float fieldWidth)
    {
        float width = fieldWidth;
        for (const auto& item : dropdown.GetItems())
            width = (std::max)(width, MeasureTextWidth(item, dropdown.GetFontPixelSize()) + 2.0f * kRowPaddingX + 20.0f);
        return width;
    }

    struct PopupLayout
    {
        Maths::Rect bounds{};
        int32_t first = 0;
        int32_t count = 0;
    };

    constexpr float kListInset = kPopupBorder + kPopupPadding;

    PopupLayout LayoutPopup(const Dropdown& field, const int32_t firstRow)
    {
        const auto& anchor = field.GetLayoutRect();
        if (!field.IsOpen() || field.GetItems().empty() || !field.IsVisible() || !field.GetStyle().enabled || anchor.height <= 0.0f || anchor.width <= 0.0f)
            return {};

        const auto total = static_cast<int32_t>(field.GetItems().size());
        const auto limit = field.GetOptions().visibleRowCount;
        int32_t count = limit ? static_cast<int32_t>((std::min)(limit, static_cast<uint32_t>(total))) : total;
        const float rowHeight = RowHeight(field);
        const float below = anchor.y + anchor.height + kPopupPadding;
        const float above = anchor.y - kPopupPadding;
        float left = anchor.x;
        float width = PopupWidth(field, anchor.width);
        bool openAbove = false;
        if (field.GetParent())
        {
            // Keep placement in the same parent coordinates as the field, including scroll offsets.
            Maths::Vector2 origin{};
            float minX = -(std::numeric_limits<float>::max)();
            float maxX = (std::numeric_limits<float>::max)();
            float minY = minX;
            float maxY = maxX;
            for (auto* parent = field.GetParent(); parent; parent = parent->GetParent())
            {
                if (!parent->IsVisible() || !parent->GetStyle().enabled)
                    return {};
                const auto& rect = parent->GetLayoutRect();
                const bool scroll = parent->GetLayout().mode == UILayoutMode::Scroll;
                if (scroll)
                    origin += parent->GetScrollOffset();
                if (parent->ClipsChildren() || !parent->GetParent())
                {
                    minX = (std::max)(minX, origin.x);
                    maxX = (std::min)(maxX, origin.x + rect.width);
                    minY = (std::max)(minY, origin.y);
                    maxY = (std::min)(maxY, origin.y + rect.height);
                }
                origin -= Maths::Vector2{rect.x, rect.y};
            }
            if (maxX <= minX || maxY <= minY || anchor.x >= maxX || anchor.x + anchor.width <= minX || anchor.y >= maxY || anchor.y + anchor.height <= minY)
                return {};
            width = (std::min)(width, maxX - minX);
            left = std::clamp(left, minX, (std::max)(minX, maxX - width));
            const float spaceBelow = maxY - below;
            const float spaceAbove = above - minY;
            openAbove = spaceBelow < count * rowHeight + 2.0f * kListInset && spaceAbove > spaceBelow;
            const float available = (openAbove ? spaceAbove : spaceBelow) - 2.0f * kListInset;
            count = (std::min)(count, static_cast<int32_t>((std::max)(0.0f, available) / rowHeight));
        }
        const float height = count * rowHeight + 2.0f * kListInset;
        return {{left, openAbove ? above - height : below, width, height}, std::clamp(firstRow, 0, total - count), count};
    }
}

void Dropdown::SetGlobalPopupStateChangedCallback(PopupStateChanged callback)
{
    g_popupStateChanged = std::move(callback);
}

Dropdown::Dropdown(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Dropdown, std::move(name), nodeGuid)
{
    // A dropdown receives routed pointer events, so it states its own hit-testability rather than being recognised
    // by the base constructor's tag list.
    SetAccessibilityRole(UIAccessibilityRole::Button);
    AddClass("ui-dropdown");
    SetInteractive(true);
    auto style = GetStyle();
    style.textAlign = UITextAlign::Left;
    SetStyle(style);
}

void Dropdown::SetDropdownItems(std::vector<std::string> items)
{
    m_options.items = std::move(items);

    // A selection that no longer names a row is dropped, and the list closes with it. A chosen index past the end
    // would draw a highlight on a row that is not there, and an open list over an emptied list would cover the
    // field with nothing.
    if (m_options.selected >= static_cast<int32_t>(m_options.items.size()))
    {
        m_options.selected = -1;
        m_open = false;
    }

    MarkLayoutDirty();
}

void Dropdown::SetDropdownSelected(const int32_t index)
{
    // Out of range is refused rather than clamped: a caller asking for row 7 of a three-row list has a bug, and
    // silently showing row 2 would hide it.
    if (index < -1 || index >= static_cast<int32_t>(m_options.items.size()))
        return;

    if (m_options.selected == index)
        return;

    m_options.selected = index;
    MarkPaintDirtyForElement();
}

void Dropdown::SetDropdownOpen(const bool open)
{
    (void)SetOpen(open);
}

NLS::Maths::Vector2 Dropdown::MeasureContent(const NLS::Maths::Vector2 availableContentSize) const
{
    // One row tall, and as wide as the field's own padding. A dropdown dropped into a column with no size still has
    // to be a field: measuring zero would make it invisible until a host gave it explicit dimensions.
    const float fontSize = static_cast<float>(GetFontPixelSize());
    const float rowHeight = fontSize > 0.0f ? fontSize * 1.4f : 22.0f;

    (void)availableContentSize;
    return { 0.0f, rowHeight };
}

int32_t Dropdown::HitTestDropdownRow(const NLS::Maths::Vector2 point) const
{
    const auto popup = LayoutPopup(*this, m_firstVisibleRow);
    const auto& rect = popup.bounds;
    const float y = point.y - rect.y - kListInset;
    if (popup.count == 0 || point.x < rect.x || point.x >= rect.x + rect.width || y < 0.0f || y >= popup.count * RowHeight(*this))
        return -1;
    return popup.first + static_cast<int32_t>(y / RowHeight(*this));
}

int32_t Dropdown::HitTestSurfaceRow(NLS::Maths::Vector2 point) const
{
    if (!m_open)
        return -1;
    const auto& rect = GetLayoutRect();
    return HitTestDropdownRow(point - GetSurfaceOrigin(*this) + Maths::Vector2{rect.x, rect.y});
}

bool Dropdown::HandleWheel(const double delta)
{
    if (!m_open || delta == 0.0)
        return false;
    const auto popup = LayoutPopup(*this, m_firstVisibleRow);
    const auto last = static_cast<int32_t>(m_options.items.size()) - popup.count;
    const auto next = std::clamp(popup.first + (delta > 0.0 ? 1 : -1), 0, last);
    if (next != popup.first)
    {
        m_firstVisibleRow = next;
        m_hoveredRow = -1;
        MarkPaintDirtyForElement();
    }
    return true;
}

void Dropdown::OnDefaultAction(UIEvent& event)
{
    // Only a Click opens or closes the list, not the press that produces it.
    //
    // Both arrive -- PointerRouter dispatches PointerDown and then Click -- and treating the press as a toggle as
    // well made the list open on press and close on the click that followed, so it never stayed open. A control that
    // acted on both would have the same defect whether or not the router sends both.
    if (event.type == UIEventType::PointerMove && m_open)
    {
        const auto hovered = HitTestSurfaceRow(event.position);
        if (hovered != m_hoveredRow)
        {
            m_hoveredRow = hovered;
            MarkPaintDirtyForElement();
        }
        return;
    }
    if (event.type == UIEventType::FocusLost || event.type == UIEventType::Cancel || (event.type == UIEventType::KeyDown && event.keyCode == 27u))
    {
        if (Dismiss().changed)
        {
            MarkPaintDirtyForElement();
            event.consumed = true;
        }
        return;
    }
    if (event.type != UIEventType::Click)
        return;

    // A click on the field opens the list; choosing an option is a separate act, so this deliberately does not also
    // pick one. Closing on the same click would make the list flash and leave the selection unchanged.
    if (const auto row = HitTestSurfaceRow(event.position); row >= 0)
    {
        const auto chosen = ChooseRow(row);
        event.consumed = true;
        if (chosen.changed) MarkPaintDirtyForElement();
        if (chosen.completed) NotifyValueChanged(event);
        return;
    }
    const auto outcome = ToggleOpen();
    event.consumed = true;

    if (outcome.changed)
        MarkPaintDirtyForElement();
}

void Dropdown::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;

    const auto fieldRect = context.ToSurface(GetLayoutRect());
    if (fieldRect.width <= 0.0f || fieldRect.height <= 0.0f)
        return;

    const auto clipIndex = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth());
    const auto opacity = (std::clamp)(GetStyle().opacity, 0.0f, 1.0f);
    const auto selectedText = GetSelectedText();
    const auto& colour = GetStyle().color;
    const auto fontPixels = GetFontPixelSize();

    // A toolbar dropdown uses a compact field with a right-side arrow. The
    // background and border come from the retained style; the arrow is painted
    // here so it remains aligned when the field width changes.
    const float arrowX = fieldRect.x + fieldRect.width - kArrowWidth;
    const float arrowY = fieldRect.y + fieldRect.height * 0.5f;
    // The arrow takes the field's text colour, dimmed: it is part of the field's caption, and a
    // hard-coded grey stayed bright on a disabled field whose text had already dimmed.
    context.Snapshot().AddTriangle(
        {arrowX + 2.0f, arrowY - 2.0f},
        {arrowX + 10.0f, arrowY - 2.0f},
        {arrowX + 6.0f, arrowY + 3.0f},
        {colour.r, colour.g, colour.b, colour.a * opacity * 0.8f}, clipIndex, depth);

    const float lineHeight = static_cast<float>(fontPixels) * 1.25f;
    if (!selectedText.empty())
    {
        NLS::UI::UIDrawTextRun run;
        run.text = selectedText;
        run.x = fieldRect.x + kRowPaddingX;
        run.y = fieldRect.y + (std::max)(0.0f, (fieldRect.height - lineHeight) * 0.5f);
        run.width = (std::max)(0.0f, fieldRect.width - kRowPaddingX * 2.0f - kArrowWidth);
        run.height = lineHeight;
        run.fontSize = static_cast<float>(fontPixels);
        run.color = {colour.r, colour.g, colour.b, colour.a * opacity};
        run.clipIndex = clipIndex;
        run.sortKey = depth;
        run.fontPixelSize = fontPixels;
        run.batchAnchor = static_cast<uint32_t>(context.Snapshot().batches.size());
        context.Snapshot().AddTextRun(std::move(run));
    }

    if (!m_open || m_options.items.empty())
        return;

    const auto popup = LayoutPopup(*this, m_firstVisibleRow);
    if (popup.count == 0)
        return;
    const auto rect = context.ToSurface(popup.bounds);
    UIClipRect clip{rect.x, rect.y, rect.x + rect.width, rect.y + rect.height};
    if (const auto* parent = context.GetInheritedClip())
    {
        clip.left = (std::max)(clip.left, parent->left);
        clip.top = (std::max)(clip.top, parent->top);
        clip.right = (std::min)(clip.right, parent->right);
        clip.bottom = (std::min)(clip.bottom, parent->bottom);
    }
    if (clip.right <= clip.left || clip.bottom <= clip.top)
        return;
    const auto listClip = context.Snapshot().AddClip(clip);
    const auto scale = rect.height / popup.bounds.height;
    const auto rowHeight = RowHeight(*this) * scale;
    const uint64_t popupSortKey = kOpenListSortKey;

    context.Snapshot().AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height, kPopupBorderColor, listClip, 0u, popupSortKey - 1u);
    context.Snapshot().AddQuad(rect.x + kPopupBorder, rect.y + kPopupBorder, rect.x + rect.width - kPopupBorder, rect.y + rect.height - kPopupBorder, kPopupBackground, listClip, 0u, popupSortKey);

    for (int32_t visible = 0; visible < popup.count; ++visible)
    {
        const auto index = popup.first + visible;
        const auto rowTop = rect.y + kListInset * scale + rowHeight * static_cast<float>(visible);
        const bool chosen = m_options.checkedRows.empty() ? index == m_options.selected : static_cast<size_t>(index) < m_options.checkedRows.size() && m_options.checkedRows[index];
        const bool hovered = index == m_hoveredRow;

        // The highlight belongs to the hover: the chosen row is marked
        // only by its checkmark, so a list at rest has no coloured row in it.
        if (hovered)
        {
            context.Snapshot().AddQuad(rect.x + kPopupBorder, rowTop, rect.x + rect.width - kPopupBorder, rowTop + rowHeight, kHoverColor, listClip, 0u, popupSortKey + 1u);
        }

        if (chosen)
        {
            // The checkmark is two strokes in the gutter, not a glyph: the font atlas may not
            // carry a tick, and a missing glyph draws as a box beside the chosen row. On the
            // hover highlight it turns white with the row text.
            const std::array<float, 4> checkColor = hovered
                ? std::array<float, 4>{1.0f, 1.0f, 1.0f, opacity}
                : std::array<float, 4>{kCheckColor[0], kCheckColor[1], kCheckColor[2], kCheckColor[3] * opacity};
            const float checkSize = (std::min)(12.0f, rowHeight);
            const float left = rect.x + kRowPaddingX + 1.0f;
            const float top = rowTop + (rowHeight - checkSize) * 0.5f + 1.0f;
            const float right = left + checkSize - 2.0f;
            const float bottom = top + checkSize - 2.0f;
            const float elbowX = left + (right - left) * 0.38f;
            const float midY = top + (bottom - top) * 0.42f;
            constexpr float halfStroke = 1.0f;
            context.Snapshot().AddTriangleFan(
                {{left - halfStroke, midY}, {left + halfStroke, midY - halfStroke}, {elbowX, bottom - halfStroke}, {elbowX, bottom + halfStroke}},
                checkColor, listClip, popupSortKey + 2u);
            context.Snapshot().AddTriangleFan(
                {{elbowX, bottom - halfStroke}, {right - halfStroke, top - halfStroke}, {right + halfStroke, top}, {elbowX, bottom + halfStroke}},
                checkColor, listClip, popupSortKey + 2u);
        }

        NLS::UI::UIDrawTextRun row;
        row.text = m_options.items[index];
        row.x = rect.x + kRowPaddingX + 16.0f;
        row.y = rowTop + (std::max)(0.0f, (rowHeight - lineHeight) * 0.5f);
        row.width = (std::max)(0.0f, rect.width - kRowPaddingX * 2.0f - 16.0f);
        row.height = lineHeight;
        row.fontSize = static_cast<float>(fontPixels);
        row.color = hovered
            ? std::array<float, 4>{1.0f, 1.0f, 1.0f, opacity}
            : std::array<float, 4>{kRowTextColor[0], kRowTextColor[1], kRowTextColor[2], kRowTextColor[3] * opacity};
        row.clipIndex = listClip;
        row.sortKey = popupSortKey + 2u;
        row.fontPixelSize = fontPixels;
        row.batchAnchor = static_cast<uint32_t>(context.Snapshot().batches.size());
        context.Snapshot().AddTextRun(std::move(row));
    }
}

void Dropdown::NotifyValueChanged(UIEvent& source)
{
    UIEvent changed = source;
    changed.type = UIEventType::ValueChanged;
    changed.target = this;
    changed.currentTarget = this;
    changed.phase = UIEventPhase::Target;
    changed.consumed = false;
    changed.defaultPrevented = false;
    changed.propagationStopped = false;
    InvokeEventListeners(changed, true);
    InvokeEventListeners(changed, false);
}

ControlResult Dropdown::Synchronize(const DropdownOptions& options)
{
    ControlResult result{};

    const bool selectionChanged = m_options.selected != options.selected;
    const bool displayChanged = selectionChanged || m_options.placeholder != options.placeholder || m_options.items != options.items || m_options.checkedRows != options.checkedRows || m_options.visibleRowCount != options.visibleRowCount;
    m_options = options;

    // A selection that no longer exists closes the list, because the row the pointer was on has gone. Leaving it
    // open would draw a list whose highlight names a row that is not there.
    if (m_options.items.empty() || m_options.selected >= static_cast<int32_t>(m_options.items.size()))
        m_open = false;

    if (displayChanged)
        MarkPaintDirtyForElement();
    if (selectionChanged)
        result.changed = true;
    result.active = true;
    return result;
}

std::string Dropdown::GetSelectedText() const
{
    if (m_options.selected < 0 || m_options.selected >= static_cast<int32_t>(m_options.items.size()))
        return m_options.placeholder;
    return m_options.items[static_cast<size_t>(m_options.selected)];
}

void Dropdown::RestorePopup(const int32_t hoveredRow)
{
    if (m_options.control.disabled || m_options.control.readOnly || m_options.items.empty() || m_options.selected >= static_cast<int32_t>(m_options.items.size()))
        return;
    m_open = true;
    m_hoveredRow = hoveredRow < static_cast<int32_t>(m_options.items.size()) ? hoveredRow : -1;
    MarkPaintDirtyForElement();
}

ControlResult Dropdown::SetOpen(const bool open)
{
    ControlResult result{};

    if (m_options.control.disabled || m_options.control.readOnly)
        return result;

    // An empty list cannot be opened, because there would be nothing to show and the field would appear stuck
    // open. Reporting nothing is honest: the caller pressed a control that has no options.
    if (open && m_options.items.empty())
        return result;

    if (m_open == open)
        return result;

    m_open = open;
    if (m_open)
    {
        const auto popup = LayoutPopup(*this, 0);
        m_firstVisibleRow = (std::max)(0, m_options.selected - popup.count + 1);
    }
    if (!m_open)
        m_hoveredRow = -1;
    if (m_popupStateChanged)
        m_popupStateChanged(m_open);
    else if (g_popupStateChanged)
        g_popupStateChanged(GetName(), GetLayoutRect(), m_open);
    result.changed = true;
    result.active = true;
    return result;
}

ControlResult Dropdown::ToggleOpen()
{
    return SetOpen(!m_open);
}

ControlResult Dropdown::OnFieldPressed()
{
    // A press on the field toggles the list. This is the whole point of a dropdown field: it has one gesture, and
    // it means "show me the options" or "hide them".
    return ToggleOpen();
}

ControlResult Dropdown::OnFieldReleased()
{
    // Deliberately empty. The list was toggled on press, and a release that also toggled would close what the press
    // just opened. Stated as its own entry point rather than left out, so a host that routes both cannot mistake
    // the absence for an oversight.
    return {};
}

ControlResult Dropdown::ChooseRow(const int32_t index)
{
    ControlResult result{};

    if (m_options.control.disabled || m_options.control.readOnly)
        return result;

    // A click past the last row is not a click on the last row. The list draws padding below its content, so this
    // is ordinary rather than rare.
    if (index < 0 || index >= static_cast<int32_t>(m_options.items.size()))
        return result;

    // Choosing closes the list even when the selection did not move: a click on the already-chosen row is how the
    // user dismisses the list, and leaving it open would look like the click was ignored.
    const bool selectionChanged = m_options.selected != index;
    m_options.selected = index;
    m_open = false;
    m_hoveredRow = -1;
    if (m_popupStateChanged)
        m_popupStateChanged(false);
    else if (g_popupStateChanged)
        g_popupStateChanged(GetName(), GetLayoutRect(), false);

    if (selectionChanged)
    {
        result.changed = true;
        result.completed = true;
    }
    else
    {
        // The list closed, which is a change even though the value did not move. A host that draws the closed field
        // has to repaint, and one that publishes a frame has to publish it.
        result.changed = true;
    }

    result.active = true;
    return result;
}

ControlResult Dropdown::Dismiss()
{
    ControlResult result{};

    if (!m_open)
        return result;

    m_open = false;
    m_hoveredRow = -1;
    if (m_popupStateChanged)
        m_popupStateChanged(false);
    else if (g_popupStateChanged)
        g_popupStateChanged(GetName(), GetLayoutRect(), false);
    result.changed = true;
    result.canceled = true;
    return result;
}

bool Dropdown::NeedsScrolling() const
{
    // Zero rows means "show all", which never needs scrolling. Any other value is compared against the list.
    if (m_options.visibleRowCount == 0u)
        return false;
    return m_options.items.size() > static_cast<size_t>(m_options.visibleRowCount);
}
} // namespace NLS::UI
