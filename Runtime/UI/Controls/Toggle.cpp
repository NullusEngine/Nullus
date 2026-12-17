#include "UI/Controls/Toggle.h"

#include "UI/Controls/Buttons/ButtonAppearance.h"
#include "UI/Controls/ControlGeometry.h"

#include <algorithm>
#include <array>

namespace NLS::UI
{
Toggle::Toggle(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Toggle, std::move(name), nodeGuid)
{
    // Stated here rather than inferred from the type tag by the base constructor. A toggle receives routed pointer
    // events -- that is what makes it clickable -- so it has to be hit-testable.
    AddClass("ui-toggle");
    SetAccessibilityRole(UIAccessibilityRole::Toggle);
    SetInteractive(true);
}

void Toggle::Synchronize(const ToggleOptions& options)
{
    // The value is written through SetOn so a host that synchronises every frame does not repaint for a value that
    // did not move. The rest of the options are copied verbatim.
    const bool changed = m_options.isOn != options.isOn || m_options.isMixed != options.isMixed;
    const bool paintChanged = m_options.rowLayout != options.rowLayout ||
        m_options.markSide != options.markSide || m_options.markPadding != options.markPadding ||
        m_options.markShape != options.markShape;
    m_options.togglesOnPress = options.togglesOnPress;
    m_options.markShape = options.markShape;
    m_options.rowLayout = options.rowLayout;
    m_options.markSide = options.markSide;
    m_options.markPadding = options.markPadding;
    m_options.control = options.control;
    m_options.isOn = options.isOn;
    m_options.isMixed = options.isMixed;
    if (changed || paintChanged)
        MarkPaintDirtyForElement();

    // The gesture machine is re-told the mode and the interaction flags, but not the toggle state: that state is
    // shown by this element, and re-synchronising it into the controller would make the controller believe a press
    // already happened. What the controller needs is what kind of button this is, which is always a toggle.
    ButtonOptions buttonOptions;
    buttonOptions.mode = EButtonMode::Toggle;
    buttonOptions.control = options.control;
    m_controller.Synchronize(buttonOptions);
}

bool Toggle::SetOn(const bool on)
{
    if (m_options.isOn == on && !m_options.isMixed)
        return false;

    m_options.isOn = on;
    m_options.isMixed = false;
    // The mark changed, the box did not: a repaint, not a relayout. A toggle whose size depended on its value would
    // shift everything beside it every time it was clicked.
    MarkPaintDirtyForElement();
    return true;
}

void Toggle::SetOnProperty(const bool on)
{
    // Ignores the changed report for the same reason Slider::SetValueProperty does: a document write has nobody to
    // tell, and what matters is that it goes through SetOn and marks the paint dirty.
    (void)SetOn(on);
}

NLS::Maths::Vector2 Toggle::MeasureContent(const NLS::Maths::Vector2 availableContentSize) const
{
    (void)availableContentSize;

    // A square the height of a line of text. A toggle has no label of its own -- a form puts the label beside it as
    // a separate element -- so its intrinsic size is the mark plus room to breathe around it.
    //
    // Returned on both axes so the layout does not have to be told: a checkbox dropped into a row with no size
    // should still be a checkbox, not a strip the width of the row.
    const float fontSize = static_cast<float>(GetFontPixelSize());
    const float side = fontSize > 0.0f ? fontSize * kMarkToFontRatio : kDefaultMarkSide;
    return { side, side };
}

void Toggle::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;

    const auto fullRect = context.ToSurface(GetLayoutRect());
    if (fullRect.width <= 0.0f || fullRect.height <= 0.0f)
        return;

    // A row toggle draws only the leading mark; the element's shared background is the row itself.
    // A standalone toggle keeps the mark filling the element, which is what form layouts expect.
    Maths::Rect rect = fullRect;
    if (m_options.rowLayout)
    {
        const float fontSize = static_cast<float>(GetFontPixelSize());
        const float side = m_options.markSide > 0.0f ? m_options.markSide
            : (std::max)(1.0f, fontSize * kMarkToFontRatio);
        const float padding = (std::max)(0.0f, m_options.markPadding);
        rect = {fullRect.x + padding, fullRect.y + (fullRect.height - side) * 0.5f, side, side};
    }

