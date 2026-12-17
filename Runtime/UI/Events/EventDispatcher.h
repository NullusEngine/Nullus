#pragma once

#include "UI/Core/UIEvent.h"
#include "UI/UIDef.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace NLS::UI
{
class UIElement;

// A handle to a listener, so it can be removed without keeping the function around.
struct UIEventListenerHandle
{
    uint64_t value = 0u;
    [[nodiscard]] bool IsValid() const { return value != 0u; }
};

// The listeners an element holds, and the dispatch that runs them.
//
// This used to live inside UIElement, where it was the largest single thing the element did that was not about
// being a node in a tree. Separating it changes nothing about how dispatch behaves and everything about how
// many concerns the element carries: an element is identity, children, layout params and style; event
// listeners are a registration table that any object could hold.
//
// What is deliberately NOT here: the default action. PerformDefaultAction turns a Submit into a Click for a
// button, commits a text field's draft, toggles a checkbox -- it reads the element's type and style, so it
// belongs to the element. This type only runs the listeners a caller registered.
//
// Not thread-safe, matching the tree: a listener is added and fired on the render thread.
class NLS_UI_API EventDispatcher
{
public:
    EventDispatcher();
    ~EventDispatcher();

    EventDispatcher(const EventDispatcher&) = delete;
    EventDispatcher& operator=(const EventDispatcher&) = delete;

    // Registers a listener for one event type. `capture` selects the capture pass, which run before the
    // target pass -- the two are dispatched separately rather than in one loop, because a capture listener on
    // an ancestor has to fire before the target's own listener even though they are not in one call.
    //
    // An empty handler is ignored rather than registered: it would occupy a slot and never fire, and a caller
    // that built a std::function conditionally would not expect a handle for nothing.
    [[nodiscard]] UIEventListenerHandle Add(UIEventType type, std::function<void(UIEvent&)> handler,
        bool capture = false);

    [[nodiscard]] bool Remove(UIEventListenerHandle handle);

    // Runs the listeners for `event.type` on behalf of `target`, on the pass `capture` names.
    //
    // The listener list is copied before it is walked: a listener that registers or removes another during
    // dispatch would otherwise invalidate the iteration it is inside, and that happens in ordinary code --
    // a menu item that removes itself when clicked is the standard example.
    void Invoke(UIElement& target, UIEvent& event, bool capture);

    // How many listeners are registered, across every type. For a leak check and for a panel that wants to
    // know whether anything is listening at all.
    [[nodiscard]] size_t GetListenerCount() const;
    // Whether anything is registered for this type, on either pass.
    [[nodiscard]] bool HasListeners(UIEventType type) const;

    // Drops every listener. Called when an element is destroyed, and by a host that wants to tear a subtree
    // down without walking it.
    void Clear();
    void ReplaceListeners(EventDispatcher& declarations);

private:
    struct Listener
    {
        UIEventListenerHandle handle;
        bool capture = false;
        std::function<void(UIEvent&)> handler;
    };

    static constexpr size_t kEventTypeCount = static_cast<size_t>(UIEventType::Count);

    // One list per event type, indexed by the type's ordinal -- allocated on first registration.
    //
    // This used to be a plain std::array<std::vector<Listener>, 21> held inline, with a comment that said what it
    // cost: "every element pays for the array's 21 empty vectors whether or not it uses them, and a map would cost
    // more than that for the elements that do." The first half of that was right and the comparison was not asked
    // often enough. Twenty-one vectors is 504 bytes on a 64-bit build, and the element that holds them measured 872
    // -- so the listener table was nearly three fifths of every node in the tree, including the panels, rows,
    // spacers and images that never register a listener at all.
    //
    // A std::array of vectors lazily allocated is the same shape as the blocks in ElementData.h: the array's own
    // layout is unchanged, so nothing about indexing or iteration moved; what changed is that a dispatcher with no
    // listeners owns one null pointer instead of twenty-one empty containers.
    //
    // A map was the other candidate and remains the wrong one. It would have been cheaper than 21 inline vectors for
    // the minority of elements that do register listeners, and more expensive than a single null pointer for the
    // majority that do not -- and the majority is what the tree is made of.
    using ListenerTable = std::array<std::vector<Listener>, kEventTypeCount>;
    std::unique_ptr<ListenerTable> m_listeners;

    // The table, created on first registration. Non-const because registering has to be able to create it, and the
    // const overload answers with a shared empty rather than making a write out of a read -- the getters run over
    // every element in a dispatched event's path.
    [[nodiscard]] ListenerTable& Listeners();
    [[nodiscard]] const ListenerTable& Listeners() const;

    // Handles are a counter, not the index: a caller holds one across a remove-and-add of another listener, and
    // an index would then name the wrong listener.
    uint64_t m_nextHandle = 1u;
};
} // namespace NLS::UI
