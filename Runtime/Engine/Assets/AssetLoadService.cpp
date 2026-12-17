#include "AssetLoadService.h"
#include "GpuAssetLoaders.h"
#include "Serialize/PersistentManager.h"
#include "Serialize/PathNamePersistentManager.h"
#include "Serialize/ObjectGraphDocument.h"
#include "Assets/AudioClip.h"
#include "Assets/AnimationAsset.h"
#include "Assets/SpriteAsset.h"
#include "Assets/ParticleSystemAsset.h"
#include <VFX/Authoring/VfxLibrary.h>
#include <AnimationCompiler/AnimationCompiler.h>
#include <UI/Documents/UIDocument.h>
#include <UI/Styling/UIStyleSheet.h>
#include <UI/Text/UILocalizationTable.h>

#include "Assets/ArtifactReader.h"
#include "Assets/ContentSource.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/AssetTypeRegistry.h"
#include "Assets/SerializedFile.h"
#include "Core/ResourceManagement/TextureManager.h"
#include "Core/ServiceLocator.h"
#include "Jobs/BackgroundJobQueue.h"
#include "Jobs/JobSafety.h"
#include "Jobs/JobSystem.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Resources/Texture2D.h"
#include "Reflection/TypeCreator.h"

#include <algorithm>
#include <type_traits>
#include <array>
#include <atomic>
#include <utility>
#include <unordered_set>
#include "Core/Filesystem/FileSystemQuery.h"

namespace NLS::Engine
{
struct AsyncAssetState
{
    virtual ~AsyncAssetState() = default;
    std::mutex mutex;
    std::mutex interestMutex;
    std::condition_variable preparedCondition;
    size_t interests = 0u;
    std::atomic_bool cancelled {false};
    std::atomic_bool workerFinished {false};
    std::atomic_bool jobFinished {false};
    std::atomic_bool preparationClaimed {false};
    std::atomic_bool terminal {false};
    std::shared_ptr<const RuntimeAssetDatabase> snapshot;
    RuntimeAssetManifestEntry entry;
    std::string cacheKey;
    std::string loaderId;
    std::string codecId;
    std::filesystem::path contentRoot;
    std::filesystem::path resolvedPath;
    std::shared_ptr<const LoadedArtifact> artifact;
    std::shared_ptr<void> readyResource;
    AssetLoadError error;
};

struct AsyncTextureState final : AsyncAssetState
{
    std::atomic_bool submitted {false};
    std::atomic_bool queuedInterest {false};
    std::atomic_bool synchronousTakeover {false};
    std::atomic_uint64_t managerId {0u};
    std::shared_ptr<Render::TextureArtifactData> decoded;
    std::atomic_size_t decodedBytes {0u};
};

struct AsyncAssetInterest
{
    explicit AsyncAssetInterest(std::shared_ptr<AsyncAssetState> requestState)
        : state(std::move(requestState))
    {
        std::lock_guard lock(state->interestMutex);
        if (!state->cancelled.load(std::memory_order_acquire))
        {
            ++state->interests;
            active = true;
        }
    }

    ~AsyncAssetInterest()
    {
        bool notify = false;
        {
            std::lock_guard lock(state->interestMutex);
            if (active && --state->interests == 0u)
            {
                state->cancelled.store(true, std::memory_order_release);
                notify = true;
            }
        }
        if (notify)
            state->preparedCondition.notify_all();
    }

    std::shared_ptr<AsyncAssetState> state;
    bool active = false;
};

namespace
{
// A synchronous loader may call another service, so wait cycles must be
// detected across services as well as within a single manifest session.
struct AssetThreadWait
{
    std::thread::id producerThread;
    const bool* ready = nullptr;
};
std::mutex g_assetWaitMutex;
std::unordered_map<std::thread::id, AssetThreadWait> g_assetThreadWaits;

#if defined(NLS_ENABLE_TEST_HOOKS)
std::mutex g_texturePreparationHookMutex;
std::function<void()> g_beforeTexturePreparationForTesting;
#endif

AssetLoadError MakeError(const AssetLoadErrorCode code, std::string message)
{
    return {code, std::move(message)};
}

struct AsyncAssetJob
{
    std::shared_ptr<AsyncAssetState> state;
    std::function<void()> run;
};

void RunAsyncAssetJob(void* userData)
{
    std::unique_ptr<AsyncAssetJob> job(static_cast<AsyncAssetJob*>(userData));
    try
    {
        job->run();
    }
    catch (const std::exception& exception)
    {
        std::lock_guard lock(job->state->mutex);
        job->state->error = MakeError(AssetLoadErrorCode::DecodeFailed,
            std::string("Asset preparation failed: ") + exception.what());
        job->state->workerFinished.store(true, std::memory_order_release);
    }
    catch (...)
    {
        std::lock_guard lock(job->state->mutex);
        job->state->error = MakeError(AssetLoadErrorCode::DecodeFailed, "Asset preparation failed.");
        job->state->workerFinished.store(true, std::memory_order_release);
    }
    job->state->jobFinished.store(true, std::memory_order_release);
    job->state->preparedCondition.notify_all();
}

void CancelAsyncAssetJob(void* userData)
{
    std::unique_ptr<AsyncAssetJob> job(static_cast<AsyncAssetJob*>(userData));
    if (!job->state->preparationClaimed.exchange(true, std::memory_order_acq_rel))
    {
        std::lock_guard lock(job->state->mutex);
        job->state->error = MakeError(AssetLoadErrorCode::Cancelled, "Asset preparation was cancelled.");
        job->state->workerFinished.store(true, std::memory_order_release);
    }
    job->state->jobFinished.store(true, std::memory_order_release);
    job->state->preparedCondition.notify_all();
}

template<typename T>
std::shared_ptr<T> DecodeObjectAsset(const LoadedArtifact& artifact, AssetLoadError& error)
{
    auto value = std::make_shared<T>();
    std::string message;
    if (value->Reload(artifact, artifact.entry.contentHash, message))
        return value;
    error = {AssetLoadErrorCode::DecodeFailed, std::move(message)};
    return {};
}

std::shared_ptr<AnimationAsset> DecodeAnimation(const LoadedArtifact& artifact, AssetLoadError& error)
{
    auto animation = std::make_shared<AnimationAsset>();
    std::string message;
    if (animation->Reload(artifact, artifact.entry.artifactType, artifact.entry.contentHash, message))
        return animation;
    error = {AssetLoadErrorCode::DecodeFailed, std::move(message)};
    return {};
}

std::string_view ArtifactPayloadText(const LoadedArtifact& artifact)
{
    const auto& bytes = artifact.container.payload;
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::shared_ptr<UI::UIDocument> DecodeUIDocument(const LoadedArtifact& artifact, AssetLoadError& error)
{
    if (artifact.entry.artifactType != Core::ArtifactType::VisualTreeAsset)
    {
        error = {AssetLoadErrorCode::TypeMismatch, "Expected a VisualTreeAsset serialized file."};
        return {};
    }
    std::vector<UI::UIDocumentDiagnostic> diagnostics;
    auto value = UI::UIDocument::LoadFromArtifactPayload(artifact.container.payload, &diagnostics);
    if (value)
        return std::make_shared<UI::UIDocument>(std::move(*value));
    error = {AssetLoadErrorCode::DecodeFailed, diagnostics.empty() ? "Invalid UI artifact." : diagnostics.front().path + ": " + diagnostics.front().message};
    return {};
}

std::shared_ptr<UI::UIStyleSheet> DecodeUIStyleSheet(const LoadedArtifact& artifact, AssetLoadError& error)
{
    if (artifact.entry.artifactType != Core::ArtifactType::UIStyleSheet)
    {
        error = {AssetLoadErrorCode::TypeMismatch, "Expected a UIStyleSheet serialized file."};
        return {};
    }
    std::vector<UI::UIStyleDiagnostic> diagnostics;
    auto value = UI::UIStyleSheet::LoadFromUss(ArtifactPayloadText(artifact), &diagnostics);
    if (value)
        return std::make_shared<UI::UIStyleSheet>(std::move(*value));
    error = {AssetLoadErrorCode::DecodeFailed, diagnostics.empty() ? "Invalid UI artifact." : diagnostics.front().path + ": " + diagnostics.front().message};
    return {};
}

std::shared_ptr<UI::UILocalizationTable> DecodeUILocalizationTable(const LoadedArtifact& artifact, AssetLoadError& error)
{
    if (artifact.entry.artifactType != Core::ArtifactType::LocalizationTable)
    {
        error = {AssetLoadErrorCode::TypeMismatch, "Expected a LocalizationTable serialized file."};
        return {};
    }
    std::vector<UI::UILocalizationDiagnostic> diagnostics;
    auto value = UI::UILocalizationTable::LoadFromArtifactPayload(artifact.container.payload, artifact.entry.assetId, &diagnostics);
    if (value)
        return std::make_shared<UI::UILocalizationTable>(std::move(*value));
    error = {AssetLoadErrorCode::DecodeFailed, diagnostics.empty() ? "Invalid UI artifact." : diagnostics.front().path + ": " + diagnostics.front().message};
    return {};
}

template<typename T, typename Decode>
void RegisterUiLoader(AssetLoadService& service, Core::AssetType assetType,
                      Core::ArtifactType artifactType, Decode decode)
{
    const auto* descriptor = Core::FindAssetTypeDescriptor(assetType);
    if (!descriptor)
        throw std::logic_error("UI asset type is missing from AssetTypeRegistry.");
    const auto route = std::find_if(descriptor->artifactRoutes.begin(), descriptor->artifactRoutes.end(),
        [artifactType](const auto& candidate) { return candidate.artifactType == artifactType; });
    if (route == descriptor->artifactRoutes.end())
        throw std::logic_error("UI asset type has no matching Artifact Route.");

    AssetLoadError registrationError;
    if (!service.Register<T>(*route, Core::ResourceLifetimeResourceType::GenericAsset, std::move(decode), {}, &registrationError))
        throw std::logic_error(registrationError.message);
}
}

std::shared_ptr<void> PathNamePersistentManager::Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<UI::UIDocument>) const
{
    return DecodeUIDocument(artifact, error);
}

std::shared_ptr<void> PathNamePersistentManager::Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<UI::UIStyleSheet>) const
{
    return DecodeUIStyleSheet(artifact, error);
}

