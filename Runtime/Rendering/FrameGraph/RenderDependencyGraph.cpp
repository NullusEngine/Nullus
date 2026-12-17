#include "Rendering/FrameGraph/RenderDependencyGraph.h"

#include "Rendering/FrameGraph/RenderDependencyGraph.inl"

#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

#include <fg/PassNode.hpp>
#include <fg/ResourceNode.hpp>

namespace NLS::Render
{
RenderDependencyGraph::RenderDependencyGraph() = default;

RenderDependencyGraph::~RenderDependencyGraph() = default;

bool RenderDependencyGraph::Compile(std::string* diagnostic)
{
    m_compiled = false;

    if (m_passes.empty())
    {
        if (diagnostic != nullptr)
            *diagnostic = "RenderDependencyGraph has no passes to compile";
        return false;
    }

    // Compile culls unreferenced passes and computes each resource's producer
    // and last consumer. Everything below reads that result; nothing needs the
    // graph to be executed first.
    m_graph.compile();
    BuildSummary();
    m_compiled = true;
    return true;
}

void RenderDependencyGraph::BuildSummary()
{
    m_summary = RdgCompileSummary{};
    m_executedPassNames.clear();

    // The graph exposes pass-level access through PassNode::each(); walking it
    // gives the exact first/last use per resource, which is what alias planning
    // consumes. Resolve the two ends rather than assuming declaration order:
    // a later pass may be the only writer after an earlier read.
    std::unordered_map<uint32_t, uint32_t> firstPassByResource;
    std::unordered_map<uint32_t, uint32_t> lastPassByResource;
    std::unordered_map<uint32_t, bool> writtenByResource;
    std::unordered_map<uint32_t, std::string> nameByResource;

    const auto& passNodes = m_graph.getPassNodes();
    for (size_t passIndex = 0u; passIndex < passNodes.size(); ++passIndex)
    {
        const PassNode& pass = passNodes[passIndex];
        if (!pass.canExecute())
        {
            ++m_summary.culledPassCount;
            continue;
        }

        ++m_summary.executedPassCount;
        m_executedPassNames.push_back(std::string(pass.getName()));

        const auto recordUse = [&](const FrameGraphResource id, const bool written)
        {
            const ResourceNode& node = m_graph.getResourceNodes()[static_cast<size_t>(id)];
            const uint32_t resourceId = node.getResourceId();

            const auto first = firstPassByResource.find(resourceId);
            if (first == firstPassByResource.end())
                firstPassByResource[resourceId] = static_cast<uint32_t>(passIndex);
            lastPassByResource[resourceId] = static_cast<uint32_t>(passIndex);

            if (written)
                writtenByResource[resourceId] = true;
            if (nameByResource.find(resourceId) == nameByResource.end())
                nameByResource[resourceId] = std::string(node.getName());
        };

        for (const auto id : pass.each(PassNode::Create{}))
            recordUse(id, true);
        for (const auto& declaration : pass.each(PassNode::Write{}))
            recordUse(declaration.id, true);
        for (const auto& declaration : pass.each(PassNode::Read{}))
            recordUse(declaration.id, false);
    }

    // Resources with no surviving use were culled with their producers.
    for (const auto& [resourceId, name] : nameByResource)
    {
        if (lastPassByResource.find(resourceId) == lastPassByResource.end())
        {
            ++m_summary.culledResourceCount;
            continue;
        }

        RdgResourceLifetime lifetime;
        lifetime.name = name;
        lifetime.resourceId = resourceId;
        lifetime.firstPass = firstPassByResource.at(resourceId);
        lifetime.lastPass = lastPassByResource.at(resourceId);
        lifetime.written = writtenByResource.find(resourceId) != writtenByResource.end() &&
            writtenByResource.at(resourceId);
        m_summary.resources.push_back(std::move(lifetime));
    }

    // Stable order keeps diagnostics diffable across frames.
    std::sort(
        m_summary.resources.begin(),
        m_summary.resources.end(),
        [](const RdgResourceLifetime& lhs, const RdgResourceLifetime& rhs)
        {
            return lhs.firstPass != rhs.firstPass
                ? lhs.firstPass < rhs.firstPass
                : lhs.name < rhs.name;
        });
}

RdgFrameResult RenderDependencyGraph::Execute(FrameGraphExecutionContext& executionContext)
{
    RdgFrameResult result;
    if (!m_compiled)
    {
        result.diagnostic = "RenderDependencyGraph::Execute called before Compile";
        return result;
    }

    m_executionState->failed = false;
    m_executionState->diagnostic.clear();

    try
    {
        // The execution context doubles as the allocator: FrameGraphTexture and
        // FrameGraphBuffer read their transient pool, frame fence and state
        // tracker from it.
        m_graph.execute(&executionContext, &executionContext);
    }
    catch (const std::exception& exception)
    {
        result.diagnostic = std::string("RenderDependencyGraph::Execute failed: ") + exception.what();
        return result;
    }
    catch (...)
    {
        result.diagnostic = "RenderDependencyGraph::Execute failed: unknown exception";
        return result;
    }

    if (m_executionState->failed)
    {
        result.diagnostic = m_executionState->diagnostic;
        return result;
    }

    result.succeeded = true;
    result.compiled = true;
    result.summary = m_summary;
    return result;
}

std::string RenderDependencyGraph::ToDebugString() const
{
    std::ostringstream stream;
    stream << "RDG passes=" << m_summary.executedPassCount
           << " culled=" << m_summary.culledPassCount
           << " resources=" << m_summary.resources.size()
           << '\n';

    for (size_t index = 0u; index < m_passes.size(); ++index)
        stream << "  pass[" << index << "] " << m_passes[index].name << '\n';

    for (const auto& lifetime : m_summary.resources)
    {
        stream << "  res " << lifetime.name
               << " first=" << lifetime.firstPass
               << " last=" << lifetime.lastPass
               << (lifetime.written ? " write" : " readOnly")
               << '\n';
    }

    return stream.str();
}
}
