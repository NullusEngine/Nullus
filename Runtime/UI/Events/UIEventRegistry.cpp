#include "UI/Events/UIEventRegistry.h"

#include <algorithm>
#include <utility>

namespace NLS::UI
{
UIEventRegistry::~UIEventRegistry()
{
    Shutdown();
}

void UIEventRegistry::SetProvider(std::unique_ptr<IUIEventProvider> provider)
{
    if (m_provider)
        m_provider->Shutdown();
    m_provider = std::move(provider);
    if (m_provider)
        m_provider->Initialize();
}

uint64_t UIEventRegistry::Subscribe(UIInputEventConsumer consumer, const int32_t priority,
    const std::span<const UIInputEventKind> kinds)
{
    if (!consumer)
        return 0u;
    Subscription subscription;
    subscription.handle = m_nextHandle++;
    subscription.consumer = std::move(consumer);
    subscription.priority = priority;
    subscription.kinds.assign(kinds.begin(), kinds.end());
    m_subscriptions.push_back(std::move(subscription));
    // Stable so two consumers of equal priority keep the order they subscribed in, which is what
    // makes a test able to rely on which one runs first.
    std::stable_sort(m_subscriptions.begin(), m_subscriptions.end(),
        [](const Subscription& left, const Subscription& right)
        {
            return left.priority < right.priority;
        });
    return m_subscriptions.back().handle;
}

void UIEventRegistry::Unsubscribe(const uint64_t handle)
{
    if (handle == 0u)
        return;
    std::erase_if(m_subscriptions,
        [handle](const Subscription& subscription) { return subscription.handle == handle; });
}

bool UIEventRegistry::Dispatch(const UIInputProviderEvent& event)
{
    if (event.kind == UIInputEventKind::Invalid)
        return false;
    for (const auto& subscription : m_subscriptions)
    {
        if (!subscription.kinds.empty() &&
            std::find(subscription.kinds.begin(), subscription.kinds.end(), event.kind) ==
                subscription.kinds.end())
            continue;
        if (subscription.consumer(event))
            return true;
    }
    return false;
}

void UIEventRegistry::Pump(const Input::InputSystem& input,
    const std::span<const Windowing::TextInputOperation> text,
    const Windowing::TextCompositionState& composition, const Input::WindowId window)
{
    // An unused registry must not touch the platform: with no provider there is nothing to read,
    // and with no subscribers the work would be thrown away.
    if (!m_provider || m_subscriptions.empty())
        return;
    m_provider->Update(input, text, composition, window);
}

void UIEventRegistry::OnFocusChanged(const bool focus)
{
    if (m_provider)
        m_provider->OnFocusChanged(focus);
}

void UIEventRegistry::Shutdown()
{
    if (m_provider)
    {
        m_provider->Shutdown();
        m_provider.reset();
    }
    m_subscriptions.clear();
}
} // namespace NLS::UI
