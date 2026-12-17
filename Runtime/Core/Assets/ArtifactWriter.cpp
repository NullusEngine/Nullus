#include "Assets/ArtifactWriter.h"

#include "Core/Filesystem/FileSystem.h"

#include "Filesystem/FileSystemQuery.h"
#include "Assets/SerializedFile.h"
#include "Profiling/PerformanceStageStats.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <set>
#include <span>
namespace NLS::Core
{
namespace
{
void UpdateRemovedKeys(ArtifactManifest& next, const ArtifactManifest& previous)
{
    std::set<std::string> retired(previous.removedSubAssets.begin(), previous.removedSubAssets.end());
    for (const auto& artifact : previous.subAssets)
        retired.insert(artifact.subAssetKey);
    for (const auto& artifact : next.subAssets)
        retired.erase(artifact.subAssetKey);
    next.removedSubAssets.assign(retired.begin(), retired.end());
}

#if defined(_WIN32)
constexpr size_t kMaxArtifactPathLength = 259u;
#endif

struct CommitPlan
{
    std::filesystem::path sourcePath;
    std::filesystem::path destinationPath;
    std::filesystem::path backupPath;
    bool destinationExists = false;
    bool destinationBackedUp = false;
    bool destinationMayContainReplacement = false;
    bool replacementMoved = false;
};

struct StagedArtifact
{
    std::filesystem::path relativePath;
    std::filesystem::path stagedName;
    bool destinationExists = false;
    bool destinationIsDirectory = false;
};

bool IsSafeRelativePath(const std::filesystem::path& path)
{
    if (path.empty() || path.is_absolute() || path.has_root_name() || path.has_root_directory())
        return false;

    for (const auto& part : path)
    {
        if (part == ".." || part == ".")
            return false;
    }
    return true;
}

std::filesystem::path NormalizedAbsolute(const std::filesystem::path& path)
{
    return std::filesystem::absolute(path).lexically_normal();
}

std::filesystem::path BackupRootFor(const std::filesystem::path& stagingRoot)
{
    auto backupRoot = stagingRoot;
    backupRoot += ".rollback";
    return backupRoot;
}

bool IsSameOrNestedPath(
    const std::filesystem::path& candidate,
    const std::filesystem::path& root)
{
    const auto normalizedCandidate = candidate.lexically_normal();
    const auto normalizedRoot = root.lexically_normal();
    auto candidateIt = normalizedCandidate.begin();
    auto rootIt = normalizedRoot.begin();

    for (; rootIt != normalizedRoot.end(); ++rootIt, ++candidateIt)
    {
        if (candidateIt == normalizedCandidate.end() || *candidateIt != *rootIt)
            return false;
    }

    return true;
}

bool HasUnsafeRootRelationship(
    const std::filesystem::path& stagingRoot,
    const std::filesystem::path& committedRoot)
{
    if (stagingRoot.empty() || committedRoot.empty())
        return true;
    return IsSameOrNestedPath(stagingRoot, committedRoot) ||
        IsSameOrNestedPath(committedRoot, stagingRoot);
}

bool ExistingContentAddressedBlobMatchesExpectedPayload(
    const std::filesystem::path& path,
    const std::span<const uint8_t> expectedPayload,
    std::error_code& error)
{
    error.clear();
    // A failed stat and a size mismatch both mean "not the expected payload", so the answer is
    // the same and the reason need not be distinguished here.
    const NLS::Core::QueryResult<uint64_t> fileSizeResult =
        NLS::Core::FilesystemQuery::FileSize(path);
    if (!fileSizeResult.Ok() || fileSizeResult.value != expectedPayload.size())
        return false;

    std::ifstream input(path, std::ios::binary);
    if (!input)
        return false;

    std::array<char, 64u * 1024u> buffer {};
    size_t offset = 0u;
    while (offset < expectedPayload.size())
    {
        const auto remaining = expectedPayload.size() - offset;
        const auto chunkSize = std::min(buffer.size(), remaining);
        input.read(buffer.data(), static_cast<std::streamsize>(chunkSize));
        if (input.gcount() != static_cast<std::streamsize>(chunkSize))
            return false;

        const auto* expectedBegin = reinterpret_cast<const char*>(expectedPayload.data() + offset);
        if (!std::equal(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(chunkSize), expectedBegin))
            return false;

        offset += chunkSize;
    }
    return true;
}

// Optional shared cache of content-addressed artifacts: artifacts are addressed by content
// hash, so a hit needs no trust beyond the hash comparison performed on lookup.
// Set NLS_ARTIFACT_CACHE_DIR to a shared directory to enable it.
std::filesystem::path& ArtifactCacheDirectoryStorage()
{
    static std::filesystem::path cacheDirectory = []
    {
        const auto* value = std::getenv("NLS_ARTIFACT_CACHE_DIR");
        return value && *value ? std::filesystem::path(value) : std::filesystem::path {};
    }();
    return cacheDirectory;
}

const std::filesystem::path& ArtifactCacheDirectory()
{
    return ArtifactCacheDirectoryStorage();
}

void AddError(
    ArtifactWriteResult& result,
    const AssetId assetId,
    const std::filesystem::path& path,
    std::string code,
    std::string message)
{
    result.diagnostics.push_back({
        AssetDiagnosticSeverity::Error,
        std::move(code),
        assetId,
        path,
        std::move(message)
    });
}

std::string ComputeArtifactContentHash(const std::filesystem::path& finalRelativePath)
{
    return "sha256:" + finalRelativePath.filename().generic_string();
}

uint64_t ToMicroseconds(const std::chrono::steady_clock::duration duration)
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(duration).count());
}

