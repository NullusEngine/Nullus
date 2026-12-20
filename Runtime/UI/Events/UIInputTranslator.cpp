#include "UI/Events/UIInputTranslator.h"

#include "UI/Events/UIEventRegistry.h"

#include <Input/InputSystem.h>
#include <Windowing/Inputs/TextInputService.h>
#include <Windowing/Inputs/WindowKeyToUiKey.h>

#include <chrono>
#include <utility>

namespace NLS::UI
{
namespace
{
    // A double click is the platform's own notion; the engine reads one fixed window and distance so
    // a host and a test agree without querying the OS.
    constexpr uint64_t kDoubleClickIntervalMs = 400u;
    const Maths::Vector2 kDoubleClickDistance{4.0f, 4.0f};

    // A run of moves with nothing between them is one hover position as far as the UI is concerned.
    // Collapsing them keeps a high-rate mouse from publishing dozens of identical hit tests.
    bool IsContinuousMotion(const Input::InputEvent& first, const Input::InputEvent& next)
    {
        // A sequence gap can hold a text commit from the separate IME queue.
        return next.type == Input::InputEventType::PointerMove && next.sequence == first.sequence + 1u &&
               next.window == first.window && next.device == first.device && next.source == first.source &&
               next.modifiers == first.modifiers && next.flags == first.flags;
    }
} // namespace

UIInputManagerProvider::UIInputManagerProvider(UIEventRegistry& registry,
    std::function<Maths::Vector2(const Input::InputEvent&)> mapPointer,
    std::function<bool()> canCoalesceMoves)
    : m_registry(&registry)
    , m_mapPointer(std::move(mapPointer))
    , m_canCoalesceMoves(std::move(canCoalesceMoves))
{
}

void UIInputManagerProvider::Initialize()
{
    m_lastSequence = 0;
    m_hasPointer = false;
    m_pointerClicks.Reset();
    m_lastComposition.clear();
    m_compositionActive = false;
    m_consumedKeyboard = false;
    m_consumedPointer = false;
}

void UIInputManagerProvider::Shutdown()
{
}

void UIInputManagerProvider::SetPointerPosition(const Maths::Vector2 position)
{
    m_pointer = position;
    m_hasPointer = true;
}

void UIInputManagerProvider::OnFocusChanged(const bool)
{
    // Leaving the window ends any click series: the next press is a first click even when it lands
    // where the previous one did.
    m_pointerClicks.Reset();
}

void UIInputManagerProvider::Publish(const UIInputEventKind kind, UIInputEvent event)
{
    if (m_registry == nullptr)
        return;
    const bool handled = m_registry->Dispatch({kind, std::move(event)});
    if (kind == UIInputEventKind::PointerEvent)
    {
        if (handled)
            m_consumedPointer = true;
    }
}

void UIInputManagerProvider::Update(const Input::InputSystem& input,
    const std::span<const Windowing::TextInputOperation> text,
    const Windowing::TextCompositionState& composition, const Input::WindowId window)
{
    m_consumedKeyboard = false;
    m_consumedPointer = false;

    // The IME pre-edit goes out before the pump's samples: a composition carries no sequence, so
    // ordering it against the commits would need one the platform does not give. The field keeps
    // the composition out of its buffer until the commit arrives, so showing it early cannot
    // duplicate text.
    if (composition.active)
    {
        if (composition.text != m_lastComposition || !m_compositionActive)
        {
            UIInputEvent event;
            event.type = UIEventType::ImeCompositionUpdate;
            event.device = UIInputDevice::Text;
            event.text = composition.text;
            Publish(UIInputEventKind::ImeCompositionEvent, std::move(event));
            m_lastComposition = composition.text;
            m_compositionActive = true;
        }
    }
    else if (m_compositionActive)
    {
        UIInputEvent event;
        event.type = UIEventType::ImeCompositionCancel;
        event.device = UIInputDevice::Text;
        Publish(UIInputEventKind::ImeCompositionEvent, std::move(event));
        m_lastComposition.clear();
        m_compositionActive = false;
    }

    const uint64_t through = input.GetEventPumpSequence();
    const auto* state = input.GetWindowState(window);
    if (state == nullptr)
    {
        m_lastSequence = through;
        m_hasPointer = false;
        return;
    }
    if (through <= m_lastSequence)
        return;

    if (!m_hasPointer)
        m_pointer = input.GetMousePosition();

    const auto belongs = [window](Input::WindowId source)
    {
        return !source || source == window;
    };

    // WindowState is the final state, and a completed click can precede a focus transfer in the same
    // pump, so the focus the samples saw is resolved from the samples rather than the final state.
    bool focused = state->focused;
    for (const auto& raw : input.GetEvents())
    {
        if (raw.sequence > through)
            break;
        if (raw.sequence <= m_lastSequence || raw.window != window)
            continue;
        if (raw.type == Input::InputEventType::FocusGained || raw.type == Input::InputEventType::FocusLost)
        {
            focused = raw.type == Input::InputEventType::FocusLost;
            break;
        }
    }

    auto remainingText = text;
    const auto deliverText = [&](const uint64_t sequence)
    {
        while (!remainingText.empty() && remainingText.front().sequence <= sequence)
        {
            const auto& commit = remainingText.front();
            if (focused && commit.sequence > m_lastSequence && belongs(commit.window) && !commit.text.empty())
            {
                UIInputEvent event;
                event.type = UIEventType::TextInput;
                event.device = UIInputDevice::Text;
                event.timestamp = commit.sequence;
                event.text = commit.text;
                Publish(UIInputEventKind::TextInputEvent, std::move(event));
            }
            remainingText = remainingText.subspan(1);
        }
    };

    const size_t eventCount = input.GetEvents().size();
    for (size_t index = 0; index < eventCount; ++index)
    {
        const auto sequence = input.GetEvents()[index].sequence;
        if (sequence <= m_lastSequence)
            continue;
        if (sequence > through)
            break;
        deliverText(sequence);

        // A published event can append samples through a nested native message loop.
        const auto events = input.GetEvents().first(eventCount);
        const auto& first = events[index];
        if (!belongs(first.window))
            continue;
        const bool coalesce = m_canCoalesceMoves && m_canCoalesceMoves();
        if (coalesce && first.type == Input::InputEventType::PointerMove &&
            first.device == input.GetMouse() &&
            (first.flags == Input::InputEventFlags::None ||
                first.flags == Input::InputEventFlags::ScreenPosition) &&
            index + 1u < eventCount && IsContinuousMotion(first, events[index + 1u]))
        {
            while (index + 1u < eventCount && events[index + 1u].sequence <= through &&
                   (remainingText.empty() || remainingText.front().sequence > events[index + 1u].sequence) &&
                   IsContinuousMotion(events[index], events[index + 1u]))
                ++index;
        }

        const auto& raw = events[index];
        if (raw.type == Input::InputEventType::FocusLost || raw.type == Input::InputEventType::CaptureLost ||
            raw.type == Input::InputEventType::DeviceReset || raw.type == Input::InputEventType::DeviceRemoved)
        {
            if (raw.type == Input::InputEventType::FocusLost)
            {
                focused = false;
                m_hasPointer = false;
                m_pointerClicks.Reset();
            }
            continue;
        }
        if (raw.type == Input::InputEventType::FocusGained)
        {
            focused = true;
            continue;
        }
        if ((static_cast<uint8_t>(raw.flags) & static_cast<uint8_t>(Input::InputEventFlags::FocusReset)) != 0u)
            continue;
        const auto* device = input.FindDevice(raw.device);
        if (device == nullptr || device->descriptor.kind == Input::DeviceKind::Gamepad)
            continue;
        const bool pointer = device->descriptor.kind == Input::DeviceKind::Mouse;
        // Pointer samples are addressed to the window under the pointer, so hover and wheel reach
        // the surface being hovered without a click first; keyboard and text stay focus-gated.
        if (!focused && !pointer)
            continue;

        UIInputEvent event;
        event.device = pointer ? UIInputDevice::Mouse : UIInputDevice::Keyboard;
        event.timestamp = raw.sequence;
        event.deviceId = raw.device.value;
        event.modifiers = raw.modifiers;
        UIInputEventKind kind = UIInputEventKind::Invalid;
        if (pointer)
        {
            const bool button = raw.type == Input::InputEventType::ButtonDown ||
                raw.type == Input::InputEventType::ButtonUp;
            const bool positioned = (static_cast<uint8_t>(raw.flags) &
                static_cast<uint8_t>(Input::InputEventFlags::ScreenPosition)) != 0u;
            if (raw.type == Input::InputEventType::PointerMove || (button && positioned))
            {
                if (m_mapPointer)
                    m_pointer = m_mapPointer(raw);
            }
            m_hasPointer = true;
            event.position = m_pointer;
            kind = UIInputEventKind::PointerEvent;
            if (raw.type == Input::InputEventType::PointerMove)
                event.type = UIEventType::PointerMove;
            else if (raw.type == Input::InputEventType::Wheel)
            {
                event.type = UIEventType::Scroll;
                event.wheel = -static_cast<float>(raw.y);
            }
            else if (raw.control == 0 && raw.type == Input::InputEventType::ButtonDown)
            {
                event.type = UIEventType::PointerDown;
                event.mouseButton = 0u;
                const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                event.clickCount = m_pointerClicks.Press(static_cast<uint64_t>(nowMs), m_pointer,
                    0u, kDoubleClickIntervalMs, kDoubleClickDistance);
            }
            else if (raw.control == 0 && raw.type == Input::InputEventType::ButtonUp)
            {
                event.type = UIEventType::PointerUp;
                event.mouseButton = 0u;
            }
            else if (raw.control == 1 && raw.type == Input::InputEventType::ButtonDown)
                event.type = UIEventType::ContextMenu;
            else if (raw.control == 2 && raw.type == Input::InputEventType::ButtonDown)
            {
                event.type = UIEventType::PointerDown;
                event.mouseButton = 2u;
            }
            else if (raw.control == 2 && raw.type == Input::InputEventType::ButtonUp)
            {
                event.type = UIEventType::PointerUp;
                event.mouseButton = 2u;
            }
            else
                continue;
        }
        else
        {
            if (raw.type == Input::InputEventType::ButtonUp)
                event.type = UIEventType::KeyUp;
            else if (raw.type == Input::InputEventType::ButtonDown ||
                     raw.type == Input::InputEventType::ButtonRepeat)
            {
                event.type = UIEventType::KeyDown;
                event.isRepeat = raw.type == Input::InputEventType::ButtonRepeat;
            }
            else
                continue;
            event.keyCode = Windowing::WindowKeyToUiKey(raw.control);
            kind = UIInputEventKind::KeyEvent;
            if (event.type == UIEventType::KeyDown && event.keyCode == 9u)
            {
                event.type = UIEventType::Navigation;
                event.focusDirection = (event.modifiers & UIInputModifierShift) != 0u
                    ? UIFocusDirection::Previous
                    : UIFocusDirection::Next;
                kind = UIInputEventKind::NavigationEvent;
            }
        }

        const bool handled = m_registry != nullptr && m_registry->Dispatch({kind, event});
        if (pointer)
        {
            if (handled)
                m_consumedPointer = true;
        }
        else if (event.type != UIEventType::KeyUp)
        {
            // A key that reached a focused control without being acted on is still the host's to
            // handle: reporting delivery as consumption blocked every panel shortcut whenever any
            // focusable row happened to hold focus.
            const bool consumed = m_keyConsumed ? m_keyConsumed() : handled;
            if (consumed)
                m_consumedKeyboard = true;
        }
    }
    deliverText(through);
    m_lastSequence = through;
}
} // namespace NLS::UI
