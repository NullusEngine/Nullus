#pragma once

#include "UI/Controls/NumericField.h"

#include <functional>

namespace NLS::UI
{
class UIElement;

/** @brief Keeps one typed numeric drag alive across rebuilds of its label or axis caption. */
class NLS_UI_API NumericFieldDragger final
{
public:
    using ValueChanged = std::function<void(const NumericValue&)>;

    /**
     * @brief Enables unbounded horizontal dragging on a numeric field handle.
     * @param handle Label or caption receiving the press.
     * @param value Initial value at the precision of the edited field.
     * @param options Sensitivity and limits for the gesture.
     * @param changed Receives each distinct value during the gesture.
     * @note The dragger must outlive the handles bound to it.
     */
    void Bind(UIElement& handle, NumericValue value, NumericFieldOptions options, ValueChanged changed);

    /** @brief Ends the gesture without reverting changes already delivered. */
    void Reset();

    /** @brief Reports whether a handle owns an active drag.
     * @return True between an accepted press and release or cancellation.
     */
    [[nodiscard]] bool IsDragging() const { return m_field.IsDragging(); }

private:
    NumericField m_field;
    ValueChanged m_changed;
    uint32_t m_pointerId = 0u;
};
} // namespace NLS::UI
