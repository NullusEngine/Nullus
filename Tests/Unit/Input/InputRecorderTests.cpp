#include <gtest/gtest.h>
#include <Input/InputRecorder.h>
#include <Core/Inputs/InputReplaySerialization.h>
#include <algorithm>
#include <set>

using namespace NLS;
using namespace NLS::Input;
namespace
{
class InputRecorderTests : public testing::Test
{
protected:
    double now = 0;
    InputSystem system{[this] { return now; }};
    InputDomain domain{system, "Record"};
    std::shared_ptr<InputUser> user = domain.CreateUser();
    ActionId action = Guid::New(); ContextId context = Guid::New();
    void Configure(Interaction interaction = {})
    {
        InputDefinition data; data.id = Guid::New();
        ActionDefinition value; value.id = action; value.name = "Button"; value.interaction = interaction;
        BindingDefinition binding; binding.id = Guid::New(); binding.action = action;
        binding.parts.push_back({{DeviceKind::Keyboard, ControlKind::Button, 65}, {1}});
        ContextDefinition scope; scope.id = context; scope.bindings.push_back(binding);
        data.actions.push_back(value); data.contexts.push_back(scope);
        std::vector<std::string> diagnostics; auto compiled = CompiledInput::Compile(data, diagnostics); ASSERT_TRUE(compiled);
        user->SetDefinition(compiled); user->PushContext(context); domain.Update(now);
    }
    void Key(bool down)
    {
        InputEvent event; event.device = system.GetKeyboard(); event.control = 65; event.scanCode = 30; event.logicalKey = 'a';
        event.type = down ? InputEventType::ButtonDown : InputEventType::ButtonUp; ASSERT_TRUE(system.SubmitEvent(event));
    }
    std::vector<InputReplayBatch> Replay(const InputRecorder& recorder)
    {
        std::vector<InputReplayRecord> restored; std::vector<std::string> diagnostics;
        EXPECT_TRUE(Core::ParseInputReplay(Core::SerializeInputReplay(recorder.GetRecords()), restored, diagnostics));
        std::vector<InputReplayBatch> batches;
        const bool valid = ReplayInput(restored, batches, diagnostics);
        for (const auto& diagnostic : diagnostics) ADD_FAILURE() << diagnostic;
        EXPECT_TRUE(valid); return batches;
    }
};
}

TEST_F(InputRecorderTests, RecordsMultipleShortClicksZeroStepsAndLaterFixedTicksWithoutDuplication)
{
    Configure(); domain.BeginFixedTick(1, .02); domain.BeginFixedTick(2, .02);
    system.EndFrame(); system.EndFrame();
    InputRecorder recorder; ASSERT_TRUE(recorder.Start(domain)); EXPECT_TRUE(recorder.IsArmed());
    domain.Update(now); EXPECT_TRUE(recorder.IsRecording());
    now = .1; Key(true); Key(false); Key(true); Key(false); system.FinishEventPump(); domain.Update(now);
    EXPECT_EQ(user->GetPendingFixedEventCount() > 0, true); system.EndFrame();
    now = .2; domain.Update(now); domain.BeginFixedTick(3, .02); domain.BeginFixedTick(4, .02);
    recorder.Stop(); EXPECT_FALSE(recorder.HasFailed());
    const auto batches = Replay(recorder); int presses = 0, releases = 0;
    for (const auto& batch : batches) if (batch.mode == UpdateMode::Fixed)
        for (const auto& event : batch.frame.events)
        {
            presses += event.phase == ActionPhase::Pressed; releases += event.phase == ActionPhase::Released;
            if (event.phase == ActionPhase::Pressed || event.phase == ActionPhase::Released) EXPECT_EQ(event.tick, 3u);
        }
    EXPECT_EQ(presses, 2); EXPECT_EQ(releases, 2);
    EXPECT_TRUE(std::any_of(batches.begin(), batches.end(), [](const auto& batch) { return batch.inputFrame == 2; }));
}

TEST_F(InputRecorderTests, CallbackContextChangesAreRecordedAfterCommitAndReplayedWithoutExecutingCallbacks)
{
    Configure(); InputRecorder recorder; ASSERT_TRUE(recorder.Start(domain)); domain.Update(now);
    int calls = 0;
    auto subscription = user->BindAction(action, ActionPhase::Performed, [&](const auto&)
    { ++calls; user->DisableContext(context); user->EnableContext(context); });
    now = .1; Key(true); domain.Update(now); ASSERT_EQ(calls, 1);
    std::set<std::pair<uint64_t, ActionPhase>> expected;
    for (const auto& event : user->GetActionEvents()) expected.emplace(event.sequence, event.phase);
    recorder.Stop(); const auto batches = Replay(recorder);
    std::set<std::pair<uint64_t, ActionPhase>> actual;
    for (const auto& batch : batches) if (batch.mode == UpdateMode::Dynamic)
        for (const auto& event : batch.frame.events) if (event.action == action) actual.emplace(event.sequence, event.phase);
    EXPECT_EQ(actual, expected); EXPECT_EQ(calls, 1);
}

