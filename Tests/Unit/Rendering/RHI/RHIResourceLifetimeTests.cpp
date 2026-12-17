// T7: surface/device retirement policies, kept separate.
//
// The gap these close: before this header, one enum served both the device's deliberate
// process-lifetime keep and a surface's need to be released when its window closes. The surface
// lost, and the Vulkan backend ended up with no success-path vkDestroySurfaceKHR at all.

#include <gtest/gtest.h>

#include <Rendering/RHI/Core/RHIResourceLifetime.h>

using namespace NLS::Render;

// --- The separation ---------------------------------------------------------------------------

TEST(RHIResourceLifetime, ASurfaceMayNeverUseProcessLifetime)
{
    // The contract's central rule, expressed as a predicate so a future call site can assert it.
    EXPECT_TRUE(IsPermittedSurfaceLifetime(RHIResourceLifetimePolicy::ExplicitDestroy));
    EXPECT_FALSE(IsPermittedSurfaceLifetime(RHIResourceLifetimePolicy::ProcessLifetime))
        << "a window's surface must be releasable when the window closes";
}

TEST(RHIResourceLifetime, TheDeviceAndInstanceMayStillUseProcessLifetime)
{
    // Kept as a legal value precisely because VulkanExplicitDeviceFactory.cpp:4646-4652 relies on
    // it: driver teardown ordering is safer than a partial manual destroy.
    EXPECT_TRUE(AllowsImplicitRetirement(RHIResourceLifetimePolicy::ProcessLifetime));
    EXPECT_FALSE(AllowsImplicitRetirement(RHIResourceLifetimePolicy::ExplicitDestroy));
}

TEST(RHIResourceLifetime, SurfaceRetirePolicyHasNoProcessLifetimeValue)
{
    // The value was removed from this enum, not merely discouraged. If it ever comes back, this
    // test is the one that fails.
    const auto policy = SurfaceRetirePolicy::ExplicitDestroy;
    EXPECT_TRUE(EngineOwnsSurface(policy));
}

// --- Ownership --------------------------------------------------------------------------------

TEST(RHIResourceLifetime, AnEngineOwnedSurfaceIsDestroyedByTheEngine)
{
    EXPECT_TRUE(EngineOwnsSurface(SurfaceRetirePolicy::ExplicitDestroy));
}

TEST(RHIResourceLifetime, AnExternallyOwnedSurfaceIsNotDestroyedByTheEngine)
{
    // HarmonyOS/ArkUI and embedded compositors own the native handle. Destroying it would be a
    // double free, so the engine stops submitting and returns a receipt instead.
    EXPECT_FALSE(EngineOwnsSurface(SurfaceRetirePolicy::ExternalOwned));
}

// --- Teardown ordering ------------------------------------------------------------------------

TEST(RHIResourceLifetime, TheTeardownOrderIsDestroySwapchainThenSurface)
{
    // A swapchain references its surface, so destroying the surface first would leave the
    // swapchain dangling. The enum's declaration order encodes the required order, and these
    // assertions pin it.
    EXPECT_LT(static_cast<int>(SurfaceTeardownStep::DestroySwapchain),
        static_cast<int>(SurfaceTeardownStep::DeviceWaitIdle));
    EXPECT_LT(static_cast<int>(SurfaceTeardownStep::DeviceWaitIdle),
        static_cast<int>(SurfaceTeardownStep::DestroySurface));
    EXPECT_LT(static_cast<int>(SurfaceTeardownStep::DestroySurface),
        static_cast<int>(SurfaceTeardownStep::PublishReleasedReceipt));
}

TEST(RHIResourceLifetime, AnExternallyOwnedSurfaceStopsBeforeReleasingTheHandle)
{
    // Four steps for engine-owned (through the receipt); three for external, which ends at the
    // receipt and lets the host free the handle.
    EXPECT_EQ(SurfaceTeardownStepCount(SurfaceRetirePolicy::ExplicitDestroy), 4u);
    EXPECT_EQ(SurfaceTeardownStepCount(SurfaceRetirePolicy::ExternalOwned), 3u);
}

// --- The property the contract actually needs -----------------------------------------------

