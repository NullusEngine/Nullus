#pragma once

#include "Assets/AssetTypeRegistry.h"
#include "Assets/SerializedFile.h"
#include "Assets/StructuredArtifactCodec.h"
#include "Assets/RuntimeAssetDatabase.h"
#include "Assets/GpuAssetLoaders.h"
#include "Core/ResourceManagement/ResourceHandle.h"
#include "Jobs/BackgroundJobQueue.h"
#include "Object/Object.h"
#include "Reflection/TypeConfig.h"
#include "EngineDef.h"
#include "Containers/Map.h"
#include "Containers/Vector.h"

#include <algorithm>
#include <filesystem>
#include <condition_variable>
#include <concepts>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace NLS::Render { class Texture2D; }

namespace NLS::Engine
{
struct ObjectIdentifier;
class ObjectGraphDocument;
class PathNamePersistentManager;
struct AsyncAssetState;
struct AsyncAssetInterest;
struct AsyncTextureState;
namespace Detail
{
inline std::string RuntimeTypeToken(const NLS::meta::TypeKey key)
{
    if (key == NLS::meta::InvalidTypeKey)
        return {};
    return std::to_string(key.high) + ":" + std::to_string(key.low);
}

template<typename T>
struct ObjectLifecycleContinuation
{
    std::shared_ptr<void> owner;
    T* object = nullptr;
    bool cleanup = false;
};

template<typename T>
void RunObjectLifecycleContinuation(void* userData)
{
    std::unique_ptr<ObjectLifecycleContinuation<T>> state(
        static_cast<ObjectLifecycleContinuation<T>*>(userData));
    if (!state->object)
        return;
    if (state->cleanup)
        state->object->MainThreadCleanup();
    else
        state->object->AwakeFromLoad(NLS::AwakeFromLoadMode::DidLoadFromDisk);
}

template<typename T>
void ScheduleObjectLifecycleContinuation(
    const std::shared_ptr<void>& owner,
    T* object,
    const bool cleanup)
{
    auto state = std::make_unique<ObjectLifecycleContinuation<T>>();
    state->owner = owner;
    state->object = object;
    state->cleanup = cleanup;
    if (NLS::Base::IsMainThreadContinuationOwner())
    {
        RunObjectLifecycleContinuation<T>(state.release());
        return;
    }
    NLS::Base::MainThreadContinuationDesc continuation {
        &RunObjectLifecycleContinuation<T>, state.get(), {}, cleanup ? "Asset Object Cleanup" : "Asset Object Awake"};
    if (!NLS::Base::ScheduleMainThreadContinuation(continuation))
        RunObjectLifecycleContinuation<T>(state.release());
    else
        (void)state.release();
}

template<typename T>
std::shared_ptr<void> FinalizeObjectResource(std::shared_ptr<void> resource)
{
    using ObjectType = std::remove_cv_t<T>;
    static_assert(std::is_base_of_v<NLS::Object, ObjectType>);
    auto* object = static_cast<ObjectType*>(resource.get());
    if (!object)
        return resource;

    object->AwakeFromLoadThreaded();
    ScheduleObjectLifecycleContinuation(resource, object, false);
    void* rawResource = resource.get();
    auto owner = std::move(resource);
    return std::shared_ptr<void>(rawResource, [owner = std::move(owner), object](void*) mutable
    {
        object->ThreadedCleanup();
        ScheduleObjectLifecycleContinuation(owner, object, true);
        owner.reset();
    });
}
}

enum class AssetLoadErrorCode
{
    MissingReference,
    MissingArtifact,
    MissingDependency,
    DependencyCycle,
    IoFailure,
    TypeMismatch,
    LoaderMismatch,
    SchemaMismatch,
    IdentityMismatch,
    CorruptArtifact,
    CodecUnavailable,
    DecodeFailed,
    SessionClosed,
    SnapshotChanged,
    Cancelled,
    AsyncUnavailable
};

struct NLS_ENGINE_API AssetLoadError
{
    AssetLoadErrorCode code = AssetLoadErrorCode::MissingReference;
    std::string message;
};

struct NLS_ENGINE_API LoadedArtifact
{
    RuntimeAssetManifestEntry entry;
    NLS::Core::SerializedFile container;
    std::filesystem::path resolvedPath;
    std::shared_ptr<const RuntimeAssetDatabase> snapshot;
};

enum class AssetAsyncStatus { Pending, Ready, Failed };

// One interest in a shared request. Destruction cancels this interest only.
template<typename T>
class AssetLoadRequest
{
public:
    AssetLoadRequest() = default;
    ~AssetLoadRequest() = default;
    AssetLoadRequest(const AssetLoadRequest&) = delete;
    AssetLoadRequest& operator=(const AssetLoadRequest&) = delete;
    AssetLoadRequest(AssetLoadRequest&& other) noexcept = default;
    AssetLoadRequest& operator=(AssetLoadRequest&& other) noexcept = default;
    [[nodiscard]] explicit operator bool() const noexcept { return m_state != nullptr; }

private:
    friend class AssetLoadService;
    void Reset() noexcept
    {
        m_state.reset();
        m_interest.reset();
        m_ownerToken.clear();
    }
    std::shared_ptr<AsyncAssetState> m_state;
    std::shared_ptr<AsyncAssetInterest> m_interest;
    std::string m_ownerToken;
};

// RuntimeAssetDatabase owns identity and manifest lookup. AssetLoadService
// owns the one common artifact read/validation boundary and dispatches typed
// codecs. It deliberately does not own GPU resources; typed codecs continue
// to use ResourceHandle/ResourceLifetimeRegistry through their managers.
class NLS_ENGINE_API AssetLoadService
{
public:
    AssetLoadService(
        const RuntimeAssetDatabase& database,
        std::filesystem::path contentRoot,
        NLS::Core::ResourceLifetimeRegistry* lifetimeRegistry = nullptr);

