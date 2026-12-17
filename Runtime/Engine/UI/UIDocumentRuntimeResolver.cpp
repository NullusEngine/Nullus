#include "Engine/UI/UIDocumentRuntimeResolver.h"
#include "UI/Documents/UIDocumentResourceResolver.h"
#include "Engine/Assets/AssetLoadService.h"
#include "Engine/Serialize/PathNamePersistentManager.h"

#include <string>
#include <unordered_map>
#include <utility>

#include "Core/ServiceLocator.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Resources/Texture2D.h"
#include "UI/Text/UIFontAtlas.h"
#include "UI/Rendering/UiDrawDataSnapshot.h"

// The runtime implementation of the document resource resolver.
//
// It lives here rather than beside the interface because it resolves through the asset database, the texture manager
// and the renderer -- all of which sit above the UI core's target. Keeping it in the core would make the core depend
// on the engine, and the engine already depends on the core for UI documents.
namespace NLS::Engine
{
    // The resolver interface and its result type live in the shared UI core, which
    // moved to NLS::UI::Core. This file is in NLS::Engine::UI, so the names are
    // pulled in explicitly rather than left unqualified.
    using NLS::UI::IUIDocumentResourceResolver;
    using NLS::UI::UIFontReference;
    using NLS::UI::UIResolvedTexture;
    using NLS::UI::UITextureReference;

    namespace
    {
        struct ResourceKey
        {
            std::string assetId;
            std::string subAssetKey;

            friend bool operator==(const ResourceKey&, const ResourceKey&) = default;
        };

        struct ResourceKeyHash
        {
            size_t operator()(const ResourceKey& key) const noexcept
            {
                size_t hash = std::hash<std::string>{}(key.assetId);
                hash ^= std::hash<std::string>{}(key.subAssetKey) +
                    0x9e3779b9u + (hash << 6u) + (hash >> 2u);
                return hash;
            }
        };

        ResourceKey MakeKey(const UITextureReference& reference)
        {
            return {reference.GetAssetId().IsValid() ? reference.GetAssetIdString() : reference.GetResourcePath(), reference.GetSubAssetKey()};
        }

        ResourceKey MakeKey(const UIFontReference& reference)
        {
            return {reference.GetAssetId().IsValid() ? reference.GetAssetIdString() : reference.GetResourcePath(), reference.GetSubAssetKey()};
        }

        struct TextureEntry
        {
            AssetLoadRequest<Render::Texture2D> request;
            Core::ResourceHandle<Render::Texture2D> texture;
            std::shared_ptr<const RuntimeAssetDatabase> snapshot;
            std::shared_ptr<Render::RHITextureView> view;
            NLS::UI::UiTextureId textureId {};
            UIResolvedTexture resolved {};
            bool failed = false;
        };

        struct FontEntry
        {
            uint64_t fontId = 0u;
            bool loaded = false;
            bool failed = false;
        };

        class RuntimeUIDocumentResourceResolver final : public IUIDocumentResourceResolver
        {
        public:
            ~RuntimeUIDocumentResourceResolver() override
            {
                for (auto& [key, entry] : m_textures)
                {
                    (void)key;
                    ReleaseTextureEntry(entry);
                }
                for (const auto& [key, entry] : m_fonts)
                {
                    (void)key;
                    if (entry.fontId != 0u)
                        NLS::UI::GetSharedUIFontAtlas().InvalidateFont(entry.fontId, 0u);
                }
            }

