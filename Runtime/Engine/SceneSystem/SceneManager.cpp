

#include "SceneSystem/SceneManager.h"
#include "Core/Filesystem/FileSystem.h"
#include "Assets/AssetLoadService.h"
#include "Serialize/PathNamePersistentManager.h"
#include "Assets/PrefabAsset.h"
#include "Assets/PrefabSceneExpansion.h"
#include "Components/LightComponent.h"
#include "Components/SkyBoxComponent.h"
#include "Components/CameraComponent.h"
#include "Components/TransformComponent.h"
#include "Serialize/ObjectGraphInstantiator.h"
#include "Serialize/ObjectGraphReader.h"
#include "Serialize/ObjectGraphSerializer.h"
#include "Serialize/ObjectGraphWriter.h"
#include "Serialize/ObjectGraphBinaryCache.h"
#include "Serialize/ObjectGraphArtifact.h"
#include "Profiling/PerformanceStageStats.h"
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <algorithm>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <psapi.h>
    #pragma comment(lib, "Psapi.lib")
#endif

namespace
{
    constexpr uint8_t kSceneObjectGraphCacheMagic[] = {'N', 'S', 'G', 'C'};
    constexpr uint32_t kSceneObjectGraphCacheVersion = 1u;

    struct SceneObjectGraphSourceStamp
    {
        uint64_t fileSize = 0u;
        int64_t writeTimeTicks = 0;
    };

    bool operator==(const SceneObjectGraphSourceStamp& left, const SceneObjectGraphSourceStamp& right)
    {
        return left.fileSize == right.fileSize &&
            left.writeTimeTicks == right.writeTimeTicks;
    }

    void AppendSceneManagerTrace(const char* message)
    {
        (void)message;
    }

    bool WriteTextFileAtomically(const std::filesystem::path& path, const std::string& text)
    {
        std::error_code error;
        if (path.has_parent_path())
            // The result was never read here -- `error` is overwritten by the next call -- so the bool is dropped.
            (void)NLS::Core::GetFileSystem().CreatePath(path.parent_path().string(), nullptr);

        const auto temporaryPath = path.string() + ".tmp";
        {
            std::ofstream file(temporaryPath, std::ios::binary | std::ios::trunc);
            if (!file)
                return false;

            file << text;
            if (!file.good())
                return false;
        }

        if (std::filesystem::exists(path, error))
            (void)NLS::Core::GetFileSystem().Delete(path.string(), /*recurse=*/false);

        // `error` was overwritten by the rename below in the original; AtomicMove reports through its own
        // diagnostics, so the stale result from `exists` must be cleared explicitly to keep `return !error` honest.
        error.clear();
        std::string moveDiagnostics;
        if (!NLS::Core::GetFileSystem().AtomicMove(temporaryPath, path.string(), &moveDiagnostics))
        {
            // The failure channel stays `error` because `return !error` below is what the caller reads. Both calls
            // map a real failure back into it, and "absent" keeps its old meaning of not being a failure.
            error.clear();
            std::string copyDiagnostics;
            if (!NLS::Core::GetFileSystem().Copy(temporaryPath, path.string(),
                    NLS::Core::CopyOverwritePolicy::kOverwrite, &copyDiagnostics))
                error = std::make_error_code(std::errc::io_error);
            if (!NLS::Core::GetFileSystem().Delete(temporaryPath, /*recurse=*/false) &&
                NLS::Core::GetFileSystem().LastError() != NLS::Core::kFileSystemErrorNotFound)
                error = std::make_error_code(std::errc::io_error);
        }

        return !error;
    }

    std::optional<std::string> ReadTextFile(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            return std::nullopt;

        file.seekg(0, std::ios::end);
        const auto size = file.tellg();
        if (size < 0)
            return std::nullopt;
        file.seekg(0, std::ios::beg);

        std::string text(static_cast<size_t>(size), '\0');
        if (!text.empty())
            file.read(text.data(), static_cast<std::streamsize>(text.size()));
        if (!file.good() && !file.eof())
            return std::nullopt;
        return text;
    }

    std::optional<NLS::Engine::ObjectGraphDocument> ParseObjectGraphOnBackgroundThread(const std::string& text)
    {
        const auto captureToken = NLS::Base::PerformanceStageStatsCapture::GetActiveToken();
        try
        {
            auto parseFuture = std::async(std::launch::async, [captureToken, &text]() -> std::optional<NLS::Engine::ObjectGraphDocument>
            {
                NLS::Base::PerformanceStageStatsCaptureScope captureScope(captureToken);
                NLS::Base::PerformanceStageScope scope(
                    NLS::Base::PerformanceStageDomain::Unknown,
                    "SceneLoad.ParseObjectGraph",
                    NLS::Base::PerformanceStageThread::Background);
                try
                {
                    auto document = NLS::Engine::ObjectGraphReader::Read(text);
                    if (document.has_value())
                        scope.AddCounter("objectCount", document->objects.size());
                    return document;
                }
                catch (...)
                {
                    return std::nullopt;
                }
            });
            // Wait without pumping window messages; startup splash surfaces paint on their own threads.
            return parseFuture.get();
        }
        catch (...)
        {
            // Thread creation can fail under heavy load; parsing inline keeps
            // scene loading correct instead of failing the whole startup.
            try
            {
                return NLS::Engine::ObjectGraphReader::Read(text);
            }
            catch (...)
            {
                return std::nullopt;
            }
        }
    }

    uint64_t GetProcessPeakWorkingSetBytes()
    {
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS_EX counters {};
        counters.cb = sizeof(counters);
        if (GetProcessMemoryInfo(GetCurrentProcess(),
                reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
        {
            return static_cast<uint64_t>(counters.PeakWorkingSetSize);
        }
#endif
        return 0u;
    }

    std::optional<std::vector<uint8_t>> ReadBinaryFile(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            return std::nullopt;

        file.seekg(0, std::ios::end);
        const auto size = file.tellg();
        if (size < 0)
            return std::nullopt;
        file.seekg(0, std::ios::beg);

        std::vector<uint8_t> bytes(static_cast<size_t>(size));
        if (!bytes.empty())
            file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!file.good() && !file.eof())
            return std::nullopt;
        return bytes;
    }

    bool WriteBinaryFileAtomically(const std::filesystem::path& path, const std::vector<uint8_t>& bytes)
    {
        std::error_code error;
        if (path.has_parent_path())
            // The result was never read here -- `error` is overwritten by the next call -- so the bool is dropped.
            (void)NLS::Core::GetFileSystem().CreatePath(path.parent_path().string(), nullptr);

        const auto temporaryPath = path.string() + ".tmp";
        {
            std::ofstream file(temporaryPath, std::ios::binary | std::ios::trunc);
            if (!file)
                return false;
            if (!bytes.empty())
                file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!file.good())
                return false;
        }

        if (std::filesystem::exists(path, error))
            (void)NLS::Core::GetFileSystem().Delete(path.string(), /*recurse=*/false);

        // `error` was overwritten by the rename below in the original; AtomicMove reports through its own
        // diagnostics, so the stale result from `exists` must be cleared explicitly to keep `return !error` honest.
        error.clear();
        std::string moveDiagnostics;
        if (!NLS::Core::GetFileSystem().AtomicMove(temporaryPath, path.string(), &moveDiagnostics))
        {
            // The failure channel stays `error` because `return !error` below is what the caller reads. Both calls
            // map a real failure back into it, and "absent" keeps its old meaning of not being a failure.
            error.clear();
            std::string copyDiagnostics;
            if (!NLS::Core::GetFileSystem().Copy(temporaryPath, path.string(),
                    NLS::Core::CopyOverwritePolicy::kOverwrite, &copyDiagnostics))
                error = std::make_error_code(std::errc::io_error);
            if (!NLS::Core::GetFileSystem().Delete(temporaryPath, /*recurse=*/false) &&
                NLS::Core::GetFileSystem().LastError() != NLS::Core::kFileSystemErrorNotFound)
                error = std::make_error_code(std::errc::io_error);
        }

        return !error;
    }

