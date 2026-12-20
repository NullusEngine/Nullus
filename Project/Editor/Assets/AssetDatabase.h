#pragma once
#include "Assets/ArtifactWriter.h"

#include "Assets/AssetDiagnostics.h"
#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/PreviewRenderableSnapshot.h"
#include "Assets/EditorAssetPath.h"
#include "Assets/ImportProgressTracker.h"
#include "Assets/SourceAssetDB.h"
#include "Engine/Assets/PrefabAsset.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Cook/CookTypes.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace NLS::Editor
{
class ResidentPrefabPreviewRegistry;
struct AssetThumbnailComposedImage;

// Commits temporary editor artifacts using the same store and publication lock.
NLS::Core::ArtifactWriteResult WriteTransientArtifacts(
    const std::filesystem::path& projectRoot, const NLS::Core::ArtifactWriteRequest& request);

struct AssetDatabaseRecord
{
    NLS::Core::AssetId assetId;
    std::string assetPath;
    std::string subAssetKey;
    std::string artifactPath;
    NLS::Core::ArtifactType artifactType = NLS::Core::ArtifactType::Unknown;
    std::string displayName;
    bool mainAsset = false;
};

enum class EditorAssetSnapshotStatus
{
    Valid,
    Error,
    Count
};

struct EditorAssetSnapshotDiagnostic
{
    std::string code;
    std::string offendingPath;
    std::string reason;

    bool Empty() const
    {
        return code.empty() && offendingPath.empty() && reason.empty();
    }

    bool operator==(const EditorAssetSnapshotDiagnostic&) const = default;
};

struct EditorSubAssetSnapshot
{
    std::string subAssetKey;
    std::string artifactPath;
    NLS::Core::ArtifactType artifactType = NLS::Core::ArtifactType::Unknown;
    std::string displayName;

    bool operator==(const EditorSubAssetSnapshot&) const = default;
};

struct EditorAssetSnapshot
{
    std::string sourceAssetPath;
    NLS::Core::AssetId assetId;
    std::vector<EditorSubAssetSnapshot> subAssets;

    bool operator==(const EditorAssetSnapshot&) const = default;
};

using ObjectReferencePickerSubAssetSnapshot = EditorSubAssetSnapshot;
using ObjectReferencePickerAssetSnapshot = EditorAssetSnapshot;

struct EditorAssetSnapshotIndex
{
    EditorAssetSnapshotStatus status = EditorAssetSnapshotStatus::Valid;
    EditorAssetSnapshotDiagnostic diagnostic;
    std::vector<EditorAssetSnapshot> assets;
    std::unordered_map<std::string, size_t> assetIndexByCanonicalSourcePath;
    bool operator==(const EditorAssetSnapshotIndex&) const = default;
};

/// @brief Maps a canonical editor path to the physical source chosen by mount precedence.
using EditorSourceAliases = std::unordered_map<std::string, std::filesystem::path>;

/// @brief Immutable source catalog and artifact projection for one publication.
struct AssetDatabasePublishedState
{
    std::shared_ptr<const NLS::Core::SourceAssetDBRefreshResult> sources;
    std::shared_ptr<const EditorSourceAliases> sourceAliases;
    NLS::Core::AssetDiagnostics diagnostics;
    std::vector<EditorAssetRoot> roots;
    std::shared_ptr<const NLS::Core::ImportedAssetDB::Publication> importedAssets;
    std::shared_ptr<const EditorAssetSnapshotIndex> snapshotIndex;
};

std::shared_ptr<const EditorAssetSnapshotIndex> BuildValidatedEditorAssetSnapshotIndex(
    std::vector<EditorAssetSnapshot> assets);

struct AssetPackMetadata
{
    std::string name;
    std::string variant;
};

struct AssetObjectRecord
{
    std::string name;
    NLS::Core::ArtifactType artifactType = NLS::Core::ArtifactType::Unknown;
    std::string loaderId;
    std::string serializedPayload;
    /// @brief Optional RGBA8 preview supplied by the producer for this object.
    std::shared_ptr<const AssetThumbnailComposedImage> thumbnail;
};

enum class AssetDatabaseAccessMode
{
    Editor,
    Runtime
};

namespace AssetDatabase
{
/// @brief Ordered mounts borrowed for one call. Only an omitted key selects the current project.
using AssetRoots = std::optional<std::span<const EditorAssetRoot>>;

/// @brief Controls when editor objects are imported in a mounted project.
enum class ImportMode
{
    Eager,
    OnDemand
};

/// @brief Selects the project's import timing for subsequent queries and preimport passes.
/// @param mode Eager by default, or OnDemand for lazy object resolution.
/// @param roots Ordered mounts, or omit for the current project.
void SetImportMode(ImportMode mode, AssetRoots roots = std::nullopt);

/// @brief Reads the project's import timing.
/// @param roots Ordered mounts, or omit for the current project.
/// @return Current mode or Eager when no project has been selected.
[[nodiscard]] ImportMode GetImportMode(AssetRoots roots = std::nullopt);

/// @brief Handle bound to the database that staged the import.
struct PreparedAssetImport
{
    std::string assetPath;
    bool prepared = false;
    NLS::Guid id;
};

/// @brief Refreshes the project source catalog shared by editor imports and importer settings.
/// @param roots Ordered mounts sharing the first mount's Library directory.
/// @param paths Physical files to inspect. An empty span scans all mounts.
/// @param progress Optional per-entry source scan progress callback.
/// @return Committed catalog view and any diagnostic messages.
/// @note The callback may run on a scanner or hashing worker thread and must not throw.
NLS::Core::SourceAssetDBRefreshResult RefreshSources(
    std::span<const EditorAssetRoot> roots,
    std::span<const std::filesystem::path> paths = {},
    const NLS::Core::SourceAssetScanProgressCallback& progress = {});

/// @brief Checks the source generation observed by an editor import pass.
/// @param roots Mounts that supplied the original source snapshot.
/// @param version Generation reported by the source scan.
/// @return True when the committed catalog still matches the pass.
bool IsSourceVersionCurrent(std::span<const EditorAssetRoot> roots, uint64_t version);

/// @brief Retrieves scan hashes for unchanged inputs during artifact validation.
/// @param root Project mount that owns the source catalog.
/// @param paths Physical input paths from the imported manifest.
/// @return Reusable SHA-256 hashes for this validation only.
std::unordered_map<std::filesystem::path, std::string> ReadCurrentSourceHashes(
    const EditorAssetRoot& root,
    std::span<const std::filesystem::path> paths);

/// @brief Selects the default project after its first successful refresh.
/// @param roots Ordered project mounts.
/// @param progress Optional per-entry source scan progress callback.
/// @return True when the project was refreshed and selected.
/// @note Use the namespace entry points on the editor main thread. The callback may run on a scanner or hashing worker thread and must not throw.
bool Initialize(
    std::span<const EditorAssetRoot> roots,
    const NLS::Core::SourceAssetScanProgressCallback& progress = {});

/// @brief Releases all project databases and invalidates outstanding prepared imports.
void Shutdown();

/// @brief Checks whether the selected database has been refreshed.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested database access mode.
/// @return True when the database exists.
bool IsInitialized(
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Refreshes mounts without changing the default project.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested database access mode.
/// @param diagnostics Receives operation diagnostics when provided.
/// @return True on successful refresh. Explicit mounts are opened on first use.
bool Refresh(
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor,
    NLS::Core::AssetDiagnostics* diagnostics = nullptr);

/// @brief Imports an asset in the selected project.
/// @param assetPath Editor asset path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested database access mode.
/// @param diagnostics Receives operation diagnostics when provided.
/// @return True on a successful import.
bool ImportAsset(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor,
    NLS::Core::AssetDiagnostics* diagnostics = nullptr);

/// @brief Looks up a published manifest.
/// @param assetPath Editor asset path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested database access mode.
/// @return The published manifest when available.
std::optional<NLS::Core::ArtifactManifest> GetArtifactManifestForAssetPath(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Gets a single source manifest with every artifact path resolved inside its owning mount.
/// @param assetPath Mounted source path.
/// @param roots Ordered editor mounts, or omit for the current project.
/// @return A copy with physical paths, or no value if the manifest or any file is unavailable.
std::optional<NLS::Core::ArtifactManifest> GetResolvedArtifactManifestForAssetPath(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt);

/**
 * @brief Looks up a manifest without copying its sub-assets and dependencies.
 * @param state Published snapshot that owns the returned manifest.
 * @param assetPath Source path, including any published alias.
 * @param assetId Source identity to use when the path is not indexed.
 * @return A borrowed manifest, or null if the snapshot has no matching asset.
 * @note Keep the snapshot alive while using the manifest.
 */
const NLS::Core::ArtifactManifest* FindPublishedManifest(
    const AssetDatabasePublishedState& state,
    const std::string& assetPath,
    NLS::Core::AssetId assetId);

/// @brief Gets a published source manifest without accessing mutable project state.
/// @param state Immutable publication retained by the caller.
/// @param assetPath Mounted editor path.
/// @param assetId Source identity when no canonical path is available.
/// @return The matching manifest, or no value on a snapshot miss.
std::optional<NLS::Core::ArtifactManifest> GetPublishedManifest(
    const AssetDatabasePublishedState& state,
    const std::string& assetPath,
    NLS::Core::AssetId assetId);

/// @brief Reads a prefab from the supplied publication or from a source-scoped read transaction.
/// @param assetId Source owning the prefab.
/// @param subAssetKey Prefab within that source.
/// @param roots Mounts used to locate published artifacts.
/// @param manifests Optional immutable manifest map.
/// @return The validated prefab when available.
std::optional<NLS::Engine::PrefabArtifact> LoadPrefabArtifactByAssetId(
    NLS::Core::AssetId assetId,
    const std::string& subAssetKey,
    std::span<const EditorAssetRoot> roots,
    const NLS::Core::ImportedAssetDB::Publication* manifests = nullptr);

/// @brief Loads a sub-asset record.
/// @param assetPath Editor asset path.
/// @param subAssetKey Sub-asset key.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested database access mode.
/// @return The matching record when available.
std::optional<AssetDatabaseRecord> LoadSubAssetAtPath(
    const std::string& assetPath,
    const std::string& subAssetKey,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Stages an import without publishing manifests.
/// @param assetPath Editor asset path.
/// @param prepared Handle for the staged import.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested database access mode.
/// @return True when prepared for commit or abort.
bool PrepareAssetImport(
    const std::string& assetPath,
    PreparedAssetImport& prepared,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Closes the innermost prepared import in its originating database.
/// @param prepared Handle for the staged import.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested database access mode.
/// @return True when accepted. The outermost batch publishes and consumes the handle even on flush failure.
bool CommitPreparedAssetImport(
    PreparedAssetImport& prepared,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Discards the innermost prepared import in its originating database.
/// @param prepared Handle for the staged import.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested database access mode.
/// @return True when discarded.
bool AbortPreparedAssetImport(
    PreparedAssetImport& prepared,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Assembles editor cooking settings for a source mount.
/// @param root Owning source mount.
/// @param meta Source import metadata.
/// @param artifactRoot Destination for committed artifacts.
/// @param stagingRoot Temporary build directory.
/// @param databasePath Imported asset database directory.
/// @param force Rebuild even when the recorded inputs match.
/// @return Cook settings for this source.
NLS::Cook::CookOptions MakeEditorCookOptions(
    const EditorAssetRoot& root,
    const NLS::Core::AssetMeta& meta,
    const std::filesystem::path& artifactRoot,
    const std::filesystem::path& stagingRoot,
    const std::filesystem::path& databasePath,
    bool force = false);

/// @brief Releases an inactive project's state, preserving retained immutable views.
/// @param roots Ordered mounts to release.
/// @param mode Requested access mode.
/// @return False when the project still has an open editing or import batch.
bool Close(std::span<const EditorAssetRoot> roots, AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Connects the preview registry that receives committed prefab snapshots.
/// @param registry Preview registry owned by the editor session.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
void SetResidentPrefabPreviewRegistry(
    std::shared_ptr<ResidentPrefabPreviewRegistry> registry,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Refreshes only the selected physical sources and retains untouched catalog entries.
/// @param absoluteAssetPaths Physical source files to refresh.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool RefreshKnownSourceAssets(
    std::span<const std::filesystem::path> absoluteAssetPaths,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Imports a source and reports progress to the supplied tracker.
/// @param assetPath Mounted source path.
/// @param progressTracker Receives progress and cancellation requests.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool ImportAsset(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Imports a source and reports progress to the supplied tracker.
/// @param assetPath Mounted source path.
/// @param progressTracker Receives progress and cancellation requests.
/// @param batchTotalAssets Number of assets in the progress batch.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool ImportAsset(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    size_t batchTotalAssets,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Rebuilds the source even when its current artifact is valid.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool ReimportAsset(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Rebuilds the source even when its current artifact is valid.
/// @param assetPath Mounted source path.
/// @param progressTracker Receives progress and cancellation requests.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool ReimportAsset(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Rebuilds the source even when its current artifact is valid.
/// @param assetPath Mounted source path.
/// @param progressTracker Receives progress and cancellation requests.
/// @param batchTotalAssets Number of assets in the progress batch.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool ReimportAsset(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    size_t batchTotalAssets,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Rebuilds the source even when its current artifact is valid.
/// @param assetPath Mounted source path.
/// @param progressTracker Receives progress and cancellation requests.
/// @param existingJob Existing progress job to continue.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool ReimportAsset(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    ImportJobId existingJob,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Forces a rebuild using the current source catalog.
/// @param assetPath Mounted source path.
/// @param progressTracker Receives progress and cancellation requests.
/// @param batchTotalAssets Number of assets in the progress batch.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool ReimportAssetFromCurrentDatabase(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    size_t batchTotalAssets,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Imports one asset using the current source catalog.
/// @param assetPath Mounted source path.
/// @param progressTracker Receives progress and cancellation requests.
/// @param batchTotalAssets Number of assets in the progress batch.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool ImportAssetFromCurrentDatabase(
    const std::string& assetPath,
    ImportProgressTracker& progressTracker,
    size_t batchTotalAssets,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Imports a group of assets in dependency order from the current catalog.
/// @param assetPaths Mounted sources to process.
/// @param progressTracker Receives progress and cancellation requests.
/// @param forceReimport Rebuild even when the recorded inputs match.
/// @param batchTotalAssets Number of assets in the progress batch.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool ImportAssetsFromCurrentDatabase(
    std::span<const std::string> assetPaths,
    ImportProgressTracker& progressTracker,
    bool forceReimport,
    size_t batchTotalAssets,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Defers publication until the outermost batch ends.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
void BeginArtifactDatabaseFlushBatch(
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Ends a publication batch and commits its pending sources when outermost.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool EndArtifactDatabaseFlushBatch(
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Defers requested imports during a group of editor changes.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
void StartAssetEditing(
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Finishes editing and imports the deferred sources.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool StopAssetEditing(AssetRoots roots = std::nullopt, AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Looks up the identity of a visible source on the selected mounts.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return The source GUID, or empty when absent.
std::string AssetPathToGUID(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Looks up the identity of a visible source on the selected mounts.
/// @param publication Immutable project view retained by the caller.
/// @param assetPath Mounted source path.
/// @return The source GUID, or empty when absent.
std::string AssetPathToGUID(const AssetDatabasePublishedState& publication, const std::string& assetPath);

/// @brief Resolves a visible source identity to its canonical editor path.
/// @param guid Source GUID string.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return The editor path, or empty for a missing or shadowed source.
std::string GUIDToAssetPath(
    const std::string& guid,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Resolves a visible source identity to its canonical editor path.
/// @param publication Immutable project view retained by the caller.
/// @param guid Source GUID string.
/// @return The editor path, or empty for a missing or shadowed source.
std::string GUIDToAssetPath(const AssetDatabasePublishedState& publication, const std::string& guid);

/// @brief Looks up the primary asset record, including sources awaiting import.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return The primary record when available.
std::optional<AssetDatabaseRecord> LoadMainAssetAtPath(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Looks up the primary asset record, including sources awaiting import.
/// @param publication Immutable project view retained by the caller.
/// @param assetPath Mounted source path.
/// @return The primary record when available.
std::optional<AssetDatabaseRecord> LoadMainAssetAtPath(
    const AssetDatabasePublishedState& publication,
    const std::string& assetPath);

/// @brief Lists the source's visible assets in manifest order.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return Visible records in manifest order.
std::vector<AssetDatabaseRecord> LoadAllAssetsAtPath(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Lists the source's visible assets in manifest order.
/// @param publication Immutable project view retained by the caller.
/// @param assetPath Mounted source path.
/// @return Visible records in manifest order.
std::vector<AssetDatabaseRecord> LoadAllAssetsAtPath(
    const AssetDatabasePublishedState& publication,
    const std::string& assetPath);

/// @brief Resolves a stored artifact to a physical file inside its owning mount.
/// @param assetPath Mounted source path.
/// @param subAssetKey Object key in the source manifest.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return A validated physical artifact path, or empty when unavailable.
std::filesystem::path ResolveArtifactPathAtPath(
    const std::string& assetPath,
    const std::string& subAssetKey,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Resolves a stored artifact to a physical file inside its owning mount.
/// @param publication Immutable project view retained by the caller.
/// @param assetPath Mounted source path.
/// @param subAssetKey Object key in the source manifest.
/// @return A validated physical artifact path, or empty when unavailable.
std::filesystem::path ResolveArtifactPathAtPath(
    const AssetDatabasePublishedState& publication,
    const std::string& assetPath,
    const std::string& subAssetKey);

/// @brief Reads and validates a prefab from its source and sub-asset key.
/// @param assetPath Mounted source path.
/// @param subAssetKey Object key in the source manifest.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return Decoded prefab when available.
std::optional<NLS::Engine::PrefabArtifact> LoadPrefabArtifactAtPath(
    const std::string& assetPath,
    const std::string& subAssetKey,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Moves a writable source and its identity metadata.
/// @param sourceAssetPath Original asset path.
/// @param destinationAssetPath Destination asset path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool MoveAsset(
    const std::string& sourceAssetPath,
    const std::string& destinationAssetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Renames a source within its existing directory.
/// @param assetPath Mounted source path.
/// @param newName New file name.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool RenameAsset(
    const std::string& assetPath,
    const std::string& newName,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Copies a source with a new identity.
/// @param sourceAssetPath Original asset path.
/// @param destinationAssetPath Destination asset path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool CopyAsset(
    const std::string& sourceAssetPath,
    const std::string& destinationAssetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Deletes a writable source with its metadata.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool DeleteAsset(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Creates an editor asset directory and its metadata.
/// @param parentFolder Mounted parent directory.
/// @param folderName Name of the new directory.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return The new folder identity, or empty on failure.
std::string CreateFolder(
    const std::string& parentFolder,
    const std::string& folderName,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Checks for a directory under the mounted asset roots.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool IsValidFolder(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Selects an unused destination under the same parent.
/// @param desiredAssetPath Preferred asset path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return An available path, or empty when the destination is invalid.
std::string GenerateUniqueAssetPath(
    const std::string& desiredAssetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Publishes an externally produced manifest for a registered source.
/// @param manifest Products and dependencies to publish.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
void AddArtifactManifest(
    NLS::Core::ArtifactManifest manifest,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Applies distance field changes if the source and import settings still match.
/// @param assetPath Mounted source path.
/// @param expectedSourceIdentity Source fingerprint at the beginning of the build.
/// @param expectedImportSettings Import settings fingerprint at the beginning of the build.
/// @param expectedDistanceFieldSettings Distance field settings used to build the payloads.
/// @param payloads Replacement artifacts.
/// @param removedSubAssets Sub-asset keys to remove.
/// @param cancellation Optional cancellation source.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return The updated manifest, or no value for stale or failed builds.
std::optional<NLS::Core::ArtifactManifest> PublishDistanceFieldArtifactPatch(
    const std::string& assetPath,
    const std::string& expectedSourceIdentity,
    const std::string& expectedImportSettings,
    const std::map<std::string, std::string>& expectedDistanceFieldSettings,
    const std::vector<NLS::Core::ArtifactPayload>& payloads,
    const std::vector<std::string>& removedSubAssets,
    const NLS::Core::IArtifactWriteCancellation* cancellation = nullptr,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Checks the recorded inputs and artifact dependencies for a source.
/// @param assetPath Mounted source path.
/// @param startupCacheValidatedArtifacts Whether startup already validated the artifact files.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool IsArtifactManifestCurrentForAssetPath(
    const std::string& assetPath,
    bool startupCacheValidatedArtifacts = false,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Checks the recorded inputs and artifact dependencies for a source.
/// @param publication Immutable project view retained by the caller.
/// @param assetPath Mounted source path.
/// @param startupCacheValidatedArtifacts Whether startup already validated the artifact files.
/// @return True when the operation succeeds.
bool IsArtifactManifestCurrentForAssetPath(
    const AssetDatabasePublishedState& publication,
    const std::string& assetPath,
    bool startupCacheValidatedArtifacts = false);

/// @brief Checks whether the owning mount is read-only.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool IsReadOnlyAssetPath(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Checks freshness as of the last publication without reading files.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool IsArtifactManifestKnownCurrentForAssetPath(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Checks freshness as of the last publication without reading files.
/// @param publication Immutable project view retained by the caller.
/// @param assetPath Mounted source path.
/// @return True when the operation succeeds.
bool IsArtifactManifestKnownCurrentForAssetPath(
    const AssetDatabasePublishedState& publication,
    const std::string& assetPath);

/// @brief Retains an immutable view of the current catalog, manifests and picker entries.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return A retained view, or null without an active project.
std::shared_ptr<const AssetDatabasePublishedState> GetPublishedState(
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Looks up a path relative to the owner's physical source root.
/// @param ownerAssetPath Canonical source owning the reference.
/// @param path Path to resolve.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return The mount-relative path for a contained source.
std::optional<std::string> TryGetRootRelativeAssetPath(
    const std::string& ownerAssetPath,
    const std::filesystem::path& path,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Looks up a path relative to the compiler's project root.
/// @param ownerAssetPath Canonical source owning the reference.
/// @param path Path to resolve.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return The compiler-relative source path for a contained source.
std::optional<std::string> TryGetCompilerRelativeAssetPath(
    const std::string& ownerAssetPath,
    const std::filesystem::path& path,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Lists dependencies visible on these mounts.
/// @param assetPath Mounted source path.
/// @param recursive Include transitive dependencies.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return Unique mounted dependency paths.
std::vector<std::string> GetDependencies(
    const std::string& assetPath,
    bool recursive,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Finds assets matching an editor filter under the requested folders.
/// @param filter Search expression.
/// @param searchInFolders Folder restrictions, or empty for all mounts.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return Matching asset paths.
std::vector<std::string> FindAssets(
    const std::string& filter,
    const std::vector<std::string>& searchInFolders,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Replaces the source's metadata labels.
/// @param assetPath Mounted source path.
/// @param labels Labels to store.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool SetLabels(
    const std::string& assetPath,
    std::vector<std::string> labels,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Reads labels assigned to a source.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return Labels on the requested source.
std::vector<std::string> GetLabels(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Enumerates the distinct labels in the current catalog.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return All distinct labels in this project.
std::vector<std::string> GetAllLabels(
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Assigns a source to an asset pack and variant.
/// @param assetPath Mounted source path.
/// @param packName Asset pack name.
/// @param packVariant Asset pack variant.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool SetAssetPackNameAndVariant(
    const std::string& assetPath,
    std::string packName,
    std::string packVariant,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Reads the source's asset pack assignment.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return The assignment, if present.
std::optional<AssetPackMetadata> GetAssetPackNameAndVariant(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Resolves a mounted file to its canonical editor path.
/// @param path Path to resolve.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return The canonical editor path when the file is mounted.
std::optional<std::string> TryGetEditorAssetPath(
    const std::filesystem::path& path,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Collects artifact inputs for all assigned asset packs.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return Sources grouped by pack and variant.
std::vector<NLS::Engine::AssetPackBuildInput> GetAssetPackBuildInputs(
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Creates an authored asset from an in-memory object.
/// @param asset Asset object or record to inspect.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool CreateAsset(
    const AssetObjectRecord& asset,
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Creates a text source and registers its identity.
/// @param contents Source text to persist.
/// @param assetPath Mounted source path.
/// @param assetId Requested source identity, or invalid to allocate one.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool CreateTextAsset(
    const std::string& contents,
    const std::string& assetPath,
    NLS::Core::AssetId assetId = {},
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Persists an additional object in a writable asset.
/// @param asset Asset object or record to inspect.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool AddObjectToAsset(
    const AssetObjectRecord& asset,
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Extracts a sub-asset into its own source file.
/// @param asset Asset object or record to inspect.
/// @param destinationAssetPath Destination asset path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool ExtractAsset(
    const AssetDatabaseRecord& asset,
    const std::string& destinationAssetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Checks whether a record belongs to the current source or one of its sub-assets.
/// @param asset Asset object or record to inspect.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool Contains(
    const AssetDatabaseRecord& asset,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Checks whether the record identifies the primary asset.
/// @param asset Asset object or record to inspect.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool IsMainAsset(
    const AssetDatabaseRecord& asset,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Checks whether the record identifies a sub-asset.
/// @param asset Asset object or record to inspect.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool IsSubAsset(
    const AssetDatabaseRecord& asset,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Checks whether the record was imported from a foreign source.
/// @param asset Asset object or record to inspect.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool IsForeignAsset(
    const AssetDatabaseRecord& asset,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Checks whether the record identifies a native serialized asset.
/// @param asset Asset object or record to inspect.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return True when the operation succeeds.
bool IsNativeAsset(
    const AssetDatabaseRecord& asset,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Locates the mount's artifact directory for integration tests.
/// @param assetPath Mounted source path.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return Physical artifact root, or empty when unmounted.
std::filesystem::path GetArtifactRootForAssetPathForTesting(
    const std::string& assetPath,
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Counts imports deferred by the editing batch.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return Number of queued imports.
size_t GetQueuedImportCount(
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Counts completed imports in this project.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return Number of successful imports.
size_t GetCompletedImportCount(
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);

/// @brief Copies the selected project's diagnostics for safe iteration.
/// @param roots Ordered mounts, or omit for the current project.
/// @param mode Requested access mode.
/// @return A copy of the latest diagnostics.
NLS::Core::AssetDiagnostics GetDiagnostics(
    AssetRoots roots = std::nullopt,
    AssetDatabaseAccessMode mode = AssetDatabaseAccessMode::Editor);
} // namespace AssetDatabase

#if defined(NLS_ENABLE_TEST_HOOKS)
void ResetAssetDatabaseFullSourceRefreshCountForTesting();
size_t GetAssetDatabaseFullSourceRefreshCountForTesting();
void ResetAssetDatabaseLastKnownSourceRefreshAssetCountForTesting();
size_t GetAssetDatabaseLastKnownSourceRefreshAssetCountForTesting();
void ResetAssetDatabasePersistedManifestLoadCountForTesting();
size_t GetAssetDatabasePersistedManifestLoadCountForTesting();
void ResetAssetDatabaseArtifactManifestCurrentCheckCountForTesting();
size_t GetAssetDatabaseArtifactManifestCurrentCheckCountForTesting();
void ResetAssetDatabaseSourceFileContentHashReadCountForTesting();
size_t GetAssetDatabaseSourceFileContentHashReadCountForTesting();
void ResetAssetDatabasePrefabArtifactLoadCountForTesting();
size_t GetAssetDatabasePrefabArtifactLoadCountForTesting();
#endif
} // namespace NLS::Editor
