#include "UI/Controls/PropertyField.h"

#include "UI/Controls/Label.h"
#include "UI/Controls/TextField.h"
#include "UI/Rendering/UiPaintContext.h"

#include <algorithm>

namespace NLS::UI
{
namespace
{
UILayoutParams ValueEditorLayout(const std::string& label, const bool hasAxis)
{
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.anchorMax = {1.0f, 1.0f};
    if (hasAxis)
    {
        // The editor draws the box, so it spans the whole row and the caption is painted on
        // top of it in the leading cell. The text starts past that cell, which is what makes
        // the letter read as part of the field rather than as a label beside it.
        layout.anchorMin = {0.0f, 0.0f};
        layout.offsetMin = {0.0f, 0.0f};
        layout.offsetMax = {0.0f, 0.0f};
        return layout;
    }
    layout.anchorMin = {label.size() > 1u ? 0.45f : 0.0f, 0.0f};
    layout.offsetMin = {label.size() == 1u ? 18.0f : 0.0f, 0.0f};
    layout.offsetMax = {0.0f, 0.0f};
    return layout;
}

// Applies the caption's leading reservation to the text field an axis row hosts. Kept beside
// the layout rule because the two have to agree: the editor spans the row only when its own
// text starts past the caption cell.
void SyncAxisTextPadding(UIElement& editor, const bool hasAxis)
{
    auto* textField = dynamic_cast<TextField*>(&editor);
    if (textField == nullptr)
        return;
    TextFieldOptions options = textField->GetOptions();
    const float padding = hasAxis ? kAxisCaptionWidth : 0.0f;
    if (options.textPadding == padding)
        return;
    options.textPadding = padding;
    textField->Synchronize(textField->GetText(), options);
}
} // namespace

PropertyField::PropertyField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::PropertyField, std::move(name), nodeGuid)
{
    AddClass("ui-property-field");
    // Hit-testable for the row's own gestures (a boolean row toggles on click, an axis caption
    // starts a scrub), but never a keyboard focus target: the editor inside the row is.
    SetInteractive(true);
    SetFocusable(false);
}

void PropertyField::SetLabel(std::string label)
{
    m_label = std::move(label);
    if (m_valueEditor)
        m_valueEditor->SetLayout(ValueEditorLayout(m_label, !m_axis.empty()));
    MarkPaintDirty();
}

void PropertyField::SetAxis(std::string axis)
{
    if (m_axis == axis)
        return;
    m_axis = std::move(axis);
    RefreshAxisCaption();
    LayoutValueEditor();
    MarkPaintDirty();
}

void PropertyField::SetValueText(std::string value)
{
    if (m_valueText == value)
        return;
    m_valueText = std::move(value);
    if (OnValueChanged)
        OnValueChanged(m_valueText);
    MarkPaintDirty();
}

void PropertyField::SetKind(const UIPropertyKind kind)
{
    m_kind = kind;
    MarkPaintDirty();
}

void PropertyField::SetMixed(const bool mixed)
{
    m_mixed = mixed;
    MarkPaintDirty();
}

void PropertyField::SetReadOnly(const bool readOnly)
{
    m_readOnly = readOnly;
    if (m_valueEditor != nullptr)
        m_valueEditor->SetEnabled(!m_readOnly);
    if (m_axisCaption != nullptr)
        m_axisCaption->SetEnabled(!m_readOnly);
    MarkPaintDirty();
}

void PropertyField::SetValueSelected(const bool selected)
{
    m_valueSelected = selected;
    MarkPaintDirty();
}

void PropertyField::SetValueEditor(std::unique_ptr<UIElement> editor)
{
    if (!editor)
        return;
    editor->SetEnabled(!m_readOnly);
    m_valueEditor = editor.get();
    AddChild(std::move(editor));
    LayoutValueEditor();
    // The caption has to sit above the editor that spans the row, or the editor would take
    // every press that lands on the letter.
    if (m_axisCaption != nullptr)
    {
        auto detached = RemoveChild(*m_axisCaption);
        m_axisCaption = static_cast<Label*>(&AddChild(std::move(detached)));
    }
    MarkLayoutDirty();
    MarkPaintDirty();
}

void PropertyField::LayoutValueEditor()
{
    if (m_valueEditor == nullptr)
        return;
    m_valueEditor->SetLayout(ValueEditorLayout(m_label, !m_axis.empty()));
    SyncAxisTextPadding(*m_valueEditor, !m_axis.empty());
}

