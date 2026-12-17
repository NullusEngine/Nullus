#include "UI/Events/EventCallbackRegistry.h"

#include <algorithm>

namespace NLS::UI
{
EventCallbackRegistry::EventCallbackRegistry() = default;
EventCallbackRegistry::~EventCallbackRegistry() = default;

UIEventCallbackHandle EventCallbackRegistry::Add(
    const UIEventClass eventClass, UIEventCallback callback, const bool capture)
{
    if (!callback)
        return 0u;
    Entry entry;
    entry.handle = m_nextHandle++;
    entry.eventClass = eventClass;
    entry.capture = capture;
    entry.callback = std::move(callback);
    m_entries.push_back(std::move(entry));
    return m_entries.back().handle;
}

bool EventCallbackRegistry::Remove(const UIEventCallbackHandle handle)
{
    const auto found = std::find_if(m_entries.begin(), m_entries.end(),
        [handle](const Entry& entry) { return entry.handle == handle; });
    if (found == m_entries.end())
        return false;
    m_entries.erase(found);
    return true;
}

void EventCallbackRegistry::Clear()
{
    m_entries.clear();
}

void EventCallbackRegistry::Invoke(UIElement& target, EventBase& event, const bool capture)
{
    // Copy the matching callbacks before running them: a callback may remove itself or another callback, and walking
    // the live table while it is mutated would skip entries.
    std::vector<UIEventCallback> callbacks;
    for (const auto& entry : m_entries)
    {
        if (entry.eventClass == event.GetEventClass() && entry.capture == capture)
            callbacks.push_back(entry.callback);
    }
    for (auto& callback : callbacks)
    {
        if (event.IsPropagationStopped())
            break;
        event.SetCurrentTarget(&target);
        event.SetPhase(event.GetTarget() == &target ? UIEventPhase::Target
            : (capture ? UIEventPhase::Capture : UIEventPhase::Bubble));
        if (callback)
            callback(event);
    }
}

std::size_t EventCallbackRegistry::GetCallbackCount() const
{
    return m_entries.size();
}
}
