#pragma once

#include "Assets/AssetLoadService.h"
#include "Assets/PlayerArtifactTransfer.h"

#include <initializer_list>

namespace NLS::Engine
{
/// @brief A typed artifact decoder shared by development and packaged asset readers.
struct AssetDecoder
{
    using Lifetime = Core::ResourceLifetimeResourceType;
    using Decode = std::shared_ptr<void> (*)(const LoadedArtifact&, AssetLoadError&, AssetLoadService*, const PathNamePersistentManager*);

    std::type_index cppType;
    Lifetime lifetime;
    std::string typeToken;
    Decode decode;

    /// @brief Attaches a decoder to the resource type at its implementation site.
    /// @tparam T Runtime resource.
    /// @tparam Function Typed decoder, optionally taking a service and a player context.
    /// @param category Resource lifetime accounting category.
    /// @return A module-owned declaration valid for the lifetime of the engine.
    template<typename T, auto Function>
    static AssetDecoder Declare(Lifetime category = Lifetime::GenericAsset)
    {
        auto token = Detail::RuntimeTypeToken(meta::GetStaticTypeKey<T>());
        if (token.empty())
            token = typeid(T).name();
        return {typeid(T), category, std::move(token), [](const LoadedArtifact& artifact, AssetLoadError& error, AssetLoadService* service, const PathNamePersistentManager* player) -> std::shared_ptr<void>
                {
                    if constexpr (requires { Function(artifact, error, service, player); })
                        return Function(artifact, error, service, player);
                    else
                        return Function(artifact, error);
                }};
    }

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
};

/// @brief Links an artifact's runtime views and player conversion at its implementation site.
class ArtifactCodec final
{
public:
    /// @brief Declares an engine-owned codec with static storage duration.
    /// @param types Artifact types sharing the same representation.
    /// @param views Typed runtime views of that representation.
    /// @param transfer Player conversion, defaulting to ordinary structured fields.
    ArtifactCodec(std::initializer_list<Core::ArtifactType> types, std::initializer_list<AssetDecoder> views,
                  PlayerArtifactTransfer transfer = {});

    ArtifactCodec(const ArtifactCodec&) = delete;
    ArtifactCodec& operator=(const ArtifactCodec&) = delete;

    /// @brief Looks up a typed view without constructing a resource.
    /// @param type Artifact read from a validated file or development manifest.
    /// @param resource Requested C++ type.
    /// @return Matching decoder or null for an unsupported view.
    static const AssetDecoder* Find(Core::ArtifactType type, std::type_index resource);

private:
    friend NLS_ENGINE_API const PlayerArtifactTransfer& GetPlayerArtifactTransfer(Core::ArtifactType type);
    std::vector<AssetDecoder> m_views;
    PlayerArtifactTransfer m_transfer;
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