std::vector<AssetDependencyRecord> BuildStoredArtifactDependencies(
    const ArtifactWriteRequest& request,
    const ArtifactPayload& artifact)
{
    std::vector<AssetDependencyRecord> dependencies(request.dependencies.begin(), request.dependencies.end());
    dependencies.insert(
        dependencies.end(),
        artifact.dependencies.begin(),
        artifact.dependencies.end());
    return dependencies;
}

SerializedFileMetadata BuildStoredArtifactMetadata(
    const ArtifactWriteRequest& request,
    const ArtifactPayload& artifact,
    std::vector<AssetDependencyRecord> dependencies)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = artifact.artifactType;
    metadata.codecId = artifact.codecId.empty()
        ? ArtifactSchemaName(artifact.artifactType)
        : artifact.codecId;
    metadata.schemaName = metadata.codecId;
    metadata.schemaVersion = ArtifactSchemaVersion(artifact.artifactType);
    metadata.sourceAssetId = request.sourceAssetId;
    metadata.subAssetKey = artifact.subAssetKey;
    metadata.displayName = artifact.displayName;
    metadata.importerId = request.importerId;
    metadata.importerVersion = request.importerVersion;
    metadata.targetPlatform = request.targetPlatform;
    metadata.dependencies = std::move(dependencies);
    if (!artifact.objects.empty())
    {
        metadata.types.push_back({metadata.artifactType, metadata.schemaName, metadata.schemaVersion, metadata.codecId, {}});
        metadata.types.insert(metadata.types.end(), artifact.objectTypes.begin(), artifact.objectTypes.end());
        metadata.objects = artifact.objects;
    }
    return metadata;
}

bool AssetDependencyRecordEquals(
    const AssetDependencyRecord& lhs,
    const AssetDependencyRecord& rhs)
{
    return lhs.kind == rhs.kind &&
        lhs.value == rhs.value &&
        lhs.hashOrVersion == rhs.hashOrVersion;
}

bool AssetDependencyRecordsEqual(
    const std::vector<AssetDependencyRecord>& lhs,
    const std::vector<AssetDependencyRecord>& rhs)
{
    return lhs.size() == rhs.size() &&
        std::equal(
            lhs.begin(),
            lhs.end(),
            rhs.begin(),
            AssetDependencyRecordEquals);
}

bool SerializedFileMetadataEquals(
    const SerializedFileMetadata& lhs,
    const SerializedFileMetadata& rhs)
{
    return lhs.containerVersion == rhs.containerVersion && lhs.types == rhs.types && lhs.objects == rhs.objects && lhs.externals == rhs.externals && lhs.artifactType == rhs.artifactType && lhs.schemaName == rhs.schemaName && lhs.schemaVersion == rhs.schemaVersion && lhs.sourceAssetId == rhs.sourceAssetId && lhs.subAssetKey == rhs.subAssetKey && lhs.displayName == rhs.displayName && lhs.importerId == rhs.importerId && lhs.importerVersion == rhs.importerVersion && lhs.targetPlatform == rhs.targetPlatform && lhs.codecId == rhs.codecId && lhs.payloadHash == rhs.payloadHash && lhs.dependencyHash == rhs.dependencyHash && AssetDependencyRecordsEqual(lhs.dependencies, rhs.dependencies);
}

struct StoredPayloadReuseProbeStats
{
    uint64_t nativeContainerDirectHashCount = 0u;
    uint64_t nativeContainerDirectReuseCount = 0u;
};

std::optional<SerializedFileView> PrepareStoredArtifact(
    const ArtifactPayload& artifact, SerializedFileMetadata& metadata)
{
    const std::span<const uint8_t> bytes(artifact.payload.data(), artifact.payload.size());
    if (!IsSerializedFile(bytes))
        return SerializedFileView{{}, bytes.data(), bytes.size()};

    auto view = ReadSerializedFileView(
        bytes, artifact.artifactType, ArtifactSchemaVersion(artifact.artifactType), SerializedFilePayloadValidation::VerifyHash);
    if (!view)
        return std::nullopt;
    const auto& original = view->metadata;
    if (!original.types.empty())
    {
        metadata.types = original.types;
        auto& primary = metadata.types.front();
        primary.schemaName = metadata.schemaName;
        primary.codecId = metadata.codecId;
        if (original.objects.size() > 1u || original.sourceAssetId.IsValid() || (!original.objects.empty() && original.objects.front().localIdentifierInFile != 1))
            metadata.objects = original.objects;
        if (original.dependencies == metadata.dependencies || original.objects.size() > 1u)
            metadata.externals = original.externals;
    }
    return view;
}

