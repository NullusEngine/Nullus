#include "Rendering/ScenePreviewEffects.h"

#include <atomic>
#include <mutex>
#include <stdexcept>

#include <Rendering/ShaderCompiler/ShaderCompiler.h>
#include <Rendering/ShaderLab/ShaderLabVariant.h>

namespace NLS::Engine
{
namespace
{
using ViewKey = std::pair<ScenePreviewKind, SceneRendererKind>;
struct PreviewRegistry
{
    std::mutex mutex;
    std::map<std::string, ScenePreviewEffect> effects;
    std::map<ViewKey, std::shared_ptr<const ScenePreviewEffects>> views;
    std::map<std::string, uint64_t> sources;
    std::atomic<uint64_t> revision{1};

    void Invalidate()
    {
        views.clear();
        ++revision;
    }
};

PreviewRegistry& Registry()
{
    static PreviewRegistry registry;
    return registry;
}
} // namespace

ScenePreviewEffectRegistration::ScenePreviewEffectRegistration(std::string id, ScenePreviewEffect effect)
    : m_id(std::move(id))
{
    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    if (m_id.empty() || !registry.effects.emplace(m_id, std::move(effect)).second)
        throw std::invalid_argument("Expected a unique scene preview effect identifier");
    registry.Invalidate();
}

ScenePreviewEffectRegistration::~ScenePreviewEffectRegistration()
{
    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    registry.effects.erase(m_id);
    registry.Invalidate();
}

void ScenePreviewEffectRegistration::Update(ScenePreviewEffect effect)
{
    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    registry.effects.at(m_id) = std::move(effect);
    registry.Invalidate();
}

uint64_t ScenePreviewEffectsRevision()
{
    return Registry().revision.load();
}

std::shared_ptr<const ScenePreviewEffects> ResolveScenePreviewEffects(ScenePreviewKind view, SceneRendererKind renderer)
{
    auto& registry = Registry();
    const ViewKey key{view, renderer};
    for (;;)
    {
        std::unique_lock lock(registry.mutex);
        if (const auto found = registry.views.find(key); found != registry.views.end())
            return found->second;

        const auto revision = registry.revision.load();
        const auto effects = registry.effects;
        auto sources = registry.sources;
        lock.unlock();

        auto result = std::make_shared<ScenePreviewEffects>();
        auto& hash = result->fingerprint;
        Render::HashShaderLabCombine(hash, static_cast<uint64_t>(view));
        Render::HashShaderLabCombine(hash, static_cast<uint64_t>(renderer));
        for (const auto& [id, effect] : effects)
        {
            if (!effect.enabled || view == ScenePreviewKind::None || (effect.renderer && effect.renderer != renderer) || std::find(effect.views.begin(), effect.views.end(), view) == effect.views.end())
                continue;

            Render::HashShaderLabCombineString(hash, id);
            Render::HashShaderLabCombine(hash, effect.version);
            Render::HashShaderLabCombineString(hash, effect.configuration);
            if (effect.configure)
                result->steps.push_back(effect.configure);
            if (!effect.shaderSources)
                continue;

            auto paths = effect.shaderSources();
            std::sort(paths.begin(), paths.end());
            for (const auto& path : paths)
            {
                const auto [source, inserted] = sources.try_emplace(path);
                if (inserted)
                    source->second = Render::HashShaderSourceDependencies(path);
                result->shaders.emplace(*source);
                Render::HashShaderLabCombineString(hash, path);
                Render::HashShaderLabCombine(hash, source->second);
            }
        }
        lock.lock();
        if (revision != registry.revision.load())
            continue;
        registry.sources.insert(result->shaders.begin(), result->shaders.end());
        return registry.views.emplace(key, std::move(result)).first->second;
    }
}

bool RefreshScenePreviewShaders()
{
    auto& registry = Registry();
    std::unique_lock lock(registry.mutex);
    const auto revision = registry.revision.load();
    std::map<std::string, uint64_t> sources;
    for (const auto& [_, view] : registry.views)
        sources.insert(view->shaders.begin(), view->shaders.end());
    lock.unlock();

    for (auto& [path, version] : sources)
        version = Render::HashShaderSourceDependencies(path);

    lock.lock();
    if (revision != registry.revision.load())
        return false;
    bool changed = false;
    for (const auto& [path, version] : sources)
    {
        auto& previous = registry.sources.at(path);
        if (previous != version)
        {
            previous = version;
            changed = true;
        }
    }
    if (changed)
        registry.Invalidate();
    return changed;
}
} // namespace NLS::Engine