std::shared_ptr<void> PathNamePersistentManager::Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<UI::UILocalizationTable>) const
{
    return DecodeUILocalizationTable(artifact, error);
}

AssetLoadService::AssetLoadService(
    const RuntimeAssetDatabase& database,
    std::filesystem::path contentRoot,
    NLS::Core::ResourceLifetimeRegistry* lifetimeRegistry)
    : AssetLoadService(std::shared_ptr<const RuntimeAssetDatabase>(std::shared_ptr<const RuntimeAssetDatabase>{}, &database),
          std::move(contentRoot), lifetimeRegistry)
{
}

AssetLoadService::AssetLoadService(std::shared_ptr<const RuntimeAssetDatabase> database,
    std::filesystem::path contentRoot, NLS::Core::ResourceLifetimeRegistry* lifetimeRegistry)
    : m_database(std::move(database))
    , m_contentRoot(std::move(contentRoot))
    , m_lifetimeRegistry(lifetimeRegistry)
{
    if (!m_database) throw std::invalid_argument("AssetLoadService requires a runtime asset database.");
    if (m_lifetimeRegistry == nullptr)
        return;
    AssetLoadError error;
    if (!RegisterBuiltinGpuAssetLoaders(*this, &error))
        throw std::logic_error(error.message);
    RegisterUiLoader<UI::UIDocument>(*this, Core::AssetType::VisualTreeAsset, Core::ArtifactType::VisualTreeAsset, DecodeUIDocument);
    RegisterUiLoader<UI::UIStyleSheet>(*this, Core::AssetType::UIStyleSheet, Core::ArtifactType::UIStyleSheet, DecodeUIStyleSheet);
    RegisterUiLoader<UI::UILocalizationTable>(*this, Core::AssetType::LocalizationTable, Core::ArtifactType::LocalizationTable, DecodeUILocalizationTable);
    constexpr auto generic = Core::ResourceLifetimeResourceType::GenericAsset;
    if (!Register<AudioClip>(Core::ArtifactType::Audio, "audio", generic, DecodeObjectAsset<AudioClip>, {}, &error) ||
        !Register<SpriteAsset>(Core::ArtifactType::Sprite, "sprite", generic, DecodeObjectAsset<SpriteAsset>, {}, &error) ||
        !Register<ParticleSystemAsset>(Core::ArtifactType::VfxSystem, "vfx-system", generic,
            DecodeObjectAsset<ParticleSystemAsset>, {}, &error))
        throw std::logic_error(error.message);
    for (auto type : {Core::ArtifactType::AnimationGraph, Core::ArtifactType::AnimationClip,
             Core::ArtifactType::Skeleton, Core::ArtifactType::Skin, Core::ArtifactType::SkeletalMesh})
        if (!Register<AnimationAsset>(type, Core::ArtifactSchemaName(type), generic, DecodeAnimation, {}, &error))
            throw std::logic_error(error.message);
}

AssetLoadService::~AssetLoadService()
{
    NLS::Vector<std::shared_ptr<AsyncAssetState>, NLS::Base::AllocationCategory::Engine> work;
    {
        std::lock_guard lock(m_resourceMutex);
        work.swap(m_asyncAssetWork);
    }
    Core::TextureManager* manager = Core::ServiceLocator::Contains<Core::TextureManager>()
        ? &Core::ServiceLocator::Get<Core::TextureManager>() : nullptr;
    for (const auto& state : work)
    {
        state->cancelled.store(true, std::memory_order_release);
        if (const auto texture = std::dynamic_pointer_cast<AsyncTextureState>(state);
            texture && texture->queuedInterest.exchange(false, std::memory_order_acq_rel) && manager &&
            manager->GetInstanceId() == texture->managerId.load(std::memory_order_acquire))
            manager->CancelAsyncArtifact(texture->resolvedPath.generic_string(), true);
    }
}

void AssetLoadService::SetManifestSnapshot(std::shared_ptr<const RuntimeAssetDatabase> database)
{
    if (!database) throw std::invalid_argument("Cannot publish an empty runtime asset database.");
    std::lock_guard lock(m_resourceMutex);
    if (m_activeManifestReads)
        m_pendingDatabase = std::move(database);
    else
        m_database = std::move(database);
}

std::shared_ptr<const RuntimeAssetDatabase> AssetLoadService::CurrentManifestSnapshot() const
{
    std::lock_guard lock(m_resourceMutex);
    return m_closed ? nullptr : m_database;
}

std::shared_ptr<const RuntimeAssetDatabase> AssetLoadService::BeginManifestRead()
{
    std::lock_guard lock(m_resourceMutex);
    if (m_closed)
        return {};
    ++m_activeManifestReads;
    return m_database;
}

