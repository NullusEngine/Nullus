#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "Rendering/LargeSceneSettings.h"
#include "Rendering/SceneStreamingResidency.h"

namespace
{
	using NLS::Engine::LargeSceneSettings;
	using NLS::Engine::RepresentationResidencySnapshot;
	using NLS::Engine::ResidencyTicketState;
	using NLS::Engine::ScenePrimitiveHandle;
	using NLS::Engine::SceneStreamingResidency;
	using NLS::Engine::StreamingDependencySource;
	using NLS::Engine::StreamingResidencyFramePins;
	using NLS::Engine::StreamingResidencyPlanInput;
	using NLS::Engine::StreamingResourceDependency;
	using NLS::Engine::StreamingResourceType;

	ScenePrimitiveHandle MakeHandle(const uint32_t index)
	{
		return { 0x57u, index, 1u };
	}

	StreamingResourceDependency MakeDependency(
		const uint64_t id,
		const char* artifact,
		const uint64_t cpuBytes,
		const uint64_t gpuBytes)
	{
		StreamingResourceDependency dependency;
		dependency.dependencyId = id;
		dependency.source = StreamingDependencySource::Visibility;
		dependency.resourceType = StreamingResourceType::Mesh;
		dependency.artifactId = artifact;
		dependency.cpuBytes = cpuBytes;
		dependency.gpuBytes = gpuBytes;
		dependency.ioBytes = cpuBytes;
		dependency.gpuUploadBytes = gpuBytes;
		dependency.cpuCommitUs = 10u;
		dependency.requiredForVisibleRepresentation = true;
		return dependency;
	}

	LargeSceneSettings GenerousSettings()
	{
		auto settings = LargeSceneSettings::Defaults();
		settings.streamingCpuBudgetUs = 1000u;
		settings.streamingIoBudgetBytes = 1024ull * 1024ull;
		settings.streamingGpuUploadBudgetBytes = 1024ull * 1024ull;
		settings.streamingCpuMemoryBudgetBytes = 1024ull * 1024ull;
		settings.streamingGpuMemoryBudgetBytes = 1024ull * 1024ull;
		return settings;
	}

}

TEST(SceneStreamingResidencyTests, LargeSceneSettingsDefaultsDisableHLOD)
{
	const auto settings = LargeSceneSettings::Defaults();

	EXPECT_FALSE(settings.enableHLOD);
}

TEST(SceneStreamingResidencyTests, DependencyClosureDeduplicatesVisibleAndRepresentationInterest)
{
	SceneStreamingResidency residency;
	const auto primitive = MakeHandle(1u);
	const auto proxy = MakeHandle(2u);
	auto mesh = MakeDependency(10u, "mesh:A", 64u, 128u);
	auto material = MakeDependency(11u, "material:A", 16u, 32u);
	material.resourceType = StreamingResourceType::Material;
	mesh.childDependencyIds = { material.dependencyId };

	residency.RegisterDependency(mesh);
	residency.RegisterDependency(material);
	residency.RegisterPrimitiveDependency(primitive, mesh.dependencyId);
	residency.RegisterPrimitiveDependency(proxy, mesh.dependencyId);

	StreamingResidencyPlanInput input;
	input.frameSerial = 7u;
	input.visiblePrimitiveHandles = { primitive, primitive };
	input.representationStreamingInterest = { proxy };

	const auto plan = residency.Plan(input, GenerousSettings());

	ASSERT_EQ(plan.dependencyClosure.size(), 2u);
	EXPECT_EQ(plan.dependencyClosure[0].dependencyId, mesh.dependencyId);
	EXPECT_EQ(plan.dependencyClosure[1].dependencyId, material.dependencyId);
	ASSERT_EQ(plan.tickets.size(), 2u);
	EXPECT_EQ(plan.tickets[0].coalescedRequestCount, 3u);
	ASSERT_EQ(plan.primitiveDependencyBindings.size(), 2u);
	EXPECT_EQ(plan.primitiveDependencyBindings[0].primitive, primitive);
	EXPECT_EQ(plan.primitiveDependencyBindings[0].dependencyId, mesh.dependencyId);
	EXPECT_EQ(plan.primitiveDependencyBindings[1].primitive, proxy);
	EXPECT_EQ(plan.primitiveDependencyBindings[1].dependencyId, mesh.dependencyId);
	EXPECT_EQ(plan.telemetry.streamingDependencyCount, 2u);
	EXPECT_EQ(plan.telemetry.streamingRequestCount, 2u);
	EXPECT_EQ(plan.telemetry.requestedCpuBytes, 80u);
	EXPECT_EQ(plan.telemetry.requestedGpuBytes, 160u);
}