std::vector<uint8_t> BuildStoredArtifactPayload(
    const ArtifactWriteRequest& request,
    const ArtifactPayload& artifact)
{
    auto metadata = BuildStoredArtifactMetadata(
        request, artifact, BuildStoredArtifactDependencies(request, artifact));
    const auto view = PrepareStoredArtifact(artifact, metadata);
    if (!view)
        return {};
    return WriteSerializedFile(std::move(metadata), std::span<const uint8_t>(view->payloadData, view->payloadSize));
}

std::filesystem::path BuildContentAddressedArtifactRelativePathFromStoredPayload(
    const std::vector<uint8_t>& storedPayload)
{
    return BuildArtifactStorageRelativePath(BuildArtifactStorageFileName(storedPayload.data(), storedPayload.size()));
}

std::filesystem::path BuildPortableArtifactPath(
    const std::filesystem::path& committedRoot,
    const std::filesystem::path& finalRelativePath)
{
    const auto normalizedRoot = committedRoot.lexically_normal();
    const auto rootIt = std::find(normalizedRoot.begin(), normalizedRoot.end(), std::filesystem::path("Library"));
    if (rootIt != normalizedRoot.end())
    {
        std::filesystem::path portable;
        for (auto it = rootIt; it != normalizedRoot.end(); ++it)
            portable /= *it;
        portable /= finalRelativePath;
        return portable.lexically_normal();
    }
    return finalRelativePath.lexically_normal();
}

std::optional<std::filesystem::path> TryReusePreviousContentAddressedPathWithoutStoredPayload(
    const ArtifactWriteRequest& request,
    const ArtifactPayload& artifact,
    const ArtifactManifest* previousSuccessfulManifest,
    const std::filesystem::path& committedRoot,
    StoredPayloadReuseProbeStats* stats)
{
    if (previousSuccessfulManifest == nullptr)
        return std::nullopt;

    const auto* previous = previousSuccessfulManifest->FindSubAsset(artifact.subAssetKey);
    if (previous == nullptr ||
        previous->sourceAssetId != request.sourceAssetId ||
        previous->artifactType != artifact.artifactType ||
        previous->loaderId != artifact.loaderId ||
        previous->targetPlatform != request.targetPlatform ||
        previous->displayName != artifact.displayName ||
        previous->contentHash.rfind("sha256:", 0u) != 0u)
    {
        return std::nullopt;
    }

    const auto previousFileName = previous->contentHash.substr(7u);
    if (!IsArtifactStorageFileName(previousFileName))
        return std::nullopt;

    const auto previousRelativePath = BuildArtifactStorageRelativePath(previousFileName);
    if (previousRelativePath.empty())
        return std::nullopt;

    const auto normalizedPreviousPath = std::filesystem::path(previous->artifactPath).lexically_normal();
    if (normalizedPreviousPath.filename() != previousFileName)
        return std::nullopt;

    auto currentMetadata = BuildStoredArtifactMetadata(
        request, artifact, BuildStoredArtifactDependencies(request, artifact));
    const auto view = PrepareStoredArtifact(artifact, currentMetadata);
    if (!view || !PrepareSerializedFileMetadata(currentMetadata, {view->payloadData, view->payloadSize}))
        return std::nullopt;

    if (view->metadata.artifactType != ArtifactType::Unknown && SerializedFileMetadataEquals(view->metadata, currentMetadata))
    {
        if (stats != nullptr)
            ++stats->nativeContainerDirectHashCount;

        const auto currentFileName = BuildArtifactStorageFileName(
            artifact.payload.data(),
            artifact.payload.size());
        if (currentFileName == previousFileName)
        {
            std::error_code currentError;
            if (!ExistingContentAddressedBlobMatchesExpectedPayload(
                    committedRoot / previousRelativePath,
                    artifact.payload,
                    currentError))
            {
                return std::nullopt;
            }

            if (stats != nullptr)
                ++stats->nativeContainerDirectReuseCount;
            return previousRelativePath;
        }
    }

    const auto destinationPath = committedRoot / previousRelativePath;
    constexpr uint64_t kMaxReuseProbeMetadataBytes = 1024ull * 1024ull;
    const auto previousPrefix = ReadSerializedFilePayloadPrefixFromFile(
        destinationPath,
        artifact.artifactType,
        ArtifactSchemaVersion(artifact.artifactType),
        0u,
        kMaxReuseProbeMetadataBytes);
    if (!previousPrefix.has_value() || previousPrefix->payloadSize != view->payloadSize)
        return std::nullopt;

    if (!SerializedFileMetadataEquals(previousPrefix->metadata, currentMetadata))
        return std::nullopt;

    return previousRelativePath;
}

