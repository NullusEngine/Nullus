#pragma once

#include <string>
#include <type_traits>

#include "Assets/AssetId.h"
#include "Core/ServiceLocator.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Engine/Assets/AssetLoadService.h"
#include "Serialize/ObjectGraphDocument.h"
#include "Serialize/ObjectRef.h"
#include "Serialize/PathNamePersistentManager.h"

namespace NLS::Engine
{
    // The stable ObjectRef target is distinct from a versioned resource. The
    // service keeps only a weak identity cache; SetVersion owns a normal handle.
    template<typename T>
    std::shared_ptr<T> AssetLoadService::GetOrCreateReferencedObject(
        const ObjectIdentifier& reference, AssetLoadError& error)
    {
        static_assert(std::is_base_of_v<NLS::Object, T>);
        const auto identity = reference.guid.IsValid() ? reference.guid.ToString() : reference.filePath;
        const auto key = "object-ref:" + identity + ":" + std::to_string(reference.localIdentifierInFile) + ":" + std::to_string(static_cast<int32_t>(reference.fileType)) + ":" + typeid(T).name();
        return std::static_pointer_cast<T>(GetOrCreateCachedResource(Core::AssetId(reference.guid), key, error, [&reference](AssetLoadError& failure) -> std::shared_ptr<void>
                                                                     {
                auto object = std::make_shared<T>();
                if (PersistentManager::Instance().BindObjectIdentifier(*object, reference) == InstanceID_None)
                {
                    failure = {AssetLoadErrorCode::IdentityMismatch,
                        "The asset identity is already bound to another live object."};
                    return {};
                }
                return object; }));
    }

    template<typename Object, typename Version>
    std::shared_ptr<Object> AssetLoadService::LoadReferencedObject(
        const ObjectIdentifier& reference, AssetLoadError& error,
        std::shared_ptr<const RuntimeAssetDatabase> snapshot)
    {
        if (!reference.IsAsset())
        {
            error = {AssetLoadErrorCode::MissingReference, "A stable asset object reference is required."};
            return {};
        }
        RequestScope scope(*this, error, std::move(snapshot));
        if (!scope.active)
            return {};
        const auto* entry = scope.database->ResolveObject(reference);
        auto version = LoadResolved<Version>(scope.database, entry, {}, error,
            Core::ResourceLifetimeOwnerKind::SceneInstance);
        if (!version)
            return {};
        auto object = GetOrCreateReferencedObject<Object>(reference, error);
        if (!object)
            return {};
        {
            // Publish only if this request's snapshot is still current. No I/O
            // or dependency loading occurs while holding the service lock.
            std::lock_guard lock(m_resourceMutex);
            if (m_database != scope.database)
            {
                error = {AssetLoadErrorCode::SnapshotChanged, "The asset manifest changed during loading."};
                return {};
            }
            if (!object->SetVersion(std::move(version)))
            {
                error = {AssetLoadErrorCode::DecodeFailed, "Could not publish the asset resource version."};
                return {};
            }
        }
        error = {};
        return object;
    }

    inline const RuntimeAssetManifestEntry* ResolveRuntimeAssetReferenceEntry(
        const ObjectIdentifier& reference)
    {
        if (!reference.IsAsset() ||
            !Core::ServiceLocator::Contains<RuntimeAssetDatabase>())
        {
            return nullptr;
        }

        const auto& runtimeAssets = NLS_SERVICE(RuntimeAssetDatabase);
        return runtimeAssets.ResolveObject(reference);
    }

    inline std::string ResolveRuntimeAssetReferenceSubAssetKey(const ObjectIdentifier& reference)
    {
        const auto* entry = ResolveRuntimeAssetReferenceEntry(reference);
        return entry != nullptr ? entry->subAssetKey : std::string {};
    }

    template <typename T>
    Core::ResourceHandle<T> LoadReferencedAsset(const ObjectIdentifier& reference, std::string& error)
    {
        const auto* player = PathNamePersistentManager::Active();
        if (!reference.IsAsset() || (!player && !Core::ServiceLocator::Contains<AssetLoadService>()))
        {
            error = "Asset reference has no active manifest entry or loading session.";
            return {};
        }
        AssetLoadError loadError;
        auto result = player ? player->Load<T>({{}, {}, reference.filePath, reference.localIdentifierInFile}, {}, loadError) :
                               NLS_SERVICE(AssetLoadService).LoadByLocalIdentifier<T>(Core::AssetId(reference.guid), reference.localIdentifierInFile, loadError);
        if (!result)
        {
            error = std::move(loadError.message);
            return {};
        }
        if (PersistentManager::Instance().BindObjectIdentifier(*result.Get(), reference) == InstanceID_None)
        {
            error = "The asset identity is already bound to another live object.";
            return {};
        }
        error.clear();
        return result;
    }

    /// @brief Loads an object and its resource version from the active publication.
    /// @tparam Object Stable object type.
    /// @tparam Version Immutable decoded version.
    /// @param reference External object to load.
    /// @param error Receives failure details.
    /// @param snapshot Optional pinned development snapshot.
    /// @return Bound object or an empty result.
    template<typename Object, typename Version>
    std::shared_ptr<Object> LoadPublishedObject(
        const ObjectIdentifier& reference, std::string& error, std::shared_ptr<const RuntimeAssetDatabase> snapshot = {})
    {
        AssetLoadError failure;
        std::shared_ptr<Object> result;
        if (const auto* player = PathNamePersistentManager::Active())
            result = player->LoadReferencedObject<Object, Version>(reference, failure);
        else if (Core::ServiceLocator::Contains<AssetLoadService>())
            result = Core::ServiceLocator::Get<AssetLoadService>().LoadReferencedObject<Object, Version>(reference, failure, std::move(snapshot));
        if (!result)
            error = failure.message.empty() ? "No active publication for the requested object." : std::move(failure.message);
        else
            error.clear();
        return result;
    }

    inline std::string ResolveAssetReferencePath(const ObjectIdentifier& reference)
    {
        if (!reference.IsAsset())
            return {};

        if (Core::ServiceLocator::Contains<RuntimeAssetDatabase>())
        {
            const auto* entry = ResolveRuntimeAssetReferenceEntry(reference);
            if (entry == nullptr)
                return reference.filePath;

            if (!reference.guid.IsValid())
                return entry->filePath;

            if (!entry->artifactPath.empty())
            {
                auto updatedReference = reference;
                updatedReference.filePath = entry->artifactPath;
                PersistentManager::Instance().ObjectIdentifierToInstanceID(updatedReference);
            }
            return entry->artifactPath;
        }

        return reference.filePath;
    }

    template <typename T>
    bool BindResolvedObjectReference(T& object, ObjectRef<T>& reference)
        requires Detail::IsCompleteObjectTargetV<T>
    {
        ObjectIdentifier identifier;
        if (!PersistentManager::Instance().InstanceIDToObjectIdentifier(reference.GetInstanceID(), identifier))
            return false;

        const auto instanceID = PersistentManager::Instance().BindObjectIdentifier(object, identifier);
        if (instanceID == InstanceID_None)
            return false;

        // Publishing the resolved identity must not drop the generation guard:
        // SetInstanceID() clears it, which would leave the bound reference
        // resolving by InstanceID alone again. Stamp the live object's
        // generation instead so a later slot reuse is still rejected.
        reference.SetInstanceIDWithGeneration(instanceID, object.GetGeneration());
        return true;
    }
}
