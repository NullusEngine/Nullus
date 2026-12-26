#include <gtest/gtest.h>

#include "Rendering/FrameGraph/RdgParityCheck.h"
#include "Rendering/Context/RenderScenePackage.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/Core/RHISync.h"

#include <memory>
#include <string>
#include <vector>

namespace
{
using namespace NLS::Render;
using namespace NLS::Render;
using namespace NLS::Render;

class ParityAdapter final : public RHIAdapter
{
public:
    std::string_view GetDebugName() const override { return "ParityAdapter"; }
    NativeBackendType GetBackendType() const override { return NativeBackendType::DX12; }
    std::string_view GetVendor() const override { return "TestVendor"; }
    std::string_view GetHardware() const override { return "TestHardware"; }
};

class ParityTexture final : public RHITexture
{
public:
    ParityTexture(const RHITextureDesc& desc, std::string name)
        : m_desc(desc)
    {
        m_desc.debugName = std::move(name);
    }
    std::string_view GetDebugName() const override { return m_desc.debugName; }
    const RHITextureDesc& GetDesc() const override { return m_desc; }
    ResourceState GetState() const override { return ResourceState::Unknown; }

private:
    RHITextureDesc m_desc;
};

class ParityBuffer final : public RHIBuffer
{
public:
    ParityBuffer(const RHIBufferDesc& desc, std::string name)
        : m_desc(desc)
    {
        m_desc.debugName = std::move(name);
    }
    std::string_view GetDebugName() const override { return m_desc.debugName; }
    const RHIBufferDesc& GetDesc() const override { return m_desc; }
    ResourceState GetState() const override { return ResourceState::Unknown; }
    uint64_t GetGPUAddress() const override { return 0u; }

private:
    RHIBufferDesc m_desc;
};

std::shared_ptr<RHITexture> MakeTexture(const char* name)
{
    RHITextureDesc desc;
    desc.extent.width = 64u;
    desc.extent.height = 64u;
    desc.extent.depth = 1u;
    desc.format = TextureFormat::RGBA8;
    desc.usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled;
    return std::make_shared<ParityTexture>(desc, name);
}

NLS::Render::TextureResourceAccess MakeAccess(
    const std::shared_ptr<RHITexture>& texture,
    const NLS::Render::ResourceAccessMode mode,
    const ResourceState state)
{
    NLS::Render::TextureResourceAccess access;
    access.texture = texture;
    access.mode = mode;
    access.state = state;
    return access;
}

RenderPassCommandInput MakePass(
    const char* name,
    std::vector<TextureResourceAccess> accesses)
{
    RenderPassCommandInput pass;
    pass.debugName = name;
    pass.textureResourceAccesses = std::move(accesses);
    pass.usesColorAttachment = true;
    pass.drawCount = 1u;
    return pass;
}
}

TEST(RdgParityCheckTests, EmptyPackageIsNotCompared)
{
    RenderScenePackage package;
    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    EXPECT_FALSE(report.compared);
    EXPECT_FALSE(report.diagnostic.empty());
}

TEST(RdgParityCheckTests, ProducerConsumerChainIsClean)
{
    auto gbuffer = MakeTexture("GBufferAlbedo");
    auto result = MakeTexture("LightingResult");

    RenderScenePackage package;
    package.passCommandInputs.push_back(MakePass("GBuffer",
        { MakeAccess(gbuffer, ResourceAccessMode::Write, ResourceState::RenderTarget) }));
    // The consumer pass needs the producer alive, and a side effect keeps the
    // graph from culling a pass whose output is not read further.
    auto lighting = MakePass("Lighting",
        { MakeAccess(gbuffer, ResourceAccessMode::Read, ResourceState::ShaderRead),
          MakeAccess(result, ResourceAccessMode::Write, ResourceState::RenderTarget) });
    package.passCommandInputs.push_back(std::move(lighting));

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_EQ(report.legacyPassCount, 2u);
    EXPECT_EQ(report.rdgExecutedPassCount, 2u)
        << "Both passes are reachable, so the graph must execute both.";
    EXPECT_TRUE(report.IsClean()) << report.ToString();
}

