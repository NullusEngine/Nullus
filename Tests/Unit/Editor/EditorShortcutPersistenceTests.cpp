#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <Json/json.hpp>

#include <gtest/gtest.h>

#include "Settings/EditorPrefs.h"
#include "Shortcuts/EditorShortcutAdapter.h"
#include "Tests/Support/EditorInputTestSupport.h"
using NLS::Tests::TestEditorShortcutService;
using NLS::Tests::TestShortcutCommand;

using namespace NLS::Editor;
using namespace NLS::Windowing;

namespace
{
std::filesystem::path TempProfilePath(const std::string& p_name)
{
    const auto dir = std::filesystem::temp_directory_path() / "NullusShortcutTests" / NLS::Guid::New().ToString();
    std::filesystem::create_directories(dir);
    return dir / p_name;
}


TestShortcutCommand Command(std::string id, ShortcutBinding binding)
{
    TestShortcutCommand command;
    command.id = std::move(id);
    command.displayName = command.id;
    command.category = "Test";
    command.context = ShortcutContexts::Global;
    command.defaultBinding = binding;
    command.execute = [] {};
    return command;
}
}

TEST(EditorShortcutPersistenceTests, SavesAndLoadsBindingOverrides)
{
    const auto path = TempProfilePath("overrides.shortcut");
    TestEditorShortcutService service;
    ASSERT_TRUE(service.RegisterCommand(Command("file.save", ShortcutBinding::FromKey(EKey::KEY_S, EShortcutModifier::Ctrl))));
    ASSERT_TRUE(service.SetBinding("file.save", ShortcutBinding::FromKey(EKey::KEY_D, EShortcutModifier::Ctrl)));
    ASSERT_TRUE(service.SaveProfile(path));
    TestEditorShortcutService loaded;
    ASSERT_TRUE(loaded.RegisterCommand(Command("file.save", ShortcutBinding::FromKey(EKey::KEY_S, EShortcutModifier::Ctrl))));
    ASSERT_TRUE(loaded.LoadProfile(path));
    EXPECT_EQ(loaded.GetBinding("file.save"), ShortcutBinding::FromKey(EKey::KEY_D, EShortcutModifier::Ctrl));
}

TEST(EditorShortcutPersistenceTests, ServiceAppliesLoadedOverridesAndUnassignedCommands)
{
    const auto path = TempProfilePath("service.shortcut");

    TestEditorShortcutService service;
    service.RegisterCommand(Command("file.save", ShortcutBinding::FromKey(EKey::KEY_S, EShortcutModifier::Ctrl)));
    service.RegisterCommand(Command("file.new", ShortcutBinding::FromKey(EKey::KEY_N, EShortcutModifier::Ctrl)));
    ASSERT_TRUE(service.LoadProfile(path));
    ASSERT_TRUE(service.SetBinding("file.save", ShortcutBinding::FromKey(EKey::KEY_D, EShortcutModifier::Ctrl)));
    ASSERT_TRUE(service.ClearBinding("file.new"));
    ASSERT_TRUE(service.SaveProfile(path));

    TestEditorShortcutService loaded;
    loaded.RegisterCommand(Command("file.save", ShortcutBinding::FromKey(EKey::KEY_S, EShortcutModifier::Ctrl)));
    loaded.RegisterCommand(Command("file.new", ShortcutBinding::FromKey(EKey::KEY_N, EShortcutModifier::Ctrl)));
    ASSERT_TRUE(loaded.LoadProfile(path));
    EXPECT_EQ(loaded.GetBinding("file.save"), ShortcutBinding::FromKey(EKey::KEY_D, EShortcutModifier::Ctrl));
    EXPECT_FALSE(loaded.GetBinding("file.new").assigned);
}
TEST(EditorShortcutPersistenceTests, ServiceAssignClearAndResetWorkflow)
{
    TestEditorShortcutService service;
    service.RegisterCommand(Command("file.save", ShortcutBinding::FromKey(EKey::KEY_S, EShortcutModifier::Ctrl)));

    ASSERT_TRUE(service.SetBinding("file.save", ShortcutBinding::FromKey(EKey::KEY_D, EShortcutModifier::Ctrl)));
    EXPECT_EQ(service.GetBindingDisplayText("file.save"), "Ctrl + D");

    ASSERT_TRUE(service.ClearBinding("file.save"));
    EXPECT_EQ(service.GetBindingDisplayText("file.save"), "Unassigned");

    ASSERT_TRUE(service.ResetBinding("file.save"));
    EXPECT_EQ(service.GetBindingDisplayText("file.save"), "Ctrl + S");
}

