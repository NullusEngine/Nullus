#include <gtest/gtest.h>

#include <memory>
#include <utility>

#include "Core/SceneDirtyPolicy.h"
#include "Undo/EditorUndoService.h"


// These types live in NLS::Editor; this file is in NLS::Tests and names them unqualified.
using namespace NLS::Editor;
namespace NLS::Tests
{
namespace
{
using NLS::Editor::EditorUndoService;
using NLS::Editor::IEditorUndoCommand;
using NLS::Editor::UndoCommandInfo;
using NLS::Editor::UndoCompletion;
using NLS::Editor::UndoDirection;
using NLS::Editor::UndoExecutionContext;
using NLS::Editor::UndoScopeId;
using NLS::Editor::UndoScopeKind;
using NLS::Editor::UndoStartResult;
using NLS::Editor::UndoValidationResult;

// Records one edit against a scope. This is the same path Inspector property
// commits take: a command whose info carries the edit scene's scope.
class SceneEditCommand final : public IEditorUndoCommand
{
public:
    SceneEditCommand(UndoCommandInfo p_info, std::shared_ptr<int> p_value)
        : m_info(std::move(p_info))
        , m_value(std::move(p_value))
    {
    }

    [[nodiscard]] UndoCommandInfo GetInfo() const override { return m_info; }

    [[nodiscard]] UndoValidationResult Validate(UndoDirection, const UndoExecutionContext&) const override
    {
        return m_value != nullptr ? UndoValidationResult::Ready() : UndoValidationResult::Stale("Value is gone.");
    }

    UndoStartResult Apply(UndoDirection, const UndoExecutionContext&, UndoCompletion) override
    {
        if (m_value == nullptr)
            return UndoStartResult::Failed("Value is gone.");
        ++*m_value;
        return UndoStartResult::Completed();
    }

    bool TryMergeFrom(const IEditorUndoCommand&) override { return false; }

private:
    UndoCommandInfo m_info;
    std::shared_ptr<int> m_value;
};

const UndoScopeId kEditScene {UndoScopeKind::Scene, "edit-scene:1", 1u};

void CommitSceneEdit(EditorUndoService& p_undo, const UndoScopeId& p_scope)
{
    UndoCommandInfo info;
    info.label = "Edit Scene";
    info.sourceModule = "SceneDirtyPolicyTests";
    info.scopes = {p_scope};
    EXPECT_TRUE(p_undo.Execute(
        std::make_unique<SceneEditCommand>(std::move(info), std::make_shared<int>(0))).Succeeded());
}
} // namespace

TEST(SceneDirtyPolicyTests, NeverEditedSceneScopeReadsClean)
{
    EditorUndoService undo;
    EXPECT_FALSE(IsEditSceneScopeDirty(undo, kEditScene));
}

TEST(SceneDirtyPolicyTests, AnInvalidScopeCanNeverMakeTheSceneDirty)
{
    EditorUndoService undo;
    EXPECT_FALSE(IsEditSceneScopeDirty(undo, UndoScopeId {}));
}

TEST(SceneDirtyPolicyTests, ACommittedEditMakesTheScopeDirty)
{
    EditorUndoService undo;
    CommitSceneEdit(undo, kEditScene);
    EXPECT_TRUE(IsEditSceneScopeDirty(undo, kEditScene));
}

TEST(SceneDirtyPolicyTests, SavingTheScopeReturnsItToClean)
{
    EditorUndoService undo;
    CommitSceneEdit(undo, kEditScene);
    ASSERT_TRUE(IsEditSceneScopeDirty(undo, kEditScene));

    undo.MarkSaved(kEditScene);
    EXPECT_FALSE(IsEditSceneScopeDirty(undo, kEditScene));
}

TEST(SceneDirtyPolicyTests, EditingAfterASaveMakesTheScopeDirtyAgain)
{
    EditorUndoService undo;
    CommitSceneEdit(undo, kEditScene);
    undo.MarkSaved(kEditScene);
    ASSERT_FALSE(IsEditSceneScopeDirty(undo, kEditScene));

    CommitSceneEdit(undo, kEditScene);
    EXPECT_TRUE(IsEditSceneScopeDirty(undo, kEditScene));
}

TEST(SceneDirtyPolicyTests, RaisesTheMarkerForAnUnsavedEditScene)
{
    EXPECT_TRUE(ShouldMarkEditSceneDirty(false, true, false));
}

TEST(SceneDirtyPolicyTests, APlaySandboxEditNeverMarksTheSavedEditScene)
{
    // Play clones the Edit scene into a disposable sandbox. Marking the durable
    // scene dirty for a sandbox edit would ask the user to save changes that
    // discarding the sandbox is about to throw away.
    EXPECT_FALSE(ShouldMarkEditSceneDirty(true, true, false));
    EXPECT_FALSE(ShouldMarkEditSceneDirty(true, false, true));
}

TEST(SceneDirtyPolicyTests, CleansTheMarkerForACleanEditScene)
{
    EXPECT_FALSE(ShouldMarkEditSceneDirty(false, false, false));
}

TEST(SceneDirtyPolicyTests, NeverRepeatsTheMarkerForASceneThatIsAlreadyDirty)
{
    // MarkCurrentSceneDirty already ran and emitted its event once. Repeating it
    // on every frame would make each event listener rebuild on every frame.
    EXPECT_FALSE(ShouldMarkEditSceneDirty(false, true, true));
}
} // namespace NLS::Tests
