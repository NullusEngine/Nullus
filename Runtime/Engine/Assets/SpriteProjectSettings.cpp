#include "Assets/SpriteProjectSettings.h"
#include <Core/Assets/ContentSource.h>
#include <Core/ResourceManagement/ShaderManager.h>
#include <chrono>
#include <filesystem>
#include <mutex>

namespace NLS::Engine
{
namespace
{
std::mutex mutex;
std::string cachedRoot,diagnostic;
std::shared_ptr<const Core::SpriteSortingLayers> cached;
std::chrono::steady_clock::time_point nextRefresh{};
}
std::shared_ptr<const Core::SpriteSortingLayers> CaptureSpriteSortingLayers(std::string* error)
{
    const auto root=Core::ShaderManager::ProjectAssetsRoot();
    std::lock_guard lock(mutex);const auto now=std::chrono::steady_clock::now();
    if(!cached||root!=cachedRoot||now>=nextRefresh)
    {
        if(root!=cachedRoot||!cached) cached=std::make_shared<Core::SpriteSortingLayers>();
        cachedRoot=root;nextRefresh=now+std::chrono::milliseconds(250);diagnostic.clear();
        const auto path=std::filesystem::path(root)/Core::SpriteSortingLayers::RelativePath;
        auto& sources=Core::ContentSourceTable::Get();
        if(sources.Exists(path))
        {
            std::vector<uint8_t> bytes;const auto size=sources.GetSize(path);
            Core::SpriteSortingLayers parsed;
            if(!size||*size>128*1024) diagnostic="Sorting layer settings are too large";
            else if(sources.ReadAll(path,bytes,&diagnostic)&&Core::SpriteSortingLayers::Parse(
                std::string_view(reinterpret_cast<const char*>(bytes.data()),bytes.size()),parsed,diagnostic))
                cached=std::make_shared<Core::SpriteSortingLayers>(std::move(parsed));
        }
        else cached=std::make_shared<Core::SpriteSortingLayers>();
    }
    if(error)*error=diagnostic;return cached;
}
void InvalidateSpriteSortingLayers(){std::lock_guard lock(mutex);nextRefresh={};}
}
