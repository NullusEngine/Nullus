#include "UI/CorePanelHost.h"

#include <utility>

namespace NLS::Editor
{
bool CorePanelHost::SetSurface(const float width, const float height, const uint64_t frameId)
{
    if (width <= 0.0f || height <= 0.0f)
        return false;

    if (!m_panel)
        m_panel = std::make_unique<NLS::UI::VisualPanel>();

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

    m_panel->SetRoot(std::move(root));
    m_pointerRouter.SetRoot(*m_panel->GetRoot());
}

bool CorePanelHost::BuildFrame(NLS::UI::UIDrawSnapshot& snapshot)
{
    if (!m_panel || Width() <= 0.0f || Height() <= 0.0f)
        return false;
    return m_panel->BuildFrame(snapshot);
}

NLS::UI::PointerOutcome CorePanelHost::RoutePointerAt(
    const bool pointerDown, const float x, const float y)
{
    NLS::UI::PointerOutcome outcome;
    if (!m_panel || !m_panel->GetRoot())
        return outcome;

    const NLS::Maths::Vector2 position{x, y};
    if (pointerDown && !m_pointerRouter.GetPressed())
        return m_pointerRouter.OnPointerDown(*GetRoot(), position);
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
    auto& focus = m_pointerRouter.GetFocusManager();
    focus.Validate(*GetRoot());
    return m_keyboard.OnKey(type, focus, keyCode, modifiers, isRepeat);
}

NLS::UI::KeyboardOutcome CorePanelHost::RouteTextInput(std::string text)
{
    NLS::UI::KeyboardOutcome outcome;
    if (!m_panel || !m_panel->GetRoot())
        return outcome;
    auto& focus = m_pointerRouter.GetFocusManager();
    focus.Validate(*GetRoot());
    return m_keyboard.OnTextInput(focus, std::move(text));
}

bool CorePanelHost::FocusNext()
{
    return GetRoot() && m_pointerRouter.GetFocusManager().FocusNext(*GetRoot());
}

NLS::UI::UIElement* CorePanelHost::GetRoot() const
{
    return m_panel ? m_panel->GetRoot() : nullptr;
}
} // namespace NLS::Editor
