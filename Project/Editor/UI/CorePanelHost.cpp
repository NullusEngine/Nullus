#include "UI/CorePanelHost.h"

#include <Core/ServiceLocator.h>
#include <Windowing/Context/Device.h>
#include <Windowing/Inputs/EMouseButton.h>
#include <Windowing/Inputs/EMouseButtonState.h>
#include <Windowing/Inputs/EKey.h>
#include <Windowing/Inputs/InputManager.h>
#include <Windowing/Window.h>

#include <utility>

namespace NLS::Editor
{
CorePanelHost::CorePanelHost() = default;
CorePanelHost::~CorePanelHost() = default;

bool CorePanelHost::Measure()
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Windowing::Window>())
        return false;
    // Logical size, not framebuffer pixels: PanelSettings.width is a logical extent and the scale
    // is what turns it into physical pixels during layout. Handing physical pixels in with a real
    // scale would scale twice.
    const auto& window = NLS::Core::ServiceLocator::Get<NLS::Windowing::Window>();
    const auto size = window.GetSize();
    // The measured path knows its window, so it can use the window's real scale. The explicit-
    // surface path keeps whatever the caller set with SetDPI (1 by default), because a check that
    // states a surface has no window to ask.
    SetDPI(window.GetDpiScale());
    return SetSurface(size.x, size.y, m_settings.frameId + 1u);
}

bool CorePanelHost::SetSurface(const float width, const float height, const uint64_t frameId)
{
    if (width <= 0.0f || height <= 0.0f)
        return false;

    if (!m_panel)
        m_panel = std::make_unique<NLS::UI::VisualPanel>();

    m_width = width;
    m_height = height;
    m_originX = 0.0f;
    m_originY = 0.0f;
    m_settings.width = width;
    m_settings.height = height;
    m_settings.dpiScale = m_dpi;
    m_settings.frameId = frameId;
    m_panel->SetSettings(m_settings);
    return true;
}

void CorePanelHost::SetRoot(std::unique_ptr<NLS::UI::UIElement> root)
{
    if (!m_panel || !root)
        return;

    uint64_t focusedIdentity = 0u;
    if (const auto* focused = m_focus.GetFocused())
        focusedIdentity = focused->GetIdentity();

    // Both managers retain raw element pointers. Clear them while the old tree is
    // still alive, then restore focus by identity after the new tree is attached.
    m_focus.SetFocus(nullptr);
    m_pointerRouter.Reset();
    m_panel->SetRoot(std::move(root));

    if (focusedIdentity != 0u)
        if (auto* restored = FindByIdentity(focusedIdentity))
            m_focus.SetFocus(restored);
}

bool CorePanelHost::BuildFrame(NLS::UI::UIDrawSnapshot& snapshot)
{
    if (!m_panel || m_width <= 0.0f || m_height <= 0.0f)
        return false;
    return m_panel->BuildFrame(snapshot);
}

NLS::UI::PointerOutcome CorePanelHost::RoutePointer(bool pointerDown)
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Windowing::InputManager>())
        return {};
    const auto& input = NLS::Core::ServiceLocator::Get<NLS::Windowing::InputManager>();
    const auto position = input.GetMousePosition();
    return RoutePointerAt(pointerDown, position.x - m_originX, position.y - m_originY);
}

NLS::UI::PointerOutcome CorePanelHost::RoutePointerInWindow()
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Windowing::InputManager>())
        return {};
    const auto& input = NLS::Core::ServiceLocator::Get<NLS::Windowing::InputManager>();
    // With the pointer outside the window there is no position to route from: the last one it
    // recorded is stale, and hit-testing it would keep reporting the element the pointer left behind
    // as hovered while the pointer is over another window. Routing from a position off the tree is
    // what lets the pointer router see "nothing" and emit hover-leave.
    if (!input.IsPointerInsideWindow())
        return RoutePointerAt(false, -1.0f, -1.0f);
    return RoutePointer(input.GetMouseButtonState(NLS::Windowing::EMouseButton::MOUSE_BUTTON_LEFT) ==
        NLS::Windowing::EMouseButtonState::MOUSE_DOWN);
}

NLS::Maths::Vector2 CorePanelHost::GetPointerLocalPosition() const
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Windowing::InputManager>())
        return {};
    const auto position = NLS::Core::ServiceLocator::Get<NLS::Windowing::InputManager>().GetMousePosition();
    return {position.x - m_originX, position.y - m_originY};
}

NLS::UI::PointerOutcome CorePanelHost::RoutePointerAt(
    const bool pointerDown, const float x, const float y)
{
    NLS::UI::PointerOutcome outcome;
    if (!m_panel || !m_panel->GetRoot())
        return outcome;

    const NLS::Maths::Vector2 position{x, y};
    if (pointerDown && m_pointerRouter.GetPressed() == nullptr)
    {
        auto pressed = m_pointerRouter.OnPointerDown(*m_panel->GetRoot(), position);
        if (pressed.hovered)
            m_focus.SetFocus(pressed.hovered);
        return pressed;
    }
    if (!pointerDown && m_pointerRouter.GetPressed() != nullptr)
        return m_pointerRouter.OnPointerUp(*m_panel->GetRoot(), position);
    return m_pointerRouter.OnPointerMove(*m_panel->GetRoot(), position);
}

NLS::UI::KeyboardOutcome CorePanelHost::RouteKey(
    const NLS::UI::UIEventType type, const uint32_t keyCode,
    const uint32_t modifiers, const bool isRepeat)
{
    NLS::UI::KeyboardOutcome outcome;
    if (!m_panel || !m_panel->GetRoot())
        return outcome;
    m_focus.Validate(*m_panel->GetRoot());
    return m_keyboard.OnKey(type, m_focus, keyCode, modifiers, isRepeat);
}

