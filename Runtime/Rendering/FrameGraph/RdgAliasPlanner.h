#pragma once

#include <cstdint>
#include <string>
#include "Containers/Vector.h"

#include "RenderDef.h"
#include "Rendering/FrameGraph/RenderDependencyGraph.h"

namespace NLS::Render
{
    /** One physical allocation shared by several mutually exclusive resources. */
    struct NLS_RENDER_API RdgAliasGroup
    {
        // Highest byte demand among the members; this is the size the RHI layer
        // would place-allocate once.
        uint64_t byteSize = 0u;
        // Member resource names, in the order they were assigned.
        NLS::Vector<std::string, NLS::Base::AllocationCategory::Rendering> resourceNames;
        // The pass range this allocation is live for: the union of the members'
        // intervals. Only the aliasing planner uses it, for diagnostics.
        uint32_t firstPass = 0u;
        uint32_t lastPass = 0u;
    };

    /** Result of planning aliases over one frame's compiled lifetimes. */
    struct NLS_RENDER_API RdgAliasPlan
    {
        bool planned = false;
        std::string diagnostic;
        // Unaliased resources keep their own group, so group count alone is not
        // the interesting number; compare against resourceCount.
        NLS::Vector<RdgAliasGroup, NLS::Base::AllocationCategory::Rendering> groups;
        uint32_t resourceCount = 0u;
        // Sum of every member's own byte demand if allocated separately.
        uint64_t naiveBytes = 0u;
        // Sum of the group sizes; this is what the planner would allocate.
        uint64_t aliasedBytes = 0u;

        /** Bytes the plan avoids allocating. Negative savings are impossible. */
        [[nodiscard]] uint64_t SavedBytes() const
        {
            return naiveBytes > aliasedBytes ? naiveBytes - aliasedBytes : 0u;
        }

        /**
         * A plan is usable when it actually collapsed at least one interval pair.
         *
         * A frame whose resources all span the whole frame has no aliasing
         * opportunity; reporting that as a clean plan would hide the difference
         * between "nothing to do" and "the planner did nothing".
         */
        [[nodiscard]] bool HasAliasing() const { return groups.size() < resourceCount; }

        [[nodiscard]] std::string ToString() const;
    };

    struct NLS_RENDER_API RdgAliasPlannerOptions
    {
        /**
         * Allow two resources of different byte sizes to share one allocation.
         *
         * Externally-owned transients are never aliased regardless of this flag
         * (see PlanRdgResourceAliases), because their memory outlives the frame.
         */
        bool allowDifferentSizes = true;
        /**
         * Allow aliasing resources whose descriptors differ.
         *
         * A real placed-resource backend can only reuse a slot when the two
         * descriptors agree on format, dimension, usage and sample count, so this
         * defaults off. Turning it on is only meaningful for planning studies.
         */
        bool allowIncompatibleDescriptors = false;
    };

    /**
     * Plans memory aliases for the transient resources of one compiled graph.
     *
     * The algorithm is interval-graph colouring by linear scan, the same shape
     * UE5's RDG allocator uses: resources are visited in first-use order and each
     * one takes the first existing group whose members have all finished before
     * this resource starts. Two resources may share one allocation exactly when
     * their lifetimes are disjoint, so a group's size is the largest member.
     *
     * Only resources that the graph *writes* participate. A resource the graph
     * only reads has contents the frame did not produce, so reusing its storage
     * would corrupt it. This is enforced by `RdgResourceLifetime::written`.
     *
     * Nothing here allocates memory: the plan is data for a placed-resource
     * backend (stage C) to consume.
     */
    NLS_RENDER_API RdgAliasPlan PlanRdgResourceAliases(
        const RdgCompileSummary& summary,
        const RdgAliasPlannerOptions& options = {});
}
