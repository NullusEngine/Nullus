#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "Physics/PhysXProfilerBridge.h"
#include "Profiling/Profiler.h"

namespace
{
using namespace NLS::Base;

class BridgeProbeDestination final : public IProfilerDestination
{
public:
    void BeginScope(const ProfilerScopeEvent& event) override
    {
        events.push_back("begin:" + event.name);
    }

    void EndScope(const ProfilerScopeEvent& event) override
    {
        events.push_back("end:" + event.name);
    }

    void OnCounters(const std::vector<ProfilerCounterSample>& counters) override
    {
        for (const auto& counter : counters)
            counterEvents.push_back(counter);
    }

    ProfilerDestinationState GetState() const override
    {
        ProfilerDestinationState state;
        state.id = ProfilerDestinationId::Test;
        state.enabled = true;
        state.availability = ProfilerAvailability::Available;
        state.capabilities = ProfilerCapability_CPUScopes | ProfilerCapability_Counters;
        return state;
    }

    std::vector<std::string> events;
    std::vector<ProfilerCounterSample> counterEvents;
};

class PhysXProfilerBridgeTest : public testing::Test
{
protected:
    void SetUp() override
    {
        Profiler::ResetForTesting();
        Profiler::SetEnabled(true);
    }

    void TearDown() override
    {
        Profiler::ResetForTesting();
    }
};
}

TEST_F(PhysXProfilerBridgeTest, ZonePairForwardsBeginAndEndWithName)
{
    BridgeProbeDestination destination;
    Profiler::RegisterDestination(destination);

    void* zone = NLS::Physics::BeginPhysXProfilerZone("PxSceneSimulate");
    ASSERT_NE(zone, nullptr);
    NLS::Physics::EndPhysXProfilerZone(zone);
    // Null tokens are tolerated (detached zones may pair without data).
    NLS::Physics::EndPhysXProfilerZone(nullptr);

    Profiler::UnregisterDestination(destination);
    ASSERT_EQ(destination.events.size(), 2u);
    EXPECT_EQ(destination.events[0], "begin:PxSceneSimulate");
    EXPECT_EQ(destination.events[1], "end:PxSceneSimulate");
}

TEST_F(PhysXProfilerBridgeTest, EmptyZoneNameFallsBackToDefault)
{
    BridgeProbeDestination destination;
    Profiler::RegisterDestination(destination);

    void* zone = NLS::Physics::BeginPhysXProfilerZone("");
    NLS::Physics::EndPhysXProfilerZone(zone);

    Profiler::UnregisterDestination(destination);
    ASSERT_EQ(destination.events.size(), 2u);
    EXPECT_EQ(destination.events[0], "begin:PhysX Zone");
}

TEST_F(PhysXProfilerBridgeTest, RecordDataForwardsAsPhysicsCounter)
{
    BridgeProbeDestination destination;
    Profiler::RegisterDestination(destination);

    NLS::Physics::RecordPhysXProfilerData("PxContacts", 17.0);

    Profiler::UnregisterDestination(destination);
    ASSERT_EQ(destination.counterEvents.size(), 1u);
    EXPECT_EQ(destination.counterEvents[0].name, "PxContacts");
    EXPECT_EQ(destination.counterEvents[0].category, "Physics");
    EXPECT_DOUBLE_EQ(destination.counterEvents[0].value, 17.0);
}

TEST_F(PhysXProfilerBridgeTest, NestedZonesPairIndependently)
{
    BridgeProbeDestination destination;
    Profiler::RegisterDestination(destination);

    void* outer = NLS::Physics::BeginPhysXProfilerZone("Outer");
    void* inner = NLS::Physics::BeginPhysXProfilerZone("Inner");
    NLS::Physics::EndPhysXProfilerZone(inner);
    NLS::Physics::EndPhysXProfilerZone(outer);

    Profiler::UnregisterDestination(destination);
    ASSERT_EQ(destination.events.size(), 4u);
    EXPECT_EQ(destination.events[0], "begin:Outer");
    EXPECT_EQ(destination.events[1], "begin:Inner");
    EXPECT_EQ(destination.events[2], "end:Inner");
    EXPECT_EQ(destination.events[3], "end:Outer");
}
