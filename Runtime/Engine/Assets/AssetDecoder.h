#pragma once

#include "Assets/AssetLoadService.h"

namespace NLS::Engine
{
/// @brief A typed artifact decoder shared by development and packaged asset readers.
struct AssetDecoder
{
    using Lifetime = Core::ResourceLifetimeResourceType;
    using Decode = std::shared_ptr<void> (*)(const LoadedArtifact&, AssetLoadError&, AssetLoadService*, const PathNamePersistentManager*);

    std::type_index cppType;
    Core::ArtifactType type;
    Lifetime lifetime;
    std::string typeToken;
    Decode decode;
    Core::AssetType descriptorType;

    /// @brief Attaches a decoder to the resource type at its implementation site.
    /// @tparam T Runtime resource.
    /// @tparam Function Typed decoder, optionally taking a service and a player context.
    /// @param artifactType Serialized artifact identity.
    /// @param category Resource lifetime accounting category.
    /// @param descriptor Optional descriptor for noncanonical loader names.
    /// @return A module-owned declaration valid for the lifetime of the engine.
    template<typename T, auto Function>
    static AssetDecoder Declare(Core::ArtifactType artifactType, Lifetime category = Lifetime::GenericAsset,
                                Core::AssetType descriptor = Core::AssetType::Unknown)
    {
        auto token = Detail::RuntimeTypeToken(meta::GetStaticTypeKey<T>());
        if (token.empty())
            token = typeid(T).name();
        return {typeid(T), artifactType, category, std::move(token), [](const LoadedArtifact& artifact, AssetLoadError& error, AssetLoadService* service, const PathNamePersistentManager* player) -> std::shared_ptr<void>
                {
                    if constexpr (requires { Function(artifact, error, service, player); })
                        return Function(artifact, error, service, player);
                    else
                        return Function(artifact, error);
                },
                descriptor};
    }

    AssetDecoder(AssetDecoder&&) = delete;
    AssetDecoder(const AssetDecoder&) = delete;

    /// @brief Binds a decoder for one resource and artifact pair.
    /// @param resource Concrete C++ resource type.
    /// @param artifactType Serialized artifact identity.
    /// @param category Resource lifetime category.
    /// @param token Resource cache identity.
    /// @param function Resource construction callback.
    /// @param descriptor Optional owning source descriptor.
    AssetDecoder(std::type_index resource, Core::ArtifactType artifactType, Lifetime category,
                 std::string token, Decode function, Core::AssetType descriptor);

    /// @brief Resolves a material dependency using the same snapshot as its owner.
    /// @tparam T Resource type to load.
    /// @param service Development load service.
    /// @param artifact Material being loaded.
    /// @param entry Referenced manifest entry.
    /// @param error Failure details.
    /// @return A handle retaining the decoded resource.
    template<typename T>
    static Core::ResourceHandle<T> LoadDependency(AssetLoadService& service, const LoadedArtifact& artifact,
                                                  const RuntimeAssetManifestEntry* entry, AssetLoadError& error)
    {
        return service.LoadResolved<T>(artifact.snapshot, entry, {}, error, Core::ResourceLifetimeOwnerKind::SceneInstance);
    }

    const AssetDecoder* next = nullptr;
};

/// @brief Builds an object from a validated artifact using its declared reload contract.
/// @tparam T Resource implementing Reload.
/// @param artifact Validated container and snapshot.
/// @param error Receives the resource diagnostic on failure.
/// @return An initialized resource, or null on failure.
template<typename T>
std::shared_ptr<T> ReloadAsset(const LoadedArtifact& artifact, AssetLoadError& error)
{
    auto value = std::make_shared<T>();
    std::string message;
    if constexpr (requires { value->Reload(artifact, artifact.entry.contentHash, message); })
    {
        if (value->Reload(artifact, artifact.entry.contentHash, message))
            return value;
    }
    else if (value->Reload(artifact, artifact.entry.artifactType, artifact.entry.contentHash, message))
        return value;
    error = {AssetLoadErrorCode::DecodeFailed, std::move(message)};
    return {};
}
} // namespace NLS::Engine