TEST(EditorShortcutPersistenceTests, ServiceDoesNotClearRequiredBindings)
{
    TestEditorShortcutService service;
    auto command = Command("editor.required", ShortcutBinding::FromKey(EKey::KEY_F5));
    command.requiredBinding = true;
    service.RegisterCommand(command);

    ASSERT_NE(service.GetRegistry().FindCommand("editor.required"), nullptr);
    EXPECT_TRUE(service.GetRegistry().FindCommand("editor.required")->requiredBinding);

    EXPECT_FALSE(service.ClearBinding("editor.required"));
    EXPECT_EQ(service.GetBindingDisplayText("editor.required"), "F5");
}

namespace
{
struct ProfileStateDirGuard
{
    std::filesystem::path dir;
    std::string previousEnv;
    ProfileStateDirGuard()
    {
        dir = std::filesystem::temp_directory_path() / "NullusShortcutProfileTests" / NLS::Guid::New().ToString();
        std::filesystem::create_directories(dir);
        if (const char* value = std::getenv("NULLUS_EDITOR_STATE_DIR"))
            previousEnv = value;
#ifdef _WIN32
        _putenv_s("NULLUS_EDITOR_STATE_DIR", dir.string().c_str());
#else
        setenv("NULLUS_EDITOR_STATE_DIR", dir.string().c_str(), 1);
#endif
        auto& prefs = EditorPrefs::Instance();
        prefs.SetPath(dir / "editor-prefs.json");
        prefs.Clear();
    }
    ~ProfileStateDirGuard()
    {
#ifdef _WIN32
        _putenv_s("NULLUS_EDITOR_STATE_DIR", previousEnv.c_str());
#else
        if (previousEnv.empty()) unsetenv("NULLUS_EDITOR_STATE_DIR");
        else setenv("NULLUS_EDITOR_STATE_DIR", previousEnv.c_str(), 1);
#endif
        EditorPrefs::Instance().SetPath(EditorPrefs::DefaultPath());
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

bool SetSlot(EditorShortcutService& service, const std::string& id, ShortcutBinding binding)
{
    std::string error;
    auto value = service.BuildKeyBindingOverride(id, 0, binding.primaryKey, binding.modifiers);
    return service.SetBindingSlot(id, 0, value, error) && service.SaveProfile({});
}
}

TEST(EditorShortcutPersistenceTests, ProfileInheritanceMergesAncestorsAndStoresOnlyDeltas)
{
    ProfileStateDirGuard guard;
    const auto path = TempProfilePath("profile.shortcut");
    TestEditorShortcutService service;
    ASSERT_TRUE(service.RegisterCommand(Command("file.save", ShortcutBinding::FromKey(EKey::KEY_S, EShortcutModifier::Ctrl))));
    ASSERT_TRUE(service.RegisterCommand(Command("edit.undo", ShortcutBinding::FromKey(EKey::KEY_Z, EShortcutModifier::Ctrl))));
    ASSERT_TRUE(service.LoadProfile(path));

    std::string baseId;
    ASSERT_TRUE(service.CreateProfile("Base", baseId));
    ASSERT_TRUE(service.SwitchProfile("Base"));
    ASSERT_TRUE(SetSlot(service, "file.save", ShortcutBinding::FromKey(EKey::KEY_D, EShortcutModifier::Ctrl)));

    std::string childId;
    ASSERT_TRUE(service.CreateProfile("Child", "Base", childId));
    ASSERT_TRUE(service.SwitchProfile("Child"));
    // Inherited from Base without any own edit.
    EXPECT_EQ(service.GetBinding("file.save"), ShortcutBinding::FromKey(EKey::KEY_D, EShortcutModifier::Ctrl));
    EXPECT_EQ(service.GetProfileParent("Child"), "Base");

    ASSERT_TRUE(SetSlot(service, "edit.undo", ShortcutBinding::FromKey(EKey::KEY_Y, EShortcutModifier::Ctrl)));
    // Child's own file must not repeat the inherited file.save override.
    const std::string childContent = [&] {
        std::ifstream childFile(guard.dir / "shortcuts" / "default" / "Child.shortcut");
        return std::string((std::istreambuf_iterator<char>(childFile)), std::istreambuf_iterator<char>());
    }();
    EXPECT_EQ(childContent.find(EditorShortcutAdapter::BindingForCommand("file.save", 0).ToString()), std::string::npos);
    EXPECT_NE(childContent.find(EditorShortcutAdapter::BindingForCommand("edit.undo", 0).ToString()), std::string::npos);

    // Re-switching re-merges: Base change + Child delta both effective.
    ASSERT_TRUE(service.SwitchProfile("Base"));
    EXPECT_EQ(service.GetBinding("edit.undo"), ShortcutBinding::FromKey(EKey::KEY_Z, EShortcutModifier::Ctrl));
    ASSERT_TRUE(service.SwitchProfile("Child"));
    EXPECT_EQ(service.GetBinding("file.save"), ShortcutBinding::FromKey(EKey::KEY_D, EShortcutModifier::Ctrl));
    EXPECT_EQ(service.GetBinding("edit.undo"), ShortcutBinding::FromKey(EKey::KEY_Y, EShortcutModifier::Ctrl));

    // Cycles and deleting a parent with dependents are rejected.
    EXPECT_FALSE(service.SetProfileParent("Base", "Child"));
    EXPECT_FALSE(service.DeleteProfile("Base"));
    EXPECT_TRUE(service.DeleteProfile("Child") == false); // active profile cannot be deleted
    ASSERT_TRUE(service.SwitchProfile("Base"));
    EXPECT_TRUE(service.DeleteProfile("Child"));
}

TEST(EditorShortcutPersistenceTests, RuntimeConflictDetectionDefersExecutionToResolver)
{
    TestEditorShortcutService service;
    int executions = 0;
    auto first = Command("test.first", ShortcutBinding::FromKey(EKey::KEY_K, EShortcutModifier::Ctrl));
    first.execute = [&executions] { ++executions; };
    auto second = Command("test.second", ShortcutBinding::FromKey(EKey::KEY_K, EShortcutModifier::Ctrl));
    second.execute = [&executions] { ++executions; };
    ASSERT_TRUE(service.RegisterCommand(first));
    ASSERT_TRUE(service.RegisterCommand(second));

    const auto conflict = service.DetectRuntimeConflict("test.first");
    ASSERT_TRUE(conflict.has_value());
    EXPECT_EQ(conflict->candidateIds.size(), 2u);
    EXPECT_EQ(conflict->candidateIds.front(), "test.first");

    std::optional<ShortcutRuntimeConflict> presented;
    service.SetConflictResolverCallback([&presented](const ShortcutRuntimeConflict& value) { presented = value; });
    InvocationContext context;
    context.source = CommandSource::Shortcut;
    EXPECT_EQ(service.TryExecuteCommand("test.first", context), CommandResult::Pending);
    EXPECT_EQ(executions, 0);
    ASSERT_TRUE(presented.has_value());
    EXPECT_TRUE(service.ExecuteCommandForced("test.second", context));
    EXPECT_EQ(executions, 1);
}

TEST(EditorShortcutPersistenceTests, MouseBindingOverrideUsesMouseDeviceParts)
{
    TestEditorShortcutService service;
    ASSERT_TRUE(service.RegisterCommand(Command("file.save", ShortcutBinding::FromKey(EKey::KEY_S, EShortcutModifier::Ctrl))));
    const auto value = service.BuildMouseBindingOverride("file.save", 0, 1, 0);
    ASSERT_EQ(value.parts.size(), 1u);
    EXPECT_EQ(value.parts.front().path.device, NLS::Input::DeviceKind::Mouse);
    EXPECT_EQ(value.parts.front().path.kind, NLS::Input::ControlKind::Button);
    EXPECT_EQ(value.parts.front().path.control, 1);
    std::string error;
    ASSERT_TRUE(service.SetBindingSlot("file.save", 0, value, error));
    EXPECT_NE(service.GetBindingSlotDisplayText("file.save", 0).find("Mouse 2"), std::string::npos);
}

TEST(EditorShortcutPersistenceTests, ClutchConflictDetectionMarksContinuousConflicts)
{
    TestEditorShortcutService service;
    auto pan = Command("camera-navigation.pan", ShortcutBinding::FromKey(EKey::KEY_F, EShortcutModifier::Ctrl));
    pan.context = "camera-navigation";
    auto orbit = Command("camera-navigation.orbit", ShortcutBinding::FromKey(EKey::KEY_F, EShortcutModifier::Ctrl));
    orbit.context = "camera-navigation";
    ASSERT_TRUE(service.RegisterCommand(pan));
    ASSERT_TRUE(service.RegisterCommand(orbit));

    const auto conflicts = service.DetectClutchConflicts();
    ASSERT_FALSE(conflicts.empty());
    EXPECT_TRUE(conflicts.front().clutch);
    EXPECT_NE(std::find(conflicts.front().candidateIds.begin(), conflicts.front().candidateIds.end(), "camera-navigation.orbit"),
        conflicts.front().candidateIds.end());
}