    AssetLoadService(std::shared_ptr<const RuntimeAssetDatabase> database, std::filesystem::path contentRoot,
        NLS::Core::ResourceLifetimeRegistry* lifetimeRegistry);
    ~AssetLoadService();
    void SetManifestSnapshot(std::shared_ptr<const RuntimeAssetDatabase> database);
    [[nodiscard]] std::shared_ptr<const RuntimeAssetDatabase> CurrentManifestSnapshot() const;
    // A batch pins one manifest without holding the service lock during loads.
    // New snapshots are published when the final batch completes.
    [[nodiscard]] std::shared_ptr<const RuntimeAssetDatabase> BeginManifestRead();
    void EndManifestRead();

    /// @brief Preloads the editor Play graph's external references and their dependencies.
    /// @param graph Edit scene to clone in the active manifest read.
    /// @param error Receives the first unresolved or unreadable reference.
    /// @return True when every referenced artifact is ready for instantiation.
    /// @note Retained bytes are released at the outermost EndManifestRead.
    [[nodiscard]] bool PreloadPlayReferences(const ObjectGraphDocument& graph, std::string& error);

    [[nodiscard]] std::optional<LoadedArtifact> LoadArtifact(
        const RuntimeAssetRef& reference,
        AssetLoadError& error,
        NLS::Core::ArtifactType expectedType = NLS::Core::ArtifactType::Unknown,
        std::string_view expectedLoaderId = {},
        std::string_view expectedCodecId = {},
        std::shared_ptr<const RuntimeAssetDatabase> snapshot = {}) const;

    // Artifact IO and container validation run on the background job queue.
    // Generic typed decoding runs when PollAsync is called; texture payload
    // preparation runs in the background and GPU submission is handed to
    // TextureManager's owner thread. Poll, Cancel and Pump must run on the
    // owning thread, and a request must not be accessed concurrently.
    template<typename T>
    [[nodiscard]] AssetLoadRequest<T> LoadAsync(
        const RuntimeAssetRef& reference,
        AssetLoadError& error,
        std::string ownerToken = {},
        std::shared_ptr<const RuntimeAssetDatabase> snapshot = {});

    template<typename T>
    AssetAsyncStatus PollAsync(
        AssetLoadRequest<T>& request,
        NLS::Core::ResourceHandle<T>& result,
        AssetLoadError& error,
        NLS::Core::ResourceLifetimeOwnerKind ownerKind =
            NLS::Core::ResourceLifetimeOwnerKind::SceneInstance);

