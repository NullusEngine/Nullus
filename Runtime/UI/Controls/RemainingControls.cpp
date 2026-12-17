#include "UI/Controls/RemainingControls.h"

#include "UI/Controls/Button.h"
#include "UI/Controls/Label.h"
#include "UI/Controls/TreeView.h"
#include "UI/Controls/TableView.h"

#include <algorithm>
#include <utility>

namespace NLS::UI
{
namespace
{
    UILayoutParams RowLayout()
    {
        UILayoutParams layout;
        layout.mode = UILayoutMode::Stack;
        layout.direction = UIStackDirection::Horizontal;
        layout.spacing = 4.0f;
        return layout;
    }
}

Toolbar::Toolbar(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Toolbar, std::move(name), nodeGuid)
{
    AddClass("toolbar");
    SetLayout(RowLayout());
}

void Toolbar::AddSeparator()
{
    auto separator = std::make_unique<UIElement>(UIElementType::Panel, "toolbar-separator");
    UILayoutParams layout;
    layout.size = { 1.0f, 20.0f };
    separator->SetLayout(layout);
    separator->AddClass("toolbar__separator");
    m_separators.push_back(&AddChild(std::move(separator)));
    MarkLayoutDirty();
}

void Toolbar::ClearItems()
{
    for (auto* item : m_items)
        if (auto* parent = item->GetParent())
            parent->RemoveChild(*item);
    for (auto* separator : m_separators)
        if (auto* parent = separator->GetParent())
            parent->RemoveChild(*separator);
    m_items.clear();
    m_itemCallbacks.clear();
    m_separators.clear();
    m_overflowItems.clear();
    if (m_overflowMenu != nullptr)
        m_overflowMenu->ClearChildren();
    if (m_overflowButton != nullptr)
        m_overflowButton->SetVisible(false);
    MarkLayoutDirty();
}

void Toolbar::SetOverflowEnabled(const bool enabled)
{
    m_overflowEnabled = enabled;
    RefreshOverflow();
}

void Toolbar::SetMaxVisibleItems(const uint32_t count)
{
    m_maxVisibleItems = count;
    RefreshOverflow();
}

void Toolbar::SetOverflowMenuOpen(const bool open)
{
    if (m_overflowMenu != nullptr)
        m_overflowMenu->SetVisible(open);
}

void Toolbar::RefreshOverflow()
{
    if (m_overflowButton == nullptr)
    {
        auto button = std::make_unique<Button>("more");
        UILayoutParams layout;
        layout.size = { 32.0f, 20.0f };
        button->SetLayout(layout);
        button->AddClass("toolbar__overflow");
        button->AddEventListener(UIEventType::Click, [this](UIEvent& event)
        {
            SetOverflowMenuOpen(!m_overflowMenu->GetStyle().visible);
            event.consumed = true;
        });
        m_overflowButton = &static_cast<Button&>(AddChild(std::move(button)));
        m_overflowButton->SetVisible(false);
    }
    if (m_overflowMenu == nullptr)
    {
        auto menu = std::make_unique<UIElement>(UIElementType::Panel, "toolbar-overflow-menu");
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.offsetMin = { 0.0f, 22.0f };
        layout.size = { 180.0f, 18.0f };
        layout.clipChildren = true;
        menu->SetLayout(layout);
        menu->AddClass("toolbar__overflow-menu");
        m_overflowMenu = &AddChild(std::move(menu));
        m_overflowMenu->SetVisible(false);
    }

    m_overflowItems.clear();
    m_overflowMenu->ClearChildren();
    const bool overflow = m_overflowEnabled && m_maxVisibleItems > 0u && m_items.size() > m_maxVisibleItems;
    for (uint32_t index = 0u; index < m_items.size(); ++index)
        m_items[index]->SetVisible(!overflow || index < m_maxVisibleItems);
    m_overflowButton->SetVisible(overflow);
    if (!overflow)
    {
        SetOverflowMenuOpen(false);
        return;
    }
    const uint32_t hiddenCount = static_cast<uint32_t>(m_items.size() - m_maxVisibleItems);
    UILayoutParams menuLayout = m_overflowMenu->GetLayout();
    menuLayout.size.y = static_cast<float>(hiddenCount) * 18.0f;
    m_overflowMenu->SetLayout(menuLayout);
    for (uint32_t index = m_maxVisibleItems; index < m_items.size(); ++index)
    {
        auto item = std::make_unique<Button>(m_items[index]->GetButtonText());
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.size = { 180.0f, 18.0f };
        layout.offsetMin = { 0.0f, static_cast<float>(index - m_maxVisibleItems) * 18.0f };
        item->SetLayout(layout);
        item->AddEventListener(UIEventType::Click, [this, index](UIEvent& event)
        {
            if (m_itemCallbacks[index])
                m_itemCallbacks[index]();
            SetOverflowMenuOpen(false);
            event.consumed = true;
        });
        m_overflowItems.push_back(&static_cast<Button&>(m_overflowMenu->AddChild(std::move(item))));
    }
    SetOverflowMenuOpen(false);
}

Button* Toolbar::AddItem(std::string text, std::function<void()> onClick)
{
    auto button = std::make_unique<Button>(std::move(text));
    UILayoutParams layout;
    // toolbar button texture is 18px tall in a single-line strip; 20 leaves its border
    // and text their room without the loose 24px items had.
    layout.size = { 0.0f, 20.0f };
    button->SetLayout(layout);
    if (onClick)
        button->AddEventListener(UIEventType::Click, [callback = std::move(onClick)](UIEvent&)
        {
            callback();
        });
    m_items.push_back(&static_cast<Button&>(AddChild(std::move(button))));
    return m_items.back();
}

GenericDropdownMenu::GenericDropdownMenu(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::GenericDropdownMenu, std::move(name), nodeGuid)
{
    AddClass("generic-dropdown-menu");
    AddClass("ui-popup");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Vertical;
    SetLayout(layout);
}

Button* GenericDropdownMenu::AddItem(std::string text, std::function<void()> onChoose)
{
    return AddItem(std::move(text), false, std::move(onChoose));
}

Button* GenericDropdownMenu::AddItem(std::string text, const bool checked, std::function<void()> onChoose)
{
    auto button = std::make_unique<Button>(checked ? ("[x] " + text) : std::move(text));
    if (onChoose)
    {
        button->AddEventListener(UIEventType::Click,
            [this, callback = std::move(onChoose)](UIEvent&)
            {
                callback();
                SetOpen(false);
            });
    }
    m_items.push_back(&static_cast<Button&>(AddChild(std::move(button))));
    m_items.back()->SetVisible(m_open);
    return m_items.back();
}

Button* GenericDropdownMenu::AddDisabledItem(std::string text)
{
    auto button = std::make_unique<Button>(std::move(text));
    button->SetEnabled(false);
    m_items.push_back(&static_cast<Button&>(AddChild(std::move(button))));
    m_items.back()->SetVisible(m_open);
    return m_items.back();
}

void GenericDropdownMenu::AddSeparator()
{
    auto separator = std::make_unique<UIElement>(UIElementType::Panel, "menu-separator");
    UILayoutParams layout;
    layout.size = { 0.0f, 1.0f };
    separator->SetLayout(layout);
    separator->AddClass("generic-dropdown-menu__separator");
    m_separators.push_back(&AddChild(std::move(separator)));
    m_separators.back()->SetVisible(m_open);
    MarkLayoutDirty();
}

void GenericDropdownMenu::ShowAt(const NLS::Maths::Vector2 position)
{
    UILayoutParams layout = GetLayout();
    layout.mode = UILayoutMode::Absolute;
    layout.offsetMin = position;
    SetLayout(layout);
    SetOpen(true);
}

void GenericDropdownMenu::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::KeyDown && event.keyCode == 27u)
    {
        SetOpen(false);
        event.consumed = true;
    }
}

