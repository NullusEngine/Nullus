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

/**
 * @brief Materialize engine meshes under a project or staged Player library.
 * @param engineRoot Engine assets containing the source or bundled artifact.
 * @param projectRoot Root whose Library is searched by MeshManager.
 * @param error Optional first failure, including the source path.
 * @return Whether every available built-in mesh was prepared.
 */
NLS_COOK_API bool PrepareBuiltinMeshes(const std::filesystem::path& engineRoot,
                                       const std::filesystem::path& projectRoot, std::string* error = nullptr);

struct ModelCookOutput
{
    Core::CookDependencyPlan pending;
    std::vector<NLS::Core::ArtifactPayload> payloads;
    std::vector<NLS::Core::AssetDependencyRecord> dependencies;
    std::vector<CookDiagnostic> diagnostics;
    std::string primarySubAssetKey;
    bool incremental = false;
    std::vector<std::string> removedSubAssets;
    std::vector<Core::ImportedObjectIdentity> objectIdentities;
};

/**
 * @brief Build model artifacts against the current compiler input snapshot.
 * @param input Captured source version and working artifact catalog.
 * @param output Generated payloads and dependency records.
 * @param error Failure diagnostic.
 * @return True if the complete model was compiled.
 */
NLS_COOK_API bool CookModelAsset(const Core::AssetCompileRequest& input, ModelCookOutput& output, std::string& error);

NLS_COOK_API bool CookModelDistanceFields(
    const CookOptions& options, const NLS::Core::AssetMeta& meta,
    const NLS::Core::ArtifactManifest& previous, ModelCookOutput& output,
    std::string& error);
} // namespace NLS::Cook
