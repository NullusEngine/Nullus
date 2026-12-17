#pragma once

#include "Assets/RuntimeAssetDatabase.h"
#include "Assets/AssetLoadService.h"
#include "Core/ServiceLocator.h"
#include "Assets/SerializedFile.h"
#include "Serialize/PersistentManager.h"

namespace NLS::Render
{
class Shader;
class TextureCube;
class Mesh;
class Material;
} // namespace NLS::Render

namespace NLS::UI
{
class UIDocument;
class UIStyleSheet;
class UILocalizationTable;
} // namespace NLS::UI

namespace NLS::Engine
{
/// @brief Resolves objects in packaged serialized files by portable file name and file-local number.
class NLS_ENGINE_API PathNamePersistentManager final : public PersistentManager
{
public:
    /// @brief Indexes the packaged file collection.
    /// @param manifest Path-based player publication.
    /// @throws std::invalid_argument For an ambiguous or invalid file identity.
    explicit PathNamePersistentManager(RuntimeAssetManifest manifest);

    /// @brief Finds the active player file collection.
    /// @return Null for a development session or when no manifest is installed.
    [[nodiscard]] static const PathNamePersistentManager* Active();

    /// @brief Pins the active immutable publication for a resource decode.
    /// @return A snapshot, or null if this manager is no longer active.
    [[nodiscard]] std::shared_ptr<const RuntimeAssetDatabase> CurrentManifestSnapshot() const;

    /// @brief Resolves a packaged reference.
    /// @param reference Serialized file and local object number.
    /// @return Matching entry, or null for a missing or GUID-based reference.
    const RuntimeAssetManifestEntry* Resolve(const RuntimeAssetRef& reference) const override;

    /// @brief Finds the unambiguous primary object of a file.
    /// @param file Portable serialized file name.
    /// @return Primary entry, or null when absent or ambiguous.
    const RuntimeAssetManifestEntry* ResolvePrimary(const FileIdentifier& file) const override;

    /// @brief Resolves a local number in a specific packaged file.
    /// @param file Portable serialized file name.
    /// @param localIdentifierInFile Object number in that file.
    /// @return Matching entry or null.
    const RuntimeAssetManifestEntry* ResolveByLocalIdentifierInFile(
        const FileIdentifier& file, int64_t localIdentifierInFile) const override;

    /// @brief Resolves a content-addressed storage path.
    /// @param path Physical or portable artifact location.
    /// @return Matching entry, or null when storage is shared by multiple objects.
    const RuntimeAssetManifestEntry* ResolveArtifactPath(const std::string& path) const override;

    /// @brief Reads a verified serialized file through the mounted content table.
    /// @param reference Published file and local ID.
    /// @param expectedType Required root type, or Unknown to take it from the serialized type table.
    /// @param error Receives a diagnostic on a missing or inconsistent file.
    /// @return The file with validated type, object and external tables.
    [[nodiscard]] std::optional<Core::SerializedFile> Read(
        const RuntimeAssetRef& reference, Core::ArtifactType expectedType, std::string& error) const;

    /// @brief Resolves a root from the packaged launch settings.
    /// @param path Logical file name from Game.ini.
    /// @param localId Decimal file-local identifier from Game.ini.
    /// @param expectedType Required startup scene type.
    /// @return The published root, or null for an invalid setting.
    [[nodiscard]] const RuntimeAssetManifestEntry* ResolveRoot(
        std::string_view path, std::string_view localId, Core::ArtifactType expectedType) const;

    /// @brief Decodes a resource using the serialized type and retains its lifetime lease.
    /// @tparam T Requested runtime resource type.
    /// @param reference Packaged file and local ID.
    /// @param ownerToken Optional lifetime owner label.
    /// @param error Failure reason when no resource can be produced.
    /// @param ownerKind Resource lifetime category.
    /// @return A leased resource or an empty handle.
    template<typename T>
    [[nodiscard]] Core::ResourceHandle<T> Load(
        const RuntimeAssetRef& reference, std::string ownerToken, AssetLoadError& error,
        Core::ResourceLifetimeOwnerKind ownerKind = Core::ResourceLifetimeOwnerKind::SceneInstance) const
    {
        const auto* entry = Resolve(reference);
        if (!entry || !Core::ServiceLocator::Contains<Core::ResourceLifetimeRegistry>())
        {
            error = {AssetLoadErrorCode::MissingReference, "Packaged resource or lifetime registry is unavailable."};
            return {};
        }
        const auto key = entry->filePath + "#" + std::to_string(entry->localIdentifierInFile) + ":" + typeid(T).name();
        auto resource = GetOrCreate(key, error, [&]() -> std::shared_ptr<void>
                                    {
            auto file = Read(entry->Reference(), Core::ArtifactType::Unknown, error.message);
            if (!file)
            {
                error.code = AssetLoadErrorCode::CorruptArtifact;
                return {};
            }
            const auto& type = file->metadata.types.front();
            auto published = *entry;
            published.artifactType = type.artifactType;
            published.loaderId = type.schemaName;
            published.codecId = type.codecId;
            const auto snapshot = CurrentManifestSnapshot();
            if (!snapshot)
            {
                error = {AssetLoadErrorCode::SnapshotChanged, "Packaged resource publication has changed."};
                return {};
            }
            LoadedArtifact artifact{std::move(published), std::move(*file), entry->artifactPath, snapshot};
            auto decoded = Decode(artifact, error, std::type_identity<T>{});
            if constexpr (std::is_base_of_v<NLS::Object, std::remove_cv_t<T>>)
                return Detail::FinalizeObjectResource<T>(std::move(decoded));
            return decoded; });
        if (!resource)
            return {};
        if (ownerToken.empty())
            ownerToken = "player:" + key;
        auto& registry = Core::ServiceLocator::Get<Core::ResourceLifetimeRegistry>();
        const auto id = registry.Acquire({ownerToken, LifetimeType(entry->artifactType), entry->artifactPath, 0u, ownerKind});
        error = {};
        return Core::ResourceHandle<T>(registry, id, std::move(ownerToken), [resource](const Core::ResourceId&)
                                       { return static_cast<T*>(resource.get()); },
                                       resource);
    }

