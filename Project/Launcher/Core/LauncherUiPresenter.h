#pragma once

#include <memory>


#include <UI/Panels/GUIView.h>


namespace NLS
{
namespace Render
{
class Driver;
struct RHIUiCommandStreamSnapshot;
}

namespace UI
{
struct UiDrawDataSnapshot;
}

enum class LauncherUiRenderResult
{
    NoChange,
    PendingFontUpload,
    Published
};

// Publishes editor panels to the swapchain overlay. Scene canvases are rendered by Game View.
class LauncherUiPresenter final
{
public:
    [[nodiscard]] LauncherUiRenderResult Render(Render::Driver& driver, UI::GUIView& view, Maths::Vector2 windowSize,
        Maths::Vector2 framebufferSize, uint64_t frameId, bool rebuildUi, bool redrawUi,
        float pixelsPerPoint = 1.0f);
    void Release(Render::Driver& driver);
    [[nodiscard]] bool HasPendingFontSync() const { return m_fontAtlasSyncPending; }

    // The CPU handoff, also usable by hosts without a graphics device.
    static std::shared_ptr<UI::UiDrawDataSnapshot> BuildFrame(UI::GUIView& view,
        Maths::Vector2 windowSize, Maths::Vector2 framebufferSize, uint64_t frameId,
        UI::UIDrawSnapshot* commandSource = nullptr);

private:

    std::shared_ptr<const UI::UiDrawDataSnapshot> m_lastPublishedSnapshot;
    std::shared_ptr<const Render::RHIUiCommandStreamSnapshot> m_lastPublishedCommands;
    bool m_fontAtlasSyncPending = false;
    bool m_hasPublishedUiFrame = false;
};
}