    template<typename T>
    void CancelAsync(AssetLoadRequest<T>& request)
    {
        request.Reset();
    }

    void PumpAsyncLoads(size_t maxCompletions = 1u);
#if defined(NLS_ENABLE_TEST_HOOKS)
    static void SetBeforeTexturePreparationForTesting(std::function<void()> callback);
#endif

    // Shared structured payload decoding and diagnostic mapping for typed loaders.
    static bool DecodeStructuredValue(meta::Variant& target, const LoadedArtifact& artifact,
        const Core::StructuredArtifactCodecOptions& options, AssetLoadError& error);

    // Once closed, the host discards this service with the old module session.
    bool TryCloseForReload(std::string& error);

    template <typename T>
    bool Register(
        NLS::Core::ArtifactType artifactType,
        std::string loaderId,
        NLS::Core::ResourceLifetimeResourceType lifetimeType,
        std::function<std::shared_ptr<T>(const LoadedArtifact&, AssetLoadError&)> decode,
        std::function<size_t(const T&)> estimateBytes = {},
        AssetLoadError* error = nullptr)
    {
        return Register<T>(
            NLS::Core::AssetArtifactRoute {
                artifactType, NLS::Core::ArtifactSchemaName(artifactType), std::move(loaderId), false},
            lifetimeType, std::move(decode), std::move(estimateBytes), error);
    }

    template <typename T>
    bool Register(
        const NLS::Core::AssetArtifactRoute& route,
        NLS::Core::ResourceLifetimeResourceType lifetimeType,
        std::function<std::shared_ptr<T>(const LoadedArtifact&, AssetLoadError&)> decode,
        std::function<size_t(const T&)> estimateBytes = {},
        AssetLoadError* error = nullptr)
    {
        if (!decode || route.loaderId.empty() || route.codecId.empty() ||
            route.artifactType == NLS::Core::ArtifactType::Unknown)
        {
            if (error != nullptr)
                *error = {AssetLoadErrorCode::CodecUnavailable, "Invalid typed asset loader registration."};
            return false;
        }

        ResourceLoaderRegistration registration;
        registration.artifactType = route.artifactType;
        registration.loaderId = route.loaderId;
        registration.codecId = route.codecId;
        registration.lifetimeType = lifetimeType;
        registration.cppType = std::type_index(typeid(T));
        registration.runtimeTypeToken = Detail::RuntimeTypeToken(
            NLS::meta::GetStaticTypeKey<T>());
        if (registration.runtimeTypeToken.empty())
            registration.runtimeTypeToken = typeid(T).name();
        registration.decode = [decode = std::move(decode)](
            const LoadedArtifact& artifact,
            AssetLoadError& decodeError) -> std::shared_ptr<void>
        {
            return std::static_pointer_cast<void>(decode(artifact, decodeError));
        };
        if (estimateBytes)
        {
            registration.estimateBytes = [estimateBytes = std::move(estimateBytes)](
                const std::shared_ptr<void>& value)
            {
                return estimateBytes(*static_cast<const T*>(value.get()));
            };
        }
        return Register(std::move(registration), error);
    }

    template <typename T>
    bool RegisterStructured(
        NLS::Core::AssetTypeId assetTypeId,
        std::string schemaId,
        uint32_t schemaVersion,
        std::string loaderId,
        NLS::Core::ResourceLifetimeResourceType lifetimeType,
        std::function<size_t(const T&)> estimateBytes = {},
        AssetLoadError* error = nullptr)
    {
        if (assetTypeId.Empty() || schemaId.empty() || schemaVersion == 0u)
        {
            if (error != nullptr)
                *error = {
                    AssetLoadErrorCode::CodecUnavailable,
                    "Invalid structured asset definition binding."};
            return false;
        }

        return Register<T>(
            NLS::Core::ArtifactType::Structured,
            std::move(loaderId),
            lifetimeType,
            [assetTypeId = std::move(assetTypeId),
             schemaId = std::move(schemaId),
             schemaVersion](const LoadedArtifact& artifact, AssetLoadError& decodeError)
            {
                auto value = std::make_shared<T>();
                NLS::meta::Variant target(
                    *value,
                    NLS::meta::variant_policy::NoCopy {});
                NLS::Core::StructuredArtifactCodecOptions options;
                options.assetTypeId = assetTypeId;
                options.assetId = artifact.container.metadata.sourceAssetId;
                options.schemaId = schemaId;
                options.schemaVersion = schemaVersion;
                if (!DecodeStructuredValue(target, artifact, options, decodeError))
                    return std::shared_ptr<T> {};
                return value;
            },
            std::move(estimateBytes),
            error);
    }

