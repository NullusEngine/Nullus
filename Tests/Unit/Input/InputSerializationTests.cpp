#include <gtest/gtest.h>
#include <Core/Inputs/InputSerialization.h>
#include <Serialize/AssetDefinitionSerializer.h>
#include <Serialize/Serializer.h>
#include <algorithm>
#include <set>
using namespace NLS;
using namespace NLS::Input;
TEST(InputSerializationTests, DefinitionRoundTripPreservesStableIdsAndProcessing)
{
    InputDefinition data; data.id = Guid::NewDeterministic("input.asset");
    ActionDefinition action; action.id = Guid::NewDeterministic("move"); action.type = ValueType::Vector2;
    action.processors.push_back({ProcessorKind::Normalize}); data.actions.push_back(action);
    ContextDefinition context; context.id = Guid::NewDeterministic("gameplay"); context.priority = 42;
    BindingDefinition binding; binding.id = Guid::NewDeterministic("move.wasd"); binding.action = action.id; binding.composite = Composite::Vector2;
    binding.parts = {{{DeviceKind::Keyboard, ControlKind::Button, 87}, {0, 1}}}; context.bindings.push_back(binding); data.contexts.push_back(context);
    InputDefinition restored; std::vector<std::string> diagnostics;
    const auto encoded = Core::SerializeInputDefinition(data);
    ASSERT_TRUE(Core::ParseInputDefinition(encoded, restored, diagnostics));
    EXPECT_EQ(restored.id, data.id); EXPECT_EQ(restored.contexts[0].bindings[0].id, binding.id);
    EXPECT_EQ(restored.actions[0].processors[0].kind, ProcessorKind::Normalize);
    EXPECT_EQ(Core::SerializeInputDefinition(restored), encoded);
}
TEST(InputSerializationTests, ProfileRoundTripKeepsDefaultOverrideAndExplicitlyUnboundDistinct)
{
    InputProfile data;
    for (int i = 0; i < 3; ++i) data.overrides.push_back({Guid::NewDeterministic("slot" + std::to_string(i)), static_cast<OverrideState>(i), {}});
    data.overrides[1].parts = {{{DeviceKind::Keyboard, ControlKind::Button, 83}, {1}}};
    Chord chord; chord.modifiers = Modifier::Primary; chord.matchModifiers = true; data.overrides[1].chord = chord;
    InputProfile restored; std::vector<std::string> diagnostics;
    auto encoded = Core::SerializeInputProfile(data);
    ASSERT_TRUE(Core::ParseInputProfile(encoded, restored, diagnostics));
    ASSERT_EQ(restored.overrides.size(), 3u);
    EXPECT_EQ(restored.overrides[0].state, OverrideState::Default);
    EXPECT_EQ(restored.overrides[1].state, OverrideState::Override);
    EXPECT_EQ(restored.overrides[2].state, OverrideState::ExplicitlyUnbound);
    EXPECT_EQ(restored.overrides[1].chord->modifiers, Modifier::Primary);
    EXPECT_EQ(Core::SerializeInputProfile(restored), encoded);
}
TEST(InputSerializationTests, MalformedInputIsRejectedWithoutPartialMutation)
{
    InputProfile profile; profile.pointerSensitivity = 2;
    for (const char* malformed : {"{", "[]", "{\"version\":2}", "{\"version\":1,\"overrides\":false}", "{\"version\":1,\"pointerSensitivity\":\"fast\"}", "{\"version\":1,\"version\":1}"})
    {
        std::vector<std::string> diagnostics;
        EXPECT_FALSE(Core::ParseInputProfile(malformed, profile, diagnostics));
        EXPECT_FLOAT_EQ(profile.pointerSensitivity, 2); EXPECT_FALSE(diagnostics.empty());
    }
}

TEST(InputSerializationTests, DefinitionTransferUsesTheSameContractForTextAndCborFormats)
{
    InputDefinition data;
    data.id = Guid::NewDeterministic("input.archive");
    ActionDefinition action;
    action.id = Guid::NewDeterministic("input.archive.action");
    action.name = "Jump";
    data.actions.push_back(action);

    Core::InputActionsDefinition source;
    source.data = data;

    std::vector<uint8_t> text;
    std::vector<uint8_t> binary;
    std::string error;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::SerializeTransfer(
        source, SerializationFormat::JsonText, text, error)) << error;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::SerializeTransfer(
        source, SerializationFormat::Cbor, binary, error)) << error;

    Core::InputActionsDefinition textRestored;
    Core::InputActionsDefinition binaryRestored;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::DeserializeTransfer(
        textRestored, SerializationFormat::JsonText, text.data(), text.size(), error)) << error;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::DeserializeTransfer(
        binaryRestored, SerializationFormat::Cbor, binary.data(), binary.size(), error)) << error;
    EXPECT_EQ(textRestored.data.id, data.id);
    ASSERT_EQ(textRestored.data.actions.size(), 1u);
    EXPECT_EQ(textRestored.data.actions[0].name, "Jump");
    EXPECT_EQ(binaryRestored.data.id, data.id);
    ASSERT_EQ(binaryRestored.data.actions.size(), 1u);
    EXPECT_EQ(binaryRestored.data.actions[0].name, "Jump");
}