NLS::UI::KeyboardOutcome CorePanelHost::RouteTextInput(std::string text)
{
    NLS::UI::KeyboardOutcome outcome;
    if (!m_panel || !m_panel->GetRoot())
        return outcome;
    m_focus.Validate(*m_panel->GetRoot());
    return m_keyboard.OnTextInput(m_focus, std::move(text));
}

uint32_t CorePanelHost::RouteWindowTextInput()
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Windowing::InputManager>())
        return 0u;
    const auto& input = NLS::Core::ServiceLocator::Get<NLS::Windowing::InputManager>();
    if (!input.HasFocusedWindow())
        return 0u;

    uint32_t delivered = 0u;
    if (input.IsKeyPressed(NLS::Windowing::EKey::KEY_BACKSPACE))
    {
        RouteKey(NLS::UI::UIEventType::KeyDown,
            static_cast<uint32_t>(NLS::Windowing::EKey::KEY_BACKSPACE), 0u, false);
        ++delivered;
    }
    const auto& text = input.GetTextInput();
    if (!text.empty())
    {
        RouteTextInput(text);
        ++delivered;
    }
    return delivered;
}

bool CorePanelHost::IsRightClickReleasedInWindow() const
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Windowing::InputManager>())
        return false;
    const auto& input = NLS::Core::ServiceLocator::Get<NLS::Windowing::InputManager>();
    const auto position = input.GetMousePosition();
    return IsPointerOverWindow() && input.IsMouseButtonReleased(NLS::Windowing::EMouseButton::MOUSE_BUTTON_RIGHT) &&
        position.x >= 0.0f && position.y >= 0.0f;
}

bool CorePanelHost::IsPointerOverWindow() const
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Windowing::InputManager>())
        return false;
    const auto position = GetPointerLocalPosition();
    return position.x >= 0.0f && position.y >= 0.0f && position.x <= m_width && position.y <= m_height;
}

bool CorePanelHost::IsLeftDoubleClickedInWindow() const
{
    return false;
}

bool CorePanelHost::IsWindowFocused() const
{
    return NLS::Core::ServiceLocator::Contains<NLS::Windowing::InputManager>() &&
        NLS::Core::ServiceLocator::Get<NLS::Windowing::InputManager>().HasFocusedWindow();
}

bool CorePanelHost::IsShiftHeld() const
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Windowing::InputManager>()) return false;
    const auto& input = NLS::Core::ServiceLocator::Get<NLS::Windowing::InputManager>();
    return input.IsKeyDown(NLS::Windowing::EKey::KEY_LEFT_SHIFT) || input.IsKeyDown(NLS::Windowing::EKey::KEY_RIGHT_SHIFT);
}

bool CorePanelHost::IsCtrlHeld() const
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Windowing::InputManager>()) return false;
    const auto& input = NLS::Core::ServiceLocator::Get<NLS::Windowing::InputManager>();
    return input.IsKeyDown(NLS::Windowing::EKey::KEY_LEFT_CONTROL) || input.IsKeyDown(NLS::Windowing::EKey::KEY_RIGHT_CONTROL);
}

bool CorePanelHost::IsCommandKeyPressed(const NLS::UI::ECommandKey key) const
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Windowing::InputManager>()) return false;
    const auto& input = NLS::Core::ServiceLocator::Get<NLS::Windowing::InputManager>();
    if (!input.HasFocusedWindow()) return false;
    NLS::Windowing::EKey mapped;
    switch (key)
    {
    case NLS::UI::ECommandKey::Tab: mapped = NLS::Windowing::EKey::KEY_TAB; break;
    case NLS::UI::ECommandKey::Enter: mapped = NLS::Windowing::EKey::KEY_ENTER; break;
    case NLS::UI::ECommandKey::Escape: mapped = NLS::Windowing::EKey::KEY_ESCAPE; break;
    case NLS::UI::ECommandKey::Left: mapped = NLS::Windowing::EKey::KEY_LEFT; break;
    case NLS::UI::ECommandKey::Right: mapped = NLS::Windowing::EKey::KEY_RIGHT; break;
    case NLS::UI::ECommandKey::Up: mapped = NLS::Windowing::EKey::KEY_UP; break;
    case NLS::UI::ECommandKey::Down: mapped = NLS::Windowing::EKey::KEY_DOWN; break;
    case NLS::UI::ECommandKey::Home: mapped = NLS::Windowing::EKey::KEY_HOME; break;
    case NLS::UI::ECommandKey::End: mapped = NLS::Windowing::EKey::KEY_END; break;
    }
    return input.IsKeyPressed(mapped);
}

bool CorePanelHost::FocusNext()
{
    if (!m_panel || !m_panel->GetRoot())
        return false;
    m_focus.Validate(*m_panel->GetRoot());
    return m_focus.FocusNext(*m_panel->GetRoot());
}

bool CorePanelHost::FocusPrevious()
{
    if (!m_panel || !m_panel->GetRoot())
        return false;
    m_focus.Validate(*m_panel->GetRoot());
    return m_focus.FocusPrevious(*m_panel->GetRoot());
}

NLS::UI::UIElement* CorePanelHost::GetRoot() const
{
    return m_panel ? m_panel->GetRoot() : nullptr;
}

NLS::UI::UIElement* CorePanelHost::FindByIdentity(const uint64_t identity) const
{
    if (!m_panel || identity == 0u)
        return nullptr;
    return m_panel->GetTree().FindByIdentity(identity);
}
} // namespace NLS::Editor