TEST(SceneStreamingResidencyTests, RepresentationResidencySnapshotStateUpdatesAreMutuallyExclusive)
{
	RepresentationResidencySnapshot snapshot;
	const auto primitive = MakeHandle(1u);

	snapshot.MarkReady(primitive);
	EXPECT_TRUE(snapshot.IsReady(primitive));
	EXPECT_FALSE(snapshot.IsNotResident(primitive));

	snapshot.MarkNotResident(primitive);
	EXPECT_FALSE(snapshot.IsReady(primitive));
	EXPECT_FALSE(snapshot.IsHLODProxyReady(primitive));
	EXPECT_FALSE(snapshot.HasFallback(primitive));
	EXPECT_TRUE(snapshot.IsNotResident(primitive));

	snapshot.MarkHLODProxyReady(primitive);
	EXPECT_TRUE(snapshot.IsReady(primitive));
	EXPECT_TRUE(snapshot.IsHLODProxyReady(primitive));
	EXPECT_FALSE(snapshot.IsNotResident(primitive));

	snapshot.MarkNotResident(primitive);
	snapshot.MarkFallback(primitive);
	EXPECT_TRUE(snapshot.HasFallback(primitive));
	EXPECT_FALSE(snapshot.IsReady(primitive));
	EXPECT_FALSE(snapshot.IsHLODProxyReady(primitive));
	EXPECT_FALSE(snapshot.IsNotResident(primitive));

	snapshot.MarkReady(primitive);
	EXPECT_TRUE(snapshot.IsReady(primitive));
	EXPECT_FALSE(snapshot.IsHLODProxyReady(primitive));
	EXPECT_FALSE(snapshot.HasFallback(primitive));
	EXPECT_FALSE(snapshot.IsNotResident(primitive));

	snapshot.MarkHLODProxyReady(primitive);
	EXPECT_TRUE(snapshot.IsReady(primitive));
	EXPECT_TRUE(snapshot.IsHLODProxyReady(primitive));
	EXPECT_FALSE(snapshot.HasFallback(primitive));
	EXPECT_FALSE(snapshot.IsNotResident(primitive));

	snapshot.MarkFallback(primitive);
	EXPECT_FALSE(snapshot.IsReady(primitive));
	EXPECT_FALSE(snapshot.IsHLODProxyReady(primitive));
	EXPECT_TRUE(snapshot.HasFallback(primitive));
	EXPECT_FALSE(snapshot.IsNotResident(primitive));
}

TEST(SceneStreamingResidencyTests, TicketCoalescingKeepsFirstRequestAndAppliesPriorityAging)
{
	SceneStreamingResidency residency;
	const auto primitive = MakeHandle(1u);
	auto mesh = MakeDependency(20u, "mesh:B", 64u, 128u);
	mesh.priority = 4u;

	residency.RegisterDependency(mesh);
	residency.RegisterPrimitiveDependency(primitive, mesh.dependencyId);

	StreamingResidencyPlanInput input;
	input.frameSerial = 10u;
	input.visiblePrimitiveHandles = { primitive };
	auto plan = residency.Plan(input, GenerousSettings());
	ASSERT_EQ(plan.tickets.size(), 1u);
	EXPECT_EQ(plan.tickets.front().requestFrame, 10u);
	EXPECT_EQ(plan.tickets.front().priority, 4u);

	input.frameSerial = 15u;
	plan = residency.Plan(input, GenerousSettings());

	ASSERT_EQ(plan.tickets.size(), 1u);
	EXPECT_EQ(plan.tickets.front().requestFrame, 10u);
	EXPECT_EQ(plan.tickets.front().lastInterestFrame, 15u);
	EXPECT_GT(plan.tickets.front().priority, 4u);
}

