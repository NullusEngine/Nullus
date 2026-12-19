#pragma once

#include "Assets/ArtifactManifest.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace NLS::Editor
{
/// @brief Native Cook request using a read-only catalog and the enclosing batch's pending manifests.
struct AssetImportWorkerRequest
{
    std::string projectRoot;
    std::string assetsRoot;
    std::string engineAssetsRoot;
    std::string artifactRoot;
    std::string stagingRoot;
    std::string databasePath;
    std::string sourceDatabasePath;
    std::vector<NLS::Core::ArtifactManifest> pendingManifests;
    std::string sourcePath;
    std::string metaPath;
    std::string targetPlatform = "windows";
    std::string targetArchitecture = "x64";
    std::string targetGraphicsBackend = "dx12";
    std::string targetArtifactPlatform = "win64";
    std::string targetShaderTarget = "dxil";
    std::string targetTextureFormatPolicy = "target-native";
    uint32_t targetMaxTextureSize = 0u;
    uint32_t maxTextureSize = 0u;
    bool force = false;
    std::string modelContinuation;
};

/// @brief Cook diagnostic forwarded by an isolated worker.
struct AssetImportWorkerDiagnostic
{
    int severity = 0;
    std::string code;
    std::string message;
    std::string path;
};

/// @brief Terminal outcome and input revisions captured by the worker.
struct AssetImportWorkerResult
{
    /// @brief Distinguishes an unavailable transport from a completed import.
    enum class Status
    {
        Succeeded,
        Dependencies,
        Failed,
        Crashed,
        Cancelled,
        Unavailable
    };
    Status status = Status::Failed;
    size_t cooked = 0u;
    size_t skipped = 0u;
    size_t failed = 0u;
    std::string sourceContentHash;
    std::string metaContentHash;
    std::string revision;
    std::vector<Core::AssetId> requiredSources;
    std::vector<NLS::Core::ArtifactManifest> manifests;
    std::vector<AssetImportWorkerDiagnostic> diagnostics;
    std::string error;
};

/// @brief Owns persistent Editor processes for isolated native imports.
/// @note A transport failure is retried once with a fresh process.
class AssetImportWorkerPool final
{
public:
    using ProgressCallback = std::function<void(const std::string& stage, const std::string& message)>;

    /// @brief Configures the worker limit and checks executable availability.
    AssetImportWorkerPool();

    /// @brief Shuts down the pool after submitters have returned.
    ~AssetImportWorkerPool();
    AssetImportWorkerPool(const AssetImportWorkerPool&) = delete;
    AssetImportWorkerPool& operator=(const AssetImportWorkerPool&) = delete;

    /// @brief Reports whether new jobs can be accepted.
    /// @return True when a worker executable is configured and the pool is running.
    bool Available() const;

    /// @brief Sends one request and waits for a matching response.
    /// @param request Isolated Cook inputs and snapshot directory.
    /// @param progress Callback invoked on the submitting thread.
    /// @param cancelFlag Optional cancellation state valid until return.
    /// @return A completed result, cancellation, transport failure or unavailability.
    AssetImportWorkerResult Submit(
        const AssetImportWorkerRequest& request,
        const ProgressCallback& progress,
        const std::atomic_bool* cancelFlag);
#if defined(NLS_ENABLE_TEST_HOOKS)
    /// @brief Closes an idle child's input to exercise recovery on the next submission.
    /// @return True when the owned worker exited after its input closed.
    bool DisconnectIdleWorkerForTesting();

    /// @brief Closes this pool's next worker inputs before submission to exercise crash recovery.
    /// @param attempts Number of successive worker transports to disconnect.
    void DisconnectNextAttemptsForTesting(size_t attempts);
#endif

    /// @brief Stops accepting jobs and cancels active requests.
    void Shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

/// @brief Gets the shared editor worker pool.
/// @return The process-owned pool.
AssetImportWorkerPool& GetAssetImportWorkerPool();

/// @brief Ends worker processing before editor services are torn down.
void ShutdownAssetImportWorkerPool();

/// @brief Serves native Cook requests from the parent until the pipe closes.
/// @param protocolHandleValue Decimal value of the child response pipe handle.
/// @return Zero on an orderly exit or nonzero if the protocol cannot be started.
int RunAssetImportWorkerLoop(const std::string& protocolHandleValue);
} // namespace NLS::Editor