void AssetLoadService::EndManifestRead()
{
    std::lock_guard lock(m_resourceMutex);
    if (!m_activeManifestReads || --m_activeManifestReads)
        return;
    m_preloadedArtifacts.clear();
    if (m_pendingDatabase)
        m_database = std::move(m_pendingDatabase);
}

bool AssetLoadService::PreloadPlayReferences(const ObjectGraphDocument& graph, std::string& error)
{
    std::shared_ptr<const RuntimeAssetDatabase> snapshot;
    {
        const std::lock_guard lock(m_resourceMutex);
        if (m_activeManifestReads && !m_closed)
            snapshot = m_database;
    }
    if (!snapshot || snapshot->PlayerFiles())
    {
        error = "Play preloading requires a pinned development asset publication.";
        return false;
    }
    error.clear();
    std::vector<const RuntimeAssetManifestEntry*> pending;
    std::unordered_set<const RuntimeAssetManifestEntry*> visited;
    const auto enqueue = [&](const RuntimeAssetManifestEntry* entry, const std::string& label)
    {
        if (!entry && error.empty())
            error = "Unresolved Play reference: " + label;
        if (entry && visited.insert(entry).second)
            pending.push_back(entry);
    };
    graph.VisitAssetReferences(
        [&](const ObjectIdentifier& reference, const ObjectRecord*, std::string_view, std::string_view)
        { enqueue(snapshot->ResolveObject(reference), reference.guid.ToString() + "#" + std::to_string(reference.localIdentifierInFile)); },
        [&](const Core::AssetReference& reference)
        {
            enqueue(snapshot->ResolveSourceReference(reference), reference.Key());
        });
    std::unordered_map<const RuntimeAssetManifestEntry*, LoadedArtifact> loaded;
    for (size_t i = 0; error.empty() && i < pending.size(); ++i)
    {
        const auto* entry = pending[i];
        for (const auto& dependency : entry->dependencies)
            enqueue(snapshot->Resolve(dependency), dependency.assetId.ToString() + "#" + dependency.subAssetKey);
        if (!error.empty())
            return false;
        {
            const std::lock_guard lock(m_resourceMutex);
            if (m_preloadedArtifacts.contains(entry))
                continue;
        }
        AssetLoadError failure;
        auto artifact = LoadArtifact(entry->Reference(), failure, entry->artifactType, entry->loaderId, entry->codecId, snapshot);
        if (!artifact)
        {
            error = "Cannot preload " + entry->sourcePath + ": " + failure.message;
            return false;
        }
        loaded.emplace(entry, std::move(*artifact));
    }
    if (!error.empty())
        return false;
    const std::lock_guard lock(m_resourceMutex);
    if (!m_activeManifestReads || m_database != snapshot)
    {
        error = "Play preloading lost its manifest read.";
        return false;
    }
    m_preloadedArtifacts.merge(loaded);
    return true;
}

AssetLoadService::RequestScope::RequestScope(const AssetLoadService& owner, AssetLoadError& error,
    std::shared_ptr<const RuntimeAssetDatabase> snapshot)
    : service(owner)
{
    std::lock_guard lock(service.m_resourceMutex);
    if (service.m_closed)
    {
        error = {AssetLoadErrorCode::SessionClosed, "The asset loading session has closed."};
        return;
    }
    if (snapshot && snapshot != service.m_database)
    {
        error = {AssetLoadErrorCode::SnapshotChanged, "The asset manifest changed during the request batch."};
        return;
    }
    database = snapshot ? std::move(snapshot) : service.m_database;
    ++service.m_activeRequests;
    active = true;
}

AssetLoadService::RequestScope::~RequestScope()
{
    if (active)
    {
        std::lock_guard lock(service.m_resourceMutex);
        --service.m_activeRequests;
    }
}

bool AssetLoadService::TryCloseForReload(std::string& error)
{
    decltype(m_resourceLoaders) routes;
    {
        std::lock_guard lock(m_resourceMutex);
        if (m_activeRequests != 0 || m_activeManifestReads != 0)
        {
            error = "Asset requests or manifest read batches are still running.";
            return false;
        }
        for (const auto& work : m_asyncAssetWork)
        {
            const auto texture = std::dynamic_pointer_cast<AsyncTextureState>(work);
            const bool queuedOwnerWork = texture && texture->queuedInterest.load(std::memory_order_acquire);
            if (work && (!work->workerFinished.load(std::memory_order_acquire) ||
                         !work->jobFinished.load(std::memory_order_acquire) ||
                         (!work->terminal.load(std::memory_order_acquire) &&
                          (!work->cancelled.load(std::memory_order_acquire) || queuedOwnerWork))))
            {
                error = "An asynchronous asset request is still running.";
                return false;
            }
        }
        for (const auto& [key, value] : m_resourceCache)
            if (!value.expired())
            {
                error = "A resource handle or pin is still live: " + key;
                return false;
            }
        m_closed = true;
        routes.swap(m_resourceLoaders);
        m_resourceCache.clear();
        m_asyncAssets.clear();
        m_asyncAssetWork.clear();
    }
    error.clear();
    return true;
}

std::filesystem::path AssetLoadService::ResolveArtifactPath(const std::string& artifactPath) const
{
    return ResolveArtifactPathAtRoot(m_contentRoot, artifactPath);
}

std::filesystem::path AssetLoadService::ResolveArtifactPathAtRoot(
    const std::filesystem::path& contentRoot, const std::string& artifactPath)
{
    const auto path = std::filesystem::path(artifactPath);
    if (path.is_absolute())
        return path.lexically_normal();
    if (contentRoot.empty())
        return path.lexically_normal();

    const std::array<std::filesystem::path, 3u> candidates {
        (contentRoot / path).lexically_normal(),
        (contentRoot.parent_path() / path).lexically_normal(),
        (contentRoot.parent_path().parent_path() / path).lexically_normal()};
    for (const auto& candidate : candidates)
    {
        // The error_code here was cleared every iteration and never read -- it only bought the non-throwing form.
        if ((NLS::Core::HasContentMounts() && NLS::Core::ContentSourceTable::Get().Exists(candidate)) ||
            NLS::Core::FilesystemQuery::IsRegularFile(candidate).value)
            return candidate;
    }
    return candidates[0];
}

std::optional<LoadedArtifact> AssetLoadService::LoadArtifact(
    const RuntimeAssetRef& reference,
    AssetLoadError& error,
    const NLS::Core::ArtifactType expectedType,
    const std::string_view expectedLoaderId,
    const std::string_view expectedCodecId,
    std::shared_ptr<const RuntimeAssetDatabase> snapshot) const
{
    RequestScope scope(*this, error, std::move(snapshot));
    if (!scope.active)
        return std::nullopt;
    const auto* entry = reference.subAssetKey.empty()
        ? scope.database->ResolvePrimary(reference.assetId)
        : scope.database->Resolve(reference);
    if (entry == nullptr)
    {
        error = MakeError(
            AssetLoadErrorCode::MissingReference,
            "Runtime asset reference is absent from the manifest: " + reference.assetId.ToString());
        return std::nullopt;
    }
    return ReadEntry(scope.database, *entry, error, expectedType, expectedLoaderId, expectedCodecId);
}

