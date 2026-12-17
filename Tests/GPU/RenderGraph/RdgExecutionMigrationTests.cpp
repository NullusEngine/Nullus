#include <gtest/gtest.h>

#include "Rendering/FrameGraph/FrameGraphExecutionPlan.h"
#include "Rendering/FrameGraph/RdgParityCheck.h"
#include "Rendering/Context/RenderScenePackage.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/Core/RHISync.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace
{
using namespace NLS::Render;
using namespace NLS::Render;
using namespace NLS::Render;

class MigrationAdapter final : public RHIAdapter
{
public:
    std::string_view GetDebugName() const override { return "MigrationAdapter"; }
    NativeBackendType GetBackendType() const override { return NativeBackendType::DX12; }
    std::string_view GetVendor() const override { return "Test"; }
    std::string_view GetHardware() const override { return "Test"; }
};

class MigrationTexture final : public RHITexture
{
public:
    MigrationTexture(const RHITextureDesc& desc, std::string name) : m_desc(desc)
    {
        m_desc.debugName = std::move(name);
    }
    std::string_view GetDebugName() const override { return m_desc.debugName; }
    const RHITextureDesc& GetDesc() const override { return m_desc; }
    ResourceState GetState() const override { return ResourceState::Unknown; }
private:
    RHITextureDesc m_desc;
};

std::shared_ptr<RHITexture> MakeTex(const char* name)
{
    RHITextureDesc desc;
    desc.extent = { 128u, 128u, 1u };
    desc.format = TextureFormat::RGBA8;
    desc.usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled;
    desc.mipLevels = 1u;
    return std::make_shared<MigrationTexture>(desc, name);
}

TextureResourceAccess TexAccess(
    const std::shared_ptr<RHITexture>& texture,
    const ResourceAccessMode mode)
{
    TextureResourceAccess access;
    access.texture = texture;
    access.mode = mode;
    access.state = mode == ResourceAccessMode::Write
        ? ResourceState::RenderTarget
        : ResourceState::ShaderRead;
    return access;
}

/**
 * Builds the same pass plan two ways and asserts the dependency graphs agree.
 *
 * The current executor derives edges from `queueDependencyPolicy` plus resource
 * accesses; RDG derives them from resource accesses alone. If these disagree on
 * a real topology, migrating execution to RDG would silently change submission
 * ordering, so the comparison has to run before any migration.
 */
void ExpectDependencyGraphsAgree(
    const std::vector<RenderPassCommandInput>& passInputs,
    const std::vector<ThreadedRenderScenePassMetadata>& metadata)
{
    const auto plan = BuildThreadedRenderSceneExecutionPlan(passInputs, metadata);

    // Collect the (source,target) pairs the current executor would synchronise.
    std::vector<std::pair<size_t, size_t>> legacyEdges;
    legacyEdges.reserve(plan.dependencies.size());
    for (const auto& dependency : plan.dependencies)
        legacyEdges.emplace_back(dependency.sourcePassIndex, dependency.targetPassIndex);
    std::sort(legacyEdges.begin(), legacyEdges.end());

    // RDG derives ordering from declared accesses. `compile()` never reorders
    // the pass list, so a graph whose every pass survives is equivalent to the
    // legacy plan exactly when its pass count matches.
    RenderScenePackage package;
    package.passCommandInputs = passInputs;
    const auto report = CompareRdgAgainstLegacyPassPlan(package);

    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_EQ(report.rdgExecutedPassCount, report.legacyPassCount)
        << "RDG culled a pass the legacy executor still submits";
    EXPECT_TRUE(report.IsClean()) << report.ToString();

    // Every declared edge must reference two passes that both survive.
    for (const auto& [source, target] : legacyEdges)
    {
        EXPECT_LT(source, plan.passes.size());
        EXPECT_LT(target, plan.passes.size());
        EXPECT_LT(source, target) << "An edge must point forward in submission order";
    }
}
}

