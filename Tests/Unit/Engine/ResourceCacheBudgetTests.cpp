#include <gtest/gtest.h>

#include "Rendering/ResourceManagement/ResourceCacheBudget.h"

#include "Core/ResourceManagement/ResourceLifetimeRegistry.h"

#include <memory>
#include <string>
#include <vector>

using namespace NLS::Core;

namespace
{
/**
 * Injected participants keep these tests free of GPU resources and artifact
 * decoding while still exercising the production slice/budget/eviction path.
 *
 * `resourceTypes` models what a manager owns: the fake evicts the registry
 * candidate it is handed, which is exactly what a real TrimUnused*Resources does.
 */
struct FakeTrimParticipant
{
    std::string name;
    size_t calls = 0u;
    size_t unloaded = 0u;
    // Return true to report that eviction actually removed the candidate.
    bool evicts = true;

    ResourceCacheTrimParticipant Build()
    {
        return ResourceCacheTrimParticipant{
            name,
            [this](ResourceLifetimeRegistry& registry, const ResourceLifetimeTrimOptions& options)
            {
                ++calls;
                const auto candidates = registry.CollectTrimCandidates({});
                size_t evicted = 0u;
                size_t visitedCandidates = 0u;
                size_t visitedBytes = 0u;
                for (const auto& candidate : candidates)
                {
                    if (visitedCandidates >= options.maxCandidates)
                        break;
                    if (visitedBytes + candidate.estimatedBytes > options.maxBytes)
                        break;
                    ++visitedCandidates;
                    visitedBytes += candidate.estimatedBytes;
                    if (!evicts)
                        continue;

                    if (registry.TryBeginEviction(candidate) &&
                        registry.CompleteEviction(candidate.type, candidate.normalizedPath))
                    {
                        ++evicted;
                    }
                }
                unloaded += evicted;
                return evicted;
            } };
    }
};

struct RegistryFixture
{
    ResourceLifetimeRegistry registry;
    std::vector<std::string> paths;

    std::string MakePath(const std::string& name)
    {
        const auto path = "Library/Artifacts/model/cache-budget-" + name;
        paths.push_back(path);
        return path;
    }

    void ReleaseUnused(const std::string& path, const char* owner, size_t bytes = 1024u)
    {
        const auto id = registry.Acquire({
            owner,
            ResourceLifetimeResourceType::Mesh,
            path,
            bytes,
            ResourceLifetimeOwnerKind::SceneInstance });
        registry.Release(id, owner);
    }
};
}

TEST(ResourceCacheBudgetTests, EmptyRegistryProducesNoWork)
{
    ResourceLifetimeRegistry registry;
    const auto result = TrimRegisteredResourceCaches(registry);
    EXPECT_EQ(result.unloadedCount, 0u);
    EXPECT_FALSE(result.budgetExhausted);
}

TEST(ResourceCacheBudgetTests, NoParticipantsCannotMakeProgress)
{
    RegistryFixture fixture;
    for (int index = 0; index < 12; ++index)
        fixture.ReleaseUnused(fixture.MakePath("no-participant-" + std::to_string(index)), "scene:np");

    // Registry tombstones exist, but no cache owns them. Reporting pending work
    // here would spin a host that never registered a manager.
    const auto result = TrimResourceCacheParticipants(
        fixture.registry, {}, ResourceCacheTrimBudget{ 4u, 1024u * 1024u, 0u });
    EXPECT_EQ(result.unloadedCount, 0u);
    EXPECT_FALSE(result.budgetExhausted);
}

TEST(ResourceCacheBudgetTests, SliceIsBoundedByCandidateBudget)
{
    RegistryFixture fixture;
    for (int index = 0; index < 12; ++index)
        fixture.ReleaseUnused(fixture.MakePath("bounded-" + std::to_string(index)), "scene:bounded");

    FakeTrimParticipant participant{ "FakeMesh" };
    const std::vector<ResourceCacheTrimParticipant> participants{ participant.Build() };

    ResourceCacheTrimBudget budget;
    budget.maxCandidatesPerSlice = 8u;
    budget.maxBytesPerSlice = 1024u * 1024u;

    const auto first = TrimResourceCacheParticipants(fixture.registry, participants, budget);
    EXPECT_LE(first.unloadedCount, 8u) << "One slice must never exceed its candidate budget.";
    EXPECT_TRUE(first.budgetExhausted)
        << "Leftover candidates must be reported so the caller reschedules.";
    EXPECT_EQ(participant.calls, 1u) << "A bounded slice must visit each participant once.";
}