std::shared_ptr<AsyncAssetState> AssetLoadService::BeginAsyncLoad(
    const std::shared_ptr<const RuntimeAssetDatabase>& database,
    const RuntimeAssetManifestEntry& entry,
    const ResourceLoaderRegistration& registration,
    const std::type_index cppType,
    std::shared_ptr<AsyncAssetInterest>& interest,
    AssetLoadError& error)
{
    const auto cacheKey = MakeResourceCacheKey(*database, entry, registration.runtimeTypeToken, error);
    if (cacheKey.empty())
        return {};
    const auto resolvedPath = ResolveArtifactPath(entry.artifactPath);
    const bool isTexture = cppType == std::type_index(typeid(Render::Texture2D)) &&
        entry.artifactType == Core::ArtifactType::Texture;

    std::shared_ptr<AsyncAssetState> state;
    bool startWorker = false;
    {
        std::lock_guard lock(m_resourceMutex);
        if (const auto found = m_asyncAssets.find(cacheKey); found != m_asyncAssets.end())
            state = found->second.lock();
        if (state && (state->snapshot != database || state->cancelled.load(std::memory_order_acquire)))
            state.reset();
        if (!state)
        {
            std::shared_ptr<void> cachedResource;
            if (const auto cached = m_resourceCache.find(cacheKey); cached != m_resourceCache.end())
                cachedResource = cached->second.lock();
            constexpr size_t maxPendingAsyncLoads = 256u;
            if (!cachedResource && m_asyncAssetWork.size() >= maxPendingAsyncLoads)
            {
                error = MakeError(AssetLoadErrorCode::AsyncUnavailable, "The asset preparation queue is full.");
                return {};
            }
            if (isTexture)
                state = std::make_shared<AsyncTextureState>();
            else
                state = std::make_shared<AsyncAssetState>();
            state->snapshot = database;
            state->entry = entry;
            state->cacheKey = cacheKey;
            state->loaderId = registration.loaderId;
            state->codecId = registration.codecId;
            state->contentRoot = m_contentRoot;
            state->resolvedPath = resolvedPath;
            state->readyResource = std::move(cachedResource);
            if (state->readyResource)
            {
                state->workerFinished.store(true, std::memory_order_release);
                state->jobFinished.store(true, std::memory_order_release);
                state->terminal.store(true, std::memory_order_release);
            }
            else
            {
                m_asyncAssetWork.push_back(state);
                startWorker = true;
            }
            m_asyncAssets[cacheKey] = state;
        }
    }
    interest = std::make_shared<AsyncAssetInterest>(state);
    if (!interest->active)
    {
        interest.reset();
        return BeginAsyncLoad(database, entry, registration, cppType, interest, error);
    }
    error = {};
    if (!startWorker)
        return state;

    auto job = std::make_unique<AsyncAssetJob>();
    job->state = state;
    if (const auto texture = std::dynamic_pointer_cast<AsyncTextureState>(state))
        job->run = [texture] { PrepareTextureState(texture); };
    else
        job->run = [state] { PrepareAssetState(state); };
    NLS::Base::BackgroundJobDesc desc;
    desc.function = RunAsyncAssetJob;
    desc.userData = job.get();
    desc.cancelFunction = CancelAsyncAssetJob;
    desc.cancelUserData = job.get();
    desc.debugName = isTexture ? "AssetLoadService::TexturePreparation" : "AssetLoadService::ArtifactPreparation";
    if (NLS::Base::ScheduleBackgroundJob(desc).id == 0u)
    {
        if (!state->preparationClaimed.exchange(true, std::memory_order_acq_rel))
        {
            std::lock_guard lock(state->mutex);
            state->error = MakeError(AssetLoadErrorCode::AsyncUnavailable, "The background job queue is unavailable.");
            state->workerFinished.store(true, std::memory_order_release);
        }
        state->jobFinished.store(true, std::memory_order_release);
        state->preparedCondition.notify_all();
    }
    else
        (void)job.release();
    return state;
}

void AssetLoadService::PrepareAssetState(const std::shared_ptr<AsyncAssetState>& state)
{
    if (state->preparationClaimed.exchange(true, std::memory_order_acq_rel))
        return;
    AssetLoadError failure;
    std::shared_ptr<const LoadedArtifact> loaded;
    try
    {
        if (state->cancelled.load(std::memory_order_acquire))
            failure = MakeError(AssetLoadErrorCode::Cancelled, "Asset preparation was cancelled.");
        else if (auto artifact = ReadEntryAtRoot(state->contentRoot, state->snapshot, state->entry, failure,
                     state->entry.artifactType, state->loaderId, state->codecId))
        {
            if (artifact->resolvedPath != state->resolvedPath)
                failure = MakeError(AssetLoadErrorCode::SnapshotChanged, "Artifact resolution changed during asset loading.");
            else if (!state->cancelled.load(std::memory_order_acquire))
                loaded = std::make_shared<LoadedArtifact>(std::move(*artifact));
            else
                failure = MakeError(AssetLoadErrorCode::Cancelled, "Asset preparation was cancelled.");
        }
        if (!loaded && failure.message.empty())
            failure = MakeError(AssetLoadErrorCode::DecodeFailed, "Artifact preparation produced no payload.");
    }
    catch (const std::exception& exception)
    {
        failure = MakeError(AssetLoadErrorCode::DecodeFailed,
            std::string("Artifact preparation failed: ") + exception.what());
    }
    catch (...)
    {
        failure = MakeError(AssetLoadErrorCode::DecodeFailed, "Artifact preparation failed.");
    }
    {
        std::lock_guard lock(state->mutex);
        state->artifact = std::move(loaded);
        state->error = std::move(failure);
        state->workerFinished.store(true, std::memory_order_release);
    }
    state->preparedCondition.notify_all();
}

void AssetLoadService::PrepareTextureState(const std::shared_ptr<AsyncTextureState>& state)
{
    if (state->preparationClaimed.exchange(true, std::memory_order_acq_rel))
        return;
    AssetLoadError failure;
    std::shared_ptr<Render::TextureArtifactData> decoded;
    size_t decodedBytes = 0u;
    try
    {
#if defined(NLS_ENABLE_TEST_HOOKS)
        std::function<void()> beforePreparation;
        {
            std::lock_guard lock(g_texturePreparationHookMutex);
            beforePreparation = g_beforeTexturePreparationForTesting;
        }
        if (beforePreparation)
            beforePreparation();
#endif
        if (state->cancelled.load(std::memory_order_acquire))
            failure = MakeError(AssetLoadErrorCode::Cancelled, "Texture preparation was cancelled.");
        else if (auto artifact = ReadEntryAtRoot(state->contentRoot, state->snapshot, state->entry, failure,
                     Core::ArtifactType::Texture, "texture", state->codecId))
        {
            decodedBytes = artifact->container.payload.size();
            if (artifact->resolvedPath != state->resolvedPath)
                failure = MakeError(AssetLoadErrorCode::SnapshotChanged, "Texture artifact resolution changed during loading.");
            else if (!state->cancelled.load(std::memory_order_acquire))
            {
                auto container = std::make_shared<Core::SerializedFile>(std::move(artifact->container));
                if (auto value = Render::DecodeTextureArtifactShared(std::move(container)))
                    decoded = std::make_shared<Render::TextureArtifactData>(std::move(*value));
            }
            if (!decoded && failure.message.empty())
                failure = state->cancelled.load(std::memory_order_acquire)
                    ? MakeError(AssetLoadErrorCode::Cancelled, "Texture preparation was cancelled.")
                    : MakeError(AssetLoadErrorCode::DecodeFailed, "Texture artifact payload could not be decoded.");
        }
    }
    catch (const std::exception& exception)
    {
        failure = MakeError(AssetLoadErrorCode::DecodeFailed,
            std::string("Texture preparation failed: ") + exception.what());
    }
    catch (...)
    {
        failure = MakeError(AssetLoadErrorCode::DecodeFailed, "Texture preparation failed.");
    }
    {
        std::lock_guard lock(state->mutex);
        state->decodedBytes.store(decodedBytes, std::memory_order_release);
        state->decoded = std::move(decoded);
        state->error = std::move(failure);
        state->workerFinished.store(true, std::memory_order_release);
    }
    state->preparedCondition.notify_all();
}

