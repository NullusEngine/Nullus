#pragma once

#include <chrono>
#include <cstddef>

namespace NLS::Editor
{
    struct PrefabRendererResourceStreamingBudget
    {
        std::chrono::milliseconds frameBudget;
        size_t resourcePrewarmsPerFrame = 0u;
        size_t meshPrewarmsPerFrame = 0u;
        size_t materialPrewarmsPerFrame = 0u;
        size_t textureCompletionsPerFrame = 0u;
        size_t meshBindsPerFrame = 0u;
        size_t maxInflightMeshLoads = 0u;
        size_t maxSharedSceneLoadMeshLoads = 0u;
        std::chrono::milliseconds gpuUploadBudget = std::chrono::milliseconds(2);
        size_t gpuRingBufferBytes = 16u * 1024u * 1024u;
    };

    inline constexpr PrefabRendererResourceStreamingBudget kInteractivePrefabRendererResourceStreamingBudget {
        std::chrono::milliseconds(4),
        64u,
        32u,
        32u,
        64u,
        32u,
        64u,
        64u,
        std::chrono::milliseconds(2),
        16u * 1024u * 1024u
    };

    inline constexpr PrefabRendererResourceStreamingBudget kSceneLoadPrefabRendererResourceStreamingBudget {
        std::chrono::milliseconds(16),
        64u,
        32u,
        32u,
        32u,
        192u,
        256u,
        384u,
        std::chrono::milliseconds(2),
        16u * 1024u * 1024u
    };

    /// @brief Allows longer, bounded loading steps while the startup splash is visible.
    /// @return Scene loading limits with additional capacity for background reads and main-thread completions.
    inline constexpr PrefabRendererResourceStreamingBudget GetStartupPrefabRendererResourceStreamingBudget()
    {
        auto budget = kSceneLoadPrefabRendererResourceStreamingBudget;
        budget.frameBudget = std::chrono::milliseconds(100);
        budget.resourcePrewarmsPerFrame = 128u;
        budget.meshPrewarmsPerFrame = 64u;
        budget.materialPrewarmsPerFrame = 64u;
        budget.textureCompletionsPerFrame = 64u;
        budget.maxInflightMeshLoads = 512u;
        budget.maxSharedSceneLoadMeshLoads = 768u;
        return budget;
    }

    inline constexpr PrefabRendererResourceStreamingBudget kPrefabRendererResourceStreamingBudget =
        kSceneLoadPrefabRendererResourceStreamingBudget;

    inline constexpr PrefabRendererResourceStreamingBudget GetSceneLoadPrefabRendererResourceStreamingBudget()
    {
        return kSceneLoadPrefabRendererResourceStreamingBudget;
    }

    inline constexpr PrefabRendererResourceStreamingBudget GetInteractivePrefabRendererResourceStreamingBudget()
    {
        return kInteractivePrefabRendererResourceStreamingBudget;
    }

    inline constexpr auto kPrefabRendererResourceStreamingFrameBudget =
        kPrefabRendererResourceStreamingBudget.frameBudget;
    inline constexpr size_t kPrefabRendererResourcePrewarmsPerFrame =
        kPrefabRendererResourceStreamingBudget.resourcePrewarmsPerFrame;
    inline constexpr size_t kPrefabRendererResourceMeshPrewarmsPerFrame =
        kPrefabRendererResourceStreamingBudget.meshPrewarmsPerFrame;
    inline constexpr size_t kPrefabRendererResourceMaterialPrewarmsPerFrame =
        kPrefabRendererResourceStreamingBudget.materialPrewarmsPerFrame;
    inline constexpr size_t kPrefabRendererResourceTextureCompletionsPerFrame =
        kPrefabRendererResourceStreamingBudget.textureCompletionsPerFrame;
    inline constexpr size_t kPrefabRendererResourceMeshBindsPerFrame =
        kPrefabRendererResourceStreamingBudget.meshBindsPerFrame;
    inline constexpr size_t kPrefabRendererResourceMaxInflightMeshLoads =
        kPrefabRendererResourceStreamingBudget.maxInflightMeshLoads;
    inline constexpr auto kPrefabRendererResourceGpuUploadBudget =
        kPrefabRendererResourceStreamingBudget.gpuUploadBudget;
    inline constexpr size_t kPrefabRendererResourceGpuRingBufferBytes =
        kPrefabRendererResourceStreamingBudget.gpuRingBufferBytes;

    /**
     * @brief Reports whether the independent GPU upload slice is exhausted for this step.
     * @param elapsed Time spent in the upload phase of the current resolution step.
     * @param budget Per-step GPU upload time slice; zero disables the time leg.
     * @param uploadBytesThisStep Bytes uploaded by completed binds in this step.
     * @param ringBufferBytes Staging ring capacity; zero disables the capacity leg.
     * @return True when no further upload should start in this step.
     */
    inline bool IsGpuUploadBudgetExhausted(
        const std::chrono::milliseconds elapsed,
        const std::chrono::milliseconds budget,
        const size_t uploadBytesThisStep,
        const size_t ringBufferBytes)
    {
        return (budget.count() > 0 && elapsed >= budget) ||
            (ringBufferBytes > 0u && uploadBytesThisStep >= ringBufferBytes);
    }
}
