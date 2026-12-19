#include "Assets/AssetImportWorkerPool.h"

#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactDatabasePatch.h"
#include "Assets/ImporterRegistry.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetResolver.h"
#include "Cook/CookTypes.h"

#include <Json/json.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>
#endif

namespace NLS::Editor
{
namespace
{
#if defined(_WIN32)
constexpr int kImportProtocol = 4;

void ResolveWorkerInputs(const std::filesystem::path& directory, const std::filesystem::path& source,
                         const Core::AssetMeta& meta, const Core::RegisteredImporter& importer,
                         const Core::ImportedAssetDB& database, Cook::CookOptions& options)
{
    if (directory.empty())
        return;

    Core::SourceAssetDB catalog;
    std::string error;
    if (!catalog.Open(directory, &error, true))
        throw std::runtime_error("Cannot read the worker source catalog: " + error);
    const auto record = catalog.Read().GetRecordByGUID(meta.id);
    if (!record || Core::NormalizeAssetPath(record->record.absolutePath) != Core::NormalizeAssetPath(source))
        throw std::runtime_error("The worker source identity is absent or changed in the committed source catalog.");
    if (options.force || database.FindBySource(meta.id).empty())
        return;

    Core::AssetStateContext context;
    context.sourceDatabase = &catalog;
    context.artifactDatabase = &database;
    context.assetName = source.lexically_relative(options.projectRoot).generic_string();
    context.buildTarget = options.target.artifactPlatform;
    context.dependsOnBuildTarget = importer.hasDependencyOnTargetPlatform;
    context.expectedImporterId = importer.importerId;
    context.expectedImporterVersion = (std::max)(meta.importerVersion, importer.importerVersion);
    context.expectedPostprocessorVersions.emplace("nullus-cook", importer.revision);
    const auto state = Core::ImporterAssetResolver{}.ResolveAsset(meta.id, context);
    options.force = state.kind != Core::AssetStateKind::UpToDate;
}

std::filesystem::path ResolveWorkerExecutable()
{
    if (const auto* overrideValue = std::getenv("NLS_IMPORT_WORKER_EXE"); overrideValue && *overrideValue)
        return std::filesystem::path(overrideValue);
    char buffer[MAX_PATH] = {};
    const auto length = GetModuleFileNameA(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    if (length == 0u || length >= std::size(buffer))
        return {};
    return std::filesystem::path(buffer).parent_path() / "Editor.exe";
}

size_t DesiredWorkerSlotCount()
{
    size_t desired = 2u;
    if (const auto* overrideValue = std::getenv("NLS_IMPORT_WORKER_COUNT"))
    {
        try
        {
            desired = static_cast<size_t>(std::stoul(overrideValue));
        }
        catch (...)
        {
            desired = 2u;
        }
    }
    else
    {
        const auto hardware = std::thread::hardware_concurrency();
        if (hardware != 0u)
            desired = std::clamp(static_cast<size_t>(hardware) / 4u, size_t{1u}, size_t{4u});
    }
    return std::clamp(desired, size_t{1u}, size_t{4u});
}

struct WorkerSlot
{
    HANDLE process = nullptr;
    HANDLE stdinWrite = nullptr;
    HANDLE stdoutRead = nullptr;
    bool busy = false;
    bool dead = true;
    std::string readBuffer;
};

void CloseSlotHandles(WorkerSlot& slot)
{
    if (slot.stdinWrite)
    {
        CloseHandle(slot.stdinWrite);
        slot.stdinWrite = nullptr;
    }
    if (slot.stdoutRead)
    {
        CloseHandle(slot.stdoutRead);
        slot.stdoutRead = nullptr;
    }
    if (slot.process)
    {
        CloseHandle(slot.process);
        slot.process = nullptr;
    }
}

void TerminateSlot(WorkerSlot& slot)
{
    if (slot.process)
    {
        TerminateProcess(slot.process, 1u);
        WaitForSingleObject(slot.process, 5000u);
    }
    CloseSlotHandles(slot);
    slot.dead = true;
    slot.readBuffer.clear();
}

bool WriteAll(HANDLE handle, const std::string& data)
{
    size_t offset = 0u;
    while (offset < data.size())
    {
        DWORD written = 0u;
        if (!WriteFile(handle, data.data() + offset, static_cast<DWORD>(data.size() - offset), &written, nullptr) || written == 0u)
            return false;
        offset += written;
    }
    return true;
}

enum class LineResult
{
    Line,
    Cancelled,
    TransportDead
};

// Reads one newline-terminated protocol line, polling so cancellation and
// worker death are observed even while the worker is busy cooking. The
// deadline bounds the wait for the first protocol message of a job: a
// healthy worker always reports its first progress stage promptly, so a
// silent live process is a broken worker, not a slow cook.
LineResult ReadProtocolLine(
    WorkerSlot& slot,
    const std::atomic_bool* cancelFlag,
    const std::atomic_bool& stopping,
    const std::chrono::steady_clock::time_point* deadline,
    std::string& outLine)
{
    for (;;)
    {
        if (const auto newline = slot.readBuffer.find('\n'); newline != std::string::npos)
        {
            outLine = slot.readBuffer.substr(0u, newline);
            slot.readBuffer.erase(0u, newline + 1u);
            return LineResult::Line;
        }
        if (stopping.load() || (cancelFlag && cancelFlag->load(std::memory_order_relaxed)))
            return LineResult::Cancelled;
        if (deadline && std::chrono::steady_clock::now() > *deadline)
            return LineResult::TransportDead;

        DWORD available = 0u;
        if (!PeekNamedPipe(slot.stdoutRead, nullptr, 0u, nullptr, &available, nullptr))
            return LineResult::TransportDead;
        if (available > 0u)
        {
            char chunk[8192] = {};
            DWORD read = 0u;
            if (!ReadFile(slot.stdoutRead, chunk, static_cast<DWORD>(std::size(chunk)), &read, nullptr))
                return LineResult::TransportDead;
            slot.readBuffer.append(chunk, read);
            continue;
        }
        if (WaitForSingleObject(slot.process, 0u) == WAIT_OBJECT_0)
            return LineResult::TransportDead;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

bool SpawnWorkerSlot(WorkerSlot& slot)
{
    TerminateSlot(slot);
    slot.readBuffer.clear();

    const auto executable = ResolveWorkerExecutable();
    std::error_code error;
    if (executable.empty() || !std::filesystem::exists(executable, error))
        return false;

    SECURITY_ATTRIBUTES securityAttributes{};
    securityAttributes.nLength = sizeof(securityAttributes);
    securityAttributes.bInheritHandle = FALSE;

    HANDLE stdinRead = nullptr;
    HANDLE protocolWrite = nullptr;
    if (!CreatePipe(&stdinRead, &slot.stdinWrite, &securityAttributes, 0) || !CreatePipe(&slot.stdoutRead, &protocolWrite, &securityAttributes, 0))
    {
        if (stdinRead)
            CloseHandle(stdinRead);
        if (protocolWrite)
            CloseHandle(protocolWrite);
        CloseSlotHandles(slot);
        return false;
    }
    // Only the child's ends may be inherited: inheriting the parent's ends
    // would keep the pipes open after the parent exits and orphan workers.
    if (!SetHandleInformation(stdinRead, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) || !SetHandleInformation(protocolWrite, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))
    {
        CloseHandle(stdinRead);
        CloseHandle(protocolWrite);
        CloseSlotHandles(slot);
        return false;
    }

    const auto logPath = std::filesystem::temp_directory_path(error) / "nullus-import-worker.log";
    HANDLE logFile = CreateFileW(
        logPath.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        &securityAttributes,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (logFile == INVALID_HANDLE_VALUE)
        logFile = GetStdHandle(STD_ERROR_HANDLE);
    else
    {
        SetFilePointer(logFile, 0, nullptr, FILE_END);
        SetHandleInformation(logFile, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    }

    const auto protocolValue = std::to_string(reinterpret_cast<uintptr_t>(protocolWrite));
    std::wstring commandLine = L"\"" + executable.wstring() + L"\" --asset-import-worker=" + std::wstring(protocolValue.begin(), protocolValue.end());

    STARTUPINFOW startupInfo{};
    startupInfo.cb = sizeof(startupInfo);
    startupInfo.dwFlags = STARTF_USESTDHANDLES;
    startupInfo.hStdInput = stdinRead;
    startupInfo.hStdOutput = logFile;
    startupInfo.hStdError = logFile;

    PROCESS_INFORMATION processInfo{};
    const auto executableDirectory = executable.parent_path();
    const BOOL created = CreateProcessW(
        executable.c_str(),
        commandLine.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        executableDirectory.c_str(),
        &startupInfo,
        &processInfo);
    CloseHandle(stdinRead);
    CloseHandle(protocolWrite);
    if (logFile != GetStdHandle(STD_ERROR_HANDLE))
        CloseHandle(logFile);
    if (!created)
    {
        CloseSlotHandles(slot);
        return false;
    }

    slot.process = processInfo.hProcess;
    CloseHandle(processInfo.hThread);
    slot.dead = false;
    slot.busy = false;
    return true;
}

std::string StageToString(const NLS::Cook::CookAssetStage stage)
{
    switch (stage)
    {
        case NLS::Cook::CookAssetStage::InputsCaptured:
            return "InputsCaptured";
        case NLS::Cook::CookAssetStage::BeforeArtifactWrite:
            return "BeforeArtifactWrite";
        case NLS::Cook::CookAssetStage::AfterArtifactWrite:
            return "AfterArtifactWrite";
    }
    return "InputsCaptured";
}
#endif
} // namespace

struct AssetImportWorkerPool::Impl
{
#if defined(_WIN32)
    std::mutex mutex;
    std::condition_variable idleCondition;
    std::vector<std::unique_ptr<WorkerSlot>> slots;
    size_t workerCount = 0u;
    std::atomic_bool stopping{false};
    std::atomic_bool spawnFailed{false};
    uint64_t nextJobId = 1u;
    #if defined(NLS_ENABLE_TEST_HOOKS)
    size_t disconnectAttempts = 0;
    #endif
#endif
};

AssetImportWorkerPool::AssetImportWorkerPool()
    : m_impl(std::make_unique<Impl>())
{
#if defined(_WIN32)
    if (const auto* overrideValue = std::getenv("NLS_MODEL_IMPORT_WORKER");
        overrideValue && std::string(overrideValue) == "0")
    {
        m_impl->workerCount = 0u;
        return;
    }
    m_impl->workerCount = DesiredWorkerSlotCount();
    const auto executable = ResolveWorkerExecutable();
    std::error_code error;
    if (executable.empty() || !std::filesystem::exists(executable, error))
        m_impl->spawnFailed = true;
#endif
}

AssetImportWorkerPool::~AssetImportWorkerPool()
{
    Shutdown();
}

bool AssetImportWorkerPool::Available() const
{
#if defined(_WIN32)
    return m_impl->workerCount > 0u && !m_impl->spawnFailed.load() && !m_impl->stopping.load();
#else
    return false;
#endif
}

#if defined(_WIN32)
namespace
{
AssetImportWorkerResult SubmitOnSlot(
    WorkerSlot& slot,
    const uint64_t jobId,
    const AssetImportWorkerRequest& request,
    const AssetImportWorkerPool::ProgressCallback& progress,
    const std::atomic_bool* cancelFlag,
    const std::atomic_bool& stopping,
    bool& transportDead)
{
    transportDead = false;
    AssetImportWorkerResult result;

    nlohmann::json job = {
        {"type", "job"},
        {"protocol", kImportProtocol},
        {"pending", nlohmann::json::array()},
        {"id", jobId},
        {"projectRoot", request.projectRoot},
        {"assetsRoot", request.assetsRoot},
        {"engineAssetsRoot", request.engineAssetsRoot},
        {"artifactRoot", request.artifactRoot},
        {"stagingRoot", request.stagingRoot},
        {"databasePath", request.databasePath},
        {"sourceDatabasePath", request.sourceDatabasePath},
        {"sourcePath", request.sourcePath},
        {"metaPath", request.metaPath},
        {"targetPlatform", request.targetPlatform},
        {"targetArchitecture", request.targetArchitecture},
        {"targetGraphicsBackend", request.targetGraphicsBackend},
        {"targetArtifactPlatform", request.targetArtifactPlatform},
        {"targetShaderTarget", request.targetShaderTarget},
        {"targetTextureFormatPolicy", request.targetTextureFormatPolicy},
        {"targetMaxTextureSize", request.targetMaxTextureSize},
        {"maxTextureSize", request.maxTextureSize},
        {"force", request.force},
        {"continuation", request.modelContinuation},
    };
    for (const auto& manifest : request.pendingManifests)
    {
        auto rows = NLS::Core::EncodeArtifactManifestRows(manifest);
        if (rows.empty())
        {
            result.error = "The pending import contains an invalid artifact manifest.";
            return result;
        }
        job["pending"].push_back(std::move(rows));
    }
    if (!slot.stdinWrite || !WriteAll(slot.stdinWrite, job.dump() + "\n"))
    {
        transportDead = true;
        return result;
    }

    const auto firstMessageDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    bool receivedFirstMessage = false;
    for (;;)
    {
        std::string line;
        const LineResult readResult = ReadProtocolLine(
            slot,
            cancelFlag,
            stopping,
            receivedFirstMessage ? nullptr : &firstMessageDeadline,
            line);
        receivedFirstMessage = receivedFirstMessage || readResult == LineResult::Line;
        if (readResult == LineResult::Cancelled)
        {
            transportDead = true;
            result.status = AssetImportWorkerResult::Status::Cancelled;
            return result;
        }
        if (readResult == LineResult::TransportDead)
        {
            transportDead = true;
            return result;
        }

        nlohmann::json message;
        try
        {
            message = nlohmann::json::parse(line);
        }
        catch (...)
        {
            transportDead = true;
            return result;
        }
        if (!message.is_object() || message.value("id", uint64_t{0}) != jobId)
        {
            transportDead = true;
            return result;
        }
        const auto type = message.value("type", std::string{});
        if (type == "progress")
        {
            if (progress)
                progress(message.value("stage", std::string{}), message.value("message", std::string{}));
            continue;
        }
        if (type == "dependencies")
        {
            result.revision = message.value("revision", std::string{});
            if (message.value("protocol", 0) != kImportProtocol || result.revision.size() != 64 || !request.modelContinuation.empty() || !message.contains("sources") || !message["sources"].is_array() || message["sources"].empty())
            {
                result.error = "Invalid import dependency plan.";
                return result;
            }
            for (const auto& id : message["sources"])
            {
                const auto guid = id.is_string() ? Guid::TryParse(id.get<std::string>()) : std::nullopt;
                if (!guid || !guid->IsValid())
                {
                    result.error = "Invalid import dependency identity.";
                    return result;
                }
                result.requiredSources.emplace_back(*guid);
            }
            result.status = AssetImportWorkerResult::Status::Dependencies;
            return result;
        }
        if (type == "done")
        {
            const bool ok = message.value("ok", false);
            result.status = ok ? AssetImportWorkerResult::Status::Succeeded : AssetImportWorkerResult::Status::Failed;
            result.cooked = message.value("cooked", 0u);
            result.skipped = message.value("skipped", 0u);
            result.failed = message.value("failed", 0u);
            result.sourceContentHash = message.value("sourceContentHash", std::string{});
            result.metaContentHash = message.value("metaContentHash", std::string{});
            result.error = message.value("error", std::string{});
            if (ok)
            {
                if (message.value("protocol", 0) != kImportProtocol || !message.contains("manifests") || !message["manifests"].is_array())
                {
                    result.status = AssetImportWorkerResult::Status::Failed;
                    result.error = "The import worker returned an incompatible manifest protocol.";
                    return result;
                }
                for (const auto& rows : message["manifests"])
                {
                    auto manifest = NLS::Core::DecodeArtifactManifestRows(rows.get<std::vector<std::string>>());
                    if (!manifest)
                    {
                        result.status = AssetImportWorkerResult::Status::Failed;
                        result.error = "The import worker returned an invalid manifest.";
                        result.manifests.clear();
                        return result;
                    }
                    result.manifests.push_back(std::move(*manifest));
                }
            }
            if (message.contains("diagnostics") && message["diagnostics"].is_array())
            {
                for (const auto& diagnostic : message["diagnostics"])
                {
                    AssetImportWorkerDiagnostic entry;
                    entry.severity = diagnostic.value("severity", 0);
                    entry.code = diagnostic.value("code", std::string{});
                    entry.message = diagnostic.value("message", std::string{});
                    entry.path = diagnostic.value("path", std::string{});
                    result.diagnostics.push_back(std::move(entry));
                }
            }
            return result;
        }
        if (type == "fail")
        {
            result.status = AssetImportWorkerResult::Status::Failed;
            result.error = message.value("error", std::string{"worker reported failure"});
            return result;
        }
        transportDead = true;
        return result;
    }
}
} // namespace
#endif

AssetImportWorkerResult AssetImportWorkerPool::Submit(
    const AssetImportWorkerRequest& request,
    const ProgressCallback& progress,
    const std::atomic_bool* cancelFlag)
{
    AssetImportWorkerResult result;
#if !defined(_WIN32)
    (void)request;
    (void)progress;
    (void)cancelFlag;
    result.status = AssetImportWorkerResult::Status::Unavailable;
    result.error = "out-of-process import workers are only available on Windows";
    return result;
#else
    if (!Available())
    {
        result.status = AssetImportWorkerResult::Status::Unavailable;
        result.error = "asset import worker executable is unavailable";
        return result;
    }

    for (int attempt = 0; attempt < 2; ++attempt)
    {
        WorkerSlot* slot = nullptr;
        uint64_t jobId = 0u;
        {
            std::unique_lock lock(m_impl->mutex);
            for (;;)
            {
                if (m_impl->stopping.load() || (cancelFlag && cancelFlag->load()))
                {
                    result.status = AssetImportWorkerResult::Status::Cancelled;
                    return result;
                }
                for (auto& candidate : m_impl->slots)
                {
                    if (!candidate->busy)
                    {
                        slot = candidate.get();
                        break;
                    }
                }
                if (slot)
                    break;
                if (m_impl->slots.size() < m_impl->workerCount)
                {
                    m_impl->slots.push_back(std::make_unique<WorkerSlot>());
                    slot = m_impl->slots.back().get();
                    break;
                }
                m_impl->idleCondition.wait_for(lock, std::chrono::milliseconds(50));
            }
            if (slot->dead && !SpawnWorkerSlot(*slot))
            {
                m_impl->spawnFailed = true;
                result.status = attempt == 0 ? AssetImportWorkerResult::Status::Unavailable : AssetImportWorkerResult::Status::Failed;
                result.error = "Failed to start asset import worker.";
                return result;
            }
            slot->busy = true;
            jobId = m_impl->nextJobId++;
    #if defined(NLS_ENABLE_TEST_HOOKS)
            if (m_impl->disconnectAttempts != 0u && slot->stdinWrite)
            {
                --m_impl->disconnectAttempts;
                CloseHandle(std::exchange(slot->stdinWrite, nullptr));
            }
    #endif
        }

        bool transportDead = false;
        AssetImportWorkerResult attemptResult;
        try
        {
            attemptResult = SubmitOnSlot(*slot, jobId, request, progress, cancelFlag, m_impl->stopping, transportDead);
        }
        catch (...)
        {
            const std::lock_guard lock(m_impl->mutex);
            TerminateSlot(*slot);
            slot->busy = false;
            m_impl->idleCondition.notify_all();
            throw;
        }

        const bool cancelled = m_impl->stopping.load() || (cancelFlag && cancelFlag->load());
        {
            const std::lock_guard lock(m_impl->mutex);
            if (transportDead || cancelled || m_impl->stopping.load())
                TerminateSlot(*slot);
            slot->busy = false;
        }
        m_impl->idleCondition.notify_all();
        if (cancelled || attemptResult.status == AssetImportWorkerResult::Status::Cancelled)
        {
            result.status = AssetImportWorkerResult::Status::Cancelled;
            return result;
        }
        if (!transportDead)
            return attemptResult;
    }

    result.status = AssetImportWorkerResult::Status::Crashed;
    result.error = "Asset import worker disconnected on both attempts.";
    return result;
#endif
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void AssetImportWorkerPool::DisconnectNextAttemptsForTesting(size_t attempts)
{
    #if defined(_WIN32)
    const std::lock_guard lock(m_impl->mutex);
    m_impl->disconnectAttempts = attempts;
    #else
    (void)attempts;
    #endif
}

bool AssetImportWorkerPool::DisconnectIdleWorkerForTesting()
{
    #if defined(_WIN32)
    const std::lock_guard lock(m_impl->mutex);
    for (const auto& slot : m_impl->slots)
    {
        if (!slot->busy && slot->process && slot->stdinWrite)
        {
            CloseHandle(std::exchange(slot->stdinWrite, nullptr));
            return WaitForSingleObject(slot->process, 5000u) == WAIT_OBJECT_0;
        }
    }
    #endif
    return false;
}
#endif

void AssetImportWorkerPool::Shutdown()
{
#if defined(_WIN32)
    const std::lock_guard lock(m_impl->mutex);
    m_impl->stopping = true;
    for (auto& slot : m_impl->slots)
    {
        if (!slot->busy)
            TerminateSlot(*slot);
    }
    m_impl->idleCondition.notify_all();
#endif
}

AssetImportWorkerPool& GetAssetImportWorkerPool()
{
    static AssetImportWorkerPool pool;
    return pool;
}

void ShutdownAssetImportWorkerPool()
{
    GetAssetImportWorkerPool().Shutdown();
}

int RunAssetImportWorkerLoop(const std::string& protocolHandleValue)
{
#if !defined(_WIN32)
    (void)protocolHandleValue;
    return 1;
#else
    uintptr_t raw = 0;
    const auto* end = protocolHandleValue.data() + protocolHandleValue.size();
    const auto parsed = std::from_chars(protocolHandleValue.data(), end, raw);
    if (parsed.ec != std::errc{} || parsed.ptr != end || raw == 0)
        return 1;
    const auto protocolOut = reinterpret_cast<HANDLE>(raw);
    if (GetFileType(protocolOut) != FILE_TYPE_PIPE)
        return 1;
    SetHandleInformation(protocolOut, HANDLE_FLAG_INHERIT, 0);
    const auto writeLine = [&](const std::string& line)
    {
        return WriteAll(protocolOut, line + "\n");
    };

    std::string line;
    while (std::getline(std::cin, line))
    {
        if (line.empty())
            continue;

        nlohmann::json job;
        try
        {
            job = nlohmann::json::parse(line);
        }
        catch (const std::exception& exception)
        {
            writeLine(nlohmann::json{
                {"type", "fail"}, {"id", 0}, {"error", exception.what()}}
                          .dump());
            continue;
        }

        if (!job.is_object() || !job.contains("id") || !job["id"].is_number_unsigned())
            break;
        const auto jobId = job["id"].get<uint64_t>();
        if (job.value("type", std::string{}) != "job")
            break;
        try
        {
            NLS::Core::ImportedAssetDB database;
            const auto databasePath = job.value("databasePath", std::string{});
            if (job.value("protocol", 0) != kImportProtocol || !job.contains("pending") || !job["pending"].is_array())
                throw std::runtime_error("Asset import worker protocol mismatch.");
            if (std::filesystem::exists(std::filesystem::path(databasePath) / "data.mdb") && !database.Load(databasePath))
            {
                writeLine(nlohmann::json{
                    {"type", "fail"}, {"id", jobId}, {"error", "worker failed to read the imported asset catalog: " + database.GetLastError()}}
                              .dump());
                continue;
            }

            for (const auto& rows : job["pending"])
            {
                const auto manifest = NLS::Core::DecodeArtifactManifestRows(rows.get<std::vector<std::string>>());
                if (!manifest)
                    throw std::runtime_error("The import batch supplied invalid manifest rows.");
                database.UpsertManifest(*manifest, manifest->sourcePath, NLS::Core::ArtifactRecordStatus::UpToDate);
            }

            const auto recordKey = [](const NLS::Core::ArtifactDatabaseRecord& record)
            {
                return record.sourceAssetId.ToString() + "|" + record.subAssetKey + "|" + record.targetPlatform;
            };
            std::unordered_map<std::string, std::string> before;
            for (const auto& record : database.GetRecords())
                before[recordKey(record)] = record.contentHash;

            const auto metaPath = job.value("metaPath", std::string{});
            const auto meta = NLS::Core::AssetMeta::Load(metaPath);
            if (!meta.has_value())
            {
                writeLine(nlohmann::json{
                    {"type", "fail"}, {"id", jobId}, {"error", "worker could not load asset meta: " + metaPath}}
                              .dump());
                continue;
            }

            NLS::Cook::CookOptions options;
            options.projectRoot = job.value("projectRoot", std::string{});
            options.assetsRoot = job.value("assetsRoot", std::string{});
            options.engineAssetsRoot = job.value("engineAssetsRoot", std::string{});
            options.artifactRoot = job.value("artifactRoot", std::string{});
            options.stagingRoot = job.value("stagingRoot", std::string{});
            options.artifactDatabasePath = databasePath;
            options.force = job.value("force", false);
            options.maxTextureSize = job.value("maxTextureSize", 0u);
            options.target.platform = job.value("targetPlatform", std::string{});
            options.target.architecture = job.value("targetArchitecture", std::string{});
            options.target.graphicsBackend = job.value("targetGraphicsBackend", std::string{});
            options.target.artifactPlatform = job.value("targetArtifactPlatform", std::string{});
            options.target.shaderTarget = job.value("targetShaderTarget", std::string{});
            options.target.textureFormatPolicy = job.value("targetTextureFormatPolicy", std::string{});
            options.target.maxTextureSize = job.value("targetMaxTextureSize", 0u);
            options.assetProgress = [&](const std::filesystem::path&, const NLS::Cook::CookAssetStage stage)
            {
                writeLine(nlohmann::json{
                    {"type", "progress"}, {"id", jobId}, {"stage", StageToString(stage)}, {"message", ""}}
                              .dump());
            };

            const auto source = std::filesystem::path(job.value("sourcePath", std::string{}));
            const auto* descriptor = NLS::Core::FindAssetTypeDescriptor(meta->assetTypeId.View());
            const auto* importer = descriptor ? NLS::Core::ImporterRegistry::Instance().SelectImporter(*descriptor, source) : nullptr;
            if (!importer || !importer->requiresWorkerIsolation || !importer->scriptedImporterClass.empty() || !importer->pluginId.empty() || importer->importerId != meta->importerId)
                throw std::runtime_error("This importer must run in the editor process.");

            ResolveWorkerInputs(job.at("sourceDatabasePath").get<std::string>(), source, *meta, *importer, database, options);
            if (meta->assetType == Core::AssetType::ModelScene)
            {
                options.modelContinuation = job.at("continuation").get<std::string>();
                options.force = options.force || !options.modelContinuation->empty();
            }
            const auto summary = NLS::Cook::AssetCompiler::CookAsset(
                options,
                source,
                *meta,
                database,
                true);
            if (!summary.pending.sources.empty())
            {
                auto sources = nlohmann::json::array();
                for (const auto& id : summary.pending.sources)
                    sources.push_back(id.ToString());
                writeLine(nlohmann::json{{"type", "dependencies"}, {"protocol", kImportProtocol}, {"id", jobId}, {"revision", summary.pending.revision}, {"sources", std::move(sources)}}.dump());
                continue;
            }
            nlohmann::json manifests = nlohmann::json::array();
            std::unordered_set<std::string> seenChanged;
            if (summary.Succeeded())
            {
                for (const auto& record : database.GetRecords())
                {
                    const auto foundBefore = before.find(recordKey(record));
                    const bool primary = record.sourceAssetId == meta->id && record.targetPlatform == options.target.artifactPlatform;
                    if (!primary && foundBefore != before.end() && foundBefore->second == record.contentHash)
                        continue;
                    if (!seenChanged.insert(record.sourceAssetId.ToString() + "|" + record.targetPlatform).second)
                        continue;
                    const auto manifest = database.BuildManifestForSource(record.sourceAssetId, record.targetPlatform);
                    if (!manifest)
                        throw std::runtime_error("Worker could not collect a changed source.");
                    auto rows = NLS::Core::EncodeArtifactManifestRows(*manifest);
                    if (rows.empty())
                        throw std::runtime_error("Worker could not encode a changed source.");
                    manifests.push_back(std::move(rows));
                }
            }

            nlohmann::json response = {
                {"type", "done"},
                {"id", jobId},
                {"ok", summary.Succeeded()},
                {"cooked", summary.cooked},
                {"skipped", summary.skipped},
                {"failed", summary.failed},
                {"error", ""},
                {"protocol", kImportProtocol},
                {"manifests", std::move(manifests)},
                {"diagnostics", nlohmann::json::array()},
            };
            if (!summary.assets.empty())
            {
                response["sourceContentHash"] = summary.assets.front().sourceContentHash;
                response["metaContentHash"] = summary.assets.front().metaContentHash;
            }
            if (!summary.Succeeded())
                response["error"] = "asset cook failed in worker";
            for (const auto& diagnostic : summary.diagnostics)
            {
                response["diagnostics"].push_back({
                    {"severity", static_cast<int>(diagnostic.severity)},
                    {"code", diagnostic.code},
                    {"message", diagnostic.message},
                    {"path", diagnostic.path},
                });
            }
            if (!writeLine(response.dump()))
                break;
        }
        catch (const std::exception& exception)
        {
            writeLine(nlohmann::json{
                {"type", "fail"}, {"id", jobId}, {"error", exception.what()}}
                          .dump());
        }
        catch (...)
        {
            writeLine(nlohmann::json{
                {"type", "fail"}, {"id", jobId}, {"error", "unknown worker error"}}
                          .dump());
        }
    }
    CloseHandle(protocolOut);
    return 0;
#endif
}
} // namespace NLS::Editor
