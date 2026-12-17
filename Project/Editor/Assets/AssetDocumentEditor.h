#pragma once

#include <filesystem>
#include <string>

namespace NLS::Editor
{
class PanelsManager;

enum class AssetDocumentEditor
{
    Animation,
    Input,
    Material,
    Particle,
    ParticleLibrary,
    Sprite,
    UiDocument
};

bool OpenAssetDocument(PanelsManager& panels, AssetDocumentEditor editor, const std::filesystem::path& path);
bool OpenImportedAnimation(PanelsManager& panels, const std::filesystem::path& path, const std::string& subAssetKey);
}