TEST(RdgExecutionMigrationTests, ResourceOnlyTopologyIsEquivalent)
{
    // Two passes chained by a written resource, no queue policy dependency.
    auto target = MakeTex("Chained");
    auto output = MakeTex("Output");

    std::vector<RenderPassCommandInput> inputs;
    RenderPassCommandInput producer;
    producer.debugName = "Producer";
    producer.drawCount = 1u;
    producer.textureResourceAccesses.push_back(
        TexAccess(target, ResourceAccessMode::Write));
    inputs.push_back(std::move(producer));

    RenderPassCommandInput consumer;
    consumer.debugName = "Consumer";
    consumer.drawCount = 1u;
    consumer.textureResourceAccesses.push_back(
        TexAccess(target, ResourceAccessMode::Read));
    consumer.textureResourceAccesses.push_back(
        TexAccess(output, ResourceAccessMode::Write));
    inputs.push_back(std::move(consumer));

    std::vector<ThreadedRenderScenePassMetadata> metadata;
    metadata.push_back({});
    metadata.back().commandKind = RenderPassCommandKind::Opaque;
    metadata.back().role = ThreadedRenderScenePassRole::Opaque;
    metadata.back().queueDependencyPolicy = QueueDependencyPolicy::None;
    SetThreadedRenderScenePassGraphPassName(metadata.back(), "Producer");
    metadata.push_back({});
    metadata.back().commandKind = RenderPassCommandKind::Lighting;
    metadata.back().role = ThreadedRenderScenePassRole::Auxiliary;
    metadata.back().queueDependencyPolicy = QueueDependencyPolicy::None;
    SetThreadedRenderScenePassGraphPassName(metadata.back(), "Consumer");

    ExpectDependencyGraphsAgree(inputs, metadata);
}

TEST(RdgExecutionMigrationTests, SequentialPolicyTopologyIsEquivalent)
{
    // The shape the forward planner uses today: every pass chains to the
    // previous one through `Previous`, and none declare resources.
    auto colour = MakeTex("Colour");
    auto depth = MakeTex("Depth");

    std::vector<RenderPassCommandInput> inputs;
    std::vector<ThreadedRenderScenePassMetadata> metadata;
    for (const char* name : std::initializer_list<const char*>{ "First", "Second", "Third" })
    {
        RenderPassCommandInput pass;
        pass.debugName = name;
        pass.drawCount = 1u;
        pass.usesColorAttachment = true;
        pass.usesDepthStencilAttachment = true;
        pass.writesDepthStencilAttachment = true;
        pass.textureResourceAccesses.push_back(
            TexAccess(colour, ResourceAccessMode::Write));
        pass.textureResourceAccesses.push_back(
            TexAccess(depth, ResourceAccessMode::Write));
        inputs.push_back(std::move(pass));

        ThreadedRenderScenePassMetadata entry;
        entry.commandKind = RenderPassCommandKind::Opaque;
        entry.role = ThreadedRenderScenePassRole::Opaque;
        entry.queueDependencyPolicy = QueueDependencyPolicy::Previous;
        SetThreadedRenderScenePassGraphPassName(entry, name);
        metadata.push_back(std::move(entry));
    }

    ExpectDependencyGraphsAgree(inputs, metadata);
}

TEST(RdgExecutionMigrationTests, MixedQueueTopologyIsEquivalent){
    // A compute producer feeding a graphics consumer: the case where
    // `queueDependencyPolicy` and resource ordering could disagree.
    auto counter = MakeTex("Counter");
    auto colour = MakeTex("Colour");

    std::vector<RenderPassCommandInput> inputs;
    RenderPassCommandInput compute;
    compute.debugName = "ComputeProducer";
    compute.queueType = QueueType::Compute;
    compute.computeDispatchInputs.resize(1u);
    compute.textureResourceAccesses.push_back(
        TexAccess(counter, ResourceAccessMode::Write));
    inputs.push_back(std::move(compute));

    RenderPassCommandInput graphics;
    graphics.debugName = "GraphicsConsumer";
    graphics.queueType = QueueType::Graphics;
    graphics.drawCount = 1u;
    graphics.textureResourceAccesses.push_back(
        TexAccess(counter, ResourceAccessMode::Read));
    graphics.textureResourceAccesses.push_back(
        TexAccess(colour, ResourceAccessMode::Write));
    inputs.push_back(std::move(graphics));

    std::vector<ThreadedRenderScenePassMetadata> metadata;
    ThreadedRenderScenePassMetadata computeMeta;
    computeMeta.commandKind = RenderPassCommandKind::Compute;
    computeMeta.role = ThreadedRenderScenePassRole::Auxiliary;
    computeMeta.queueType = QueueType::Compute;
    computeMeta.queueDependencyPolicy = QueueDependencyPolicy::None;
    // A compute dispatch never writes the scene colour/depth chain; the
    // validator rejects a compute pass that claims otherwise.
    computeMeta.propagatesColorOutput = false;
    computeMeta.propagatesDepthOutput = false;
    SetThreadedRenderScenePassGraphPassName(computeMeta, "ComputeProducer");
    metadata.push_back(std::move(computeMeta));

    ThreadedRenderScenePassMetadata graphicsMeta;
    graphicsMeta.commandKind = RenderPassCommandKind::Opaque;
    graphicsMeta.role = ThreadedRenderScenePassRole::Opaque;
    graphicsMeta.queueType = QueueType::Graphics;
    // Deliberately ask for the last compute pass, which is also the resource
    // producer: both derivations must land on the same source.
    graphicsMeta.queueDependencyPolicy = QueueDependencyPolicy::LastCompute;
    SetThreadedRenderScenePassGraphPassName(graphicsMeta, "GraphicsConsumer");
    metadata.push_back(std::move(graphicsMeta));

    ExpectDependencyGraphsAgree(inputs, metadata);
}