    // The box is drawn from the same appearance a button uses, which is why this reuses ResolveButtonAppearance
    // rather than deriving five colours again: a toggle and a sticky toolbar button that sat beside each other with
    // slightly different hover shades would look like a mistake. The one difference is the value: a checkbox's
    // box does not change colour when it is on -- toggle skin draws the same box in both states and
    // only the mark appears -- so the toggled button colour is dropped here. (GetAppearance still reports it
    // for hosts that draw a sticky button out of a toggle.)
    const auto appearance = ResolveButtonAppearance(m_controller, IsHovered(), GetStyle().enabled, m_appearance);
    constexpr float kOpacityFloor = 0.0f;
    const float opacity = (std::clamp)(GetStyle().opacity, 0.0f, 1.0f);
    auto boxFill = appearance.background;
    if (appearance.toggled && !appearance.held)
        boxFill = m_appearance.normal;
    const auto alpha = std::clamp(boxFill.a * opacity, kOpacityFloor, 1.0f);
    const std::array<float, 4> markColor{ appearance.label.r, appearance.label.g, appearance.label.b,
        std::clamp(appearance.label.a * opacity, kOpacityFloor, 1.0f) };
    auto& snapshot = context.Snapshot();
    const auto clipIndex = context.GetClipIndex();
    const auto boxDepth = static_cast<uint64_t>(context.GetDepth());

    const auto mixToward = [](const NLS::Maths::Color& from, const NLS::Maths::Color& toward, const float amount)
    {
        const float t = (std::clamp)(amount, 0.0f, 1.0f);
        return NLS::Maths::Color{
            from.r + (toward.r - from.r) * t,
            from.g + (toward.g - from.g) * t,
            from.b + (toward.b - from.b) * t,
            from.a + (toward.a - from.a) * t,
        };
    };
    // The rim is the fill moved away from the panel behind it: skin lightens the top edge
    // and darkens the bottom, and one flat rim colour derived from the fill's luminance is the
    // closest a single colour gets in both skins.
    const float luminance = 0.2126f * boxFill.r + 0.7152f * boxFill.g + 0.0722f * boxFill.b;
    const auto boxBorder = luminance < 0.5f
        ? mixToward(boxFill, NLS::Maths::Color{ 1.0f, 1.0f, 1.0f, boxFill.a }, 0.38f)
        : mixToward(boxFill, NLS::Maths::Color{ 0.0f, 0.0f, 0.0f, boxFill.a }, 0.38f);
    const std::array<float, 4> borderColor{ boxBorder.r, boxBorder.g, boxBorder.b, alpha };
    const std::array<float, 4> fillColor{ boxFill.r, boxFill.g, boxFill.b, alpha };

    if (m_options.markShape == EToggleMark::Radio)
    {
        // A radio button is the same box drawn round: a ring with the fill inside it, and the
        // centre dot radio skin paints when the button is on.
        const float radius = (std::min)(rect.width, rect.height) * 0.5f;
        const float centreX = rect.x + rect.width * 0.5f;
        const float centreY = rect.y + rect.height * 0.5f;
        if (alpha > 0.0f && radius > 0.0f)
        {
            snapshot.AddFilledCircle({ centreX, centreY }, radius, borderColor, 24u, clipIndex, boxDepth);
            if (radius > 1.0f)
                snapshot.AddFilledCircle(
                    { centreX, centreY }, radius - 1.0f, fillColor, 24u, clipIndex, boxDepth + 1u);
        }
        if ((m_options.isOn || m_options.isMixed) && radius > 2.0f)
            snapshot.AddFilledCircle(
                { centreX, centreY }, radius * 0.5f, markColor, 24u, clipIndex, boxDepth + 2u);
        return;
    }

    // The box, rounded and rimmed like the skin's: a square filled quad reads as a coloured block
    // beside the rounded fields around it.
    constexpr float kBoxCornerRadius = 2.0f;
    if (alpha > 0.0f)
    {
        AddRoundedRect(
            snapshot,
            rect.x, rect.y, rect.x + rect.width, rect.y + rect.height,
            kBoxCornerRadius, borderColor, clipIndex, boxDepth);
        if (rect.width > 2.0f && rect.height > 2.0f)
        {
            AddRoundedRect(
                snapshot,
                rect.x + 1.0f, rect.y + 1.0f, rect.x + rect.width - 1.0f, rect.y + rect.height - 1.0f,
                (std::max)(kBoxCornerRadius - 1.0f, 0.0f), fillColor, clipIndex, boxDepth + 1u);
        }
    }