TEST(SceneStreamingResidencyTests, TicketCoalescedRequestCountReflectsCurrentPlanNotLifetime)
{
	SceneStreamingResidency residency;
	const auto primitive = MakeHandle(1u);
	const auto proxy = MakeHandle(2u);
	auto mesh = MakeDependency(21u, "mesh:B2", 64u, 128u);

	residency.RegisterDependency(mesh);
	residency.RegisterPrimitiveDependency(primitive, mesh.dependencyId);
	residency.RegisterPrimitiveDependency(proxy, mesh.dependencyId);

	StreamingResidencyPlanInput input;
	input.frameSerial = 10u;
	input.visiblePrimitiveHandles = { primitive, primitive };
	input.representationStreamingInterest = { proxy };
	auto plan = residency.Plan(input, GenerousSettings());
	ASSERT_EQ(plan.tickets.size(), 1u);
	EXPECT_EQ(plan.tickets.front().coalescedRequestCount, 3u);

	input.frameSerial = 11u;
	input.visiblePrimitiveHandles = { primitive };
	input.representationStreamingInterest.clear();
	plan = residency.Plan(input, GenerousSettings());

	ASSERT_EQ(plan.tickets.size(), 1u);
	EXPECT_EQ(plan.tickets.front().requestFrame, 10u);
	EXPECT_EQ(plan.tickets.front().lastInterestFrame, 11u);
	EXPECT_EQ(plan.tickets.front().coalescedRequestCount, 1u);
}

TEST(SceneStreamingResidencyTests, ReplanningReplacesChangedDependenciesAndReleasesTrailingEntries)
{
    SceneStreamingResidency residency;
    auto first = MakeDependency(101u, "original", 4u, 8u);
    auto second = MakeDependency(102u, "secondary", 10u, 12u);
    first.childDependencyIds.push_back(second.dependencyId);
    residency.RegisterDependency(first);
    residency.RegisterDependency(second);
    residency.RegisterPrimitiveDependency(MakeHandle(1u), first.dependencyId);

    StreamingResidencyPlanInput input;
    input.visiblePrimitiveHandles = {MakeHandle(1u)};
    const auto previous = residency.Plan(input, GenerousSettings());
    ASSERT_EQ(previous.dependencyClosure.size(), 2u);
    first.artifactId = "replacement";
    first.childDependencyIds.clear();
    first.gpuBytes = 64u;
    residency.RegisterDependency(first);
    input.frameSerial = 10u;
    const auto& next = residency.Plan(input, GenerousSettings());
    ASSERT_EQ(next.dependencyClosure.size(), 1u);
    EXPECT_EQ(next.dependencyClosure.front(), first);
    ASSERT_EQ(next.tickets.size(), 1u);
    EXPECT_EQ(next.tickets.front().lastInterestFrame, 10u);
    EXPECT_EQ(next.telemetry.requestedGpuBytes, 64u);
    EXPECT_EQ(previous.dependencyClosure.front().artifactId, "original");
    EXPECT_NE(previous.FindTicket(second.dependencyId), nullptr);
}
TEST(SceneStreamingResidencyTests, ReplanningInTheSameFrameCountsDirectRequestsAcrossCycles)
{
    SceneStreamingResidency residency;
    auto first = MakeDependency(201u, "mesh", 32u, 64u);
    auto second = MakeDependency(202u, "material", 4u, 8u);
    first.childDependencyIds = {second.dependencyId};
    second.fallbackDependencyId = first.dependencyId;
    residency.RegisterDependency(first);
    residency.RegisterDependency(second);
    const auto a = MakeHandle(1u);
    const auto b = MakeHandle(2u);
    residency.RegisterPrimitiveDependency(a, first.dependencyId);
    residency.RegisterPrimitiveDependency(a, first.dependencyId);
    residency.RegisterPrimitiveDependency(b, second.dependencyId);

    StreamingResidencyPlanInput input;
    input.visiblePrimitiveHandles = {a, b, b};
    const auto& initial = residency.Plan(input, GenerousSettings());
    ASSERT_EQ(initial.dependencyClosure.size(), 2u);
    ASSERT_EQ(initial.primitiveDependencyBindings.size(), 2u);
    ASSERT_NE(initial.FindTicket(second.dependencyId), nullptr);
    EXPECT_EQ(initial.FindTicket(second.dependencyId)->coalescedRequestCount, 2u);

    input.visiblePrimitiveHandles = {b};
    const auto& next = residency.Plan(input, GenerousSettings());
    ASSERT_EQ(next.primitiveDependencyBindings.size(), 1u);
    EXPECT_EQ(next.primitiveDependencyBindings.front().primitive, b);
    ASSERT_EQ(next.dependencyClosure.size(), 2u);
    EXPECT_EQ(next.dependencyClosure.front().dependencyId, second.dependencyId);
    ASSERT_NE(next.FindTicket(second.dependencyId), nullptr);
    EXPECT_EQ(next.FindTicket(second.dependencyId)->coalescedRequestCount, 1u);
}

