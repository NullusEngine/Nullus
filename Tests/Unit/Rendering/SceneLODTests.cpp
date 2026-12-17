#include <gtest/gtest.h>

#include <cmath>

#include "Rendering/SceneLOD.h"

namespace
{
	using NLS::Engine::LODGroupRecord;
	using NLS::Engine::LODLevelRecord;
	using NLS::Engine::LODResidencyProbe;
	using NLS::Engine::LODSelectionHistory;
	using NLS::Engine::SceneLODGroupHandle;
	using NLS::Engine::SceneLODSystem;
	using NLS::Engine::SceneLODViewInput;
	using NLS::Engine::ScenePrimitiveHandle;

	ScenePrimitiveHandle MakeHandle(const uint32_t index)
	{
		return { 0x41u, index, 1u };
	}

	LODGroupRecord MakeThreeLevelGroup()
	{
		LODGroupRecord group;
		group.groupHandle = { 7u };
		group.worldReferencePoint = { 0.0f, 0.0f, -100.0f };
		group.worldSize = 20.0f;
		group.levels = {
			LODLevelRecord { 0.50f, { MakeHandle(0u) } },
			LODLevelRecord { 0.20f, { MakeHandle(1u) } },
			LODLevelRecord { 0.00f, { MakeHandle(2u) } }
		};
		return group;
	}
}

TEST(SceneLODTests, SelectsScreenRelativeLevelWithViewBias)
{
	auto group = MakeThreeLevelGroup();
	SceneLODViewInput input;
	input.cameraPosition = { 0.0f, 0.0f, 0.0f };

	auto result = SceneLODSystem::Select(input, group, nullptr);

	ASSERT_EQ(result.selectedLOD, 1u);
	ASSERT_EQ(result.activePrimitiveHandles, group.levels[1].primitiveHandles);
	EXPECT_FLOAT_EQ(result.screenRelativeSize, 0.2f);

	input.lodBias = 3.0f;
	result = SceneLODSystem::Select(input, group, nullptr);

	ASSERT_EQ(result.selectedLOD, 0u);
	ASSERT_EQ(result.activePrimitiveHandles, group.levels[0].primitiveHandles);
}

TEST(SceneLODTests, ReusedLevelDecisionClearsForcedSelectionAndTransition)
{
    auto group = MakeThreeLevelGroup();
    group.forcedLOD = 2u;
    group.levels[2].fadeDurationSeconds = 1.0f;
    LODSelectionHistory history;
    history.hasSelection = true;
    history.selectedLOD = 0u;
    SceneLODViewInput input;
    auto selection = SceneLODSystem::Select(input, group, &history);
    ASSERT_TRUE(selection.isCrossFading);
    ASSERT_TRUE(selection.usedForcedLOD);
    ASSERT_EQ(selection.activePrimitiveHandles, group.levels[2].primitiveHandles);

    group.forcedLOD.reset();
    SceneLODSystem::SelectLevel(input, group, nullptr, {}, selection);
    EXPECT_FALSE(selection.isCrossFading);
    EXPECT_FALSE(selection.usedForcedLOD);
    EXPECT_FLOAT_EQ(selection.transitionProgress, 1.0f);
    EXPECT_EQ(selection.selectedLOD, 1u);
    EXPECT_TRUE(selection.activePrimitiveHandles.empty());
}
TEST(SceneLODTests, HysteresisKeepsPreviousLevelInsideStabilityBand)
{
	auto group = MakeThreeLevelGroup();
	group.hysteresis = 0.05f;

	SceneLODViewInput input;
	input.cameraPosition = { 0.0f, 0.0f, -60.0f };

	LODSelectionHistory history;
	history.hasSelection = true;
	history.selectedLOD = 1u;

	auto result = SceneLODSystem::Select(input, group, &history);

	EXPECT_EQ(result.selectedLOD, 1u);
	EXPECT_TRUE(result.usedHysteresis);

	input.cameraPosition = { 0.0f, 0.0f, -65.0f };
	result = SceneLODSystem::Select(input, group, &history);

	EXPECT_EQ(result.selectedLOD, 0u);
	EXPECT_FALSE(result.usedHysteresis);
}

TEST(SceneLODTests, ForcedLODOverridesThresholdsAndClampsToAvailableLevels)
{
	auto group = MakeThreeLevelGroup();
	group.forcedLOD = 99u;

	SceneLODViewInput input;
	input.cameraPosition = { 0.0f, 0.0f, 0.0f };

	const auto result = SceneLODSystem::Select(input, group, nullptr);

	EXPECT_TRUE(result.usedForcedLOD);
	EXPECT_EQ(result.selectedLOD, 2u);
    EXPECT_EQ(result.activePrimitiveHandles, group.levels[2].primitiveHandles);
}

