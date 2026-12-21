#include "UI/Controls/NumericFieldDragger.h"

#include "UI/Core/UIElement.h"
#include <utility>

namespace NLS::UI
{
void NumericFieldDragger::Bind(UIElement& handle, NumericValue value, NumericFieldOptions options, ValueChanged changed)
{
    handle.SetInteractive(true);
    handle.SetFocusable(false);
    handle.AddEventListener(UIEventType::PointerDown, [this, value, options, changed = std::move(changed)](UIEvent& event)
                            {
        if (IsDragging() || !changed || event.target != event.currentTarget || !event.currentTarget->GetStyle().enabled)
            return;
        if (!m_field.Synchronize(value, options))
            return;
        m_field.BeginDrag();
        m_pointerId = event.pointerId;
        m_changed = changed;
        event.requestPointerWrap = true;
        event.StopPropagation(); });
    handle.AddEventListener(UIEventType::PointerMove, [this](UIEvent& event)
                            {
        if (!IsDragging() || m_pointerId != event.pointerId)
            return;
        const auto edit = m_field.Drag(event.delta.x, (event.modifiers & UIInputModifierShift) != 0u);
        if (edit.changed)
            m_changed(edit.value);
        event.StopPropagation(); });
    const auto end = [this](UIEvent& event)
    {
        if (!IsDragging() || m_pointerId != event.pointerId)
            return;
        Reset();
        event.StopPropagation();
    };
    handle.AddEventListener(UIEventType::PointerUp, end);
    handle.AddEventListener(UIEventType::PointerCancel, end);
}

void NumericFieldDragger::Reset()
{
    (void)m_field.EndDrag();
    m_changed = {};
}
} // namespace NLS::UI