    uint64_t HashPathForCacheKey(const std::string& text)
    {
        uint64_t hash = 14695981039346656037ull;
        for (const unsigned char value : text)
        {
            hash ^= value;
            hash *= 1099511628211ull;
        }
        return hash;
    }

    std::string ToFixedHex(const uint64_t value)
    {
        constexpr char kDigits[] = "0123456789abcdef";
        std::string text(16u, '0');
        for (size_t index = 0u; index < text.size(); ++index)
        {
            const auto shift = static_cast<uint32_t>((text.size() - index - 1u) * 4u);
            text[index] = kDigits[(value >> shift) & 0x0full];
        }
        return text;
    }

    std::optional<SceneObjectGraphSourceStamp> GetSceneObjectGraphSourceStamp(const std::filesystem::path& path)
    {
        std::error_code error;
        const auto size = std::filesystem::file_size(path, error);
        if (error)
            return std::nullopt;

        const auto writeTime = std::filesystem::last_write_time(path, error);
        if (error)
            return std::nullopt;

        return SceneObjectGraphSourceStamp{
            size,
            static_cast<int64_t>(writeTime.time_since_epoch().count())
        };
    }

    std::filesystem::path ResolveSceneObjectGraphCachePath(const std::filesystem::path& scenePath)
    {
        std::error_code error;
        const auto absolutePath = std::filesystem::absolute(scenePath, error).lexically_normal();
        const auto key = ToFixedHex(HashPathForCacheKey(absolutePath.generic_string()));

        for (auto parent = absolutePath.parent_path(); !parent.empty(); parent = parent.parent_path())
        {
            if (parent.filename() == "Assets")
            {
                return parent.parent_path() /
                    "Library" /
                    "SceneObjectGraphCache" /
                    (key + ".nogc");
            }

            if (parent == parent.parent_path())
                break;
        }

        return absolutePath.parent_path() /
            ".nullus_scene_cache" /
            (absolutePath.filename().string() + "." + key + ".nogc");
    }

    class SceneObjectGraphCacheReader
    {
    public:
        SceneObjectGraphCacheReader(const uint8_t* input, const size_t inputSize)
            : data(input)
            , size(inputSize)
        {
        }

        std::optional<NLS::Engine::ObjectGraphDocument> Read(const SceneObjectGraphSourceStamp& stamp)
        {
            if (!ReadMagic())
                return std::nullopt;

            uint32_t version = 0u;
            uint64_t sourceSize = 0u;
            int64_t sourceWriteTime = 0;
            uint32_t payloadSize = 0u;
            if (!ReadU32(version) ||
                version != kSceneObjectGraphCacheVersion ||
                !ReadU64(sourceSize) ||
                !ReadI64(sourceWriteTime) ||
                !ReadU32(payloadSize) ||
                sourceSize != stamp.fileSize ||
                sourceWriteTime != stamp.writeTimeTicks ||
                Remaining() != payloadSize)
            {
                return std::nullopt;
            }

            auto document = NLS::Engine::ObjectGraphBinaryCache::Read(data + position, payloadSize);
            if (!document.has_value() || document->Validate().HasErrors())
                return std::nullopt;
            position += payloadSize;
            return document;
        }

    private:
        bool ReadMagic()
        {
            if (Remaining() < sizeof(kSceneObjectGraphCacheMagic))
                return false;
            if (std::memcmp(data + position, kSceneObjectGraphCacheMagic, sizeof(kSceneObjectGraphCacheMagic)) != 0)
                return false;
            position += sizeof(kSceneObjectGraphCacheMagic);
            return true;
        }

        bool ReadU32(uint32_t& value)
        {
            if (Remaining() < 4u)
                return false;
            value =
                static_cast<uint32_t>(data[position]) |
                (static_cast<uint32_t>(data[position + 1u]) << 8u) |
                (static_cast<uint32_t>(data[position + 2u]) << 16u) |
                (static_cast<uint32_t>(data[position + 3u]) << 24u);
            position += 4u;
            return true;
        }

        bool ReadU64(uint64_t& value)
        {
            if (Remaining() < 8u)
                return false;
            value =
                static_cast<uint64_t>(data[position]) |
                (static_cast<uint64_t>(data[position + 1u]) << 8u) |
                (static_cast<uint64_t>(data[position + 2u]) << 16u) |
                (static_cast<uint64_t>(data[position + 3u]) << 24u) |
                (static_cast<uint64_t>(data[position + 4u]) << 32u) |
                (static_cast<uint64_t>(data[position + 5u]) << 40u) |
                (static_cast<uint64_t>(data[position + 6u]) << 48u) |
                (static_cast<uint64_t>(data[position + 7u]) << 56u);
            position += 8u;
            return true;
        }

        bool ReadI64(int64_t& value)
        {
            uint64_t raw = 0u;
            if (!ReadU64(raw))
                return false;
            value = static_cast<int64_t>(raw);
            return true;
        }

        size_t Remaining() const
        {
            return size - position;
        }

        const uint8_t* data = nullptr;
        size_t size = 0u;
        size_t position = 0u;
    };

    void WriteU32(std::vector<uint8_t>& bytes, const uint32_t value)
    {
        for (uint32_t shift = 0u; shift < 32u; shift += 8u)
            bytes.push_back(static_cast<uint8_t>((value >> shift) & 0xffu));
    }

    void WriteU64(std::vector<uint8_t>& bytes, const uint64_t value)
    {
        for (uint32_t shift = 0u; shift < 64u; shift += 8u)
            bytes.push_back(static_cast<uint8_t>((value >> shift) & 0xffu));
    }

    void WriteI64(std::vector<uint8_t>& bytes, const int64_t value)
    {
        WriteU64(bytes, static_cast<uint64_t>(value));
    }

    std::optional<NLS::Engine::ObjectGraphDocument> ReadSceneObjectGraphCache(
        const std::filesystem::path& scenePath,
        const SceneObjectGraphSourceStamp& stamp,
        uint64_t& cacheByteCount)
    {
        cacheByteCount = 0u;
        const auto cachePath = ResolveSceneObjectGraphCachePath(scenePath);
        const auto bytes = ReadBinaryFile(cachePath);
        if (!bytes.has_value())
            return std::nullopt;

        cacheByteCount = bytes->size();
        return SceneObjectGraphCacheReader(bytes->data(), bytes->size()).Read(stamp);
    }

