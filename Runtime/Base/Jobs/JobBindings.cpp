#include "Jobs/JobBindings.h"

#include "Jobs/JobSystem.h"

namespace
{
    constexpr uint32_t kBindingVersion = NLS_JOB_BINDING_VERSION;
    static_assert(NLS_JOB_PRIORITY_NORMAL == 0, "C ABI priority constants are part of the stable binding contract.");
    static_assert(NLS_JOB_PRIORITY_HIGH == 1, "C ABI priority constants are part of the stable binding contract.");
    static_assert(NLS_JOB_SAFETY_MAY_SYNC_WAIT == 0, "C ABI safety constants are part of the stable binding contract.");
    static_assert(
        NLS_JOB_SAFETY_GUARANTEED_NO_SYNC_WAIT == 1,
        "C ABI safety constants are part of the stable binding contract.");
    static_assert(
        static_cast<uint32_t>(NLS::Base::JobCompletionStatus::Count) == 5u,
        "Update C binding completion status mapping when native completion statuses change.");

    NLS::Base::JobHandle ToNativeHandle(const NLS_BindingJobHandle& handle)
    {
        return {handle.id, handle.generation};
    }

    void FromNativeHandle(const NLS::Base::JobHandle handle, NLS_BindingJobHandle& outHandle)
    {
        outHandle.structSize = sizeof(NLS_BindingJobHandle);
        outHandle.version = kBindingVersion;
        outHandle.id = handle.id;
        outHandle.generation = handle.generation;
        outHandle.reserved = 0u;
    }

    bool IsDefaultHandle(const NLS_BindingJobHandle& handle)
    {
        return handle.id == 0u && handle.generation == 0u;
    }

    bool IsAllZeroHandle(const NLS_BindingJobHandle& handle)
    {
        return handle.structSize == 0u &&
            handle.version == 0u &&
            handle.id == 0u &&
            handle.generation == 0u &&
            handle.reserved == 0u;
    }

    NLS_JobStatusCode ValidateHandleHeader(const NLS_BindingJobHandle& handle)
    {
        if (IsAllZeroHandle(handle))
            return NLS_JOB_STATUS_OK;

        if (handle.structSize != sizeof(NLS_BindingJobHandle) || handle.version != kBindingVersion)
            return NLS_JOB_STATUS_VERSION_MISMATCH;

        return NLS_JOB_STATUS_OK;
    }

    NLS_JobStatusCode ValidateDependency(const NLS_BindingJobHandle& handle)
    {
        const auto status = ValidateHandleHeader(handle);
        if (status != NLS_JOB_STATUS_OK)
            return status;

        if (!IsDefaultHandle(handle) &&
            !NLS::Base::IsKnownJobHandle(ToNativeHandle(handle)))
        {
            return NLS_JOB_STATUS_INVALID_HANDLE;
        }

        return NLS_JOB_STATUS_OK;
    }

    bool IsValidPriority(const uint32_t priority)
    {
        return priority == NLS_JOB_PRIORITY_NORMAL || priority == NLS_JOB_PRIORITY_HIGH;
    }

    bool IsValidSafetyPolicy(const uint32_t safetyPolicy)
    {
        return safetyPolicy == NLS_JOB_SAFETY_MAY_SYNC_WAIT ||
            safetyPolicy == NLS_JOB_SAFETY_GUARANTEED_NO_SYNC_WAIT;
    }

    NLS::Base::JobPriority ToPriority(const uint32_t priority)
    {
        return priority == NLS_JOB_PRIORITY_HIGH
            ? NLS::Base::JobPriority::High
            : NLS::Base::JobPriority::Normal;
    }

    NLS::Base::JobSafetyPolicy ToSafetyPolicy(const uint32_t safetyPolicy)
    {
        return safetyPolicy == NLS_JOB_SAFETY_GUARANTEED_NO_SYNC_WAIT
            ? NLS::Base::JobSafetyPolicy::GuaranteedNoSyncWait
            : NLS::Base::JobSafetyPolicy::MaySyncWait;
    }

