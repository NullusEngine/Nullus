#include "UI/Controls/HelpBox.h"

#include "UI/Controls/Label.h"
#include "UI/Controls/Shape.h"

#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace NLS::UI
{
namespace
{
    // The severity icon colours (the same glyphs the help box skin draws): a tinted disc
    // for info, yellow for warning, red for error. A runtime control cannot read the editor
    // palette, so the values live in both places and are kept in step by eye.
    const NLS::Maths::Color kInfoBadge{ 0.36f, 0.62f, 0.90f, 1.0f };
    const NLS::Maths::Color kWarningBadge{ 1.0f, 0.75f, 0.0f, 1.0f };
    const NLS::Maths::Color kErrorBadge{ 0.97f, 0.07f, 0.07f, 1.0f };
    const NLS::Maths::Color kGlyph{ 1.0f, 1.0f, 1.0f, 1.0f };
}

HelpBox::HelpBox(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::HelpBox, std::move(name), nodeGuid)
{
    AddClass("help-box");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Horizontal;
    layout.align = UIAlign::Center;
    layout.spacing = 6.0f;
    SetLayout(layout);

    // The severity icon: a badge Shape with its letter over it, in an 18px cell at the row's
    // left. A runtime control has no editor icon atlas to draw from, so the badge is vector
    // geometry in the skin's colours.
    auto icon = std::make_unique<UIElement>(UIElementType::Panel, "help-box-icon");
    UILayoutParams iconLayout;
    iconLayout.size = { 18.0f, 18.0f };
    iconLayout.margin = { 6.0f, 0.0f };
    iconLayout.flexShrink = 0.0f;
    icon->SetLayout(iconLayout);
    icon->SetInteractive(false);

    auto shape = std::make_unique<Shape>("help-box-icon-shape");
    UILayoutParams shapeLayout;
    shapeLayout.mode = UILayoutMode::Absolute;
    shapeLayout.size = { 18.0f, 18.0f };
    shape->SetLayout(shapeLayout);
    shape->SetInteractive(false);
    m_iconShape = &static_cast<Shape&>(icon->AddChild(std::move(shape)));

    (void)AddChild(std::move(icon));

    auto label = std::make_unique<Label>("help-box-message");
    UILayoutParams labelLayout;
    labelLayout.margin = { 0.0f, 4.0f };
    labelLayout.flexGrow = 1.0f;
    label->SetLayout(labelLayout);
    m_label = &static_cast<Label&>(AddChild(std::move(label)));

    RebuildIcon();
}

void HelpBox::RebuildIcon()
{
    if (m_iconShape == nullptr)
        return;
    m_iconShape->ClearShapes();
    // Glyph geometry: a disc with an "i", a triangle with a "!", and a disc with a cross,
    // all in white, scaled into the 18px cell.
    if (m_severity == 1u)
    {
        m_iconShape->AddShapePolygon(
            { NLS::Maths::Vector2{ 9.0f, 1.2f }, NLS::Maths::Vector2{ 16.8f, 16.2f }, NLS::Maths::Vector2{ 1.2f, 16.2f } },
            kWarningBadge);
        m_iconShape->AddShapeLine({ 9.0f, 5.0f }, { 9.0f, 10.4f }, 2.3f, kGlyph);
        m_iconShape->AddShapeCircle({ 9.0f, 13.4f }, 1.2f, kGlyph);
    }
    else if (m_severity >= 2u)
    {
        m_iconShape->AddShapeCircle({ 9.0f, 9.0f }, 8.0f, kErrorBadge);
        m_iconShape->AddShapeLine({ 6.2f, 6.2f }, { 11.8f, 11.8f }, 2.0f, kGlyph);
        m_iconShape->AddShapeLine({ 11.8f, 6.2f }, { 6.2f, 11.8f }, 2.0f, kGlyph);
    }
    else
    {
        m_iconShape->AddShapeCircle({ 9.0f, 9.0f }, 8.0f, kInfoBadge);
        m_iconShape->AddShapeCircle({ 9.0f, 4.2f }, 1.15f, kGlyph);
        m_iconShape->AddShapeLine({ 9.0f, 6.6f }, { 9.0f, 12.4f }, 2.3f, kGlyph);
    }
}

void HelpBox::SetMessage(std::string message)
{
    if (m_label)
        m_label->SetText(std::move(message));
    MarkLayoutDirty();
}

const std::string& HelpBox::GetMessage() const
{
    static const std::string empty;
    return m_label ? m_label->GetText() : empty;
}

void HelpBox::SetSeverity(const uint32_t severity)
{
    m_severity = severity;
    // The previous severity's class must go: classes only accumulate otherwise, and with three
    // severity rules in the sheet the last one added would win for the wrong reason.
    RemoveClass("help-box--info");
    RemoveClass("help-box--warning");
    RemoveClass("help-box--error");
    AddClass(severity == 0u ? "help-box--info"
        : (severity == 1u ? "help-box--warning" : "help-box--error"));
    RebuildIcon();
    MarkPaintDirty();
}
}