TEST(SceneStreamingResidencyTests, RepresentationRevisionTracksReadinessAndBindingsAcrossStablePlans)
{
    SceneStreamingResidency residency;
    const auto primitive = MakeHandle(9u);
    auto mesh = MakeDependency(301u, "mesh", 32u, 64u);
    residency.RegisterDependency(mesh);
    residency.RegisterPrimitiveDependency(primitive, mesh.dependencyId);
    const auto settings = GenerousSettings();
    StreamingResidencyPlanInput input;
    input.visiblePrimitiveHandles = {primitive};
    const auto& plan = residency.Plan(input, settings);
    const auto pending = residency.GetRepresentationRevision();
    (void)residency.Commit(plan, settings, {});
    (void)residency.Commit(plan, settings, {});
    EXPECT_EQ(residency.GetRepresentationRevision(), pending);
    ASSERT_TRUE(residency.BuildRepresentationSnapshot().IsNotResident(primitive));

    (void)residency.Commit(plan, settings, {});
    const auto ready = residency.GetRepresentationRevision();
    EXPECT_NE(ready, pending);
    ASSERT_TRUE(residency.BuildRepresentationSnapshot().IsReady(primitive));
    input.frameSerial += 1u;
    residency.RegisterDependency(mesh);
    (void)residency.Commit(residency.Plan(input, settings), settings, {});
    EXPECT_EQ(residency.GetRepresentationRevision(), ready);

    mesh.resourceType = StreamingResourceType::HLODProxy;
    residency.RegisterDependency(mesh);
    EXPECT_NE(residency.GetRepresentationRevision(), ready);
    EXPECT_TRUE(residency.BuildRepresentationSnapshot().IsHLODProxyReady(primitive));
    (void)residency.Plan(input, settings);
    const auto proxy = residency.GetRepresentationRevision();
    input.visiblePrimitiveHandles.clear();
    (void)residency.Plan(input, settings);
    EXPECT_NE(residency.GetRepresentationRevision(), proxy);
    EXPECT_FALSE(residency.BuildRepresentationSnapshot().IsReady(primitive));
}