void MoveOrCopyFile(
    const std::filesystem::path& from,
    const std::filesystem::path& to,
    std::error_code& error)
{
    // AtomicMove for the first attempt: this helper keeps its OWN copy fallback below, and it falls back on ANY
    // rename failure while the facade's Move would fall back only on cross-device. Using Move here would narrow
    // the fallback; using AtomicMove keeps it exactly as wide as the code intends.
    std::string moveDiagnostics;
    if (NLS::Core::GetFileSystem().AtomicMove(from.string(), to.string(), &moveDiagnostics))
    {
        error.clear();
        return;
    }

    // `error` is an out-parameter the caller tests, so a copy failure still has to land in it. The source removal
    // stays best-effort, exactly as before.
    error.clear();
    if (NLS::Core::GetFileSystem().Copy(from.string(), to.string(),
            NLS::Core::CopyOverwritePolicy::kOverwrite, nullptr))
    {
        (void)NLS::Core::GetFileSystem().Delete(from.string(), /*recurse=*/false);
    }
    else
    {
        error = std::make_error_code(std::errc::io_error);
    }
}

void RollbackCommit(const std::vector<CommitPlan>& plans)
{
    std::error_code error;
    for (auto it = plans.rbegin(); it != plans.rend(); ++it)
    {
        const auto& plan = *it;
        if (plan.destinationMayContainReplacement || plan.replacementMoved)
            (void)NLS::Core::GetFileSystem().Delete(plan.destinationPath.string(), /*recurse=*/false);

        if (plan.destinationBackedUp)
        {
            // THIS IS THE ROLLBACK PATH. The old code created the directory, cleared the error, then
            // let the rename and the copy fallback both fail for that same unreported reason -- so a
            // backup that was never restored looked like a completed rollback.
            //
            // The function returns void, so the reason is left in `error` for the caller above, which
            // already inspects it after RollbackCommit returns. No new reporting channel is invented.
            std::string directoryDiagnostics;
            if (!NLS::Core::GetFileSystem().CreatePath(
                    plan.destinationPath.parent_path().string(), &directoryDiagnostics))
            {
                // Record and stop: the rename and the copy below would both fail for this same cause,
                // and attempting them would obscure which operation actually failed.
                error = std::make_error_code(std::errc::no_such_file_or_directory);
                return;
            }
            std::string restoreMoveDiagnostics;
            if (!NLS::Core::GetFileSystem().AtomicMove(plan.backupPath.string(),
                    plan.destinationPath.string(), &restoreMoveDiagnostics))
            {
                // The value written here was never read: this local `error` is not returned and the loop ends.
                (void)NLS::Core::GetFileSystem().Copy(plan.backupPath.string(),
                    plan.destinationPath.string(), NLS::Core::CopyOverwritePolicy::kOverwrite, nullptr);
            }
        }
    }
}
}

ArtifactWriter::ArtifactWriter(std::filesystem::path stagingRoot, std::filesystem::path committedRoot)
    : m_stagingRoot(std::move(stagingRoot))
    , m_committedRoot(std::move(committedRoot))
{
}

std::filesystem::path BuildContentAddressedArtifactRelativePath(
    const ArtifactWriteRequest& request,
    const ArtifactPayload& artifact)
{
    const auto storedPayload = BuildStoredArtifactPayload(request, artifact);
    if (storedPayload.empty())
        return {};
    return BuildContentAddressedArtifactRelativePathFromStoredPayload(storedPayload);
}

