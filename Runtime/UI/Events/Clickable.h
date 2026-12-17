#pragma once

#include "UI/UIDef.h"
#include "UI/Events/MouseManipulator.h"
#include "UI/Events/EventCallbackRegistry.h"

#include <chrono>
#include <functional>
#include <vector>

namespace NLS::UI
{
    // Mouse click recognition as a manipulator: press/capture, release-on-target, click count and a double-click
    // threshold. Controls that own a Clickable can replace its callbacks without reimplementing the gesture.
    class NLS_UI_API Clickable final : public MouseManipulator
    {
    public:
        Clickable();
        explicit Clickable(std::function<void()> onClick);
        ~Clickable() override;

        void Attach(UIElement& element) override;
        void Detach() override;

        void SetOnClick(std::function<void()> callback) { m_onClick = std::move(callback); }
        void SetOnDoubleClick(std::function<void()> callback) { m_onDoubleClick = std::move(callback); }
        [[nodiscard]] std::uint32_t GetClickCount() const { return m_clickCount; }
        [[nodiscard]] bool IsPressed() const { return m_pressed; }

    private:
        void OnPointerDown(PointerEventBase& event);
        void OnPointerUp(PointerEventBase& event);

        std::vector<UIEventCallbackHandle> m_handles;
        std::function<void()> m_onClick;
        std::function<void()> m_onDoubleClick;
        bool m_pressed = false;
        std::uint32_t m_clickCount = 0u;
        std::chrono::steady_clock::time_point m_lastClick{};
        double m_doubleClickSeconds = 0.4;
    };
}