    // A mixed toggle draws a horizontal bar; otherwise an on toggle draws a check. Both marks use quads so neither
    // depends on a font atlas glyph.
    if (m_options.isMixed)
    {
        const float inset = (std::max)(0.0f, (std::min)(rect.width, rect.height) * kCheckInsetRatio);
        const float left = rect.x + inset;
        const float right = rect.x + rect.width - inset;
        const float centerY = rect.y + rect.height * 0.5f;
        const float stroke = (std::max)(1.0f, (rect.height - inset * 2.0f) * kCheckStrokeRatio);
        if (right > left)
        {
            context.Snapshot().AddQuad(left, centerY - stroke * 0.5f, right, centerY + stroke * 0.5f,
                markColor,
                context.GetClipIndex(), 0u, boxDepth + 2u);
        }
        return;
    }

    if (!m_options.isOn)
        return;

    const float inset = (std::max)(0.0f, (std::min)(rect.width, rect.height) * kCheckInsetRatio);
    const float left = rect.x + inset;
    const float top = rect.y + inset;
    const float right = rect.x + rect.width - inset;
    const float bottom = rect.y + rect.height - inset;

    if (right <= left || bottom <= top)
        return;

    const float elbowX = left + (right - left) * kCheckElbowRatio;
    const float midY = top + (bottom - top) * kCheckMidRatio;
    const float halfStroke = (std::max)(0.75f, (bottom - top) * kCheckStrokeRatio * 0.5f);
    const std::array<float, 4>& color = markColor;
    const auto depth = boxDepth + 2u;
    context.Snapshot().AddTriangleFan(
        {{left - halfStroke, midY}, {left + halfStroke, midY - halfStroke}, {elbowX, bottom - halfStroke}, {elbowX, bottom + halfStroke}},
        color,
        context.GetClipIndex(),
        depth);
    context.Snapshot().AddTriangleFan(
        {{elbowX, bottom - halfStroke}, {right - halfStroke, top - halfStroke}, {right + halfStroke, top}, {elbowX, bottom + halfStroke}},
        color,
        context.GetClipIndex(),
        depth);
}

void Toggle::OnDefaultAction(UIEvent& event)
{
    if (event.type != UIEventType::Click && event.type != UIEventType::Submit)
        return;

    // A Submit reaches a focused toggle through the dialog's confirm key. It means the same thing as a click, so it
    // is handled the same way rather than being a second path with its own rules.
    const auto outcome = Flip();
    if (outcome.changed)
        NotifyValueChanged(event);

    // Consumed either way: the element was asked what the click means and it answered, including "nothing, it is
    // disabled". Leaving it unhandled would let the base's type switches act on it as well.
    event.consumed = true;
}

bool Toggle::TryGetCheckedValue(bool& outValue) const
{
    outValue = m_options.isOn;
    return true;
}

ControlResult Toggle::OnPointerDown()
{
    return m_controller.OnPointerDown();
}

ControlResult Toggle::OnPointerMove(const bool inside)
{
    return m_controller.OnPointerMove(inside);
}

ControlResult Toggle::OnPointerUp(const bool inside)
{
    // The controller reports its own completion when the press completed inside. That completion is what a flip
    // means, so the flip is applied only then -- a release outside is a cancelled press and must leave the value
    // alone.
    const auto press = m_controller.OnPointerUp(inside);
    if (!press.completed)
        return press;

    auto result = Flip();
    result.completed = true;
    return result;
}

ControlResult Toggle::OnPointerCancel()
{
    return m_controller.OnPointerCancel();
}

ControlResult Toggle::Activate()
{
    auto result = Flip();
    result.completed = true;
    return result;
}

ControlResult Toggle::Flip()
{
    ControlResult result{};

    // A disabled or read-only toggle flips nothing. It still reports what happened -- nothing -- rather than claiming
    // a change the host would then publish.
    if (m_options.control.disabled || m_options.control.readOnly)
        return result;

    // The press has to have been a press, not a slide. A toggle that flipped on pointer-down would fire on a drag
    // that started elsewhere and passed over it.
    m_options.isOn = !m_options.isOn;
    m_options.isMixed = false;
    result.changed = true;
    result.active = true;

    // The mark changed and the box did not: a repaint rather than a relayout.
    MarkPaintDirtyForElement();
    return result;
}

void Toggle::NotifyValueChanged(UIEvent& source)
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

ButtonAppearance Toggle::GetAppearance(const bool enabled) const
{
    // The value decides whether this shows as toggled, which is the one difference from a plain button: the
    // appearance resolver reads the controller, and the controller does not know the value because the element owns
    // it.
    auto appearance = ResolveButtonAppearance(m_controller, IsHovered(), enabled, m_appearance);
    appearance.toggled = m_options.isOn;
    if (m_options.isOn && enabled)
        appearance.background = m_appearance.toggled;
    return appearance;
}
} // namespace NLS::UI
