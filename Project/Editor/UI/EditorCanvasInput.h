#pragma once

#include <Input/InputTypes.h>
#include <UI/Events/UIEventRegistry.h>
#include <UI/Events/UIInputTranslator.h>
#include <Windowing/Inputs/TextInputService.h>
#include <Math/Vector2.h>
#include <functional>
#include <memory>
#include <span>

namespace NLS::Input { class InputSystem; }
namespace NLS::Editor { class EditorViewHost; }
namespace NLS::UI { class DockArea; }

namespace NLS::Editor
{
// Dispatch the sealed platform event pump against the last visible editor frame.
// Text commits and physical keys share one sequence; redraws during resize may see the same pump twice.
class EditorCanvasInput final
{
public:
    EditorCanvasInput();
    ~EditorCanvasInput();

    EditorCanvasInput(const EditorCanvasInput&) = delete;
    EditorCanvasInput& operator=(const EditorCanvasInput&) = delete;

    // `positionOffset` and `positionScale` map a child window's client pixels into the host's
    // logical surface coordinates. `area` routes pointer events
    // to a native DockArea surface instead of the parent dock tree.
    // `composition` is the platform IME pre-edit; the shared provider forwards it to the focused
    // field so typing 中文 shows the composition as it is built.
    void Dispatch(EditorViewHost& host, const Input::InputSystem& input,
        std::span<const Windowing::TextInputOperation> text,
        const Windowing::TextCompositionState& composition, Input::WindowId window,
        Maths::Vector2 positionOffset = {}, float positionScale = 1.0f,
        NLS::UI::DockArea* area = nullptr, bool cancelOnUnfocused = true);

    [[nodiscard]] bool ConsumedKeyboardInput() const { return m_consumedKeyboard; }
    [[nodiscard]] bool ConsumedPointerInput() const { return m_consumedPointer; }
    // Seeds the last pointer in host coordinates. Child surfaces use this so a button-down that
    // arrives before the first pointer-move is not positioned with the main window's cursor.
    void SetPointerPosition(Maths::Vector2 position);

private:
    template<typename Target>
    void DispatchImpl(Target& target, const Input::InputSystem& input,
        std::span<const Windowing::TextInputOperation> text,
        const Windowing::TextCompositionState& composition, Input::WindowId window,
        Maths::Vector2 positionOffset, float positionScale, NLS::UI::DockArea* area,
        bool cancelOnUnfocused);
    // The platform-to-UI translation is shared with every other host; only the target routing and
    // the coordinate mapping are the editor's.
    NLS::UI::UIEventRegistry m_registry;
    std::unique_ptr<NLS::UI::UIInputManagerProvider> m_provider;
    // Routing for the surface being pumped, rebuilt each Dispatch because the target and the dock
    // area change with it.
    std::function<bool(const NLS::UI::UIInputProviderEvent&)> m_route;
    bool m_consumedKeyboard = false;
    bool m_consumedPointer = false;
};
}
