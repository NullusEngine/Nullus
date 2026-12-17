#include "UI/Controls/Foldout.h"

#include "UI/Controls/DisclosureArrow.h"
#include "UI/Rendering/UiPaintContext.h"
#include "UI/Controls/Label.h"

#include <algorithm>

namespace NLS::UI
{
Foldout::Foldout(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Foldout, std::move(name), nodeGuid)
{
    SetInteractive(true);
    AddClass("foldout");

    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Vertical;
    rootLayout.align = UIAlign::Stretch;
    SetLayout(rootLayout);

    auto header = std::make_unique<UIElement>(UIElementType::Panel, "foldout-header");
    UILayoutParams headerLayout;
    headerLayout.mode = UILayoutMode::Stack;
    headerLayout.direction = UIStackDirection::Horizontal;
    headerLayout.align = UIAlign::Center;
    headerLayout.spacing = 4.0f;
    headerLayout.size = { 0.0f, m_headerHeight };
    header->SetLayout(headerLayout);
    header->SetInteractive(false);
    header->AddClass("foldout__header");
    m_header = &AddChild(std::move(header));

    auto label = std::make_unique<Label>("foldout-label");
    UILayoutParams labelLayout;
    labelLayout.margin.x = m_arrowWidth;
    labelLayout.size = { 0.0f, m_headerHeight };
    label->SetLayout(labelLayout);
    label->AddClass("foldout__label");
    m_label = &static_cast<Label&>(m_header->AddChild(std::move(label)));

    auto content = std::make_unique<UIElement>(UIElementType::Panel, "foldout-content");
    UILayoutParams contentLayout;
    contentLayout.mode = UILayoutMode::Stack;
    contentLayout.direction = UIStackDirection::Vertical;
    contentLayout.align = UIAlign::Stretch;
    content->SetLayout(contentLayout);
    content->SetInteractive(false);
    content->AddClass("foldout__content");
    m_content = &AddChild(std::move(content));
    SetExpanded(true);
}

void Foldout::SetExpanded(const bool expanded)
{
    if (m_expanded == expanded)
        return;
    SetExpandedWithoutNotify(expanded);
    if (OnValueChanged)
        OnValueChanged(m_expanded);
    UIEvent event;
    event.type = UIEventType::ValueChanged;
    event.target = this;
    event.currentTarget = this;
    event.phase = UIEventPhase::Target;
    InvokeEventListeners(event, false);
}

void Foldout::SetExpandedWithoutNotify(const bool expanded)
{
    if (m_expanded == expanded)
        return;
    m_expanded = expanded;
    if (m_content != nullptr)
        m_content->SetVisible(expanded);
    MarkLayoutDirty();
    MarkPaintDirty();
}

void Foldout::SetValue(const bool value)
{
    SetExpanded(value);
}

void Foldout::SetValueProperty(const bool value)
{
    SetExpandedWithoutNotify(value);
}

void Foldout::SetText(std::string text)
{
    SetTextProperty(std::move(text));
}

void Foldout::SetTextProperty(std::string text)
{
    m_text = std::move(text);
    if (m_label)
        m_label->SetText(m_text);
    MarkLayoutDirty();
    MarkPaintDirty();
}

void Foldout::AddContent(std::unique_ptr<UIElement> content)
{
    if (m_content != nullptr && content != nullptr)
        m_content->AddChild(std::move(content));
}

void Foldout::SetHeaderHeight(const float height)
{
    m_headerHeight = (std::max)(0.0f, height);
    if (m_header != nullptr)
    {
        UILayoutParams layout = m_header->GetLayout();
        layout.size.y = m_headerHeight;
        m_header->SetLayout(layout);
    }
    MarkLayoutDirty();
}

NLS::Maths::Vector2 Foldout::MeasureContent(const NLS::Maths::Vector2 availableContentSize) const
{
    return { (std::min)(availableContentSize.x, 0.0f), m_expanded ? 0.0f : m_headerHeight };
}

void Foldout::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;
    const auto headerRect = m_header != nullptr ? m_header->GetLayoutRect() : NLS::Maths::Rect{};
    const auto colour = GetStyle().color;
    const float centreY = headerRect.y + headerRect.height * 0.5f;
    // foldout arrow is drawn in a 13px box at the header's left edge, centred on the
    // line; the label margin (m_arrowWidth) already leaves room for exactly that box.
    const float arrowSize = (std::min)(13.0f, headerRect.height);
    DrawDisclosureArrow(
        context,
        {headerRect.x + 2.0f, centreY - arrowSize * 0.5f, arrowSize, arrowSize},
        m_expanded ? DisclosureArrowDirection::Down : DisclosureArrowDirection::Right,
        colour);
}

void Foldout::OnDefaultAction(UIEvent& event)
{
    if (event.type != UIEventType::Click && event.type != UIEventType::Submit &&
        event.type != UIEventType::PointerDown)
        return;
    const auto headerRect = m_header != nullptr ? m_header->GetLayoutRect() : NLS::Maths::Rect{};
    const bool overArrow = event.position.x <= headerRect.x + m_arrowWidth;
    if (!overArrow && !m_toggleOnLabelClick && event.type != UIEventType::Submit)
        return;
    SetExpanded(!m_expanded);
    event.consumed = true;
}
}