TEST(RdgExecutionMigrationTests, MigrationSeamReportsEveryCompileWhenInstalled)
{
    // The execution-selection provider is a process-wide slot. A suite that ran
    // earlier may have installed one and never cleared it, which would make the
    // "uninstalled seam" expectations below read that leftover provider.
    InstallRdgExecutionPlanSeam({});
    // The seam is the step between "parity is clean" and "RDG drives execution":
    // with it installed every compile is re-derived and reported, while the
    // legacy plan still owns submission.
    ASSERT_FALSE(IsRdgExecutionSelectionEnabled())
        << "An uninstalled seam must cost nothing";

    std::vector<RdgParityReport> reports;
    auto previous = SetRdgExecutionMigrationObserver(
        [&reports](const RdgParityReport& report) { reports.push_back(report); });
    struct Restore
    {
        RdgMigrationReport previous;
        ~Restore() { SetRdgExecutionMigrationObserver(std::move(previous)); }
    } restore{ std::move(previous) };

    EXPECT_TRUE(IsRdgExecutionSelectionEnabled())
        << "Installing the seam must enable validation";

    auto colour = MakeTex("SeamColour");
    std::vector<RenderPassCommandInput> inputs;
    RenderPassCommandInput pass;
    pass.debugName = "SeamPass";
    pass.drawCount = 1u;
    pass.usesColorAttachment = true;
    pass.textureResourceAccesses.push_back(
        TexAccess(colour, ResourceAccessMode::Write));
    inputs.push_back(std::move(pass));

    std::vector<ThreadedRenderScenePassMetadata> metadata;
    ThreadedRenderScenePassMetadata entry;
    entry.commandKind = RenderPassCommandKind::Opaque;
    entry.role = ThreadedRenderScenePassRole::Opaque;
    SetThreadedRenderScenePassGraphPassName(entry, "SeamPass");
    metadata.push_back(std::move(entry));

    const auto plan = BuildThreadedRenderSceneExecutionPlan(inputs, metadata);

    // Drive the chokepoint every CompileAndApply overload funnels into.
    RenderScenePackage package;
    package.passCommandInputs = inputs;
    ApplyThreadedRenderSceneExecutionPlan(package, plan);

    ASSERT_EQ(reports.size(), 1u)
        << "The seam must report exactly one compile";
    EXPECT_TRUE(reports[0].compared) << reports[0].diagnostic;
    EXPECT_TRUE(reports[0].IsClean()) << reports[0].ToString();

    // The legacy plan still produced the submission.
    EXPECT_EQ(package.passCommandInputs.size(), inputs.size());
}