void GenericDropdownMenu::SetOpen(const bool open)
{
    if (m_open == open)
        return;
    m_open = open;
    for (auto* item : m_items)
        item->SetVisible(open);
    for (auto* separator : m_separators)
        separator->SetVisible(open);
    MarkLayoutDirty();
    MarkPaintDirty();
}

TwoPaneSplitView::TwoPaneSplitView(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::TwoPaneSplitView, std::move(name), nodeGuid)
{
    AddClass("two-pane-split-view");
    SetLayout(RowLayout());
    auto left = std::make_unique<UIElement>(UIElementType::Panel, "left-pane");
    left->AddClass("two-pane-split-view__left");
    m_left = &AddChild(std::move(left));
    auto right = std::make_unique<UIElement>(UIElementType::Panel, "right-pane");
    right->AddClass("two-pane-split-view__right");
    m_right = &AddChild(std::move(right));
    SetSplitRatio(0.5f);
}

void TwoPaneSplitView::SetSplitRatio(const float ratio)
{
    m_ratio = (std::clamp)(ratio, 0.0f, 1.0f);
    MarkLayoutDirty();
}

TabDragger::TabDragger(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::TabDragger, std::move(name), nodeGuid)
{
    AddClass("tab-dragger");
    SetInteractive(true);
}

