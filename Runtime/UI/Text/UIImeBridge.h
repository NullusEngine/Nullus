#pragma once

#include "UI/UIDef.h"

#include <Input/InputTypes.h>
#include <Math/Vector2.h>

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
