#include "UI/Controls/ToolbarBreadcrumbs.h"

#include "UI/Controls/Button.h"
#include "UI/Controls/Label.h"

namespace NLS::UI
{
ToolbarBreadcrumbs::ToolbarBreadcrumbs(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::ToolbarBreadcrumbs, std::move(name), nodeGuid)
{
    AddClass("toolbar-breadcrumbs");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Horizontal;
    layout.spacing = 2.0f;
    SetLayout(layout);
}

void ToolbarBreadcrumbs::Synchronize(const ToolbarBreadcrumbs& source)
{
    if (this == &source)
        return;
    m_items = source.m_items;
    Rebuild();
}

void ToolbarBreadcrumbs::PushItem(std::string label, std::function<void()> clicked)
{
    m_items.emplace_back(std::move(label), std::move(clicked));
    Rebuild();
}

void ToolbarBreadcrumbs::PopItem()
{
    if (m_items.empty())
        return;
    m_items.pop_back();
    Rebuild();
}

void ToolbarBreadcrumbs::ClearItems()
{
    m_items.clear();
    Rebuild();
}

void ToolbarBreadcrumbs::Rebuild()
{
    ClearChildren();
    for (size_t index = 0; index < m_items.size(); ++index)
    {
        if (index > 0u)
        {
            auto separator = std::make_unique<Label>(GetName() + "/separator/" + std::to_string(index));
            separator->SetText("›");
            separator->SetInteractive(false);
            AddChild(std::move(separator));
        }

        auto segment = std::make_unique<Button>(GetName() + "/segment/" + std::to_string(index));
        segment->SetText(m_items[index].first);
        segment->AddEventListener(UIEventType::Click,
            [index](UIEvent& event)
            {
                for (auto* ancestor = event.currentTarget; ancestor != nullptr; ancestor = ancestor->GetParent())
                {
                    if (auto* owner = dynamic_cast<ToolbarBreadcrumbs*>(ancestor))
                    {
                        if (index < owner->m_items.size() && owner->m_items[index].second)
                            owner->m_items[index].second();
                        break;
                    }
                }
            });
        AddChild(std::move(segment));
    }
    MarkLayoutDirty();
}
}