    bool WriteSceneObjectGraphCache(
        const std::filesystem::path& scenePath,
        const SceneObjectGraphSourceStamp& stamp,
        const NLS::Engine::ObjectGraphDocument& document)
    {
        const auto payload = NLS::Engine::ObjectGraphBinaryCache::Write(document);
        if (payload.empty() || payload.size() > std::numeric_limits<uint32_t>::max())
            return false;

        std::vector<uint8_t> bytes;
        bytes.reserve(sizeof(kSceneObjectGraphCacheMagic) + 4u + 8u + 8u + 4u + payload.size());
        bytes.insert(bytes.end(), std::begin(kSceneObjectGraphCacheMagic), std::end(kSceneObjectGraphCacheMagic));
        WriteU32(bytes, kSceneObjectGraphCacheVersion);
        WriteU64(bytes, stamp.fileSize);
        WriteI64(bytes, stamp.writeTimeTicks);
        WriteU32(bytes, static_cast<uint32_t>(payload.size()));
        bytes.insert(bytes.end(), payload.begin(), payload.end());

        return WriteBinaryFileAtomically(ResolveSceneObjectGraphCachePath(scenePath), bytes);
    }

    void ReportSceneLoadProgress(
        const NLS::Engine::SceneLoadProgressCallback& callback,
        const float progress,
        const std::string& message)
    {
        if (callback)
            callback({std::clamp(progress, 0.0f, 1.0f), message});
    }

    std::optional<std::string> MakeSceneManifestSourcePath(
        const std::string& assetsRoot,
        const std::string& requestedPath)
    {
        if (assetsRoot.empty() || requestedPath.empty())
            return std::nullopt;

        const std::filesystem::path root(assetsRoot);
        const std::filesystem::path requested(requestedPath);
        if (requested.is_absolute())
            return std::nullopt;

        const auto normalizedRoot = root.lexically_normal();
        const auto candidate = (normalizedRoot / requested).lexically_normal();
        const auto relative = candidate.lexically_relative(normalizedRoot);
        if (relative.empty() || relative == "." || relative.is_absolute())
            return std::nullopt;
        for (const auto& component : relative)
            if (component == "..")
                return std::nullopt;

        // Runtime manifests use project-relative `Assets/...` paths, while the
        // SceneManager receives an absolute project Assets directory.
        std::filesystem::path manifestRoot;
        bool insideAssets = false;
        for (const auto& component : normalizedRoot)
        {
            if (component == "Assets")
            {
                manifestRoot = component;
                insideAssets = true;
            }
            else if (insideAssets)
            {
                manifestRoot /= component;
            }
        }
        if (!insideAssets)
            return std::nullopt;

        const auto sourcePath = (manifestRoot / relative).lexically_normal().generic_string();
        if (!sourcePath.starts_with("Assets/"))
            return std::nullopt;
        return sourcePath;
    }
}

using namespace NLS;
using namespace NLS::Engine;

namespace
{
    void PopulateEmptyLightedScene(class Scene& scene)
    {
        auto& directionalLightGo = scene.CreateGameObject("Directional Light");
        auto directionalLight = directionalLightGo.AddComponent<Engine::LightComponent>();
        if (directionalLight)
        {
            directionalLight->SetLightType(Render::ELightType::DIRECTIONAL);
            directionalLight->SetIntensity(0.75f);
        }
        if (auto tr = directionalLightGo.GetTransform())
        {
            tr->SetLocalPosition({0.0f, 10.0f, 0.0f});
            tr->SetLocalRotation(Maths::Quaternion({60.0f, 40.0f, 0.0f}));
        }

        auto& ambientLightGo = scene.CreateGameObject("Ambient Light");
        auto ambientLight = ambientLightGo.AddComponent<Engine::LightComponent>();
        if (ambientLight)
        {
            ambientLight->SetLightType(Render::ELightType::AMBIENT_SPHERE);
            ambientLight->SetRange(10000.0f);
            ambientLight->SetIntensity(0.1f);
        }

        auto& skyboxGo = scene.CreateGameObject("Skybox");
        AppendSceneManagerTrace("adding SkyBoxComponent");
        skyboxGo.AddComponent<Engine::SkyBoxComponent>();
        AppendSceneManagerTrace("SkyBoxComponent added");

        auto& camera = scene.CreateGameObject("Main Camera");
        if (auto cameraComponent = camera.AddComponent<Engine::CameraComponent>())
        {
            cameraComponent->SetClearColor({0.08f, 0.12f, 0.2f});
            cameraComponent->SetFrustumGeometryCulling(true);
        }
        if (auto tr = camera.GetTransform())
        {
            tr->SetLocalPosition({0.0f, 0.0f, 0.0f});
            tr->SetLocalRotation(Maths::Quaternion::Identity);
        }
    }
}

SceneManager::SceneManager(const std::string& p_sceneRootFolder)
    : m_sceneRootFolder(p_sceneRootFolder)
{
    LoadEmptyScene();
}

SceneManager::~SceneManager()
{
    if (IsPlaySandboxActive())
    {
        std::string sandboxError;
        static_cast<void>(DiscardPlaySandbox(&sandboxError));
    }
    UnloadCurrentScene();
}

void SceneManager::Update()
{
    if (m_currentScene && (m_currentScene->IsPhysicsMutationDeferred() || m_currentScene->IsPhysicsSynchronizing())) return;
    if (m_delayedLoadCall)
    {
        auto load=std::move(m_delayedLoadCall);
        m_delayedLoadCall = {};
        load();
    }
}

void SceneManager::LoadAndPlayDelayed(const std::string& p_path, bool p_absolute)
{
    m_delayedLoadCall = [this, p_path, p_absolute]
    {
        std::string previousSourcePath = GetCurrentSceneSourcePath();
        if (!LoadScene(p_path, p_absolute))
            return;
        StoreCurrentSceneSourcePath(previousSourcePath);
        if (auto* scene = GetCurrentScene())
            scene->Play();
    };
}

bool SceneManager::BeginPlaySandbox(std::string* p_error, bool preloadReferences)
{
    if (m_currentScene && (m_currentScene->IsPhysicsMutationDeferred() || m_currentScene->IsPhysicsSynchronizing()))
    {
        if (p_error) *p_error="Cannot begin a Play sandbox during physics callbacks or synchronization.";
        return false;
    }
    if (IsPlaySandboxActive())
    {
        if (p_error)
            *p_error = "A Play scene sandbox is already active.";
        return false;
    }

    if (!m_currentScene)
    {
        if (p_error)
            *p_error = "There is no Edit scene to clone for Play mode.";
        return false;
    }

    if (m_currentScene->IsPlaying())
    {
        if (p_error)
            *p_error = "The current scene is already running and cannot become an Edit scene sandbox.";
        return false;
    }

    // Build the entire clone before publishing it as the current scene. An
    // invalid graph or failed instantiation therefore leaves Edit untouched.
    const auto document = Engine::ObjectGraphSerializer::SerializeScene(*m_currentScene);
    if (document.Validate().HasErrors())
    {
        if (p_error)
            *p_error = "The current Edit scene could not be serialized for Play mode.";
        return false;
    }

    struct PlayRead
    {
        Engine::AssetLoadService* service = nullptr;
        ~PlayRead()
        {
            if (service)
                service->EndManifestRead();
        }
    } read;
    const bool preload = preloadReferences && !Engine::PathNamePersistentManager::Active();
    if (preload)
    {
        auto* assets = Core::ServiceLocator::Contains<Engine::AssetLoadService>() ? &Core::ServiceLocator::Get<Engine::AssetLoadService>() : nullptr;
        if (!assets || !assets->BeginManifestRead())
        {
            if (p_error)
                *p_error = "Play reference preloading requires an active editor asset publication.";
            return false;
        }
        read.service = assets;
        std::string error;
        if (!assets->PreloadPlayReferences(document, error))
        {
            if (p_error)
                *p_error = std::move(error);
            return false;
        }
    }

    Engine::LoadPolicy policy;
    policy.deferAssetReferenceResolution = !preload;
    policy.invalidReferencePolicy = Engine::InvalidReferencePolicy::Preserve;
    policy.suppressGameObjectCreatedEvents = true;
    auto result = Engine::ObjectGraphInstantiator::InstantiateScene(document, policy);
    if (!result.scene)
    {
        if (p_error)
            *p_error = "The Play scene sandbox could not be instantiated from the Edit scene.";
        return false;
    }

    m_editSceneBeforePlay = m_currentScene;
    m_playSceneSandbox = std::move(result.scene);
    m_currentScene = m_playSceneSandbox.get();
    std::replace(m_sceneOrder.begin(), m_sceneOrder.end(), m_editSceneBeforePlay, m_currentScene);
    m_playSandboxDirty = false;

    // This is a view activation, not a disk load. In particular, do not emit
    // SceneLoadSucceededEvent: EditorUndoService treats that as a real scene
    // replacement and clears the global history.
    SceneLoadEvent.Invoke();
    return true;
}

