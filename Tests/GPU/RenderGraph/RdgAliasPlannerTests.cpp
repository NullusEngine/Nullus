#include <gtest/gtest.h>

#include "Rendering/FrameGraph/RdgAliasPlanner.h"

#include <string>
#include <vector>

namespace
{
using namespace NLS::Render;

RdgResourceLifetime MakeLifetime(
    const std::string& name,
    const uint32_t firstPass,
    const uint32_t lastPass,
    const bool written,
    const uint64_t bytes)
{
    RdgResourceLifetime lifetime;
    lifetime.name = name;
    lifetime.firstPass = firstPass;
    lifetime.lastPass = lastPass;
    lifetime.written = written;
    lifetime.estimatedBytes = bytes;
    return lifetime;
}
}

TEST(RdgAliasPlannerTests, EmptySummaryIsNotPlanned)
{
    RdgCompileSummary summary;
    const auto plan = PlanRdgResourceAliases(summary);
    EXPECT_FALSE(plan.planned);
    EXPECT_FALSE(plan.diagnostic.empty());
}

TEST(RdgAliasPlannerTests, DisjointWrittenResourcesShareOneGroup)
{
    // Pass 0 writes A and finishes with it; pass 1 writes B. Their contents never
    // coexist, so one allocation serves both.
    RdgCompileSummary summary;
    summary.resources.push_back(MakeLifetime("A", 0u, 0u, true, 1024u));
    summary.resources.push_back(MakeLifetime("B", 1u, 1u, true, 1024u));

    const auto plan = PlanRdgResourceAliases(summary);
    ASSERT_TRUE(plan.planned) << plan.diagnostic;
    EXPECT_EQ(plan.resourceCount, 2u);
    ASSERT_EQ(plan.groups.size(), 1u)
        << "Two disjoint intervals must collapse into one allocation";
    EXPECT_EQ(plan.groups[0].resourceNames.size(), 2u);
    EXPECT_TRUE(plan.HasAliasing());
    EXPECT_EQ(plan.naiveBytes, 2048u);
    EXPECT_EQ(plan.aliasedBytes, 1024u);
    EXPECT_EQ(plan.SavedBytes(), 1024u);
}

TEST(RdgAliasPlannerTests, OverlappingResourcesNeverShareAGroup)
{
    // Both live across passes 0..1; reusing storage would corrupt the second
    // read of the first resource.
    RdgCompileSummary summary;
    summary.resources.push_back(MakeLifetime("Shared", 0u, 1u, true, 4096u));
    summary.resources.push_back(MakeLifetime("Overlap", 1u, 2u, true, 4096u));

    const auto plan = PlanRdgResourceAliases(summary);
    ASSERT_TRUE(plan.planned) << plan.diagnostic;
    EXPECT_EQ(plan.groups.size(), 2u)
        << "An inclusive pass overlap must forbid sharing";
    EXPECT_FALSE(plan.HasAliasing());
    EXPECT_EQ(plan.SavedBytes(), 0u);
}

TEST(RdgAliasPlannerTests, TouchingAtABoundaryCountsAsOverlap)
{
    // Pass indices are inclusive: a resource whose last use is pass 1 is still
    // read during pass 1, so a resource starting at pass 1 must not take its slot.
    RdgCompileSummary summary;
    summary.resources.push_back(MakeLifetime("EndsAt1", 0u, 1u, true, 1024u));
    summary.resources.push_back(MakeLifetime("StartsAt1", 1u, 2u, true, 1024u));

    const auto plan = PlanRdgResourceAliases(summary);
    ASSERT_TRUE(plan.planned) << plan.diagnostic;
    EXPECT_EQ(plan.groups.size(), 2u)
        << "Sharing storage at a shared pass index is a use-after-free hazard";
}

TEST(RdgAliasPlannerTests, ReadOnlyResourceIsExcludedFromAliasing)
{
    // A read-only resource holds frame input. Reusing its storage would destroy
    // data the frame never produced, so it must not participate at all.
    RdgCompileSummary summary;
    summary.resources.push_back(MakeLifetime("Input", 0u, 2u, false, 8192u));
    summary.resources.push_back(MakeLifetime("WrittenA", 0u, 0u, true, 1024u));
    summary.resources.push_back(MakeLifetime("WrittenB", 1u, 1u, true, 1024u));

    const auto plan = PlanRdgResourceAliases(summary);
    ASSERT_TRUE(plan.planned) << plan.diagnostic;
    EXPECT_EQ(plan.resourceCount, 2u) << "Only the two written resources participate";
    EXPECT_EQ(plan.groups.size(), 1u);
    for (const auto& group : plan.groups)
        for (const auto& name : group.resourceNames)
            EXPECT_NE(name, "Input") << "Read-only storage must never be reused";
}

