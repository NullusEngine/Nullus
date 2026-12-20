#include "UI/Events/UIEventRegistry.h"
#include "UI/Events/UIEventProvider.h"

#include <Input/InputSystem.h>
#include <Windowing/Inputs/TextInputService.h>

#include <gtest/gtest.h>

#include <memory>
#include <vector>

namespace
{
using namespace NLS::UI;

// A provider that publishes whatever the test tells it to, so the registry's ordering and filtering
// are exercised without a platform queue. Counters live outside the provider because the registry
// owns it: reading a member after Shutdown would read freed memory.
struct ScriptedProviderCounters
{
    int initializeCount = 0;
    int shutdownCount = 0;
    int updateCount = 0;
    bool lastFocus = false;
};

class ScriptedProvider final : public IUIEventProvider
{
public:
    explicit ScriptedProvider(ScriptedProviderCounters& counters) : m_counters(counters) {}

    void Initialize() override { ++m_counters.initializeCount; }
    void Shutdown() override { ++m_counters.shutdownCount; }
    void Update(const NLS::Input::InputSystem&, std::span<const NLS::Windowing::TextInputOperation>,
        const NLS::Windowing::TextCompositionState&, NLS::Input::WindowId) override
    {
        ++m_counters.updateCount;
    }
    void OnFocusChanged(const bool focus) override { m_counters.lastFocus = focus; }

private:
    ScriptedProviderCounters& m_counters;
};

UIInputProviderEvent MakeEvent(const UIInputEventKind kind, const uint32_t keyCode = 0u)
{
    UIInputProviderEvent published;
    published.kind = kind;
    published.event.type = kind == UIInputEventKind::KeyEvent ? UIEventType::KeyDown
                                                              : UIEventType::PointerMove;
    published.event.keyCode = keyCode;
    return published;
}

TEST(UIEventRegistryTests, InstallsAndShutsDownTheProvider)
{
    UIEventRegistry registry;
    ScriptedProviderCounters first;
    auto provider = std::make_unique<ScriptedProvider>(first);
    auto* raw = provider.get();
    registry.SetProvider(std::move(provider));
    EXPECT_EQ(registry.GetProvider(), raw);
    EXPECT_EQ(first.initializeCount, 1);

    // Replacing the provider shuts the previous one down before initializing the next, so a host
    // that swaps backends does not leak the old one's platform resources.
    ScriptedProviderCounters second;
    registry.SetProvider(std::make_unique<ScriptedProvider>(second));
    EXPECT_EQ(first.shutdownCount, 1);
    EXPECT_EQ(second.initializeCount, 1);
}

TEST(UIEventRegistryTests, ConsumersRunInPriorityOrderAndHandlingStopsDelivery)
{
    UIEventRegistry registry;
    ScriptedProviderCounters counters;
    registry.SetProvider(std::make_unique<ScriptedProvider>(counters));
    std::vector<int> order;
    const auto later = registry.Subscribe([&order](const UIInputProviderEvent&)
    {
        order.push_back(2);
        return false;
    }, 20);
    const auto earlier = registry.Subscribe([&order](const UIInputProviderEvent&)
    {
        order.push_back(1);
        return true;
    }, 10);
    EXPECT_NE(later, 0u);
    EXPECT_NE(earlier, 0u);

    EXPECT_TRUE(registry.Dispatch(MakeEvent(UIInputEventKind::KeyEvent)));
    // The earlier consumer handled it, so the later one never ran.
    EXPECT_EQ(order, (std::vector{1}));
}

TEST(UIEventRegistryTests, AKindFilterKeepsUnrelatedEventsAway)
{
    UIEventRegistry registry;
    ScriptedProviderCounters counters;
    registry.SetProvider(std::make_unique<ScriptedProvider>(counters));
    int pointerCalls = 0;
    const std::vector<UIInputEventKind> kinds{UIInputEventKind::PointerEvent};
    registry.Subscribe([&pointerCalls](const UIInputProviderEvent&)
    {
        ++pointerCalls;
        return false;
    }, 0, kinds);

    EXPECT_FALSE(registry.Dispatch(MakeEvent(UIInputEventKind::KeyEvent)));
    EXPECT_EQ(pointerCalls, 0);
    EXPECT_FALSE(registry.Dispatch(MakeEvent(UIInputEventKind::PointerEvent)));
    EXPECT_EQ(pointerCalls, 1);
}

TEST(UIEventRegistryTests, UnsubscribedConsumersStopReceiving)
{
    UIEventRegistry registry;
    ScriptedProviderCounters counters;
    registry.SetProvider(std::make_unique<ScriptedProvider>(counters));
    int calls = 0;
    const auto handle = registry.Subscribe([&calls](const UIInputProviderEvent&)
    {
        ++calls;
        return false;
    });
    registry.Dispatch(MakeEvent(UIInputEventKind::PointerEvent));
    EXPECT_EQ(calls, 1);
    registry.Unsubscribe(handle);
    registry.Dispatch(MakeEvent(UIInputEventKind::PointerEvent));
    EXPECT_EQ(calls, 1);
}

TEST(UIEventRegistryTests, PumpDoesNothingWithoutASubscriber)
{
    UIEventRegistry registry;
    ScriptedProviderCounters counters;
    registry.SetProvider(std::make_unique<ScriptedProvider>(counters));
    NLS::Input::InputSystem input;
    const NLS::Windowing::TextCompositionState composition;
    registry.Pump(input, {}, composition, {});
    // An unused registry must not read the platform: there is nothing to publish to.
    EXPECT_EQ(counters.updateCount, 0);

    registry.Subscribe([](const UIInputProviderEvent&) { return false; });
    registry.Pump(input, {}, composition, {});
    EXPECT_EQ(counters.updateCount, 1);
}

TEST(UIEventRegistryTests, FocusChangesReachTheProvider)
{
    UIEventRegistry registry;
    ScriptedProviderCounters counters;
    registry.SetProvider(std::make_unique<ScriptedProvider>(counters));
    registry.OnFocusChanged(false);
    EXPECT_FALSE(counters.lastFocus);
    registry.OnFocusChanged(true);
    EXPECT_TRUE(counters.lastFocus);
}

TEST(UIEventRegistryTests, ShutdownDropsSubscriptionsAndTheProvider)
{
    UIEventRegistry registry;
    ScriptedProviderCounters counters;
    registry.SetProvider(std::make_unique<ScriptedProvider>(counters));
    int calls = 0;
    registry.Subscribe([&calls](const UIInputProviderEvent&)
    {
        ++calls;
        return false;
    });
    registry.Shutdown();
    EXPECT_EQ(counters.shutdownCount, 1);
    EXPECT_EQ(registry.GetProvider(), nullptr);
    EXPECT_FALSE(registry.Dispatch(MakeEvent(UIInputEventKind::PointerEvent)));
    EXPECT_EQ(calls, 0);
}
} // namespace