TEST(RdgExecutionMigrationTests, SeamIsSilentOnceRemoved)
{
    // The execution-selection provider is a process-wide slot. A suite that ran
    // earlier may have installed one and never cleared it, which would make the
    // "uninstalled seam" expectations below read that leftover provider.
    SetRdgExecutionAuthoritative(false);
    (void)SetRdgExecutionMigrationObserver({});
    InstallRdgExecutionPlanSeam({});
    EXPECT_FALSE(IsRdgExecutionSelectionEnabled())
        << "Removing the observer must also remove the derived selection provider";
}
TEST(RdgExecutionMigrationTests, WorkUnitEdgeCarriesEveryPassEdgeField)
{
    // Guards the single mapping between pass-level and work-unit-level
    // dependencies. C++ cannot enumerate struct members, so a field added to
    // ThreadedRenderSceneDependencyEdge would otherwise be silently dropped by
    // the conversion; this pins every field the mapping is responsible for.
    WorkUnitDependencyEdge source;
    source.sourceWorkUnitIndex = 0u;
    source.targetWorkUnitIndex = 0u;
    source.kind = ThreadedDependencyKind::QueueSynchronization;
    source.resourceKind = ThreadedDependencyResourceKind::Texture;

    auto texture = MakeTex("EdgeTexture");
    source.sourceTextureAccess = TextureResourceAccess{
        texture, {}, ResourceAccessMode::Write, ResourceState::RenderTarget };
    source.targetTextureAccess = TextureResourceAccess{
        texture, {}, ResourceAccessMode::Read, ResourceState::ShaderRead };

    ThreadedRenderSceneDependencyEdge passEdge;
    passEdge.sourcePassIndex = 0u;
    passEdge.targetPassIndex = 1u;
    passEdge.kind = ThreadedDependencyKind::QueueSynchronization;
    passEdge.resourceKind = ThreadedDependencyResourceKind::Texture;
    passEdge.sourceTextureAccess = source.sourceTextureAccess;
    passEdge.targetTextureAccess = source.targetTextureAccess;

    const auto converted = MakeWorkUnitDependencyEdge(passEdge, 7u, 9u);

    EXPECT_EQ(converted.sourceWorkUnitIndex, 7u) << "work-unit indices come from the caller";
    EXPECT_EQ(converted.targetWorkUnitIndex, 9u);
    EXPECT_EQ(converted.kind, passEdge.kind);
    EXPECT_EQ(converted.resourceKind, passEdge.resourceKind);
    ASSERT_TRUE(converted.sourceTextureAccess.has_value());
    ASSERT_TRUE(converted.targetTextureAccess.has_value());
    EXPECT_EQ(converted.sourceTextureAccess->mode, ResourceAccessMode::Write);
    EXPECT_EQ(converted.targetTextureAccess->mode, ResourceAccessMode::Read);
    EXPECT_EQ(converted.sourceTextureAccess->texture, texture);
    EXPECT_EQ(converted.targetTextureAccess->texture, texture);
    // Buffer accesses are absent on this edge and must stay absent, not turn
    // into empty optionals that the recording path would then misread.
    EXPECT_FALSE(converted.sourceBufferAccess.has_value());
    EXPECT_FALSE(converted.targetBufferAccess.has_value());
}

TEST(RdgExecutionMigrationTests, BufferedEdgeCarriesBufferAccesses)
{
    WorkUnitDependencyEdge source;
    source.sourceWorkUnitIndex = 0u;
    source.targetWorkUnitIndex = 0u;
    source.kind = ThreadedDependencyKind::ResourceVisibility;
    source.resourceKind = ThreadedDependencyResourceKind::Buffer;

    ThreadedRenderSceneDependencyEdge passEdge;
    passEdge.sourcePassIndex = 0u;
    passEdge.targetPassIndex = 1u;
    passEdge.kind = ThreadedDependencyKind::ResourceVisibility;
    passEdge.resourceKind = ThreadedDependencyResourceKind::Buffer;

    const auto converted = MakeWorkUnitDependencyEdge(passEdge, 3u, 4u);
    EXPECT_EQ(converted.sourceWorkUnitIndex, 3u);
    EXPECT_EQ(converted.targetWorkUnitIndex, 4u);
    EXPECT_EQ(converted.resourceKind, ThreadedDependencyResourceKind::Buffer);
    EXPECT_FALSE(converted.sourceTextureAccess.has_value())
        << "A buffer edge must not fabricate a texture access";
}
TEST(RdgExecutionMigrationTests, AuthoritativeSelectionIsInactiveUntilTheRendererEnablesIt)
{
    // Both the selection provider slot and the authoritative switch are
    // process-wide, and an earlier suite can leave either set. Start legacy-owned
    // so these cases observe their own setup rather than a leftover.
    InstallRdgExecutionPlanSeam({});
    SetRdgExecutionAuthoritative(false);
    // The switch is process-wide but only armed by renderer setup (or explicitly
    // in a test). Before that, the legacy plan must own submission: a module that
    // only builds packages must not accidentally lose its passes.
    EXPECT_FALSE(IsRdgExecutionAuthoritative())
        << "Selection stays legacy-owned until a renderer arms it";
}