TEST(SceneStreamingResidencyTests, SnapshotTracksProxyReadinessAndDropsPrimitivesLeavingThePlan)
{
    SceneStreamingResidency residency;
    const auto proxy = MakeHandle(9u);
    auto mesh = MakeDependency(301u, "proxy", 32u, 64u);
    mesh.resourceType = StreamingResourceType::HLODProxy;
    residency.RegisterDependency(mesh);
    residency.RegisterPrimitiveDependency(proxy, mesh.dependencyId);
    StreamingResidencyPlanInput input;
    input.representationStreamingInterest = {proxy};
    const auto settings = GenerousSettings();
    const auto& plan = residency.Plan(input, settings);
    (void)residency.Commit(plan, settings, {});
    const auto loading = residency.BuildRepresentationSnapshot();
    EXPECT_TRUE(loading.IsNotResident(proxy));
    (void)residency.Commit(plan, settings, {});
    (void)residency.Commit(plan, settings, {});
    const auto ready = residency.BuildRepresentationSnapshot();
    EXPECT_TRUE(ready.IsReady(proxy));
    EXPECT_TRUE(ready.IsHLODProxyReady(proxy));
    EXPECT_TRUE(loading.IsNotResident(proxy));

    input.representationStreamingInterest.clear();
    (void)residency.Commit(residency.Plan(input, settings), settings, {});
    const auto empty = residency.BuildRepresentationSnapshot();
    EXPECT_FALSE(empty.IsReady(proxy));
    EXPECT_FALSE(empty.IsHLODProxyReady(proxy));
    EXPECT_TRUE(ready.IsHLODProxyReady(proxy));
}

TEST(SceneStreamingResidencyTests, CommitProgressesTicketsThroughBudgetedResidencyStates)
{
	SceneStreamingResidency residency;
	const auto primitive = MakeHandle(1u);
	const auto mesh = MakeDependency(30u, "mesh:C", 64u, 128u);

	residency.RegisterDependency(mesh);
	residency.RegisterPrimitiveDependency(primitive, mesh.dependencyId);

	StreamingResidencyPlanInput input;
	input.frameSerial = 1u;
	input.visiblePrimitiveHandles = { primitive };
	const auto plan = residency.Plan(input, GenerousSettings());

	auto commit = residency.Commit(plan, GenerousSettings(), {});
	ASSERT_EQ(commit.tickets.size(), 1u);
	EXPECT_EQ(commit.tickets.front().state, ResidencyTicketState::LoadingCpu);

	commit = residency.Commit(plan, GenerousSettings(), {});
	ASSERT_EQ(commit.tickets.size(), 1u);
	EXPECT_EQ(commit.tickets.front().state, ResidencyTicketState::PendingGpuUpload);

	commit = residency.Commit(plan, GenerousSettings(), {});
	ASSERT_EQ(commit.tickets.size(), 1u);
	EXPECT_EQ(commit.tickets.front().state, ResidencyTicketState::VisibleResident);
	EXPECT_EQ(commit.telemetry.streamingCommitCount, 1u);
	EXPECT_EQ(commit.telemetry.residentCpuBytes, mesh.cpuBytes);
	EXPECT_EQ(commit.telemetry.residentGpuBytes, mesh.gpuBytes);
}

TEST(SceneStreamingResidencyTests, BudgetExhaustionLeavesTicketsRequestedAndReportsRequestedBytes)
{
	SceneStreamingResidency residency;
	const auto primitive = MakeHandle(1u);
	const auto mesh = MakeDependency(40u, "mesh:D", 4096u, 8192u);
	auto settings = GenerousSettings();
	settings.streamingCpuBudgetUs = 0u;

	residency.RegisterDependency(mesh);
	residency.RegisterPrimitiveDependency(primitive, mesh.dependencyId);

	StreamingResidencyPlanInput input;
	input.frameSerial = 1u;
	input.visiblePrimitiveHandles = { primitive };
	const auto plan = residency.Plan(input, settings);
	const auto commit = residency.Commit(plan, settings, {});

	ASSERT_EQ(commit.tickets.size(), 1u);
	EXPECT_EQ(commit.tickets.front().state, ResidencyTicketState::Requested);
	EXPECT_TRUE(commit.cpuBudgetExhausted);
	EXPECT_EQ(commit.telemetry.requestedCpuBytes, mesh.cpuBytes);
	EXPECT_EQ(commit.telemetry.requestedGpuBytes, mesh.gpuBytes);
}