    template <typename T>
    [[nodiscard]] NLS::Core::ResourceHandle<T> Load(
        const RuntimeAssetRef& reference,
        std::string ownerToken,
        AssetLoadError& error,
        NLS::Core::ResourceLifetimeOwnerKind ownerKind =
            NLS::Core::ResourceLifetimeOwnerKind::SceneInstance)
    {
        RequestScope scope(*this, error);
        if (!scope.active)
            return {};
        const auto* entry = reference.subAssetKey.empty() ? scope.database->ResolvePrimary(reference.assetId)
                                                         : scope.database->Resolve(reference);
        return LoadResolved<T>(scope.database, entry, std::move(ownerToken), error, ownerKind);
    }

    template<typename T>
    [[nodiscard]] Core::ResourceHandle<T> LoadByLocalIdentifier(Core::AssetId assetId, int64_t localId,
        AssetLoadError& error)
    {
        RequestScope scope(*this, error);
        if (!scope.active) return {};
        return LoadResolved<T>(scope.database, scope.database->ResolveByLocalIdentifierInFile(assetId, localId),
            {}, error, Core::ResourceLifetimeOwnerKind::SceneInstance);
    }

    // Defined with ObjectRef in ObjectReferenceResolver.h to keep that layer
    // out of the common loading header.
    template<typename Object, typename Version>
    [[nodiscard]] std::shared_ptr<Object> LoadReferencedObject(
        const ObjectIdentifier& reference, AssetLoadError& error,
        std::shared_ptr<const RuntimeAssetDatabase> snapshot = {});

