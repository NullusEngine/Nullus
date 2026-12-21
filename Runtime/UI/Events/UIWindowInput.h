#pragma once

#include "UI/Events/UITextInput.h"
#include <Windowing/Inputs/PointerClickTracker.h>

#include <functional>
#include <optional>

namespace NLS::Windowing
{
class PlatformInputBackend;
}

namespace NLS::UI
{
/** @brief Converts client pixels or screen samples to the receiving UI surface. */
struct UIWindowMapping
{
    Maths::Vector2 scale{1.0f, 1.0f};
    Maths::Vector2 offset{};
    std::optional<Maths::Vector2> screenOrigin;
    bool allowUnfocusedPointer = true;
    bool acceptUnaddressed = false;
};

/** @brief Routes one native window's physical and text events in pump order. */
class NLS_UI_API UIWindowInput final
{
public:
    using Deliver = std::function<bool(const UIInputEvent&)>;
    using StateChange = std::function<bool(Input::InputEventType, uint64_t)>;

    /**
     * @brief Drains the sealed pump once, ending delivery if the surface closes.
     * @param input Physical device and focus state.
     * @param text Ordered text changes from the same pump.
     * @param window Window registered for this surface.
     * @param mapping Window-to-surface transform and routing policy.
     * @param deliver Routes a UI event and returns whether the surface is still open.
     * @param stateChange Handles focus or capture changes and returns whether delivery can continue.
     * @param canMergeHover Allows consecutive motion samples to be coalesced outside drags.
     */
    void Dispatch(const Input::InputSystem& input, std::span<const Windowing::TextInputOperation> text,
                  Input::WindowId window, const UIWindowMapping& mapping, const Deliver& deliver,
                  const StateChange& stateChange, const std::function<bool()>& canMergeHover = {});

    /**
     * @brief Converts a single sample from an already routed stream, including a Play view.
     * @param raw Original device event.
     * @param pointer Whether the device is a mouse.
     * @param mapping Transform for the receiving surface.
     * @return UI event, or no value for an unsupported or synthetic reset sample.
     */
    [[nodiscard]] std::optional<UIInputEvent> Translate(const Input::InputEvent& raw, bool pointer, const UIWindowMapping& mapping);

    /**
     * @brief Counts a pointer press with the platform double-click policy.
     * @param timestamp Physical event timestamp in seconds.
     * @param position Pointer position in the receiving surface.
     * @param button Physical button index.
     * @return Consecutive press count from one to three.
     */
    uint32_t CountPointerPress(double timestamp, Maths::Vector2 position, uint32_t button);

    /**
     * @brief Keeps native cursor wrapping in sync with the current UI capture.
     * @param backend Window input backend receiving the pointer events.
     * @param owner Stable owner for this surface, distinct from other capture users.
     * @param requested Whether a captured field needs unbounded movement this frame.
     */
    static void SyncPointerWrap(Windowing::PlatformInputBackend& backend, const void* owner, bool requested);

    /** @brief Starts a new input session without replaying the prior session.
     * @param through Last sequence already accounted for.
     */
    void Reset(uint64_t through = 0u);

    /** @brief Seeds pointer position before the next input sample.
     * @param position Position in surface coordinates.
     */
    void SetPointer(Maths::Vector2 position);

    /** @brief Reports the latest position in surface coordinates.
     * @return Null until the pointer is positioned.
     */
    [[nodiscard]] const std::optional<Maths::Vector2>& Pointer() const { return m_pointer; }

private:
    std::optional<Maths::Vector2> m_pointer;
    Windowing::PointerClickTracker m_clicks;
    uint64_t m_lastSequence = 0u;
};
} // namespace NLS::UI
