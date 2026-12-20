#pragma once

#include "UI/Events/InputEventQueue.h"

#include <Input/InputTypes.h>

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
    /**
     * @brief The kinds of event a provider can produce, as the registry filters on them.
     *
     * It exists so a consumer can ask for pointer events without receiving every key, and so the
     * provider can describe what it emitted without the registry having to inspect the payload.
     */
    enum class UIInputEventKind : uint8_t
    {
        Invalid = 0,
        KeyEvent = 1,
        PointerEvent = 2,
        TextInputEvent = 3,
        ImeCompositionEvent = 4,
        NavigationEvent = 5,
    };

    /**
     * @brief One event and the kind it belongs to.
     */
    struct UIInputProviderEvent
    {
        UIInputEventKind kind = UIInputEventKind::Invalid;
        UIInputEvent event{};
    };

    /**
     * @brief Receives provider events.
     * @return True when the consumer handled the event, which stops delivery.
     */
    using UIInputEventConsumer = std::function<bool(const UIInputProviderEvent&)>;

    /**
     * @brief The platform-independent side of a provider.
     *
     * The registry owns one of these and drives it; a host never calls it directly. A provider
     * reads whatever platform source it was built on and publishes through the registry, so the
     * consumer side is the same for every platform.
     */
    class NLS_UI_API IUIEventProvider
    {
    public:
        virtual ~IUIEventProvider() = default;

        /// @brief Prepares the provider's platform resources.
        virtual void Initialize() = 0;
        /// @brief Releases them.
        virtual void Shutdown() = 0;
        /**
         * @brief Reads the platform once and publishes what changed.
         * @param input Platform input queue to read.
         * @param text Committed text operations, in sequence order.
         * @param composition The IME pre-edit as the platform reports it now.
         * @param window The window whose samples belong to the calling surface.
         */
        virtual void Update(const Input::InputSystem& input,
            std::span<const Windowing::TextInputOperation> text,
            const Windowing::TextCompositionState& composition,
            Input::WindowId window) = 0;
        /// @brief Tells the provider the host gained or lost input focus.
        virtual void OnFocusChanged(bool focus) = 0;
    };
}
