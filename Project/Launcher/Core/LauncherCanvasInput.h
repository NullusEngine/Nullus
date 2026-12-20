#pragma once

#include <Input/InputTypes.h>
#include <UI/Events/UIEventRegistry.h>
#include <UI/Events/UIInputTranslator.h>
#include <UI/Panels/UiViewScale.h>
#include <Windowing/Inputs/TextInputService.h>
#include <functional>
#include <memory>
#include <span>

namespace NLS::Input { class InputSystem; }
namespace NLS::UI { class GUIView; }

namespace NLS
{
struct LauncherCanvasInputResult
{
    bool redraw = false;
    bool rebuildContent = false;
};

// Dispatch the sealed platform event pump against the last visible launcher frame.
// Text commits and physical keys share one sequence; redraws during resize may see the same pump twice.
class LauncherCanvasInput final
{
public:
    LauncherCanvasInput();
    ~LauncherCanvasInput();

    LauncherCanvasInput(const LauncherCanvasInput&) = delete;
    LauncherCanvasInput& operator=(const LauncherCanvasInput&) = delete;

    [[nodiscard]] LauncherCanvasInputResult Dispatch(UI::GUIView& view, const Input::InputSystem& input,
        std::span<const Windowing::TextInputOperation> text, const Windowing::TextCompositionState& composition,
        Input::WindowId window, Maths::Vector2 clientOrigin, Maths::Vector2 initialPointer,
        UI::UiViewScale viewScale = {});

    [[nodiscard]] bool ConsumedKeyboardInput() const;
    [[nodiscard]] bool ConsumedPointerInput() const;

private:
    // Shared with the editor: the platform-to-UI translation, the IME pre-edit forwarding and the
    // click counting all live there so the two hosts cannot drift apart again.
    UI::UIEventRegistry m_registry;
    std::unique_ptr<UI::UIInputManagerProvider> m_provider;
    std::function<bool(const UI::UIInputProviderEvent&)> m_route;
    // The launcher has no earlier pointer to resume from, so the first pump seeds one.
    bool m_hasSeededPointer = false;
};
}
