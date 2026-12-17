#include "Rendering/SceneStreamingResidency.h"

#include <algorithm>
#include <limits>

namespace NLS::Engine
{
namespace
{
	void AddUnique(
		std::vector<ScenePrimitiveHandle>& handles,
		std::unordered_set<ScenePrimitiveHandle, ScenePrimitiveHandleStableHash>& handleSet,
		const ScenePrimitiveHandle handle)
	{
		if (!handle.IsValid())
			return;
		if (handleSet.insert(handle).second)
			handles.push_back(handle);
	}

	void RemoveValue(
		std::vector<ScenePrimitiveHandle>& handles,
		std::unordered_set<ScenePrimitiveHandle, ScenePrimitiveHandleStableHash>& handleSet,
		const ScenePrimitiveHandle handle)
	{
		if (!handle.IsValid() || handleSet.erase(handle) == 0u)
			return;

		handles.erase(
			std::remove(handles.begin(), handles.end(), handle),
			handles.end());
	}

	template <typename T>
	bool ContainsValue(const std::vector<T>& values, const T& value)
	{
		return std::find(values.begin(), values.end(), value) != values.end();
	}

	void AccumulateRequestedBytes(
		const StreamingResourceDependency& dependency,
		NLS::Render::LargeSceneTelemetry& telemetry)
	{
		telemetry.requestedCpuBytes += dependency.cpuBytes;
		telemetry.requestedGpuBytes += dependency.gpuBytes;
	}

	void AccumulateResidentBytes(
		const StreamingResourceDependency& dependency,
		NLS::Render::LargeSceneTelemetry& telemetry)
	{
		telemetry.residentCpuBytes += dependency.cpuBytes;
		telemetry.residentGpuBytes += dependency.gpuBytes;
	}

	bool IsResidentState(const ResidencyTicketState state)
	{
		return state == ResidencyTicketState::Resident ||
			state == ResidencyTicketState::VisibleResident;
	}

