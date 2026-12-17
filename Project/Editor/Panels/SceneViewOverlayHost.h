#pragma once

#include "Panels/SceneViewOverlayLayout.h"
#include <UI/Core/UIElement.h>
#include <UI/Overlay/OverlayCanvas.h>
#include <Math/Color.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace NLS::Editor
{
// A value declaration for one retained Scene View overlay. Content is supplied
// by an overlay implementation; the host owns its placement and interaction.
struct SceneViewOverlaySpec
{
    std::string id;
    std::string collapsedLabel;
    std::function<std::string()> title;
    SceneViewOverlayDock defaultDock = SceneViewOverlayDock::TopToolbar;
    NLS::Maths::Rect defaultFloatingRect{};
    NLS::Maths::Vector2 preferredSize{};
    // Rects are local to the overlay root. An empty drag handle uses the title bar.
    NLS::Maths::Rect dragHandleRect{};
    float headerHeight = 0.0f;
    bool drawFrame = false;
    bool collapsible = true;
    bool closeable = true;
    bool contentInteractive = true;
    NLS::Maths::Color backgroundColor{0.04f, 0.04f, 0.05f, 0.92f};
    std::function<bool()> backgroundVisible;
    std::function<void(bool)> setBackgroundVisible;
    std::function<bool()> shouldBuild;
    std::function<std::unique_ptr<UI::UIElement>(NLS::Maths::Rect overlayRect, NLS::Maths::Rect contentRect,
        NLS::Maths::Rect viewport)> buildContent;
};

class SceneViewOverlayHost final
{
public:
    explicit SceneViewOverlayHost(SceneViewOverlayLayout& layout);
    bool Register(SceneViewOverlaySpec spec);
    void Build(UI::UIElement& parent, NLS::Maths::Rect viewport,
        const std::function<void(bool committed)>& stateChanged);
    void Clear();
    [[nodiscard]] UI::UIElement* HitTest(NLS::Maths::Vector2 point) const { return m_canvas.HitTest(point); }
    [[nodiscard]] const UI::UIOverlayCanvas& GetCanvas() const { return m_canvas; }

private:
    static void Place(UI::UIElement& element, NLS::Maths::Rect rect);
    std::unique_ptr<UI::UIElement> BuildCollapsedButton(const SceneViewOverlaySpec& spec,
        NLS::Maths::Rect rect, const std::function<void(bool committed)>& stateChanged);
    void AddDragHandle(UI::UIElement& root, const SceneViewOverlaySpec& spec,
        NLS::Maths::Rect rect, NLS::Maths::Rect viewport,
        const std::function<void(bool committed)>& stateChanged);

    SceneViewOverlayLayout& m_layout;
    UI::UIOverlayCanvas m_canvas;
    std::vector<SceneViewOverlaySpec> m_specs;
};
}