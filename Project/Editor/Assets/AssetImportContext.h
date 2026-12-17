#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>

#include "Assets/AssetMeta.h"
#include "Assets/ImportProgressTracker.h"

namespace NLS::Editor
{
class AssetImporter;

struct AssetImportContext
{
    // Source asset on disk.
    std::filesystem::path sourcePath;
    // Persisted metadata for this asset (importer id, version, .meta settings).
    NLS::Core::AssetMeta meta;
    // Editor-facing path ("Assets/...").
    std::string editorAssetPath;
    // Artifact directories prepared by the database.
    std::filesystem::path stagingRoot;
    std::filesystem::path committedRoot;
    std::string sceneKey;
    std::string targetPlatform = "editor";
    // Previous manifest, when the asset was imported before.
    const NLS::Core::ArtifactManifest* previousManifest = nullptr;

    // Database-owned services the importer needs to assemble its pipeline request. They are
    // passed explicitly so the importer never reaches into the database.
    ImportProgressTracker* progressTracker = nullptr;
    ImportJobId progressJob;
    std::filesystem::path projectRoot;
    std::filesystem::path textureResourcePathPrefix;
    std::string materialShaderResourcePath;
    std::filesystem::path editorPathRoot;
    bool preserveModelLocalTextureArtifacts = false;
    bool allowAutoImportMissingTextureFiles = true;
    bool prepareOnly = false;
    std::function<std::optional<NLS::Core::ArtifactManifest>(
        NLS::Core::AssetId,
        const std::string&)> loadArtifactManifest;

    // Set to true by an importer that produced importable results. An importer that does
    // nothing leaves it false and the database treats the asset as "nothing imported".
    bool succeeded = false;
    // Human-readable failure detail when the importer could not complete.
    std::string error;

};

// Import entry point. Returns true when the importer produced a successful
// import. The database keeps ownership of artifact writing and publishing.
using AssetImportFn = std::function<bool(AssetImporter&, AssetImportContext&)>;
} // namespace NLS::Editor