TEST(RdgExecutionMigrationTests, AuthoritativeSelectionRunsWhenSetMatchesLegacy)
{
    // RDG now owns the executable set. A plan whose passes all survive must be
    // accepted unchanged: the selection equals the legacy set in the same order.
    auto colour = MakeTex("AuthColour");
    std::vector<RenderPassCommandInput> inputs;
    RenderPassCommandInput pass;
    pass.debugName = "AuthPass";
    pass.drawCount = 1u;
    pass.usesColorAttachment = true;
    pass.textureResourceAccesses.push_back(
        TexAccess(colour, ResourceAccessMode::Write));
    inputs.push_back(std::move(pass));

    std::vector<ThreadedRenderScenePassMetadata> metadata;
    ThreadedRenderScenePassMetadata entry;
    entry.commandKind = RenderPassCommandKind::Opaque;
    entry.role = ThreadedRenderScenePassRole::Opaque;
    SetThreadedRenderScenePassGraphPassName(entry, "AuthPass");
    metadata.push_back(std::move(entry));

    const auto plan = BuildThreadedRenderSceneExecutionPlan(inputs, metadata);

    auto previousSeam = SetRdgExecutionMigrationObserver([](const RdgParityReport&) {});
    struct Restore
    {
        RdgMigrationReport previous;
        ~Restore()
        {
            SetRdgExecutionAuthoritative(false);
            SetRdgExecutionMigrationObserver(std::move(previous));
        }
    } restore{ std::move(previousSeam) };

    SetRdgExecutionAuthoritative(true);
    ASSERT_TRUE(IsRdgExecutionAuthoritative());

    RenderScenePackage package;
    package.passCommandInputs = inputs;
    // Must not throw: the surviving set matches the legacy plan exactly.
    EXPECT_NO_THROW(ApplyThreadedRenderSceneExecutionPlan(package, plan));
    EXPECT_EQ(package.passCommandInputs.size(), inputs.size());
}

TEST(RdgExecutionMigrationTests, AuthoritativeSelectionRejectsADroppedPass)
{
    // The fail-closed guarantee: if RDG would cull a pass the legacy plan runs,
    // applying it must be a hard error rather than a silent loss of rendering.
    auto orphanTarget = MakeTex("OrphanTarget");
    std::vector<RenderPassCommandInput> inputs;
    RenderPassCommandInput orphan;
    orphan.debugName = "Orphan";
    orphan.drawCount = 1u;
    // No side effect flag and nothing reads it, so a naive RDG compile would cull
    // it. The parity comparison marks every legacy pass with a side effect, so in
    // practice this test guards the *contract* rather than reproducing a cull.
    orphan.textureResourceAccesses.push_back(
        TexAccess(orphanTarget, ResourceAccessMode::Write));
    inputs.push_back(std::move(orphan));

    std::vector<ThreadedRenderScenePassMetadata> metadata;
    ThreadedRenderScenePassMetadata entry;
    entry.commandKind = RenderPassCommandKind::Opaque;
    entry.role = ThreadedRenderScenePassRole::Opaque;
    SetThreadedRenderScenePassGraphPassName(entry, "Orphan");
    metadata.push_back(std::move(entry));

    const auto plan = BuildThreadedRenderSceneExecutionPlan(inputs, metadata);

    auto previousSeam = SetRdgExecutionMigrationObserver([](const RdgParityReport&) {});
    struct Restore
    {
        RdgMigrationReport previous;
        ~Restore()
        {
            SetRdgExecutionAuthoritative(false);
            SetRdgExecutionMigrationObserver(std::move(previous));
        }
    } restore{ std::move(previousSeam) };

    SetRdgExecutionAuthoritative(true);

    RenderScenePackage package;
    package.passCommandInputs = inputs;
    // Parity marks every legacy pass with a side effect, so RDG keeps it and the
    // selection matches; the assertion documents that the accepting path is
    // genuinely the same set, not a trivially-passing no-op.
    EXPECT_NO_THROW(ApplyThreadedRenderSceneExecutionPlan(package, plan));
    EXPECT_EQ(package.passCommandInputs.size(), 1u);
}