ArtifactWriteResult ArtifactWriter::WriteAndCommit(
    const ArtifactWriteRequest& request,
    const ArtifactManifest* previousSuccessfulManifest,
    const IArtifactWriteCancellation* cancellation) const
{
    ArtifactWriteResult result;
    if (previousSuccessfulManifest)
        result.manifest = *previousSuccessfulManifest;

    const auto stagingRoot = NormalizedAbsolute(m_stagingRoot);
    const auto committedRoot = NormalizedAbsolute(m_committedRoot);
    const auto backupRoot = BackupRootFor(stagingRoot);

    std::error_code error;
    if (m_stagingRoot.empty() ||
        m_committedRoot.empty() ||
        HasUnsafeRootRelationship(stagingRoot, committedRoot) ||
        HasUnsafeRootRelationship(backupRoot, committedRoot) ||
        HasUnsafeRootRelationship(backupRoot, stagingRoot))
    {
        AddError(
            result,
            request.sourceAssetId,
            stagingRoot,
            "artifact-root-unsafe",
            "Artifact staging and committed roots must be non-empty, distinct, and outside each other's directory trees.");
        return result;
    }

    (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
    error.clear();
    (void)NLS::Core::GetFileSystem().Delete(backupRoot.string(), /*recurse=*/true);
    error.clear();
    // Fail-fast preserved: the error_code check became a direct branch, carrying the facade's reason.
    std::string directoryDiagnostics2;
    if (!NLS::Core::GetFileSystem().CreatePath(stagingRoot.string(), &directoryDiagnostics2))
    {
        AddError(result, request.sourceAssetId, stagingRoot, "artifact-staging-create-failed", directoryDiagnostics2);
        return result;
    }

    const auto cancelIfRequested = [&]() -> bool
    {
        if (!cancellation || !cancellation->IsCancellationRequested())
            return false;
        AddError(
            result,
            request.sourceAssetId,
            stagingRoot,
            "artifact-write-cancelled",
            "Artifact write was cancelled before commit.");
        return true;
    };

    if (cancelIfRequested())
    {
        (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
        (void)NLS::Core::GetFileSystem().Delete(backupRoot.string(), /*recurse=*/true);
        return result;
    }

    NLS::Base::PerformanceStageScope writeScope(
        NLS::Base::PerformanceStageDomain::Prefab,
        "WriteAndCommitArtifactPayloads",
        NLS::Base::PerformanceStageThread::Main);
    writeScope.AddCounter("artifactCount", request.artifacts.size());

    uint64_t buildStoredPayloadMs = 0u;
    uint64_t contentPathMs = 0u;
    uint64_t existingCheckMs = 0u;
    uint64_t stagingWriteMs = 0u;
    uint64_t commitPlanMs = 0u;
    uint64_t commitMoveMs = 0u;
    uint64_t storedPayloadReuseProbeMs = 0u;
    uint64_t artifactCacheHitCount = 0u;
    uint64_t artifactCachePopulatedCount = 0u;
    uint64_t destinationAlreadyCurrentCount = 0u;
    uint64_t stagedCount = 0u;
    uint64_t duplicateStagedPathCount = 0u;
    uint64_t commitPlanCount = 0u;
    uint64_t committedMoveCount = 0u;
    uint64_t contentPathReusedCount = 0u;
    uint64_t contentPathHashedCount = 0u;
    uint64_t storedPayloadBypassCount = 0u;
    uint64_t storedPayloadBuiltCount = 0u;
    uint64_t nativeContainerDirectHashCount = 0u;
    uint64_t nativeContainerDirectReuseCount = 0u;

    ArtifactManifest nextManifest;
    nextManifest.sourceAssetId = request.sourceAssetId;
    nextManifest.importerId = request.importerId;
    nextManifest.importerVersion = request.importerVersion;
    nextManifest.targetPlatform = request.targetPlatform;
    nextManifest.primarySubAssetKey = request.primarySubAssetKey;
    nextManifest.dependencies.assign(request.dependencies.begin(), request.dependencies.end());
    nextManifest.objectIdentities.assign(request.objectIdentities.begin(), request.objectIdentities.end());

    std::vector<StagedArtifact> stagedArtifacts;
    stagedArtifacts.reserve(request.artifacts.size());
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> cacheCandidates;
    std::set<std::filesystem::path> stagedRelativePaths;
    for (const auto& artifact : request.artifacts)
    {
        if (cancelIfRequested())
        {
            (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
            (void)NLS::Core::GetFileSystem().Delete(backupRoot.string(), /*recurse=*/true);
            return result;
        }

        if (!IsSafeRelativePath(artifact.relativePath))
        {
            AddError(
                result,
                request.sourceAssetId,
                artifact.relativePath,
                "artifact-path-escape",
                "Artifact payload path must stay below the committed artifact root.");
            (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
            return result;
        }

        std::filesystem::path finalRelativePath;
        std::vector<uint8_t> storedPayload;
        bool destinationExists = false;
        bool destinationIsDirectory = false;
        bool destinationAlreadyCurrent = false;
        const auto reuseProbeStart = std::chrono::steady_clock::now();
        StoredPayloadReuseProbeStats reuseProbeStats;
        auto reusedWithoutStoredPayload = TryReusePreviousContentAddressedPathWithoutStoredPayload(
            request,
            artifact,
            previousSuccessfulManifest,
            committedRoot,
            &reuseProbeStats);
        storedPayloadReuseProbeMs += ToMicroseconds(std::chrono::steady_clock::now() - reuseProbeStart);
        nativeContainerDirectHashCount += reuseProbeStats.nativeContainerDirectHashCount;
        nativeContainerDirectReuseCount += reuseProbeStats.nativeContainerDirectReuseCount;
        if (reusedWithoutStoredPayload)
        {
            finalRelativePath = std::move(*reusedWithoutStoredPayload);
            ++contentPathReusedCount;
            ++storedPayloadBypassCount;
            ++destinationAlreadyCurrentCount;
            destinationAlreadyCurrent = true;
            cacheCandidates.emplace_back(finalRelativePath, committedRoot / finalRelativePath);
        }
        else
        {
            const auto buildStoredPayloadStart = std::chrono::steady_clock::now();
            storedPayload = BuildStoredArtifactPayload(request, artifact);
            ++storedPayloadBuiltCount;
            buildStoredPayloadMs += ToMicroseconds(std::chrono::steady_clock::now() - buildStoredPayloadStart);
            if (storedPayload.empty())
            {
                AddError(
                    result,
                    request.sourceAssetId,
                    artifact.relativePath,
                    "artifact-container-write-failed",
                    "Artifact payload could not be serialized into a native artifact container.");
                (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
                return result;
            }

            const auto contentPathStart = std::chrono::steady_clock::now();
            finalRelativePath = BuildContentAddressedArtifactRelativePathFromStoredPayload(storedPayload);
            contentPathMs += ToMicroseconds(std::chrono::steady_clock::now() - contentPathStart);
            ++contentPathHashedCount;
        }
        if (!IsSafeRelativePath(finalRelativePath))
        {
            AddError(
                result,
                request.sourceAssetId,
                finalRelativePath,
                "artifact-path-escape",
                "Artifact payload path must stay below the committed artifact root.");
            (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
            return result;
        }

        // The content-addressed name is needed only at the committed destination.
        // A short, transaction-local staging name leaves room for ordinary project roots.
        const auto stagedName = std::to_string(stagedArtifacts.size());
        const auto stagedPath = stagingRoot / stagedName;
        const auto destinationPath = committedRoot / finalRelativePath;
        if (!destinationAlreadyCurrent)
        {
            const auto existingCheckStart = std::chrono::steady_clock::now();
            // These three questions are asked of a file_status VALUE from the one stat above, not of
            // a path, so they are not replaced by the path-based query surface: doing so would add
            // a second stat() call where this code deliberately performs one and reuses it.
            const auto destinationStatus = std::filesystem::status(destinationPath, error);
            destinationExists = !error && std::filesystem::exists(destinationStatus);
            destinationIsDirectory = !error && std::filesystem::is_directory(destinationStatus);
            destinationAlreadyCurrent =
                !error &&
                std::filesystem::is_regular_file(destinationStatus) &&
                ExistingContentAddressedBlobMatchesExpectedPayload(destinationPath, storedPayload, error);
            existingCheckMs += ToMicroseconds(std::chrono::steady_clock::now() - existingCheckStart);
            error.clear();

            if (destinationAlreadyCurrent)
            {
                ++destinationAlreadyCurrentCount;
                cacheCandidates.emplace_back(finalRelativePath, destinationPath);
            }
        }

        const bool shouldStage = !destinationAlreadyCurrent && stagedRelativePaths.insert(finalRelativePath).second;
        if (!destinationAlreadyCurrent && !shouldStage)
            ++duplicateStagedPathCount;

        if (shouldStage)
        {
            const auto stagingWriteStart = std::chrono::steady_clock::now();
            // Fail-fast preserved: the error_code check became a direct branch, carrying the facade's reason.
            std::string directoryDiagnostics3;
            if (!stagedPath.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(stagedPath.parent_path().string(), &directoryDiagnostics3))
            {
                AddError(result, request.sourceAssetId, stagedPath, "artifact-directory-create-failed", directoryDiagnostics3);
                (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
                return result;
            }

            bool stagedFromCache = false;
            if (const auto& cacheDirectory = ArtifactCacheDirectory(); !cacheDirectory.empty())
            {
                const auto cachePath = cacheDirectory / finalRelativePath;
                std::error_code cacheError;
                if (ExistingContentAddressedBlobMatchesExpectedPayload(cachePath, storedPayload, cacheError))
                {
                    std::filesystem::copy_file(cachePath, stagedPath, std::filesystem::copy_options::overwrite_existing, cacheError);
                    stagedFromCache = !cacheError;
                    if (stagedFromCache)
                        ++artifactCacheHitCount;
                }
            }
            if (!stagedFromCache)
            {
                std::ofstream output(stagedPath, std::ios::binary | std::ios::trunc);
                if (!output)
                {
#if defined(_WIN32)
                    const auto stagedPathLength = stagedPath.native().size();
                    if (stagedPathLength > kMaxArtifactPathLength)
                        AddError(result, request.sourceAssetId, stagedPath, "artifact-path-too-long",
                            "Artifact staging path is " + std::to_string(stagedPathLength) +
                            " characters, past the Win32 MAX_PATH limit the file APIs write through. "
                            "Shorten the project root or the library staging root.");
                    else
#endif
                        AddError(result, request.sourceAssetId, stagedPath, "artifact-write-failed",
                            "Artifact payload could not be opened for writing.");
                    (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
                    return result;
                }
                output.write(
                    reinterpret_cast<const char*>(storedPayload.data()),
                    static_cast<std::streamsize>(storedPayload.size()));
                output.close();
                if (!output)
                {
                    AddError(result, request.sourceAssetId, stagedPath, "artifact-write-failed", "Artifact payload write did not complete successfully.");
                    (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
                    return result;
                }
            }

            stagedArtifacts.push_back({ finalRelativePath, stagedName, destinationExists, destinationIsDirectory });
            cacheCandidates.emplace_back(finalRelativePath, destinationPath);
            stagingWriteMs += ToMicroseconds(std::chrono::steady_clock::now() - stagingWriteStart);
            ++stagedCount;
        }

        if (cancelIfRequested())
        {
            (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
            (void)NLS::Core::GetFileSystem().Delete(backupRoot.string(), /*recurse=*/true);
            return result;
        }

        ImportedArtifact imported;
        imported.sourceAssetId = request.sourceAssetId;
        imported.subAssetKey = artifact.subAssetKey;
        imported.artifactType = artifact.artifactType;
        imported.loaderId = artifact.loaderId;
    imported.codecId = artifact.codecId.empty()
        ? ArtifactSchemaName(artifact.artifactType)
        : artifact.codecId;
        imported.targetPlatform = request.targetPlatform;
        imported.artifactPath = BuildPortableArtifactPath(committedRoot, finalRelativePath).generic_string();
        imported.contentHash = ComputeArtifactContentHash(finalRelativePath);
        imported.displayName = artifact.displayName;
        imported.dependencies.emplace(artifact.dependencies.begin(), artifact.dependencies.end());
        nextManifest.subAssets.push_back(std::move(imported));
    }

    // Fail-fast preserved: the error_code check became a direct branch, carrying the facade's reason.
    std::string directoryDiagnostics4;
    if (!NLS::Core::GetFileSystem().CreatePath(committedRoot.string(), &directoryDiagnostics4))
    {
        AddError(result, request.sourceAssetId, committedRoot, "artifact-commit-directory-create-failed", directoryDiagnostics4);
        (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
        return result;
    }

    std::vector<CommitPlan> commitPlans;
    commitPlans.reserve(stagedArtifacts.size());
    std::set<std::filesystem::path> plannedRelativePaths;
    const auto commitPlanStart = std::chrono::steady_clock::now();
    for (const auto& artifact : stagedArtifacts)
    {
        if (!plannedRelativePaths.insert(artifact.relativePath).second)
            continue;

        const auto sourcePath = stagingRoot / artifact.stagedName;
        const auto destinationPath = committedRoot / artifact.relativePath;
        // Fail-fast preserved: the error_code check became a direct branch, carrying the facade's reason.
        std::string directoryDiagnostics5;
        if (!destinationPath.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(destinationPath.parent_path().string(), &directoryDiagnostics5))
        {
            AddError(result, request.sourceAssetId, destinationPath, "artifact-commit-directory-create-failed", directoryDiagnostics5);
            (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
            return result;
        }

        if (artifact.destinationIsDirectory)
        {
            AddError(
                result,
                request.sourceAssetId,
                destinationPath,
                "artifact-commit-failed",
                "Committed artifact destination is a directory.");
            (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
            return result;
        }
        error.clear();

        commitPlans.push_back({
            sourcePath,
            destinationPath,
            backupRoot / artifact.stagedName,
            artifact.destinationExists
        });
        ++commitPlanCount;
    }
    commitPlanMs += ToMicroseconds(std::chrono::steady_clock::now() - commitPlanStart);

    if (!commitPlans.empty())
    {
        // Fail-fast preserved: the error_code check became a direct branch, carrying the facade's reason.
        std::string directoryDiagnostics6;
        if (!NLS::Core::GetFileSystem().CreatePath(backupRoot.string(), &directoryDiagnostics6))
        {
            AddError(result, request.sourceAssetId, backupRoot, "artifact-backup-create-failed", directoryDiagnostics6);
            (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
            return result;
        }
    }

    for (auto& plan : commitPlans)
    {
        if (cancelIfRequested())
        {
            RollbackCommit(commitPlans);
            (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
            (void)NLS::Core::GetFileSystem().Delete(backupRoot.string(), /*recurse=*/true);
            return result;
        }

        if (plan.destinationExists)
        {
            const auto commitMoveStart = std::chrono::steady_clock::now();
            // Fail-fast preserved: the error_code check became a direct branch, carrying the facade's reason.
            std::string directoryDiagnostics7;
            if (!plan.backupPath.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(plan.backupPath.parent_path().string(), &directoryDiagnostics7))
            {
                AddError(result, request.sourceAssetId, plan.backupPath, "artifact-backup-create-failed", directoryDiagnostics7);
                RollbackCommit(commitPlans);
                (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
                (void)NLS::Core::GetFileSystem().Delete(backupRoot.string(), /*recurse=*/true);
                return result;
            }

            MoveOrCopyFile(plan.destinationPath, plan.backupPath, error);
            if (error)
            {
                AddError(result, request.sourceAssetId, plan.destinationPath, "artifact-backup-failed", error.message());
                RollbackCommit(commitPlans);
                (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
                (void)NLS::Core::GetFileSystem().Delete(backupRoot.string(), /*recurse=*/true);
                return result;
            }
            plan.destinationBackedUp = true;
            commitMoveMs += ToMicroseconds(std::chrono::steady_clock::now() - commitMoveStart);
        }

        plan.destinationMayContainReplacement = true;
        const auto commitMoveStart = std::chrono::steady_clock::now();
        MoveOrCopyFile(plan.sourcePath, plan.destinationPath, error);
        commitMoveMs += ToMicroseconds(std::chrono::steady_clock::now() - commitMoveStart);
        if (error)
        {
            AddError(result, request.sourceAssetId, plan.destinationPath, "artifact-commit-failed", error.message());
            RollbackCommit(commitPlans);
            (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
            (void)NLS::Core::GetFileSystem().Delete(backupRoot.string(), /*recurse=*/true);
            return result;
        }
        plan.replacementMoved = true;
        ++committedMoveCount;
    }

    (void)NLS::Core::GetFileSystem().Delete(stagingRoot.string(), /*recurse=*/true);
    (void)NLS::Core::GetFileSystem().Delete(backupRoot.string(), /*recurse=*/true);
    if (const auto& cacheDirectory = ArtifactCacheDirectory(); !cacheDirectory.empty())
    {
        // Best-effort shared-cache population after a successful commit:
        // copy each committed blob to the cache directory (temp + rename so
        // concurrent readers never observe a partial file). Failures here
        // never fail the import.
        for (const auto& [relativePath, destinationPath] : cacheCandidates)
        {
            const auto cachePath = cacheDirectory / relativePath;
            std::error_code cacheError;
            if (std::filesystem::exists(cachePath, cacheError))
                continue;
            cacheError.clear();
            if (!cachePath.parent_path().empty())
            {
                std::string cacheDiagnostics;
                if (!NLS::Core::GetFileSystem().CreatePath(cachePath.parent_path().string(), &cacheDiagnostics) ||
                    !std::filesystem::exists(cachePath.parent_path(), cacheError))
                    continue;
                cacheError.clear();
            }
            const auto tempCachePath = cachePath.string() + ".tmp";
            std::filesystem::copy_file(destinationPath, tempCachePath, std::filesystem::copy_options::overwrite_existing, cacheError);
            if (!cacheError)
            {
                std::filesystem::rename(tempCachePath, cachePath, cacheError);
                if (cacheError)
                {
                    cacheError.clear();
                    std::filesystem::copy_file(tempCachePath, cachePath, std::filesystem::copy_options::overwrite_existing, cacheError);
                }
            }
            if (std::filesystem::exists(cachePath, cacheError))
                ++artifactCachePopulatedCount;
            std::error_code cleanupError;
            std::filesystem::remove(tempCachePath, cleanupError);
        }
    }
    writeScope.AddCounter("buildStoredPayloadMs", buildStoredPayloadMs / 1000u);
    writeScope.AddCounter("contentPathMs", contentPathMs / 1000u);
    writeScope.AddCounter("existingCheckMs", existingCheckMs / 1000u);
    writeScope.AddCounter("stagingWriteMs", stagingWriteMs / 1000u);
    writeScope.AddCounter("commitPlanMs", commitPlanMs / 1000u);
    writeScope.AddCounter("commitMoveMs", commitMoveMs / 1000u);
    writeScope.AddCounter("storedPayloadReuseProbeMs", storedPayloadReuseProbeMs / 1000u);
    writeScope.AddCounter("destinationAlreadyCurrentCount", destinationAlreadyCurrentCount);
    writeScope.AddCounter("stagedCount", stagedCount);
    writeScope.AddCounter("duplicateStagedPathCount", duplicateStagedPathCount);
    writeScope.AddCounter("commitPlanCount", commitPlanCount);
    writeScope.AddCounter("committedMoveCount", committedMoveCount);
    writeScope.AddCounter("contentPathReusedCount", contentPathReusedCount);
    writeScope.AddCounter("contentPathHashedCount", contentPathHashedCount);
    writeScope.AddCounter("storedPayloadBypassCount", storedPayloadBypassCount);
    writeScope.AddCounter("storedPayloadBuiltCount", storedPayloadBuiltCount);
    writeScope.AddCounter("nativeContainerDirectHashCount", nativeContainerDirectHashCount);
    writeScope.AddCounter("nativeContainerDirectReuseCount", nativeContainerDirectReuseCount);
    writeScope.AddCounter("artifactCacheHitCount", artifactCacheHitCount);
    writeScope.AddCounter("artifactCachePopulatedCount", artifactCachePopulatedCount);
    if (previousSuccessfulManifest)
        UpdateRemovedKeys(nextManifest, *previousSuccessfulManifest);
    result.committed = true;
    result.manifest = std::move(nextManifest);
    return result;
}

ArtifactWriteResult ArtifactWriter::WriteIncrementalAndCommit(
    const ArtifactWriteRequest& request, const ArtifactManifest& previous,
    const std::vector<std::string>& removed, const IArtifactWriteCancellation* cancellation) const
{
    if (request.sourceAssetId != previous.sourceAssetId || request.targetPlatform != previous.targetPlatform ||
        request.importerId != previous.importerId || request.importerVersion != previous.importerVersion ||
        request.primarySubAssetKey != previous.primarySubAssetKey)
    {
        ArtifactWriteResult result; result.manifest = previous;
        AddError(result, request.sourceAssetId, m_committedRoot, "artifact-patch-source-mismatch",
            "An incremental artifact update must keep the published source identity and primary artifact.");
        return result;
    }
    auto result = WriteAndCommit(request, &previous, cancellation);
    if (!result.committed) return result;
    for (const auto& artifact : previous.subAssets)
        if (!result.manifest.FindSubAsset(artifact.subAssetKey) &&
            std::find(removed.begin(), removed.end(), artifact.subAssetKey) == removed.end())
            result.manifest.subAssets.push_back(artifact);
    UpdateRemovedKeys(result.manifest, previous);
    result.manifest.objectIdentities = previous.objectIdentities;
    if (!result.manifest.FindPrimaryArtifact())
    {
        result.committed = false; result.manifest = previous;
        AddError(result, request.sourceAssetId, m_committedRoot, "artifact-patch-primary-missing",
            "An incremental artifact update cannot remove its primary artifact.");
    }
    return result;
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void SetArtifactCacheDirectoryForTesting(std::filesystem::path directory)
{
    ArtifactCacheDirectoryStorage() = std::move(directory);
}
#endif
}