bool SceneManager::ReplacePlaySandbox(std::unique_ptr<Scene> p_replacement, std::string* p_error)
{
    if (m_currentScene && (m_currentScene->IsPhysicsMutationDeferred() || m_currentScene->IsPhysicsSynchronizing()))
    {
        if (p_error) *p_error="Cannot replace a scene during physics callbacks or synchronization; queue a delayed scene load.";
        return false;
    }
    if (!p_replacement)
    {
        if (p_error)
            *p_error = "A replacement Play scene sandbox is required.";
        return false;
    }

    if (!IsPlaySandboxActive() ||
        m_currentScene != m_playSceneSandbox.get() ||
        !m_editSceneBeforePlay)
    {
        if (p_error)
            *p_error = "The active Play scene sandbox lifecycle is inconsistent.";
        return false;
    }

    const bool wasPlaying = m_playSceneSandbox->IsPlaying();
    if (wasPlaying)
        m_playSceneSandbox->Stop();

    auto previousSandbox = std::move(m_playSceneSandbox);
    SceneRemovingEvent.Invoke(*previousSandbox);
    m_playSceneSandbox = std::move(p_replacement);
    m_currentScene = m_playSceneSandbox.get();
    std::replace(m_sceneOrder.begin(), m_sceneOrder.end(), previousSandbox.get(), m_currentScene);
    SceneAddedEvent.Invoke(*m_currentScene);
    m_playSandboxDirty = false;
    // Bind host services and script runtimes before Awake on the replacement.
    SceneLoadEvent.Invoke();
    if (wasPlaying)
        m_playSceneSandbox->Play();

    // Destruction callbacks must observe another Play scene, never the
    // suspended Edit scene. The event below then rebuilds editor views from
    // the replacement without emitting a successful disk-load notification.
    previousSandbox.reset();
    return true;
}

bool SceneManager::DiscardPlaySandbox(std::string* p_error)
{
    if (m_currentScene && (m_currentScene->IsPhysicsMutationDeferred() || m_currentScene->IsPhysicsSynchronizing()))
    {
        if (p_error) *p_error="Cannot discard a scene during physics callbacks or synchronization; stop after the callback returns.";
        return false;
    }
    if (!IsPlaySandboxActive())
    {
        if (p_error)
            *p_error = "There is no active Play scene sandbox to discard.";
        return false;
    }

    if (m_currentScene != m_playSceneSandbox.get() || !m_editSceneBeforePlay)
    {
        if (p_error)
            *p_error = "The Play scene sandbox lifecycle is inconsistent.";
        return false;
    }

    auto sandbox = std::move(m_playSceneSandbox);
    if (sandbox->IsPlaying())
        sandbox->Stop();

    // Publish the suspended Edit scene before sandbox destruction so every
    // destruction callback resolves the current scene to the durable state.
    m_currentScene = m_editSceneBeforePlay;
    std::replace(m_sceneOrder.begin(), m_sceneOrder.end(), sandbox.get(), m_currentScene);
    m_editSceneBeforePlay = nullptr;
    m_playSandboxDirty = false;
    SceneRemovingEvent.Invoke(*sandbox);
    sandbox.reset();

    // Mirror the activation notification used by existing editor views without
    // announcing a successful disk load or unloading the retained Edit scene.
    SceneLoadEvent.Invoke();
    return true;
}

bool SceneManager::IsPlaySandboxActive() const
{
    return m_playSceneSandbox != nullptr;
}

void SceneManager::LoadEmptyScene()
{
    if (m_currentScene && (m_currentScene->IsPhysicsMutationDeferred() || m_currentScene->IsPhysicsSynchronizing())) return;
    if (IsPlaySandboxActive())
    {
        auto replacement = std::make_unique<Scene>();
        std::string sandboxError;
        if (!ReplacePlaySandbox(std::move(replacement), &sandboxError))
            return;
        return;
    }

    UnloadCurrentScene();
    m_lastLoadedSceneDocument.reset();

    m_currentScene = new Scene();
    m_currentSceneSessionId = ++m_nextSceneSessionId;
    m_sceneOrder.push_back(m_currentScene);
    MarkCurrentSceneClean();

    SceneLoadEvent.Invoke();
    SceneLoadSucceededEvent.Invoke();
    LoadedScenesChangedEvent.Invoke();
}

void SceneManager::LoadEmptyLightedScene()
{
    if (m_currentScene && (m_currentScene->IsPhysicsMutationDeferred() || m_currentScene->IsPhysicsSynchronizing())) return;
    AppendSceneManagerTrace("LoadEmptyLightedScene begin");
    if (IsPlaySandboxActive())
    {
        auto replacement = std::make_unique<Scene>();
        PopulateEmptyLightedScene(*replacement);
        std::string sandboxError;
        if (!ReplacePlaySandbox(std::move(replacement), &sandboxError))
            return;
        AppendSceneManagerTrace("LoadEmptyLightedScene end");
        return;
    }

    UnloadCurrentScene();
    m_lastLoadedSceneDocument.reset();

    m_currentScene = new Scene();
    m_currentSceneSessionId = ++m_nextSceneSessionId;
    m_sceneOrder.push_back(m_currentScene);
    MarkCurrentSceneClean();

    SceneLoadEvent.Invoke();
    PopulateEmptyLightedScene(*m_currentScene);

    AppendSceneManagerTrace("LoadEmptyLightedScene end");
    SceneLoadSucceededEvent.Invoke();
    LoadedScenesChangedEvent.Invoke();
}

bool SceneManager::LoadScene(const std::string& p_path, bool p_absolute)
{
    return LoadScene(p_path, p_absolute, {});
}

