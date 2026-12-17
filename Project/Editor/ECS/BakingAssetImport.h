#pragma once
#include "Assets/AssetDatabase.h"

namespace NLS::Editor
{
// ImportAsset indexes logical Editor paths. Keep the conversion shared by the
// UI and non-graphical tools so a successful file write is not mistaken for a
// successful native asset import.
inline bool ImportBakedSceneAsset(std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
                                  const std::filesystem::path& path, std::string& error)
{
    error.clear();
    const auto assetPath = NLS::Editor::AssetDatabase::TryGetEditorAssetPath(path, databaseRoots);
    if (!assetPath)
    {
        error = "The baked Scene is outside the configured Editor asset roots.";
        return false;
    }
    if (NLS::Editor::AssetDatabase::ImportAsset(*assetPath, databaseRoots))
        return true;
    error = "ECS Scene import failed for " + *assetPath;
    for (const auto& diagnostic : NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        error += "\n" + diagnostic.code + ": " + diagnostic.message;
    return false;
}
}