TEST_F(InputRecorderTests, RecordingBeginsForItsOwnDomainEvenWhenUsersAreUpdatedIndividually)
{
    Configure(); InputDomain editor(system, "Other"); const auto other = editor.CreateUser();
    InputRecorder recorder; ASSERT_TRUE(recorder.Start(domain));
    other->Update(now); EXPECT_TRUE(recorder.IsArmed());
    user->Update(now); EXPECT_TRUE(recorder.IsRecording());
    now = .1; Key(true); user->Update(now); recorder.Stop();
    const auto batches = Replay(recorder);
    EXPECT_TRUE(std::any_of(batches.begin(), batches.end(), [&](const auto& batch)
    { return std::any_of(batch.frame.events.begin(), batch.frame.events.end(), [&](const auto& event) { return event.action == action && event.phase == ActionPhase::Pressed; }); }));
}

TEST_F(InputRecorderTests, EventsReceivedAfterThePumpSealSurviveTheRecordedEndFrame)
{
    Configure(); system.FinishEventPump();
    InputRecorder recorder; ASSERT_TRUE(recorder.Start(domain)); domain.Update(now);
    now = .1; Key(true); system.EndFrame();
    domain.Update(now); EXPECT_TRUE(user->WasActionPressed(user->FindAction(action)));
    recorder.Stop(); const auto batches = Replay(recorder); int presses = 0;
    for (const auto& batch : batches) if (batch.mode == UpdateMode::Dynamic)
        for (const auto& event : batch.frame.events) if (event.action == action && event.phase == ActionPhase::Pressed)
        { ++presses; EXPECT_EQ(batch.inputFrame, 1u); }
    EXPECT_EQ(presses, 1);
}

TEST_F(InputRecorderTests, OverflowStopsRecordingAndDoesNotDiscardLiveInput)
{
    Configure(); InputRecorder recorder; ASSERT_TRUE(recorder.Start(domain, 1)); domain.Update(now);
    EXPECT_TRUE(recorder.HasFailed()); EXPECT_FALSE(recorder.IsRecording()); EXPECT_FALSE(recorder.GetError().empty());
    now = .1; Key(true); domain.Update(now);
    EXPECT_TRUE(user->WasActionPressed(user->FindAction(action)));
}

TEST_F(InputRecorderTests, StreamingReplayMatchesMaterializedEventsWithoutRetainingFrames)
{
    Configure(); InputRecorder recorder; ASSERT_TRUE(recorder.Start(domain)); domain.Update(now);
    now = .1; Key(true); Key(false); domain.Update(now); domain.BeginFixedTick(1,.02); recorder.Stop();
    std::vector<InputReplayBatch> materialized; std::vector<std::string> diagnostics;
    ASSERT_TRUE(ReplayInput(recorder.GetRecords(), materialized, diagnostics));
    size_t index = 0;
    ASSERT_TRUE(VisitInputReplay(recorder.GetRecords(), [&](const auto& batch)
    {
        ASSERT_LT(index, materialized.size()); const auto& expected = materialized[index++];
        EXPECT_EQ(batch.user, expected.user); EXPECT_EQ(batch.mode, expected.mode); EXPECT_EQ(batch.inputFrame, expected.inputFrame);
        ASSERT_EQ(batch.frame.events.size(), expected.frame.events.size());
        for (size_t i = 0; i < batch.frame.events.size(); ++i)
        { EXPECT_EQ(batch.frame.events[i].sequence,expected.frame.events[i].sequence); EXPECT_EQ(batch.frame.events[i].phase,expected.frame.events[i].phase); }
    }, diagnostics));
    EXPECT_EQ(index,materialized.size());
}

TEST(InputRecorderLifetimeTests, DomainDestructionFinalizesTheJournalAndDetachesSurvivingUsers)
{
    double now = 0; InputSystem system([&] { return now; }); InputRecorder recorder; std::shared_ptr<InputUser> surviving;
    {
        InputDomain domain(system, "Transient"); surviving = domain.CreateUser();
        ASSERT_TRUE(recorder.Start(domain)); domain.Update(now);
    }
    EXPECT_FALSE(recorder.IsRecording()); EXPECT_FALSE(recorder.HasFailed());
    std::vector<InputReplayBatch> output; std::vector<std::string> diagnostics;
    EXPECT_TRUE(ReplayInput(recorder.GetRecords(), output, diagnostics));
    surviving->SetEnabled(false); // No call into the finalized recorder/domain.
}
