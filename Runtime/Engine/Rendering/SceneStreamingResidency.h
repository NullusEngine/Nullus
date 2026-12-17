#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "EngineDef.h"
#include "Rendering/Data/FrameInfo.h"
#include "Rendering/LargeSceneSettings.h"
#include "Rendering/RenderScene.h"

namespace NLS::Engine
{
	struct NLS_ENGINE_API ScenePrimitiveHandleStableHash
	{
		[[nodiscard]] size_t operator()(const ScenePrimitiveHandle& handle) const noexcept;
	};

	struct NLS_ENGINE_API RepresentationResidencySnapshot
	{
		std::vector<ScenePrimitiveHandle> readyPrimitiveResources;
		std::vector<ScenePrimitiveHandle> readyHLODProxyResources;
		std::vector<ScenePrimitiveHandle> fallbackPrimitiveResources;
		std::vector<ScenePrimitiveHandle> notResidentResources;
		std::unordered_set<ScenePrimitiveHandle, ScenePrimitiveHandleStableHash> readyPrimitiveResourceSet;
		std::unordered_set<ScenePrimitiveHandle, ScenePrimitiveHandleStableHash> readyHLODProxyResourceSet;
		std::unordered_set<ScenePrimitiveHandle, ScenePrimitiveHandleStableHash> fallbackPrimitiveResourceSet;
		std::unordered_set<ScenePrimitiveHandle, ScenePrimitiveHandleStableHash> notResidentResourceSet;

		void MarkReady(ScenePrimitiveHandle handle);
		void MarkHLODProxyReady(ScenePrimitiveHandle handle);
		void MarkFallback(ScenePrimitiveHandle handle);
		void MarkNotResident(ScenePrimitiveHandle handle);

		[[nodiscard]] bool IsReady(ScenePrimitiveHandle handle) const;
		[[nodiscard]] bool IsHLODProxyReady(ScenePrimitiveHandle handle) const;
		[[nodiscard]] bool HasFallback(ScenePrimitiveHandle handle) const;
		[[nodiscard]] bool IsNotResident(ScenePrimitiveHandle handle) const;
	};

	enum class StreamingDependencySource : uint8_t
	{
		Visibility,
		LOD,
		HLOD,
		EditorSelection,
		Import,
		Validation
	};

	enum class StreamingResourceType : uint8_t
	{
		Mesh,
		Material,
		Texture,
		HLODProxy,
		SceneCell,
		Placeholder
	};

	enum class ResidencyTicketState : uint8_t
	{
		Requested,
		LoadingCpu,
		PendingGpuUpload,
		Resident,
		VisibleResident,
		CancelPending,
		EvictPending,
		Evicted
	};

	struct NLS_ENGINE_API StreamingResourceDependency
	{
		uint64_t dependencyId = 0u;
		StreamingDependencySource source = StreamingDependencySource::Visibility;
		StreamingResourceType resourceType = StreamingResourceType::Mesh;
		std::string artifactId;
		uint64_t cpuBytes = 0u;
		uint64_t gpuBytes = 0u;
		uint64_t ioBytes = 0u;
		uint64_t gpuUploadBytes = 0u;
		uint64_t cpuCommitUs = 0u;
		uint32_t priority = 0u;
		bool requiredForVisibleRepresentation = false;
		std::vector<uint64_t> childDependencyIds;
		std::optional<uint64_t> fallbackDependencyId;

		[[nodiscard]] bool IsValid() const { return dependencyId != 0u; }

		// Lets callers re-register the same dependency every frame without
		// disturbing residency bookkeeping or invalidating cached plans.
		bool operator==(const StreamingResourceDependency&) const = default;
	};

	struct NLS_ENGINE_API ResidencyTicket
	{
		uint64_t ticketId = 0u;
		uint64_t dependencyId = 0u;
		uint32_t priority = 0u;
		ResidencyTicketState state = ResidencyTicketState::Requested;
		uint64_t requestFrame = 0u;
		uint64_t lastInterestFrame = 0u;
		uint32_t pinCount = 0u;
		std::string cancelReason;
		uint32_t coalescedRequestCount = 0u;
	};

	struct NLS_ENGINE_API StreamingResidencyPlanInput
	{
		uint64_t frameSerial = 0u;
		std::vector<ScenePrimitiveHandle> visiblePrimitiveHandles;
		std::vector<ScenePrimitiveHandle> representationStreamingInterest;
	};

	struct NLS_ENGINE_API StreamingResidencyFramePins
	{
		std::vector<uint64_t> pinnedDependencyIds;
	};

	struct NLS_ENGINE_API StreamingResidencyPlan
	{
		struct PrimitiveDependencyBinding
		{
			ScenePrimitiveHandle primitive;
			uint64_t dependencyId = 0u;
		};

