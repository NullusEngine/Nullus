#pragma once

#include <Input/InputTypes.h>
#include <UI/Panels/UiViewScale.h>
#include <UI/Events/UIWindowInput.h>
#include <Windowing/Inputs/TextInputService.h>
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
    /**
     * @brief Delivers the sealed input pump to the visible view once.
     * @param view Launcher surface.
     * @param input Physical input source.
     * @param text Ordered text operations.
     * @param window Window owning this surface.
     * @param clientOrigin Screen position of the client origin.
     * @param initialPointer Client position before the first pointer sample.
     * @param viewScale Conversion from client pixels to view points.
     * @return Redraw and content invalidation requested by input.
     */
    [[nodiscard]] LauncherCanvasInputResult Dispatch(UI::GUIView& view, const Input::InputSystem& input,
                                                     std::span<const Windowing::TextInputOperation> text,
                                                     Input::WindowId window, Maths::Vector2 clientOrigin, Maths::Vector2 initialPointer,
                                                     UI::UiViewScale viewScale = {});

    [[nodiscard]] bool ConsumedKeyboardInput() const { return m_consumedKeyboard; }
    [[nodiscard]] bool ConsumedPointerInput() const { return m_consumedPointer; }

private:
    UI::UIWindowInput m_input;
    bool m_consumedKeyboard = false;
    bool m_consumedPointer = false;
};
}
