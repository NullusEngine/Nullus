#include "Rendering/ResourceManagement/ResourceCacheBudget.h"

#include "Core/ResourceManagement/MaterialManager.h"
#include "Core/ResourceManagement/MeshManager.h"
#include "Core/ResourceManagement/TextureManager.h"
#include "Core/ServiceLocator.h"

#include <algorithm>

namespace NLS::Core
{
namespace
{
/**
 * Charges the slice for every candidate the next participant could reach.
 *
 * Charging candidates rather than only successful evictions is what keeps one
 * slice bounded: a candidate that is skipped (still pinned, wrong manager, etc.)
 * still consumes budget, so the slice cannot keep rescanning the same set.
 */
size_t AccountCandidates(
    ResourceLifetimeRegistry& p_registry,
    const ResourceLifetimeTrimOptions& p_options)
{
    const auto candidates = p_registry.CollectTrimCandidates({});
    size_t count = 0u;
    size_t bytes = 0u;
    for (const auto& candidate : candidates)
    {
        if (p_options.maxCandidates != 0u && count >= p_options.maxCandidates)
            break;
        if (p_options.maxBytes != 0u && bytes + candidate.estimatedBytes > p_options.maxBytes)
            break;
        ++count;
        bytes += candidate.estimatedBytes;
    }
    return count;
}

ResourceLifetimeTrimOptions BuildRemainingOptions(
    const ResourceLifetimeTrimOptions& p_full,
    const size_t p_consumedCandidates,
    const size_t p_consumedBytes)
{
    ResourceLifetimeTrimOptions remaining = p_full;
    if (p_full.maxCandidates != 0u)
    {
        const size_t consumed = (std::min)(p_consumedCandidates, p_full.maxCandidates);
        remaining.maxCandidates = p_full.maxCandidates - consumed;
    }
    if (p_full.maxBytes != 0u)
    {
        const size_t consumed = (std::min)(p_consumedBytes, p_full.maxBytes);
        remaining.maxBytes = p_full.maxBytes - consumed;
    }
    return remaining;
}
}

ResourceCacheTrimResult TrimResourceCacheParticipants(
    ResourceLifetimeRegistry& p_registry,
    const std::vector<ResourceCacheTrimParticipant>& p_participants,
    const ResourceCacheTrimBudget& p_budget)
{
    ResourceCacheTrimResult result;
    if (p_participants.empty())
        return result;

    // A slice is always bounded. Zero caps would otherwise let one Tick evict
    // the entire resident cache, including resources about to be reused.
    const size_t maxCandidates =
        p_budget.maxCandidatesPerSlice != 0u ? p_budget.maxCandidatesPerSlice : 8u;
    const size_t maxBytes =
        p_budget.maxBytesPerSlice != 0u ? p_budget.maxBytesPerSlice : 64u * 1024u * 1024u;

    if (p_registry.CollectTrimCandidates({}).empty())
        return result;

    const ResourceLifetimeTrimOptions fullOptions{ maxCandidates, maxBytes };
    size_t consumedCandidates = 0u;
    size_t consumedBytes = 0u;
    bool anyParticipantRan = false;

    for (const auto& participant : p_participants)
    {
        const auto remaining = BuildRemainingOptions(
            fullOptions, consumedCandidates, consumedBytes);
        if (remaining.maxCandidates == 0u || remaining.maxBytes == 0u)
            break;

        // Candidates are re-collected for each participant: an earlier
        // participant's eviction retires registry entries that a later one must
        // no longer consider.
        const auto candidates = p_registry.CollectTrimCandidates({});
        if (candidates.empty())
            break;

        size_t candidateCount = 0u;
        size_t candidateBytes = 0u;
        for (const auto& candidate : candidates)
        {
            if (remaining.maxCandidates != 0u && candidateCount >= remaining.maxCandidates)
                break;
            if (remaining.maxBytes != 0u && candidateBytes + candidate.estimatedBytes > remaining.maxBytes)
                break;
            ++candidateCount;
            candidateBytes += candidate.estimatedBytes;
        }
        if (candidateCount == 0u)
            continue;

        consumedCandidates += candidateCount;
        consumedBytes += candidateBytes;
        anyParticipantRan = true;
        if (participant.trim)
            result.unloadedCount += participant.trim(p_registry, remaining);
    }

    // Remaining candidates mean the slice stopped at its budget, so the caller
    // schedules another slice instead of silently dropping the work.
    //
    // When no participant ran, leftover candidates are registry tombstones that
    // no cache can evict. Reporting them as pending would make a host without
    // those managers spin every frame without ever making progress.
    result.budgetExhausted = anyParticipantRan &&
        !p_registry.CollectTrimCandidates({}).empty();
    return result;
}

namespace
{
template <typename Manager>
size_t TrimManagerPublicApi(
    Manager& p_manager,
    ResourceLifetimeRegistry& p_registry,
    const ResourceLifetimeTrimOptions& p_options)
{
    // Each manager exposes a typed public wrapper over the protected generic
    // trim, so the shared slice does not need access to the base member.
    if constexpr (std::is_same_v<Manager, MeshManager>)
        return p_manager.TrimUnusedMeshResources(p_registry, p_options);
    else if constexpr (std::is_same_v<Manager, MaterialManager>)
        return p_manager.TrimUnusedMaterialResources(p_registry, p_options);
    else
    {
        static_assert(std::is_same_v<Manager, TextureManager>,
            "Only mesh, material and texture caches participate in trimming");
        return p_manager.TrimUnusedTextureResources(p_registry, p_options);
    }
}

template <typename Manager>
void AddParticipantIfProvided(
    std::vector<ResourceCacheTrimParticipant>& p_participants,
    const char* p_name)
{
    if (!ServiceLocator::Contains<Manager>())
        return;

    Manager* manager = &ServiceLocator::Get<Manager>();
    p_participants.push_back(ResourceCacheTrimParticipant{
        p_name,
        [manager](ResourceLifetimeRegistry& registry, const ResourceLifetimeTrimOptions& options)
        {
            return TrimManagerPublicApi(*manager, registry, options);
        } });
}
}

ResourceCacheTrimResult TrimRegisteredResourceCaches(
    ResourceLifetimeRegistry& p_registry,
    const ResourceCacheTrimBudget& p_budget)
{
    // Only managers registered by the host participate, so a Game host that omits
    // one still trims the rest instead of failing the whole slice.
    std::vector<ResourceCacheTrimParticipant> participants;
    participants.reserve(3);
    AddParticipantIfProvided<MeshManager>(participants, "Mesh");
    AddParticipantIfProvided<MaterialManager>(participants, "Material");
    AddParticipantIfProvided<TextureManager>(participants, "Texture");
    return TrimResourceCacheParticipants(p_registry, participants, p_budget);
}

ResourceCacheTrimScheduler::ResourceCacheTrimScheduler(ResourceCacheTrimBudget p_budget)
    : m_budget(p_budget)
{
}

void ResourceCacheTrimScheduler::SetBudget(const ResourceCacheTrimBudget& p_budget)
{
    m_budget = p_budget;
}

void ResourceCacheTrimScheduler::RequestTrim()
{
    m_forceNextSlice = true;
}

ResourceCacheTrimResult ResourceCacheTrimScheduler::Tick(
    ResourceLifetimeRegistry& p_registry,
    const uint64_t p_frameIndex)
{
    // Due when there is known leftover work, an explicit request, or the
    // interval has elapsed since the last slice.
    const bool hasPendingWork = m_budgetExhausted || m_forceNextSlice;
    if (!hasPendingWork && m_hasRunSlice)
    {
        const uint64_t interval = m_budget.frameInterval;
        if (interval != 0u)
        {
            const uint64_t elapsed = p_frameIndex >= m_lastSliceFrame
                ? p_frameIndex - m_lastSliceFrame
                : 0u;
            if (elapsed < interval)
            {
                ResourceCacheTrimResult waiting;
                waiting.framesUntilNextSlice = interval - elapsed;
                return waiting;
            }
        }
        else
        {
            // No throttle requested: every Tick runs a slice.
        }
    }

    const auto result = TrimRegisteredResourceCaches(p_registry, m_budget);
    m_lastSliceFrame = p_frameIndex;
    m_hasRunSlice = true;
    m_forceNextSlice = false;
    m_budgetExhausted = result.budgetExhausted;
    if (result.unloadedCount != 0u)
    {
        ++m_completedSliceCount;
        m_totalUnloadedCount += result.unloadedCount;
    }
    return result;
}
}