TEST(SceneLODTests, UsesProjectionAwareBoundsSphereWhenViewProjectionIsProvided)
{
    auto group = MakeThreeLevelGroup();
    group.levels[0].screenRelativeThreshold = 0.25f;
    group.levels[1].screenRelativeThreshold = 0.05f;
    group.worldSize = 999.0f;
    group.boundsSphereRadius = 10.0f;

    SceneLODViewInput input;
    input.cameraPosition = {0.0f, 0.0f, 0.0f};
    input.verticalFovRadians = 1.57079632679f;

    const auto result = SceneLODSystem::Select(input, group, nullptr);

    EXPECT_NEAR(result.screenRelativeSize, 0.2f, 0.0001f);
    EXPECT_EQ(result.selectedLOD, 1u);
}

TEST(SceneLODTests, AppliesMinAndQualityMaxLODConstraints)
{
    auto group = MakeThreeLevelGroup();
    group.minLOD = 1u;
    group.maxLOD = 1u;

    SceneLODViewInput input;
    input.cameraPosition = {0.0f, 0.0f, -99.0f};

    const auto result = SceneLODSystem::Select(input, group, nullptr);

    EXPECT_EQ(result.selectedLOD, 1u);
    EXPECT_TRUE(result.usedLODConstraint);
}

TEST(SceneLODTests, FallsBackToResidentLODWhenSelectedResourceIsUnavailable)
{
    auto group = MakeThreeLevelGroup();
    group.levels[1].resident = false;

    SceneLODViewInput input;
    input.cameraPosition = {0.0f, 0.0f, 0.0f};

    const auto result = SceneLODSystem::Select(input, group, nullptr);

    EXPECT_EQ(result.selectedLOD, 2u);
    EXPECT_TRUE(result.usedResidencyFallback);
}

TEST(SceneLODTests, ResidencyProbeOverridesStaleAuthoringFlag)
{
    // The authored record claims every level is resident, but the live streaming
    // snapshot has not uploaded LOD1 yet. The probe must win, otherwise the renderer
    // would draw a level the streaming system never delivered.
    auto group = MakeThreeLevelGroup();
    for (auto& level : group.levels)
        level.resident = true;

    const auto residentHandle = MakeHandle(0u);
    LODResidencyProbe probe;
    probe.context = &residentHandle;
    probe.isResident = [](const void* context, const ScenePrimitiveHandle& handle)
    {
        // Only LOD0 is resident; LOD1 and LOD2 are still streaming.
        return handle == *static_cast<const ScenePrimitiveHandle*>(context);
    };

    SceneLODViewInput input;
    input.cameraPosition = { 0.0f, 0.0f, 0.0f };

    // Camera at the origin yields screenRelativeSize 0.2, i.e. LOD1.
    const auto withoutProbe = SceneLODSystem::Select(input, group, nullptr);
    ASSERT_EQ(withoutProbe.selectedLOD, 1u);

    // With the probe LOD1 is not resident, so ApplyResidencyFallback searches down
    // (higher indices first) and there is nothing resident below it. It then falls
    // back to LOD0, the only uploaded level.
    const auto withProbe = SceneLODSystem::Select(input, group, nullptr, probe);
    EXPECT_TRUE(withProbe.usedResidencyFallback);
    EXPECT_EQ(withProbe.selectedLOD, 0u);
}

TEST(SceneLODTests, ResidencyProbePrefersNextResidentLevel)
{
    // Streaming can also have LOD2 ready while LOD1 is pending. Selection should
    // then step to the still-resident coarser level rather than dropping to LOD0.
    auto group = MakeThreeLevelGroup();
    const auto lod2Handle = MakeHandle(2u);
    LODResidencyProbe probe;
    probe.context = &lod2Handle;
    probe.isResident = [](const void* context, const ScenePrimitiveHandle& handle)
    {
        return handle == *static_cast<const ScenePrimitiveHandle*>(context);
    };

    SceneLODViewInput input;
    input.cameraPosition = { 0.0f, 0.0f, 0.0f };

    const auto result = SceneLODSystem::Select(input, group, nullptr, probe);

    EXPECT_TRUE(result.usedResidencyFallback);
    EXPECT_EQ(result.selectedLOD, 2u);
}