TEST(SceneStreamingResidencyTests, FallbackAwareEvictionSkipsPinnedVisibleResources)
{
	SceneStreamingResidency residency;
	const auto primaryPrimitive = MakeHandle(1u);
	const auto fallbackPrimitive = MakeHandle(2u);
	auto primary = MakeDependency(50u, "mesh:high", 512u, 512u);
	auto fallback = MakeDependency(51u, "mesh:low", 64u, 64u);
	primary.fallbackDependencyId = fallback.dependencyId;

	residency.RegisterDependency(primary);
	residency.RegisterDependency(fallback);
	residency.RegisterPrimitiveDependency(primaryPrimitive, primary.dependencyId);
	residency.RegisterPrimitiveDependency(fallbackPrimitive, fallback.dependencyId);

	auto settings = GenerousSettings();
	StreamingResidencyPlanInput input;
	input.frameSerial = 1u;
    input.visiblePrimitiveHandles = {primaryPrimitive, fallbackPrimitive};
    const auto& plan = residency.Plan(input, settings);
    [[maybe_unused]] NLS::Engine::StreamingCommitResult warmupCommit;
    for (int i = 0; i < 3; ++i)
		warmupCommit = residency.Commit(plan, settings, {});

	settings.streamingCpuMemoryBudgetBytes = fallback.cpuBytes;
	settings.streamingGpuMemoryBudgetBytes = fallback.gpuBytes;
	StreamingResidencyFramePins pins;
	pins.pinnedDependencyIds = { primary.dependencyId };
	auto commit = residency.Commit(plan, settings, pins);
	EXPECT_EQ(commit.telemetry.streamingEvictCount, 0u);
	EXPECT_EQ(commit.FindTicket(primary.dependencyId)->state, ResidencyTicketState::VisibleResident);

    const auto pinnedRevision = residency.GetRepresentationRevision();
    pins.pinnedDependencyIds.clear();
    commit = residency.Commit(plan, settings, pins);
    EXPECT_NE(residency.GetRepresentationRevision(), pinnedRevision);
    EXPECT_TRUE(residency.BuildRepresentationSnapshot().IsNotResident(primaryPrimitive));
    ASSERT_EQ(commit.tickets.size(), 2u);
    EXPECT_EQ(commit.tickets.front().dependencyId, primary.dependencyId);
    EXPECT_EQ(commit.tickets.back().dependencyId, fallback.dependencyId);
    EXPECT_EQ(commit.telemetry.streamingEvictCount, 1u);
    EXPECT_EQ(commit.FindTicket(primary.dependencyId)->state, ResidencyTicketState::Evicted);
	EXPECT_EQ(commit.FindTicket(fallback.dependencyId)->state, ResidencyTicketState::VisibleResident);
}

