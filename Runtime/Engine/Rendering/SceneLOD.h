#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include <Math/Vector3.h>

#include "EngineDef.h"
#include "Rendering/RenderScene.h"

namespace NLS::Engine
{
	struct LODLevelRecord
	{
		float screenRelativeThreshold = 0.0f;
		std::vector<ScenePrimitiveHandle> primitiveHandles;
		float fadeDurationSeconds = 0.0f;
		bool resident = true;
	};

	struct LODGroupRecord
	{
		SceneLODGroupHandle groupHandle;
		std::vector<LODLevelRecord> levels;
		float hysteresis = 0.0f;
		Maths::Vector3 worldReferencePoint {};
		float worldSize = 1.0f;
		float boundsSphereRadius = 0.0f;
		uint32_t minLOD = 0u;
		uint32_t maxLOD = (std::numeric_limits<uint32_t>::max)();
		std::optional<uint32_t> forcedLOD;
		bool selectsMeshLOD = false;
	};

	struct SceneLODViewInput
	{
		Maths::Vector3 cameraPosition {};
		float lodBias = 1.0f;
		float verticalFovRadians = 0.0f;
	};

	struct LODSelectionHistory
	{
		bool hasSelection = false;
		uint32_t selectedLOD = 0u;
		// Level that was displayed before the current selection, used to cross-fade
		// instead of popping instantly. Reset when the transition completes.
		uint32_t previousLOD = 0u;
		float transitionAgeSeconds = 0.0f;
		bool isTransitioning = false;
	};

	// Residency probe for one LOD level. Returning false means the level's mesh is
	// not resident yet, so Select may substitute a currently-resident level instead
	// of drawing something the streaming system has not uploaded.
	// Implemented as a callback so SceneLOD does not have to include the streaming
	// header, which itself depends on RenderScene.h.
	struct LODResidencyProbe
	{
		const void* context = nullptr;
		bool (*isResident)(const void* context, const ScenePrimitiveHandle& handle) = nullptr;

		[[nodiscard]] bool IsValid() const { return context != nullptr && isResident != nullptr; }
		[[nodiscard]] bool IsResident(const ScenePrimitiveHandle& handle) const
		{
			return !IsValid() || isResident(context, handle);
		}
	};

	struct LODSelectionResult
	{
		uint32_t selectedLOD = 0u;
		std::vector<ScenePrimitiveHandle> activePrimitiveHandles;
		float screenRelativeSize = 0.0f;
		// Dithered LOD transition. While transitioning, the renderer draws the
		// previous level with fade-out coverage and the new level with the matching
		// complement, so the switch dissolves instead of popping.
		bool isCrossFading = false;
		uint32_t transitionFromLOD = 0u;
		uint32_t transitionToLOD = 0u;
		// 0 = fully previous level, 1 = fully new level.
		float transitionProgress = 1.0f;
		bool usedHysteresis = false;
		bool usedForcedLOD = false;
		bool usedLODConstraint = false;
		bool usedResidencyFallback = false;
	};

	class NLS_ENGINE_API SceneLODSystem
	{
	public:
        /**
         * @brief Resolves the active level and transition without copying the group's primitive handles.
         * @param input Current view and selection bias.
         * @param group Levels to evaluate.
         * @param history Optional per-view hysteresis and transition state.
         * @param residency Current resource availability.
         * @param result Reusable decision storage. Read members from the selected level of a non-empty group.
         */
        static void SelectLevel(const SceneLODViewInput& input,
                                const LODGroupRecord& group,
                                LODSelectionHistory* history,
                                const LODResidencyProbe& residency,
                                LODSelectionResult& result);
        [[nodiscard]] static LODSelectionResult Select(
			const SceneLODViewInput& input,
			const LODGroupRecord& group,
			LODSelectionHistory* history,
			const LODResidencyProbe& residency = {});

		// Advances the history's cross-fade timer. Call once per view per frame.
		// Histories without a pending transition are left untouched.
		static void AdvanceTransitions(
			std::vector<LODSelectionHistory>& histories,
			const float deltaSeconds);
	};
}