TEST(SceneLODTests, ResidencyProbeDisabledWhenNoSnapshotIsBound)
{
    // An unbound probe must behave exactly like the pre-existing code so callers
    // that do not model streaming residency keep their current results.
    auto group = MakeThreeLevelGroup();

    LODResidencyProbe probe;
    SceneLODViewInput input;
    input.cameraPosition = {0.0f, 0.0f, 0.0f};
    const auto result = SceneLODSystem::Select(input, group, nullptr, probe);

    EXPECT_FALSE(probe.IsValid());
    EXPECT_EQ(result.selectedLOD, 1u);
    EXPECT_FALSE(result.usedResidencyFallback);
}

TEST(SceneLODTests, StartsDitheredCrossFadeAfterLevelChange)
{
    auto group = MakeThreeLevelGroup();
    for (auto& level : group.levels)
        level.fadeDurationSeconds = 0.2f;

    LODSelectionHistory history;
    SceneLODViewInput input;

    // Reference point is {0,0,-100}. Placing the camera there selects LOD0.
    input.cameraPosition = {0.0f, 0.0f, -100.0f};
    const auto first = SceneLODSystem::Select(input, group, &history);
    ASSERT_EQ(first.selectedLOD, 0u);
    EXPECT_FALSE(first.isCrossFading) << "The first selection has nothing to fade from.";

    // 100 units away the screen-relative size is 0.2, which selects LOD1. This is a
    // real level change and must therefore start a dithered transition.
    input.cameraPosition = {0.0f, 0.0f, 0.0f};
    const auto second = SceneLODSystem::Select(input, group, &history);
    ASSERT_EQ(second.selectedLOD, 1u);
    EXPECT_TRUE(second.isCrossFading);
    EXPECT_EQ(second.transitionFromLOD, 0u);
    EXPECT_EQ(second.transitionToLOD, 1u);
    EXPECT_FLOAT_EQ(second.transitionProgress, 0.0f) << "A fresh fade starts fully on the old level.";
    EXPECT_EQ(history.previousLOD, 0u);

    // Advancing the clock must move the progress along.
    std::vector<LODSelectionHistory> histories { history };
    SceneLODSystem::AdvanceTransitions(histories, 0.1f);
    const auto mid = SceneLODSystem::Select(input, group, &histories[0]);
    EXPECT_TRUE(mid.isCrossFading);
    EXPECT_NEAR(mid.transitionProgress, 0.5f, 1e-4f);
}

TEST(SceneLODTests, CrossFadeCompletesAfterFadeDuration)
{
    auto group = MakeThreeLevelGroup();
    for (auto& level : group.levels)
        level.fadeDurationSeconds = 0.2f;

    // A running transition with the clock already at the fade duration.
    LODSelectionHistory history;
    history.hasSelection = true;
    history.selectedLOD = 1u;
    history.previousLOD = 0u;
    history.isTransitioning = true;
    history.transitionAgeSeconds = 0.2f;

    SceneLODViewInput input;
    input.cameraPosition = {0.0f, 0.0f, 0.0f};

    std::vector<LODSelectionHistory> histories { history };

    // Selecting again without changing level lets the elapsed time finish the fade.
    const auto result = SceneLODSystem::Select(input, group, &histories[0]);
    EXPECT_FALSE(result.isCrossFading) << "A fade at or past its duration is complete.";
    EXPECT_FALSE(histories[0].isTransitioning);

    // AdvanceTransitions accumulates elapsed time but never rewinds it.
    histories[0].isTransitioning = true;
    histories[0].transitionAgeSeconds = 0.0f;
    SceneLODSystem::AdvanceTransitions(histories, 0.1f);
    EXPECT_NEAR(histories[0].transitionAgeSeconds, 0.1f, 1e-5f);

    // A non-positive delta must not advance anything.
    SceneLODSystem::AdvanceTransitions(histories, 0.0f);
    EXPECT_NEAR(histories[0].transitionAgeSeconds, 0.1f, 1e-5f);
}

TEST(SceneLODTests, CrossFadeIsSkippedWhenFadeDurationIsZero)
{
    auto group = MakeThreeLevelGroup();
    for (auto& level : group.levels)
        level.fadeDurationSeconds = 0.0f;

    LODSelectionHistory history;
    history.hasSelection = true;
    history.selectedLOD = 1u;

    SceneLODViewInput input;
    input.cameraPosition = {0.0f, 0.0f, 0.0f};

    const auto result = SceneLODSystem::Select(input, group, &history);

    EXPECT_FALSE(result.isCrossFading)
        << "Zero fade duration must keep the instant switch, as before.";
}