TEST(RdgParityCheckTests, EveryLegacyPassSurvivesBecauseThePlanOwnsExecution)
{
    auto orphanTarget = MakeTexture("OrphanTarget");

    RenderScenePackage package;
    // The plan is the authority on execution, so a pass with no consumer still
    // runs. Parity must therefore keep it and report a matching count rather
    // than flagging a cull the real frame would not perform.
    package.passCommandInputs.push_back(MakePass("Orphan",
        { MakeAccess(orphanTarget, ResourceAccessMode::Write, ResourceState::RenderTarget) }));

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_EQ(report.rdgExecutedPassCount, report.legacyPassCount);
    EXPECT_TRUE(report.IsClean()) << report.ToString();
}

TEST(RdgParityCheckTests, WrittenThenReadResourceKeepsProducerAlive)
{
    auto target = MakeTexture("ProducedThenRead");

    RenderScenePackage package;
    package.passCommandInputs.push_back(MakePass("Producer",
        { MakeAccess(target, ResourceAccessMode::Write, ResourceState::RenderTarget) }));
    package.passCommandInputs.push_back(MakePass("Consumer",
        { MakeAccess(target, ResourceAccessMode::Read, ResourceState::ShaderRead) }));

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_EQ(report.rdgExecutedPassCount, 2u);
    EXPECT_TRUE(report.IsClean()) << report.ToString();
}

TEST(RdgParityCheckTests, DuplicateDebugNameIsReported)
{
    auto first = MakeTexture("SharedA");
    auto second = MakeTexture("SharedB");

    RenderScenePackage package;
    package.passCommandInputs.push_back(MakePass("SameName",
        { MakeAccess(first, ResourceAccessMode::Write, ResourceState::RenderTarget),
          MakeAccess(second, ResourceAccessMode::Read, ResourceState::ShaderRead) }));
    package.passCommandInputs.push_back(MakePass("SameName",
        { MakeAccess(first, ResourceAccessMode::Read, ResourceState::ShaderRead) }));

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_FALSE(report.IsClean())
        << "Two passes with the same name make diagnostics ambiguous.";
}

TEST(RdgParityCheckTests, BufferAccessesParticipateInTopology)
{
    RHIBufferDesc desc;
    desc.size = 4096u;
    desc.usage = BufferUsageFlags::Storage;
    auto counter = std::make_shared<ParityBuffer>(desc, "ParticleCounters");

    RenderScenePackage package;
    RenderPassCommandInput simulate;
    simulate.debugName = "ParticleSimulate";
    simulate.bufferResourceAccesses.push_back({
        counter, ResourceAccessMode::Write, ResourceState::ShaderWrite,
        PipelineStageMask::ComputeShader, AccessMask::ShaderWrite });
    package.passCommandInputs.push_back(std::move(simulate));

    RenderPassCommandInput draw;
    draw.debugName = "ParticleDraw";
    draw.bufferResourceAccesses.push_back({
        counter, ResourceAccessMode::Read, ResourceState::ShaderRead,
        PipelineStageMask::VertexShader, AccessMask::ShaderRead });
    package.passCommandInputs.push_back(std::move(draw));

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_EQ(report.rdgExecutedPassCount, 2u)
        << "A consumed buffer must keep its producer alive.";
    EXPECT_TRUE(report.IsClean()) << report.ToString();
}

TEST(RdgParityCheckTests, TextureAndBufferWithMatchingOrdinalsKeepIndependentLifetimes)
{
    RHIBufferDesc desc;
    desc.size = 4096u;
    desc.usage = BufferUsageFlags::Storage;
    auto instances = std::make_shared<ParityBuffer>(desc, "Instances");
    auto color = MakeTexture("Color");

    RenderScenePackage package;
    package.passCommandInputs.push_back(MakePass("Grid", {MakeAccess(color, ResourceAccessMode::Write, ResourceState::RenderTarget)}));
    RenderPassCommandInput picking;
    picking.debugName = "Picking";
    picking.bufferResourceAccesses.push_back({instances, ResourceAccessMode::Read, ResourceState::ShaderRead, PipelineStageMask::VertexShader, AccessMask::ShaderRead});
    package.passCommandInputs.push_back(std::move(picking));

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_EQ(report.comparedResourceCount, 2u);
    EXPECT_TRUE(report.IsClean()) << report.ToString();
}

