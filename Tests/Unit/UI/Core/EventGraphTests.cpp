#include "UI/Core/UIElement.h"
#include "UI/Events/EventBase.h"
#include "UI/Events/EventGraphDispatcher.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace
{
using namespace NLS::UI;

TEST(EventGraphTests, CaptureTargetBubbleRunInOrder)
{
    UIElement root(UIElementType::Panel, "root");
    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    auto* childRaw = child.get();
    auto leaf = std::make_unique<UIElement>(UIElementType::Button, "leaf");
    auto* leafRaw = leaf.get();
    child->AddChild(std::move(leaf));
    root.AddChild(std::move(child));

    std::vector<std::string> order;
    root.AddEventCallback(UIEventClass::PointerDown,
        [&order](EventBase&) { order.push_back("root-capture"); }, true);
    childRaw->AddEventCallback(UIEventClass::PointerDown,
        [&order](EventBase&) { order.push_back("child-capture"); }, true);
    leafRaw->AddEventCallback(UIEventClass::PointerDown,
        [&order](EventBase&) { order.push_back("target"); }, false);
    childRaw->AddEventCallback(UIEventClass::PointerDown,
        [&order](EventBase&) { order.push_back("child-bubble"); }, false);
    root.AddEventCallback(UIEventClass::PointerDown,
        [&order](EventBase&) { order.push_back("root-bubble"); }, false);

    PointerEventBase event(UIEventClass::PointerDown);
    event.SetTarget(leafRaw);
    EXPECT_TRUE(EventGraphDispatcher::Dispatch(root, event, leafRaw));

    ASSERT_EQ(order.size(), 5u);
    EXPECT_EQ(order[0], "root-capture");
    EXPECT_EQ(order[1], "child-capture");
    EXPECT_EQ(order[2], "target");
    EXPECT_EQ(order[3], "child-bubble");
    EXPECT_EQ(order[4], "root-bubble");
}

TEST(EventGraphTests, StopPropagationEndsThePassAndPreventDefaultIsReported)
{
    UIElement root(UIElementType::Panel, "root");
    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    auto* childRaw = child.get();
    root.AddChild(std::move(child));

    bool targetRan = false;
    root.AddEventCallback(UIEventClass::PointerDown,
        [](EventBase& event) { event.StopPropagation(); event.PreventDefault(); }, true);
    childRaw->AddEventCallback(UIEventClass::PointerDown,
        [&targetRan](EventBase&) { targetRan = true; }, false);

    PointerEventBase event(UIEventClass::PointerDown);
    event.SetTarget(childRaw);
    EXPECT_FALSE(EventGraphDispatcher::Dispatch(root, event, childRaw));
    EXPECT_FALSE(targetRan);
    EXPECT_TRUE(event.IsPropagationStopped());
    EXPECT_TRUE(event.IsDefaultPrevented());
}

TEST(EventGraphTests, SemanticEventPayloadsCarryValues)
{
    KeyboardEventBase key(UIEventClass::KeyDown);
    key.keyCode = 65u;
    key.text = "A";
    EXPECT_EQ(key.keyCode, 65u);
    EXPECT_EQ(key.text, "A");

    ChangeEvent<int> change(1, 2);
    EXPECT_EQ(change.GetEventClass(), UIEventClass::Change);
    EXPECT_EQ(change.previousValue, 1);
    EXPECT_EQ(change.newValue, 2);

    GeometryChangedEvent geometry;
    geometry.oldRect = { 0.0f, 0.0f, 10.0f, 10.0f };
    geometry.newRect = { 0.0f, 0.0f, 20.0f, 20.0f };
    EXPECT_EQ(geometry.newRect.width, 20.0f);
}
}
