#include "UI/Events/UIEventBridge.h"

#include "UI/Core/UIElement.h"
#include "UI/Events/EventBase.h"
#include "UI/Events/EventGraphDispatcher.h"

#include <array>

namespace NLS::UI
{
namespace
{
    enum class BridgeKind : uint8_t
    {
        Pointer,
        Keyboard,
        Scroll,
        Navigation,
        Focus,
        Ime,
        Window,
        Control
    };

    struct BridgeEntry
    {
        UIEventType source;
        UIEventClass semantic;
        BridgeKind kind;
    };

    constexpr std::array<BridgeEntry, 23> kBridgeTable {{
        { UIEventType::PointerMove, UIEventClass::PointerMove, BridgeKind::Pointer },
        { UIEventType::PointerDown, UIEventClass::PointerDown, BridgeKind::Pointer },
        { UIEventType::PointerUp, UIEventClass::PointerUp, BridgeKind::Pointer },
        { UIEventType::PointerCancel, UIEventClass::PointerCancel, BridgeKind::Pointer },
        { UIEventType::HoverEnter, UIEventClass::PointerEnter, BridgeKind::Pointer },
        { UIEventType::HoverLeave, UIEventClass::PointerLeave, BridgeKind::Pointer },
        { UIEventType::Click, UIEventClass::Click, BridgeKind::Pointer },
        { UIEventType::ContextMenu, UIEventClass::ContextClick, BridgeKind::Pointer },
        { UIEventType::Scroll, UIEventClass::Scroll, BridgeKind::Scroll },
        { UIEventType::KeyDown, UIEventClass::KeyDown, BridgeKind::Keyboard },
        { UIEventType::KeyUp, UIEventClass::KeyUp, BridgeKind::Keyboard },
        { UIEventType::TextInput, UIEventClass::TextInput, BridgeKind::Keyboard },
        { UIEventType::Navigation, UIEventClass::Navigation, BridgeKind::Navigation },
        { UIEventType::FocusGained, UIEventClass::FocusIn, BridgeKind::Focus },
        { UIEventType::FocusLost, UIEventClass::FocusOut, BridgeKind::Focus },
        { UIEventType::ImeCompositionUpdate, UIEventClass::ImeCompositionUpdate, BridgeKind::Ime },
        { UIEventType::ImeCompositionCommit, UIEventClass::ImeCompositionCommit, BridgeKind::Ime },
        { UIEventType::ImeCompositionCancel, UIEventClass::ImeCompositionCancel, BridgeKind::Ime },
        { UIEventType::WindowDpiChanged, UIEventClass::WindowDpiChanged, BridgeKind::Window },
        { UIEventType::WindowSafeAreaChanged, UIEventClass::WindowSafeAreaChanged, BridgeKind::Window },
        { UIEventType::ValueChanged, UIEventClass::Change, BridgeKind::Control },
        { UIEventType::Submit, UIEventClass::Submit, BridgeKind::Control },
        { UIEventType::Cancel, UIEventClass::Cancel, BridgeKind::Control }
    }};
}

std::unique_ptr<EventBase> BuildEventBaseFromUIEvent(const UIEvent& event)
{
    const BridgeEntry* entry = nullptr;
    for (const auto& candidate : kBridgeTable)
    {
        if (candidate.source == event.type)
        {
            entry = &candidate;
            break;
        }
    }
    if (entry == nullptr)
        return nullptr;

    std::unique_ptr<EventBase> semantic;
    switch (entry->kind)
    {
    case BridgeKind::Pointer:
    {
        auto pointer = std::make_unique<MouseEventBase>(entry->semantic);
        pointer->position = event.position;
        pointer->delta = event.delta;
        pointer->pointerId = event.pointerId;
        pointer->modifiers = event.modifiers;
        pointer->clickCount = event.clickCount;
        semantic = std::move(pointer);
        break;
    }
    case BridgeKind::Keyboard:
    {
        auto keyboard = std::make_unique<KeyboardEventBase>(entry->semantic);
        keyboard->keyCode = event.keyCode;
        keyboard->modifiers = event.modifiers;
        keyboard->isRepeat = event.isRepeat;
        keyboard->text = event.text;
        if (!event.text.empty())
        {
            // The semantic text event carries the decoded character as well as the
            // UTF-8 string so a control that only needs one code point does not have
            // to decode it again.
            keyboard->character = static_cast<uint32_t>(event.text.front());
        }
        semantic = std::move(keyboard);
        break;
    }
    case BridgeKind::Scroll:
    {
        auto scroll = std::make_unique<ScrollEvent>();
        scroll->position = event.position;
        scroll->delta = { event.wheel, event.wheel };
        scroll->modifiers = event.modifiers;
        semantic = std::move(scroll);
        break;
    }
    case BridgeKind::Navigation:
    {
        auto navigation = std::make_unique<NavigationEvent>();
        navigation->direction = event.focusDirection;
        semantic = std::move(navigation);
        break;
    }
    case BridgeKind::Focus:
        semantic = std::make_unique<FocusEvent>(entry->semantic);
        break;
    case BridgeKind::Ime:
    {
        auto ime = std::make_unique<ImeCompositionEvent>(entry->semantic);
        ime->text = event.text;
        ime->replaceBeforeBytes = event.replaceBeforeBytes;
        ime->replaceAfterBytes = event.replaceAfterBytes;
        semantic = std::move(ime);
        break;
    }
    case BridgeKind::Window:
    {
        auto window = std::make_unique<WindowMetricsEvent>(entry->semantic);
        window->dpiScale = event.dpiScale;
        window->viewportSize = event.viewportSize;
        semantic = std::move(window);
        break;
    }
    case BridgeKind::Control:
        switch (entry->semantic)
        {
        case UIEventClass::Submit:
            semantic = std::make_unique<SubmitEvent>();
            break;
        case UIEventClass::Cancel:
            semantic = std::make_unique<CancelEvent>();
            break;
        case UIEventClass::Change:
        default:
            semantic = std::make_unique<ValueChangeEvent>();
            break;
        }
        break;
    default:
        return nullptr;
    }

    semantic->SetTimestamp(event.timestamp);
    return semantic;
}

UIEvent DispatchTargetEvent(UIElement& target, const UIEventType type, const UIEvent& source)
{
    UIEvent event = source;
    event.type = type;
    event.target = &target;
    event.currentTarget = &target;
    event.phase = UIEventPhase::Target;
    event.consumed = false;
    event.defaultPrevented = false;
    event.propagationStopped = false;
    event.requestPointerCapture = false;
    event.requestPointerWrap = false;
    target.InvokeEventListeners(event, true);
    target.InvokeEventListeners(event, false);
    return event;
}

bool DispatchUIEventThroughGraph(UIElement& root, UIEvent& event, UIElement* target)
{
    auto semantic = BuildEventBaseFromUIEvent(event);
    if (semantic == nullptr || target == nullptr)
        return false;

    semantic->SetTarget(target);
    (void)EventGraphDispatcher::Dispatch(root, *semantic, target);

    if (const auto* pointer = dynamic_cast<const PointerEventBase*>(semantic.get()))
        event.requestPointerCapture |= pointer->requestPointerCapture;
    if (semantic->IsDefaultPrevented())
        event.PreventDefault();
    if (semantic->IsPropagationStopped())
        event.StopPropagation();
    return event.defaultPrevented || event.propagationStopped;
}
}
