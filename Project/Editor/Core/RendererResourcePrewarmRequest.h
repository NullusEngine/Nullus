#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace NLS::Render
{
    class Mesh;
}

namespace NLS::Render
{
struct MeshArtifactBundle;
}

namespace NLS::Editor
{
    inline bool CanStartSceneLoadSharedMeshArtifactLoad(
        const size_t inflightLoads,
        const size_t maxInflightLoads)
    {
        return maxInflightLoads > 0u && inflightLoads < maxInflightLoads;
    }

    inline bool CanEvictSceneLoadSharedMeshArtifactLoad(const bool completed)
    {
        return completed;
    }

    struct PrefabInstanceMeshArtifactLoadState
    {
        std::mutex mutex;
        bool completed = false;
        bool accepted = true;
        bool failed = false;
        bool artifactMissing = false;
        bool sharedAcrossSceneLoad = false;
        size_t retryCount = 0u;
        std::chrono::steady_clock::time_point firstRetryTime {};
        std::chrono::steady_clock::time_point nextRetryTime {};
        std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
        std::shared_ptr<const NLS::Render::MeshArtifactBundle> data;
        std::shared_ptr<NLS::Render::Mesh> transientMesh;
    };

    struct RendererResourcePrewarmRequest
    {
        std::string ownerToken;
        std::unordered_map<std::string, std::shared_ptr<PrefabInstanceMeshArtifactLoadState>> meshLoadsByPath;
        std::unordered_set<std::string> materialLoadsByPath;
        std::unordered_set<std::string> textureLoadsByPath;
    };

    /** @brief Transfers one set of renderer requests and cancels unclaimed work. */
    struct PrefabInstancePreviewResourceHandoff
    {
        /** @brief Creates an empty transfer. */
        PrefabInstancePreviewResourceHandoff() = default;
        /**
         * @brief Moves sole responsibility for pending requests.
         * @param other Transfer that relinquishes the requests.
         */
        PrefabInstancePreviewResourceHandoff(PrefabInstancePreviewResourceHandoff&& other)
            : prewarm(std::exchange(other.prewarm, {}))
        {
        }
        /** @brief Cancels any requests that the destination did not adopt. */
        ~PrefabInstancePreviewResourceHandoff();

        RendererResourcePrewarmRequest prewarm;
    };

    class EditorActions;
    struct UnifiedPrefabLoadKey;

    /** @brief Owns speculative renderer work until a matching scene preview takes over. */
    class PrefabDragPrewarm
    {
    public:
        /** @brief Starts with no active request. */
        PrefabDragPrewarm();
        /** @brief Releases any requests that were not handed to a scene. */
        ~PrefabDragPrewarm();

        /**
         * @brief Advances bounded preparation on the editor thread.
         * @param actions Editor that schedules mesh reads and owns the scene generation.
         * @param key Current renderer cache entry for the dragged model.
         */
        void Advance(EditorActions& actions, const UnifiedPrefabLoadKey& key);

        /**
         * @brief Transfers pending reads only to the original model revision and scene.
         * @param actions Editor that owns the destination scene.
         * @param key Cache entry selected for instantiation.
         * @return The outstanding work, or an empty handoff after invalidation.
         */
        PrefabInstancePreviewResourceHandoff Take(EditorActions& actions, const UnifiedPrefabLoadKey& key);

        /** @brief Cancels reads and releases the drag's resource ownership. */
        void Reset();

    private:
        struct State;
        std::unique_ptr<State> m_state;
    };

    /**
     * @brief Detaches requests without issuing a second load or adding a shared interest.
     * @param request Prewarm state that relinquishes ownership.
     * @return The pending work for one destination.
     */
    inline PrefabInstancePreviewResourceHandoff CollectPrefabInstancePreviewResourceHandoff(
        RendererResourcePrewarmRequest& request)
    {
        PrefabInstancePreviewResourceHandoff handoff;
        handoff.prewarm = std::exchange(request, {});
        return handoff;
    }
}