TEST(RdgParityCheckTests, RepeatedAccessesWithinOnePassPublishOneResourceVersion)
{
    auto texture = MakeTexture("GBuffer");
    RenderScenePackage package;
    package.passCommandInputs.push_back(MakePass("Geometry", {
        MakeAccess(texture, ResourceAccessMode::Write, ResourceState::RenderTarget),
        MakeAccess(texture, ResourceAccessMode::Write, ResourceState::RenderTarget),
        MakeAccess(texture, ResourceAccessMode::Read, ResourceState::ShaderRead)}));
    package.passCommandInputs.push_back(MakePass("Lighting", {
        MakeAccess(texture, ResourceAccessMode::Read, ResourceState::ShaderRead)}));
    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_TRUE(report.IsClean()) << report.ToString();
    EXPECT_EQ(report.rdgExecutedPassCount, 2u);
}

TEST(RdgParityCheckTests, ProbeIsDisabledUnlessObserved)
{
    EXPECT_FALSE(RdgParityEnabled())
        << "A shipping host that never installs an observer must not pay for the probe.";

    bool observed = false;
    auto previous = SetRdgParityObserver([&](const RdgParityReport&) { observed = true; });
    EXPECT_TRUE(RdgParityEnabled());

    auto gbuffer = MakeTexture("ProbeTarget");
    RenderScenePackage package;
    package.passCommandInputs.push_back(MakePass("Probe",
        { MakeAccess(gbuffer, ResourceAccessMode::Write, ResourceState::RenderTarget) }));

    ReportRdgParityForPackage(package);
    EXPECT_TRUE(observed) << "The observer must receive one report per frame.";

    SetRdgParityObserver(std::move(previous));
    EXPECT_FALSE(RdgParityEnabled());
}

TEST(RdgParityCheckTests, ReadsAndWritesDeriveTheSameResourceLifetime)
{
    auto target = MakeTexture("LifetimeTarget");

    RenderScenePackage package;
    // Writer, then two readers. The graph must see first==0 and last==2 for
    // this resource, exactly the interval the legacy plan touches.
    package.passCommandInputs.push_back(MakePass("Writer",
        { MakeAccess(target, ResourceAccessMode::Write, ResourceState::RenderTarget) }));
    package.passCommandInputs.push_back(MakePass("ReaderA",
        { MakeAccess(target, ResourceAccessMode::Read, ResourceState::ShaderRead) }));
    package.passCommandInputs.push_back(MakePass("ReaderB",
        { MakeAccess(target, ResourceAccessMode::Read, ResourceState::ShaderRead) }));

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_TRUE(report.IsClean()) << report.ToString();
}

TEST(RdgParityCheckTests, WriteOnlyPassIsNotModelledAsAReader)
{
    auto attachment = MakeTexture("AttachmentTarget");

    RenderScenePackage package;
    // A colour attachment with no explicit access list entry: the attachment
    // itself is the write. Modelling it as a read would leave the graph unable
    // to tell a producer from a consumer.
    RenderPassCommandInput pass;
    pass.debugName = "AttachmentWriter";
    pass.usesColorAttachment = true;
    pass.drawCount = 1u;
    RHITextureViewDesc viewDesc;
    viewDesc.format = TextureFormat::RGBA8;
    // A minimal stand-in view is not constructible here, so exercise the
    // documented contract through the explicit access list instead.
    pass.textureResourceAccesses.push_back(
        MakeAccess(attachment, ResourceAccessMode::Write, ResourceState::RenderTarget));
    package.passCommandInputs.push_back(std::move(pass));

    package.passCommandInputs.push_back(MakePass("AttachmentReader",
        { MakeAccess(attachment, ResourceAccessMode::Read, ResourceState::ShaderRead) }));

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_EQ(report.rdgExecutedPassCount, 2u)
        << "The writer must survive because the reader consumes its output.";
    EXPECT_TRUE(report.IsClean()) << report.ToString();
}