    NLS_JobStatusCode ToBindingCompletionStatus(const NLS::Base::JobCompletionStatus status)
    {
        switch (status)
        {
        case NLS::Base::JobCompletionStatus::Succeeded:
            return NLS_JOB_STATUS_OK;
        case NLS::Base::JobCompletionStatus::Cancelled:
            return NLS_JOB_STATUS_CANCELLED;
        case NLS::Base::JobCompletionStatus::Failed:
        case NLS::Base::JobCompletionStatus::Pending:
            return NLS_JOB_STATUS_FAILED;
        case NLS::Base::JobCompletionStatus::Unknown:
            return NLS_JOB_STATUS_INVALID_HANDLE;
        case NLS::Base::JobCompletionStatus::Count:
            break;
        }
        return NLS_JOB_STATUS_INVALID_HANDLE;
    }

    bool IsTerminalCompletionStatus(const NLS::Base::JobCompletionStatus status)
    {
        return status == NLS::Base::JobCompletionStatus::Succeeded ||
            status == NLS::Base::JobCompletionStatus::Cancelled ||
            status == NLS::Base::JobCompletionStatus::Failed;
    }
}

NLS_JobStatusCode NLS_Jobs_GetWorkerCount(uint32_t* outWorkerCount)
{
    if (outWorkerCount == nullptr)
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    if (!NLS::Base::IsJobSystemInitialized())
        return NLS_JOB_STATUS_NOT_INITIALIZED;

    *outWorkerCount = NLS::Base::GetJobWorkerCount();
    return NLS_JOB_STATUS_OK;
}

NLS_JobStatusCode NLS_Jobs_Schedule(
    const NLS_BindingJobScheduleDesc* desc,
    NLS_BindingJobHandle* outHandle)
{
    if (desc == nullptr || outHandle == nullptr)
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    if (desc->structSize != sizeof(NLS_BindingJobScheduleDesc) || desc->version != kBindingVersion)
        return NLS_JOB_STATUS_VERSION_MISMATCH;

    if (desc->callback == nullptr)
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    if (!IsValidPriority(desc->priority) || !IsValidSafetyPolicy(desc->safetyPolicy))
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    if (!NLS::Base::IsJobSystemInitialized())
        return NLS_JOB_STATUS_NOT_INITIALIZED;

    const auto dependencyStatus = ValidateDependency(desc->dependency);
    if (dependencyStatus != NLS_JOB_STATUS_OK)
        return dependencyStatus;

    NLS::Base::JobScheduleDesc nativeDesc;
    nativeDesc.function = desc->callback;
    nativeDesc.userData = desc->userData;
    nativeDesc.dependency = ToNativeHandle(desc->dependency);
    nativeDesc.priority = ToPriority(desc->priority);
    nativeDesc.safetyPolicy = ToSafetyPolicy(desc->safetyPolicy);
    nativeDesc.debugName = desc->debugName;

    const auto handle = NLS::Base::ScheduleJob(nativeDesc);
    if (handle.id == 0u)
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    FromNativeHandle(handle, *outHandle);
    return NLS_JOB_STATUS_OK;
}

