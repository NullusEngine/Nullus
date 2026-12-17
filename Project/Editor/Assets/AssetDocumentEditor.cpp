#include "Assets/AssetDocumentEditor.h"

#include "Core/PanelsManager.h"
#include "Panels/AnimationWorkbench.h"
#include "Panels/InputAssetEditor.h"
#include "Panels/MaterialEditor.h"
#include "Panels/SpriteEditor.h"
#include "Panels/UIDocumentDesigner.h"
#include "Panels/VfxEditor.h"
#include "Panels/VfxLibraryEditor.h"

namespace NLS::Editor
{
namespace
{
template<class Panel>
bool Open(PanelsManager& panels, const char* name, const std::filesystem::path& path)
{
    auto* panel = panels.TryGetPanelAs<Panel>(name);
    return panel && panel->OpenDocument(path);
}
}

bool OpenAssetDocument(PanelsManager& panels, AssetDocumentEditor editor, const std::filesystem::path& path)
{
    switch (editor)
    {
    case AssetDocumentEditor::Animation: return Open<AnimationWorkbench>(panels, "Animation Workbench", path);
    case AssetDocumentEditor::Input: return Open<InputAssetEditor>(panels, "Input Editor", path);
    case AssetDocumentEditor::Material: return Open<MaterialEditor>(panels, "Material Editor", path);
    case AssetDocumentEditor::Particle: return Open<VfxEditor>(panels, "Particle Editor", path);
    case AssetDocumentEditor::ParticleLibrary: return Open<VfxLibraryEditor>(panels, "Particle Library Editor", path);
    case AssetDocumentEditor::Sprite: return Open<SpriteEditor>(panels, "Sprite Editor", path);
    case AssetDocumentEditor::UiDocument: return Open<UIDocumentDesigner>(panels, "UI Designer", path);
    }
    return false;
}

bool OpenImportedAnimation(PanelsManager& panels, const std::filesystem::path& path, const std::string& subAssetKey)
{
    auto* panel = panels.TryGetPanelAs<AnimationWorkbench>("Animation Workbench");
    return panel && panel->OpenImportedAsset(path, subAssetKey);
}
}
