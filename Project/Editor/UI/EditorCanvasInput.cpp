#include "UI/EditorCanvasInput.h"

#include <Input/InputSystem.h>
#include "UI/EditorViewHost.h"

namespace NLS::Editor
{
EditorCanvasInput::EditorCanvasInput() = default;
EditorCanvasInput::~EditorCanvasInput() = default;

template<typename Target>
void EditorCanvasInput::DispatchImpl(Target& target, const Input::InputSystem& input,
    std::span<const Windowing::TextInputOperation> text,
    const Windowing::TextCompositionState& composition, Input::WindowId window,
    Maths::Vector2 positionOffset, float positionScale, NLS::UI::DockArea* area,
    const bool cancelOnUnfocused)
{
    // A child surface reports client pixels; the host's surface expects points offset and scaled
    // from them. A main-window sample already is in surface points.
    m_provider = std::make_unique<NLS::UI::UIInputManagerProvider>(m_registry,
        [positionOffset, positionScale](const Input::InputEvent& raw)
        {
            return Maths::Vector2{static_cast<float>(raw.x) * positionScale + positionOffset.x,
                static_cast<float>(raw.y) * positionScale + positionOffset.y};
        },
        // The editor draws a hovered row from the last sample it saw, so only a surface with nothing
        // animated per sample may collapse a run of moves.
        [&target]() { return !target.HasActivePointerInteraction(0u); });
    m_provider->SetKeyConsumedQuery([&target]() { return target.WasLastKeyConsumed(); });
    m_registry.SetProvider(std::move(m_provider));

    m_route = [&target, area](const NLS::UI::UIInputProviderEvent& published)
    {
        return area != nullptr ? target.DispatchNativeDockArea(*area, published.event)
                               : target.Dispatch(published.event);
    };
    m_registry.Subscribe(
        [this](const NLS::UI::UIInputProviderEvent& published)
        {
            return m_route ? m_route(published) : false;
        });

    // A lost pointer or focus has to cancel the surface's gesture. The provider reports the samples;
    // cancelling is the host's, because only the host knows which surface owned it.
    const bool hadFocus = input.GetWindowState(window) != nullptr;
    m_registry.Pump(input, text, composition, window);

    if (!input.GetWindowState(window) && hadFocus)
    {
        if (area != nullptr)
        {
            if (auto* selected = area->GetSelected())
                selected->CancelInput();
        }
        else if (cancelOnUnfocused)
        {
            // Focus loss resets pane input, but an active dock tab/splitter drag owns its capture
            // and must survive it (the hot control is kept); the frame watchdog cancels the drag
            // only once the button is actually up or no window is focused.
            target.CancelInput(false);
        }
    }

    m_consumedKeyboard = m_provider != nullptr && m_provider->ConsumedKeyboardInput();
    m_consumedPointer = m_provider != nullptr && m_provider->ConsumedPointerInput();
}

void EditorCanvasInput::SetPointerPosition(const Maths::Vector2 position)
{
    if (m_provider != nullptr)
        m_provider->SetPointerPosition(position);
}

void EditorCanvasInput::Dispatch(EditorViewHost& host, const Input::InputSystem& input,
    std::span<const Windowing::TextInputOperation> text,
    const Windowing::TextCompositionState& composition, Input::WindowId window,
    const Maths::Vector2 positionOffset, const float positionScale, NLS::UI::DockArea* area,
    const bool cancelOnUnfocused)
{
    DispatchImpl(host, input, text, composition, window, positionOffset, positionScale, area, cancelOnUnfocused);
}

}