bool SceneManager::LoadScene(
    const std::string& p_path,
    bool p_absolute,
    const SceneLoadProgressCallback& p_progressCallback)
{
    if (m_currentScene && (m_currentScene->IsPhysicsMutationDeferred() || m_currentScene->IsPhysicsSynchronizing())) return false;
    namespace Profiling = Base;

    const bool replacingPlaySandbox = IsPlaySandboxActive();

    std::string completePath = (p_absolute ? "" : m_sceneRootFolder) + p_path;
    const auto scenePath = std::filesystem::path(completePath);
    const auto sourceStamp = GetSceneObjectGraphSourceStamp(scenePath);
    if (!sourceStamp.has_value())
        return false;

    ReportSceneLoadProgress(p_progressCallback, 0.08f, "Checking scene object graph cache");
    std::optional<Engine::ObjectGraphDocument> document;
    {
        Profiling::PerformanceStageScope scope(
            Profiling::PerformanceStageDomain::Unknown,
            "SceneLoad.ReadObjectGraphCache",
            Profiling::PerformanceStageThread::Main);
        uint64_t cacheByteCount = 0u;
        document = ReadSceneObjectGraphCache(scenePath, *sourceStamp, cacheByteCount);
        scope.AddCounter("cacheByteCount", cacheByteCount);
        scope.AddCounter("cacheHitCount", document.has_value() ? 1u : 0u);
    }

    std::optional<std::string> fileText;
    if (!document.has_value())
    {
        ReportSceneLoadProgress(p_progressCallback, 0.02f, "Reading scene file");
        {
            Profiling::PerformanceStageScope scope(
                Profiling::PerformanceStageDomain::Unknown,
                "SceneLoad.ReadSceneFile",
                Profiling::PerformanceStageThread::Main);
            fileText = ReadTextFile(completePath);
            if (fileText.has_value())
                scope.AddCounter("byteCount", fileText->size());
        }
        if (!fileText.has_value())
            return false;
    }

    if (!document.has_value())
    {
        ReportSceneLoadProgress(p_progressCallback, 0.12f, "Parsing scene object graph");
        document = ParseObjectGraphOnBackgroundThread(*fileText);
    }
    if (!replacingPlaySandbox)
        m_lastLoadedSceneDocument.reset();
    if (!document.has_value() || document->format != "Nullus.ObjectGraph.Scene")
        return false;

    if (fileText.has_value())
    {
        Profiling::PerformanceStageScope scope(
            Profiling::PerformanceStageDomain::Unknown,
            "SceneLoad.WriteObjectGraphCache",
            Profiling::PerformanceStageThread::Main);
        const auto postParseStamp = GetSceneObjectGraphSourceStamp(scenePath);
        const bool canWriteCache = postParseStamp.has_value() && *postParseStamp == *sourceStamp;
        scope.AddCounter("cacheWriteSuccessCount", canWriteCache && WriteSceneObjectGraphCache(scenePath, *sourceStamp, *document) ? 1u : 0u);
        scope.AddCounter("objectCount", document->objects.size());
    }

    if (!replacingPlaySandbox)
    {
        ReportSceneLoadProgress(p_progressCallback, 0.20f, "Unloading previous scene");
        Profiling::PerformanceStageScope scope(
            Profiling::PerformanceStageDomain::Unknown,
            "SceneLoad.UnloadPreviousScene",
            Profiling::PerformanceStageThread::Main);
        UnloadCurrentScene();
    }
    else
    {
        ReportSceneLoadProgress(p_progressCallback, 0.20f, "Preparing replacement Play scene");
    }

    Engine::LoadPolicy loadPolicy;
    loadPolicy.deferAssetReferenceResolution = true;
    loadPolicy.invalidReferencePolicy = Engine::InvalidReferencePolicy::Preserve;
    loadPolicy.suppressGameObjectCreatedEvents = replacingPlaySandbox;
    Engine::SceneInstantiationResult sceneResult;
    {
        Profiling::PerformanceStageScope scope(
            Profiling::PerformanceStageDomain::Unknown,
            "SceneLoad.InstantiateScene",
            Profiling::PerformanceStageThread::Main);
        scope.AddCounter("objectCount", document->objects.size());
        scope.AddCounter("documentValidationCount", 1u);
        Engine::InstantiationProgressCallback instantiationProgressCallback;
        if (p_progressCallback)
        {
            instantiationProgressCallback = [&p_progressCallback](
                const Engine::InstantiationProgress& progress)
            {
                ReportSceneLoadProgress(
                    p_progressCallback,
                    0.20f + progress.normalizedProgress * 0.70f,
                    progress.message);
            };
        }
        sceneResult = Engine::ObjectGraphInstantiator::InstantiateScene(
            *document,
            loadPolicy,
            instantiationProgressCallback);
        scope.AddCounter("progressCallbackEnabledCount", instantiationProgressCallback ? 1u : 0u);
        scope.AddCounter("successCount", sceneResult.scene ? 1u : 0u);
    }
    auto& scene = sceneResult.scene;
    if (!scene)
    {
        if (replacingPlaySandbox)
            return false;

        m_currentScene = new Scene();
        m_currentSceneSessionId = ++m_nextSceneSessionId;
        m_sceneOrder.push_back(m_currentScene);
        m_lastLoadedSceneDocument.reset();
        {
            Profiling::PerformanceStageScope scope(
                Profiling::PerformanceStageDomain::Unknown,
                "SceneLoad.SceneLoadEvent",
                Profiling::PerformanceStageThread::Main);
            SceneLoadEvent.Invoke();
        }
        MarkCurrentSceneClean();
        LoadedScenesChangedEvent.Invoke();
        return false;
    }

    if (replacingPlaySandbox)
    {
        std::string sandboxError;
        if (!ReplacePlaySandbox(std::move(scene), &sandboxError))
            return false;

        ReportSceneLoadProgress(p_progressCallback, 1.0f, "Scene loaded");
        return true;
    }

    m_currentScene = scene.release();
    m_currentSceneSessionId = ++m_nextSceneSessionId;
    m_sceneOrder.push_back(m_currentScene);
    m_lastLoadedSceneDocument = std::move(*document);
    ReportSceneLoadProgress(p_progressCallback, 0.92f, "Activating loaded scene");
    {
        Profiling::PerformanceStageScope scope(
            Profiling::PerformanceStageDomain::Unknown,
            "SceneLoad.SceneLoadEvent",
            Profiling::PerformanceStageThread::Main);
        SceneLoadEvent.Invoke();
    }
    {
        Profiling::PerformanceStageScope scope(
            Profiling::PerformanceStageDomain::Unknown,
            "SceneLoad.StoreScenePath",
            Profiling::PerformanceStageThread::Main);
        StoreCurrentSceneSourcePath(completePath);
        MarkCurrentSceneClean();
    }
    SceneLoadSucceededEvent.Invoke();
    LoadedScenesChangedEvent.Invoke();
    if (const uint64_t peakBytes = GetProcessPeakWorkingSetBytes(); peakBytes > 0u)
    {
        NLS_LOG_INFO("[Startup] SceneLoad peakWorkingSetBytes=" + std::to_string(peakBytes));
    }
    ReportSceneLoadProgress(p_progressCallback, 1.0f, "Scene loaded");
    return true;
}

SceneManager::AdditionalScene SceneManager::TakeCurrentSceneForTransfer()
{
    AdditionalScene record;
    if (!m_currentScene)
        return record;

    record.scene.reset(m_currentScene);
    record.sourcePath = m_currentSceneSourcePath;
    record.loadedFromDisk = m_currentSceneLoadedFromPath;
    record.dirty = m_currentSceneDirty;
    record.sessionId = m_currentSceneSessionId;
    record.lastLoadedDocument = std::move(m_lastLoadedSceneDocument);
    record.name = record.sourcePath.empty()
        ? "Untitled Scene"
        : std::filesystem::path(record.sourcePath).stem().string();
    if (record.name.empty())
        record.name = "Untitled Scene";

    std::erase(m_sceneOrder, m_currentScene);
    m_currentScene = nullptr;
    m_currentSceneSessionId = 0u;
    ForgetCurrentSceneSourcePath();
    MarkCurrentSceneClean();
    return record;
}

SceneManager::AdditionalScene* SceneManager::FindAdditionalScene(const Scene& scene)
{
    const auto found = std::find_if(m_additionalScenes.begin(), m_additionalScenes.end(), [&scene](const auto& entry) {
        return entry.scene.get() == &scene;
    });
    return found == m_additionalScenes.end() ? nullptr : &*found;
}