void PropertyField::RefreshAxisCaption()
{
    if (m_axis.empty())
    {
        if (m_axisCaption != nullptr)
        {
            auto detached = RemoveChild(*m_axisCaption);
            m_axisCaption = nullptr;
        }
        return;
    }

    if (m_axisCaption == nullptr)
    {
        auto caption = std::make_unique<Label>(GetName() + "/axis");
        caption->AddClass("ui-property-field__axis");
        // The letter starts at the same inset the field gives its own text instead of sitting
        // flush against the border. The caption cell itself still starts at the field's edge,
        // so the whole leading cell remains the scrub handle.
        UIStyle captionStyle = caption->GetStyle();
        captionStyle.textIndent = kTextPadding;
        caption->SetStyle(captionStyle);
        caption->SetInteractive(true);
        caption->SetFocusable(false);
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.anchorMax = {0.0f, 1.0f};
        layout.size = {kAxisCaptionWidth, 0.0f};
        caption->SetLayout(layout);
        m_axisCaption = static_cast<Label*>(&AddChild(std::move(caption)));
    }
    m_axisCaption->SetText(m_axis);
    m_axisCaption->SetEnabled(!m_readOnly);
}

NLS::Maths::Vector2 PropertyField::MeasureContent(const NLS::Maths::Vector2) const
{
    return { 0.0f, 20.0f };
}

void PropertyField::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;
    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    const auto clipIndex = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth());
    const auto& style = GetStyle();
    const auto layout = ValueEditorLayout(m_label, !m_axis.empty());
    const float labelWidth = layout.offsetMin.x + layout.anchorMin.x * rect.width;
    const float padding = 4.0f;
    const float valueX = rect.x + labelWidth;
    const auto valueColor = m_valueSelected
        ? NLS::Maths::Color{ style.color.r * 0.8f, style.color.g * 0.8f, style.color.b * 0.8f, style.opacity }
        : NLS::Maths::Color{ style.color.r * 0.55f, style.color.g * 0.55f, style.color.b * 0.55f, style.opacity };
    if (!m_valueEditor)
        context.Snapshot().AddQuad(valueX, rect.y + 2.0f, rect.x + rect.width - 2.0f, rect.y + rect.height - 2.0f, {valueColor.r, valueColor.g, valueColor.b, valueColor.a}, clipIndex, 0u, depth);

    const auto appendRun = [&context, clipIndex, depth](const std::string& text, float x, float y, float width,
        const NLS::Maths::Color& colour, const uint16_t size)
    {
        if (text.empty())
            return;
        UIDrawTextRun run;
        run.text = text;
        run.x = x;
        run.y = y;
        run.width = width;
        run.height = static_cast<float>(size) * 1.25f;
        run.fontSize = static_cast<float>(size);
        run.fontPixelSize = size;
        run.color = { colour.r, colour.g, colour.b, colour.a };
        run.clipIndex = clipIndex;
        run.sortKey = depth;
        run.batchAnchor = static_cast<uint32_t>(context.Snapshot().batches.size());
        context.Snapshot().AddTextRun(std::move(run));
    };

    // The caption is a child label, so this paints only the gutter label and the read-only
    // value text; the caption draws itself in the row's colour.
    if (m_axis.empty())
    {
        appendRun(m_label, rect.x + padding, rect.y + 3.0f, labelWidth - padding * 2.0f,
            { style.color.r, style.color.g, style.color.b, style.opacity }, GetFontPixelSize());
    }
    if (m_valueEditor == nullptr && (!m_valueText.empty() || m_mixed))
    {
        const std::string value = m_mixed ? "—" : m_valueText;
        appendRun(value, valueX + padding, rect.y + 3.0f, rect.x + rect.width - valueX - padding * 2.0f,
            { style.color.r, style.color.g, style.color.b, m_readOnly ? style.opacity * 0.6f : style.opacity },
            GetFontPixelSize());
    }
}

void PropertyField::OnDefaultAction(UIEvent& event)
{
    if (m_readOnly || event.type != UIEventType::Click && event.type != UIEventType::PointerDown)
        return;
    if (m_kind == UIPropertyKind::Bool)
    {
        m_valueText = (m_valueText == "true" || m_valueText == "1") ? "false" : "true";
        if (OnValueChanged)
            OnValueChanged(m_valueText);
        MarkPaintDirty();
        event.consumed = true;
    }
}
}
