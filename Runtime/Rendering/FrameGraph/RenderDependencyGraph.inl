#pragma once

#include "Rendering/FrameGraph/RenderDependencyGraph.h"

#include <exception>
#include <string>
#include <utility>

namespace NLS::Render
{
/**
 * Marks the currently executing RDG frame so a pass body can report a failure
 * without unwinding through the third-party graph.
 *
 * The graph has no error channel, so this record is the only way to convert a
 * pass exception into a diagnosable frame result.
 */
struct RdgExecutionState
{
    std::string diagnostic;
    bool failed = false;

    void Fail(std::string message)
    {
        if (!failed)
        {
            failed = true;
            diagnostic = std::move(message);
        }
    }
};

template <typename Data, typename Setup, typename PassBody>
inline void RenderDependencyGraph::AddPass(
    const std::string_view name,
    Setup&& setup,
    PassBody&& exec)
{
    // A pass body must not escape with an exception: the graph would then skip
    // its own destroy phase and leak the transient resources it created. The
    // wrapper records the failure instead and lets destroy run normally.
    std::string passName(name);
    auto guardedExecute =
        [state = m_executionState, passName = std::move(passName),
         body = std::forward<PassBody>(exec)](
            const Data& data, ::FrameGraphPassResources& resources, void* context) mutable
    {
        if (state->failed)
            return;
        try
        {
            body(data, resources, context);
        }
        catch (const std::exception& exception)
        {
            state->Fail(passName + ": " + exception.what());
        }
        catch (...)
        {
            state->Fail(passName + ": unknown exception");
        }
    };

    m_graph.addCallbackPass<Data>(name, std::forward<Setup>(setup), std::move(guardedExecute));
    m_passes.push_back({ std::string(name), false });
    m_compiled = false;
}
}