TEST(RdgAliasPlannerTests, GroupSizeIsTheLargestMember)
{
    // Halving the allocation would clip the bigger member.
    RdgCompileSummary summary;
    summary.resources.push_back(MakeLifetime("Small", 0u, 0u, true, 1024u));
    summary.resources.push_back(MakeLifetime("Large", 1u, 1u, true, 8192u));

    const auto plan = PlanRdgResourceAliases(summary);
    ASSERT_TRUE(plan.planned) << plan.diagnostic;
    ASSERT_EQ(plan.groups.size(), 1u);
    EXPECT_EQ(plan.groups[0].byteSize, 8192u);
    EXPECT_EQ(plan.aliasedBytes, 8192u);
    EXPECT_EQ(plan.naiveBytes, 9216u);
    EXPECT_EQ(plan.SavedBytes(), 1024u);
}

TEST(RdgAliasPlannerTests, ThreeDisjointResourcesCollapseToOneGroup)
{
    // A linear scan must keep folding into an already-freed group rather than
    // opening a new one per resource.
    RdgCompileSummary summary;
    summary.resources.push_back(MakeLifetime("P0", 0u, 0u, true, 2048u));
    summary.resources.push_back(MakeLifetime("P1", 1u, 1u, true, 2048u));
    summary.resources.push_back(MakeLifetime("P2", 2u, 2u, true, 2048u));

    const auto plan = PlanRdgResourceAliases(summary);
    ASSERT_TRUE(plan.planned) << plan.diagnostic;
    ASSERT_EQ(plan.groups.size(), 1u);
    EXPECT_EQ(plan.groups[0].resourceNames.size(), 3u);
    EXPECT_EQ(plan.aliasedBytes, 2048u);
    EXPECT_EQ(plan.naiveBytes, 6144u);
}

TEST(RdgAliasPlannerTests, ResourceWithoutByteEstimateIsSkipped)
{
    RdgCompileSummary summary;
    summary.resources.push_back(MakeLifetime("Unsized", 0u, 0u, true, 0u));
    summary.resources.push_back(MakeLifetime("Sized", 1u, 1u, true, 1024u));

    const auto plan = PlanRdgResourceAliases(summary);
    ASSERT_TRUE(plan.planned) << plan.diagnostic;
    EXPECT_EQ(plan.resourceCount, 1u);
    for (const auto& group : plan.groups)
        for (const auto& name : group.resourceNames)
            EXPECT_NE(name, "Unsized");
}

TEST(RdgAliasPlannerTests, SameSizeConstraintNarrowsReuse)
{
    // With the size constraint on, a group of one size cannot host a different
    // size even when the intervals are disjoint.
    RdgCompileSummary summary;
    summary.resources.push_back(MakeLifetime("Small", 0u, 0u, true, 1024u));
    summary.resources.push_back(MakeLifetime("Large", 1u, 1u, true, 8192u));

    RdgAliasPlannerOptions options;
    options.allowDifferentSizes = false;
    const auto plan = PlanRdgResourceAliases(summary, options);
    ASSERT_TRUE(plan.planned) << plan.diagnostic;
    EXPECT_EQ(plan.groups.size(), 2u)
        << "A strictly-same-size planner must not pool different sizes";
}

TEST(RdgAliasPlannerTests, PlanIsDeterministicAcrossRuns)
{
    // The editor compares plans frame to frame; an unstable order would look
    // like a regression every frame.
    RdgCompileSummary summary;
    summary.resources.push_back(MakeLifetime("B", 0u, 0u, true, 1024u));
    summary.resources.push_back(MakeLifetime("A", 0u, 0u, true, 1024u));
    summary.resources.push_back(MakeLifetime("C", 1u, 1u, true, 1024u));

    const auto first = PlanRdgResourceAliases(summary);
    const auto second = PlanRdgResourceAliases(summary);
    ASSERT_EQ(first.groups.size(), second.groups.size());
    for (size_t index = 0u; index < first.groups.size(); ++index)
        EXPECT_EQ(first.groups[index].resourceNames, second.groups[index].resourceNames);
}

TEST(RdgAliasPlannerTests, ReportStatesWhenThereIsNoOpportunity)
{
    // The one case that matters for real frames today: every GBuffer target spans
    // the whole frame, so nothing can be aliased. The report must say so instead
    // of claiming a clean success.
    RdgCompileSummary summary;
    summary.resources.push_back(MakeLifetime("GBufferAlbedo", 0u, 1u, true, 4096u));
    summary.resources.push_back(MakeLifetime("GBufferNormal", 0u, 1u, true, 4096u));
    summary.resources.push_back(MakeLifetime("GBufferDepth", 0u, 1u, true, 4096u));

    const auto plan = PlanRdgResourceAliases(summary);
    ASSERT_TRUE(plan.planned) << plan.diagnostic;
    EXPECT_EQ(plan.groups.size(), 3u);
    EXPECT_FALSE(plan.HasAliasing());
    EXPECT_EQ(plan.SavedBytes(), 0u);
    EXPECT_NE(plan.ToString().find("no aliasing opportunity"), std::string::npos)
        << "A frame-wide-lifetime plan must report that it saved nothing";
}
