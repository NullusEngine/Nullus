#pragma once

#include "UI/UIDef.h"
#include "UI/Core/UIEvent.h"

#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace NLS::UI
{
    // Game and editor input producers publish this value-type queue. The UI
    // tree is still mutated only by the main thread; render threads never see
    // queued events or element pointers.
    struct NLS_UI_API UIInputEvent
    {
        UIEventType type = UIEventType::PointerMove;
        UIInputDevice device = UIInputDevice::Unknown;
        uint64_t timestamp = 0u;
        uint32_t pointerId = 0u;
        uint32_t viewportId = 0u;
        uint32_t keyCode = 0u;
        uint32_t modifiers = 0u;
        NLS::Maths::Vector2 position {};
        NLS::Maths::Vector2 delta {};
        float wheel = 0.0f;
        // Zero is the primary button; 2 is the middle button, which closes dock tabs.
        uint8_t mouseButton = 0u;
        std::string text;
        bool consumed = false;
        uint64_t deviceId = 0u;
        uint32_t repeatCount = 0u;
        bool isRepeat = false;
        UIFocusDirection focusDirection = UIFocusDirection::None;
        float dpiScale = 1.0f;
        NLS::Maths::Vector2 viewportSize {};
        uint32_t replaceBeforeBytes = 0, replaceAfterBytes = 0;
        uint32_t clickCount = 1u;
        // Rebase absolute coordinates without counting the cursor jump as physical motion.
        bool pointerWarp = false;
    };

    class NLS_UI_API InputEventQueue final
    {
    public:
        void Push(UIInputEvent event) { m_events.push_back(std::move(event)); }

        [[nodiscard]] bool Empty() const { return m_events.empty(); }
        [[nodiscard]] size_t Size() const { return m_events.size(); }

        bool TryPop(UIInputEvent& output)
        {
            if (m_events.empty())
                return false;
            output = std::move(m_events.front());
            m_events.pop_front();
            return true;
        }

        std::vector<UIInputEvent> Drain()
        {
            std::vector<UIInputEvent> result;
            result.reserve(m_events.size());
            while (!m_events.empty())
            {
                result.push_back(std::move(m_events.front()));
                m_events.pop_front();
            }
            return result;
        }

        void Clear() { m_events.clear(); }

    private:
        std::deque<UIInputEvent> m_events;
    };
}