const SceneManager::AdditionalScene* SceneManager::FindAdditionalScene(const Scene& scene) const
{
    const auto found = std::find_if(m_additionalScenes.begin(), m_additionalScenes.end(), [&scene](const auto& entry) {
        return entry.scene.get() == &scene;
    });
    return found == m_additionalScenes.end() ? nullptr : &*found;
}

bool SceneManager::LoadSceneAdditive(
    const std::string& p_path,
    const bool p_absolute,
    const SceneLoadProgressCallback& p_progressCallback)
{
    if (p_path.empty() || IsPlaySandboxActive())
        return false;
    for (const auto* scene : m_sceneOrder)
    {
        if (scene == nullptr)
            continue;
        if (GetSceneSourcePath(*scene) == ((p_absolute ? std::string{} : m_sceneRootFolder) + p_path))
            return false;
        if (scene->IsPhysicsMutationDeferred() || scene->IsPhysicsSynchronizing())
            return false;
    }

    SceneManager staging(m_sceneRootFolder);
    if (!staging.LoadScene(p_path, p_absolute, p_progressCallback))
        return false;

    auto record = staging.TakeCurrentSceneForTransfer();
    if (!record.scene)
        return false;
    record.sessionId = ++m_nextSceneSessionId;
    auto* addedScene = record.scene.get();
    m_sceneOrder.push_back(addedScene);
    m_additionalScenes.push_back(std::move(record));
    SceneAddedEvent.Invoke(*addedScene);
    LoadedScenesChangedEvent.Invoke();
    return true;
}

Scene& SceneManager::CreateEmptyAdditiveScene(std::string name)
{
    if (IsPlaySandboxActive())
        throw std::logic_error("Cannot add an editor scene while the Play sandbox is active.");
    if (name.empty())
    {
        std::size_t suffix = m_sceneOrder.size() + 1u;
        name = "Untitled Scene " + std::to_string(suffix);
    }
    AdditionalScene record;
    record.scene = std::make_unique<Scene>();
    record.name = std::move(name);
    record.sessionId = ++m_nextSceneSessionId;
    auto* created = record.scene.get();
    m_sceneOrder.push_back(created);
    m_additionalScenes.push_back(std::move(record));
    SceneAddedEvent.Invoke(*created);
    LoadedScenesChangedEvent.Invoke();
    return *created;
}

std::vector<LoadedSceneInfo> SceneManager::GetLoadedScenes() const
{
    std::vector<LoadedSceneInfo> scenes;
    scenes.reserve(m_sceneOrder.size());
    for (const auto* scene : m_sceneOrder)
    {
        if (scene == nullptr)
            continue;
        if (scene == m_currentScene)
        {
            auto name = m_currentSceneSourcePath.empty()
                ? std::string("Untitled Scene")
                : std::filesystem::path(m_currentSceneSourcePath).stem().string();
            if (name.empty()) name = "Untitled Scene";
            scenes.push_back({const_cast<Scene*>(scene), std::move(name), m_currentSceneSourcePath,
                m_currentSceneSessionId, m_currentSceneLoadedFromPath, m_currentSceneDirty, true});
            continue;
        }
        if (const auto* entry = FindAdditionalScene(*scene))
            scenes.push_back({entry->scene.get(), entry->name, entry->sourcePath, entry->sessionId,
                entry->loadedFromDisk, entry->dirty, false});
    }
    return scenes;
}

bool SceneManager::IsLoadedScene(const Scene& scene) const
{
    return &scene == m_currentScene || FindAdditionalScene(scene) != nullptr;
}

std::string SceneManager::GetSceneSourcePath(const Scene& scene) const
{
    if (&scene == m_currentScene)
        return m_currentSceneSourcePath;
    if (const auto* entry = FindAdditionalScene(scene))
        return entry->sourcePath;
    return {};
}

bool SceneManager::HasUnsavedSceneChanges(const Scene& scene) const
{
    if (&scene == m_currentScene)
        return m_currentSceneDirty;
    if (const auto* entry = FindAdditionalScene(scene))
        return entry->dirty;
    return false;
}

uint64_t SceneManager::GetSceneSessionId(const Scene& scene) const
{
    if (&scene == m_currentScene)
        return m_currentSceneSessionId;
    if (const auto* entry = FindAdditionalScene(scene))
        return entry->sessionId;
    return 0u;
}

void SceneManager::MarkSceneDirty(Scene& scene)
{
    if (&scene == m_currentScene)
    {
        MarkCurrentSceneDirty();
        return;
    }
    if (auto* entry = FindAdditionalScene(scene))
    {
        scene.MarkRenderContentChanged();
        if (!entry->dirty)
        {
            entry->dirty = true;
            SceneDirtyStateChangedEvent.Invoke(scene, true);
        }
    }
}

void SceneManager::MarkSceneClean(Scene& scene)
{
    if (&scene == m_currentScene)
    {
        MarkCurrentSceneClean();
        return;
    }
    if (auto* entry = FindAdditionalScene(scene); entry && entry->dirty)
    {
        entry->dirty = false;
        SceneDirtyStateChangedEvent.Invoke(scene, false);
    }
}

bool SceneManager::SaveScene(Scene& scene, const std::string& path)
{
    if (&scene == m_currentScene)
        return SaveCurrentScene(path);
    auto* entry = FindAdditionalScene(scene);
    if (entry == nullptr || IsPlaySandboxActive() || path.empty() || !SaveSceneToPath(scene, path))
        return false;
    MarkSceneSaved(scene, path);
    return true;
}

void SceneManager::MarkSceneSaved(Scene& scene, const std::string& path)
{
    if (path.empty())
        return;
    if (&scene == m_currentScene)
    {
        StoreCurrentSceneSourcePath(path);
        MarkCurrentSceneClean();
        return;
    }
    auto* entry = FindAdditionalScene(scene);
    if (!entry)
        return;
    const bool wasDirty = entry->dirty;
    entry->sourcePath = path;
    entry->name = std::filesystem::path(path).stem().string();
    if (entry->name.empty()) entry->name = "Untitled Scene";
    entry->loadedFromDisk = true;
    entry->dirty = false;
    if (wasDirty)
        SceneDirtyStateChangedEvent.Invoke(scene, false);
    LoadedScenesChangedEvent.Invoke();
}