    template<typename T>
    std::optional<Core::ResourceHandle<T>> LoadPublishedPath(const std::string& path, AssetLoadError& error)
    {
        RequestScope scope(*this, error);
        if (!scope.active)
            return Core::ResourceHandle<T>{};
        const auto* entry = scope.database->ResolveArtifactPath(path);
        if (!entry)
            return std::nullopt;
        return LoadResolved<T>(scope.database, entry, {}, error, Core::ResourceLifetimeOwnerKind::SceneInstance);
    }

private:
    template<typename T>
    [[nodiscard]] std::shared_ptr<T> GetOrCreateReferencedObject(
        const ObjectIdentifier& reference, AssetLoadError& error);
    friend class PathNamePersistentManager;
    friend struct AssetDecoder;
    template<typename T>
    Core::ResourceHandle<T> LoadResolved(const std::shared_ptr<const RuntimeAssetDatabase>& database, const RuntimeAssetManifestEntry* manifestEntry,
        std::string ownerToken, AssetLoadError& error, Core::ResourceLifetimeOwnerKind ownerKind,
        std::shared_ptr<const LoadedArtifact> preparedArtifact = {})
    {
        if (m_lifetimeRegistry == nullptr)
        {
            error = {AssetLoadErrorCode::DecodeFailed, "AssetLoadService has no ResourceLifetimeRegistry."};
            return {};
        }

        if (!manifestEntry)
        {
            error = {AssetLoadErrorCode::MissingReference, "Asset reference is absent from the active manifest."};
            return {};
        }
        auto registration = FindLoader<T>(manifestEntry->artifactType, manifestEntry->loaderId);
        if (!registration.has_value())
        {
            error = {AssetLoadErrorCode::CodecUnavailable, "No typed runtime asset loader is registered for the manifest route."};
            return {};
        }

        const auto cacheKey = MakeResourceCacheKey(*database, *manifestEntry, registration->runtimeTypeToken, error);
        if (cacheKey.empty())
            return {};
        size_t decodedBytes = 0u;
        auto resource = GetOrCreateCachedResource(manifestEntry->assetId, cacheKey, error, [&](AssetLoadError& failure) -> std::shared_ptr<void>
                                                  {
                if constexpr (std::same_as<T, NLS::Render::Texture2D>)
                {
                    bool handled = false;
                    auto prepared = TryCreatePreparedTexture(cacheKey, database, decodedBytes, handled, failure);
                    if (handled)
                        return prepared;
                }
                std::optional<LoadedArtifact> loadedArtifact;
                const LoadedArtifact* artifact = preparedArtifact.get();
                if (artifact == nullptr)
                {
                    loadedArtifact = ReadEntry(database, *manifestEntry, failure,
                        registration->artifactType, registration->loaderId, registration->codecId);
                    artifact = loadedArtifact ? &*loadedArtifact : nullptr;
                }
                if (artifact == nullptr)
                    return {};
                decodedBytes = artifact->container.payload.size();
                auto decoded = registration->decode(*artifact, failure);
                if constexpr (std::is_base_of_v<NLS::Object, std::remove_cv_t<T>>)
                    return Detail::FinalizeObjectResource<T>(std::move(decoded));
                return decoded; });

        if (!resource)
            return {};
        if (ownerToken.empty())
            ownerToken = "asset-load:" + cacheKey;
        NLS::Core::ResourceLifetimeAcquireRequest request;
        request.ownerToken = std::move(ownerToken);
        request.type = registration->lifetimeType;
        request.path = ResolveArtifactPath(manifestEntry->artifactPath).generic_string();
        request.ownerKind = ownerKind;
        request.estimatedBytes = registration->estimateBytes
            ? registration->estimateBytes(resource)
            : decodedBytes;

        const auto resourceId = m_lifetimeRegistry->Acquire(request);
        std::shared_ptr<const void> keepAlive = resource;
        const auto resolver = [resource](const NLS::Core::ResourceId&) -> T*
        {
            return static_cast<T*>(resource.get());
        };
        error = {};
        return NLS::Core::ResourceHandle<T>(
            *m_lifetimeRegistry,
            resourceId,
            request.ownerToken,
            resolver,
            std::move(keepAlive));
    }

public:
    template <typename T>
    [[nodiscard]] NLS::Core::ResourceHandle<T> Load(
        const RuntimeAssetRef& reference,
        std::string ownerToken = {},
        NLS::Core::ResourceLifetimeOwnerKind ownerKind =
            NLS::Core::ResourceLifetimeOwnerKind::SceneInstance)
    {
        AssetLoadError ignored;
        return Load<T>(reference, std::move(ownerToken), ignored, ownerKind);
    }

private:
    struct NLS_ENGINE_API RequestScope
    {
        RequestScope(const AssetLoadService& service, AssetLoadError& error,
            std::shared_ptr<const RuntimeAssetDatabase> snapshot = {});
        ~RequestScope();
        RequestScope(const RequestScope&) = delete;
        RequestScope& operator=(const RequestScope&) = delete;
        const AssetLoadService& service;
        std::shared_ptr<const RuntimeAssetDatabase> database;
        bool active = false;
    };

    struct ResourceLoaderRegistration
    {
        NLS::Core::ArtifactType artifactType = NLS::Core::ArtifactType::Unknown;
        std::string codecId;
        std::string loaderId;
        std::string runtimeTypeToken;
        NLS::Core::ResourceLifetimeResourceType lifetimeType =
            NLS::Core::ResourceLifetimeResourceType::GenericAsset;
        std::type_index cppType = std::type_index(typeid(void));
        std::function<std::shared_ptr<void>(const LoadedArtifact&, AssetLoadError&)> decode;
        std::function<size_t(const std::shared_ptr<void>&)> estimateBytes;
    };

    struct AsyncAssetResult
    {
        std::shared_ptr<const RuntimeAssetDatabase> database;
        RuntimeAssetManifestEntry entry;
        std::shared_ptr<const LoadedArtifact> artifact;
    };

    struct InFlightResource
    {
        std::mutex mutex;
        std::condition_variable condition;
        std::thread::id producerThread;
        bool ready = false;
        std::shared_ptr<void> resource;
        AssetLoadError error;
    };

