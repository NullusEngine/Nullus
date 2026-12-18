#pragma once

#include <functional>
#include <map>
#include <string>

#include "EngineDef.h"
#include "Rendering/SceneRenderOptions.h"

namespace NLS::Engine
{
enum class SceneRendererKind : uint8_t;

/// @brief Opts an effect into specific preview views. Capture settings by value and publish their stable representation in configuration.
struct ScenePreviewEffect
{
    std::vector<ScenePreviewKind> views;
    std::optional<SceneRendererKind> renderer;
    uint64_t version = 1;
    std::string configuration;
    std::function<std::vector<std::string>()> shaderSources;
    std::function<void(SceneRenderOptions&)> configure;
    bool enabled = true;
};

/// @brief Frozen view settings and shader dependencies shared by cache lookup and GPU submission.
struct ScenePreviewEffects
{
    uint64_t fingerprint = 0;
    std::map<std::string, uint64_t> shaders;
    std::vector<std::function<void(SceneRenderOptions&)>> steps;

    /// @brief Applies the active effects in stable identifier order.
    /// @param options Isolated view settings to configure.
    void Apply(SceneRenderOptions& options) const
    {
        for (const auto& step : steps)
            step(options);
    }
};

/// @brief Owns one effect declaration for the lifetime of its renderer module or settings owner.
class NLS_ENGINE_API ScenePreviewEffectRegistration final
{
public:
    /// @brief Registers an effect without constructing a renderer.
    /// @param id Stable unique effect identifier.
    /// @param effect Initial immutable settings and preview support.
    ScenePreviewEffectRegistration(std::string id, ScenePreviewEffect effect);
    /// @brief Removes the declaration from subsequent snapshots.
    ~ScenePreviewEffectRegistration();
    ScenePreviewEffectRegistration(const ScenePreviewEffectRegistration&) = delete;
    ScenePreviewEffectRegistration& operator=(const ScenePreviewEffectRegistration&) = delete;

    /// @brief Publishes an updated switch, version or configuration for subsequent frames.
    /// @param effect Replacement settings and preview support.
    void Update(ScenePreviewEffect effect);

private:
    std::string m_id;
};

/// @brief Resolves enabled effects and their transitive shader sources once per effective view.
/// @param view Requested preview purpose.
/// @param renderer Effective scene path after view-specific overrides.
/// @return Immutable snapshot that remains valid across concurrent configuration changes.
NLS_ENGINE_API std::shared_ptr<const ScenePreviewEffects> ResolveScenePreviewEffects(ScenePreviewKind view, SceneRendererKind renderer);

/// @brief Returns a change counter for inexpensive editor polling.
/// @return Process-local revision, never used as a persistent cache key.
NLS_ENGINE_API uint64_t ScenePreviewEffectsRevision();

/// @brief Rechecks the sources of resolved views, including nested includes, on a worker.
/// @return Whether a shader used by a resolved preview changed.
NLS_ENGINE_API bool RefreshScenePreviewShaders();
} // namespace NLS::Engine
