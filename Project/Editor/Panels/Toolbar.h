#pragma once

namespace NLS::UI { class UIElement; }

namespace NLS::Editor
{
class PlayModeController;
class SceneView;
class IconPainter;

void AppendPlayToolbar(UI::UIElement& parent, const PlayModeController& play, float width, float top,
    IconPainter* icons = nullptr);
}