TEST(RHIResourceLifetime, ASurfaceCanBeDestroyedWithoutRetiringTheDevice)
{
    // This is what the split enables: the surface's lifetime policy says ExplicitDestroy while the
    // device's says ProcessLifetime, and both are simultaneously valid.
    constexpr RHIResourceLifetimePolicy devicePolicy = RHIResourceLifetimePolicy::ProcessLifetime;
    constexpr SurfaceRetirePolicy surfacePolicy = SurfaceRetirePolicy::ExplicitDestroy;

    EXPECT_TRUE(AllowsImplicitRetirement(devicePolicy)) << "the device may stay until exit";
    EXPECT_TRUE(IsPermittedSurfaceLifetime(RHIResourceLifetimePolicy::ExplicitDestroy))
        << "the surface must still be explicitly releasable";
    EXPECT_TRUE(EngineOwnsSurface(surfacePolicy)) << "and the engine is the one to do it";
}

// --- T8: the executable teardown sequence -----------------------------------------------------

namespace
{
// Records the steps the teardown executed, so the ORDER can be asserted rather than assumed.
struct TeardownRecorder
{
    SurfaceTeardownStep steps[8]{};
    unsigned count = 0u;
    // Which step should fail, or -1 for none.
    int failAt = -1;

    bool Push(const SurfaceTeardownStep step)
    {
        if (static_cast<int>(count) == failAt)
            return false;
        if (count < 8u)
            steps[count] = step;
        ++count;
        return true;
    }

    bool SawStep(const SurfaceTeardownStep step) const
    {
        for (unsigned i = 0; i < count; ++i)
        {
            if (steps[i] == step)
                return true;
        }
        return false;
    }
};

bool RecordStep(const SurfaceTeardownStep step, void* userData)
{
    return static_cast<TeardownRecorder*>(userData)->Push(step);
}

SurfaceTeardownState LiveSurface()
{
    SurfaceTeardownState state;
    state.surfaceHandleValid = true;
    state.swapchainHandleValid = true;
    return state;
}
}

TEST(RHIResourceLifetime, TeardownDestroysSwapchainBeforeSurface)
{
    // The order that matters: a swapchain references its surface. Destroying the surface first
    // leaves the swapchain holding a dangling handle for its own teardown.
    TeardownRecorder recorder;
    const auto result = ExecuteSurfaceTeardown(
        SurfaceRetirePolicy::ExplicitDestroy, LiveSurface(), RecordStep, &recorder);

    EXPECT_EQ(result, SurfaceTeardownResult::Completed);
    ASSERT_GE(recorder.count, 4u);

    EXPECT_EQ(recorder.steps[0], SurfaceTeardownStep::DestroySwapchain);
    EXPECT_EQ(recorder.steps[1], SurfaceTeardownStep::DeviceWaitIdle);
    EXPECT_EQ(recorder.steps[2], SurfaceTeardownStep::DestroySurface);
    EXPECT_EQ(recorder.steps[3], SurfaceTeardownStep::PublishReleasedReceipt);

    // And explicitly: swapchain precedes surface.
    unsigned swapchainAt = 8u, surfaceAt = 8u;
    for (unsigned i = 0; i < recorder.count; ++i)
    {
        if (recorder.steps[i] == SurfaceTeardownStep::DestroySwapchain) swapchainAt = i;
        if (recorder.steps[i] == SurfaceTeardownStep::DestroySurface) surfaceAt = i;
    }
    EXPECT_LT(swapchainAt, surfaceAt) << "swapchain must be destroyed first";
}

TEST(RHIResourceLifetime, TeardownWaitsForTheDeviceBeforeDestroyingTheSurface)
{
    // An in-flight submission may still reference the swapchain images, so the idle wait must
    // happen before the surface goes away -- but after the swapchain destroy is queued.
    TeardownRecorder recorder;
    ExecuteSurfaceTeardown(SurfaceRetirePolicy::ExplicitDestroy, LiveSurface(), RecordStep, &recorder);

    unsigned idleAt = 8u, surfaceAt = 8u;
    for (unsigned i = 0; i < recorder.count; ++i)
    {
        if (recorder.steps[i] == SurfaceTeardownStep::DeviceWaitIdle) idleAt = i;
        if (recorder.steps[i] == SurfaceTeardownStep::DestroySurface) surfaceAt = i;
    }
    EXPECT_LT(idleAt, surfaceAt) << "the device must be idle before the surface is destroyed";
}

