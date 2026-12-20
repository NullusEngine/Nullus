#pragma once

#include <Input/InputTypes.h>
#include <Windowing/Inputs/PointerClickTracker.h>
#include <Windowing/Inputs/TextInputService.h>
#include <Math/Vector2.h>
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
    // `positionOffset` and `positionScale` map a child window's client pixels into the host's
    // logical surface coordinates. `area` routes pointer events
    // to a native DockArea surface instead of the parent dock tree.
    void Dispatch(EditorViewHost& host, const Input::InputSystem& input,
        std::span<const Windowing::TextInputOperation> text, Input::WindowId window,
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
        std::span<const Windowing::TextInputOperation> text, Input::WindowId window,
        Maths::Vector2 positionOffset, float positionScale, NLS::UI::DockArea* area,
        bool cancelOnUnfocused);
    uint64_t m_lastSequence = 0;
    Maths::Vector2 m_pointer{};
    bool m_hasPointer = false;
    bool m_consumedKeyboard = false;
    bool m_consumedPointer = false;
    // Counts consecutive presses so a field can tell a double click from two single ones. Without
    // this every press reached the UI as a click count of one, which made word selection on a
    // double click unreachable no matter what the control did with it.
    Windowing::PointerClickTracker m_pointerClicks;
};
}
