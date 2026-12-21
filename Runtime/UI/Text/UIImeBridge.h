#pragma once

#include "UI/UIDef.h"

#include <Input/InputTypes.h>
#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <cstdint>
#include <optional>

namespace NLS::Windowing
{
class PlatformInputBackend;
class Window;
} // namespace NLS::Windowing

namespace NLS::UI
{
class DockArea;
class DockWindow;
class Panel;

/** @brief Publishes one logical caret through the native text-input backend. */
struct UIImeRectMapping
{
    Input::WindowId window;
    Maths::Vector2 screenOrigin{};
    Maths::Vector2 screenPerPoint{1.0f, 1.0f};
    const void* owner = nullptr;
    uint64_t ownerToken = 0u;
};

/** @brief Publishes the focused field's painted caret for a single native surface. */
class NLS_UI_API UIImeBridge final
{
public:
    /**
     * @brief Binds the current surface for a post-paint update on the window thread.
     * @param backend Input collector shared by the host's windows.
     * @param window Native surface displaying the panel.
     * @param clientPerPoint Native client units per logical layout point.
     */
    UIImeBridge(Windowing::PlatformInputBackend& backend, const Windowing::Window& window, float clientPerPoint);

    /**
     * @brief Publishes a caret rectangle using a host-independent coordinate conversion.
     * @param backend Shared platform text-input backend.
     * @param mapping Native window and logical-to-screen mapping.
     * @param caret Focused field caret in logical layout points, or empty to clear it.
     * @return Whether the backend accepted the update or clear request.
     */
    static bool SyncRect(Windowing::PlatformInputBackend& backend, const UIImeRectMapping& mapping,
                         std::optional<Maths::Rect> caret);

    /**
     * @brief Updates or clears placement for a standalone panel.
     * @param panel Painted panel.
     * @param offset Panel origin in window-local layout points.
     */
    void Sync(const Panel& panel, Maths::Vector2 offset = {}) const;

    /**
     * @brief Updates placement for a dock painted into a child window.
     * @param area Area containing the selected pane.
     * @param origin Host coordinates at the top left of the child surface.
     */
    void Sync(const DockArea& area, Maths::Vector2 origin) const;

    /**
     * @brief Updates placement for the visible focused pane of a dock window.
     * @param dock Painted dock tree in host coordinates.
     */
    void Sync(const DockWindow& dock) const;

private:
    void Clear() const;

    Windowing::PlatformInputBackend& m_backend;
    const Windowing::Window& m_window;
    float m_clientPerPoint;
    Input::WindowId m_id;
};
} // namespace NLS::UI
