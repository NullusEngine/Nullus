#include <gtest/gtest.h>
#include <Core/Inputs/InputReplaySerialization.h>
#include <Core/Inputs/InputSerialization.h>
#include <Json/json.hpp>
#include <fstream>
#include <limits>

using namespace NLS;
using namespace NLS::Input;
namespace
{
constexpr uint64_t Controller = 0xfedcba9876543210ull;
std::vector<InputReplayRecord> Journal()
{
    InputDefinition definition; definition.id = Guid::New();
    ActionDefinition action; action.id = Guid::New(); action.name = "Click";
    BindingDefinition binding; binding.id = Guid::New(); binding.action = action.id;
    ControlPath path{DeviceKind::Gamepad, ControlKind::Button, 25}; path.deviceId = {Controller};
    binding.parts.push_back({path, {1}});
    ContextDefinition context; context.id = Guid::New(); context.bindings.push_back(binding);
    definition.actions.push_back(action); definition.contexts.push_back(context);
    std::vector<std::string> diagnostics; auto compiled = CompiledInput::Compile(definition, diagnostics);
    std::vector<InputReplayRecord> records;
    const auto add = [&](ReplayOperation operation) -> InputReplayRecord&
    { records.emplace_back(); records.back().operation = operation; records.back().user = 7; return records.back(); };
    add(ReplayOperation::BeginDomain);
    auto& device = add(ReplayOperation::AddDevice); device.object = Controller;
    device.device = {DeviceKind::Gamepad, "Flight", "UnmappedJoystick", "guid", false, 32, 24};
    add(ReplayOperation::Definition).definition = compiled;
    auto& profile = add(ReplayOperation::Profile).profile;
    profile.overrides.push_back({binding.id, OverrideState::Override, {{path, {1}}}});
    add(ReplayOperation::PairDevice).object = Controller;
    add(ReplayOperation::PushContext).context = context.id;
    for (uint64_t i = 0; i < 4; ++i)
    {
        auto& event = add(ReplayOperation::Event).event; event.device = {Controller}; event.control = 25;
        event.type = i % 2 ? InputEventType::ButtonUp : InputEventType::ButtonDown;
        event.timestamp = .1 + static_cast<double>(i) * .01; event.sequence = 9001 + i;
    }
    add(ReplayOperation::Update).time = .2;
    auto& tick = add(ReplayOperation::FixedTick); tick.object = 1; tick.time = .02;
    auto& next = add(ReplayOperation::FixedTick); next.object = 2; next.time = .02;
    add(ReplayOperation::EndFrame);
    return records;
}
}

TEST(InputReplaySerializationTests, FileRoundTripReplaysEachShortClickOnceInItsFixedTick)
{
    const auto journal = Journal();
    const auto path = std::filesystem::temp_directory_path() / ("nullus-replay-" + Guid::New().ToString() + ".inputreplay");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ec; std::filesystem::remove(path, ec); } } cleanup{path};
    std::string error; ASSERT_TRUE(Core::SaveInputReplay(path, journal, error)) << error;
    std::vector<InputReplayRecord> restored; std::vector<std::string> diagnostics;
    ASSERT_TRUE(Core::LoadInputReplay(path, restored, diagnostics));
    ASSERT_EQ(restored.size(), journal.size()); EXPECT_EQ(restored[1].object, Controller);
    ASSERT_TRUE(restored[2].definition);
    EXPECT_EQ(restored[2].definition->GetDefinition().contexts[0].bindings[0].parts[0].path.deviceId.value, Controller);
    EXPECT_EQ(restored[3].profile.overrides[0].parts[0].path.deviceId.value, Controller);
    std::vector<InputReplayBatch> before, after;
    ASSERT_TRUE(ReplayInput(journal, before, diagnostics)); ASSERT_TRUE(ReplayInput(restored, after, diagnostics));
    ASSERT_EQ(before.size(), 3u); ASSERT_EQ(after.size(), before.size());
    for (size_t i = 0; i < before.size(); ++i)
    {
        ASSERT_EQ(after[i].frame.events.size(), before[i].frame.events.size());
        for (size_t e = 0; e < before[i].frame.events.size(); ++e)
        {
            const auto& a = before[i].frame.events[e]; const auto& b = after[i].frame.events[e];
            EXPECT_EQ(a.action, b.action); EXPECT_EQ(a.phase, b.phase); EXPECT_EQ(a.sourceSequence, b.sourceSequence);
            EXPECT_EQ(a.device, b.device); EXPECT_EQ(a.tick, b.tick); EXPECT_EQ(a.value.vector, b.value.vector);
        }
    }
    int presses = 0, releases = 0;
    for (const auto& event : after[1].frame.events)
    {
        presses += event.phase == ActionPhase::Pressed; releases += event.phase == ActionPhase::Released;
        EXPECT_EQ(event.tick, 1u);
    }
    EXPECT_EQ(presses, 2); EXPECT_EQ(releases, 2); EXPECT_TRUE(after[2].frame.events.empty());
    // Ordinary profiles must continue to omit these session-local identities.
    EXPECT_EQ(Core::SerializeInputProfile(restored[3].profile).find("sessionDevice"), std::string::npos);
}

TEST(InputReplaySerializationTests, CorruptUnknownVersionAndTruncatedDataLeavePreviousJournalIntact)
{
    const auto journal = Journal(); auto text = Core::SerializeInputReplay(journal);
    auto json = nlohmann::json::parse(text); json["version"] = 2;
    std::vector<InputReplayRecord> current(1); current[0].object = 42;
    std::vector<std::string> diagnostics;
    EXPECT_FALSE(Core::ParseInputReplay(json.dump(), current, diagnostics));
    EXPECT_FALSE(Core::ParseInputReplay(text.substr(0, text.size() / 2), current, diagnostics));
    json["version"] = 1; json["records"][0]["operation"] = 255;
    EXPECT_FALSE(Core::ParseInputReplay(json.dump(), current, diagnostics));
    ASSERT_EQ(current.size(), 1u); EXPECT_EQ(current[0].object, 42u); EXPECT_FALSE(diagnostics.empty());
}

TEST(InputReplaySerializationTests, InvalidSaveDoesNotReplaceAnExistingRecording)
{
    const auto path = std::filesystem::temp_directory_path() / ("nullus-replay-" + Guid::New().ToString() + ".inputreplay");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ec; std::filesystem::remove(path, ec); } } cleanup{path};
    std::vector<InputReplayRecord> journal(1); journal[0].operation = ReplayOperation::BeginDomain;
    std::string error; ASSERT_TRUE(Core::SaveInputReplay(path, journal, error));
    journal[0].time = std::numeric_limits<double>::infinity();
    EXPECT_FALSE(Core::SaveInputReplay(path, journal, error));
    std::vector<InputReplayRecord> loaded; std::vector<std::string> diagnostics;
    ASSERT_TRUE(Core::LoadInputReplay(path, loaded, diagnostics));
    ASSERT_EQ(loaded.size(), 1u); EXPECT_EQ(loaded[0].time, 0);
}
