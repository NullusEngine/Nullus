#pragma once

#include "CookDef.h"
#include "CookTypes.h"

#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactWriter.h"

#include <filesystem>
#include <string>
#include <vector>

namespace NLS::Cook
{
/**
 * @brief Bake a single built-in model into a runtime mesh artifact.
 * @param source Model file in the engine or editor resource tree.
 * @param destination Output cache path.
 * @param editorHelper Use editor helper scale and transform conventions.
 * @return True when the requested mesh is ready.
 */
NLS_COOK_API bool CookBuiltinMesh(const std::filesystem::path& source, const std::filesystem::path& destination, bool editorHelper);

/// @brief Prepare missing engine model artifacts before starting the editor.
/// @param engineRoot Installed engine asset root.
/// @param projectRoot Project containing the writable Library.
NLS_COOK_API void PrepareBuiltinMeshes(const std::filesystem::path& engineRoot, const std::filesystem::path& projectRoot);

struct ModelCookOutput
{
    std::vector<NLS::Core::ArtifactPayload> payloads;
    std::vector<NLS::Core::AssetDependencyRecord> dependencies;
    std::vector<CookDiagnostic> diagnostics;
    std::string primarySubAssetKey;
    bool incremental = false;
    std::vector<std::string> removedSubAssets;
    std::vector<Core::ImportedObjectIdentity> objectIdentities;
};

// Cooks a model scene (glTF/GLB/FBX/OBJ) into mesh, material, and prefab
// artifacts. External textures must already be cooked; embedded textures are
// reported as unsupported in this phase.
NLS_COOK_API bool CookModelAsset(
    const CookOptions& options,
    const std::filesystem::path& source,
    const NLS::Core::AssetMeta& meta,
    NLS::Core::ImportedAssetDB& database,
    ModelCookOutput& output,
    std::string& error);
NLS_COOK_API bool CookModelDistanceFields(
    const CookOptions& options, const NLS::Core::AssetMeta& meta,
    const NLS::Core::ArtifactManifest& previous, ModelCookOutput& output,
    std::string& error);
} // namespace NLS::Cook
