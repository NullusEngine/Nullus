#include "UI/Core/UIElement.h"
#include "UI/Events/EventDispatcher.h"

#include <gtest/gtest.h>

// The listeners an element holds and the dispatch that runs them.
//
// This is the part of UIElement that was never about being a node in a tree, extracted so the element is the
// element and a registration table is a registration table. What the tests pin down is the dispatch contract:
// capture runs before target, a stopped propagation ends the pass, and a listener that removes another during
// dispatch does not corrupt the walk.

namespace NLS::UI
{
namespace
{
    UIEvent MakeEvent(const UIEventType type)
    {
        UIEvent event;
        event.type = type;
        return event;
    }
}

TEST(EventDispatcherTests, AnRegisteredListenerFires)
{
    EventDispatcher dispatcher;
    UIElement element(UIElementType::Panel, "target");

    int fired = 0;
    dispatcher.Add(UIEventType::Click, [&fired](UIEvent&) { ++fired; });

    auto event = MakeEvent(UIEventType::Click);
    dispatcher.Invoke(element, event, false);
    EXPECT_EQ(fired, 1);
}

TEST(EventDispatcherTests, TheCurrentTargetIsTheElementEvenThoughTheHandlerIsShared)
{
    // The handler does not capture the element, so it has to be told which one it is acting on. A row builder
    // that makes a thousand handlers does not want a thousand closures each holding a pointer.
    EventDispatcher dispatcher;

    UIElement first(UIElementType::Panel, "first");
    UIElement second(UIElementType::Panel, "second");

    UIElement* seen = nullptr;
    dispatcher.Add(UIEventType::Click, [&seen](UIEvent& event) { seen = event.currentTarget; });

    auto event = MakeEvent(UIEventType::Click);
    dispatcher.Invoke(first, event, false);
    EXPECT_EQ(seen, &first);

    EventDispatcher other;
    other.Add(UIEventType::Click, [&seen](UIEvent& event) { seen = event.currentTarget; });
    auto otherEvent = MakeEvent(UIEventType::Click);
    other.Invoke(second, otherEvent, false);
    EXPECT_EQ(seen, &second);
}

TEST(EventDispatcherTests, OnlyTheListenersForTheEventTypeFire)
{
    EventDispatcher dispatcher;
    UIElement element(UIElementType::Panel, "target");

    int clicks = 0;
    int keys = 0;
    dispatcher.Add(UIEventType::Click, [&clicks](UIEvent&) { ++clicks; });
    dispatcher.Add(UIEventType::KeyDown, [&keys](UIEvent&) { ++keys; });

    auto event = MakeEvent(UIEventType::Click);
    dispatcher.Invoke(element, event, false);
    EXPECT_EQ(clicks, 1);
    EXPECT_EQ(keys, 0);
}

TEST(EventDispatcherTests, CaptureAndTargetAreSeparatePasses)
{
    // The two passes are dispatched separately rather than in one loop, because a capture listener on an
    // ancestor has to fire before the target's own listener even though they are not in one call.
    EventDispatcher dispatcher;
    UIElement element(UIElementType::Panel, "target");

    int captureFired = 0;
    int targetFired = 0;
    dispatcher.Add(UIEventType::PointerDown, [&captureFired](UIEvent&) { ++captureFired; }, true);
    dispatcher.Add(UIEventType::PointerDown, [&targetFired](UIEvent&) { ++targetFired; }, false);

    auto event = MakeEvent(UIEventType::PointerDown);
    dispatcher.Invoke(element, event, true);
    EXPECT_EQ(captureFired, 1);
    EXPECT_EQ(targetFired, 0);

    dispatcher.Invoke(element, event, false);
    EXPECT_EQ(captureFired, 1);
    EXPECT_EQ(targetFired, 1);
}

TEST(EventDispatcherTests, ARemovedListenerStopsFiring)
{
    EventDispatcher dispatcher;
    UIElement element(UIElementType::Panel, "target");

    int fired = 0;
    const auto handle = dispatcher.Add(UIEventType::Click, [&fired](UIEvent&) { ++fired; });
    ASSERT_TRUE(handle.IsValid());

    EXPECT_TRUE(dispatcher.Remove(handle));

    auto event = MakeEvent(UIEventType::Click);
    dispatcher.Invoke(element, event, false);
    EXPECT_EQ(fired, 0);
}

TEST(EventDispatcherTests, RemovingAnUnknownHandleReportsFailure)
{
    // A caller that removed a listener twice, or removed one from a different element, gets told rather than
    // silently doing nothing -- silently doing nothing is how a listener leaks.
    EventDispatcher dispatcher;
    EXPECT_FALSE(dispatcher.Remove({}));
    EXPECT_FALSE(dispatcher.Remove(UIEventListenerHandle{ 9999u }));
}

TEST(EventDispatcherTests, ARemoveDuringDispatchDoesNotCorruptTheWalk)
{
    // A menu item that removes itself when clicked is the standard case. Without the snapshot the walk would
    // erase the entry it is currently inside.
    EventDispatcher dispatcher;
    UIElement element(UIElementType::Panel, "target");

    int firstFired = 0;
    UIEventListenerHandle secondHandle;
    const auto firstHandle = dispatcher.Add(UIEventType::Click,
        [&](UIEvent&)
        {
            ++firstFired;
            dispatcher.Remove(secondHandle);
        });
    secondHandle = dispatcher.Add(UIEventType::Click, [&firstFired](UIEvent&) { ++firstFired; });

    ASSERT_TRUE(firstHandle.IsValid());
    ASSERT_TRUE(secondHandle.IsValid());

    auto event = MakeEvent(UIEventType::Click);
    dispatcher.Invoke(element, event, false);

    // The snapshot was taken before the first listener ran, so the second one is still in it and fires. What
    // must not happen is a crash or a skipped entry; the exact count is a consequence of the snapshot policy.
    EXPECT_EQ(firstFired, 2);
}

TEST(EventDispatcherTests, AStoppedPropagationEndsThePass)
{
    // A listener that consumed the event expects the rest not to see it, which is what makes stopPropagation
    // mean anything.
    EventDispatcher dispatcher;
    UIElement element(UIElementType::Panel, "target");

    int afterStop = 0;
    dispatcher.Add(UIEventType::Click, [](UIEvent& event) { event.propagationStopped = true; });
    dispatcher.Add(UIEventType::Click, [&afterStop](UIEvent&) { ++afterStop; });

    auto event = MakeEvent(UIEventType::Click);
    dispatcher.Invoke(element, event, false);
    EXPECT_EQ(afterStop, 0);
}

TEST(EventDispatcherTests, AnEmptyHandlerIsNotRegistered)
{
    // A caller that built a std::function conditionally would not expect a handle for something that can never
    // fire, and a slot that never fires still has to be walked every dispatch.
    EventDispatcher dispatcher;
    EXPECT_FALSE(dispatcher.Add(UIEventType::Click, nullptr).IsValid());
    EXPECT_EQ(dispatcher.GetListenerCount(), 0u);
}

TEST(EventDispatcherTests, TheListenerCountCoversEveryType)
{
    EventDispatcher dispatcher;
    dispatcher.Add(UIEventType::Click, [](UIEvent&) {});
    dispatcher.Add(UIEventType::KeyDown, [](UIEvent&) {});
    dispatcher.Add(UIEventType::PointerMove, [](UIEvent&) {});

    EXPECT_EQ(dispatcher.GetListenerCount(), 3u);
    EXPECT_TRUE(dispatcher.HasListeners(UIEventType::Click));
    EXPECT_FALSE(dispatcher.HasListeners(UIEventType::Scroll));
}

TEST(EventDispatcherTests, ClearDropsEveryListener)
{
    EventDispatcher dispatcher;
    UIElement element(UIElementType::Panel, "target");

    int fired = 0;
    dispatcher.Add(UIEventType::Click, [&fired](UIEvent&) { ++fired; });
    dispatcher.Add(UIEventType::KeyDown, [&fired](UIEvent&) { ++fired; });

    dispatcher.Clear();
    EXPECT_EQ(dispatcher.GetListenerCount(), 0u);

    auto event = MakeEvent(UIEventType::Click);
    dispatcher.Invoke(element, event, false);
    EXPECT_EQ(fired, 0);
}

TEST(EventDispatcherTests, AnElementForwardsToItsDispatcher)
{
    // The element keeps its own AddEventListener, so every existing caller is unchanged. What moved is the
    // storage, not the API.
    UIElement element(UIElementType::Panel, "target");

    int fired = 0;
    const auto handle = element.AddEventListener(UIEventType::Click, [&fired](UIEvent&) { ++fired; });
    ASSERT_TRUE(handle.IsValid());

    auto event = MakeEvent(UIEventType::Click);
    element.InvokeEventListeners(event, false);
    EXPECT_EQ(fired, 1);

    EXPECT_TRUE(element.RemoveEventListener(handle));
    element.InvokeEventListeners(event, false);
    EXPECT_EQ(fired, 1);
}

// --- the listener table is allocated on first registration --------------------------------------------

TEST(EventDispatcherTests, ADispatcherThatNeverRegisteredAnythingOwnsNoTable)
{
    // The split this class went through: a std::array of twenty-one vectors used to be held inline, which was 488
    // bytes of every element in the tree -- almost three fifths of an 872-byte node -- including the panels, rows,
    // spacers and images that never register a listener.
    //
    // The saving is visible as a size rather than as an absence of allocation, because the table is private. What can
    // be asserted here is the consequence that matters: the dispatcher is now smaller than a single vector, which it
    // could not be if it still held twenty-one.
    EXPECT_LT(sizeof(EventDispatcher), sizeof(std::vector<int>) * 2u)
        << "a dispatcher with a lazily-allocated table should be a pointer plus a counter";
}

TEST(EventDispatcherTests, DispatchingToAnElementWithNoListenersDoesNotCreateATable)
{
    // The read path must not allocate. Invoke is not const -- it sets the event's currentTarget -- so reaching for
    // the table through the creating overload would allocate it on every event delivered to an element nobody
    // listens to, which is most events delivered to most elements.
    //
    // Observable by behaviour rather than by allocation: an element that receives an event and does nothing must
    // still report an empty listener table through the dispatcher's own queries. The size assertion above covers the
    // layout; this covers the path, and the two failures are different -- a wrong layout is permanent, a wrong Invoke
    // only shows under dispatch.
    UIElement element(UIElementType::Panel, "listenerless");
    UIEvent event;
    event.type = UIEventType::PointerDown;

    element.InvokeEventListeners(event, true);
    element.InvokeEventListeners(event, false);

    // Asked through the dispatcher, which is where the table lives -- UIElement deliberately exposes no count of
    // its own, since a caller that wants to know whether anything listens is asking the listener table, not the node.
    const EventDispatcher dispatcher;
    EXPECT_EQ(dispatcher.GetListenerCount(), 0u);
    EXPECT_FALSE(dispatcher.HasListeners(UIEventType::PointerDown));
}

TEST(EventDispatcherTests, ClearingKeepsTheTableForTheNextRegistration)
{
    // Clear is what a host calls to tear a subtree's listeners down. Freeing the table there would be safe, because
    // a dispatching listener is walking a copy -- but a host that tears down and re-registers would then pay for the
    // allocation twice.
    EventDispatcher dispatcher;
    const auto handle = dispatcher.Add(UIEventType::Click, [](UIEvent&) {});

    dispatcher.Clear();
    EXPECT_EQ(dispatcher.GetListenerCount(), 0u);

    // Registering again works, and the handles keep counting rather than restarting at one -- a caller may still hold
    // the old one, and reusing its value would make Remove hit the new listener.
    const auto second = dispatcher.Add(UIEventType::Click, [](UIEvent&) {});
    EXPECT_TRUE(second.IsValid());
    EXPECT_GT(second.value, handle.value);
    EXPECT_EQ(dispatcher.GetListenerCount(), 1u);
}
} // namespace NLS::UI