void AssetLoadService::MarkAsyncAssetTerminal(const std::shared_ptr<AsyncAssetState>& state)
{
    if (state)
        state->terminal.store(true, std::memory_order_release);
}

AssetAsyncStatus AssetLoadService::TakeAsyncAssetResult(
    const std::shared_ptr<AsyncAssetState>& state,
    AsyncAssetResult& result,
    AssetLoadError& error)
{
    if (!state)
    {
        error = MakeError(AssetLoadErrorCode::Cancelled, "The asset request is no longer active.");
        return AssetAsyncStatus::Failed;
    }
    if (CurrentManifestSnapshot() != state->snapshot)
    {
        error = MakeError(AssetLoadErrorCode::SnapshotChanged, "The asset manifest changed during loading.");
        MarkAsyncAssetTerminal(state);
        return AssetAsyncStatus::Failed;
    }
    if (!state->workerFinished.load(std::memory_order_acquire))
        return AssetAsyncStatus::Pending;
    {
        std::lock_guard lock(state->mutex);
        if (!state->error.message.empty())
        {
            error = state->error;
            MarkAsyncAssetTerminal(state);
            return AssetAsyncStatus::Failed;
        }
        result.database = state->snapshot;
        result.entry = state->entry;
        result.artifact = state->artifact;
    }
    error = {};
    return AssetAsyncStatus::Ready;
}

AssetAsyncStatus AssetLoadService::PollTextureAsync(
    AssetLoadRequest<Render::Texture2D>& request,
    Core::ResourceHandle<Render::Texture2D>& result,
    AssetLoadError& error,
    const Core::ResourceLifetimeOwnerKind ownerKind)
{
    const auto state = request.m_state;
    const auto textureState = std::dynamic_pointer_cast<AsyncTextureState>(state);
    if (!textureState)
    {
        error = MakeError(AssetLoadErrorCode::Cancelled, "The texture request is no longer active.");
        request.Reset();
        return AssetAsyncStatus::Failed;
    }
    if (CurrentManifestSnapshot() != state->snapshot)
    {
        error = MakeError(AssetLoadErrorCode::SnapshotChanged, "The asset manifest changed during texture loading.");
        MarkAsyncAssetTerminal(state);
        request.Reset();
        return AssetAsyncStatus::Failed;
    }

    std::shared_ptr<void> resource;
    {
        std::lock_guard lock(m_resourceMutex);
        if (const auto cached = m_resourceCache.find(state->cacheKey); cached != m_resourceCache.end())
            resource = cached->second.lock();
        if (!resource && m_inFlightResources.contains(state->cacheKey))
            return AssetAsyncStatus::Pending;
    }
    if (!resource)
    {
        if (textureState->synchronousTakeover.load(std::memory_order_acquire))
            return AssetAsyncStatus::Pending;
        if (!state->workerFinished.load(std::memory_order_acquire))
            return AssetAsyncStatus::Pending;
        std::lock_guard lock(state->mutex);
        if (textureState->synchronousTakeover.load(std::memory_order_acquire))
            return AssetAsyncStatus::Pending;
        if (!state->error.message.empty())
        {
            error = state->error;
            MarkAsyncAssetTerminal(state);
            request.Reset();
            return AssetAsyncStatus::Failed;
        }
        if (state->readyResource)
            resource = state->readyResource;
        else
        {
            if (!Core::ServiceLocator::Contains<Core::TextureManager>())
            {
                error = MakeError(AssetLoadErrorCode::AsyncUnavailable, "TextureManager is unavailable for GPU upload.");
                MarkAsyncAssetTerminal(state);
                request.Reset();
                return AssetAsyncStatus::Failed;
            }
            auto& manager = Core::ServiceLocator::Get<Core::TextureManager>();
            const auto path = textureState->resolvedPath.generic_string();
            if (!textureState->submitted.load(std::memory_order_acquire))
            {
                bool queuedInterest = false;
                if (!textureState->decoded)
                {
                    error = MakeError(AssetLoadErrorCode::DecodeFailed, "Texture preparation produced no payload.");
                    MarkAsyncAssetTerminal(state);
                    request.Reset();
                    return AssetAsyncStatus::Failed;
                }
                if (!manager.SubmitPreparedArtifact(path, *textureState->decoded, true, &queuedInterest))
                    return AssetAsyncStatus::Pending;
                textureState->queuedInterest.store(queuedInterest, std::memory_order_release);
                textureState->managerId.store(manager.GetInstanceId(), std::memory_order_release);
                textureState->submitted.store(true, std::memory_order_release);
            }
            const auto pin = manager.PinArtifactResource(path);
            if (!pin)
            {
                if (!manager.IsAsyncArtifactLoadFailed(path))
                    return AssetAsyncStatus::Pending;
                error = MakeError(AssetLoadErrorCode::DecodeFailed, "Texture GPU upload failed: " + path);
                MarkAsyncAssetTerminal(state);
                request.Reset();
                return AssetAsyncStatus::Failed;
            }
            resource = pin.Share();
        }
    }

    {
        std::lock_guard lock(m_resourceMutex);
        if (const auto cached = m_resourceCache.find(state->cacheKey); cached != m_resourceCache.end())
            if (auto existing = cached->second.lock()) resource = std::move(existing);
        if (m_inFlightResources.contains(state->cacheKey))
            return AssetAsyncStatus::Pending;
        m_resourceCache[state->cacheKey] = resource;
    }
    PersistentManager::Acquire()->TrackLoadedResource(state->entry.assetId.GetGuid(), resource);
    auto texture = std::static_pointer_cast<Render::Texture2D>(resource);
    auto owner = request.m_ownerToken.empty() ? "asset-load:" + state->cacheKey : request.m_ownerToken;
    Core::ResourceLifetimeAcquireRequest acquire {owner, Core::ResourceLifetimeResourceType::Texture,
        textureState->resolvedPath.generic_string(), textureState->decodedBytes.load(std::memory_order_acquire), ownerKind};
    const auto id = m_lifetimeRegistry->Acquire(acquire);
    result = Core::ResourceHandle<Render::Texture2D>(*m_lifetimeRegistry, id, owner,
        [texture](const Core::ResourceId&) { return texture.get(); }, resource);
    MarkAsyncAssetTerminal(state);
    request.Reset();
    error = {};
    return AssetAsyncStatus::Ready;
}

