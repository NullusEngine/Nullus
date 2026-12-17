#pragma once

#include "Panels/SceneView.h"
#include <UI/Panels/Panel.h>

namespace NLS::Editor
{
class SceneViewOverlayPanel final : public UI::Panel
{
public:
    SceneViewOverlayPanel(const std::string& title, bool opened, SceneView& sceneView);
    /// @brief Follow overlay changes made in the scene view.
    void PrepareContent() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

private:
    SceneView& m_sceneView;
};
}
