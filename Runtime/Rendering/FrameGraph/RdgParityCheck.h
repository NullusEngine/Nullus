#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include "Containers/Vector.h"

#include "RenderDef.h"
#include "Rendering/Context/RenderScenePackage.h"
#include "Rendering/FrameGraph/RdgAliasPlanner.h"
#include "Rendering/FrameGraph/RenderDependencyGraph.h"

namespace NLS::Render
{
    /** One mismatch between the RDG view and the legacy pass plan. */
    struct NLS_RENDER_API RdgParityMismatch
    {
        enum class Kind : uint8_t
        {
            MissingPass = 0,
            UnexpectedPass,
            DuplicatePass,
            LifetimeOrder
        };

        Kind kind = Kind::MissingPass;
        std::string passName;
        std::string detail;
    };

    /**
     * Result of comparing an RDG compile against the legacy pass plan.
     *
     * Parity is a diagnostic, never a gate: the legacy plan keeps owning
     * submission until the comparison is clean across the supported paths.
     */
    struct NLS_RENDER_API RdgParityReport
    {
        bool compared = false;
        std::string diagnostic;
        uint32_t rdgExecutedPassCount = 0u;
        uint32_t legacyPassCount = 0u;
        // Legacy pass names in submission order. Additive diagnostic detail:
        // a pass count alone cannot distinguish "the real deferred plan" from
        // "an empty plan that happens to agree with itself".
        NLS::Vector<std::string, NLS::Base::AllocationCategory::Rendering> legacyPassNames;
        // Resources each legacy pass declares, in submission order. A pass with
        // zero declarations is invisible to alias planning: it appears to neither
        // read nor write anything, so the planner would let its storage be reused
        // by a neighbour it actually still depends on.
        NLS::Vector<uint32_t, NLS::Base::AllocationCategory::Rendering> legacyPassAccessCounts;
        // How many resources the lifetime comparison actually examined. Zero
        // means the comparison never had data, which would make a clean report
        // meaningless rather than passing.
        uint32_t comparedResourceCount = 0u;
        // Every resource the legacy plan actually declares, with its RHI debug
        // name and lifetime interval. This is the alias planner's input set; a
        // real deferred frame that lists only the swapchain attachments has no
        // aliasing opportunity at all, and the names say why.
        NLS::Vector<RdgResourceLifetime, NLS::Base::AllocationCategory::Rendering> comparedResources;
        // What memory aliasing could save on this frame. Populated by the same
        // comparison, because it consumes exactly the lifetimes Compile() built.
        RdgAliasPlan aliasPlan;
        NLS::Vector<RdgParityMismatch, NLS::Base::AllocationCategory::Rendering> mismatches;

        [[nodiscard]] bool IsClean() const
        {
            return compared && mismatches.empty();
        }

        /**
         * Human-readable summary.
         *
         * Defined inline so the struct stays usable from any translation unit
         * without a DLL export on a member function.
         */
        [[nodiscard]] std::string ToString() const;
    };

    /**
     * Declares the same resource/pass structure the legacy plan already built,
     * then compiles it through RenderDependencyGraph.
     *
     * This is the migration seam for stage B: it proves the graph derives an
     * equivalent pass ordering and lifetime set before any code path relies on
     * it. Resources are described only by name — nothing is allocated, executed
     * or imported — so the comparison has no GPU cost and cannot disturb the
     * frame.
     */
    NLS_RENDER_API RdgParityReport CompareRdgAgainstLegacyPassPlan(
        const NLS::Render::RenderScenePackage& package);

    /**
     * Optional callback invoked with every parity report, for telemetry.
     *
     * Returns the previously installed callback so callers can restore it.
     */
    using RdgParityObserver = std::function<void(const RdgParityReport&)>;
    NLS_RENDER_API RdgParityObserver SetRdgParityObserver(RdgParityObserver observer);

    /**
     * Runs the parity comparison and forwards it to the installed observer.
     *
     * Called from the deferred path each frame. It is deliberately cheap to
     * disable: with no observer installed the comparison still runs (it is pure
     * CPU topology work) unless a diagnostics switch turns it off.
     */
    NLS_RENDER_API void ReportRdgParityForPackage(
        const NLS::Render::RenderScenePackage& package);

    /** Forces parity comparison on even without an observer (tests, diagnostics). */
    NLS_RENDER_API void SetRdgParityForced(bool enabled);
    [[nodiscard]] NLS_RENDER_API bool RdgParityEnabled();

    /**
     * Installs the execution-plan migration seam.
     *
     * With an observer installed, every `ApplyThreadedRenderSceneExecutionPlan`
     * call re-derives the plan through RDG and reports a parity mismatch instead
     * of changing submission. This is the step between "parity is clean" and
     * "RDG drives execution": both derivations run, the legacy one still wins.
     *
     * Returns the previously installed seam so callers can restore it.
     */
    using RdgMigrationReport = std::function<void(const RdgParityReport&)>;
    NLS_RENDER_API RdgMigrationReport SetRdgExecutionMigrationObserver(
        RdgMigrationReport observer);

    /**
     * Makes RDG own the executable pass set instead of only observing it.
     *
     * This is the switch from "parity is clean" to "RDG drives execution". With
     * it enabled, every compile asks RDG which passes survive, and the plan is
     * rejected with a hard error if that set is not exactly the legacy plan's
     * passes in the legacy order. Fail-closed by design: RDG culls passes whose
     * output nothing reads, and silently applying that would delete rendering
     * with no visible error.
     *
     * Disabled by default; the observer path stays available for reporting only.
     */
    NLS_RENDER_API void SetRdgExecutionAuthoritative(bool enabled);
    [[nodiscard]] NLS_RENDER_API bool IsRdgExecutionAuthoritative();

    /**
     * Activates authoritative selection from `NLS_RDG_EXECUTION_AUTHORITATIVE`.
     *
     * Production entry point: called once during renderer setup so the switch is
     * opt-in per run, matching how `NLS_RDG_PARITY_REPORT` already works, without
     * a rebuild. Unset means the legacy plan keeps sole control.
     */
    NLS_RENDER_API void ApplyRdgExecutionAuthoritativeFromEnvironment();

    /** Snapshot of RDG selection health, for the statistics panel. */
    struct NLS_RENDER_API RdgSelectionDiagnostics
    {
        bool authoritative = false;
        uint64_t rejectedSelectionCount = 0u;
        std::string lastRejectionReason;
        // Passes the legacy plan submitted, and what RDG kept, for the last
        // compile that reached the selection chokepoint.
        uint64_t submittedPassCount = 0u;
        uint64_t rdgSelectedPassCount = 0u;
    };

    NLS_RENDER_API RdgSelectionDiagnostics GetRdgSelectionDiagnostics();
}