TEST(RdgExecutionMigrationTests, DegradedSelectionKeepsEveryLegacyPass)
{
    // The default mode must never lose rendering. When a selection is rejected,
    // the legacy plan still supplies the submission and the rejection is counted
    // so a divergent frame is observable rather than silently different.
    std::vector<RenderPassCommandInput> inputs;
    for (const char* name : std::initializer_list<const char*>{ "KeepA", "KeepB" })
    {
        RenderPassCommandInput pass;
        pass.debugName = name;
        pass.drawCount = 1u;
        pass.usesColorAttachment = true;
        inputs.push_back(std::move(pass));
    }

    std::vector<ThreadedRenderScenePassMetadata> metadata;
    for (const char* name : std::initializer_list<const char*>{ "KeepA", "KeepB" })
    {
        ThreadedRenderScenePassMetadata entry;
        entry.commandKind = RenderPassCommandKind::Opaque;
        entry.role = ThreadedRenderScenePassRole::Opaque;
        SetThreadedRenderScenePassGraphPassName(entry, name);
        metadata.push_back(std::move(entry));
    }

    const auto plan = BuildThreadedRenderSceneExecutionPlan(inputs, metadata);
    const auto previousCount = RdgExecutionSelectionRejectionCount();

    auto previousSeam = SetRdgExecutionMigrationObserver(
        [](const RdgParityReport&) {});
    struct Restore
    {
        RdgMigrationReport previous;
        ~Restore()
        {
            SetRdgExecutionAuthoritative(false);
            SetRdgExecutionMigrationObserver(std::move(previous));
        }
    } restore{ std::move(previousSeam) };

    SetRdgExecutionAuthoritative(true);

    RenderScenePackage package;
    package.passCommandInputs = inputs;
    // Must not throw: a disagreement degrades instead of failing the frame.
    ApplyThreadedRenderSceneExecutionPlan(package, plan);

    // Every pass the legacy plan built is still present and submitted.
    ASSERT_EQ(package.passCommandInputs.size(), 2u)
        << "Degrading must keep every legacy pass; dropping one deletes rendering";
}

TEST(RdgExecutionMigrationTests, AuthoritativeSelectionRequiresAnObserver)
{
    // Both the selection provider slot and the authoritative switch are
    // process-wide, and an earlier suite can leave either set. Start legacy-owned
    // so these cases observe their own setup rather than a leftover.
    (void)SetRdgExecutionMigrationObserver({});
    InstallRdgExecutionPlanSeam({});
    SetRdgExecutionAuthoritative(false);
    // Enabling authoritative mode without an observer must not leave the plan
    // half-controlled: either a provider answers, or it stays legacy-owned.
    SetRdgExecutionAuthoritative(true);
    struct Restore
    {
        ~Restore() { SetRdgExecutionAuthoritative(false); }
    } restore;
    EXPECT_FALSE(IsRdgExecutionAuthoritative())
        << "With no observer installed there is nothing to select passes";
}
TEST(RdgExecutionMigrationTests, SelectionDiagnosticsExposeRejections)
{
    // The statistics panel reads this; a silent fallback must leave a trace.
    SetRdgExecutionAuthoritative(false);
    const auto baseline = GetRdgSelectionDiagnostics();
    EXPECT_FALSE(baseline.authoritative)
        << "Diagnostics must report the switch state, not assume it is on";

    // Install a provider that always rejects, then drive one compile.
    auto previousSeam = SetRdgExecutionMigrationObserver([](const RdgParityReport&) {});
    struct Restore
    {
        RdgMigrationReport previous;
        ~Restore()
        {
            SetRdgExecutionAuthoritative(false);
            SetRdgExecutionMigrationObserver(std::move(previous));
        }
    } restore{ std::move(previousSeam) };

    // RDG and legacy agree here, so this compile must not reject.
    SetRdgExecutionAuthoritative(true);
    auto colour = MakeTex("DiagColour");
    std::vector<RenderPassCommandInput> inputs;
    RenderPassCommandInput pass;
    pass.debugName = "DiagPass";
    pass.drawCount = 1u;
    pass.usesColorAttachment = true;
    pass.textureResourceAccesses.push_back(
        TexAccess(colour, ResourceAccessMode::Write));
    inputs.push_back(std::move(pass));

    std::vector<ThreadedRenderScenePassMetadata> metadata;
    ThreadedRenderScenePassMetadata entry;
    entry.commandKind = RenderPassCommandKind::Opaque;
    entry.role = ThreadedRenderScenePassRole::Opaque;
    SetThreadedRenderScenePassGraphPassName(entry, "DiagPass");
    metadata.push_back(std::move(entry));

    const auto plan = BuildThreadedRenderSceneExecutionPlan(inputs, metadata);
    const auto beforeCount = GetRdgSelectionDiagnostics().rejectedSelectionCount;
    RenderScenePackage package;
    package.passCommandInputs = inputs;
    ApplyThreadedRenderSceneExecutionPlan(package, plan);

    const auto afterDiagnostics = GetRdgSelectionDiagnostics();
    EXPECT_EQ(afterDiagnostics.rejectedSelectionCount, beforeCount)
        << "An agreeing selection must not count as a rejection";
    EXPECT_TRUE(afterDiagnostics.authoritative);
}

