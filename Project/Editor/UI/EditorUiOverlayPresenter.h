#pragma once

#include "UI/EditorUiFrameCache.h"

namespace NLS::Render
{
class Driver;
}

namespace NLS::UI
{
class Panel;
}
namespace NLS::Editor
{
class EditorViewHost;
// Publishes editor panels to the swapchain overlay. Scene canvases are rendered by Game View.
class EditorUiOverlayPresenter final
{
public:
    void Render(Render::Driver& driver, EditorViewHost& host, Maths::Vector2 windowSize,
        Maths::Vector2 framebufferSize, uint64_t frameId);
    // Paints one panel under a dock tab strip, matching the chrome a docked/floating window keeps.
    void RenderPanelWithChrome(Render::Driver& driver, UI::Panel& panel, const std::string& title,
        Maths::Vector2 windowSize, Maths::Vector2 framebufferSize, uint64_t frameId,
        float chromeHeight, bool menuOpen = false, Maths::Vector2 menuPosition = {},
        int menuHighlighted = -1, bool windowMaximized = false);
    // Publishes a hand-built snapshot (used by the tab drag window, which has no panel behind it).
    void RenderSnapshot(Render::Driver& driver, UI::UIDrawSnapshot frame,
        Maths::Vector2 windowSize, Maths::Vector2 framebufferSize, uint64_t frameId);
    void Release(Render::Driver& driver);

    static std::shared_ptr<UI::UiDrawDataSnapshot> BuildFrame(EditorViewHost& host,
        Maths::Vector2 windowSize, Maths::Vector2 framebufferSize, uint64_t frameId,
        UI::UIDrawSnapshot* commandSource = nullptr);

private:
    void PublishFrame(Render::Driver& driver, UI::UIDrawSnapshot frame, Maths::Vector2 windowSize,
        Maths::Vector2 framebufferSize, uint64_t frameId);
    EditorUiFrameCache m_frameCache;
};
}
