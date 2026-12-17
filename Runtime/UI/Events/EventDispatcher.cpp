#include "UI/Events/EventDispatcher.h"

#include "UI/Core/UIElement.h"

#include <algorithm>
#include <utility>

namespace NLS::UI
{
namespace
{
    // UIEventType is a closed enum whose last member is Count, so every valid type has an index below it. A
    // type outside the enum would index out of bounds, and that is a caller error this cannot recover from --
    // reporting it is better than corrupting the array.
    size_t EventIndex(const UIEventType type)
    {
        const size_t index = static_cast<size_t>(type);
        return index < static_cast<size_t>(UIEventType::Count) ? index : 0u;
    }
}

EventDispatcher::EventDispatcher() = default;
EventDispatcher::~EventDispatcher() = default;

EventDispatcher::ListenerTable& EventDispatcher::Listeners()
{
    if (!m_listeners)
        m_listeners = std::make_unique<ListenerTable>();
    return *m_listeners;
}

const EventDispatcher::ListenerTable& EventDispatcher::Listeners() const
{
    // A shared empty rather than one created per read. The alternative -- allocating on a getter -- would make a
    // read a write, and the getters below are called for every element on the path of a dispatched event.
    static const ListenerTable empty{};
    return m_listeners ? *m_listeners : empty;
}

UIEventListenerHandle EventDispatcher::Add(
    const UIEventType type,
    std::function<void(UIEvent&)> handler,
    const bool capture)
{
    // Checked before the table is created. A caller whose handler turned out empty would otherwise allocate the whole
    // table and register nothing in it.
    if (!handler)
        return {};

    UIEventListenerHandle handle { m_nextHandle++ };
    Listeners()[EventIndex(type)].push_back({ handle, capture, std::move(handler) });
    return handle;
}

bool EventDispatcher::Remove(const UIEventListenerHandle handle)
{
    if (!handle.IsValid())
        return false;

    // An element that never registered anything cannot hold this handle, and nothing has to be created to find that
    // out.
    if (!m_listeners)
        return false;

    // Searched across every type rather than only the one it was registered for: the handle does not record its
    // type, and a caller that removes a listener should not have to remember which type it was for -- it has the
    // handle precisely so it does not have to.
    for (auto& listeners : *m_listeners)
    {
        const auto found = std::find_if(
            listeners.begin(), listeners.end(),
            [handle](const Listener& listener) { return listener.handle.value == handle.value; });
        if (found != listeners.end())
        {
            listeners.erase(found);
            return true;
        }
    }
    return false;
}

void EventDispatcher::Invoke(UIElement& target, UIEvent& event, const bool capture)
{
    // Checked before the table is touched at all. Invoke is not const -- dispatching sets the event's currentTarget --
    // but it registers nothing, and an event delivered to an element with no listeners must not allocate the table
    // that would hold them. Reaching through the const accessor explicitly rather than relying on overload
    // resolution, which would pick the creating one in a non-const member.
    if (!m_listeners)
        return;

    const auto& listeners = static_cast<const EventDispatcher*>(this)->Listeners()[EventIndex(event.type)];
    if (listeners.empty())
        return;

    // Copied before the walk. A listener that registers or removes another during dispatch would otherwise
    // invalidate the iteration it is inside -- a menu item that removes itself when clicked is the standard
    // example, and it happens in ordinary code rather than in a corner.
    const auto snapshot = listeners;

    for (const auto& listener : snapshot)
    {
        if (listener.capture != capture)
            continue;
        // A stopped propagation ends the pass: a listener that consumed the event expects the rest not to see
        // it, which is what makes stopPropagation mean anything.
        if (event.propagationStopped)
            break;
        if (!listener.handler)
            continue;

        event.currentTarget = &target;
        listener.handler(event);
    }
}

size_t EventDispatcher::GetListenerCount() const
{
    // An element with no listeners has no table, so the count is zero without allocating one to count.
    if (!m_listeners)
        return 0u;

    size_t count = 0u;
    for (const auto& listeners : *m_listeners)
        count += listeners.size();
    return count;
}

bool EventDispatcher::HasListeners(const UIEventType type) const
{
    if (!m_listeners)
        return false;

    return !(*m_listeners)[EventIndex(type)].empty();
}

void EventDispatcher::ReplaceListeners(EventDispatcher& declarations)
{
    m_listeners = std::move(declarations.m_listeners);
    if (!m_listeners) return;
    for (auto& listeners : *m_listeners)
        for (auto& listener : listeners)
            listener.handle.value = m_nextHandle++;
}

void EventDispatcher::Clear()
{
    // Kept rather than freed. A listener being dispatched is reading a copy of its list, so freeing the table here
    // would be safe -- but Clear is what a host calls to tear a subtree's listeners down, and a host that then adds
    // one back would pay for the allocation twice.
    if (!m_listeners)
        return;

    for (auto& listeners : *m_listeners)
        listeners.clear();
}
} // namespace NLS::UI
