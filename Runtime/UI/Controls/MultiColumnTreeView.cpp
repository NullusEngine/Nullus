#include "UI/Controls/MultiColumnTreeView.h"

#include "UI/Controls/Button.h"
#include "UI/Controls/Label.h"

#include <algorithm>

namespace NLS::UI
{
namespace
{
    constexpr float kHeaderHeight = 24.0f;

    float TotalFraction(const std::vector<MultiColumn>& columns)
    {
        float total = 0.0f;
        for (const auto& column : columns)
            total += (std::max)(0.0f, column.widthFraction);
        return total > 0.0f ? total : 1.0f;
    }
}

MultiColumnTreeViewElement::MultiColumnTreeViewElement(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::MultiColumnTreeView, std::move(name), nodeGuid)
    , m_tree(std::make_unique<TreeView>())
{
    AddClass("multi-column-tree-view");
    SetInteractive(true);
    SetFocusable(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);

    AddEventCallback(UIEventClass::GeometryChanged, [this](EventBase&)
    {
        RefreshLayoutSettings();
    });
}

MultiColumnTreeViewElement::~MultiColumnTreeViewElement() = default;

void MultiColumnTreeViewElement::Synchronize(const MultiColumnTreeViewElement& source)
{
    if (this == &source)
        return;

    auto settings = source.m_tree->GetSettings();
    const auto& rect = GetLayoutRect();
    if (rect.width > 0.0f && rect.height > 0.0f)
    {
        settings.width = rect.width;
        settings.height = (std::max)(0.0f, rect.height - kHeaderHeight);
    }
    m_tree->SetSettings(settings);
    m_tree->SetModel(source.m_tree->GetModel());
    m_tree->CollapseAll();
    if (source.m_tree->GetModel() != nullptr)
    {
        std::vector<uint64_t> expanded;
        CollectExpanded(*source.m_tree->GetModel(), 0u, true, *source.m_tree, expanded);
        for (const uint64_t nodeId : expanded)
            (void)m_tree->Expand(nodeId);
    }
    m_tree->SetSelectedNodes(source.m_tree->GetSelectedNodes());
    m_columns = source.m_columns;
    m_cellTextProvider = source.m_cellTextProvider;
    OnColumnClicked = source.OnColumnClicked;
    Rebuild();
}

void MultiColumnTreeViewElement::CollectExpanded(const TreeModel& model, const uint64_t parentId,
    const bool isRoot, const TreeView& source, std::vector<uint64_t>& out) const
{
    const uint32_t count = isRoot ? model.GetRootCount() : model.GetChildCount(parentId);
    for (uint32_t index = 0; index < count; ++index)
    {
        TreeModelNode node{};
        if (isRoot)
            model.GetRoot(index, node);
        else
            model.GetChild(parentId, index, node);
        if (source.IsExpanded(node.nodeId))
        {
            out.push_back(node.nodeId);
            CollectExpanded(model, node.nodeId, false, source, out);
        }
    }
}

void MultiColumnTreeViewElement::SetModel(const TreeModel* model)
{
    m_tree->SetModel(model);
    Rebuild();
}

void MultiColumnTreeViewElement::SetSettings(const TreeViewSettings& settings)
{
    m_tree->SetSettings(settings);
    Rebuild();
}

void MultiColumnTreeViewElement::SetColumns(std::vector<MultiColumn> columns)
{
    m_columns = std::move(columns);
    Rebuild();
}

void MultiColumnTreeViewElement::SetCellTextProvider(
    std::function<std::string(uint32_t visibleIndex, uint32_t columnIndex)> provider)
{
    m_cellTextProvider = std::move(provider);
    Rebuild();
}

bool MultiColumnTreeViewElement::Expand(const uint64_t nodeId)
{
    const bool changed = m_tree->Expand(nodeId);
    if (changed)
        Rebuild();
    return changed;
}

bool MultiColumnTreeViewElement::Collapse(const uint64_t nodeId)
{
    const bool changed = m_tree->Collapse(nodeId);
    if (changed)
        Rebuild();
    return changed;
}

void MultiColumnTreeViewElement::SetSelectedNode(const uint64_t nodeId)
{
    m_tree->SetSelectedNode(nodeId);
    Rebuild();
}

void MultiColumnTreeViewElement::SetSelectedNodes(const std::vector<uint64_t>& nodeIds)
{
    m_tree->SetSelectedNodes(nodeIds);
    Rebuild();
}

bool MultiColumnTreeViewElement::SelectNode(const uint64_t nodeId, const bool additive)
{
    const bool changed = m_tree->SelectNode(nodeId, additive);
    if (changed)
        Rebuild();
    return changed;
}

void MultiColumnTreeViewElement::SetScrollOffset(const float offset)
{
    m_tree->SetScrollOffset(offset);
    Rebuild();
}

void MultiColumnTreeViewElement::RefreshLayoutSettings()
{
    const auto& rect = GetLayoutRect();
    if (rect.width <= 0.0f || rect.height <= kHeaderHeight)
        return;
    auto settings = m_tree->GetSettings();
    const float bodyHeight = rect.height - kHeaderHeight;
    if (settings.width == rect.width && settings.height == bodyHeight)
        return;
    settings.width = rect.width;
    settings.height = bodyHeight;
    m_tree->SetSettings(settings);
    Rebuild();
}

void MultiColumnTreeViewElement::Rebuild()
{
    ClearChildren();
    m_builtRows = 0u;

    if (!m_columns.empty())
    {
        auto header = std::make_unique<UIElement>(UIElementType::Panel, GetName() + "/header");
        UILayoutParams headerLayout;
        headerLayout.mode = UILayoutMode::Absolute;
        headerLayout.anchorMin = { 0.0f, 0.0f };
        headerLayout.anchorMax = { 1.0f, 0.0f };
        headerLayout.offsetMin = { 0.0f, 0.0f };
        headerLayout.offsetMax = { 0.0f, kHeaderHeight };
        header->SetLayout(headerLayout);

        const float total = TotalFraction(m_columns);
        float start = 0.0f;
        for (size_t column = 0; column < m_columns.size(); ++column)
        {
            const float fraction = (std::max)(0.0f, m_columns[column].widthFraction) / total;
            auto cell = std::make_unique<Button>(GetName() + "/header/" + std::to_string(column));
            cell->SetText(m_columns[column].title);
            UILayoutParams cellLayout;
            cellLayout.mode = UILayoutMode::Absolute;
            cellLayout.anchorMin = { start, 0.0f };
            cellLayout.anchorMax = { start + fraction, 1.0f };
            cellLayout.offsetMax = { -1.0f, 0.0f };
            cell->SetLayout(cellLayout);
            cell->AddEventListener(UIEventType::Click,
                [column](UIEvent& event)
                {
                    for (auto* ancestor = event.currentTarget; ancestor != nullptr; ancestor = ancestor->GetParent())
                    {
                        if (auto* owner = dynamic_cast<MultiColumnTreeViewElement*>(ancestor))
                        {
                            if (owner->OnColumnClicked)
                                owner->OnColumnClicked(static_cast<uint32_t>(column));
                            break;
                        }
                    }
                });
            header->AddChild(std::move(cell));
            start += fraction;
        }
        AddChild(std::move(header));
    }

    TreeViewFrameStats stats{};
    if (auto* root = m_tree->BuildFrame(&stats))
    {
        auto body = m_tree->ReleaseRoot();
        m_builtRows = stats.rowsBuilt;
        if (body != nullptr)
        {
            if (!m_columns.empty())
            {
                for (auto& child : body->GetChildren())
                {
                    if (child != nullptr)
                    {
                        auto layout = child->GetLayout();
                        layout.offsetMin.y += kHeaderHeight;
                        child->SetLayout(layout);
                    }
                }
            }
            const uint32_t begin = stats.firstVisibleRow >= m_tree->GetSettings().overscanRows
                ? stats.firstVisibleRow - m_tree->GetSettings().overscanRows
                : 0u;
            if (!m_columns.empty() && m_cellTextProvider)
            {
                // The controller's body is the root's first child; its children are the built rows.
                for (auto& bodyChild : body->GetChildren())
                {
                    uint32_t visibleIndex = begin;
                    for (auto& row : bodyChild->GetChildren())
                    {
                        if (row != nullptr)
                            AppendColumnCells(*row, visibleIndex);
                        ++visibleIndex;
                    }
                }
            }
            AddChild(std::move(body));
        }
    }
    MarkLayoutDirty();
    MarkPaintDirty();
}

void MultiColumnTreeViewElement::AppendColumnCells(UIElement& rowRoot, const uint32_t visibleIndex)
{
    if (m_columns.size() < 2u || !m_cellTextProvider)
        return;
    const float total = TotalFraction(m_columns);
    float start = 0.0f;
    for (size_t column = 0; column < m_columns.size(); ++column)
    {
        const float fraction = (std::max)(0.0f, m_columns[column].widthFraction) / total;
        if (column > 0u)
        {
            auto cell = std::make_unique<Label>(
                rowRoot.GetName() + "/cell/" + std::to_string(column));
            cell->SetText(m_cellTextProvider(visibleIndex, static_cast<uint32_t>(column)));
            cell->SetInteractive(false);
            UILayoutParams cellLayout;
            cellLayout.mode = UILayoutMode::Absolute;
            cellLayout.anchorMin = { start, 0.0f };
            cellLayout.anchorMax = { start + fraction, 1.0f };
            cellLayout.offsetMin = { 2.0f, 0.0f };
            cellLayout.offsetMax = { -2.0f, 0.0f };
            cell->SetLayout(cellLayout);
            rowRoot.AddChild(std::move(cell));
        }
        start += fraction;
    }
}

void MultiColumnTreeViewElement::OnDefaultAction(UIEvent& event)
{
    if (event.type != UIEventType::KeyDown)
        return;
    if (m_tree->HandleKeyNavigation(event.keyCode, event.modifiers))
    {
        Rebuild();
        event.consumed = true;
    }
}

bool MultiColumnTreeViewElement::HandleWheel(const double delta)
{
    const float current = m_tree->GetScrollOffset();
    const float next = (std::max)(0.0f, current + static_cast<float>(delta));
    if (next == current)
        return false;
    m_tree->SetScrollOffset(next);
    Rebuild();
    return true;
}
}