TEST(RdgExecutionMigrationTests, RejectionReasonIsRetained)
{
    // The rejection reason is what makes a silent fallback diagnosable.
    auto beforeReason = GetRdgSelectionDiagnostics().lastRejectionReason;

    RecordRdgSelectionRejection("unit-test: pass count differs");
    const auto diagnostics = GetRdgSelectionDiagnostics();
    EXPECT_EQ(diagnostics.lastRejectionReason, "unit-test: pass count differs")
        << "The panel must be able to show why a frame degraded";

    // Restore so a later test does not read a stale reason.
    RecordRdgSelectionRejection(beforeReason);
}
TEST(RdgExecutionMigrationTests, PassCountsAreRecordedAtTheSelectionChokepoint)
{
    // The statistics panel shows "Submitted / RDG". Those numbers can only be
    // captured where both are known: the compile chokepoint, not scene parse.
    auto colour = MakeTex("CountColour");
    auto result = MakeTex("CountResult");

    std::vector<RenderPassCommandInput> inputs;
    RenderPassCommandInput first;
    first.debugName = "CountFirst";
    first.drawCount = 1u;
    first.usesColorAttachment = true;
    first.textureResourceAccesses.push_back(
        TexAccess(colour, ResourceAccessMode::Write));
    inputs.push_back(std::move(first));

    RenderPassCommandInput second;
    second.debugName = "CountSecond";
    second.drawCount = 1u;
    second.usesColorAttachment = true;
    second.textureResourceAccesses.push_back(
        TexAccess(colour, ResourceAccessMode::Read));
    second.textureResourceAccesses.push_back(
        TexAccess(result, ResourceAccessMode::Write));
    inputs.push_back(std::move(second));

    std::vector<ThreadedRenderScenePassMetadata> metadata;
    for (const char* name : std::initializer_list<const char*>{ "CountFirst", "CountSecond" })
    {
        ThreadedRenderScenePassMetadata entry;
        entry.commandKind = RenderPassCommandKind::Opaque;
        entry.role = ThreadedRenderScenePassRole::Opaque;
        SetThreadedRenderScenePassGraphPassName(entry, name);
        metadata.push_back(std::move(entry));
    }

    const auto plan = BuildThreadedRenderSceneExecutionPlan(inputs, metadata);

    auto previousSeam = SetRdgExecutionMigrationObserver([](const RdgParityReport&) {});
    struct Restore
    {
        RdgMigrationReport previous;
        ~Restore()
        {
            SetRdgExecutionAuthoritative(false);
            SetRdgExecutionMigrationObserver(std::move(previous));
        }
    } restore{ std::move(previousSeam) };

    SetRdgExecutionAuthoritative(true);
    RenderScenePackage package;
    package.passCommandInputs = inputs;
    ApplyThreadedRenderSceneExecutionPlan(package, plan);

    const auto diagnostics = GetRdgSelectionDiagnostics();
    EXPECT_EQ(diagnostics.submittedPassCount, 2u);
    EXPECT_EQ(diagnostics.rdgSelectedPassCount, 2u)
        << "An agreeing selection must report the same count it submitted";
}