    bool Register(ResourceLoaderRegistration registration, AssetLoadError* error);
    template<typename T>
    [[nodiscard]] std::optional<ResourceLoaderRegistration> FindLoader(
        Core::ArtifactType artifactType, std::string_view loaderId);
    [[nodiscard]] std::shared_ptr<AsyncAssetState> BeginAsyncLoad(
        const std::shared_ptr<const RuntimeAssetDatabase>& database,
        const RuntimeAssetManifestEntry& entry,
        const ResourceLoaderRegistration& registration,
        std::type_index cppType,
        std::shared_ptr<AsyncAssetInterest>& interest,
        AssetLoadError& error);
    [[nodiscard]] AssetAsyncStatus TakeAsyncAssetResult(
        const std::shared_ptr<AsyncAssetState>& state,
        AsyncAssetResult& result,
        AssetLoadError& error);
    static void PrepareAssetState(const std::shared_ptr<AsyncAssetState>& state);
    static void MarkAsyncAssetTerminal(const std::shared_ptr<AsyncAssetState>& state);
    AssetAsyncStatus PollTextureAsync(
        AssetLoadRequest<NLS::Render::Texture2D>& request,
        NLS::Core::ResourceHandle<NLS::Render::Texture2D>& result,
        AssetLoadError& error,
        NLS::Core::ResourceLifetimeOwnerKind ownerKind);
    template<typename T>
    AssetAsyncStatus PollGenericAsync(
        AssetLoadRequest<T>& request,
        NLS::Core::ResourceHandle<T>& result,
        AssetLoadError& error,
        NLS::Core::ResourceLifetimeOwnerKind ownerKind);
    static Core::ResourceLifetimeResourceType BuiltinLifetime(std::type_index cppType, Core::ArtifactType type);
    [[nodiscard]] static std::optional<ResourceLoaderRegistration> FindBuiltinLoader(
        std::type_index cppType, Core::ArtifactType type, std::string_view identity,
        AssetLoadService* service, const PathNamePersistentManager* player);
    template<typename T>
    [[nodiscard]] static std::optional<ResourceLoaderRegistration> ResolveLoader(
        Core::ArtifactType type, std::string_view identity, AssetLoadService* service,
        const PathNamePersistentManager* player);
    template<typename T>
    [[nodiscard]] static std::optional<ResourceLoaderRegistration> FindDeclaredLoader(
        Core::ArtifactType artifactType, std::string_view loaderId)
    {
        if constexpr (requires(const LoadedArtifact& artifact, AssetLoadError& error)
        {
            typename T::AssetDefinition;
            { T::DecodeArtifact(artifact, error) } -> std::same_as<std::shared_ptr<T>>;
        })
        {
            auto registration = FindDefinitionRoute(
                meta::GetStaticTypeKey<typename T::AssetDefinition>(), artifactType, loaderId);
            if (!registration)
                return std::nullopt;
            registration->cppType = std::type_index(typeid(T));
            registration->runtimeTypeToken = Detail::RuntimeTypeToken(meta::GetStaticTypeKey<T>());
            if (registration->runtimeTypeToken.empty())
                registration->runtimeTypeToken = typeid(T).name();
            registration->decode = [](const LoadedArtifact& artifact, AssetLoadError& error)
            {
                return std::static_pointer_cast<void>(T::DecodeArtifact(artifact, error));
            };
            return registration;
        }
        return std::nullopt;
    }
    [[nodiscard]] std::shared_ptr<void> GetOrCreateCachedResource(const Core::AssetId& source, const std::string& key,
                                                                  AssetLoadError& error, const std::function<std::shared_ptr<void>(AssetLoadError&)>& create);
    [[nodiscard]] std::shared_ptr<void> TryCreatePreparedTexture(const std::string& key,
        const std::shared_ptr<const RuntimeAssetDatabase>& database, size_t& decodedBytes,
        bool& handled, AssetLoadError& error);
    static void PrepareTextureState(const std::shared_ptr<AsyncTextureState>& state);
    [[nodiscard]] static std::optional<ResourceLoaderRegistration> FindDefinitionRoute(
        meta::TypeKey definitionTypeKey, Core::ArtifactType artifactType, std::string_view loaderId);
    [[nodiscard]] std::optional<ResourceLoaderRegistration> FindResourceLoader(
        std::type_index cppType,
        NLS::Core::ArtifactType artifactType,
        std::string_view loaderId) const;
    [[nodiscard]] static std::optional<ResourceLoaderRegistration> FindStructuredLoader(
        meta::TypeKey definitionTypeKey, Core::ArtifactType artifactType,
        std::string_view loaderId, void* (*getValue)(meta::Variant&));
    [[nodiscard]] static std::string MakeResourceCacheKey(const RuntimeAssetDatabase& database,
        const RuntimeAssetManifestEntry& entry, std::string_view runtimeTypeToken, AssetLoadError& error);

