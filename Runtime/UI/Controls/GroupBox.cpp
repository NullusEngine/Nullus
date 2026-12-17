#include "UI/Controls/GroupBox.h"

#include "UI/Controls/Label.h"

#include <utility>

namespace NLS::UI
{
GroupBox::GroupBox(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::GroupBox, std::move(name), nodeGuid)
{
    AddClass("group-box");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Vertical;
    layout.align = UIAlign::Stretch;
    layout.spacing = 2.0f;
    SetLayout(layout);

    auto title = std::make_unique<Label>("group-box-title");
    title->AddClass("group-box-title");
    UILayoutParams titleLayout;
    titleLayout.margin = { 6.0f, 2.0f };
    title->SetLayout(titleLayout);
    title->SetInteractive(false);
    m_titleLabel = &static_cast<Label&>(AddChild(std::move(title)));

    auto content = std::make_unique<UIElement>(UIElementType::Panel, "group-box-content");
    UILayoutParams contentLayout;
    contentLayout.flexGrow = 1.0f;
    content->SetLayout(contentLayout);
    content->AddClass("group-box-content");
    m_content = &AddChild(std::move(content));
}

void GroupBox::SetTitle(std::string title)
{
    SetTitleProperty(std::move(title));
}

void GroupBox::SetTitleProperty(std::string title)
{
    if (m_title == title)
        return;
    m_title = std::move(title);
    if (m_titleLabel)
        m_titleLabel->SetText(m_title);
    MarkLayoutDirty();
    MarkPaintDirty();
}

void GroupBox::AddContent(std::unique_ptr<UIElement> content)
{
    if (m_content != nullptr && content != nullptr)
        m_content->AddChild(std::move(content));
}
}