bool SceneManager::SetActiveScene(Scene& scene)
{
    if (&scene == m_currentScene)
        return true;
    if (IsPlaySandboxActive() || !m_currentScene ||
        m_currentScene->IsPhysicsMutationDeferred() || m_currentScene->IsPhysicsSynchronizing())
        return false;

    const auto found = std::find_if(m_additionalScenes.begin(), m_additionalScenes.end(), [&scene](const auto& entry) {
        return entry.scene.get() == &scene;
    });
    if (found == m_additionalScenes.end() || scene.IsPhysicsMutationDeferred() || scene.IsPhysicsSynchronizing())
        return false;

    const auto oldPath = m_currentSceneSourcePath;
    const auto oldDirty = m_currentSceneDirty;
    AdditionalScene previous;
    previous.scene.reset(m_currentScene);
    previous.sourcePath = std::move(m_currentSceneSourcePath);
    previous.loadedFromDisk = m_currentSceneLoadedFromPath;
    previous.dirty = m_currentSceneDirty;
    previous.sessionId = m_currentSceneSessionId;
    previous.lastLoadedDocument = std::move(m_lastLoadedSceneDocument);
    previous.name = previous.sourcePath.empty()
        ? "Untitled Scene"
        : std::filesystem::path(previous.sourcePath).stem().string();
    if (previous.name.empty()) previous.name = "Untitled Scene";

    auto next = std::move(*found);
    m_additionalScenes.erase(found);
    m_currentScene = next.scene.release();
    m_currentSceneSourcePath = std::move(next.sourcePath);
    m_currentSceneLoadedFromPath = next.loadedFromDisk;
    m_currentSceneDirty = next.dirty;
    m_currentSceneSessionId = next.sessionId;
    m_lastLoadedSceneDocument = std::move(next.lastLoadedDocument);
    m_additionalScenes.push_back(std::move(previous));

    if (oldPath != m_currentSceneSourcePath)
        CurrentSceneSourcePathChangedEvent.Invoke(m_currentSceneSourcePath);
    if (oldDirty != m_currentSceneDirty)
        CurrentSceneDirtyStateChangedEvent.Invoke(m_currentSceneDirty);
    SceneLoadEvent.Invoke();
    LoadedScenesChangedEvent.Invoke();
    return true;
}

bool SceneManager::UnloadScene(Scene& scene)
{
    if (IsPlaySandboxActive() || scene.IsPhysicsMutationDeferred() || scene.IsPhysicsSynchronizing())
        return false;
    if (&scene == m_currentScene)
    {
        if (m_additionalScenes.empty())
        {
            UnloadCurrentScene();
            return m_currentScene == nullptr;
        }
        auto* replacement = m_additionalScenes.back().scene.get();
        if (!replacement || !SetActiveScene(*replacement))
            return false;
    }
    const auto found = std::find_if(m_additionalScenes.begin(), m_additionalScenes.end(), [&scene](const auto& entry) {
        return entry.scene.get() == &scene;
    });
    if (found == m_additionalScenes.end())
        return false;
    SceneRemovingEvent.Invoke(scene);
    std::erase(m_sceneOrder, &scene);
    m_additionalScenes.erase(found);
    SceneUnloadEvent.Invoke();
    LoadedScenesChangedEvent.Invoke();
    return true;
}

std::optional<ObjectGraphDocument> NLS::Engine::ReadSceneAsset(
    const AssetLoadService& assets, const RuntimeAssetRef& reference, std::string& error)
{
    AssetLoadError loadError;
    const auto loaded = assets.LoadArtifact(reference, loadError, Core::ArtifactType::Scene, "scene");
    if (!loaded)
    {
        error = std::move(loadError.message);
        return {};
    }
    auto document = ReadObjectGraphArtifact(loaded->container.payload);
    if (!document || document->format != "Nullus.ObjectGraph.Scene")
    {
        error = "Scene artifact contains an invalid scene object graph.";
        return {};
    }
    error.clear();
    return document;
}

bool SceneManager::LoadSceneAsset(
    AssetLoadService& assets,
    const RuntimeAssetRef& reference,
    const SceneLoadProgressCallback& progressCallback)
{
    const auto database = assets.BeginManifestRead();
    if (!database)
        return false;
    struct ManifestReadGuard
    {
        AssetLoadService& assets;
        ~ManifestReadGuard() { assets.EndManifestRead(); }
    } manifestRead{assets};
    return LoadPublishedScene(*database, &assets, reference, progressCallback);
}

bool SceneManager::LoadSceneAsset(
    const RuntimeAssetDatabase& database,
    const RuntimeAssetRef& reference,
    const SceneLoadProgressCallback& progressCallback)
{
    return database.PlayerFiles() && LoadPublishedScene(database, nullptr, reference, progressCallback);
}

bool SceneManager::LoadPublishedScene(
    const RuntimeAssetDatabase& database, const AssetLoadService* development,
    const RuntimeAssetRef& reference, const SceneLoadProgressCallback& progressCallback)
{
    if (m_currentScene && (m_currentScene->IsPhysicsMutationDeferred() || m_currentScene->IsPhysicsSynchronizing()))
        return false;
    const bool replacingPlaySandbox = IsPlaySandboxActive();
    const auto* sceneEntry = database.Resolve(reference);
    if (!sceneEntry || sceneEntry->artifactType != Core::ArtifactType::Scene)
        return false;
    const auto read = [&](const RuntimeAssetManifestEntry& entry, std::string& error) -> std::optional<ObjectGraphDocument>
    {
        if (const auto* files = database.PlayerFiles())
        {
            const auto file = files->Read(entry.Reference(), entry.artifactType, error);
            return file ? ReadObjectGraphArtifact(file->payload) : std::nullopt;
        }
        if (!development)
            return std::nullopt;
        AssetLoadError failure;
        const auto artifact = development->LoadArtifact(entry.Reference(), failure, entry.artifactType, entry.loaderId);
        if (!artifact)
        {
            error = std::move(failure.message);
            return std::nullopt;
        }
        return ReadObjectGraphArtifact(artifact->container.payload);
    };
    std::string sceneError;
    auto document = read(*sceneEntry, sceneError);
    if (!document || document->format != "Nullus.ObjectGraph.Scene")
        return false;
    const PrefabGraphResolver prefabResolver =
        [&](const ObjectIdentifier& identifier, std::string& error) -> std::optional<ObjectGraphDocument>
    {
        const auto* entry = database.ResolveObject(identifier);
        if (!entry || entry->artifactType != Core::ArtifactType::Prefab)
        {
            error = "Scene artifact references a missing cooked Prefab.";
            return std::nullopt;
        }
        auto prefab = read(*entry, error);
        if (!prefab || prefab->format != "Nullus.ObjectGraph.Prefab")
        {
            if (error.empty())
                error = "Cooked Prefab artifact contains an invalid ObjectGraph document.";
            return std::nullopt;
        }
        return prefab;
    };

    std::string expansionError;
    if (!ExpandPrefabInstances(*document, prefabResolver, expansionError))
        return false;

    if (!replacingPlaySandbox)
    {
        ReportSceneLoadProgress(progressCallback, 0.20f, "Unloading previous scene");
        UnloadCurrentScene();
    }
    else
    {
        ReportSceneLoadProgress(progressCallback, 0.20f, "Preparing replacement Play scene");
    }
    LoadPolicy loadPolicy;
    loadPolicy.deferAssetReferenceResolution = true;
    loadPolicy.invalidReferencePolicy = InvalidReferencePolicy::Preserve;
    loadPolicy.suppressGameObjectCreatedEvents = replacingPlaySandbox;
    InstantiationProgressCallback instantiationProgress;
    if (progressCallback)
    {
        instantiationProgress = [&progressCallback](const InstantiationProgress& progress)
        {
            ReportSceneLoadProgress(
                progressCallback,
                0.20f + progress.normalizedProgress * 0.70f,
                progress.message);
        };
    }
    auto result = ObjectGraphInstantiator::InstantiateScene(
        *document,
        loadPolicy,
        instantiationProgress);
    if (!result.scene && replacingPlaySandbox)
        return false;

    if (!result.scene)
    {
        m_currentScene = new Scene();
        m_currentSceneSessionId = ++m_nextSceneSessionId;
        m_sceneOrder.push_back(m_currentScene);
        m_lastLoadedSceneDocument.reset();
        SceneLoadEvent.Invoke();
        MarkCurrentSceneClean();
        LoadedScenesChangedEvent.Invoke();
        return false;
    }

    if (replacingPlaySandbox)
    {
        std::string sandboxError;
        if (!ReplacePlaySandbox(std::move(result.scene), &sandboxError))
            return false;
    }
    else
    {
        m_currentScene = result.scene.release();
        m_currentSceneSessionId = ++m_nextSceneSessionId;
        m_sceneOrder.push_back(m_currentScene);
    }

    m_lastLoadedSceneDocument = std::move(*document);
    StoreCurrentSceneSourcePath(database.PlayerFiles() ? "artifact:" + sceneEntry->filePath + "#" + std::to_string(sceneEntry->localIdentifierInFile) :
                                                         "artifact:" + sceneEntry->assetId.ToString() + "/" + sceneEntry->subAssetKey);
    MarkCurrentSceneClean();
    if (!replacingPlaySandbox)
        SceneLoadEvent.Invoke();
    SceneLoadSucceededEvent.Invoke();
    LoadedScenesChangedEvent.Invoke();
    ReportSceneLoadProgress(progressCallback, 1.0f, "Scene loaded");
    return true;
}

