#include "UI/Controls/ToolbarPopupSearchField.h"

namespace NLS::UI
{
ToolbarPopupSearchField::ToolbarPopupSearchField(std::string name, const NLS::Guid nodeGuid)
    : ToolbarSearchField(std::move(name), nodeGuid)
{
    AddClass("toolbar-popup-search-field");
    SetElementType(UIElementType::ToolbarPopupSearchField);

    auto menu = std::make_unique<ToolbarMenu>(GetName() + "/menu");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.anchorMin = { 1.0f, 0.0f };
    layout.anchorMax = { 1.0f, 1.0f };
    layout.offsetMin = { -26.0f, 2.0f };
    layout.offsetMax = { -2.0f, -2.0f };
    menu->SetLayout(layout);
    m_menuButton = &static_cast<ToolbarMenu&>(AddChild(std::move(menu)));
}

void ToolbarPopupSearchField::ResolveMenuButton()
{
    m_menuButton = nullptr;
    for (const auto& child : GetChildren())
    {
        if (child == nullptr)
            continue;
        if (auto* menu = dynamic_cast<ToolbarMenu*>(child.get()))
            m_menuButton = menu;
    }
}

void ToolbarPopupSearchField::SetPopupManager(PopupManager& manager)
{
    ResolveMenuButton();
    if (m_menuButton != nullptr)
        m_menuButton->SetPopupManager(manager);
}

void ToolbarPopupSearchField::SetMenuBuilder(std::function<std::unique_ptr<UIElement>()> builder)
{
    ResolveMenuButton();
    if (m_menuButton != nullptr)
        m_menuButton->SetMenuBuilder(std::move(builder));
}

void ToolbarPopupSearchField::SetOwnerToken(const uint64_t token)
{
    ResolveMenuButton();
    if (m_menuButton != nullptr)
        m_menuButton->SetOwnerToken(token);
}

void ToolbarPopupSearchField::Synchronize(const ToolbarPopupSearchField& source)
{
    if (this == &source)
        return;
    ResolveMenuButton();
    auto* sourceMenu = source.m_menuButton;
    if (m_menuButton != nullptr && sourceMenu != nullptr)
        m_menuButton->Synchronize(*sourceMenu);
    // The text itself syncs through the generic TextField path in the reconciler.
    ToolbarSearchField::Synchronize(source.GetText(), source.GetOptions());
}
}
