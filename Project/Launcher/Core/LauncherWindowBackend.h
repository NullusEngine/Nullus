#pragma once

#include <UI/Panels/PanelWindowBackend.h>
#include <UI/Panels/UiViewScale.h>
#include <Windowing/Window.h>

namespace NLS
{
class LauncherWindowBackend final : public UI::PanelWindowBackend
{
public:
    LauncherWindowBackend(UI::Panel& panel, Windowing::Window& window, UI::EntityId entityId);
    ~LauncherWindowBackend() override = default;

    // The launcher lays out in logical points, so a repaint asks the window for the current
    // scale and converts its client extent instead of trusting a cached GUIView rectangle.
    bool Repaint() override;
    bool RepaintCurrentContent() override;

private:
    [[nodiscard]] bool SyncViewport(uint64_t frameId);

    Windowing::Window& m_window;
    uint64_t m_frameCounter = 0u;
};
} // namespace NLS
