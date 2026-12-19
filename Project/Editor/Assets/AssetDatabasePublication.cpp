#include "Assets/AssetDatabaseInternal.h"
#include "Assets/AssetDatabase.h"
#include "Assets/ArtifactDatabasePatch.h"
#include "Assets/AssetPipelineVersions.h"
#include "Core/Filesystem/FileSystemQuery.h"

#include <algorithm>
#include <mutex>

namespace NLS::Editor
{
NLS::Core::ArtifactWriteResult WriteTransientArtifacts(
    const std::filesystem::path& projectRoot, const NLS::Core::ArtifactWriteRequest& request)
{
    const auto artifactRoot = std::filesystem::absolute(projectRoot / "Library" / "Artifacts").lexically_normal();
    const auto stagingRoot = std::filesystem::absolute(projectRoot / "Library" / "Staging" / ("transient-" + NLS::Guid::New().ToString())).lexically_normal();
    std::lock_guard publishLock(NLS::Core::ArtifactDatabasePathMutex(artifactRoot));
    return NLS::Core::ArtifactWriter(stagingRoot, artifactRoot).WriteAndCommit(request, nullptr);
}

NLS::Cook::CookOptions AssetDatabase::MakeEditorCookOptions(
    const EditorAssetRoot& root,
    const NLS::Core::AssetMeta& meta,
    const std::filesystem::path& artifactRoot,
    const std::filesystem::path& stagingRoot,
    const std::filesystem::path& databasePath,
    const bool force)
{
    NLS::Cook::CookOptions options;
    options.projectRoot = root.path.parent_path();
    options.assetsRoot = root.path;
    if (root.readOnly && root.identityNamespace.starts_with("nullus-engine-asset:") && !root.libraryPath.empty())
    {
        options.projectRoot = root.libraryPath.parent_path();
        options.assetsRoot = options.projectRoot / "Assets";
    }
    options.artifactRoot = artifactRoot;
    options.stagingRoot = stagingRoot;
    options.artifactDatabasePath = databasePath;
    options.force = force;
    options.target.artifactPlatform = NLS::Core::ResolveArtifactTargetPlatform(meta.assetType);
#if defined(__APPLE__)
    options.target.platform = "macos";
#elif !defined(_WIN32)
    options.target.platform = "linux";
#endif
#if defined(_M_ARM64) || defined(__aarch64__)
    options.target.architecture = "arm64";
#endif
    options.target.graphicsBackend = "editor";
    options.target.shaderTarget = "editor";
    return options;
}

std::filesystem::path EditorArtifactStagingRoot(const EditorAssetRoot& root, Core::AssetId id)
{
    // Leave room for the content hash under the Windows path length limit.
    auto key = id.ToString();
    key.erase(std::remove(key.begin(), key.end(), '-'), key.end());
    return GetEditorAssetRootLibraryPath(root) / "ArtifactStaging" / key.substr(0, 16);
}

std::optional<Core::AssetDiagnostic> CommitEditorArtifactBatch(
    const std::vector<EditorAssetRoot>& roots,
    const std::filesystem::path& path,
    std::span<const Core::AssetImportManager::Publication> sources,
    const std::pair<uint64_t, std::string>* expectedRevision,
    const std::function<bool()>& cancelled)
{
    using Status = NLS::Core::ArtifactDatabaseSaveStatus;
    std::unique_lock databaseLock(NLS::Core::ArtifactDatabasePathMutex(path));
    NLS::Core::ImportedAssetDB database;
    auto status = Status::Succeeded;
    std::string error;
    if (NLS::Core::FilesystemQuery::Exists(path / "data.mdb").value && !database.Load(path))
    {
        status = Status::StorageError;
        error = database.GetLastError();
    }
    else if (expectedRevision && database.SnapshotRevision() != *expectedRevision)
    {
        status = Status::Conflict;
        error = "ArtifactDB changed during the batch.";
    }

    std::vector<NLS::Core::ArtifactManifest> writes;
    for (const auto& input : sources)
    {
        if (input.write)
        {
            database.UpsertManifest(input.manifest, input.manifest.sourcePath, NLS::Core::ArtifactRecordStatus::UpToDate);
            writes.push_back(input.manifest);
            for (const auto& generated : input.generated)
            {
                database.UpsertManifest(generated, generated.sourcePath, NLS::Core::ArtifactRecordStatus::UpToDate);
                writes.push_back(generated);
            }
        }
    }
    const auto validate = [&](std::string& reason)
    {
        if (cancelled && cancelled())
        {
            reason = "Asset import was cancelled before ArtifactDB commit.";
            return false;
        }
        for (const auto& input : sources)
        {
            const auto* root = FindEditorAssetRootForAbsolutePath(roots, input.source);
            const auto meta = input.outcome.metaIsFile ? NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(input.source)) :
                                                         std::optional<NLS::Core::AssetMeta>(input.outcome.inputMeta);
            if (!root || !meta || (!input.outcome.metaIsFile && !root->readOnly))
            {
                reason = "Asset source or metadata is unavailable before ArtifactDB commit: " + input.source.generic_string();
                return false;
            }
            auto options = input.validationOptions ? *input.validationOptions :
                                                     AssetDatabase::MakeEditorCookOptions(*root, *meta, GetEditorAssetRootLibraryPath(*root) / "Artifacts", EditorArtifactStagingRoot(*root, meta->id), path);
            if (!input.validationOptions)
                options.target.artifactPlatform = input.manifest.targetPlatform;
            if (options.target.artifactPlatform != input.manifest.targetPlatform || !NLS::Cook::AssetCompiler::ValidatePublicationInputs(options, input.source, input.outcome, database, reason))
                return false;
        }
        return true;
    };
    if (status == Status::Succeeded)
    {
        if (!writes.empty())
        {
            if (!database.SaveSourcesIfUnchanged(path, writes, validate))
            {
                status = database.GetLastSaveStatus();
                error = database.GetLastError();
            }
        }
        else if (!validate(error))
            status = Status::ValidationFailed;
        else if (!database.IsSnapshotCurrent(path))
        {
            status = Status::Conflict;
            error = "ArtifactDB changed during input validation.";
        }
    }
    databaseLock.unlock();
    if (status != Status::Succeeded)
    {
        const auto code = cancelled && cancelled()           ? "assetdatabase-import-cancelled" :
                          status == Status::Conflict         ? "assetdatabase-artifactdb-conflict" :
                          status == Status::ValidationFailed ? "assetdatabase-import-stale" :
                                                               "assetdatabase-artifactdb-save-failed";
        return Core::AssetDiagnostic{Core::AssetDiagnosticSeverity::Error, code, {}, path, "ArtifactDB could not be saved. " + error};
    }
    return std::nullopt;
}
} // namespace NLS::Editor
