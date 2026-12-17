#pragma once
#include <cstdint>

namespace NLS::Render
{
// T7: how a native surface (VkSurfaceKHR et al.) is retired, kept separate from how the DEVICE is
// retired.
//
// Why two policies and not one
// ----------------------------
// The Vulkan backend currently keeps its VkInstance and VkDevice alive until process exit, on
// purpose (see VulkanExplicitDeviceFactory.cpp:4646-4652). Before this header there was no way to
// express "the surface is disposable but the device is not", so a surface created for a window
// that closed had no retirement path at all, and three of the four `vkDestroySurfaceKHR` call
// sites in the file are error paths -- the success path never destroys.
//
// Coupling those two lifetimes into one enum is what produced that gap. They are now separate
// types, and the contract's rule is expressible: a NEW surface must use ExplicitDestroy, and
// ProcessLifetime is reserved for the device and instance.

// How long a resource is permitted to live.
enum class RHIResourceLifetimePolicy : uint8_t
{
    // The resource must be destroyed explicitly before its owner goes away.
    ExplicitDestroy,
    // Deliberately kept until process exit. PERMITTED ONLY for the VkInstance and VkDevice, where
    // the driver's own teardown ordering is safer than a partial manual destroy. It must not be
    // used for a surface, swapchain or any resource a window owns.
    ProcessLifetime,
};

// How a native surface is retired. Deliberately excludes ProcessLifetime: that value was removed
// because a window's surface must be releasable when the window closes, and a surface has no
// process-wide state of its own to protect.
enum class SurfaceRetirePolicy : uint8_t
{
    // Destroy when the owning window goes away, in the documented order.
    ExplicitDestroy,
    // Owned by an external host (HarmonyOS/ArkUI, an embedded compositor). The engine must not
    // destroy the handle; it stops submitting, waits for GPU idle and returns a receipt.
    ExternalOwned,
};

// The ordered steps a surface teardown must follow. Encoded as a value so a test can assert the
// order rather than trusting a comment.
enum class SurfaceTeardownStep : uint8_t
{
    // 1. Destroy the swapchain that references the surface.
    DestroySwapchain,
    // 2. Wait for the device to be idle so no in-flight frame still references either.
    DeviceWaitIdle,
    // 3. Destroy the VkSurfaceKHR itself.
    DestroySurface,
    // 4. Hand the platform the released receipt, after which it may free the native handle.
    PublishReleasedReceipt,
    // 5. The external host frees the native handle (ExternalOwned only).
    PlatformReleasesNativeHandle,
};

// True when a resource with this lifetime policy may be created without an explicit destroy path.
constexpr bool AllowsImplicitRetirement(const RHIResourceLifetimePolicy policy)
{
    // ProcessLifetime is the ONLY implicit case, and only because the OS reclaims everything at
    // exit. Everything else needs a path.
    return policy == RHIResourceLifetimePolicy::ProcessLifetime;
}

// True when the surface owner is responsible for destroying the handle.
constexpr bool EngineOwnsSurface(const SurfaceRetirePolicy policy)
{
    return policy == SurfaceRetirePolicy::ExplicitDestroy;
}

// The number of teardown steps a policy requires. ExternalOwned stops before step 5, because the
// host frees the handle after the receipt.
constexpr uint8_t SurfaceTeardownStepCount(const SurfaceRetirePolicy policy)
{
    return policy == SurfaceRetirePolicy::ExplicitDestroy ? 4u : 3u;
}

// Compile-time guard for the contract's central rule: a surface must never be given the
// process-lifetime policy. This exists so the rule is a type-system error opportunity rather than
// a code-review note.
constexpr bool IsPermittedSurfaceLifetime(const RHIResourceLifetimePolicy policy)
{
    return policy == RHIResourceLifetimePolicy::ExplicitDestroy;
}

// ------------------------------------------------------------------------------------------------
// T8: the executable teardown sequence
// ------------------------------------------------------------------------------------------------
//
// Before this, the only `vkDestroySurfaceKHR` calls in VulkanExplicitDeviceFactory.cpp were on
// error paths (5878, 5941, 5980) -- a surface created for a window that later closed was never
// destroyed on the success path. The sequence below is the ordered plan that a real destroy must
// follow, expressed as data so a test can assert the order without a GPU.
//
// Why the order is what it is:
//   * `vkDestroySwapchainKHR` first: the swapchain references the surface, so destroying the
//     surface first would leave the swapchain holding a dangling handle for its own teardown.
//   * `vkDeviceWaitIdle` second: an in-flight submission may still reference the swapchain
//     images. Waiting after destroying the swapchain would be too late.
//   * `vkDestroySurfaceKHR` third: nothing else references it at this point.
//   * The receipt last: the platform must not free the native window handle until it knows the
//     surface is gone, or the driver would see a released HWND.

enum class SurfaceTeardownResult : uint8_t
{
    // All steps the policy requires completed.
    Completed,
    // The policy forbids the engine destroying the handle; nothing was touched.
    RefusedExternalOwned,
    // The surface was already gone; the sequence is a no-op rather than a double free.
    AlreadyReleased,
    // A step reported failure; the sequence stopped and the caller keeps the handle.
    FailedMidSequence,
};

// Whether a surface currently needs the sequence run.
struct SurfaceTeardownState
{
    bool surfaceHandleValid = false;
    bool swapchainHandleValid = false;
    // True once the released receipt has been published; a second run must not double-free.
    bool releasedReceiptPublished = false;
};

// The steps a concrete destroy executes, in order. Callers implement them against real Vulkan
// handles; the type below is only the plan.
struct SurfaceTeardownPlan
{
    bool destroySwapchain = false;
    bool deviceWaitIdle = false;
    bool destroySurface = false;
    bool publishReleasedReceipt = false;
    bool platformReleasesNativeHandle = false;
};

// Build the plan for a policy and current state. Pure function; no handles involved.
//
// An already-released surface yields an empty plan, which is what makes "destroy twice" safe
// rather than a double free -- the property the contract requires of an explicit-retire surface.
constexpr SurfaceTeardownPlan BuildSurfaceTeardownPlan(SurfaceRetirePolicy policy,
    const SurfaceTeardownState& state)
{
    SurfaceTeardownPlan plan;
    if (state.releasedReceiptPublished)
        return plan; // already done; every step stays false

    // The engine only destroys handles it owns.
    const bool engineOwns = EngineOwnsSurface(policy);
    if (!engineOwns)
        return plan; // external owner frees it; the engine has nothing to destroy

    plan.destroySwapchain = state.swapchainHandleValid;
    plan.deviceWaitIdle = true; // always: an idle device is a precondition, not a state test
    plan.destroySurface = state.surfaceHandleValid;
    plan.publishReleasedReceipt = true;
    plan.platformReleasesNativeHandle = false; // the platform frees it only for an external owner
    return plan;
}

// Count the steps a plan will execute, in order. Useful for asserting the plan is not empty.
constexpr uint8_t CountTeardownSteps(const SurfaceTeardownPlan& plan)
{
    uint8_t steps = 0u;
    if (plan.destroySwapchain) ++steps;
    if (plan.deviceWaitIdle) ++steps;
    if (plan.destroySurface) ++steps;
    if (plan.publishReleasedReceipt) ++steps;
    if (plan.platformReleasesNativeHandle) ++steps;
    return steps;
}

// Run the sequence over an abstract step executor. `step` returns false to stop the sequence.
//
// The abstraction is deliberate: the real implementation passes an executor that calls
// vkDestroySwapchainKHR / vkDeviceWaitIdle / vkDestroySurfaceKHR, while tests pass a recorder.
// The ordering claim is then tested on the plan, not on a machine with a GPU.
using SurfaceTeardownStepFn = bool (*)(SurfaceTeardownStep step, void* userData);

inline SurfaceTeardownResult ExecuteSurfaceTeardown(SurfaceRetirePolicy policy,
    const SurfaceTeardownState& state, SurfaceTeardownStepFn step, void* userData)
{
    if (state.releasedReceiptPublished)
        return SurfaceTeardownResult::AlreadyReleased;
    if (!EngineOwnsSurface(policy))
        return SurfaceTeardownResult::RefusedExternalOwned;

    const SurfaceTeardownPlan plan = BuildSurfaceTeardownPlan(policy, state);

    if (plan.destroySwapchain && !step(SurfaceTeardownStep::DestroySwapchain, userData))
        return SurfaceTeardownResult::FailedMidSequence;
    if (plan.deviceWaitIdle && !step(SurfaceTeardownStep::DeviceWaitIdle, userData))
        return SurfaceTeardownResult::FailedMidSequence;
    if (plan.destroySurface && !step(SurfaceTeardownStep::DestroySurface, userData))
        return SurfaceTeardownResult::FailedMidSequence;
    if (plan.publishReleasedReceipt && !step(SurfaceTeardownStep::PublishReleasedReceipt, userData))
        return SurfaceTeardownResult::FailedMidSequence;
    if (plan.platformReleasesNativeHandle && !step(SurfaceTeardownStep::PlatformReleasesNativeHandle, userData))
        return SurfaceTeardownResult::FailedMidSequence;

    return SurfaceTeardownResult::Completed;
}

} // namespace NLS::Render