NLS_JobStatusCode NLS_Jobs_ScheduleForEach(
    const NLS_BindingForEachScheduleDesc* desc,
    NLS_BindingJobHandle* outHandle)
{
    if (desc == nullptr || outHandle == nullptr)
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    if (desc->structSize != sizeof(NLS_BindingForEachScheduleDesc) || desc->version != kBindingVersion)
        return NLS_JOB_STATUS_VERSION_MISMATCH;

    if (desc->callback == nullptr)
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    if (!IsValidPriority(desc->priority) || !IsValidSafetyPolicy(desc->safetyPolicy))
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    if (!NLS::Base::IsJobSystemInitialized())
        return NLS_JOB_STATUS_NOT_INITIALIZED;

    const auto dependencyStatus = ValidateDependency(desc->dependency);
    if (dependencyStatus != NLS_JOB_STATUS_OK)
        return dependencyStatus;

    if (desc->iterationCount == 0u)
    {
        FromNativeHandle({}, *outHandle);
        return NLS_JOB_STATUS_OK;
    }

    NLS::Base::JobForEachDesc nativeDesc;
    nativeDesc.function = desc->callback;
    nativeDesc.userData = desc->userData;
    nativeDesc.iterationCount = desc->iterationCount;
    nativeDesc.batchSize = desc->batchSize == 0u ? 1u : desc->batchSize;
    nativeDesc.combineFunction = desc->combineCallback;
    nativeDesc.dependency = ToNativeHandle(desc->dependency);
    nativeDesc.priority = ToPriority(desc->priority);
    nativeDesc.safetyPolicy = ToSafetyPolicy(desc->safetyPolicy);
    nativeDesc.debugName = desc->debugName;

    const auto handle = NLS::Base::ScheduleJobForEach(nativeDesc);
    if (handle.id == 0u)
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    FromNativeHandle(handle, *outHandle);
    return NLS_JOB_STATUS_OK;
}

NLS_JobStatusCode NLS_Jobs_IsCompleted(
    const NLS_BindingJobHandle* handle,
    uint32_t* outCompleted)
{
    if (handle == nullptr || outCompleted == nullptr)
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    const auto status = ValidateHandleHeader(*handle);
    if (status != NLS_JOB_STATUS_OK)
        return status;

    if (!IsDefaultHandle(*handle) && !NLS::Base::IsJobSystemInitialized())
        return NLS_JOB_STATUS_NOT_INITIALIZED;

    if (!IsDefaultHandle(*handle) &&
        !NLS::Base::IsKnownJobHandle(ToNativeHandle(*handle)))
    {
        return NLS_JOB_STATUS_INVALID_HANDLE;
    }

    *outCompleted = NLS::Base::IsCompleted(ToNativeHandle(*handle)) ? 1u : 0u;
    return NLS_JOB_STATUS_OK;
}

NLS_JobStatusCode NLS_Jobs_Complete(NLS_BindingJobHandle* handle)
{
    if (handle == nullptr)
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    const auto status = ValidateHandleHeader(*handle);
    if (status != NLS_JOB_STATUS_OK)
        return status;

    if (IsDefaultHandle(*handle))
        return NLS_JOB_STATUS_OK;

    if (!NLS::Base::IsJobSystemInitialized())
        return NLS_JOB_STATUS_NOT_INITIALIZED;

    auto nativeHandle = ToNativeHandle(*handle);
    if (!NLS::Base::IsKnownJobHandle(nativeHandle))
        return NLS_JOB_STATUS_INVALID_HANDLE;

    NLS::Base::CompleteNoClear(nativeHandle);
    const auto completionStatus = NLS::Base::GetJobCompletionStatus(nativeHandle);
    if (IsTerminalCompletionStatus(completionStatus))
    {
        nativeHandle = {};
        FromNativeHandle(nativeHandle, *handle);
    }
    return ToBindingCompletionStatus(completionStatus);
}

NLS_JobStatusCode NLS_Jobs_ClearWithoutSync(NLS_BindingJobHandle* handle)
{
    if (handle == nullptr)
        return NLS_JOB_STATUS_INVALID_ARGUMENT;

    const auto status = ValidateHandleHeader(*handle);
    if (status != NLS_JOB_STATUS_OK)
        return status;

    if (IsDefaultHandle(*handle))
        return NLS_JOB_STATUS_OK;

    if (!NLS::Base::IsJobSystemInitialized())
        return NLS_JOB_STATUS_NOT_INITIALIZED;

    auto nativeHandle = ToNativeHandle(*handle);
    if (!NLS::Base::IsKnownJobHandle(nativeHandle))
        return NLS_JOB_STATUS_INVALID_HANDLE;

    NLS::Base::ClearWithoutSync(nativeHandle);
    FromNativeHandle(nativeHandle, *handle);
    return NLS_JOB_STATUS_OK;
}