		std::vector<StreamingResourceDependency> dependencyClosure;
		std::vector<ResidencyTicket> tickets;
		std::vector<PrimitiveDependencyBinding> primitiveDependencyBindings;
		NLS::Render::LargeSceneTelemetry telemetry;

		[[nodiscard]] const ResidencyTicket* FindTicket(uint64_t dependencyId) const;
	};

	struct NLS_ENGINE_API StreamingCommitResult
	{
		std::vector<ResidencyTicket> tickets;
		NLS::Render::LargeSceneTelemetry telemetry;
		bool cpuBudgetExhausted = false;
		bool ioBudgetExhausted = false;
		bool gpuUploadBudgetExhausted = false;
		bool cpuMemoryBudgetExhausted = false;
		bool gpuMemoryBudgetExhausted = false;

		[[nodiscard]] const ResidencyTicket* FindTicket(uint64_t dependencyId) const;
	};

	class NLS_ENGINE_API SceneStreamingResidency
	{
	public:
		void RegisterDependency(const StreamingResourceDependency& dependency);
		void RegisterPrimitiveDependency(ScenePrimitiveHandle primitive, uint64_t dependencyId);
		// Returns the stored dependency so callers can decide whether an
		// already-registered id already carries the payload they need. Returns
		// nullptr when the id is unknown.
		[[nodiscard]] const StreamingResourceDependency* TryGetDependency(uint64_t dependencyId) const;

		// Returns member-backed storage so the cached dependency closure is not
		// re-copied (artifact ids included) on every frame.
		[[nodiscard]] const StreamingResidencyPlan& Plan(
			const StreamingResidencyPlanInput& input,
			const LargeSceneSettings& settings);
		[[nodiscard]] const StreamingCommitResult& Commit(
			const StreamingResidencyPlan& plan,
			const LargeSceneSettings& settings,
			const StreamingResidencyFramePins& framePins);

        /**
         * @brief Captures the current state of the primitives in the latest residency plan.
         * @return A snapshot independent of subsequent requests and evictions.
         */
        [[nodiscard]] RepresentationResidencySnapshot BuildRepresentationSnapshot() const;

        /**
         * @brief Identifies the primitive bindings and readiness used by the current snapshot.
         * @return Revision local to this residency tracker, independent of frame age and priority.
         */
        [[nodiscard]] uint64_t GetRepresentationRevision() const noexcept
        {
            return m_representationRevision;
        }

    private:
        struct RegisteredDependency
        {
            StreamingResourceDependency resource;
            uint64_t planRevision = 0u;
            size_t planIndex = 0u;
        };

        struct PrimitiveDependencies
        {
            std::vector<uint64_t> ids;
            uint64_t planRevision = 0u;
        };
        StreamingResidencyPlan m_lastPlan;
		bool m_hasCachedPlanInterest = false;
		std::vector<ScenePrimitiveHandle> m_cachedVisiblePrimitiveHandles;
		std::vector<ScenePrimitiveHandle> m_cachedRepresentationStreamingInterest;
        uint64_t m_planRevision = 0u;
        uint64_t m_representationRevision = 1u;
        std::vector<uint32_t> m_requestCounts;
        StreamingCommitResult m_lastCommitResult;
        void AppendDependencyClosure(uint64_t dependencyId, bool directRequest);
        ResidencyTicket& GetOrCreateTicket(
			uint64_t dependencyId,
			uint32_t basePriority,
			uint64_t frameSerial,
			uint32_t coalescedRequestCount);
		[[nodiscard]] uint32_t ComputeAgedPriority(const ResidencyTicket& ticket, uint32_t basePriority, uint64_t frameSerial) const;
		[[nodiscard]] bool IsDependencyPinned(uint64_t dependencyId, const StreamingResidencyFramePins& framePins) const;
		void SetTicketState(
			ResidencyTicket& ticket,
			const StreamingResourceDependency& dependency,
			ResidencyTicketState state);
        void ApplyMemoryBudgetEviction(
            const StreamingResidencyPlan& plan,
            const LargeSceneSettings& settings,
            const StreamingResidencyFramePins& framePins,
            std::vector<const ResidencyTicket*>& resultTickets,
            StreamingCommitResult& result);

        std::unordered_map<uint64_t, RegisteredDependency> dependencies;
        std::unordered_map<ScenePrimitiveHandle, PrimitiveDependencies, ScenePrimitiveHandleStableHash> dependencyIdsByPrimitive;
        std::unordered_map<uint64_t, ResidencyTicket> tickets;
		std::unordered_set<uint64_t> residentDependencyIds;
		uint64_t residentCpuBytes = 0u;
		uint64_t residentGpuBytes = 0u;
		uint64_t requestedCpuBytes = 0u;
		uint64_t requestedGpuBytes = 0u;
		uint64_t nextTicketId = 1u;
	};
}
