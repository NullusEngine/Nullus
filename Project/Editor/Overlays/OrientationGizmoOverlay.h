#pragma once

#include "Overlays/Overlay.h"
#include "Core/SceneViewOrientation.h"
#include "Core/SceneViewOrientationTarget.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Project/Editor/Overlays/OrientationGizmoOverlay.generated.h"

#include <chrono>

namespace NLS::Editor
{
class SceneView;

// The Orientation Gizmo overlay. The declaration carries the window, id and placement
// defaults; MetaParser rejects an unknown dock/layout/priority or a bad size at build time.
CLASS(OrientationGizmoOverlay, Overlay(SceneView, "Orientation",
                                       displayName = "Orientation",
                                       defaultDockZone = RightColumn,
                                       defaultDockPosition = Top,
                                       defaultDockIndex = 0,
                                       defaultSize = {85, 109},
                                       priority = Orientation,
                                       group = "--builtin-group"))
final : public Overlay
{
public:
    GENERATED_BODY()

    // TypeInfo<T> uses this alias to register the cast back to Overlay, which is how the
    // reflection-driven canvas recovers an Overlay* from the constructed concrete type.
    using ReflectionBase = Overlay;

    OrientationGizmoOverlay() = default;
    bool Initialize(UI::Panel & panel, const NLS::meta::OverlayAttribute& attribute) override;
    /// @brief Reports whether the scene can retain this overlay between frames.
    /// @return True while the orientation control has no local hover or press state.
    [[nodiscard]] bool CanRetainContent() const override
    {
        return !HasActiveInteraction() && m_hoverPart == SceneViewOrientationPart::None;
    }
    bool IsAvailable() const override;
    bool HasActiveInteraction() const override;
    void CancelInteraction() override;
    void OnContentHidden() override;
    std::unique_ptr<UI::UIElement> CreatePanelContent(const OverlayFrame& frame) override;
    void AppendPopup(UI::UIElement& root, const OverlayFrame& frame) override;

private:
    SceneView* m_view = nullptr;
    // The orientation gizmo is drawn directly on the viewport; the dark plate is overlay chrome
    // we do not have, so it must stay off by default.
    bool m_showBackground = false;
    bool m_menuOpen = false;
    SceneViewOrientationPart m_pressPart = SceneViewOrientationPart::None;
    SceneViewOrientationPart m_hoverPart = SceneViewOrientationPart::None;
    bool m_middlePress = false;
    std::chrono::steady_clock::time_point m_lastCenterClick{};
};
}
