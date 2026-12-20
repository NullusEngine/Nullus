#pragma once

#include "UI/Events/UIEventProvider.h"

#include <Input/InputTypes.h>
#include <Math/Vector2.h>
#include <Windowing/Inputs/PointerClickTracker.h>

#include <cstdint>
#include <functional>
#include <span>
#include <string>

namespace NLS::Input
{
    class InputSystem;
}

namespace NLS::Windowing
{
    struct TextCompositionState;
    struct TextInputOperation;
}

namespace NLS::UI
{
    class UIEventRegistry;

    /**
     * @brief Turns the platform input pump into UI events.
     *
     * This is the one place that knows how a platform sample becomes a UIInputEvent: which buttons
     * are pointer events, how a click count is built, how a platform key becomes a UI key code, how
     * a text commit is delivered, and how the IME pre-edit is forwarded.
     *
     * Hosts used to keep their own copies of this translation and they drifted: one forwarded the
     * IME pre-edit and the other did not, so Chinese input showed a composition in one host and
     * nothing in the other. One implementation is what prevents that.
     *
     * The provider only reads and publishes; where an event goes is the registry's decision.
     */
    class NLS_UI_API UIInputManagerProvider final : public IUIEventProvider
    {
    public:
        /**
         * @brief Builds a provider that publishes into a registry.
         * @param registry Registry that receives the events.
         * @param mapPointer Platform sample to the calling surface's points. Called only for samples
         * that carry a position.
         * @param canCoalesceMoves Whether consecutive move samples may collapse into the last one.
         * Empty disables collapsing.
         */
        UIInputManagerProvider(UIEventRegistry& registry,
            std::function<Maths::Vector2(const Input::InputEvent&)> mapPointer,
            std::function<bool()> canCoalesceMoves = {});

        void Initialize() override;
        void Shutdown() override;
        void Update(const Input::InputSystem& input,
            std::span<const Windowing::TextInputOperation> text,
            const Windowing::TextCompositionState& composition,
            Input::WindowId window) override;
        void OnFocusChanged(bool focus) override;

        /**
         * @brief Seeds the pointer in surface points before the first sample arrives.
         * @param position Pointer position in the calling surface's coordinates.
         */
        void SetPointerPosition(Maths::Vector2 position);

        /**
         * @brief Whether the last key that reached a control was acted on.
         * @param query Asked after an event was published; empty means delivery alone counts.
         * @note A host with focusable rows that forward keys without acting on them supplies this so
         * an unrelated focused row cannot block a panel shortcut.
         */
        void SetKeyConsumedQuery(std::function<bool()> query) { m_keyConsumed = std::move(query); }

        [[nodiscard]] bool ConsumedKeyboardInput() const { return m_consumedKeyboard; }
        [[nodiscard]] bool ConsumedPointerInput() const { return m_consumedPointer; }

    private:
        void Publish(UIInputEventKind kind, UIInputEvent event);

        UIEventRegistry* m_registry = nullptr;
        std::function<Maths::Vector2(const Input::InputEvent&)> m_mapPointer;
        std::function<bool()> m_canCoalesceMoves;
        std::function<bool()> m_keyConsumed;

        uint64_t m_lastSequence = 0;
        Maths::Vector2 m_pointer{};
        bool m_hasPointer = false;
        Windowing::PointerClickTracker m_pointerClicks;
        /// @brief The last pre-edit shown to the UI; repeating it would restart the field's composition.
        std::string m_lastComposition;
        bool m_compositionActive = false;
        bool m_consumedKeyboard = false;
        bool m_consumedPointer = false;
    };
}