	void SaturatingSubtract(uint64_t& value, const uint64_t amount)
	{
		value = value > amount ? value - amount : 0u;
	}
}

size_t ScenePrimitiveHandleStableHash::operator()(
	const ScenePrimitiveHandle& handle) const noexcept
{
	auto hash = static_cast<size_t>(handle.sceneId);
	hash ^= static_cast<size_t>(handle.index) + 0x9e3779b97f4a7c15ull + (hash << 6u) + (hash >> 2u);
	hash ^= static_cast<size_t>(handle.generation) + 0x9e3779b97f4a7c15ull + (hash << 6u) + (hash >> 2u);
	return hash;
}

void RepresentationResidencySnapshot::MarkReady(const ScenePrimitiveHandle handle)
{
	RemoveValue(notResidentResources, notResidentResourceSet, handle);
	RemoveValue(fallbackPrimitiveResources, fallbackPrimitiveResourceSet, handle);
	RemoveValue(readyHLODProxyResources, readyHLODProxyResourceSet, handle);
	AddUnique(readyPrimitiveResources, readyPrimitiveResourceSet, handle);
}

void RepresentationResidencySnapshot::MarkHLODProxyReady(const ScenePrimitiveHandle handle)
{
	RemoveValue(notResidentResources, notResidentResourceSet, handle);
	RemoveValue(fallbackPrimitiveResources, fallbackPrimitiveResourceSet, handle);
	AddUnique(readyHLODProxyResources, readyHLODProxyResourceSet, handle);
	AddUnique(readyPrimitiveResources, readyPrimitiveResourceSet, handle);
}

void RepresentationResidencySnapshot::MarkFallback(const ScenePrimitiveHandle handle)
{
	RemoveValue(notResidentResources, notResidentResourceSet, handle);
	RemoveValue(readyPrimitiveResources, readyPrimitiveResourceSet, handle);
	RemoveValue(readyHLODProxyResources, readyHLODProxyResourceSet, handle);
	AddUnique(fallbackPrimitiveResources, fallbackPrimitiveResourceSet, handle);
}

void RepresentationResidencySnapshot::MarkNotResident(const ScenePrimitiveHandle handle)
{
	RemoveValue(readyPrimitiveResources, readyPrimitiveResourceSet, handle);
	RemoveValue(readyHLODProxyResources, readyHLODProxyResourceSet, handle);
	RemoveValue(fallbackPrimitiveResources, fallbackPrimitiveResourceSet, handle);
	AddUnique(notResidentResources, notResidentResourceSet, handle);
}

bool RepresentationResidencySnapshot::IsReady(const ScenePrimitiveHandle handle) const
{
	return readyPrimitiveResourceSet.find(handle) != readyPrimitiveResourceSet.end();
}

bool RepresentationResidencySnapshot::IsHLODProxyReady(const ScenePrimitiveHandle handle) const
{
	return readyHLODProxyResourceSet.find(handle) != readyHLODProxyResourceSet.end();
}

bool RepresentationResidencySnapshot::HasFallback(const ScenePrimitiveHandle handle) const
{
	return fallbackPrimitiveResourceSet.find(handle) != fallbackPrimitiveResourceSet.end();
}

bool RepresentationResidencySnapshot::IsNotResident(const ScenePrimitiveHandle handle) const
{
	return notResidentResourceSet.find(handle) != notResidentResourceSet.end();
}

const ResidencyTicket* StreamingResidencyPlan::FindTicket(const uint64_t dependencyId) const
{
	const auto ticketIt = std::find_if(
		tickets.begin(),
		tickets.end(),
		[dependencyId](const ResidencyTicket& ticket)
		{
			return ticket.dependencyId == dependencyId;
		});
	return ticketIt == tickets.end() ? nullptr : &*ticketIt;
}

const ResidencyTicket* StreamingCommitResult::FindTicket(const uint64_t dependencyId) const
{
	const auto ticketIt = std::find_if(
		tickets.begin(),
		tickets.end(),
		[dependencyId](const ResidencyTicket& ticket)
		{
			return ticket.dependencyId == dependencyId;
		});
	return ticketIt == tickets.end() ? nullptr : &*ticketIt;
}

void SceneStreamingResidency::RegisterDependency(const StreamingResourceDependency& dependency)
{
	if (!dependency.IsValid())
		return;

	const auto existingDependencyIt = dependencies.find(dependency.dependencyId);
	// Runtime streaming re-registers every visible primitive each frame. When the
	// payload is unchanged this must be a no-op: the cached plan stays valid and
	// the residency byte counters are not churned.
    if (existingDependencyIt != dependencies.end() && existingDependencyIt->second.resource == dependency)
    {
        return;
    }

    // A changed dependency (or a new child/fallback edge) invalidates the cached
	// closure derived from the previous registrations.
	m_hasCachedPlanInterest = false;
	const auto ticketIt = tickets.find(dependency.dependencyId);
	if (existingDependencyIt != dependencies.end() && ticketIt != tickets.end())
	{
        const auto& existingDependency = existingDependencyIt->second.resource;
        if (IsResidentState(ticketIt->second.state))
        {
			SaturatingSubtract(residentCpuBytes, existingDependency.cpuBytes);
			SaturatingSubtract(residentGpuBytes, existingDependency.gpuBytes);
			residentCpuBytes += dependency.cpuBytes;
			residentGpuBytes += dependency.gpuBytes;
		}
		else
		{
			SaturatingSubtract(requestedCpuBytes, existingDependency.cpuBytes);
			SaturatingSubtract(requestedGpuBytes, existingDependency.gpuBytes);
			requestedCpuBytes += dependency.cpuBytes;
			requestedGpuBytes += dependency.gpuBytes;
		}
	}
    dependencies[dependency.dependencyId].resource = dependency;
    ++m_representationRevision;
}

const StreamingResourceDependency* SceneStreamingResidency::TryGetDependency(
	const uint64_t dependencyId) const
{
	const auto found = dependencies.find(dependencyId);
    return found == dependencies.end() ? nullptr : &found->second.resource;
}

void SceneStreamingResidency::RegisterPrimitiveDependency(
	const ScenePrimitiveHandle primitive,
	const uint64_t dependencyId)
{
	if (!primitive.IsValid() || dependencyId == 0u)
		return;

    auto& ids = dependencyIdsByPrimitive[primitive].ids;
    if (std::find(ids.begin(), ids.end(), dependencyId) != ids.end())
        return;
    ids.push_back(dependencyId);
    m_hasCachedPlanInterest = false;
}

const StreamingResidencyPlan& SceneStreamingResidency::Plan(
	const StreamingResidencyPlanInput& input,
	const LargeSceneSettings& settings)
{
	(void)settings;

    // The closure is reusable, but ticket priority and age advance on every frame.
    const bool closureUnchanged = m_hasCachedPlanInterest && m_cachedVisiblePrimitiveHandles == input.visiblePrimitiveHandles && m_cachedRepresentationStreamingInterest == input.representationStreamingInterest;

    if (!closureUnchanged)
	{
		m_lastPlan.primitiveDependencyBindings.clear();
        m_requestCounts.clear();
        ++m_planRevision;
        ++m_representationRevision;

        auto recordPrimitiveInterest = [&](const ScenePrimitiveHandle primitive)
        {
			if (!primitive.IsValid())
				return;
			const auto dependenciesIt = dependencyIdsByPrimitive.find(primitive);
			if (dependenciesIt == dependencyIdsByPrimitive.end())
				return;

            auto& bindings = dependenciesIt->second;
            const bool firstVisit = bindings.planRevision != m_planRevision;
            bindings.planRevision = m_planRevision;
            for (const auto dependencyId : bindings.ids)
            {
                if (firstVisit)
                    m_lastPlan.primitiveDependencyBindings.push_back({primitive, dependencyId});
                AppendDependencyClosure(dependencyId, true);
            }
        };

        for (const auto primitive : input.visiblePrimitiveHandles)
			recordPrimitiveInterest(primitive);
		for (const auto primitive : input.representationStreamingInterest)
			recordPrimitiveInterest(primitive);

        m_lastPlan.dependencyClosure.resize(m_requestCounts.size());
        m_cachedVisiblePrimitiveHandles = input.visiblePrimitiveHandles;
		m_cachedRepresentationStreamingInterest = input.representationStreamingInterest;
		m_hasCachedPlanInterest = true;
	}

    m_lastPlan.tickets.resize(m_lastPlan.dependencyClosure.size());
    m_lastPlan.telemetry = {};
    for (size_t i = 0; i < m_lastPlan.dependencyClosure.size(); ++i)
    {
        const auto& dependency = m_lastPlan.dependencyClosure[i];
        const uint32_t requestCount = std::max(1u, m_requestCounts[i]);
        auto& ticket = GetOrCreateTicket(
            dependency.dependencyId,
            dependency.priority,
            input.frameSerial,
            requestCount);
        ticket.priority = ComputeAgedPriority(ticket, dependency.priority, input.frameSerial);
        m_lastPlan.tickets[i] = ticket;
        AccumulateRequestedBytes(dependency, m_lastPlan.telemetry);
    }

    m_lastPlan.telemetry.streamingDependencyCount = static_cast<uint64_t>(m_lastPlan.dependencyClosure.size());
    m_lastPlan.telemetry.streamingRequestCount = static_cast<uint64_t>(m_lastPlan.tickets.size());
	m_lastPlan.telemetry.residencyTicketCount = tickets.size();
	return m_lastPlan;
}

const StreamingCommitResult& SceneStreamingResidency::Commit(
	const StreamingResidencyPlan& plan,
	const LargeSceneSettings& settings,
	const StreamingResidencyFramePins& framePins)
{
    StreamingCommitResult& result = m_lastCommitResult;
    std::vector<const ResidencyTicket*> resultTickets;
    resultTickets.reserve(plan.dependencyClosure.size());
    result.telemetry = {};
    result.cpuBudgetExhausted = false;
	result.ioBudgetExhausted = false;
	result.gpuUploadBudgetExhausted = false;
	result.cpuMemoryBudgetExhausted = false;
	result.gpuMemoryBudgetExhausted = false;
	uint64_t cpuUsedUs = 0u;
	uint64_t ioUsedBytes = 0u;
	uint64_t gpuUploadUsedBytes = 0u;

	for (const auto& dependency : plan.dependencyClosure)
	{
		auto ticketIt = tickets.find(dependency.dependencyId);
		if (ticketIt == tickets.end())
			continue;

		auto& ticket = ticketIt->second;
        ticket.pinCount = IsDependencyPinned(dependency.dependencyId, framePins) ? 1u : 0u;

        switch (ticket.state)
		{
		case ResidencyTicketState::Requested:
			if (cpuUsedUs + dependency.cpuCommitUs <= settings.streamingCpuBudgetUs &&
				ioUsedBytes + dependency.ioBytes <= settings.streamingIoBudgetBytes)
			{
				cpuUsedUs += dependency.cpuCommitUs;
				ioUsedBytes += dependency.ioBytes;
				SetTicketState(ticket, dependency, ResidencyTicketState::LoadingCpu);
			}
			else
			{
				result.cpuBudgetExhausted =
					cpuUsedUs + dependency.cpuCommitUs > settings.streamingCpuBudgetUs;
				result.ioBudgetExhausted =
					ioUsedBytes + dependency.ioBytes > settings.streamingIoBudgetBytes;
			}
			break;
		case ResidencyTicketState::LoadingCpu:
			SetTicketState(ticket, dependency, ResidencyTicketState::PendingGpuUpload);
			break;
		case ResidencyTicketState::PendingGpuUpload:
			if (gpuUploadUsedBytes + dependency.gpuUploadBytes <= settings.streamingGpuUploadBudgetBytes)
			{
				gpuUploadUsedBytes += dependency.gpuUploadBytes;
				SetTicketState(
					ticket,
					dependency,
					dependency.requiredForVisibleRepresentation
						? ResidencyTicketState::VisibleResident
						: ResidencyTicketState::Resident);
				++result.telemetry.streamingCommitCount;
			}
			else
			{
				result.gpuUploadBudgetExhausted = true;
			}
			break;
		case ResidencyTicketState::Resident:
			if (dependency.requiredForVisibleRepresentation)
				SetTicketState(ticket, dependency, ResidencyTicketState::VisibleResident);
			break;
		case ResidencyTicketState::EvictPending:
            if (ticket.pinCount == 0u)
                SetTicketState(ticket, dependency, ResidencyTicketState::Evicted);
			break;
		default:
			break;
		}

        resultTickets.push_back(&ticket);
    }

    ApplyMemoryBudgetEviction(plan, settings, framePins, resultTickets, result);
    // Eviction can revisit a ticket. Sort pointers by ID and copy each final state once.
    const auto byDependency = [](const ResidencyTicket* left, const ResidencyTicket* right)
    {
        return left->dependencyId < right->dependencyId;
    };
    if (!std::is_sorted(resultTickets.begin(), resultTickets.end(), byDependency))
        std::sort(resultTickets.begin(), resultTickets.end(), byDependency);
    const auto end = std::unique(resultTickets.begin(), resultTickets.end());
    result.tickets.resize(static_cast<size_t>(end - resultTickets.begin()));
    for (size_t i = 0; i < result.tickets.size(); ++i)
        result.tickets[i] = *resultTickets[i];
    result.telemetry.residencyTicketCount = tickets.size();
	result.telemetry.residentCpuBytes = residentCpuBytes;
	result.telemetry.residentGpuBytes = residentGpuBytes;
	result.telemetry.requestedCpuBytes = requestedCpuBytes;
	result.telemetry.requestedGpuBytes = requestedGpuBytes;
	return m_lastCommitResult;
}

RepresentationResidencySnapshot SceneStreamingResidency::BuildRepresentationSnapshot() const
{
    RepresentationResidencySnapshot snapshot;
    const auto& bindings = m_lastPlan.primitiveDependencyBindings;
    snapshot.readyPrimitiveResources.reserve(bindings.size());
    snapshot.readyPrimitiveResourceSet.reserve(bindings.size());
    for (const auto& binding : bindings)
    {
        const auto found = dependencies.find(binding.dependencyId);
        if (found == dependencies.end() || found->second.planRevision != m_planRevision)
            continue;
        const auto ticket = tickets.find(binding.dependencyId);
        if (ticket == tickets.end())
            continue;
        const auto& resource = found->second.resource;
        const auto state = ticket->second.state;
        if (!IsResidentState(state))
        {
            snapshot.MarkNotResident(binding.primitive);
            continue;
        }
        if (resource.source == StreamingDependencySource::HLOD || resource.resourceType == StreamingResourceType::HLODProxy)
            snapshot.MarkHLODProxyReady(binding.primitive);
        else
            snapshot.MarkReady(binding.primitive);
    }
    return snapshot;
}

void SceneStreamingResidency::AppendDependencyClosure(const uint64_t dependencyId, const bool directRequest)
{
    auto found = dependencies.find(dependencyId);
    if (found == dependencies.end())
        return;

    auto& entry = found->second;
    const bool firstVisit = entry.planRevision != m_planRevision;
    if (firstVisit)
    {
        entry.planRevision = m_planRevision;
        entry.planIndex = m_requestCounts.size();
        auto& closure = m_lastPlan.dependencyClosure;
        if (entry.planIndex == closure.size())
            closure.push_back(entry.resource);
        else if (closure[entry.planIndex] != entry.resource)
            closure[entry.planIndex] = entry.resource;
        m_requestCounts.push_back(0u);
    }
    if (directRequest)
        ++m_requestCounts[entry.planIndex];
    if (!firstVisit)
        return;

    for (const auto id : entry.resource.childDependencyIds)
        AppendDependencyClosure(id, false);
    if (entry.resource.fallbackDependencyId)
        AppendDependencyClosure(*entry.resource.fallbackDependencyId, false);
}

ResidencyTicket& SceneStreamingResidency::GetOrCreateTicket(
	const uint64_t dependencyId,
	const uint32_t basePriority,
	const uint64_t frameSerial,
	const uint32_t coalescedRequestCount)
{
    auto [ticketIt, inserted] = tickets.try_emplace(dependencyId);
    auto& ticket = ticketIt->second;
	if (inserted)
	{
		ticket.ticketId = nextTicketId++;
		ticket.dependencyId = dependencyId;
		ticket.priority = basePriority;
		ticket.state = ResidencyTicketState::Requested;
		ticket.requestFrame = frameSerial;
        if (const auto* dependency = TryGetDependency(dependencyId); dependency != nullptr)
        {
            requestedCpuBytes += dependency->cpuBytes;
			requestedGpuBytes += dependency->gpuBytes;
        }
    }
	ticket.lastInterestFrame = frameSerial;
	ticket.coalescedRequestCount = coalescedRequestCount;
	return ticket;
}

uint32_t SceneStreamingResidency::ComputeAgedPriority(
	const ResidencyTicket& ticket,
	const uint32_t basePriority,
	const uint64_t frameSerial) const
{
	const auto age = frameSerial > ticket.requestFrame ? frameSerial - ticket.requestFrame : 0u;
	const auto clampedAge = std::min<uint64_t>(age, std::numeric_limits<uint32_t>::max());
	return basePriority + static_cast<uint32_t>(clampedAge);
}

bool SceneStreamingResidency::IsDependencyPinned(
	const uint64_t dependencyId,
	const StreamingResidencyFramePins& framePins) const
{
	return ContainsValue(framePins.pinnedDependencyIds, dependencyId);
}

void SceneStreamingResidency::SetTicketState(
	ResidencyTicket& ticket,
	const StreamingResourceDependency& dependency,
	const ResidencyTicketState state)
{
	if (ticket.state == state)
		return;

	const auto wasResident = IsResidentState(ticket.state);
	const auto willBeResident = IsResidentState(state);
    if (wasResident != willBeResident)
    {
        ++m_representationRevision;
		if (wasResident)
		{
			SaturatingSubtract(residentCpuBytes, dependency.cpuBytes);
			SaturatingSubtract(residentGpuBytes, dependency.gpuBytes);
			requestedCpuBytes += dependency.cpuBytes;
			requestedGpuBytes += dependency.gpuBytes;
			residentDependencyIds.erase(dependency.dependencyId);
		}
		else
		{
			SaturatingSubtract(requestedCpuBytes, dependency.cpuBytes);
			SaturatingSubtract(requestedGpuBytes, dependency.gpuBytes);
			residentCpuBytes += dependency.cpuBytes;
			residentGpuBytes += dependency.gpuBytes;
			residentDependencyIds.insert(dependency.dependencyId);
		}
	}

	ticket.state = state;
}

void SceneStreamingResidency::ApplyMemoryBudgetEviction(
    const StreamingResidencyPlan& plan,
    const LargeSceneSettings& settings,
    const StreamingResidencyFramePins& framePins,
    std::vector<const ResidencyTicket*>& resultTickets,
    StreamingCommitResult& result)
{
	if (residentCpuBytes <= settings.streamingCpuMemoryBudgetBytes &&
		residentGpuBytes <= settings.streamingGpuMemoryBudgetBytes)
	{
		result.cpuMemoryBudgetExhausted = false;
		result.gpuMemoryBudgetExhausted = false;
		return;
	}

    std::unordered_set<uint64_t> currentInterest;
    for (const auto& dependency : plan.dependencyClosure)
        currentInterest.insert(dependency.dependencyId);

    const auto residentIds = std::vector<uint64_t>(
		residentDependencyIds.begin(),
		residentDependencyIds.end());
	for (const auto dependencyId : residentIds)
	{
		auto ticketIt = tickets.find(dependencyId);
		if (ticketIt == tickets.end() ||
			ticketIt->second.state != ResidencyTicketState::VisibleResident ||
			currentInterest.find(dependencyId) != currentInterest.end())
		{
			continue;
		}

        const auto* dependency = TryGetDependency(dependencyId);
        if (dependency == nullptr)
            continue;
		SetTicketState(ticketIt->second, *dependency, ResidencyTicketState::Resident);
	}

	std::vector<const StreamingResourceDependency*> evictionCandidates;
	evictionCandidates.reserve(residentDependencyIds.size());
	for (const auto dependencyId : residentDependencyIds)
	{
		if (IsDependencyPinned(dependencyId, framePins))
			continue;
        const auto* dependency = TryGetDependency(dependencyId);
        if (dependency == nullptr || !dependency->fallbackDependencyId.has_value())
            continue;
		const auto fallbackTicketIt = tickets.find(*dependency->fallbackDependencyId);
		if (fallbackTicketIt == tickets.end() || !IsResidentState(fallbackTicketIt->second.state))
			continue;
		evictionCandidates.push_back(dependency);
	}

	std::sort(
		evictionCandidates.begin(),
		evictionCandidates.end(),
		[this](const StreamingResourceDependency* left, const StreamingResourceDependency* right)
		{
			const auto leftTicket = tickets.find(left->dependencyId);
			const auto rightTicket = tickets.find(right->dependencyId);
			const auto leftInterest = leftTicket == tickets.end() ? 0u : leftTicket->second.lastInterestFrame;
			const auto rightInterest = rightTicket == tickets.end() ? 0u : rightTicket->second.lastInterestFrame;
			if (leftInterest != rightInterest)
				return leftInterest < rightInterest;
			if (left->priority != right->priority)
				return left->priority < right->priority;
			return left->dependencyId < right->dependencyId;
		});

	for (const auto* candidate : evictionCandidates)
	{
		if (residentCpuBytes <= settings.streamingCpuMemoryBudgetBytes &&
			residentGpuBytes <= settings.streamingGpuMemoryBudgetBytes)
		{
			break;
		}
		if (candidate == nullptr)
			continue;
		const auto& dependency = *candidate;
		auto ticketIt = tickets.find(dependency.dependencyId);
		if (ticketIt == tickets.end())
			continue;
		if (!IsResidentState(ticketIt->second.state))
			continue;

		SetTicketState(ticketIt->second, dependency, ResidencyTicketState::Evicted);
        resultTickets.push_back(&ticketIt->second);
        if (dependency.fallbackDependencyId.has_value())
		{
			const auto fallbackTicketIt = tickets.find(*dependency.fallbackDependencyId);
			if (fallbackTicketIt != tickets.end())
                resultTickets.push_back(&fallbackTicketIt->second);
        }
		++result.telemetry.streamingEvictCount;
	}

	result.cpuMemoryBudgetExhausted = residentCpuBytes > settings.streamingCpuMemoryBudgetBytes;
	result.gpuMemoryBudgetExhausted = residentGpuBytes > settings.streamingGpuMemoryBudgetBytes;
}
}
