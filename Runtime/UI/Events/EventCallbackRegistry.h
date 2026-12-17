#pragma once

#include "UI/UIDef.h"
#include "UI/Events/EventBase.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace NLS::UI
{
    class UIElement;

    using UIEventCallbackHandle = uint64_t;
    using UIEventCallback = std::function<void(EventBase&)>;

    // Per-element callback table for the semantic event classes. Capture and bubble entries are kept separately so
    // the graph dispatcher can run them in the reference order without a per-element type switch.
    class NLS_UI_API EventCallbackRegistry final
    {
    public:
        EventCallbackRegistry();
        ~EventCallbackRegistry();

        EventCallbackRegistry(const EventCallbackRegistry&) = delete;
        EventCallbackRegistry& operator=(const EventCallbackRegistry&) = delete;

        [[nodiscard]] UIEventCallbackHandle Add(UIEventClass eventClass, UIEventCallback callback, bool capture = false);
        bool Remove(UIEventCallbackHandle handle);
        void Clear();

        void Invoke(UIElement& target, EventBase& event, bool capture);

        [[nodiscard]] std::size_t GetCallbackCount() const;

    private:
        struct Entry
        {
            UIEventCallbackHandle handle = 0u;
            UIEventClass eventClass = UIEventClass::Click;
            bool capture = false;
            UIEventCallback callback;
        };

        std::vector<Entry> m_entries;
        uint64_t m_nextHandle = 1u;
    };
}
