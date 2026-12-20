#pragma once

#include "UI/Events/UIEventProvider.h"

#include <Input/InputTypes.h>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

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
    /**
     * @brief Routes provider events to the consumers that asked for them.
     *
     * A single registry holds the active provider and a priority-ordered list of consumers, and a
     * provider publishes by calling Dispatch. No host owns the translation or the delivery order:
     * a host subscribes, and the same provider serves every host in the process.
     *
     * This is an instance rather than process-wide state, because the engine runs a host per window
     * and a test must be able to stand one up without affecting anything else.
     */
    class NLS_UI_API UIEventRegistry final
    {
    public:
        UIEventRegistry() = default;
        ~UIEventRegistry();

        UIEventRegistry(const UIEventRegistry&) = delete;
        UIEventRegistry& operator=(const UIEventRegistry&) = delete;

        /**
         * @brief Installs the provider the registry drives.
         * @param provider Provider to own; null leaves the registry without one.
         * @note Shuts the previous provider down and initializes the new one.
         */
        void SetProvider(std::unique_ptr<IUIEventProvider> provider);
        [[nodiscard]] IUIEventProvider* GetProvider() const { return m_provider.get(); }

        /**
         * @brief Subscribes to the event stream.
         * @param consumer Receives events; returning true stops delivery.
         * @param priority Lower numbers are called first.
         * @param kinds Kinds this consumer wants; empty means all of them.
         * @return Handle to pass to Unsubscribe.
         */
        [[nodiscard]] uint64_t Subscribe(UIInputEventConsumer consumer, int32_t priority = 0,
            std::span<const UIInputEventKind> kinds = {});

        /// @brief Removes a subscription. A handle that is already gone is ignored.
        void Unsubscribe(uint64_t handle);

        /**
         * @brief Publishes one event to the subscribers in priority order.
         * @param event Event and its kind.
         * @return True when a consumer handled it.
         */
        bool Dispatch(const UIInputProviderEvent& event);

        /**
         * @brief Reads the platform once and publishes what changed.
         * @note A no-op when no provider is installed or nobody is subscribed, which is what keeps
         * an unused registry from touching the platform at all.
         */
        void Pump(const Input::InputSystem& input, std::span<const Windowing::TextInputOperation> text,
            const Windowing::TextCompositionState& composition, Input::WindowId window);

        /// @brief Forwards a focus change to the provider.
        void OnFocusChanged(bool focus);

        /// @brief Shuts the provider down and drops every subscription.
        void Shutdown();

    private:
        struct Subscription
        {
            uint64_t handle = 0u;
            UIInputEventConsumer consumer;
            int32_t priority = 0;
            std::vector<UIInputEventKind> kinds;
        };

        std::unique_ptr<IUIEventProvider> m_provider;
        std::vector<Subscription> m_subscriptions;
        uint64_t m_nextHandle = 1u;
    };
}