TreeViewElement::TreeViewElement(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::TreeView, std::move(name), nodeGuid)
    , m_tree(std::make_unique<TreeView>())
{
    AddClass("tree-view");
    SetInteractive(true);
    SetFocusable(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Vertical;
    SetLayout(layout);
}

TreeViewElement::~TreeViewElement() = default;

void TreeViewElement::SetModel(const TreeModel* model)
{
    m_tree->SetModel(model);
    Rebuild();
}

void TreeViewElement::SetSettings(const TreeViewSettings& settings)
{
    m_tree->SetSettings(settings);
    Rebuild();
}

void TreeViewElement::Rebuild()
{
    ClearChildren();
    m_builtRows = 0u;
    if (auto* root = m_tree->BuildFrame())
    {
        AddChild(m_tree->ReleaseRoot());
        m_builtRows = m_tree->GetVisibleRowCount();
        MarkLayoutDirty();
        MarkPaintDirty();
    }
}

bool TreeViewElement::HandleWheel(const double delta)
{
    const float range = m_tree->GetScrollRange();
    if (range <= 0.0f)
        return false;
    const float next = (std::clamp)(m_tree->GetScrollOffset() + static_cast<float>(delta),
        0.0f, range);
    if (next == m_tree->GetScrollOffset())
        return false;
    m_tree->SetScrollOffset(next);
    Rebuild();
    return true;
}

void TreeViewElement::SetScrollOffset(const float offset)
{
    m_tree->SetScrollOffset((std::max)(0.0f, offset));
    Rebuild();
}

bool TreeViewElement::Expand(const uint64_t nodeId)
{
    if (!m_tree->Expand(nodeId))
        return false;
    Rebuild();
    return true;
}

bool TreeViewElement::Collapse(const uint64_t nodeId)
{
    if (!m_tree->Collapse(nodeId))
        return false;
    Rebuild();
    return true;
}

void TreeViewElement::SetSelectedNode(const uint64_t nodeId)
{
    m_tree->SetSelectedNode(nodeId);
    Rebuild();
}

void TreeViewElement::SetSelectedNodes(const std::vector<uint64_t>& nodeIds)
{
    m_tree->SetSelectedNodes(nodeIds);
    Rebuild();
}

bool TreeViewElement::SelectNode(const uint64_t nodeId, const bool additive)
{
    const bool changed = m_tree->SelectNode(nodeId, additive);
    if (changed)
        Rebuild();
    return changed;
}

void TreeViewElement::SetNodeMoveCallback(std::function<bool(uint64_t, uint64_t, bool)> callback)
{
    m_tree->OnMoveRequest = std::move(callback);
}

void TreeViewElement::SetRenameRequestCallback(std::function<void(uint64_t, const std::string&)> callback)
{
    m_tree->OnRenameRequest = std::move(callback);
}

void TreeViewElement::OnDefaultAction(UIEvent& event)
{
    if (event.type != UIEventType::KeyDown)
        return;
    if (m_tree->HandleKeyNavigation(event.keyCode, event.modifiers))
    {
        Rebuild();
        event.consumed = true;
    }
}

uint32_t TreeViewElement::GetVisibleRowCount() const
{
    return m_tree->GetVisibleRowCount();
}

GridViewControl::GridViewControl(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::GridViewControl, std::move(name), nodeGuid)
    , m_table(std::make_unique<TableView>())
{
    AddClass("grid-view");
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
}

GridViewControl::~GridViewControl() = default;

void GridViewControl::Synchronize(const GridViewControl& source)
{
    if (this == &source)
        return;

    m_rowBuilder = source.m_rowBuilder;
    m_scrollChangedCallback = source.m_scrollChangedCallback;
    m_requestedScrollOffset = source.m_requestedScrollOffset;
    m_autoSizeToLayout = source.m_autoSizeToLayout;
    m_builtRows = source.m_builtRows;
    m_table->SetColumns(source.m_table->GetColumns());
    m_table->SetRowBuilder(m_rowBuilder);
    m_table->SetSettings(source.m_table->GetSettings());
    m_table->SetModel(source.m_table->GetModel());
    m_table->SetScrollOffset(m_requestedScrollOffset);
}

void GridViewControl::SetModel(const TableModel* model)
{
    m_table->SetModel(model);
    Rebuild();
}

void GridViewControl::SetSettings(const TableSettings& settings)
{
    m_table->SetSettings(settings);
    Rebuild();
}

void GridViewControl::SetRowBuilder(std::function<std::unique_ptr<UIElement>(const TableRow&, uint32_t)> builder)
{
    m_rowBuilder = std::move(builder);
    m_table->SetRowBuilder(m_rowBuilder);
    Rebuild();
}

void GridViewControl::SetColumns(std::vector<TableColumn> columns)
{
    m_table->SetColumns(std::move(columns));
    Rebuild();
}

void GridViewControl::SetColumnWidth(const std::string_view columnId, const float width)
{
    m_table->SetColumnWidth(columnId, width);
    Rebuild();
}

float GridViewControl::GetColumnWidth(const std::string_view columnId) const
{
    return m_table->GetColumnWidth(columnId);
}

bool GridViewControl::SortBy(const std::string_view columnId, const bool ascending)
{
    const bool sorted = m_table->SortBy(columnId, ascending);
    if (sorted)
        Rebuild();
    return sorted;
}

const std::string& GridViewControl::GetSortColumn() const
{
    return m_table->GetSortColumn();
}

bool GridViewControl::IsSortAscending() const
{
    return m_table->IsSortAscending();
}

void GridViewControl::SetSelectedRow(const uint64_t rowId)
{
    m_table->SetSelectedRow(rowId);
    Rebuild();
}

bool GridViewControl::SelectRow(const uint64_t rowId, const bool additive)
{
    const bool changed = m_table->SelectRow(rowId, additive);
    if (changed)
        Rebuild();
    return changed;
}

const std::vector<uint64_t>& GridViewControl::GetSelectedRows() const
{
    return m_table->GetSelectedRows();
}

std::optional<uint64_t> GridViewControl::GetSelectedRow() const
{
    return m_table->GetSelectedRow();
}

void GridViewControl::OnDefaultAction(UIEvent& event)
{
    if (event.type != UIEventType::KeyDown)
        return;
    if (m_table->HandleKeyNavigation(event.keyCode, event.modifiers))
    {
        Rebuild();
        event.consumed = true;
    }
}

void GridViewControl::Rebuild()
{
    ClearChildren();
    m_builtRows = 0u;
    if (auto* root = m_table->BuildFrame())
    {
        AddChild(m_table->ReleaseRoot());
        m_builtRows = m_table->GetModel() != nullptr ? m_table->GetModel()->GetRowCount() : 0u;
        MarkLayoutDirty();
        MarkPaintDirty();
    }
}

bool GridViewControl::HandleWheel(const double delta)
{
    const float range = m_table->GetScrollRange();
    if (range <= 0.0f)
        return false;
    const float next = (std::clamp)(m_table->GetScrollOffset() + static_cast<float>(delta),
        0.0f, range);
    if (next == m_table->GetScrollOffset())
        return false;
    m_table->SetScrollOffset(next);
    m_requestedScrollOffset = m_table->GetScrollOffset();
    if (m_scrollChangedCallback)
        m_scrollChangedCallback(m_requestedScrollOffset);
    Rebuild();
    return true;
}

void GridViewControl::SetScrollOffset(const float offset)
{
    m_requestedScrollOffset = (std::max)(0.0f, offset);
    const float previous = m_table->GetScrollOffset();
    m_table->SetScrollOffset(m_requestedScrollOffset);
    if (m_scrollChangedCallback && previous != m_table->GetScrollOffset())
        m_scrollChangedCallback(m_table->GetScrollOffset());
    Rebuild();
}

void GridViewControl::SetScrollChangedCallback(std::function<void(float)> callback)
{
    m_scrollChangedCallback = std::move(callback);
}

void GridViewControl::SetAutoSizeToLayout(const bool enabled)
{
    if (m_autoSizeToLayout == enabled)
        return;
    m_autoSizeToLayout = enabled;
    RefreshLayoutSettings();
}

void GridViewControl::RefreshLayoutSettings()
{
    if (!m_autoSizeToLayout)
        return;

    const auto& rect = GetLayoutRect();
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    auto settings = m_table->GetSettings();
    if (settings.width == rect.width && settings.height == rect.height)
        return;

    settings.width = rect.width;
    settings.height = rect.height;
    m_table->SetSettings(settings);
    const float previous = m_table->GetScrollOffset();
    m_table->SetScrollOffset(m_requestedScrollOffset);
    if (m_scrollChangedCallback && previous != m_table->GetScrollOffset())
    {
        m_requestedScrollOffset = m_table->GetScrollOffset();
        m_scrollChangedCallback(m_requestedScrollOffset);
    }
    Rebuild();
}

uint32_t GridViewControl::GetRowCount() const
{
    return m_table->GetModel() != nullptr ? m_table->GetModel()->GetRowCount() : 0u;
}
}
