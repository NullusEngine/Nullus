#include "Core/LauncherCanvasInput.h"

#include <Input/InputSystem.h>
#include <UI/Panels/GUIView.h>

namespace NLS
{
LauncherCanvasInput::LauncherCanvasInput() = default;
LauncherCanvasInput::~LauncherCanvasInput() = default;

bool LauncherCanvasInput::ConsumedKeyboardInput() const
{
    return m_provider != nullptr && m_provider->ConsumedKeyboardInput();
}

bool LauncherCanvasInput::ConsumedPointerInput() const
{
    return m_provider != nullptr && m_provider->ConsumedPointerInput();
}

LauncherCanvasInputResult LauncherCanvasInput::Dispatch(UI::GUIView& view, const Input::InputSystem& input,
    std::span<const Windowing::TextInputOperation> text, const Windowing::TextCompositionState& composition,
    Input::WindowId window, Maths::Vector2 clientOrigin, Maths::Vector2 initialPointer,
    const UI::UiViewScale viewScale)
{
    LauncherCanvasInputResult result;
    // The launcher surface is its own view, scaled from the window's client pixels. A sample that
    // carries a screen position is rebased against the client origin first.
    m_provider = std::make_unique<UI::UIInputManagerProvider>(m_registry,
        [clientOrigin, viewScale](const Input::InputEvent& raw)
        {
            const bool positioned = (static_cast<uint8_t>(raw.flags) &
                static_cast<uint8_t>(Input::InputEventFlags::ScreenPosition)) != 0u;
            if (positioned)
            {
                return viewScale.ToPoints({static_cast<float>(raw.screenX) - clientOrigin.x,
                    static_cast<float>(raw.screenY) - clientOrigin.y});
            }
            return viewScale.ToPoints({static_cast<float>(raw.x), static_cast<float>(raw.y)});
        },
        // Its rows are rebuilt from the hovered element, not animated from each sample, so a run of
        // moves collapses to the last one.
        [&view]() { return !view.HasActivePointerInteraction(); });
    m_registry.SetProvider(std::move(m_provider));

    m_route = [&view, &result](const UI::UIInputProviderEvent& published)
    {
        const bool pointerMove = published.event.type == UI::UIEventType::PointerMove;
        const auto* previousHover = pointerMove ? view.GetHoveredElement() : nullptr;
        const bool activePointer = pointerMove && view.HasActivePointerInteraction();
        const bool handled = view.Dispatch(published.event);

        if (pointerMove)
            result.redraw = result.redraw || activePointer || previousHover != view.GetHoveredElement();
        else if (published.event.type == UI::UIEventType::PointerDown ||
                 published.event.type == UI::UIEventType::Scroll)
            result.redraw = result.redraw || handled;
        else
        {
            result.redraw = result.redraw || handled || published.event.type == UI::UIEventType::PointerUp;
            result.rebuildContent = result.rebuildContent || handled ||
                published.event.type == UI::UIEventType::PointerUp;
        }
        return handled;
    };
    m_registry.Subscribe(
        [this](const UI::UIInputProviderEvent& published)
        {
            return m_route ? m_route(published) : false;
        });

    if (!m_hasSeededPointer)
    {
        m_provider->SetPointerPosition(viewScale.ToPoints(initialPointer));
        m_hasSeededPointer = true;
    }

    const bool hadFocus = input.GetWindowState(window) != nullptr;
    m_registry.Pump(input, text, composition, window);
    if (!input.GetWindowState(window) && hadFocus)
    {
        view.CancelInput();
        result.redraw = true;
    }
    return result;
}
}