            std::optional<UIResolvedTexture> ResolveTexture(
                const UITextureReference& reference) override
            {
                if (reference.IsNull())
                    return std::nullopt;

                const auto* player = PathNamePersistentManager::Active();
                auto* assets = Core::ServiceLocator::Contains<AssetLoadService>() ? &Core::ServiceLocator::Get<AssetLoadService>() : nullptr;
                if (!player && !assets)
                    return std::nullopt;
                auto& entry = m_textures[MakeKey(reference)];
                const auto snapshot = player ? player->CurrentManifestSnapshot() : assets->CurrentManifestSnapshot();
                if (entry.snapshot && entry.snapshot != snapshot)
                {
                    ReleaseTextureEntry(entry);
                    entry = {};
                }
                if (entry.failed)
                    return std::nullopt;
                if (entry.resolved.IsValid())
                {
                    if (entry.texture)
                        return entry.resolved;
                    ReleaseTextureEntry(entry);
                    entry = {};
                }
                if (player && !entry.texture)
                {
                    const auto* resource = snapshot ? snapshot->ResolveSourcePath(reference.GetResourcePath(), Core::ArtifactType::Texture) : nullptr;
                    if (!resource)
                        return std::nullopt;
                    AssetLoadError error;
                    entry.snapshot = snapshot;
                    entry.texture = player->Load<Render::Texture2D>(resource->Reference(), {}, error);
                    if (!entry.texture)
                    {
                        entry.failed = true;
                        return std::nullopt;
                    }
                }
                if (!player && !reference.GetAssetId().IsValid())
                {
                    entry.failed = true;
                    return std::nullopt;
                }
                if (!entry.texture && !entry.request)
                {
                    AssetLoadError error;
                    entry.snapshot = snapshot;
                    entry.request = assets->LoadAsync<Render::Texture2D>(
                        {reference.GetAssetId(), reference.GetSubAssetKey()}, error);
                    if (!entry.request)
                    {
                        entry.failed = error.code != AssetLoadErrorCode::AsyncUnavailable;
                        return std::nullopt;
                    }
                }
                if (!entry.texture)
                {
                    AssetLoadError error;
                    const auto status = assets->PollAsync(entry.request, entry.texture, error);
                    if (status == AssetAsyncStatus::Failed)
                    {
                        if (error.code == AssetLoadErrorCode::SnapshotChanged ||
                            error.code == AssetLoadErrorCode::AsyncUnavailable)
                        {
                            ReleaseTextureEntry(entry);
                            entry = {};
                        }
                        else
                            entry.failed = true;
                    }
                    if (status != AssetAsyncStatus::Ready)
                        return std::nullopt;
                }

                // The resource exists but its RHI upload may still be completing.
                auto* texture = entry.texture.Get();
                if (texture == nullptr || texture->GetTextureHandle() == nullptr)
                    return std::nullopt;

                const auto view =
                    texture->GetOrCreateExplicitTextureView(entry.texture.Id().normalizedPath);
                if (view == nullptr)
                {
                    entry.failed = true;
                    return std::nullopt;
                }

                auto* driver = Render::TryGetLocatedDriver();
                if (driver == nullptr)
                    return std::nullopt;

                if (entry.view != view)
                {
                    if (entry.textureId.IsValid() && entry.view != nullptr)
                    {
                        Render::DriverUIAccess::ReleaseUiTextureView(
                            *driver,
                            entry.view);
                    }
                    entry.view = view;
                    entry.textureId = Render::DriverUIAccess::RegisterUiTextureView(
                        *driver,
                        view,
                        NLS::UI::UiTextureSynchronizationScope::PreviousFrameOrStatic);
                }
                if (!entry.textureId.IsValid())
                {
                    entry.failed = true;
                    return std::nullopt;
                }

                entry.resolved = {
                    entry.textureId.value,
                    entry.textureId.generation,
                    texture->width,
                    texture->height };
                return entry.resolved;
            }

