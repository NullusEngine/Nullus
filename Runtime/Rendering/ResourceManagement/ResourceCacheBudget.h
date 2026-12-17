#pragma once

#include "RenderDef.h"
#include "Core/ResourceManagement/ResourceLifetimeRegistry.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>
#include <vector>

namespace NLS::Core
{
    /**
     * Budget for one cache-trim slice.
     *
     * Trimming is deliberately sliced: the editor and the runtime both call it
     * from a frame boundary, and one slice must never scan or destroy an
     * unbounded number of resources. `frameInterval` throttles the runtime path
     * so an idle game does not re-sort the whole candidate list every frame.
     */
    struct ResourceCacheTrimBudget
    {
        size_t maxCandidatesPerSlice = 8u;
        size_t maxBytesPerSlice = 64u * 1024u * 1024u;
        // 0 means "no throttle": the caller drives the cadence itself.
        uint64_t frameInterval = 0u;
    };

    struct ResourceCacheTrimResult
    {
        size_t unloadedCount = 0u;
        // True when this slice stopped at its budget; the caller should schedule
        // another slice after the next interval instead of dropping the work.
        bool budgetExhausted = false;
        // Frames still required before the next slice when `frameInterval` was
        // supplied to the throttled helper.
        uint64_t framesUntilNextSlice = 0u;
    };

    /**
     * One cache manager participating in a shared trim slice.
     *
     * Callers can supply their own participants instead of relying on the
     * ServiceLocator. The ServiceLocator overload uses this same interface
     * internally, so there is exactly one trimming policy.
     */
    struct ResourceCacheTrimParticipant
    {
        // Identification only: used for diagnostics, never for policy.
        std::string name;
        std::function<size_t(ResourceLifetimeRegistry&, const ResourceLifetimeTrimOptions&)> trim;
    };

    /**
     * Applies one trim slice to the given participants.
     *
     * The budget is shared across every participant in order: each one receives
     * whatever capacity the earlier participants left. Candidates that a
     * participant skips (still leased, wrong type, held by a live pin) still
     * consume budget, so a slice can never rescan the same set forever.
     */
    NLS_RENDER_API ResourceCacheTrimResult TrimResourceCacheParticipants(
        ResourceLifetimeRegistry& p_registry,
        const std::vector<ResourceCacheTrimParticipant>& p_participants,
        const ResourceCacheTrimBudget& p_budget = {});

    /**
     * Applies one trim slice to every cache manager registered in the
     * ServiceLocator.
     *
     * This is the single place that decides "which unleased resources may leave
     * the resident cache", and it is shared by the editor and the runtime host so
     * both follow the same rule set.
     */
    NLS_RENDER_API ResourceCacheTrimResult TrimRegisteredResourceCaches(
        ResourceLifetimeRegistry& p_registry,
        const ResourceCacheTrimBudget& p_budget = {});

    /**
     * Throttled wrapper for runtime hosts.
     *
     * Tracks the last frame that performed a slice and the leftover budget, so a
     * game loop can call this every frame cheaply. Returns an empty result while
     * waiting out the interval.
     */
    class NLS_RENDER_API ResourceCacheTrimScheduler
    {
    public:
        explicit ResourceCacheTrimScheduler(ResourceCacheTrimBudget p_budget);

        void SetBudget(const ResourceCacheTrimBudget& p_budget);
        [[nodiscard]] const ResourceCacheTrimBudget& GetBudget() const { return m_budget; }

        /**
         * Runs a slice when due. `p_frameIndex` is a monotonically increasing
         * frame counter supplied by the caller.
         */
        ResourceCacheTrimResult Tick(ResourceLifetimeRegistry& p_registry, uint64_t p_frameIndex);

        /** Forces the next Tick to run a slice regardless of the interval. */
        void RequestTrim();

        [[nodiscard]] bool HasPendingWork() const { return m_budgetExhausted; }
        [[nodiscard]] uint64_t GetCompletedSliceCount() const { return m_completedSliceCount; }
        [[nodiscard]] uint64_t GetTotalUnloadedCount() const { return m_totalUnloadedCount; }

    private:
        ResourceCacheTrimBudget m_budget{};
        uint64_t m_lastSliceFrame = 0u;
        bool m_hasRunSlice = false;
        bool m_budgetExhausted = false;
        bool m_forceNextSlice = false;
        uint64_t m_completedSliceCount = 0u;
        uint64_t m_totalUnloadedCount = 0u;
    };
}
