#include "IMGUI/IMGUIContainer.h"

#include "IMGUI/GUIClip.h"
#include "IMGUI/GUILayout.h"
#include "IMGUI/GUIUtility.h"

#include <atomic>

namespace NLS::IMGUI
{
namespace
{
    std::atomic<uint32_t> g_nextContainerId{ 1u };

    EventType ToEventType(const NLS::UI::UIEventType type)
    {
        switch (type)
        {
        case NLS::UI::UIEventType::PointerDown: return EventType::MouseDown;
        case NLS::UI::UIEventType::PointerUp: return EventType::MouseUp;
        case NLS::UI::UIEventType::PointerMove: return EventType::MouseMove;
        case NLS::UI::UIEventType::Scroll: return EventType::ScrollWheel;
        case NLS::UI::UIEventType::KeyDown: return EventType::KeyDown;
        case NLS::UI::UIEventType::KeyUp: return EventType::KeyUp;
        case NLS::UI::UIEventType::ContextMenu: return EventType::ContextClick;
        case NLS::UI::UIEventType::TextInput: return EventType::KeyDown;
        default: return EventType::Ignore;
        }
    }

    uint32_t ToModifiers(const uint32_t modifiers)
    {
        uint32_t result = 0u;
        if ((modifiers & NLS::UI::UIInputModifierShift) != 0u) result |= kModifierShift;
        if ((modifiers & NLS::UI::UIInputModifierControl) != 0u) result |= kModifierControl;
        if ((modifiers & NLS::UI::UIInputModifierAlt) != 0u) result |= kModifierAlt;
        if ((modifiers & NLS::UI::UIInputModifierSuper) != 0u) result |= kModifierCommand;
        return result;
    }
}

IMGUIContainer::IMGUIContainer(std::string name, const NLS::Guid nodeGuid)
    : UIElement(NLS::UI::UIElementType::Panel, std::move(name), nodeGuid),
      m_instanceId(g_nextContainerId.fetch_add(1u))
{
    SetInteractive(true);
    SetBackgroundColor({ 0.0f, 0.0f, 0.0f, 0.0f });
}

void IMGUIContainer::SetOnGUI(OnGUI callback)
{
    m_onGUI = std::move(callback);
    MarkPaintDirty();
}

bool IMGUIContainer::RunGUI(const EventType eventType, NLS::UI::UIDrawSnapshot& snapshot) const
{
    if (!m_onGUI)
        return false;

    Event* previousEvent = Event::CurrentOrNull();
    Event event;
    event.type = eventType;
    event.mousePosition = m_mousePosition;
    event.modifiers = m_lastModifiers;
    event.keyCode = m_lastKeyCode;
    event.character = m_lastCharacter;
    event.scrollDelta = m_lastWheel;
    event.text = m_lastText;

    Event::SetCurrent(&event);
    GUIUtility::BeginGUI(eventType);

    const auto rect = GetLayoutRect();
    GUILayoutUtility::Begin(m_instanceId, { rect.width, rect.height });
    GUILayoutUtility::SetSurfaceSize({ rect.width, rect.height });
    m_onGUI(snapshot);
    GUILayoutUtility::End(m_instanceId);

    const bool used = event.used;
    GUIUtility::EndGUI();
    Event::SetCurrent(previousEvent);
    return used;
}

void IMGUIContainer::OnPaint(NLS::UI::UiPaintContext& context) const
{
    if (!context.IsValid() || !m_onGUI)
        return;

    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    // The first bridge pass: Layout fills GUILayout's cache, then Repaint walks it and emits geometry. Once the
    // GUIView host forwards a real Layout event these two calls become separate host-driven passes.
    m_eventScratch.ResetGeometry();
    RunGUI(EventType::Layout, m_eventScratch);
    RunGUI(EventType::Repaint, context.Snapshot());
}

void IMGUIContainer::OnDefaultAction(NLS::UI::UIEvent& event)
{
    if (!m_onGUI)
        return;

    const auto rect = GetLayoutRect();
    m_mousePosition = { event.position.x - rect.x, event.position.y - rect.y };
    m_lastKeyCode = event.keyCode;
    m_lastCharacter = 0u;
    m_lastModifiers = ToModifiers(event.modifiers);
    m_lastWheel = event.wheel;
    m_lastText = (event.type == NLS::UI::UIEventType::TextInput) ? event.text : std::string{};

    m_eventScratch.ResetGeometry();
    event.consumed = RunGUI(ToEventType(event.type), m_eventScratch);
}
}