            std::optional<uint64_t> ResolveFont(
                const UIFontReference& reference) override
            {
                if (reference.IsNull())
                    return std::nullopt;

                auto& entry = m_fonts[MakeKey(reference)];
                if (entry.fontId == 0u)
                    entry.fontId = m_nextFontId++;
                if (entry.loaded)
                    return entry.fontId;
                if (entry.failed)
                    return std::nullopt;

                if (!PathNamePersistentManager::Active() && !Core::ServiceLocator::Contains<AssetLoadService>())
                    return std::nullopt;
                std::optional<Core::SerializedFile> artifact;
                AssetLoadError loadError;
                if (const auto* player = PathNamePersistentManager::Active())
                {
                    const auto snapshot = player->CurrentManifestSnapshot();
                    const auto* file = snapshot ? snapshot->ResolveSourcePath(reference.GetResourcePath(), Core::ArtifactType::Font) : nullptr;
                    if (file)
                        artifact = player->Read(file->Reference(), Core::ArtifactType::Font, loadError.message);
                }
                else if (reference.GetAssetId().IsValid() && Core::ServiceLocator::Contains<AssetLoadService>())
                {
                    auto loaded = Core::ServiceLocator::Get<AssetLoadService>().LoadArtifact(
                        {reference.GetAssetId(), reference.GetSubAssetKey()}, loadError, Core::ArtifactType::Font, "font");
                    if (loaded)
                        artifact = std::move(loaded->container);
                }
                if (!artifact.has_value())
                {
                    entry.failed = true;
                    return std::nullopt;
                }

                // Cooked fonts are baked atlases; artifacts cooked before that
                // change still carry the raw TTF bytes. Both stay loadable: the
                // magic decides, so old content keeps working without a rebuild.
                const auto* payload = artifact->payload.data();
                const auto payloadSize = artifact->payload.size();
                auto& sharedAtlas = NLS::UI::GetSharedUIFontAtlas();
                const bool loaded = NLS::UI::IsBakedUIFontAtlasPayload(payload, payloadSize)
                    ? NLS::UI::LoadBakedUIFontAtlasIntoFace(sharedAtlas, entry.fontId, payload, payloadSize)
                    : sharedAtlas.SetFaceData(entry.fontId, payload, payloadSize);
                if (!loaded)
                {
                    entry.failed = true;
                    return std::nullopt;
                }

                entry.loaded = true;
                return entry.fontId;
            }

            void Pump() override
            {
                if (Core::ServiceLocator::Contains<AssetLoadService>())
                    Core::ServiceLocator::Get<AssetLoadService>().PumpAsyncLoads(1u);
            }

            void Invalidate(const UITextureReference& reference) override
            {
                const auto key = MakeKey(reference);
                const auto iterator = m_textures.find(key);
                if (iterator == m_textures.end())
                    return;

                ReleaseTextureEntry(iterator->second);
                m_textures.erase(iterator);
            }

            void Invalidate(const UIFontReference& reference) override
            {
                const auto iterator = m_fonts.find(MakeKey(reference));
                if (iterator == m_fonts.end())
                    return;

                if (iterator->second.fontId != 0u)
                {
                    NLS::UI::GetSharedUIFontAtlas().InvalidateFont(
                        iterator->second.fontId,
                        0u);
                }
                iterator->second.loaded = false;
                iterator->second.failed = false;
            }

            void InvalidateAsset(const Core::AssetId& assetId) override
            {
                if (!assetId.IsValid())
                    return;
                const auto id = assetId.ToString();
                for (auto iterator = m_textures.begin(); iterator != m_textures.end();)
                {
                    if (iterator->first.assetId == id)
                    {
                        ReleaseTextureEntry(iterator->second);
                        iterator = m_textures.erase(iterator);
                    }
                    else
                    {
                        ++iterator;
                    }
                }
                for (auto iterator = m_fonts.begin(); iterator != m_fonts.end();)
                {
                    if (iterator->first.assetId == id)
                    {
                        if (iterator->second.fontId != 0u)
                        {
                            NLS::UI::GetSharedUIFontAtlas().InvalidateFont(
                                iterator->second.fontId,
                                0u);
                        }
                        iterator = m_fonts.erase(iterator);
                    }
                    else
                    {
                        ++iterator;
                    }
                }
            }

        private:
            static void ReleaseTextureEntry(TextureEntry& entry)
            {
                if (entry.request && Core::ServiceLocator::Contains<AssetLoadService>())
                    Core::ServiceLocator::Get<AssetLoadService>().CancelAsync(entry.request);
                if (entry.textureId.IsValid() && entry.view != nullptr)
                {
                    if (auto* driver = Render::TryGetLocatedDriver())
                        Render::DriverUIAccess::ReleaseUiTextureView(*driver, entry.view);
                }
                entry.textureId = {};
                entry.view.reset();
                entry.texture.Reset();
            }

            std::unordered_map<ResourceKey, TextureEntry, ResourceKeyHash> m_textures;
            std::unordered_map<ResourceKey, FontEntry, ResourceKeyHash> m_fonts;
            uint64_t m_nextFontId = 2u;
        };
    }

    std::shared_ptr<IUIDocumentResourceResolver>
        CreateRuntimeUIDocumentResourceResolver()
    {
        return std::make_shared<RuntimeUIDocumentResourceResolver>();
    }
}
