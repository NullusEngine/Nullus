#include "UI/Controls/ListViewElement.h"

#include "UI/Controls/ControlGeometry.h"
#include "UI/Controls/Label.h"

#include <algorithm>

namespace NLS::UI
{
namespace
{
    const Maths::Color kSelectedRow{ 0.21f, 0.35f, 0.58f, 1.0f };
    const Maths::Color kActiveRow{ 0.30f, 0.30f, 0.30f, 1.0f };
}

ListViewElement::ListViewElement(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::ListView, std::move(name), nodeGuid)
    , m_list(std::make_unique<ListView>())
{
    AddClass("list-view");
    SetInteractive(true);
    SetFocusable(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Vertical;
    SetLayout(layout);

    AddEventCallback(UIEventClass::GeometryChanged, [this](EventBase&)
    {
        RefreshLayoutSettings();
    });

    // Capture-phase pointer handling on the element itself: rows are controller-built children,
    // and a listener on each would be replaced on refresh. The owner is resolved from
    // currentTarget (this element, retained or declaration) rather than captured, for the same
    // reason the composite fields resolve their owner at fire time.
    AddEventListener(UIEventType::PointerDown,
        [](UIEvent& event)
        {
            auto* self = dynamic_cast<ListViewElement*>(event.currentTarget);
            if (self == nullptr || !self->GetStyle().enabled)
                return;
            const auto& settings = self->m_list->GetSettings();
            const float rowHeight = (std::max)(1.0f, settings.rowHeight);
            const Maths::Vector2 local = event.position - GetSurfaceOrigin(*self);
            const float slotFloat = (local.y + self->m_list->GetScrollOffset()) / rowHeight;
            if (slotFloat < 0.0f)
                return;
            const auto slot = static_cast<uint32_t>(slotFloat);
            const auto rowId = self->m_list->GetRowIdAt(slot);
            if (!rowId.has_value())
                return;
            const EListSelectionMode mode =
                (event.modifiers & UIInputModifierShift) != 0u ? EListSelectionMode::Range
                : (event.modifiers & UIInputModifierControl) != 0u ? EListSelectionMode::Toggle
                : EListSelectionMode::Replace;
            const auto before = self->m_list->GetSelectedRows();
            const auto activeBefore = self->m_list->GetActiveRow();
            if (!self->m_list->ApplySelectionGesture(*rowId, mode))
                return;
            self->ApplyRowStyling(false);
            if (self->m_list->GetSelectedRows() != before || self->m_list->GetActiveRow() != activeBefore)
                self->NotifySelectionChanged();
            event.consumed = true;
        },
        true);
}

ListViewElement::~ListViewElement() = default;

void ListViewElement::Synchronize(const ListViewElement& source)
{
    if (this == &source)
        return;

    auto settings = source.m_list->GetSettings();
    const auto& rect = GetLayoutRect();
    if (rect.width > 0.0f && rect.height > 0.0f)
    {
        settings.width = rect.width;
        settings.height = rect.height;
    }
    m_list->SetSettings(settings);
    m_list->SetModel(source.m_list->GetModel());
    m_list->SetScrollOffset(source.m_list->GetScrollOffset());

    m_list->ClearSelection();
    bool first = true;
    for (const uint64_t rowId : source.m_list->GetSelectedRows())
    {
        (void)m_list->SelectRow(rowId, first ? EListSelectionMode::Replace : EListSelectionMode::Toggle);
        first = false;
    }
    OnSelectionChanged = source.OnSelectionChanged;
    Rebuild();
}

void ListViewElement::SetModel(const ListModel* model)
{
    m_list->SetModel(model);
    Rebuild();
}

void ListViewElement::SetSettings(const ListViewSettings& settings)
{
    m_list->SetSettings(settings);
    Rebuild();
}

const ListViewSettings& ListViewElement::GetSettings() const
{
    return m_list->GetSettings();
}

bool ListViewElement::SelectRow(const uint64_t rowId, const EListSelectionMode mode)
{
    const auto before = m_list->GetSelectedRows();
    const auto activeBefore = m_list->GetActiveRow();
    const bool changed = m_list->SelectRow(rowId, mode);
    if (changed)
    {
        ApplyRowStyling(false);
        if (m_list->GetSelectedRows() != before || m_list->GetActiveRow() != activeBefore)
            NotifySelectionChanged();
    }
    return changed;
}

bool ListViewElement::SelectIndex(const uint32_t index, const EListSelectionMode mode)
{
    const auto before = m_list->GetSelectedRows();
    const auto activeBefore = m_list->GetActiveRow();
    const bool changed = m_list->SelectIndex(index, mode);
    if (changed)
    {
        ApplyRowStyling(false);
        if (m_list->GetSelectedRows() != before || m_list->GetActiveRow() != activeBefore)
            NotifySelectionChanged();
    }
    return changed;
}

void ListViewElement::ClearSelection()
{
    m_list->ClearSelection();
    ApplyRowStyling(false);
    NotifySelectionChanged();
}

const std::vector<uint64_t>& ListViewElement::GetSelectedRows() const
{
    return m_list->GetSelectedRows();
}

uint32_t ListViewElement::GetSelectedCount() const
{
    return m_list->GetSelectedCount();
}

std::optional<uint64_t> ListViewElement::GetActiveRow() const
{
    return m_list->GetActiveRow();
}

bool ListViewElement::StepActive(const int32_t delta, const bool extendSelection)
{
    const bool changed = m_list->StepActive(delta, extendSelection);
    if (changed)
    {
        if (const auto active = m_list->GetActiveRow())
            m_list->RevealRow(*active);
        Rebuild();
        NotifySelectionChanged();
    }
    return changed;
}

bool ListViewElement::MoveActiveToEdge(const bool toEnd, const bool extendSelection)
{
    const bool changed = m_list->MoveActiveToEdge(toEnd, extendSelection);
    if (changed)
    {
        if (const auto active = m_list->GetActiveRow())
            m_list->RevealRow(*active);
        Rebuild();
        NotifySelectionChanged();
    }
    return changed;
}

bool ListViewElement::SelectAll()
{
    const bool changed = m_list->SelectAll();
    if (changed)
    {
        ApplyRowStyling(false);
        NotifySelectionChanged();
    }
    return changed;
}

void ListViewElement::SetScrollOffset(const float offset)
{
    m_list->SetScrollOffset(offset);
    Rebuild();
}

float ListViewElement::GetScrollOffset() const
{
    return m_list->GetScrollOffset();
}

float ListViewElement::GetScrollRange() const
{
    return m_list->GetScrollRange();
}

uint32_t ListViewElement::GetRowCount() const
{
    return m_list->GetModel() != nullptr ? m_list->GetModel()->GetRowCount() : 0u;
}

void ListViewElement::RefreshLayoutSettings()
{
    const auto& rect = GetLayoutRect();
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;
    auto settings = m_list->GetSettings();
    if (settings.width == rect.width && settings.height == rect.height)
        return;
    settings.width = rect.width;
    settings.height = rect.height;
    m_list->SetSettings(settings);
    Rebuild();
}

void ListViewElement::Rebuild()
{
    ClearChildren();
    m_builtRows = 0u;
    ListViewFrameStats stats{};
    UIElement* root = m_list->BuildFrame(&stats);
    if (root == nullptr)
        return;
    m_builtRows = stats.rowsBuilt;
    for (auto& child : root->TakeChildren())
        AddChild(std::move(child));
    ApplyRowStyling(true);
    MarkLayoutDirty();
    MarkPaintDirty();
}

void ListViewElement::ApplyRowStyling(const bool initializeRows)
{
    if (GetChildren().empty())
        return;
    auto* body = GetChildren().front().get();
    const auto& settings = m_list->GetSettings();
    const uint32_t first = m_list->GetFirstVisibleRow();
    const uint32_t begin = first >= settings.overscanRows ? first - settings.overscanRows : 0u;
    const auto active = m_list->GetActiveRow();
    const auto& rowElements = body->GetChildren();
    for (size_t position = 0; position < rowElements.size(); ++position)
    {
        const uint32_t slot = begin + static_cast<uint32_t>(position);
        const auto rowId = m_list->GetRowIdAt(slot);
        if (!rowId.has_value())
            continue;
        auto* rowElement = rowElements[position].get();
        if (m_list->IsRowSelected(*rowId))
            rowElement->SetBackgroundColor(kSelectedRow);
        else if (active.has_value() && *active == *rowId)
            rowElement->SetBackgroundColor(kActiveRow);
        else if (!initializeRows)
        {
            static const auto normal = UIStyle{}.backgroundColor;
            rowElement->SetBackgroundColor(normal);
        }
        if (!initializeRows)
            continue;
        ListRow row{};
        if (m_list->GetModel() != nullptr)
            m_list->GetModel()->GetRow(slot, row);
        if (row.disabled)
        {
            for (const auto& child : rowElement->GetChildren())
            {
                if (auto* label = dynamic_cast<Label*>(child.get()))
                {
                    auto style = label->GetStyle();
                    style.color = {
                        style.color.r * 0.5f, style.color.g * 0.5f, style.color.b * 0.5f, style.color.a };
                    label->SetStyle(style);
                }
            }
        }
    }
}

void ListViewElement::NotifySelectionChanged()
{
    if (OnSelectionChanged)
        OnSelectionChanged(m_list->GetSelectedRows());
}

void ListViewElement::OnDefaultAction(UIEvent& event)
{
    if (event.type != UIEventType::KeyDown || !m_list->GetSettings().keyboardNavigation)
        return;
    const bool extend = (event.modifiers & UIInputModifierShift) != 0u;
    bool handled = false;
    switch (event.keyCode)
    {
    case 38u: handled = StepActive(-1, extend); break;
    case 40u: handled = StepActive(1, extend); break;
    case 36u: handled = MoveActiveToEdge(false, extend); break;
    case 35u: handled = MoveActiveToEdge(true, extend); break;
    default: break;
    }
    if (handled)
        event.consumed = true;
}

bool ListViewElement::HandleWheel(const double delta)
{
    const float range = m_list->GetScrollRange();
    if (range <= 0.0f)
        return false;
    const float next = (std::clamp)(m_list->GetScrollOffset() + static_cast<float>(delta), 0.0f, range);
    if (next == m_list->GetScrollOffset())
        return false;
    m_list->SetScrollOffset(next);
    Rebuild();
    return true;
}
}
