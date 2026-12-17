#pragma once

#include "Overlays/Overlay.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Project/Editor/Overlays/CameraPreviewOverlay.generated.h"

namespace NLS::Editor
{
class SceneView;

/// @brief A dockable preview of a camera in the current scene.
CLASS(CameraPreviewOverlay, Overlay(SceneView, "camera-preview",
                                    displayName = "Cameras",
                                    defaultDockZone = RightColumn,
                                    defaultDockPosition = Bottom,
                                    defaultDockIndex = 0,
                                    defaultSize = {250, 180},
                                    minSize = {250, 180},
                                    maxSize = {4000, 4000},
                                    priority = Cameras,
                                    group = "--builtin-group"))
final : public Overlay
{
public:
    GENERATED_BODY()

    using ReflectionBase = Overlay;

    CameraPreviewOverlay() = default;
    bool Initialize(UI::Panel & panel, const NLS::meta::OverlayAttribute& attribute) override;
    bool IsAvailable() const override;
    /// @brief Checks the camera selector and preview texture against their displayed values.
    /// @return True when the existing controls still describe the current cameras.
    [[nodiscard]] bool CanRetainContent() const override;
    std::unique_ptr<UI::UIElement> CreatePanelContent(const OverlayFrame& frame) override;

private:
    SceneView* m_view = nullptr;
    std::vector<std::pair<int32_t, std::string>> m_displayedCameras;
    int32_t m_displayedTarget = 0;
    uint64_t m_textureId = 0;
    uint32_t m_textureGeneration = 0;
};
}