std::shared_ptr<void> AssetLoadService::TryCreatePreparedTexture(const std::string& key,
    const std::shared_ptr<const RuntimeAssetDatabase>& database, size_t& decodedBytes,
    bool& handled, AssetLoadError& error)
{
    handled = false;
    std::shared_ptr<AsyncTextureState> state;
    {
        std::lock_guard lock(m_resourceMutex);
        const auto found = m_asyncAssets.find(key);
        if (found != m_asyncAssets.end())
            state = std::dynamic_pointer_cast<AsyncTextureState>(found->second.lock());
    }
    if (!state || state->snapshot != database || state->cancelled.load(std::memory_order_acquire))
        return {};
    if (!state->workerFinished.load(std::memory_order_acquire))
    {
        PrepareTextureState(state);
        if (!state->workerFinished.load(std::memory_order_acquire) &&
            (Base::IsExecutingBackgroundJobWorkerThread() || Base::IsJobSyncWaitDisallowedForCurrentThread()))
        {
            // A different worker already owns this preparation. Do not wait on
            // its job lane or decode the same Artifact again; the caller can
            // retry after the shared asynchronous request completes.
            handled = true;
            error = MakeError(AssetLoadErrorCode::AsyncUnavailable,
                "Texture preparation is already running and this thread cannot wait for it.");
            return {};
        }
    }

    std::shared_ptr<Render::TextureArtifactData> decoded;
    bool cancelQueuedUpload = false;
    {
        std::unique_lock lock(state->mutex);
        state->preparedCondition.wait(lock, [&]
        {
            return state->workerFinished.load(std::memory_order_acquire) ||
                state->cancelled.load(std::memory_order_acquire);
        });
        if (state->cancelled.load(std::memory_order_acquire))
            return {};
        handled = true;
        if (!state->error.message.empty())
        {
            error = state->error;
            return {};
        }
        decoded = state->decoded;
        if (!decoded)
        {
            error = MakeError(AssetLoadErrorCode::DecodeFailed, "Texture preparation produced no payload.");
            return {};
        }
        decodedBytes = state->decodedBytes.load(std::memory_order_acquire);
        state->synchronousTakeover.store(true, std::memory_order_release);
        cancelQueuedUpload = state->queuedInterest.exchange(false, std::memory_order_acq_rel);
        state->submitted.store(false, std::memory_order_release);
    }
    struct EndTakeover
    {
        AsyncTextureState& state;
        ~EndTakeover() { state.synchronousTakeover.store(false, std::memory_order_release); }
    } endTakeover {*state};
    if (cancelQueuedUpload && Core::ServiceLocator::Contains<Core::TextureManager>())
    {
        auto& manager = Core::ServiceLocator::Get<Core::TextureManager>();
        if (manager.GetInstanceId() == state->managerId.load(std::memory_order_acquire))
            manager.CancelAsyncArtifact(state->resolvedPath.generic_string(), true);
    }
    return CreateTextureFromDecodedArtifact(*decoded, state->resolvedPath, error);
}