TEST(InputSerializationTests, ShippedEditorDefaultsAreValidAndUseStableCommandBindingIds)
{
    InputDefinition definition; std::vector<std::string> diagnostics;
    const auto path = std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Editor/Input/EditorShortcuts.inputactions";
    ASSERT_TRUE(Core::LoadInputDefinition(path,definition,diagnostics)) << (diagnostics.empty()?"":diagnostics.front());
    const auto binding = Guid::NewDeterministic("editor.binding.file.save-scene.primary");
    bool found=false;
    for (const auto& context : definition.contexts) for (const auto& entry : context.bindings) if (entry.id == binding)
    { found=true;EXPECT_EQ(entry.action,Guid::NewDeterministic("editor.action.file.save-scene"));ASSERT_EQ(entry.parts.size(),1u);EXPECT_EQ(entry.parts[0].path.control,83); }
    EXPECT_TRUE(found);
}

// The editor resolves every command's action by hashing "editor.action.<id>", so an asset entry
// whose id was written by hand under a different scheme binds nothing and the shortcut silently
// never fires. This pins the whole shipped file to that contract rather than one command at a time.
TEST(InputSerializationTests, ShippedEditorActionsResolveToTheirRuntimeIds)
{
    InputDefinition definition; std::vector<std::string> diagnostics;
    const auto path = std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Editor/Input/EditorShortcuts.inputactions";
    ASSERT_TRUE(Core::LoadInputDefinition(path, definition, diagnostics)) << (diagnostics.empty() ? "" : diagnostics.front());

    // The six fly commands share one vector action; every other action is named after its command.
    const auto navigation = Guid::NewDeterministic("editor.action.editor.navigation.move");
    std::vector<Guid> runtimeActions;
    for (const auto& action : definition.actions)
    {
        const auto expected = action.name.starts_with("scene-view.fly-")
            ? navigation
            : Guid::NewDeterministic("editor.action." + action.name);
        EXPECT_EQ(action.id, expected) << "action " << action.name << " would never bind its command";
        runtimeActions.push_back(expected);
    }

    for (const auto& context : definition.contexts)
        for (const auto& binding : context.bindings)
            EXPECT_NE(std::find(runtimeActions.begin(), runtimeActions.end(), binding.action), runtimeActions.end())
                << "binding " << binding.id.ToString() << " in context " << context.name
                << " targets an action no runtime command resolves to";
}

// A context the editor never registers can never become active, so every binding under it is
// permanently dead. The adapter also only creates a context the asset names, which makes an
// unregistered asset context invisible in the Shortcut Manager rather than merely inert.
TEST(InputSerializationTests, ShippedEditorContextsAreRegisteredScopes)
{
    InputDefinition definition; std::vector<std::string> diagnostics;
    const auto path = std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Editor/Input/EditorShortcuts.inputactions";
    ASSERT_TRUE(Core::LoadInputDefinition(path, definition, diagnostics)) << (diagnostics.empty() ? "" : diagnostics.front());

    // Every scope Editor registers, plus the ones the adapter synthesizes itself.
    const std::set<std::string> registered{
        "global", "editor-session-controls", "game-input-controls", "edit-gesture", "text-input",
        "scene-view", "scene-view-fly-mode", "hierarchy", "asset-browser", "inspector",
        "scene-input-gesture", "scene-pointer-controls", "scene-selection-controls",
        "camera-navigation", "camera-angle", "camera-preview",
        "ui-designer", "ui-designer-pointer-controls", "ui-designer-selection-controls",
        "vfx-editor", "vfx-library", "vfx-timeline-controls",
        "console", "input-editor", "sprite-editor", "quick-search-open"};
    for (const auto& context : definition.contexts)
        EXPECT_TRUE(registered.contains(context.name))
            << "context " << context.name << " is not registered, so its bindings can never fire";
}

TEST(InputSerializationTests, ShippedGameplayKeepsPointerDeltaAndStickRateInSeparateActions)
{
    InputDefinition definition; std::vector<std::string> diagnostics;
    const auto path = std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Input/DefaultGameplay.inputactions";
    ASSERT_TRUE(Core::LoadInputDefinition(path, definition, diagnostics)) << (diagnostics.empty() ? "" : diagnostics.front());
    ASSERT_TRUE(CompiledInput::Compile(definition, diagnostics));
    EXPECT_TRUE(definition.defaultContext.IsValid());
    ASSERT_EQ(definition.actions.size(), 4u);
    EXPECT_EQ(definition.actions[1].nature, ValueNature::Delta); EXPECT_EQ(definition.actions[2].nature, ValueNature::Rate);
}