    /// @brief Loads a stable engine object backed by a decoded resource version.
    /// @tparam Object Engine object type.
    /// @tparam Version Resource version type.
    /// @param reference Persistent object identity.
    /// @param error Failure reason.
    /// @return Shared object bound to the packaged identity.
    template<typename Object, typename Version>
    [[nodiscard]] std::shared_ptr<Object> LoadReferencedObject(const ObjectIdentifier& reference, AssetLoadError& error) const
    {
        const auto* entry = ResolveObject(reference);
        if (!entry)
        {
            error = {AssetLoadErrorCode::MissingReference, "The packaged object is missing."};
            return {};
        }
        const auto key = "object:" + reference.filePath + "#" + std::to_string(reference.localIdentifierInFile) + ":" + typeid(Object).name();
        return std::static_pointer_cast<Object>(GetOrCreate(key, error, [&]() -> std::shared_ptr<void>
                                                            {
            auto version = Load<Version>(entry->Reference(), {}, error);
            if (!version)
                return {};
            auto object = std::make_shared<Object>();
            if (!object->SetVersion(std::move(version)) ||
                PersistentManager::Instance().BindObjectIdentifier(*object, reference) == InstanceID_None)
            {
                error = {AssetLoadErrorCode::IdentityMismatch, "Cannot bind the packaged object."};
                return {};
            }
            return object; }));
    }

private:
    std::shared_ptr<void> Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<Render::Shader>) const;
    std::shared_ptr<void> Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<Render::Texture2D>) const;
    std::shared_ptr<void> Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<Render::TextureCube>) const;
    std::shared_ptr<void> Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<Render::Mesh>) const;
    std::shared_ptr<void> Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<Render::Material>) const;
    std::shared_ptr<void> Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<UI::UIDocument>) const;
    std::shared_ptr<void> Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<UI::UIStyleSheet>) const;
    std::shared_ptr<void> Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<UI::UILocalizationTable>) const;
    template<typename T>
    [[nodiscard]] std::shared_ptr<void> Decode(const LoadedArtifact& artifact, AssetLoadError& error, std::type_identity<T>) const
    {
        if constexpr (requires(T& object, std::string& message) { object.Reload(artifact, artifact.entry.contentHash, message); })
        {
            auto object = std::make_shared<T>();
            if (object->Reload(artifact, artifact.entry.contentHash, error.message))
                return object;
            error.code = AssetLoadErrorCode::DecodeFailed;
            return {};
        }
        else if constexpr (requires(T& object, std::string& message) { object.Reload(artifact, artifact.entry.artifactType, artifact.entry.contentHash, message); })
        {
            auto object = std::make_shared<T>();
            if (object->Reload(artifact, artifact.entry.artifactType, artifact.entry.contentHash, error.message))
                return object;
            error.code = AssetLoadErrorCode::DecodeFailed;
            return {};
        }
        else
        {
            const auto type = artifact.entry.artifactType;
            const auto& loader = artifact.entry.loaderId;
            auto route = AssetLoadService::FindDeclaredLoader<T>(type, loader);
            if (!route)
                route = AssetLoadService::FindStructuredLoader(meta::GetStaticTypeKey<T>(), type, loader, [](meta::Variant& value) -> void*
                                                               { return std::addressof(value.GetValue<std::remove_cv_t<T>>()); });
            if (route)
                return route->decode(artifact, error);
            error = {AssetLoadErrorCode::TypeMismatch, "The serialized type has no matching runtime decoder."};
            return {};
        }
    }
    static Core::ResourceLifetimeResourceType LifetimeType(Core::ArtifactType type);
    std::shared_ptr<void> GetOrCreate(const std::string& key, AssetLoadError& error, const std::function<std::shared_ptr<void>()>& create) const;

    mutable std::recursive_mutex m_resourceMutex;
    mutable std::unordered_map<std::string, std::weak_ptr<void>> m_resources;
    mutable std::weak_ptr<const RuntimeAssetDatabase> m_snapshot;
    std::unordered_map<std::string, std::unordered_map<int64_t, size_t>> m_objects;
    std::unordered_map<std::string, size_t> m_storage;
};
} // namespace NLS::Engine
