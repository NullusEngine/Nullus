#include "Rendering/FrameGraph/RdgParityCheck.h"

#include "Rendering/FrameGraph/FrameGraphExecutionPlan.h"
#include "Rendering/FrameGraph/RenderDependencyGraph.h"

#include <Debug/Logger.h>

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace NLS::Render
{
namespace
{
/**
 * Zero-cost resource used only to describe the graph's topology.
 *
 * Parity analysis must never allocate GPU memory or touch the device, so the
 * resource holds a name and a descriptor and implements the create/destroy
 * contract as no-ops. The RDG wrapper calls these through ResourceEntry, which
 * is why the bodies must exist even though they do nothing.
 */
struct ParityResourceDesc
{
    std::size_t byteSize = 0u;
    std::string debugName;
};

struct ParityResource
{
    using Desc = ParityResourceDesc;

    void create(const Desc&, void*) {}
    void destroy(const Desc&, void*) {}
    void preRead(const Desc&, uint32_t, void*) {}
    void preWrite(const Desc&, uint32_t, void*) {}
};

/** Stable name for one legacy pass. */
std::string BuildPassName(
    const NLS::Render::RenderPassCommandInput& pass,
    const size_t index)
{
    if (!pass.debugName.empty())
        return pass.debugName;
    // Unnamed passes still need distinct identities so duplicates are detectable.
    return "Pass#" + std::to_string(index);
}

std::size_t EstimateTextureBytes(const std::shared_ptr<NLS::Render::RHITexture>& texture)
{
    if (texture == nullptr)
        return 0u;
    const auto& desc = texture->GetDesc();
    const std::size_t layers = (std::max)(desc.arrayLayers, 1u);
    const std::size_t depth = (std::max)(desc.extent.depth, 1u);
    const std::size_t mips = (std::max)(desc.mipLevels, 1u);
    return static_cast<std::size_t>(desc.extent.width) * desc.extent.height * layers * depth * 4u * mips;
}

std::size_t EstimateBufferBytes(const std::shared_ptr<NLS::Render::RHIBuffer>& buffer)
{
    return buffer != nullptr ? buffer->GetDesc().size : 0u;
}
}

std::string RdgParityReport::ToString() const
{
    std::ostringstream stream;
    if (!compared)
    {
        stream << "RDG parity not compared: " << diagnostic;
        return stream.str();
    }

    stream << "RDG parity passes rdg=" << rdgExecutedPassCount
           << " legacy=" << legacyPassCount
           << " resources=" << comparedResourceCount
           << " mismatches=" << mismatches.size();
    if (!legacyPassNames.empty())
    {
        stream << "\n  passes:";
        for (size_t index = 0u; index < legacyPassNames.size(); ++index)
        {
            stream << " " << legacyPassNames[index];
            if (index < legacyPassAccessCounts.size())
                stream << "(acc=" << legacyPassAccessCounts[index] << ")";
        }
    }

    if (!comparedResources.empty())
    {
        stream << "\n  resources:";
        for (const auto& resource : comparedResources)
        {
            stream << " " << resource.name
                   << "[p" << resource.firstPass << "-" << resource.lastPass;
            if (resource.written)
                stream << ",w";
            if (resource.estimatedBytes != 0u)
                stream << "," << (resource.estimatedBytes / 1024u) << "KB";
            stream << "]";
        }
    }

    if (aliasPlan.planned)
        stream << "\n  " << aliasPlan.ToString();

    for (const auto& mismatch : mismatches)
    {
        stream << "\n  [";
        switch (mismatch.kind)
        {
        case RdgParityMismatch::Kind::MissingPass: stream << "missing"; break;
        case RdgParityMismatch::Kind::UnexpectedPass: stream << "unexpected"; break;
        case RdgParityMismatch::Kind::DuplicatePass: stream << "duplicate"; break;
        case RdgParityMismatch::Kind::LifetimeOrder: stream << "lifetime"; break;
        }
        stream << "] " << mismatch.passName << ": " << mismatch.detail;
    }
    return stream.str();
}

RdgParityReport CompareRdgAgainstLegacyPassPlan(
    const NLS::Render::RenderScenePackage& package)
{
    RdgParityReport report;
    report.legacyPassCount = static_cast<uint32_t>(package.passCommandInputs.size());

    if (package.passCommandInputs.empty())
    {
        report.diagnostic = "legacy pass plan is empty";
        return report;
    }

    // A graph must be built, compiled and thrown away per comparison: the
    // third-party graph is single-use by design and a reused instance would
    // carry the previous frame's resource registry.
    RenderDependencyGraph graph;

    // Every distinct RHI object becomes one graph resource. The map stores the
    // latest handle version per object: a write renames the handle, so a later
    // pass must read the version the writer produced, not the original import.
    std::unordered_map<const void*, FrameGraphResource> textureResources;
    std::unordered_map<const void*, FrameGraphResource> bufferResources;
    // Import names must be unique per RHI object *and* parseable back to it:
    // the compile summary keys lifetimes by name, and this comparison needs to
    // map a reported lifetime onto the legacy pass plan.
    std::vector<const void*> textureObjectByOrdinal;
    std::vector<const void*> bufferObjectByOrdinal;
    // Byte demand per import, in the same ordinal order. Kept beside the object
    // pointer because the graph's compile summary reports lifetimes by name only;
    // without these numbers every alias plan would see a size of zero.
    std::vector<size_t> textureBytesByOrdinal;
    std::vector<size_t> bufferBytesByOrdinal;
    // Expected first/last pass per RHI object, derived from the legacy plan.
    struct ExpectedLifetime
    {
        size_t first = 0u;
        size_t last = 0u;
        bool written = false;
    };
    std::unordered_map<const void*, ExpectedLifetime> expectedTextureLifetimes;
    std::unordered_map<const void*, ExpectedLifetime> expectedBufferLifetimes;

    const auto recordExpected = [](auto& lifetimes, const void* const object, const size_t passIndex,
                                   const bool written)
    {
        if (object == nullptr)
            return;
        const auto found = lifetimes.find(object);
        if (found == lifetimes.end())
        {
            lifetimes.emplace(object, ExpectedLifetime{ passIndex, passIndex, written });
            return;
        }
        // Passes are visited in submission order, so `first` is set once and
        // only `last` advances.
        found->second.last = passIndex;
        found->second.written = found->second.written || written;
    };

    const auto declareTexture = [&](const std::shared_ptr<NLS::Render::RHITexture>& texture)
    {
        if (texture == nullptr)
            return FrameGraphResource{ -1 };
        if (const auto found = textureResources.find(texture.get()); found != textureResources.end())
            return found->second;

        const size_t ordinal = textureObjectByOrdinal.size();
        ParityResourceDesc desc;
        desc.byteSize = EstimateTextureBytes(texture);
        desc.debugName = texture->GetDesc().debugName;
        textureObjectByOrdinal.push_back(texture.get());
        textureBytesByOrdinal.push_back(desc.byteSize);
        const std::string importName = "Tex#" + std::to_string(ordinal) +
            (desc.debugName.empty() ? std::string{} : ":" + desc.debugName);
        const auto resource = graph.GetGraph().import<ParityResource>(
            importName, desc, ParityResource{});
        textureResources.emplace(texture.get(), resource);
        return resource;
    };

    const auto declareBuffer = [&](const std::shared_ptr<NLS::Render::RHIBuffer>& buffer)
    {
        if (buffer == nullptr)
            return FrameGraphResource{ -1 };
        if (const auto found = bufferResources.find(buffer.get()); found != bufferResources.end())
            return found->second;

        const size_t ordinal = bufferObjectByOrdinal.size();
        ParityResourceDesc desc;
        desc.byteSize = EstimateBufferBytes(buffer);
        desc.debugName = buffer->GetDesc().debugName;
        bufferObjectByOrdinal.push_back(buffer.get());
        bufferBytesByOrdinal.push_back(desc.byteSize);
        const std::string importName = "Buf#" + std::to_string(ordinal) +
            (desc.debugName.empty() ? std::string{} : ":" + desc.debugName);
        const auto resource = graph.GetGraph().import<ParityResource>(
            importName, desc, ParityResource{});
        bufferResources.emplace(buffer.get(), resource);
        return resource;
    };

    // Declare reads/writes per pass, in the legacy order. The graph derives its
    // own ordering from these accesses, so a mismatch reveals a real semantic
    // difference rather than a declaration mistake.
    std::unordered_set<std::string> seenNames;
    for (size_t index = 0u; index < package.passCommandInputs.size(); ++index)
    {
        const auto& pass = package.passCommandInputs[index];
        const auto passName = BuildPassName(pass, index);
        report.legacyPassNames.push_back(passName);
        report.legacyPassAccessCounts.push_back(static_cast<uint32_t>(
            pass.textureResourceAccesses.size() + pass.bufferResourceAccesses.size() +
            pass.colorAttachmentViews.size() +
            (pass.depthStencilAttachmentView != nullptr ? 1u : 0u)));
        if (!seenNames.insert(passName).second)
        {
            report.mismatches.push_back({
                RdgParityMismatch::Kind::DuplicatePass,
                passName,
                "two legacy passes share this debug name" });
        }

        graph.AddPass<int>(
            passName,
            [&, passName = passName](::FrameGraph::Builder& builder, int&) mutable
            {
                // Attachments and explicit accesses can name the same RHI object.
                // A write already consumes its input and publishes one output for
                // this pass. Further declarations must refer to that output.
                std::unordered_set<FrameGraphResource> outputs;
                const auto declareAccess = [&](FrameGraphResource resource, bool written)
                {
                    if (outputs.contains(resource)) return resource;
                    if (!written) return builder.read(resource);
                    const auto output = builder.write(resource);
                    outputs.insert(output);
                    return output;
                };
                // Declare the real access shape, not a flattened list of reads.
                // A write renames the handle so the producer/consumer chain is
                // reproduced; without it every resource looks like a read and
                // the graph can never derive the ordering the legacy plan has.
                for (const auto& access : pass.textureResourceAccesses)
                {
                    if (access.texture == nullptr)
                        continue;
                    const bool written = access.mode == ResourceAccessMode::Write;
                    recordExpected(expectedTextureLifetimes, access.texture.get(), index, written);
                    const auto resource = declareTexture(access.texture);
                    if (resource < 0)
                        continue;
                    textureResources[access.texture.get()] = declareAccess(resource, written);
                }
                for (const auto& access : pass.bufferResourceAccesses)
                {
                    if (access.buffer == nullptr)
                        continue;
                    const bool written = access.mode == ResourceAccessMode::Write;
                    recordExpected(expectedBufferLifetimes, access.buffer.get(), index, written);
                    const auto resource = declareBuffer(access.buffer);
                    if (resource < 0)
                        continue;
                    bufferResources[access.buffer.get()] = declareAccess(resource, written);
                }

                for (const auto& view : pass.colorAttachmentViews)
                {
                    if (view == nullptr)
                        continue;
                    const auto& texture = view->GetTexture();
                    if (texture == nullptr)
                        continue;
                    // A colour attachment is a write: declaring it as a read
                    // would model every render pass as a pure consumer.
                    recordExpected(expectedTextureLifetimes, texture.get(), index, true);
                    const auto resource = declareTexture(texture);
                    if (resource >= 0)
                        textureResources[texture.get()] = declareAccess(resource, true);
                }
                if (pass.depthStencilAttachmentView != nullptr &&
                    pass.depthStencilAttachmentView->GetTexture() != nullptr)
                {
                    const auto& texture = pass.depthStencilAttachmentView->GetTexture();
                    const bool written = pass.writesDepthStencilAttachment;
                    recordExpected(expectedTextureLifetimes, texture.get(), index, written);
                    const auto resource = declareTexture(texture);
                    if (resource >= 0)
                        textureResources[texture.get()] = declareAccess(resource, written);
                }

                // The legacy plan is the authority on execution: every pass in it
                // runs. Imported resources cannot prove reachability through the
                // graph's own ownership, so mark each pass as a side effect to
                // keep it from being culled. Parity then compares ordering and
                // lifetimes instead of pass survival.
                builder.setSideEffect();
            },
            [](const int&, ::FrameGraphPassResources&, void*) {});
    }

    std::string compileDiagnostic;
    if (!graph.Compile(&compileDiagnostic))
    {
        report.diagnostic = "RDG compile rejected the legacy plan: " + compileDiagnostic;
        return report;
    }

    report.compared = true;
    // Mutable copy: the byte demand per resource lives with the caller, not with
    // the graph, so it is filled in below before the alias planner runs.
    auto summary = graph.GetSummary();
    report.rdgExecutedPassCount = summary.executedPassCount;

    // Compare pass identity directly: the graph knows exactly which registered
    // passes survived, so ask it rather than inferring from resource indices.
    const auto surviving = graph.GetExecutedPassNames();
    std::unordered_set<std::string> survivingPasses(surviving.begin(), surviving.end());

    for (size_t index = 0u; index < package.passCommandInputs.size(); ++index)
    {
        const auto passName = BuildPassName(package.passCommandInputs[index], index);
        if (survivingPasses.find(passName) != survivingPasses.end())
            continue;

        report.mismatches.push_back({
            RdgParityMismatch::Kind::MissingPass,
            passName,
            "nothing consumes this pass's output and it has no side effect, "
            "so RDG would cull it while the legacy plan still executes it" });
    }

    // Lifetime parity: the graph's first/last-use interval for each resource must
    // match the interval the legacy plan actually touches. A graph interval that
    // starts later would let the alias planner reuse storage while the real plan
    // still reads the previous contents; one that ends earlier would let a
    // transient be destroyed while a later pass still needs it.
    const auto compareLifetimes = [&](const std::vector<const void*>& objects,
                                      const std::unordered_map<const void*, ExpectedLifetime>& expected,
                                      const char* const kind)
    {
        for (const auto& lifetime : summary.resources)
        {
            // Import names are "Tex#<ordinal>[:debugName]" / "Buf#<ordinal>[...]".
            const auto hashPos = lifetime.name.find('#');
            if (hashPos == std::string::npos || hashPos + 1 >= lifetime.name.size())
                continue;
            size_t ordinal = 0u;
            const size_t digitsBegin = hashPos + 1;
            size_t digitsEnd = digitsBegin;
            while (digitsEnd < lifetime.name.size() && lifetime.name[digitsEnd] >= '0' &&
                   lifetime.name[digitsEnd] <= '9')
                ++digitsEnd;
            if (digitsEnd == digitsBegin || digitsEnd > lifetime.name.size())
                continue;
            try
            {
                ordinal = static_cast<size_t>(std::stoul(lifetime.name.substr(digitsBegin, digitsEnd - digitsBegin)));
            }
            catch (...)
            {
                continue;
            }
            if (ordinal >= objects.size())
                continue;
            ++report.comparedResourceCount;
            report.comparedResources.push_back(lifetime);

            const auto found = expected.find(objects[ordinal]);
            if (found == expected.end())
                continue;

            const size_t graphFirst = static_cast<size_t>(lifetime.firstPass);
            const size_t graphLast = static_cast<size_t>(lifetime.lastPass);
            if (graphFirst > found->second.first)
            {
                report.mismatches.push_back({
                    RdgParityMismatch::Kind::LifetimeOrder,
                    lifetime.name,
                    std::string(kind) + " first use is pass " + std::to_string(graphFirst) +
                        " but the legacy plan first touches it at pass " +
                        std::to_string(found->second.first) });
            }
            if (graphLast < found->second.last)
            {
                report.mismatches.push_back({
                    RdgParityMismatch::Kind::LifetimeOrder,
                    lifetime.name,
                    std::string(kind) + " last use is pass " + std::to_string(graphLast) +
                        " but the legacy plan still touches it at pass " +
                        std::to_string(found->second.last) });
            }
        }
    };

    compareLifetimes(textureObjectByOrdinal, expectedTextureLifetimes, "Texture");
    compareLifetimes(bufferObjectByOrdinal, expectedBufferLifetimes, "Buffer");

    // The graph knows each resource's lifetime but not its size: the byte demand
    // lives in the descriptor the caller imported. Fill it in here so the alias
    // planner has real numbers instead of a uniform zero, which would make every
    // plan silently empty.
    const auto applyBytes = [&](std::vector<RdgResourceLifetime>& resources,
                                const std::vector<size_t>& bytes,
                                const std::string& prefix)
    {
        for (auto& lifetime : resources)
        {
            // Import names are "<prefix>#<ordinal>[:debugName]".
            if (lifetime.name.rfind(prefix + "#", 0) != 0u)
                continue;
            const auto ordinalBegin = prefix.size() + 1u;
            const auto ordinalEnd = lifetime.name.find_first_of(":[", ordinalBegin);
            const auto ordinalText = lifetime.name.substr(
                ordinalBegin,
                (ordinalEnd == std::string::npos ? lifetime.name.size() : ordinalEnd) - ordinalBegin);
            if (ordinalText.empty())
                continue;
            size_t ordinal = 0u;
            try
            {
                ordinal = static_cast<size_t>(std::stoul(ordinalText));
            }
            catch (...)
            {
                continue;
            }
            if (ordinal < bytes.size())
                lifetime.estimatedBytes = bytes[ordinal];
        }
    };

    auto& mutableResources = summary.resources;
    applyBytes(mutableResources, textureBytesByOrdinal, "Tex");
    applyBytes(mutableResources, bufferBytesByOrdinal, "Buf");

    // Run the alias planner on the graph's own lifetimes so a real frame reports
    // how much memory aliasing could actually save. It is pure interval work on
    // data Compile() already produced, so it costs nothing beyond the scan, and
    // it makes "no aliasing opportunity" visible instead of silent.
    report.aliasPlan = PlanRdgResourceAliases(summary, {});

    return report;
}

namespace
{
/**
 * Process-wide parity state.
 *
 * Sampling every frame would be pure overhead in shipping, so the probe is
 * opt-in: installing an observer, forcing it on, or setting
 * NLS_RDG_PARITY_REPORT=1 enables the comparison.
 */
struct RdgParityState
{
    RdgParityObserver observer;
    bool forced = false;
    bool envChecked = false;
    bool envEnabled = false;
};

bool EnvRequestsParity()
{
    const char* value = std::getenv("NLS_RDG_PARITY_REPORT");
    return value != nullptr && std::string_view(value) != "0";
}

RdgParityState& ParityState()
{
    static RdgParityState state;
    if (!state.envChecked)
    {
        state.envChecked = true;
        state.envEnabled = EnvRequestsParity();
    }
    return state;
}
}

RdgParityObserver SetRdgParityObserver(RdgParityObserver observer)
{
    auto& state = ParityState();
    auto previous = std::move(state.observer);
    state.observer = std::move(observer);
    return previous;
}

void SetRdgParityForced(const bool enabled)
{
    ParityState().forced = enabled;
}

bool RdgParityEnabled()
{
    const auto& state = ParityState();
    return state.forced || state.envEnabled || static_cast<bool>(state.observer);
}

void ReportRdgParityForPackage(const NLS::Render::RenderScenePackage& package)
{
    if (!RdgParityEnabled())
        return;

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    auto& state = ParityState();
    if (state.observer)
        state.observer(report);

    // With only the environment switch set, the report has no consumer. Log it
    // once per pass count change so a real DX12 run can be inspected without
    // attaching a debugger or wiring telemetry.
    if (state.envEnabled && !state.observer)
    {
        static uint32_t lastLoggedPassCount = 0u;
        if (report.legacyPassCount != lastLoggedPassCount)
        {
            lastLoggedPassCount = report.legacyPassCount;
            NLS_LOG_INFO("[RDG][Parity] " + report.ToString());
        }
    }
}
namespace
{
    /**
     * Caller-facing report callback and the authoritative switch.
     *
     * Both feed the single plan-shaped provider exported from NLS_Render: the
     * provider re-derives the executable set, reports it, and only lets the
     * caller *apply* it when authoritative mode is on.
     */
    RdgMigrationReport& MigrationReportSlot()
    {
        static RdgMigrationReport slot;
        return slot;
    }

    bool& AuthoritativeExecutionFlag()
    {
        static bool authoritative = false;
        return authoritative;
    }
}

/**
 * Provider storage exported from NLS_Render.
 *
 * `ApplyThreadedRenderSceneExecutionPlan` is an inline template compiled into
 * every includer; a function-local static there would give each DLL its own
 * copy, so the installation would fail to affect the runtime's own compiles.
 * Routing it through one DLL-owned symbol makes the seam actually global.
 */
RdgExecutionSelectionProvider& RdgExecutionSelectionProviderSlot()
{
    static RdgExecutionSelectionProvider provider;
    return provider;
}

/**
 * Rejection reporting storage, also owned by NLS_Render.
 *
 * `ApplyThreadedRenderSceneExecutionPlan` reads these from inline code, so they
 * must be single definitions rather than function-local statics.
 */
RdgExecutionSelectionRejection& RdgExecutionSelectionRejectionSlot()
{
    static RdgExecutionSelectionRejection rejection = [](const std::string& reason)
    {
        NLS_LOG_WARNING("[RDG][Selection] degraded to the legacy plan: " + reason);
    };
    return rejection;
}

uint64_t& RdgExecutionSelectionRejectionCount()
{
    static uint64_t count = 0u;
    return count;
}

namespace
{
    /** Most recent rejection reason, so the statistics panel can show why. */
    std::string& LastRejectionReasonSlot()
    {
        static std::string reason;
        return reason;
    }
}

void RecordRdgSelectionRejection(const std::string& reason)
{
    LastRejectionReasonSlot() = reason;
}
namespace
{
    /** Pass counts from the last compile that reached the selection chokepoint. */
    uint64_t& SubmittedPassCountSlot()
    {
        static uint64_t count = 0u;
        return count;
    }

    uint64_t& RdgSelectedPassCountSlot()
    {
        static uint64_t count = 0u;
        return count;
    }
}

void RecordRdgSelectionPassCounts(
    const uint64_t submittedPassCount,
    const uint64_t rdgSelectedPassCount)
{
    SubmittedPassCountSlot() = submittedPassCount;
    RdgSelectedPassCountSlot() = rdgSelectedPassCount;
}

RdgSelectionDiagnostics GetRdgSelectionDiagnostics()
{
    RdgSelectionDiagnostics diagnostics;
    diagnostics.authoritative = IsRdgExecutionAuthoritative();
    diagnostics.rejectedSelectionCount = RdgExecutionSelectionRejectionCount();
    diagnostics.lastRejectionReason = LastRejectionReasonSlot();
    diagnostics.submittedPassCount = SubmittedPassCountSlot();
    diagnostics.rdgSelectedPassCount = RdgSelectedPassCountSlot();
    return diagnostics;
}

namespace
{
    /** Installs the trampoline that answers every compile. */
    void RefreshExecutionSelectionProvider()
    {
        if (!MigrationReportSlot())
        {
            RdgExecutionSelectionProviderSlot() = {};
            return;
        }

        RdgExecutionSelectionProviderSlot() =
            [](const NLS::Render::RenderScenePackage& package,
               const ThreadedRenderSceneExecutionPlan& plan)
            {
                (void)plan;
                RdgExecutionSelection selection;
                const auto report = CompareRdgAgainstLegacyPassPlan(package);

                // Report only with a real result. An empty plan produces a
                // "not compared" report, which is a legitimate frame rather than
                // a divergence and must not reach the diagnostic sink.
                if (report.compared && MigrationReportSlot())
                    MigrationReportSlot()(report);

                // A parity mismatch means the two derivations disagree, so the
                // surviving set cannot be trusted as the executable set. An
                // empty plan is a legitimate frame (debug-only or preview
                // renderers), so only a compared-and-divergent plan counts.
                if (report.compared && !report.IsClean())
                {
                    selection.diagnostic = report.ToString();
                    return selection;
                }

                selection.authoritative = AuthoritativeExecutionFlag();
                selection.executedPassNames.assign(report.legacyPassNames.begin(), report.legacyPassNames.end());
                return selection;
            };
    }
}

RdgMigrationReport SetRdgExecutionMigrationObserver(RdgMigrationReport observer)
{
    auto previous = std::move(MigrationReportSlot());
    MigrationReportSlot() = std::move(observer);
    RefreshExecutionSelectionProvider();
    return previous;
}

void SetRdgExecutionAuthoritative(const bool enabled)
{
    AuthoritativeExecutionFlag() = enabled;
    // Reinstall either way: enabling needs a provider to answer the seam, and
    // disabling must leave the legacy plan in sole control.
    RefreshExecutionSelectionProvider();
}

bool IsRdgExecutionAuthoritative()
{
    return static_cast<bool>(RdgExecutionSelectionProviderSlot()) &&
        AuthoritativeExecutionFlag();
}

void ApplyRdgExecutionAuthoritativeFromEnvironment()
{
    // RDG owns the executable pass set by default. `NLS_RDG_EXECUTION_AUTHORITATIVE=0`
    // opts a run back out to the legacy plan (useful for isolating a regression),
    // matching the `NLS_RDG_PARITY_REPORT` convention already used elsewhere.
    if (const char* value = std::getenv("NLS_RDG_EXECUTION_AUTHORITATIVE");
        value != nullptr && std::string_view(value) == "0")
    {
        return;
    }

    // A selection that disagrees with the legacy plan degrades to the legacy plan
    // instead of failing the frame, so this observer is a diagnostic, not a gate.
    if (!MigrationReportSlot())
        MigrationReportSlot() = [](const RdgParityReport& report)
        {
            // An empty plan is a legitimate frame (a preview or debug-only
            // renderer submits nothing). Only a compared-and-divergent plan is
            // worth warning about.
            if (report.compared && !report.IsClean())
                NLS_LOG_WARNING("[RDG][Selection] " + report.ToString());
        };
    SetRdgExecutionAuthoritative(true);
    NLS_LOG_INFO("[RDG][Selection] RDG selects the executable pass set "
                 "(set NLS_RDG_EXECUTION_AUTHORITATIVE=0 to opt out)");
}
} // namespace NLS::Render
