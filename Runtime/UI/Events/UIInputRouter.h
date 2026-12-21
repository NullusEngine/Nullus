#pragma once

#include "UI/Core/UIElement.h"
#include "UI/Events/InputEventQueue.h"
#include "UI/UIDef.h"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace NLS::UI
{
    class NLS_UI_API UIInputRouter final
    {
    public:
        void SetRoot(UIElement* root);
        [[nodiscard]] UIElement* GetRoot() const { return m_root; }
        [[nodiscard]] UIElement* GetHoveredElement() const { return m_hovered.element; }
        [[nodiscard]] UIElement* GetFocusedElement() const { return m_focused.element; }
        [[nodiscard]] bool HasPointerCapture() const { return !m_pointerCapture.empty(); }
        [[nodiscard]] bool HasPointerCapture(uint32_t pointerId) const { return m_pointerCapture.contains(pointerId); }
        /** @brief Reports whether the captured mouse needs unbounded movement.
         * @return True while the capturing gesture requests cursor wrapping.
         */
        [[nodiscard]] bool WantsPointerWrap() const;
        // The element currently owning the pointer, or null. A host resolves the pointer's shape
        // from this rather than from the hovered element: while a control owns the pointer the
        // pointer may be anywhere, and the owning control is what the gesture is doing.
        [[nodiscard]] UIElement* GetPointerCaptureElement(uint32_t pointerId = 0u) const
        {
            const auto found = m_pointerCapture.find(pointerId);
            return found != m_pointerCapture.end() ? found->second.element : nullptr;
        }
        [[nodiscard]] bool HasPointerDown() const { return !m_pointerDownTargets.empty(); }
        [[nodiscard]] bool HasPointerDown(uint32_t pointerId) const { return m_pointerDownTargets.contains(pointerId); }
        /**
         * @brief Whether the last key event was acted on by the focused control.
         * @return True only when a control consumed the key, not merely received it.
         * @note Dispatch reports delivery so callers can tell an empty surface from a key that
         * reached a control. A host deciding whether to also run its own shortcut needs this
         * instead: a row or plain panel receives keys without using them.
         */
        [[nodiscard]] bool WasLastKeyConsumed() const { return m_lastKeyConsumed; }

        UIElement* HitTest(NLS::Maths::Vector2 position) const;
        bool DispatchPointer(
            UIEventType type,
            NLS::Maths::Vector2 position,
            uint32_t pointerId = 0u,
            NLS::Maths::Vector2 delta = {},
            uint64_t timestamp = 0u,
            uint32_t modifiers = 0u,
            UIInputDevice device = UIInputDevice::Unknown,
            uint32_t viewportId = 0u);
        bool Dispatch(const UIInputEvent& event);
        /**
         * @brief Routes scrolling to the nearest consumer under the pointer.
         * @param position Pointer position in surface coordinates.
         * @param wheel Signed scroll distance.
         * @param timestamp Input sequence.
         * @param modifiers Modifier keys held during the sample.
         * @return Whether the scroll was delivered or consumed.
         */
        bool DispatchScroll(NLS::Maths::Vector2 position, float wheel, uint64_t timestamp = 0u, uint32_t modifiers = 0u);
        bool DispatchKey(UIEventType type, uint32_t keyCode, uint32_t modifiers = 0u, uint64_t timestamp = 0u);
        // The host installs this to map the hovered element's style cursor to a
        // platform cursor. The router only decides the value; it never touches a window.
        using CursorChangedCallback = std::function<void(UICursor)>;
        void SetCursorChangedCallback(CursorChangedCallback callback);
        [[nodiscard]] UICursor GetHoveredCursor() const { return m_hoveredCursor; }
        bool DispatchTextInput(std::string text, uint64_t timestamp = 0u);
        bool Navigate(UIFocusDirection direction, uint64_t timestamp = 0u);

        /** @brief Routes subsequent pointer events to one control until release.
         * @param pointerId Pointer being captured.
         * @param element Control that owns this gesture.
         * @param position Initial position for relative motion.
         * @param wrap Requests continuous motion across window edges.
         */
        void CapturePointer(uint32_t pointerId, UIElement& element, NLS::Maths::Vector2 position = {}, bool wrap = false);
        void ReleasePointer(uint32_t pointerId);
        void Focus(UIElement* element);
        void ClearFocus() { Focus(nullptr); }
        void CancelInput(bool clearFocus = true);
        void Clear();

    private:
        friend class PointerRouter;
        friend class KeyboardRouter;

        /** @brief Routes a pointer sample and optionally reports an actual click.
         * @param input Sample with pointer identity and position.
         * @param clicked Set on delivery of a synthetic click.
         * @return Whether the sample reached a control.
         */
        bool DispatchPointerEvent(const UIInputEvent& input, bool* clicked = nullptr);
        /** @brief Routes a wheel sample, retaining the consumer for gesture reporting.
         * @param event Wheel input and resulting target.
         * @return Whether a control received the event.
         */
        bool DispatchScrollEvent(UIEvent& event);
        bool DispatchToTarget(UIEvent& event, UIElement* target);
        std::vector<UIElement*> BuildPath(UIElement* target) const;
        void CollectFocusable(UIElement& element, std::vector<UIElement*>& output) const;
        void UpdateHoveredCursor();

        /// @brief Keeps a lookup key while reconciliation may destroy the current instance.
        struct InputTarget
        {
            UIElement* element = nullptr;
            uint64_t identity = 0u;
            uint32_t clickCount = 1u;
            NLS::Maths::Vector2 position{};
            bool wrapPointer = false;
            UIElementType type{};
            std::string name;

            /// @brief Captures the target while it is still attached.
            /// @param target Live element or null to clear the binding.
            void Bind(UIElement* target);

            /// @brief Resolves the target using only elements owned by the new tree.
            /// @param root Current root or null when the tree was removed.
            void Rebind(UIElement* root);
        };

        UIElement* m_root = nullptr;
        InputTarget m_hovered;
        InputTarget m_focused;
        InputTarget m_previousPress;
        uint32_t m_previousPointer = 0u;
        std::unordered_map<uint32_t, InputTarget> m_pointerCapture;
        std::unordered_map<uint32_t, InputTarget> m_pointerDownTargets;
        bool m_dropdownOpen = false;
        int32_t m_dropdownHoveredRow = -1;
        bool m_lastKeyConsumed = false;
        UICursor m_hoveredCursor = UICursor::Default;
        CursorChangedCallback m_cursorChangedCallback;
    };
}
