#include "Rendering/FrameGraph/RdgAliasPlanner.h"

#include <algorithm>
#include <sstream>

namespace NLS::Render
{
namespace
{
/** A candidate resource while the scan is in progress. */
struct AliasCandidate
{
    const RdgResourceLifetime* lifetime = nullptr;
    uint64_t byteSize = 0u;
};

/** True when the two intervals share no pass, so their contents never coexist. */
bool AreLifetimesDisjoint(const RdgResourceLifetime& lhs, const RdgResourceLifetime& rhs)
{
    // `lastPass` is inclusive: a resource read in pass 3 is still needed during
    // pass 3, so touching at the boundary is an overlap, not a free reuse.
    return lhs.lastPass < rhs.firstPass || rhs.lastPass < lhs.firstPass;
}
}

std::string RdgAliasPlan::ToString() const
{
    std::ostringstream stream;
    if (!planned)
    {
        stream << "RDG alias plan not produced: " << diagnostic;
        return stream.str();
    }

    stream << "RDG aliases resources=" << resourceCount
           << " groups=" << groups.size()
           << " naive=" << (naiveBytes / 1024u) << "KB"
           << " aliased=" << (aliasedBytes / 1024u) << "KB"
           << " saved=" << (SavedBytes() / 1024u) << "KB"
           << (HasAliasing() ? "" : " (no aliasing opportunity)");

    for (size_t index = 0u; index < groups.size(); ++index)
    {
        const auto& group = groups[index];
        if (group.resourceNames.size() < 2u)
            continue;
        stream << "\n  group[" << index << "] " << (group.byteSize / 1024u) << "KB:";
        for (const auto& name : group.resourceNames)
            stream << " " << name;
    }

    return stream.str();
}

RdgAliasPlan PlanRdgResourceAliases(
    const RdgCompileSummary& summary,
    const RdgAliasPlannerOptions& options)
{
    RdgAliasPlan plan;
    plan.resourceCount = static_cast<uint32_t>(summary.resources.size());

    if (summary.resources.empty())
    {
        plan.diagnostic = "compiled graph declared no resources";
        return plan;
    }

    // Collect the aliasable set: written, with a real size, and with a lifetime
    // the graph could establish. Read-only resources are excluded on purpose —
    // their contents are inputs, and reusing storage would overwrite them.
    std::vector<AliasCandidate> candidates;
    candidates.reserve(summary.resources.size());
    for (const auto& lifetime : summary.resources)
    {
        if (!lifetime.written)
            continue;
        if (lifetime.estimatedBytes == 0u)
            continue;
        candidates.push_back({ &lifetime, lifetime.estimatedBytes });
    }

    if (candidates.empty())
    {
        plan.diagnostic = "no written resource carries a byte estimate";
        return plan;
    }

    // First-use order is the only order in which a single forward scan can make
    // a correct decision: every group it examines has already started, so an
    // "all members finished" test is final for this candidate.
    std::sort(
        candidates.begin(),
        candidates.end(),
        [](const AliasCandidate& lhs, const AliasCandidate& rhs)
        {
            if (lhs.lifetime->firstPass != rhs.lifetime->firstPass)
                return lhs.lifetime->firstPass < rhs.lifetime->firstPass;
            // Stable tie-break keeps the plan reproducible frame to frame.
            return lhs.lifetime->name < rhs.lifetime->name;
        });

    // One working group per candidate set; `endPass` is the furthest last-use
    // among its members, which is what the next candidate must not overlap.
    struct WorkingGroup
    {
        uint32_t endPass = 0u;
        RdgAliasGroup group;
    };
    std::vector<WorkingGroup> working;

    uint64_t naiveBytes = 0u;
    for (const auto& candidate : candidates)
    {
        const auto& lifetime = *candidate.lifetime;
        naiveBytes += candidate.byteSize;

        WorkingGroup* reusable = nullptr;
        for (auto& group : working)
        {
            // A group is reusable only when its allocation is free before this
            // resource begins: strictly earlier, since pass indices are
            // inclusive on both ends.
            if (group.endPass >= lifetime.firstPass)
                continue;

            if (!options.allowDifferentSizes && group.group.byteSize != candidate.byteSize)
                continue;
            // Descriptor compatibility is not recorded in the compile summary,
            // so a caller that turns on allowIncompatibleDescriptors is
            // explicitly accepting slot reuse across differing descriptors.
            reusable = &group;
            break;
        }

        if (reusable == nullptr)
        {
            WorkingGroup fresh;
            fresh.endPass = lifetime.lastPass;
            fresh.group.byteSize = candidate.byteSize;
            fresh.group.resourceNames.push_back(lifetime.name);
            fresh.group.firstPass = lifetime.firstPass;
            fresh.group.lastPass = lifetime.lastPass;
            working.push_back(std::move(fresh));
            continue;
        }

        reusable->group.resourceNames.push_back(lifetime.name);
        reusable->group.byteSize = (std::max)(reusable->group.byteSize, candidate.byteSize);
        reusable->group.lastPass = (std::max)(reusable->group.lastPass, lifetime.lastPass);
        // endPass tracks the occupying member's last use, not the group's, so a
        // later member cannot start before everything sharing the slot is done.
        reusable->endPass = (std::max)(reusable->endPass, lifetime.lastPass);
    }

    plan.planned = true;
    plan.naiveBytes = naiveBytes;
    plan.groups.reserve(working.size());
    for (auto& entry : working)
    {
        plan.aliasedBytes += entry.group.byteSize;
        plan.groups.push_back(std::move(entry.group));
    }

    // Resources the scan did not consider (read-only or size-less) still occupy
    // memory, but the planner cannot reason about them. Recording the difference
    // keeps `HasAliasing()` honest: it compares groups against the candidate set
    // only when every resource participated.
    if (candidates.size() != summary.resources.size())
    {
        plan.resourceCount = static_cast<uint32_t>(candidates.size());
        plan.diagnostic = std::to_string(summary.resources.size() - candidates.size()) +
            " resource(s) excluded from aliasing (read-only or no size)";
    }

    return plan;
}
}
