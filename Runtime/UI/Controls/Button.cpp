#include "UI/Controls/Button.h"

#include "UI/Text/UITextMeasure.h"

#include <algorithm>

namespace NLS::UI
{
namespace
{
    // The line height a label needs, from the font size the style carries.
    //
    // 1.25 is the same proportion UITextMeasure uses for a single line elsewhere in the framework, named here rather
    // than repeated as a literal: a button whose text sat tighter than a label's would look like a different control
    // even when both were told the same font size.
    constexpr float kLabelLineHeightFactor = 1.25f;

    // The average advance per character when the atlas is not available to measure exactly.
    //
    // This is a deliberate approximation and it is worth saying why it is acceptable: an exact advance needs the font
    // atlas, a button's intrinsic width matters only when the layout has not fixed it, and a host that cares about
    // precise sizing gives the button an explicit width. Getting it wrong by a few pixels makes the button slightly
    // wider or narrower; getting it wrong by a large factor would mean the constant is wrong for the face, which is
    // a font substitution problem rather than a layout one.
    constexpr float kLabelAverageAdvance = 0.6f;

    // Counts the code points a UTF-8 string is made of.
    //
    // Not the byte count: a label of CJK characters is three bytes each and the same visual width as one Latin
    // character's, so measuring in bytes would size a Chinese label at three times the width it needs while sizing a
    // Latin one correctly. Counting bytes would be right for English and wrong everywhere else, which is the kind of
    // assumption that surfaces only when the first translation arrives.
    [[nodiscard]] size_t CountCodepoints(const std::string& text)
    {
        size_t count = 0u;
        for (const char character : text)
        {
            // A continuation byte is 0b10xxxxxx. Counting the bytes that are NOT continuation bytes counts the
            // characters.
            if ((static_cast<unsigned char>(character) & 0xC0u) != 0x80u)
                ++count;
        }
        return count;
    }
}

Button::Button(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Button, std::move(name), nodeGuid)
{
    // A button states that it is hit-testable, rather than being recognised as one by a list of type tags in the
    // base constructor. The list is still there for elements built by tag, but a control that exists as a class no
    // longer depends on it -- which is what makes the list removable rather than permanent.
    SetAccessibilityRole(UIAccessibilityRole::Button);
    SetInteractive(true);
    AddClass("ui-button");
}



void Button::SetButtonText(std::string text)
{
    if (m_text == text)
        return;

    m_text = std::move(text);
    MarkPaintDirtyForElement();

    // The label decides the intrinsic size, so a text change is a layout change and not merely a repaint. Getting this
    // wrong is what makes a button's box fail to grow with a longer label, which reads as a clipped caption.
    MarkLayoutDirty();
}

void Button::SetAppearanceOptions(const ButtonAppearanceOptions& appearance)
{
    m_appearance = appearance;
    // Colours only: the geometry did not change, so this is a repaint and asking for a relayout would cost one for
    // nothing.
    MarkPaintDirtyForElement();
}

void Button::SynchronizeBehaviour(const ButtonOptions& behaviour)
{
    m_controller.Synchronize(behaviour);
}

NLS::Maths::Vector2 Button::MeasureContent(const NLS::Maths::Vector2 availableContentSize) const
{
    // An empty label has no intrinsic size. An icon-only button is legitimate, so this returns zero rather than
    // inventing a minimum -- the caller that wants a square says so with the element's size, and a minimum invented
    // here would fight it.
    if (m_text.empty())
    {
        (void)availableContentSize;
        return {};
    }

    const float fontSize = static_cast<float>(GetFontPixelSize());
    const float lineHeight = fontSize * kLabelLineHeightFactor;
    const float intrinsicWidth = static_cast<float>(CountCodepoints(m_text)) * fontSize * kLabelAverageAdvance;

    // The width is capped at what is available, because a label wider than its box would clip. The height is not:
    // a button that wrapped would need a second line, and that is a decision for a layout mode this control does not
    // have rather than something to guess at.
    const float width = availableContentSize.x > 0.0f
        ? (std::min)(intrinsicWidth, availableContentSize.x)
        : intrinsicWidth;

    return { width, lineHeight };
}

void Button::OnPaint(UiPaintContext& context) const
{
    if (m_text.empty() || !context.IsValid())
        return;

    auto& snapshot = context.Snapshot();
    const auto rect = context.ToSurface(GetLayoutRect());
    const auto& style = GetStyle();
    const float fontSize = static_cast<float>(GetFontPixelSize());
    const float lineHeight = fontSize * kLabelLineHeightFactor;
    const float measuredWidth = MeasureTextWidth(m_text, GetFontPixelSize());
    const float intrinsicWidth = measuredWidth > 0.0f
        ? measuredWidth
        : static_cast<float>(CountCodepoints(m_text)) * fontSize * kLabelAverageAdvance;
    // The text run is shaped after the tree finishes, so align it here while preserving the authored inset.
    const float textIndent = (std::max)(0.0f, style.textIndent);
    const float availableWidth = (std::max)(0.0f, rect.width - textIndent);
    const float remainingWidth = (std::max)(0.0f, availableWidth - intrinsicWidth);
    float textX = rect.x + textIndent;
    if (style.textAlign == UITextAlign::Center)
        textX += remainingWidth * 0.5f;
    else if (style.textAlign == UITextAlign::Right)
        textX += remainingWidth;
    const float textY = rect.y + (std::max)(0.0f, (rect.height - lineHeight) * 0.5f);
    UIDrawTextRun run;
    run.text = m_text;
    run.x = textX;
    run.y = textY;
    run.width = rect.width;
    run.height = rect.height;
    run.fontPixelSize = GetFontPixelSize();
    run.fontSize = static_cast<float>(run.fontPixelSize);
    run.fontAssetId = GetFontAssetId();
    run.color = {style.color.r, style.color.g, style.color.b,
        std::clamp(style.color.a * style.opacity, 0.0f, 1.0f)};
    run.clipIndex = context.GetClipIndex();
    run.sortKey = static_cast<uint64_t>(context.GetDepth());
    run.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());
    snapshot.AddTextRun(std::move(run));
    snapshot.diagnostics.textRunCount = static_cast<uint32_t>(snapshot.textRuns.size());
}