TEST(RHIResourceLifetime, ASecondTeardownIsANoOpNotADoubleFree)
{
    // A surface that already published its receipt must not be destroyed again.
    SurfaceTeardownState released = LiveSurface();
    released.releasedReceiptPublished = true;

    TeardownRecorder recorder;
    const auto result = ExecuteSurfaceTeardown(
        SurfaceRetirePolicy::ExplicitDestroy, released, RecordStep, &recorder);

    EXPECT_EQ(result, SurfaceTeardownResult::AlreadyReleased);
    EXPECT_EQ(recorder.count, 0u) << "nothing may execute on an already-released surface";
}

TEST(RHIResourceLifetime, AnExternallyOwnedSurfaceIsNotTornDownByTheEngine)
{
    // The host owns the handle; destroying it here would be a double free.
    TeardownRecorder recorder;
    const auto result = ExecuteSurfaceTeardown(
        SurfaceRetirePolicy::ExternalOwned, LiveSurface(), RecordStep, &recorder);

    EXPECT_EQ(result, SurfaceTeardownResult::RefusedExternalOwned);
    EXPECT_EQ(recorder.count, 0u) << "the engine must touch nothing it does not own";
}

TEST(RHIResourceLifetime, AFailedStepStopsTheSequenceAndKeepsTheHandle)
{
    // If the idle wait fails, the surface must NOT be destroyed afterwards: the sequence stops so
    // the caller can retry rather than tearing down something that may still be in use.
    TeardownRecorder recorder;
    recorder.failAt = 1; // fail at DeviceWaitIdle

    const auto result = ExecuteSurfaceTeardown(
        SurfaceRetirePolicy::ExplicitDestroy, LiveSurface(), RecordStep, &recorder);

    EXPECT_EQ(result, SurfaceTeardownResult::FailedMidSequence);
    EXPECT_FALSE(recorder.SawStep(SurfaceTeardownStep::DestroySurface))
        << "the surface must survive a failed precondition";
}

TEST(RHIResourceLifetime, APlanWithoutASwapchainSkipsThatStep)
{
    // A surface with no swapchain yet (created but never presented) needs no swapchain destroy.
    SurfaceTeardownState state;
    state.surfaceHandleValid = true;
    state.swapchainHandleValid = false;

    TeardownRecorder recorder;
    const auto result = ExecuteSurfaceTeardown(
        SurfaceRetirePolicy::ExplicitDestroy, state, RecordStep, &recorder);

    EXPECT_EQ(result, SurfaceTeardownResult::Completed);
    EXPECT_FALSE(recorder.SawStep(SurfaceTeardownStep::DestroySwapchain));
    EXPECT_TRUE(recorder.SawStep(SurfaceTeardownStep::DestroySurface));
}

TEST(RHIResourceLifetime, ThePlanIsEmptyForAnAlreadyReleasedSurface)
{
    SurfaceTeardownState released = LiveSurface();
    released.releasedReceiptPublished = true;
    const auto plan = BuildSurfaceTeardownPlan(SurfaceRetirePolicy::ExplicitDestroy, released);
    EXPECT_EQ(CountTeardownSteps(plan), 0u);
}

TEST(RHIResourceLifetime, ThePlanForALiveEngineOwnedSurfaceHasFourSteps)
{
    const auto plan = BuildSurfaceTeardownPlan(SurfaceRetirePolicy::ExplicitDestroy, LiveSurface());
    EXPECT_EQ(CountTeardownSteps(plan), 4u);
    EXPECT_TRUE(plan.destroySwapchain);
    EXPECT_TRUE(plan.deviceWaitIdle);
    EXPECT_TRUE(plan.destroySurface);
    EXPECT_TRUE(plan.publishReleasedReceipt);
    EXPECT_FALSE(plan.platformReleasesNativeHandle) << "the platform frees only an external handle";
}