TEST(SceneStreamingResidencyTests, MemoryBudgetEvictsOffscreenResidentResources)
{
	SceneStreamingResidency residency;
	const auto firstPrimitive = MakeHandle(1u);
	const auto firstFallbackPrimitive = MakeHandle(2u);
	const auto secondPrimitive = MakeHandle(3u);
	auto firstHigh = MakeDependency(60u, "mesh:first-high", 512u, 512u);
	auto firstFallback = MakeDependency(61u, "mesh:first-low", 64u, 64u);
	auto second = MakeDependency(62u, "mesh:second", 64u, 64u);
	firstHigh.fallbackDependencyId = firstFallback.dependencyId;

	residency.RegisterDependency(firstHigh);
	residency.RegisterDependency(firstFallback);
	residency.RegisterDependency(second);
	residency.RegisterPrimitiveDependency(firstPrimitive, firstHigh.dependencyId);
	residency.RegisterPrimitiveDependency(firstFallbackPrimitive, firstFallback.dependencyId);
	residency.RegisterPrimitiveDependency(secondPrimitive, second.dependencyId);

	auto settings = GenerousSettings();
	StreamingResidencyPlanInput firstInput;
	firstInput.frameSerial = 1u;
	firstInput.visiblePrimitiveHandles = { firstPrimitive, firstFallbackPrimitive };
	auto firstPlan = residency.Plan(firstInput, settings);
	for (int i = 0; i < 3; ++i)
		(void)residency.Commit(firstPlan, settings, {});

	StreamingResidencyPlanInput secondInput;
	secondInput.frameSerial = 2u;
	secondInput.visiblePrimitiveHandles = { secondPrimitive };
	auto secondPlan = residency.Plan(secondInput, settings);
	for (int i = 0; i < 3; ++i)
		(void)residency.Commit(secondPlan, settings, {});

	settings.streamingCpuMemoryBudgetBytes = firstFallback.cpuBytes + second.cpuBytes;
	settings.streamingGpuMemoryBudgetBytes = firstFallback.gpuBytes + second.gpuBytes;
	auto commit = residency.Commit(secondPlan, settings, {});

	EXPECT_EQ(commit.telemetry.streamingEvictCount, 1u);
	EXPECT_EQ(commit.FindTicket(firstHigh.dependencyId)->state, ResidencyTicketState::Evicted);
	EXPECT_EQ(commit.FindTicket(firstFallback.dependencyId)->state, ResidencyTicketState::Resident);
	EXPECT_EQ(commit.FindTicket(second.dependencyId)->state, ResidencyTicketState::VisibleResident);
	EXPECT_EQ(commit.telemetry.residentCpuBytes, firstFallback.cpuBytes + second.cpuBytes);
	EXPECT_EQ(commit.telemetry.residentGpuBytes, firstFallback.gpuBytes + second.gpuBytes);
	EXPECT_FALSE(commit.cpuMemoryBudgetExhausted);
	EXPECT_FALSE(commit.gpuMemoryBudgetExhausted);
}

TEST(SceneStreamingResidencyTests, CommitReturnsCurrentAndEvictedTicketsWithoutCopyingHistoricalTable)
{
	SceneStreamingResidency residency;
	auto settings = GenerousSettings();

	constexpr uint32_t kHistoricalCount = 32u;
	for (uint32_t index = 0u; index < kHistoricalCount; ++index)
	{
		const auto primitive = MakeHandle(index + 1u);
		const auto dependency = MakeDependency(
			1000u + index,
			"mesh:historical",
			16u,
			32u);
		residency.RegisterDependency(dependency);
		residency.RegisterPrimitiveDependency(primitive, dependency.dependencyId);

		StreamingResidencyPlanInput input;
		input.frameSerial = index + 1u;
		input.visiblePrimitiveHandles = { primitive };
		const auto plan = residency.Plan(input, settings);
		for (int step = 0; step < 3; ++step)
			(void)residency.Commit(plan, settings, {});
	}

	const auto currentPrimitive = MakeHandle(kHistoricalCount + 1u);
	const auto currentDependency = MakeDependency(2000u, "mesh:current", 24u, 48u);
	residency.RegisterDependency(currentDependency);
	residency.RegisterPrimitiveDependency(currentPrimitive, currentDependency.dependencyId);

	StreamingResidencyPlanInput currentInput;
	currentInput.frameSerial = 100u;
	currentInput.visiblePrimitiveHandles = { currentPrimitive };
	const auto currentPlan = residency.Plan(currentInput, settings);
	const auto commit = residency.Commit(currentPlan, settings, {});

	EXPECT_EQ(commit.telemetry.residencyTicketCount, kHistoricalCount + 1u);
	EXPECT_EQ(commit.tickets.size(), currentPlan.tickets.size());
	ASSERT_NE(commit.FindTicket(currentDependency.dependencyId), nullptr);
	EXPECT_EQ(commit.FindTicket(currentDependency.dependencyId)->state, ResidencyTicketState::LoadingCpu);
	EXPECT_EQ(commit.FindTicket(1000u), nullptr);
	EXPECT_EQ(commit.telemetry.residentCpuBytes, kHistoricalCount * 16u);
	EXPECT_EQ(commit.telemetry.residentGpuBytes, kHistoricalCount * 32u);
	EXPECT_EQ(commit.telemetry.requestedCpuBytes, currentDependency.cpuBytes);
	EXPECT_EQ(commit.telemetry.requestedGpuBytes, currentDependency.gpuBytes);
}