TEST(ResourceCacheBudgetTests, DefaultsBoundAnUnboundedRequest)
{
    RegistryFixture fixture;
    for (int index = 0; index < 20; ++index)
        fixture.ReleaseUnused(fixture.MakePath("default-" + std::to_string(index)), "scene:default");

    FakeTrimParticipant participant{ "FakeMesh" };
    const std::vector<ResourceCacheTrimParticipant> participants{ participant.Build() };

    // Zero caps are a caller mistake; the slice must still stay bounded instead
    // of evicting the whole cache in one frame.
    ResourceCacheTrimBudget budget;
    budget.maxCandidatesPerSlice = 0u;
    budget.maxBytesPerSlice = 0u;

    const auto result = TrimResourceCacheParticipants(fixture.registry, participants, budget);
    EXPECT_LE(result.unloadedCount, 8u);
    EXPECT_TRUE(result.budgetExhausted);
    EXPECT_LT(participant.unloaded, 20u) << "The default cap must stop well short of the full cache.";
}

TEST(ResourceCacheBudgetTests, BudgetIsSharedAcrossParticipants)
{
    RegistryFixture fixture;
    for (int index = 0; index < 16; ++index)
        fixture.ReleaseUnused(fixture.MakePath("shared-" + std::to_string(index)), "scene:shared");

    FakeTrimParticipant mesh{ "FakeMesh" };
    FakeTrimParticipant material{ "FakeMaterial" };
    const std::vector<ResourceCacheTrimParticipant> participants{ mesh.Build(), material.Build() };

    ResourceCacheTrimBudget budget;
    budget.maxCandidatesPerSlice = 6u;
    budget.maxBytesPerSlice = 1024u * 1024u;

    const auto result = TrimResourceCacheParticipants(fixture.registry, participants, budget);
    EXPECT_LE(mesh.calls + material.calls, 6u)
        << "The candidate budget is shared, not granted per participant.";
    EXPECT_LE(result.unloadedCount, 6u);
}

TEST(ResourceCacheBudgetTests, SkippedCandidatesStillConsumeBudget)
{
    RegistryFixture fixture;
    for (int index = 0; index < 12; ++index)
        fixture.ReleaseUnused(fixture.MakePath("skip-" + std::to_string(index)), "scene:skip");

    // A participant that never evicts must still consume its slice, otherwise a
    // pin-heavy cache would rescan the same candidates forever.
    FakeTrimParticipant participant{ "FakeNoEvict" };
    participant.evicts = false;
    const std::vector<ResourceCacheTrimParticipant> participants{ participant.Build() };

    ResourceCacheTrimBudget budget;
    budget.maxCandidatesPerSlice = 4u;
    budget.maxBytesPerSlice = 1024u * 1024u;

    const auto result = TrimResourceCacheParticipants(fixture.registry, participants, budget);
    EXPECT_EQ(result.unloadedCount, 0u);
    EXPECT_EQ(participant.calls, 1u)
        << "The participant is visited once per slice regardless of success.";
}

TEST(ResourceCacheBudgetTests, SchedulerThrottlesUntilIntervalElapses)
{
    RegistryFixture fixture;
    fixture.ReleaseUnused(fixture.MakePath("throttle"), "scene:throttle");

    FakeTrimParticipant participant{ "FakeMesh" };
    const std::vector<ResourceCacheTrimParticipant> participants{ participant.Build() };

    ResourceCacheTrimScheduler scheduler(ResourceCacheTrimBudget{ 8u, 1024u * 1024u, 30u });
    // First tick always runs, and this fixture has no registered manager, so the
    // scheduler must not remain permanently pending.
    (void)scheduler.Tick(fixture.registry, 100u);

    const auto waiting = scheduler.Tick(fixture.registry, 101u);
    EXPECT_EQ(waiting.unloadedCount, 0u);
    EXPECT_GT(waiting.framesUntilNextSlice, 0u)
        << "A throttled scheduler must report how long it is still waiting.";
}

TEST(ResourceCacheBudgetTests, ExplicitRequestBypassesTheInterval)
{
    RegistryFixture fixture;
    fixture.ReleaseUnused(fixture.MakePath("forced"), "scene:forced");

    ResourceCacheTrimScheduler scheduler(ResourceCacheTrimBudget{ 8u, 1024u * 1024u, 1000u });
    (void)scheduler.Tick(fixture.registry, 1u);

    scheduler.RequestTrim();
    const auto forced = scheduler.Tick(fixture.registry, 2u);
    EXPECT_EQ(forced.framesUntilNextSlice, 0u)
        << "An explicit request must not be throttled away.";
}
