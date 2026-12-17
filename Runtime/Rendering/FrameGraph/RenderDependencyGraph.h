#pragma once

#include <fg/FrameGraph.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "RenderDef.h"
#include "Rendering/FrameGraph/FrameGraphExecutionContext.h"

namespace NLS::Render
{
    /** Forward-declared execution state shared with wrapped pass bodies. */
        struct RdgExecutionState;

    /** One resource's compiled lifetime, in pass-execution order. */
    struct RdgResourceLifetime
    {
        std::string name;
        // Index of the pass that creates or first writes the resource.
        uint32_t firstPass = 0u;
        // Index of the last pass that reads or writes it.
        uint32_t lastPass = 0u;
        // True when any pass writes it; read-only resources cannot alias.
        bool written = false;
        uint64_t estimatedBytes = 0u;
        uint32_t resourceId = 0u;
    };

    /** Compile summary used by diagnostics and, later, the alias allocator. */
    struct RdgCompileSummary
    {
        std::vector<RdgResourceLifetime> resources;
        uint32_t executedPassCount = 0u;
        uint32_t culledPassCount = 0u;
        uint32_t culledResourceCount = 0u;
    };

    /**
     * Result of building and running one RDG frame.
     *
     * `succeeded` is false when the graph could not be built or a pass threw;
     * `diagnostic` then carries the reason. Validation is separate from
     * execution so callers can reject a frame before touching the GPU.
     */
    struct RdgFrameResult
    {
        bool succeeded = false;
        bool compiled = false;
        std::string diagnostic;
        RdgCompileSummary summary;
    };

    /**
     * Render Dependency Graph execution for Nullus.
     *
     * This is the UE5-RDG-shaped entry point the engine previously lacked: it
     * owns a `::FrameGraph`, runs the compile step that computes resource
     * lifetimes, and invokes `execute()` exactly once with the real execution
     * context. Passes register through the builder, resources are declared with
     * `create<T>` (transient, graph-owned) or `import<T>` (externally owned).
     *
     * Scope for the first increment: establish the execute path and expose the
     * compiled lifetimes. Memory aliasing is a later step and needs RHI
     * placed-resource support, so `RdgCompileSummary` deliberately records the
     * lifetimes that alias planning will consume without acting on them yet.
     */
    class NLS_RENDER_API RenderDependencyGraph final
    {
    public:
        RenderDependencyGraph();
        ~RenderDependencyGraph();

        RenderDependencyGraph(const RenderDependencyGraph&) = delete;
        RenderDependencyGraph& operator=(const RenderDependencyGraph&) = delete;

        /** Underlying graph, for pass registration. */
        [[nodiscard]] ::FrameGraph& GetGraph() noexcept { return m_graph; }
        [[nodiscard]] const ::FrameGraph& GetGraph() const noexcept { return m_graph; }

        /**
         * Registers one pass.
         *
         * Mirrors `::FrameGraph::addCallbackPass`, but the execution body is
         * wrapped so a thrown exception fails the frame instead of unwinding
         * through the graph. Passes must be registered before Compile().
         */
        template <typename Data, typename Setup, typename PassBody>
        void AddPass(const std::string_view name, Setup&& setup, PassBody&& exec);

        /**
         * Runs the compile step and validates that every declared access refers
         * to a live handle.
         *
         * Returns false when a pass uses an obsolete or foreign resource handle,
         * which otherwise surfaces as an assert deep inside the graph.
         */
        bool Compile(std::string* diagnostic = nullptr);

        /** True once Compile() produced a graph that can execute. */
        [[nodiscard]] bool IsCompiled() const noexcept { return m_compiled; }

        /**
         * Runs the graph once against a real execution context.
         *
         * `executionContext` is the same allocator/user-context pair the rest of
         * the renderer uses, so transient resources are allocated by
         * FrameGraphTexture::create and released by its destroy hook.
         */
        RdgFrameResult Execute(FrameGraphExecutionContext& executionContext);

        /** Compiled lifetimes; valid only after a successful Compile(). */
        [[nodiscard]] const RdgCompileSummary& GetSummary() const noexcept { return m_summary; }

        /**
         * Names of the passes that survived culling.
         *
         * Callers comparing their own pass plan against the graph need pass
         * identity, and the compile summary only reports counts.
         */
        [[nodiscard]] const std::vector<std::string>& GetExecutedPassNames() const noexcept
        {
            return m_executedPassNames;
        }

        /** Diagnostic report of every pass and resource, for tooling. */
        [[nodiscard]] std::string ToDebugString() const;

    private:
        struct PassRecord
        {
            std::string name;
            bool hasSideEffect = false;
        };

        void BuildSummary();

        ::FrameGraph m_graph;
        std::vector<PassRecord> m_passes;
        RdgCompileSummary m_summary;
        std::vector<std::string> m_executedPassNames;
        bool m_compiled = false;
        // Shared with every wrapped pass body so a failure is observable after
        // the graph returns.
        std::shared_ptr<RdgExecutionState> m_executionState =
            std::make_shared<RdgExecutionState>();
    };
}

#include "Rendering/FrameGraph/RenderDependencyGraph.inl"
