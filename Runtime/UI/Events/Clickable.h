#pragma once

#include "UI/UIDef.h"
#include "UI/Events/MouseManipulator.h"
#include "UI/Events/EventCallbackRegistry.h"

#include <functional>
#include <vector>

namespace NLS::UI
{
/** @brief Captures the press and invokes callbacks for the router's completed clicks. */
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
    /** @brief Uses the click count resolved for this target on press.
     * @param event Routed click.
     */
    void OnClick(MouseEventBase& event);

    std::vector<UIEventCallbackHandle> m_handles;
    std::function<void()> m_onClick;
    std::function<void()> m_onDoubleClick;
    bool m_pressed = false;
    std::uint32_t m_clickCount = 0u;
};
}