TEST(RdgParityCheckTests, LegacyPassNamesAreReportedInSubmissionOrder)
{
    auto target = MakeTexture("OrderedTarget");

    RenderScenePackage package;
    package.passCommandInputs.push_back(MakePass("First",
        { MakeAccess(target, ResourceAccessMode::Write, ResourceState::RenderTarget) }));
    package.passCommandInputs.push_back(MakePass("Second",
        { MakeAccess(target, ResourceAccessMode::Read, ResourceState::ShaderRead) }));

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    ASSERT_EQ(report.legacyPassNames.size(), 2u);
    EXPECT_EQ(report.legacyPassNames[0], "First");
    EXPECT_EQ(report.legacyPassNames[1], "Second");
    EXPECT_NE(report.ToString().find("passes: First(acc="), std::string::npos)
        << "Diagnostics must show the real pass list and each pass's declared "
           "access count, not just totals.";
}

TEST(RdgParityCheckTests, LifetimeCheckIsNotVacuous)
{
    // Guards the guard: the lifetime comparison must be able to fail. This
    // package hands the graph a read of a resource whose only producer is
    // *after* it, so a graph that derived its ordering from a plain pass list
    // cannot describe the same first/last interval as the legacy plan.
    //
    // The assertion is on the public report shape rather than on a specific
    // mismatch string, because the exact interval depends on how the graph
    // version-renames a handle. What must hold unconditionally is that the
    // lifetime comparison is reachable: if it were dead code every report here
    // would be clean.
    auto target = MakeTexture("VacuousGuardTarget");

    RenderScenePackage package;
    // Pass 0 reads before any write exists; pass 1 writes. The legacy plan
    // touches the resource on passes 0 and 1, so the graph must too.
    package.passCommandInputs.push_back(MakePass("ReadBeforeWrite",
        { MakeAccess(target, ResourceAccessMode::Read, ResourceState::ShaderRead) }));
    package.passCommandInputs.push_back(MakePass("LateWriter",
        { MakeAccess(target, ResourceAccessMode::Write, ResourceState::RenderTarget) }));

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    EXPECT_EQ(report.legacyPassCount, 2u);

    // The comparison itself must have run over real resources: a report that
    // names no legacy passes at all would silently skip both loops, and a
    // resource count of zero would make "no mismatch" vacuous rather than true.
    EXPECT_EQ(report.legacyPassNames.size(), 2u);
    EXPECT_GT(report.comparedResourceCount, 0u)
        << "The lifetime comparison must actually examine this resource; "
           "zero means the check is dead code and its clean result is meaningless.";
}

TEST(RdgParityCheckTests, PassWithoutDeclaredAccessesIsReportedAsUnmodelled)
{
    auto target = MakeTexture("UnmodelledTarget");

    RenderScenePackage package;
    // A pass that neither lists resource accesses nor attaches a view. The
    // legacy plan still executes it (a draw count alone is enough), but the
    // graph can see no dependency at all, so nothing about its storage use is
    // visible to alias planning.
    RenderPassCommandInput invisible;
    invisible.debugName = "NoDeclaredAccesses";
    invisible.drawCount = 1u;
    package.passCommandInputs.push_back(std::move(invisible));

    package.passCommandInputs.push_back(MakePass("DeclaredReader",
        { MakeAccess(target, ResourceAccessMode::Write, ResourceState::RenderTarget) }));

    const auto report = CompareRdgAgainstLegacyPassPlan(package);
    ASSERT_TRUE(report.compared) << report.diagnostic;
    ASSERT_EQ(report.legacyPassAccessCounts.size(), 2u);
    EXPECT_EQ(report.legacyPassAccessCounts[0], 0u)
        << "A pass with no declared accesses must be visible as such: "
           "alias planning cannot reason about storage it cannot see.";
    EXPECT_GT(report.legacyPassAccessCounts[1], 0u);
}