void Button::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::Submit)
    {
        // Submit already targets this button. Deliver the same Click listeners as pointer activation.
        UIEvent click = event;
        click.type = UIEventType::Click;
        click.phase = UIEventPhase::Target;
        click.target = this;
        click.currentTarget = this;
        click.consumed = false;
        click.defaultPrevented = false;
        click.propagationStopped = false;
        InvokeEventListeners(click, true);
        InvokeEventListeners(click, false);
        if (click.defaultPrevented)
        {
            // A listener refused the activation. The event is still consumed, because this control was the one asked
            // and it has answered -- reporting it as unhandled would let the base's switches act on it too.
            event.consumed = true;
            return;
        }
        NotifyActivated(click);
        event.consumed = true;
        return;
    }

    if (event.type != UIEventType::Click)
        return;

    // A click whose press began elsewhere is not a click on this button. The router is supposed to make that
    // distinction before dispatching, so reaching here means it was already decided; the check is not repeated.
    NotifyActivated(event);
    event.consumed = true;
}

void Button::NotifyActivated(UIEvent& source)
{
    if (!GetStyle().enabled || !IsVisibleInHierarchy())
        return;

    // The activation itself goes through the controller, which owns the repeat and toggle rules. Asking it rather than
    // flipping a flag here is what keeps a push button, a toggle and a repeat button from each getting those rules
    // slightly different.
    const ControlResult outcome = m_controller.Activate();
    if (!outcome.changed && !outcome.started)
        return;

    // A toggle's new state is reported as a value change, which is the event a host binds to when it wants to know
    // what the toggle now is rather than that it was clicked.
    if (outcome.changed)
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
}

ControlResult Button::OnPointerPress()
{
    return m_controller.OnPointerDown();
}

ControlResult Button::OnPointerMove(const bool inside)
{
    return m_controller.OnPointerMove(inside);
}

ControlResult Button::OnPointerRelease(const bool inside)
{
    return m_controller.OnPointerUp(inside);
}

ControlResult Button::OnPointerAbort()
{
    return m_controller.OnPointerCancel();
}

ControlResult Button::Activate()
{
    return m_controller.Activate();
}

ControlResult Button::Tick(const float deltaSeconds)
{
    return m_controller.Tick(deltaSeconds);
}
} // namespace NLS::UI
