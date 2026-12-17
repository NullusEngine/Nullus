#include "Rendering/SceneLOD.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace NLS::Engine
{
namespace
{
	uint32_t ClampLOD(const uint32_t lod, const size_t levelCount)
	{
		if (levelCount == 0u)
			return 0u;
		return std::min<uint32_t>(lod, static_cast<uint32_t>(levelCount - 1u));
	}

	float ComputeScreenRelativeSize(const SceneLODViewInput& input, const LODGroupRecord& group)
	{
		const auto distance = std::max(
			Maths::Vector3::Distance(input.cameraPosition, group.worldReferencePoint),
			std::numeric_limits<float>::epsilon());
		const auto bias = std::max(0.0f, input.lodBias);
		if (group.boundsSphereRadius > 0.0f && input.verticalFovRadians > 0.0f)
		{
			const auto halfFov = std::max(
				input.verticalFovRadians * 0.5f,
				std::numeric_limits<float>::epsilon());
			return std::max(
				0.0f,
				2.0f * group.boundsSphereRadius / distance / std::tan(halfFov)) * bias;
		}
		return std::max(0.0f, group.worldSize) / distance * bias;
	}

	uint32_t SelectByThreshold(const std::vector<LODLevelRecord>& levels, const float screenRelativeSize)
	{
		if (levels.empty())
			return 0u;

		for (size_t index = 0u; index < levels.size(); ++index)
		{
			if (screenRelativeSize >= levels[index].screenRelativeThreshold)
				return static_cast<uint32_t>(index);
		}
		return static_cast<uint32_t>(levels.size() - 1u);
	}

	uint32_t ApplyLODConstraints(
		const uint32_t selectedLOD,
		const LODGroupRecord& group,
		const size_t levelCount,
		bool& constrained)
	{
		if (levelCount == 0u)
			return 0u;

		const auto maxAvailable = static_cast<uint32_t>(levelCount - 1u);
		const auto minimum = std::min(group.minLOD, maxAvailable);
		const auto maximum = std::min(
			(std::max)(group.maxLOD, minimum),
			maxAvailable);
		const auto clamped = std::clamp(selectedLOD, minimum, maximum);
		constrained = constrained || clamped != selectedLOD;
		return clamped;
	}

	bool LevelIsResident(
		const LODLevelRecord& level,
		const LODResidencyProbe& residency)
	{
		// `resident` is the pre-computed flag. The probe, when supplied, refines it
		// with live streaming state for each handle belonging to this level.
		if (!level.resident)
			return false;
		if (!residency.IsValid())
			return true;
		for (const auto& handle : level.primitiveHandles)
		{
			if (residency.IsResident(handle))
				return true;
		}
		return false;
	}

	uint32_t ApplyResidencyFallback(
		const uint32_t selectedLOD,
		const std::vector<LODLevelRecord>& levels,
		const LODResidencyProbe& residency,
		bool& usedFallback)
	{
		if (LevelIsResident(levels[selectedLOD], residency))
			return selectedLOD;

		for (size_t index = selectedLOD + 1u; index < levels.size(); ++index)
		{
			if (LevelIsResident(levels[index], residency))
			{
				usedFallback = true;
				return static_cast<uint32_t>(index);
			}
		}
		for (size_t index = selectedLOD; index-- > 0u;)
		{
			if (LevelIsResident(levels[index], residency))
			{
				usedFallback = true;
				return static_cast<uint32_t>(index);
			}
		}
		return selectedLOD;
	}
}

LODSelectionResult SceneLODSystem::Select(
	const SceneLODViewInput& input,
	const LODGroupRecord& group,
	LODSelectionHistory* history,
	const LODResidencyProbe& residency)
{
	LODSelectionResult result;
    SelectLevel(input, group, history, residency, result);
    if (!group.levels.empty())
        result.activePrimitiveHandles = group.levels[result.selectedLOD].primitiveHandles;
    return result;
}

void SceneLODSystem::SelectLevel(const SceneLODViewInput& input,
                                 const LODGroupRecord& group,
                                 LODSelectionHistory* history,
                                 const LODResidencyProbe& residency,
                                 LODSelectionResult& result)
{
    static const LODSelectionResult defaults;
    result = defaults;
    result.screenRelativeSize = ComputeScreenRelativeSize(input, group);

	if (group.levels.empty())
        return;

	if (group.forcedLOD.has_value())
	{
		result.selectedLOD = ClampLOD(*group.forcedLOD, group.levels.size());
		result.usedForcedLOD = true;
	}
	else
	{
		result.selectedLOD = SelectByThreshold(group.levels, result.screenRelativeSize);
		if (history != nullptr &&
			history->hasSelection &&
			history->selectedLOD < group.levels.size())
		{
			const auto boundaryLOD = std::min(result.selectedLOD, history->selectedLOD);
			const auto boundaryThreshold = group.levels[boundaryLOD].screenRelativeThreshold;
			if (std::abs(result.screenRelativeSize - boundaryThreshold) <= group.hysteresis)
			{
				result.selectedLOD = history->selectedLOD;
				result.usedHysteresis = true;
			}
		}
	}
	result.selectedLOD = ApplyLODConstraints(
		result.selectedLOD,
		group,
		group.levels.size(),
		result.usedLODConstraint);
	result.selectedLOD = ApplyResidencyFallback(
		result.selectedLOD,
		group.levels,
		residency,
		result.usedResidencyFallback);

	// Cross-fade bookkeeping. A level change that survived constraints starts a
	// dithered transition; the fade duration comes from the incoming level.
	const bool canTransition =
		history != nullptr &&
		group.levels.size() > 1u &&
		group.levels[result.selectedLOD].fadeDurationSeconds > 0.0f;
	if (history != nullptr)
	{
		if (history->hasSelection && history->selectedLOD != result.selectedLOD)
		{
			history->previousLOD = history->selectedLOD;
			history->transitionAgeSeconds = 0.0f;
			history->isTransitioning = canTransition;
		}
		if (history->isTransitioning)
		{
			const float duration = group.levels[result.selectedLOD].fadeDurationSeconds;
			if (duration <= 0.0f || history->transitionAgeSeconds >= duration)
			{
				history->isTransitioning = false;
			}
			else
			{
				result.isCrossFading = true;
				result.transitionFromLOD = std::min<uint32_t>(
					history->previousLOD,
					static_cast<uint32_t>(group.levels.size() - 1u));
				result.transitionToLOD = result.selectedLOD;
				result.transitionProgress = std::clamp(
					history->transitionAgeSeconds / duration,
					0.0f,
					1.0f);
			}
		}
		history->hasSelection = true;
		history->selectedLOD = result.selectedLOD;
	}
}

void SceneLODSystem::AdvanceTransitions(
	std::vector<LODSelectionHistory>& histories,
	const float deltaSeconds)
{
	if (!(deltaSeconds > 0.0f))
		return;
	for (auto& history : histories)
	{
		if (!history.isTransitioning)
			continue;
		history.transitionAgeSeconds += deltaSeconds;
	}
}
}
