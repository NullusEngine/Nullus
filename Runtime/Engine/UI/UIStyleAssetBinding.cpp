#include "Engine/UI/UIStyleAssetBinding.h"

#include "Engine/Assets/AssetLoadService.h"
#include "Engine/Serialize/PathNamePersistentManager.h"
#include "UI/Documents/UIDocumentResourceResolver.h"
#include "UI/Documents/UIResourceReference.h"
#include "UI/Styling/UIStyleSheet.h"
#include "Engine/UI/UIDocumentRuntimeResolver.h"

#include <string>

#include "Core/ServiceLocator.h"

namespace NLS::Engine
{
namespace
{
    std::shared_ptr<NLS::UI::IUIDocumentResourceResolver> GetDocumentResolver()
    {
        auto resolver = NLS::UI::GetUIDocumentResourceResolver();
        if (!resolver)
        {
            resolver = NLS::Engine::CreateRuntimeUIDocumentResourceResolver();
            if (resolver)
                NLS::UI::SetUIDocumentResourceResolver(resolver);
        }
        return resolver;
    }
    std::string NormalizePath(std::string value)
    {
        for (auto& character : value)
        {
            if (character == '\\')
                character = '/';
        }
        while (value.size() >= 2u && value[0] == '.' && value[1] == '/')
            value.erase(0u, 2u);
        return value;
    }

    bool MatchesPath(const std::string& candidate, const std::string& requested)
    {
        const std::string normalized = NormalizePath(candidate);
        if (normalized == requested)
            return true;
        const std::string prefix = requested + "/";
        return normalized.size() > prefix.size() &&
            normalized.compare(normalized.size() - prefix.size(), prefix.size(), prefix) == 0;
    }

    const RuntimeAssetManifestEntry* FindEntry(const std::string& path)
    {
        const auto* player = PathNamePersistentManager::Active();
        if (!player && !NLS::Core::ServiceLocator::Contains<AssetLoadService>())
            return nullptr;
        const auto database = player ? player->CurrentManifestSnapshot() :
                                       NLS::Core::ServiceLocator::Get<AssetLoadService>().CurrentManifestSnapshot();
        if (!database)
            return nullptr;
        const std::string requested = NormalizePath(path);
        if (const auto* entry = database->ResolveArtifactPath(requested))
            return entry;
        for (const auto& entry : database->GetManifest().entries)
        {
            if (MatchesPath(entry.sourcePath, requested) || MatchesPath(entry.artifactPath, requested) || (!entry.filePath.empty() && entry.filePath == requested))
                return &entry;
        }
        return nullptr;
    }
}

void InstallRuntimeUIStyleAssetResolver()
{
    NLS::UI::UIStyleAssetResolver resolver;
    resolver.texture = [](const std::string& path) -> std::optional<NLS::UI::UIStyleResolvedTexture>
    {
        const auto documentResolver = GetDocumentResolver();
        if (!documentResolver)
            return std::nullopt;
        const RuntimeAssetManifestEntry* entry = FindEntry(path);
        if (!entry)
            return std::nullopt;
        const NLS::UI::UITextureReference reference(entry->assetId, entry->subAssetKey, entry->filePath.empty() ? entry->sourcePath : entry->filePath);
        const auto resolved = documentResolver->ResolveTexture(reference);
        if (!resolved)
            return std::nullopt;
        return NLS::UI::UIStyleResolvedTexture{
            resolved->id, resolved->generation, resolved->width, resolved->height };
    };
    resolver.font = [](const std::string& path) -> std::optional<uint64_t>
    {
        const auto documentResolver = GetDocumentResolver();
        if (!documentResolver)
            return std::nullopt;
        const RuntimeAssetManifestEntry* entry = FindEntry(path);
        if (!entry)
            return std::nullopt;
        const NLS::UI::UIFontReference reference(entry->assetId, entry->subAssetKey, entry->filePath.empty() ? entry->sourcePath : entry->filePath);
        return documentResolver->ResolveFont(reference);
    };
    NLS::UI::SetUIStyleAssetResolver(std::move(resolver));
}
}