void AssetLoadService::PumpAsyncLoads(const size_t maxCompletions)
{
    Core::TextureManager* manager = Core::ServiceLocator::Contains<Core::TextureManager>()
        ? &Core::ServiceLocator::Get<Core::TextureManager>() : nullptr;
    NLS::Vector<std::shared_ptr<AsyncAssetState>, NLS::Base::AllocationCategory::Engine> work;
    {
        std::lock_guard lock(m_resourceMutex);
        work = m_asyncAssetWork;
    }
    for (const auto& state : work)
    {
        const auto texture = std::dynamic_pointer_cast<AsyncTextureState>(state);
        if (state->cancelled.load(std::memory_order_acquire) && texture &&
            texture->queuedInterest.exchange(false, std::memory_order_acq_rel) && manager &&
            manager->GetInstanceId() == texture->managerId.load(std::memory_order_acquire))
            manager->CancelAsyncArtifact(texture->resolvedPath.generic_string(), true);
        if (state->cancelled.load(std::memory_order_acquire) &&
            state->workerFinished.load(std::memory_order_acquire))
            MarkAsyncAssetTerminal(state);
    }
    if (manager)
        manager->PumpAsyncLoads(maxCompletions);
    std::lock_guard lock(m_resourceMutex);
    std::erase_if(m_asyncAssetWork, [](const auto& state)
    {
        return state->workerFinished.load(std::memory_order_acquire) &&
            state->jobFinished.load(std::memory_order_acquire) && state->terminal.load(std::memory_order_acquire);
    });
    std::erase_if(m_asyncAssets, [](const auto& entry) { return entry.second.expired(); });
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void AssetLoadService::SetBeforeTexturePreparationForTesting(std::function<void()> callback)
{
    std::lock_guard lock(g_texturePreparationHookMutex);
    g_beforeTexturePreparationForTesting = std::move(callback);
}
#endif

std::optional<LoadedArtifact> AssetLoadService::ReadEntry(const std::shared_ptr<const RuntimeAssetDatabase>& database,
    const RuntimeAssetManifestEntry& entry, AssetLoadError& error, Core::ArtifactType expectedType,
    std::string_view expectedLoaderId, std::string_view expectedCodecId) const
{
    {
        const std::lock_guard lock(m_resourceMutex);
        if (const auto cached = m_preloadedArtifacts.find(&entry);
            cached != m_preloadedArtifacts.end() && cached->second.snapshot == database && (expectedType == Core::ArtifactType::Unknown || expectedType == entry.artifactType) && (expectedLoaderId.empty() || expectedLoaderId == entry.loaderId) && (expectedCodecId.empty() || entry.codecId.empty() || expectedCodecId == entry.codecId))
        {
            error = {};
            return cached->second;
        }
    }
    return ReadEntryAtRoot(m_contentRoot, database, entry, error, expectedType, expectedLoaderId, expectedCodecId);
}

std::optional<LoadedArtifact> AssetLoadService::ReadEntryAtRoot(const std::filesystem::path& contentRoot,
    const std::shared_ptr<const RuntimeAssetDatabase>& database, const RuntimeAssetManifestEntry& entry,
    AssetLoadError& error, Core::ArtifactType expectedType,
    std::string_view expectedLoaderId, std::string_view expectedCodecId)
{
    if (expectedType != NLS::Core::ArtifactType::Unknown && entry.artifactType != expectedType)
    {
        error = MakeError(
            AssetLoadErrorCode::TypeMismatch,
            "Runtime asset artifact type does not match the requested loader.");
        return std::nullopt;
    }
    if (!expectedLoaderId.empty() && entry.loaderId != expectedLoaderId)
    {
        error = MakeError(
            AssetLoadErrorCode::LoaderMismatch,
            "Runtime asset loader identity does not match the manifest entry.");
        return std::nullopt;
    }
    if (!expectedCodecId.empty() &&
        !entry.codecId.empty() &&
        entry.codecId != expectedCodecId)
    {
        error = MakeError(
            AssetLoadErrorCode::LoaderMismatch,
            "Runtime asset codec identity does not match the requested loader.");
        return std::nullopt;
    }
    if (entry.artifactPath.empty())
    {
        error = MakeError(AssetLoadErrorCode::MissingArtifact, "Runtime asset has no artifact path.");
        return std::nullopt;
    }

    const auto path = ResolveArtifactPathAtRoot(contentRoot, entry.artifactPath);
    std::string readError;
    const auto parsed = NLS::Core::ReadArtifactFile(
        path,
        {
            entry.artifactType,
            entry.codecId.empty() ? entry.loaderId : entry.codecId,
            NLS::Core::SerializedFilePayloadValidation::VerifyHash,
            UINT64_MAX,
            true,
            entry.codecId},
        &readError,
        entry.contentHash);
    if (!parsed.has_value())
    {
        error = MakeError(
            readError.find("could not be read") != std::string::npos
                ? AssetLoadErrorCode::IoFailure
                : AssetLoadErrorCode::CorruptArtifact,
            readError.empty() ? "Runtime artifact container validation failed: " + path.generic_string() : readError);
        return std::nullopt;
    }
    if (parsed->metadata.sourceAssetId != entry.assetId ||
        parsed->metadata.subAssetKey != entry.subAssetKey ||
        (!entry.codecId.empty() &&
            (parsed->metadata.codecId.empty()
                ? parsed->metadata.schemaName
                : parsed->metadata.codecId) != entry.codecId) ||
        (entry.codecId.empty() &&
            !entry.loaderId.empty() &&
            parsed->metadata.schemaName != entry.loaderId) ||
        (!parsed->metadata.targetPlatform.empty() &&
         !database->GetManifest().targetPlatform.empty() &&
         !IsRuntimeAssetPlatformCompatible(entry.artifactType, parsed->metadata.targetPlatform,
             database->GetManifest().targetPlatform)))
    {
        error = MakeError(
            AssetLoadErrorCode::IdentityMismatch,
            "Runtime artifact identity does not match its manifest entry: " + path.generic_string());
        return std::nullopt;
    }

    error = {};
    for (const auto& dependency : entry.dependencies)
    {
        const auto* resolved = dependency.subAssetKey.empty() ? database->ResolvePrimary(dependency.assetId) : database->Resolve(dependency);
        if (!resolved)
        {
            error = MakeError(AssetLoadErrorCode::MissingDependency, "Missing dependency " + dependency.assetId.ToString() +
                "/" + dependency.subAssetKey + " of " + entry.assetId.ToString() + "/" + entry.subAssetKey);
            return std::nullopt;
        }
    }
    return LoadedArtifact {entry, std::move(*parsed), path, database};
}

std::shared_ptr<void> AssetLoadService::GetOrCreateCachedResource(const Core::AssetId& source, const std::string& key,
                                                                  AssetLoadError& error, const std::function<std::shared_ptr<void>(AssetLoadError&)>& create)
{
    std::shared_ptr<void> resource;
    std::shared_ptr<InFlightResource> inFlight;
    bool producer = false;
    {
        std::lock_guard lock(m_resourceMutex);
        if (const auto found = m_resourceCache.find(key); found != m_resourceCache.end())
            resource = found->second.lock();
        if (!resource)
        {
            const auto found = m_inFlightResources.find(key);
            if (found != m_inFlightResources.end())
                inFlight = found->second;
            else
            {
                inFlight = std::make_shared<InFlightResource>();
                inFlight->producerThread = std::this_thread::get_id();
                m_inFlightResources.emplace(key, inFlight);
                producer = true;
            }
        }
    }
    if (resource)
    {
        error = {};
        return resource;
    }
    if (!producer)
    {
        std::unique_lock lock(inFlight->mutex);
        if (!inFlight->ready)
        {
            const auto currentThread = std::this_thread::get_id();
            if (inFlight->producerThread == currentThread)
            {
                error = {AssetLoadErrorCode::DependencyCycle, "A runtime asset loader requested its own in-flight resource."};
                return {};
            }
            if (Base::IsExecutingBackgroundJobWorkerThread() || Base::IsJobSyncWaitDisallowedForCurrentThread())
            {
                error = {AssetLoadErrorCode::AsyncUnavailable,
                    "The resource is already loading and this thread cannot wait for it."};
                return {};
            }
            {
                std::lock_guard graphLock(g_assetWaitMutex);
                auto producerThread = inFlight->producerThread;
                while (producerThread != currentThread)
                {
                    const auto waiting = g_assetThreadWaits.find(producerThread);
                    if (waiting == g_assetThreadWaits.end() || *waiting->second.ready)
                        break;
                    producerThread = waiting->second.producerThread;
                }
                if (producerThread == currentThread)
                {
                    error = {AssetLoadErrorCode::DependencyCycle, "Runtime asset loaders are waiting on each other."};
                    return {};
                }
                g_assetThreadWaits.emplace(currentThread, AssetThreadWait {inFlight->producerThread, &inFlight->ready});
            }
            struct WaitRegistration
            {
                std::mutex& mutex;
                std::unordered_map<std::thread::id, AssetThreadWait>& waitingThreads;
                std::thread::id thread;
                ~WaitRegistration()
                {
                    std::lock_guard serviceLock(mutex);
                    waitingThreads.erase(thread);
                }
            } registration {g_assetWaitMutex, g_assetThreadWaits, currentThread};
            inFlight->condition.wait(lock, [&inFlight] { return inFlight->ready; });
        }
        error = inFlight->error;
        return inFlight->resource;
    }

    error = {};
    try
    {
        resource = create(error);
    }
    catch (const std::exception& exception)
    {
        error = {AssetLoadErrorCode::DecodeFailed,
            std::string("Runtime asset creation threw: ") + exception.what()};
    }
    catch (...)
    {
        error = {AssetLoadErrorCode::DecodeFailed, "Runtime asset creation threw an unknown exception."};
    }
    if (!resource && error.message.empty())
        error = {AssetLoadErrorCode::DecodeFailed, "Runtime asset creation returned no resource."};
    {
        std::lock_guard lock(inFlight->mutex);
        inFlight->resource = resource;
        inFlight->error = error;
        // Publish readiness under the graph lock so a thread that has been
        // woken but not yet removed its wait edge cannot look like a cycle.
        std::lock_guard graphLock(g_assetWaitMutex);
        inFlight->ready = true;
    }
    inFlight->condition.notify_all();
    {
        std::lock_guard lock(m_resourceMutex);
        m_inFlightResources.erase(key);
        if (resource)
            m_resourceCache[key] = resource;
    }
    if (resource)
        PersistentManager::Acquire()->TrackLoadedResource(source.GetGuid(), resource);
    return resource;
}

bool AssetLoadService::Register(
    ResourceLoaderRegistration registration,
    AssetLoadError* error)
{
    if (registration.artifactType == NLS::Core::ArtifactType::Unknown ||
        registration.loaderId.empty() || !registration.decode)
    {
        if (error != nullptr)
            *error = MakeError(AssetLoadErrorCode::CodecUnavailable, "Invalid typed runtime asset loader.");
        return false;
    }
    // The descriptor route is the single truth for loader/codec identity:
    // when a route exists for this loader, its codec must match.
    for (const auto* descriptor : NLS::Core::AssetTypeRegistry::Get().All())
    {
        for (const auto& route : descriptor->artifactRoutes)
        {
            if (route.artifactType == registration.artifactType && route.loaderId == registration.loaderId &&
                !route.codecId.empty() && !registration.codecId.empty() && route.codecId != registration.codecId)
            {
                if (error != nullptr)
                    *error = MakeError(AssetLoadErrorCode::CodecUnavailable,
                        "Typed runtime asset loader codec does not match its descriptor route.");
                return false;
            }
        }
    }
    std::lock_guard lock(m_resourceMutex);
    if (m_closed)
    {
        if (error) *error = {AssetLoadErrorCode::SessionClosed, "The asset loading session has closed."};
        return false;
    }
    auto& routes = m_resourceLoaders[registration.cppType];
    if (std::any_of(
            routes.begin(),
            routes.end(),
            [&registration](const ResourceLoaderRegistration& existing)
            {
                return existing.loaderId == registration.loaderId &&
                    existing.artifactType == registration.artifactType;
            }))
    {
        if (error != nullptr)
            *error = MakeError(AssetLoadErrorCode::CodecUnavailable, "Typed runtime asset loader route is already registered.");
        return false;
    }
    routes.push_back(std::move(registration));
    if (error != nullptr)
        *error = {};
    return true;
}

std::optional<AssetLoadService::ResourceLoaderRegistration> AssetLoadService::FindResourceLoader(
    const std::type_index cppType,
    const NLS::Core::ArtifactType artifactType,
    const std::string_view loaderId) const
{
    std::lock_guard lock(m_resourceMutex);
    const auto found = m_resourceLoaders.find(cppType);
    if (found == m_resourceLoaders.end())
        return std::nullopt;
    const auto route = std::find_if(
        found->second.begin(),
        found->second.end(),
        [artifactType, loaderId](const ResourceLoaderRegistration& registration)
        {
            return registration.artifactType == artifactType && registration.loaderId == loaderId;
        });
    return route == found->second.end()
        ? std::nullopt
        : std::optional<ResourceLoaderRegistration>(*route);
}

std::optional<AssetLoadService::ResourceLoaderRegistration> AssetLoadService::FindStructuredLoader(
    const meta::TypeKey definitionTypeKey, const Core::ArtifactType artifactType,
    const std::string_view loaderId, void* (*getValue)(meta::Variant&))
{
    const auto* descriptor = Core::AssetTypeRegistry::Get().FindDefinition(definitionTypeKey);
    if (!descriptor)
        return std::nullopt;
    const auto route = std::find_if(descriptor->artifactRoutes.begin(), descriptor->artifactRoutes.end(),
        [artifactType, loaderId](const auto& candidate)
        {
            return candidate.structuredPayload && candidate.artifactType == artifactType &&
                candidate.loaderId == loaderId;
        });
    if (route == descriptor->artifactRoutes.end())
        return std::nullopt;

    ResourceLoaderRegistration registration;
    registration.artifactType = route->artifactType;
    registration.loaderId = route->loaderId;
    registration.codecId = route->codecId;
    registration.runtimeTypeToken = "structured:" + descriptor->stableId;
    registration.decode = [assetTypeId = descriptor->Id(), definition = *descriptor->definition, getValue](
        const LoadedArtifact& artifact, AssetLoadError& error) -> std::shared_ptr<void>
    {
        const auto type = meta::ResolveTypeByKey(definition.definitionTypeKey, false);
        auto instance = std::make_shared<meta::TypeCreator::Instance>(meta::TypeCreator::CreateInstance(type));
        auto& value = instance->Value();
        if (!value.IsValid() || value.GetType().GetKey() != definition.definitionTypeKey)
        {
            error = MakeError(AssetLoadErrorCode::DecodeFailed,
                "Cannot construct the reflected structured asset definition.");
            return {};
        }

        const Core::StructuredArtifactCodecOptions options {assetTypeId,
            artifact.container.metadata.sourceAssetId, definition.schemaId, definition.schemaVersion};
        if (!DecodeStructuredValue(value, artifact, options, error))
            return {};
        auto* data = getValue(value);
        return std::shared_ptr<void>(std::move(instance), data);
    };
    return registration;
}

std::optional<AssetLoadService::ResourceLoaderRegistration> AssetLoadService::FindDefinitionRoute(
    const meta::TypeKey definitionTypeKey, const Core::ArtifactType artifactType,
    const std::string_view loaderId)
{
    const auto* descriptor = Core::AssetTypeRegistry::Get().FindDefinition(definitionTypeKey);
    if (!descriptor)
        return std::nullopt;
    const auto route = std::find_if(descriptor->artifactRoutes.begin(), descriptor->artifactRoutes.end(),
        [artifactType, loaderId](const auto& candidate)
        {
            return candidate.artifactType == artifactType && candidate.loaderId == loaderId;
        });
    if (route == descriptor->artifactRoutes.end())
        return std::nullopt;
    ResourceLoaderRegistration registration;
    registration.artifactType = route->artifactType;
    registration.loaderId = route->loaderId;
    registration.codecId = route->codecId;
    return registration;
}

bool AssetLoadService::DecodeStructuredValue(meta::Variant& target, const LoadedArtifact& artifact,
    const Core::StructuredArtifactCodecOptions& options, AssetLoadError& error)
{
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    if (Core::GenericStructuredArtifactCodec::Decode(target, artifact.container.payload, options, diagnostics))
    {
        error = {};
        return true;
    }
    if (diagnostics.empty())
    {
        error = MakeError(AssetLoadErrorCode::DecodeFailed, "Structured artifact decode failed.");
        return false;
    }
    const auto& diagnostic = diagnostics.front();
    auto code = AssetLoadErrorCode::DecodeFailed;
    if (diagnostic.code == "definition-type-mismatch")
        code = AssetLoadErrorCode::TypeMismatch;
    else if (diagnostic.code == "definition-schema-mismatch" ||
        diagnostic.code == "definition-schema-version-mismatch")
        code = AssetLoadErrorCode::SchemaMismatch;
    else if (diagnostic.code == "definition-asset-id-mismatch")
        code = AssetLoadErrorCode::IdentityMismatch;
    error = MakeError(code, diagnostic.message);
    return false;
}

std::string AssetLoadService::MakeResourceCacheKey(const RuntimeAssetDatabase& database,
    const RuntimeAssetManifestEntry& entry, std::string_view runtimeTypeToken, AssetLoadError& error)
{
    const auto append = [](std::string& key, std::string_view value)
    {
        key += std::to_string(value.size()) + ":";
        key.append(value);
    };
    const auto identity = [&](const RuntimeAssetManifestEntry& node)
    {
        auto key = node.assetId.ToString();
        append(key, node.subAssetKey);
        append(key, std::to_string(static_cast<uint32_t>(node.artifactType)));
        append(key, node.loaderId);
        append(key, node.codecId);
        append(key, node.contentHash.empty() ? node.artifactPath : node.contentHash);
        append(key, node.sourcePath);
        return key;
    };
    auto key = identity(entry);
    append(key, runtimeTypeToken);
    append(key, database.GetManifest().targetPlatform);
    if (entry.dependencies.empty())
        return key;

    // The snapshot is immutable. Walk its hard edges before entering the resource cache lock.
    struct Visit { const RuntimeAssetManifestEntry* node; size_t next = 0; };
    std::vector<Visit> stack{{&entry}};
    std::unordered_map<const RuntimeAssetManifestEntry*, bool> complete{{&entry, false}};
    std::vector<std::string> edges;
    while (!stack.empty())
    {
        auto& visit = stack.back();
        if (visit.next == visit.node->dependencies.size())
        {
            complete[visit.node] = true;
            stack.pop_back();
            continue;
        }
        const auto& ref = visit.node->dependencies[visit.next++];
        const auto* child = ref.subAssetKey.empty() ? database.ResolvePrimary(ref.assetId) : database.Resolve(ref);
        if (!child)
        {
            error = {AssetLoadErrorCode::MissingDependency, "Missing dependency " + ref.assetId.ToString() + "/" + ref.subAssetKey};
            return {};
        }
        auto edge = identity(*visit.node);
        append(edge, identity(*child));
        edges.push_back(std::move(edge));
        const auto [state, inserted] = complete.emplace(child, false);
        if (inserted)
            stack.push_back({child});
        else if (!state->second)
        {
            error = {AssetLoadErrorCode::DependencyCycle, "Cyclic runtime dependency at " + ref.assetId.ToString() + "/" + ref.subAssetKey};
            return {};
        }
    }
    std::sort(edges.begin(), edges.end());
    for (const auto& edge : edges)
        append(key, edge);
    return Core::BuildArtifactStorageFileName(reinterpret_cast<const uint8_t*>(key.data()), key.size());
}

}