    [[nodiscard]] std::filesystem::path ResolveArtifactPath(
        const std::string& artifactPath) const;
    [[nodiscard]] static std::filesystem::path ResolveArtifactPathAtRoot(
        const std::filesystem::path& contentRoot, const std::string& artifactPath);

    std::optional<LoadedArtifact> ReadEntry(const std::shared_ptr<const RuntimeAssetDatabase>& database, const RuntimeAssetManifestEntry& entry,
        AssetLoadError& error, Core::ArtifactType type, std::string_view loaderId, std::string_view codecId) const;
    static std::optional<LoadedArtifact> ReadEntryAtRoot(const std::filesystem::path& contentRoot,
        const std::shared_ptr<const RuntimeAssetDatabase>& database, const RuntimeAssetManifestEntry& entry,
        AssetLoadError& error, Core::ArtifactType type, std::string_view loaderId, std::string_view codecId);

    std::shared_ptr<const RuntimeAssetDatabase> m_database;
    std::shared_ptr<const RuntimeAssetDatabase> m_pendingDatabase;
    std::filesystem::path m_contentRoot;
    NLS::Core::ResourceLifetimeRegistry* m_lifetimeRegistry = nullptr;
    mutable std::mutex m_resourceMutex;
    mutable size_t m_activeRequests = 0;
    size_t m_activeManifestReads = 0;
    std::unordered_map<const RuntimeAssetManifestEntry*, LoadedArtifact> m_preloadedArtifacts;
    bool m_closed = false;
    NLS::Map<std::string, std::weak_ptr<void>, NLS::Base::AllocationCategory::Engine> m_resourceCache;
    NLS::Map<std::string, std::shared_ptr<InFlightResource>, NLS::Base::AllocationCategory::Engine> m_inFlightResources;
    NLS::Map<std::string, std::weak_ptr<AsyncAssetState>, NLS::Base::AllocationCategory::Engine> m_asyncAssets;
    NLS::Vector<std::shared_ptr<AsyncAssetState>, NLS::Base::AllocationCategory::Engine> m_asyncAssetWork;
    NLS::Map<std::type_index, NLS::Vector<ResourceLoaderRegistration, NLS::Base::AllocationCategory::Engine>, NLS::Base::AllocationCategory::Engine> m_resourceLoaders;
};

template<typename T>
std::optional<AssetLoadService::ResourceLoaderRegistration> AssetLoadService::FindLoader(
    const Core::ArtifactType artifactType,
    const std::string_view loaderId)
{
    return ResolveLoader<T>(artifactType, loaderId, this, nullptr);
}

template<typename T>
std::optional<AssetLoadService::ResourceLoaderRegistration> AssetLoadService::ResolveLoader(
    Core::ArtifactType artifactType, std::string_view loaderId, AssetLoadService* service,
    const PathNamePersistentManager* player)
{
    const auto cppType = std::type_index(typeid(T));
    auto registration = service ? service->FindResourceLoader(cppType, artifactType, loaderId) : std::nullopt;
    if (!registration)
        registration = FindBuiltinLoader(cppType, artifactType, loaderId, service, player);
    if (registration)
        return registration;
    if (player)
    {
        const auto* descriptor = Core::AssetTypeRegistry::Get().FindDefinition(meta::GetStaticTypeKey<T>());
        if constexpr (requires { typename T::AssetDefinition; })
            descriptor = Core::AssetTypeRegistry::Get().FindDefinition(meta::GetStaticTypeKey<typename T::AssetDefinition>());
        if (!descriptor)
            return std::nullopt;
        const auto route = std::find_if(descriptor->artifactRoutes.begin(), descriptor->artifactRoutes.end(), [&](const auto& candidate)
                                        { return candidate.artifactType == artifactType && candidate.codecId == loaderId; });
        if (route == descriptor->artifactRoutes.end())
            return std::nullopt;
        loaderId = route->loaderId;
    }
    registration = FindDeclaredLoader<T>(artifactType, loaderId);
    if (!registration)
    {
        registration = FindStructuredLoader(
            NLS::meta::GetStaticTypeKey<T>(), artifactType, loaderId,
            [](meta::Variant& value) -> void*
            {
                return std::addressof(value.GetValue<std::remove_cv_t<T>>());
            });
    }
    return registration;
}

template<typename T>
AssetLoadRequest<T> AssetLoadService::LoadAsync(
    const RuntimeAssetRef& reference,
    AssetLoadError& error,
    std::string ownerToken,
    std::shared_ptr<const RuntimeAssetDatabase> snapshot)
{
    AssetLoadRequest<T> request;
    RequestScope scope(*this, error, std::move(snapshot));
    if (!scope.active)
        return request;
    if (m_lifetimeRegistry == nullptr)
    {
        error = {AssetLoadErrorCode::AsyncUnavailable, "AssetLoadService has no ResourceLifetimeRegistry."};
        return request;
    }
    const auto* entry = reference.subAssetKey.empty() ? scope.database->ResolvePrimary(reference.assetId)
                                                     : scope.database->Resolve(reference);
    if (entry == nullptr)
    {
        error = {AssetLoadErrorCode::MissingReference, "Asset reference is absent from the active manifest."};
        return request;
    }
    const auto registration = FindLoader<T>(entry->artifactType, entry->loaderId);
    if (!registration)
    {
        error = {AssetLoadErrorCode::CodecUnavailable,
            "No typed runtime asset loader is registered for the manifest route."};
        return request;
    }
    request.m_state = BeginAsyncLoad(
        scope.database, *entry, *registration, std::type_index(typeid(T)), request.m_interest, error);
    if (request.m_state)
        request.m_ownerToken = std::move(ownerToken);
    return request;
}

template<typename T>
AssetAsyncStatus AssetLoadService::PollAsync(
    AssetLoadRequest<T>& request,
    NLS::Core::ResourceHandle<T>& result,
    AssetLoadError& error,
    const NLS::Core::ResourceLifetimeOwnerKind ownerKind)
{
    if constexpr (std::same_as<T, NLS::Render::Texture2D>)
        return PollTextureAsync(request, result, error, ownerKind);
    else
        return PollGenericAsync(request, result, error, ownerKind);
}

template<typename T>
AssetAsyncStatus AssetLoadService::PollGenericAsync(
    AssetLoadRequest<T>& request,
    NLS::Core::ResourceHandle<T>& result,
    AssetLoadError& error,
    const NLS::Core::ResourceLifetimeOwnerKind ownerKind)
{
    if (!request.m_state)
    {
        error = {AssetLoadErrorCode::Cancelled, "The asset request is no longer active."};
        return AssetAsyncStatus::Failed;
    }
    AsyncAssetResult loaded;
    const auto status = TakeAsyncAssetResult(request.m_state, loaded, error);
    if (status != AssetAsyncStatus::Ready)
    {
        if (status == AssetAsyncStatus::Failed)
            request.Reset();
        return status;
    }
    RequestScope scope(*this, error, loaded.database);
    if (!scope.active)
    {
        request.Reset();
        return AssetAsyncStatus::Failed;
    }
    auto handle = LoadResolved<T>(scope.database, &loaded.entry, std::move(request.m_ownerToken),
        error, ownerKind, std::move(loaded.artifact));
    if (!handle)
    {
        request.Reset();
        return AssetAsyncStatus::Failed;
    }
    result = std::move(handle);
    MarkAsyncAssetTerminal(request.m_state);
    request.Reset();
    return AssetAsyncStatus::Ready;
}
}