bool SceneManager::LoadSceneAssetBySourcePath(
    AssetLoadService& assets,
    const std::string& path,
    const SceneLoadProgressCallback& progressCallback)
{
    const auto sourcePath = MakeSceneManifestSourcePath(m_sceneRootFolder, path);
    if (!sourcePath.has_value())
        return false;

    const auto database = assets.CurrentManifestSnapshot();
    if (!database)
        return false;
    const auto* entry = database->ResolveSourcePath(*sourcePath, Core::ArtifactType::Scene);
    if (entry == nullptr)
        return false;

    return LoadSceneAsset(assets, entry->Reference(), progressCallback);
}

bool SceneManager::LoadSceneAssetBySourcePath(
    const RuntimeAssetDatabase& database,
    const std::string& path,
    const SceneLoadProgressCallback& progressCallback)
{
    const auto source = MakeSceneManifestSourcePath(m_sceneRootFolder, path);
    const auto* entry = source ? database.ResolveSourcePath(*source, Core::ArtifactType::Scene) : nullptr;
    return entry && LoadSceneAsset(database, entry->Reference(), progressCallback);
}

bool SceneManager::SaveCurrentScene(const std::string& p_path)
{
    if (IsPlaySandboxActive() || !m_currentScene || p_path.empty())
        return false;

    if (!SaveSceneToPath(*m_currentScene, p_path))
        return false;

    StoreCurrentSceneSourcePath(p_path);
    MarkCurrentSceneClean();
    return true;
}

bool SceneManager::SaveSceneToPath(const class Scene& p_scene, const std::string& p_path)
{
    if (p_scene.IsSerializationReadOnly())
    {
        NLS_LOG_ERROR("Scene save blocked: unresolved plugin component types; original serialized data has been retained.");
        return false;
    }
    if (p_path.empty())
        return false;

    const auto document = Engine::ObjectGraphSerializer::SerializeScene(p_scene);
    if (document.Validate().HasErrors())
        return false;

    return WriteTextFileAtomically(p_path, Engine::ObjectGraphWriter::Write(document));
}

void SceneManager::UnloadCurrentScene()
{
    if (m_currentScene && (m_currentScene->IsPhysicsMutationDeferred() || m_currentScene->IsPhysicsSynchronizing())) return;
    if (std::any_of(m_additionalScenes.begin(), m_additionalScenes.end(), [](const auto& entry) {
            return entry.scene && (entry.scene->IsPhysicsMutationDeferred() || entry.scene->IsPhysicsSynchronizing());
        }))
        return;
    if (IsPlaySandboxActive())
    {
        // Runtime scene replacement during Play must not expose or destroy the
        // suspended Edit scene. Keep the sandbox active with an empty runtime
        // scene; the destructor explicitly discards it before normal teardown.
        auto replacement = std::make_unique<Scene>();
        std::string sandboxError;
        static_cast<void>(ReplacePlaySandbox(std::move(replacement), &sandboxError));
        return;
    }

    const bool hadScenes = m_currentScene != nullptr || !m_additionalScenes.empty();
    for (const auto& info : GetLoadedScenes())
        if (info.scene)
            SceneRemovingEvent.Invoke(*info.scene);
    m_lastLoadedSceneDocument.reset();
    m_additionalScenes.clear();
    m_sceneOrder.clear();
    if (m_currentScene)
    {
        delete m_currentScene;
        m_currentScene = nullptr;
        SceneUnloadEvent.Invoke();
    }
    m_currentSceneSessionId = 0u;
    ForgetCurrentSceneSourcePath();
    MarkCurrentSceneClean();
    if (hadScenes && m_currentScene == nullptr)
        LoadedScenesChangedEvent.Invoke();
}

bool SceneManager::HasCurrentScene() const
{
    return m_currentScene;
}

Engine::Scene* SceneManager::GetCurrentScene() const
{
    return m_currentScene;
}

const Engine::ObjectGraphDocument* SceneManager::GetLastLoadedSceneDocument() const
{
    return m_lastLoadedSceneDocument ? &*m_lastLoadedSceneDocument : nullptr;
}

const Engine::ObjectGraphDocument* SceneManager::GetLastLoadedSceneDocument(const Scene& scene) const
{
    if (&scene == m_currentScene)
        return GetLastLoadedSceneDocument();
    const auto* entry = FindAdditionalScene(scene);
    return entry && entry->lastLoadedDocument ? &*entry->lastLoadedDocument : nullptr;
}

std::string SceneManager::GetCurrentSceneSourcePath() const
{
    return m_currentSceneSourcePath;
}

bool SceneManager::IsCurrentSceneLoadedFromDisk() const
{
    return m_currentSceneLoadedFromPath;
}

void SceneManager::StoreCurrentSceneSourcePath(const std::string& p_path)
{
    if (IsPlaySandboxActive())
        return;

    if (m_currentSceneSourcePath == p_path && m_currentSceneLoadedFromPath)
        return;

    m_currentSceneSourcePath = p_path;
    m_currentSceneLoadedFromPath = true;
    CurrentSceneSourcePathChangedEvent.Invoke(m_currentSceneSourcePath);
}

void SceneManager::ForgetCurrentSceneSourcePath()
{
    if (IsPlaySandboxActive())
        return;

    if (m_currentSceneSourcePath.empty() && !m_currentSceneLoadedFromPath)
        return;

    m_currentSceneSourcePath = "";
    m_currentSceneLoadedFromPath = false;
    CurrentSceneSourcePathChangedEvent.Invoke(m_currentSceneSourcePath);
}

void SceneManager::MarkCurrentSceneDirty()
{
    if (IsPlaySandboxActive())
    {
        if (m_currentScene)
            m_currentScene->MarkRenderContentChanged();
        m_playSandboxDirty = true;
        return;
    }

    if (m_currentScene)
        m_currentScene->MarkRenderContentChanged();

    if (m_currentSceneDirty)
        return;

    m_currentSceneDirty = true;
    CurrentSceneDirtyStateChangedEvent.Invoke(m_currentSceneDirty);
}

void SceneManager::MarkCurrentSceneClean()
{
    if (IsPlaySandboxActive())
    {
        m_playSandboxDirty = false;
        return;
    }

    if (!m_currentSceneDirty)
        return;

    m_currentSceneDirty = false;
    CurrentSceneDirtyStateChangedEvent.Invoke(m_currentSceneDirty);
}

bool SceneManager::HasUnsavedSceneChanges() const
{
    return m_currentSceneDirty;
}
