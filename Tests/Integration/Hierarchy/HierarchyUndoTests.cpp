#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <memory>
#include <string>

#include "Components/TransformComponent.h"
#include "GameObject.h"
#include "Inspector/EditorSelectionService.h"
#include "Panels/Hierarchy.h"
#include "Panels/HierarchyUndo.h"
#include "SceneSystem/Scene.h"
#include "Serialize/ObjectRef.h"
#include "Scripting/ScriptComponent.h"
#include "Scripting/ScriptTypes.h"
#include "Undo/ObjectUndoTarget.h"


// These types live in NLS::Editor; this file is in NLS::Tests and names them unqualified.
using namespace NLS::Editor;
namespace NLS::Tests
{
namespace
{
UndoScopeId SceneScope(std::string key)
{
    return {UndoScopeKind::Scene, std::move(key), 1u};
}

void ExpectChildren(
    const Engine::GameObject& parent,
    const std::initializer_list<Engine::GameObject*> expected)
{
    ASSERT_EQ(parent.GetChildren().size(), expected.size());
    size_t index = 0u;
    for (auto* child : expected)
        EXPECT_EQ(parent.GetChildren()[index++], child);
}
} // namespace

TEST(HierarchyUndoTests, MotionKeepsHierarchyStableWhileRenameReparentAndUndoInvalidateIt)
{
    Engine::Scene scene;
    auto& parent = scene.CreateGameObject("Parent");
    auto& child = scene.CreateGameObject("Child");
    Hierarchy hierarchy("Hierarchy", true, [&]
                        { return &scene; });
    const auto beforeAdd = scene.GetHierarchyRevision();
    auto& temporary = scene.CreateGameObject("Temporary");
    EXPECT_NE(scene.GetHierarchyRevision(), beforeAdd);
    const auto beforeRemoval = scene.GetHierarchyRevision();
    scene.DestroyGameObject(temporary);
    EXPECT_NE(scene.GetHierarchyRevision(), beforeRemoval);
    const auto initial = hierarchy.SynchronizeContent();
    const auto renderVersion = scene.GetRenderContentRevision();
    child.GetTransform()->SetLocalPosition({2, 3, 4});
    EXPECT_NE(renderVersion, scene.GetRenderContentRevision());
    EXPECT_EQ(initial, hierarchy.SynchronizeContent());

    EditorUndoService undo;
    ASSERT_TRUE(RenameGameObject(undo, child, "Changed", SceneScope("tracked")).Succeeded());
    const auto renamed = hierarchy.SynchronizeContent();
    EXPECT_NE(initial, renamed);
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(child.GetName(), "Child");
    const auto restored = hierarchy.SynchronizeContent();
    EXPECT_NE(renamed, restored);
    child.SetParent(parent);
    EXPECT_NE(restored, hierarchy.SynchronizeContent());
}
TEST(HierarchyUndoTests, RenameRoundTripsThroughTheGlobalTimeline)
{
    EditorUndoService undo;
    Engine::GameObject gameObject("Before");

    ASSERT_TRUE(RenameGameObject(undo, gameObject, "After", SceneScope("rename-scene")).Succeeded());
    EXPECT_EQ(gameObject.GetName(), "After");
    EXPECT_EQ(undo.GetUndoLabel(), "Rename GameObject");

    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    EXPECT_EQ(gameObject.GetName(), "Before");
    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    EXPECT_EQ(gameObject.GetName(), "After");
}

TEST(HierarchyUndoTests, ConsecutiveRenameCommitsMergeIntoOneHistoryEntry)
{
    EditorUndoService undo;
    Engine::GameObject gameObject("Before");

    ASSERT_TRUE(RenameGameObject(undo, gameObject, "First", SceneScope("rename-merge-scene")).Succeeded());
    ASSERT_TRUE(RenameGameObject(undo, gameObject, "After", SceneScope("rename-merge-scene")).Succeeded());
    EXPECT_EQ(undo.GetTransactionCount(), 1u);
    EXPECT_EQ(gameObject.GetName(), "After");

    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    EXPECT_EQ(gameObject.GetName(), "Before");
    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    EXPECT_EQ(gameObject.GetName(), "After");
}

TEST(HierarchyUndoTests, ReparentRestoresTheOriginalSiblingOrder)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& sourceParent = scene.CreateGameObject("Source Parent");
    auto& destinationParent = scene.CreateGameObject("Destination Parent");
    auto& first = scene.CreateGameObject("First");
    auto& moved = scene.CreateGameObject("Moved");
    auto& last = scene.CreateGameObject("Last");

    first.SetParent(sourceParent);
    moved.SetParent(sourceParent);
    last.SetParent(sourceParent);
    ASSERT_TRUE(ReparentGameObject(undo, moved, &destinationParent, SceneScope("reparent-scene")).Succeeded());
    EXPECT_EQ(moved.GetParent(), &destinationParent);
    ExpectChildren(sourceParent, {&first, &last});
    ExpectChildren(destinationParent, {&moved});

    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    EXPECT_EQ(moved.GetParent(), &sourceParent);
    ExpectChildren(sourceParent, {&first, &moved, &last});
    ExpectChildren(destinationParent, {});

    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    EXPECT_EQ(moved.GetParent(), &destinationParent);
    ExpectChildren(sourceParent, {&first, &last});
    ExpectChildren(destinationParent, {&moved});
}

TEST(HierarchyUndoTests, OrderedMoveRestoresBothParentsAndWorldPositions)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& source = scene.CreateGameObject("Source");
    auto& destination = scene.CreateGameObject("Destination");
    auto& a = scene.CreateGameObject("A");
    auto& kept = scene.CreateGameObject("Kept");
    auto& b = scene.CreateGameObject("B");
    auto& c = scene.CreateGameObject("C");
    auto& anchor = scene.CreateGameObject("Anchor");
    auto& nested = scene.CreateGameObject("Nested");
    a.SetParent(source);
    kept.SetParent(source);
    b.SetParent(source);
    c.SetParent(destination);
    anchor.SetParent(destination);
    nested.SetParent(a);
    source.GetTransform()->SetLocalPosition({5.0f, 0.0f, 0.0f});
    destination.GetTransform()->SetLocalPosition({40.0f, 0.0f, 0.0f});
    a.GetTransform()->SetLocalPosition({2.0f, 0.0f, 0.0f});
    b.GetTransform()->SetLocalPosition({3.0f, 0.0f, 0.0f});
    const auto aWorld = a.GetTransform()->GetWorldPosition();
    const auto bWorld = b.GetTransform()->GetWorldPosition();

    const std::array objects{&a, &nested, &b, &c};
    ASSERT_TRUE(MoveGameObjectsInHierarchy(undo, objects,
        HierarchyDropLocation{.parent = &destination, .sibling = &anchor, .afterSibling = true},
        SceneScope("ordered-move")).Succeeded());
    ExpectChildren(source, {&kept});
    ExpectChildren(destination, {&anchor, &a, &b, &c});
    ExpectChildren(a, {&nested});
    EXPECT_FLOAT_EQ(a.GetTransform()->GetWorldPosition().x, aWorld.x);
    EXPECT_FLOAT_EQ(b.GetTransform()->GetWorldPosition().x, bWorld.x);
    EXPECT_EQ(undo.GetTransactionCount(), 1u);

    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    ExpectChildren(source, {&a, &kept, &b});
    ExpectChildren(destination, {&c, &anchor});
    EXPECT_FLOAT_EQ(a.GetTransform()->GetLocalPosition().x, 2.0f);
    EXPECT_FLOAT_EQ(b.GetTransform()->GetLocalPosition().x, 3.0f);
    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    ExpectChildren(destination, {&anchor, &a, &b, &c});
    EXPECT_FLOAT_EQ(a.GetTransform()->GetWorldPosition().x, aWorld.x);
}

TEST(HierarchyUndoTests, OrderedMoveRejectsAMovingAnchorWithoutMutatingTheScene)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& parent = scene.CreateGameObject("Parent");
    auto& a = scene.CreateGameObject("A");
    auto& b = scene.CreateGameObject("B");
    a.SetParent(parent);
    b.SetParent(parent);
    const std::array objects{&a, &b};
    EXPECT_FALSE(MoveGameObjectsInHierarchy(undo, objects,
        HierarchyDropLocation{.parent = &parent, .sibling = &b},
        SceneScope("moving-anchor")).Succeeded());
    ExpectChildren(parent, {&a, &b});
    EXPECT_EQ(undo.GetTransactionCount(), 0u);
}

TEST(HierarchyUndoTests, DetachToRootRestoresTheOriginalParentAndSiblingOrder)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& parent = scene.CreateGameObject("Parent");
    auto& first = scene.CreateGameObject("First");
    auto& moved = scene.CreateGameObject("Moved");
    auto& last = scene.CreateGameObject("Last");

    first.SetParent(parent);
    moved.SetParent(parent);
    last.SetParent(parent);
    ASSERT_TRUE(ReparentGameObject(undo, moved, nullptr, SceneScope("detach-scene")).Succeeded());
    EXPECT_EQ(moved.GetParent(), nullptr);
    ExpectChildren(parent, {&first, &last});

    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    EXPECT_EQ(moved.GetParent(), &parent);
    ExpectChildren(parent, {&first, &moved, &last});

    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    EXPECT_EQ(moved.GetParent(), nullptr);
    ExpectChildren(parent, {&first, &last});
}

TEST(HierarchyUndoTests, ExternalSiblingChangesReportConflictWithoutMovingTheTimeline)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& sourceParent = scene.CreateGameObject("Source Parent");
    auto& destinationParent = scene.CreateGameObject("Destination Parent");
    auto& moved = scene.CreateGameObject("Moved");
    auto& externalChild = scene.CreateGameObject("External Child");

    moved.SetParent(sourceParent);
    ASSERT_TRUE(ReparentGameObject(undo, moved, &destinationParent, SceneScope("conflict-scene")).Succeeded());
    externalChild.SetParent(destinationParent);

    const auto result = undo.RequestUndo();
    EXPECT_EQ(result.state, UndoRequestState::Conflict);
    EXPECT_EQ(undo.GetCursor(), 1u);
    EXPECT_EQ(moved.GetParent(), &destinationParent);
    ExpectChildren(destinationParent, {&moved, &externalChild});
}

TEST(HierarchyUndoTests, DestroyedTargetStopsAtTheStaleHistoryEntry)
{
    EditorUndoService undo;
    auto gameObject = std::make_unique<Engine::GameObject>("Before");

    ASSERT_TRUE(RenameGameObject(undo, *gameObject, "After", SceneScope("stale-scene")).Succeeded());
    gameObject.reset();

    const auto stale = undo.RequestUndo();
    EXPECT_EQ(stale.state, UndoRequestState::Stale);
    EXPECT_EQ(undo.GetTransactionCount(), 0u);
    EXPECT_EQ(undo.RequestUndo().state, UndoRequestState::Empty);
}

TEST(HierarchyUndoTests, AddingAScriptComponentRoundTripsWithTheSameComponentId)
{
    EditorUndoService undo;
    Engine::GameObject gameObject("Script Owner");
    Scripting::ScriptAsset script;
    script.sourcePath = "Assets/Scripts/Rotate.cs";
    script.sourceText = "public class Rotate : MonoBehaviour {}";
    script.scriptType = 42u;
    script.contentHash = 7u;
    script.isComponent = true;

    ASSERT_TRUE(AddScriptComponent(undo, gameObject, script, SceneScope("script-component-scene")).Succeeded());
    ASSERT_EQ(gameObject.GetComponents().size(), 2u);
    auto* firstComponent = dynamic_cast<Scripting::ScriptComponent*>(gameObject.GetComponents().back().get());
    ASSERT_NE(firstComponent, nullptr);
    const auto componentId = firstComponent->GetInstanceID();
    EXPECT_EQ(firstComponent->GetScriptAsset().sourcePath, script.sourcePath);

    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    ASSERT_EQ(gameObject.GetComponents().size(), 1u);
    EXPECT_EQ(Object::IDToPointer(componentId), nullptr);

    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    ASSERT_EQ(gameObject.GetComponents().size(), 2u);
    auto* restoredComponent = dynamic_cast<Scripting::ScriptComponent*>(gameObject.GetComponents().back().get());
    ASSERT_NE(restoredComponent, nullptr);
    EXPECT_EQ(restoredComponent->GetInstanceID(), componentId);
    EXPECT_EQ(restoredComponent->GetScriptAsset().contentHash, script.contentHash);
}

TEST(HierarchyUndoTests, DeleteSubtreeRestoresStableIdsParentOrderAndSelection)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& parent = scene.CreateGameObject("Parent");
    auto& first = scene.CreateGameObject("First");
    auto& deleted = scene.CreateGameObject("Deleted");
    auto& descendant = scene.CreateGameObject("Descendant");
    auto& last = scene.CreateGameObject("Last");
    first.SetParent(parent);
    deleted.SetParent(parent);
    descendant.SetParent(deleted);
    last.SetParent(parent);

    const auto deletedId = deleted.GetInstanceID();
    const auto deletedTransformId = deleted.GetTransform()->GetInstanceID();
    const auto descendantId = descendant.GetInstanceID();
    const auto descendantTransformId = descendant.GetTransform()->GetInstanceID();
    EditorSelectionService::Get().Select(
        InspectorTargetHandle::FromObject(deleted, InspectorTargetKind::GameObject));

    ASSERT_TRUE(DeleteGameObject(undo, deleted, SceneScope("delete-subtree-scene")).Succeeded());
    ExpectChildren(parent, {&first, &last});
    EXPECT_EQ(Object::IDToPointer(deletedId), nullptr);
    EXPECT_EQ(Object::IDToPointer(descendantId), nullptr);
    EXPECT_TRUE(EditorSelectionService::Get().GetSelection().Empty());

    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    auto* restored = Object::IDToPointer<Engine::GameObject>(deletedId);
    auto* restoredDescendant = Object::IDToPointer<Engine::GameObject>(descendantId);
    ASSERT_NE(restored, nullptr);
    ASSERT_NE(restoredDescendant, nullptr);
    EXPECT_EQ(restored->GetParent(), &parent);
    ExpectChildren(parent, {&first, restored, &last});
    EXPECT_EQ(restoredDescendant->GetParent(), restored);
    EXPECT_EQ(restored->GetTransform()->GetInstanceID(), deletedTransformId);
    EXPECT_EQ(restoredDescendant->GetTransform()->GetInstanceID(), descendantTransformId);
    const auto* selection = EditorSelectionService::Get().GetSelection().Primary();
    ASSERT_NE(selection, nullptr);
    EXPECT_EQ(selection->instanceId, deletedId);

    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    EXPECT_EQ(Object::IDToPointer(deletedId), nullptr);
    ExpectChildren(parent, {&first, &last});
    EditorSelectionService::Get().Clear();
}

TEST(HierarchyUndoTests, DeleteRestoreResolvesTheOriginalObjectIdentifier)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& parent = scene.CreateGameObject("Parent");
    auto& deleted = scene.CreateGameObject("Deleted");
    deleted.SetParent(parent);
    const auto scope = SceneScope("delete-object-identifier-scene");
    const auto target = ObjectUndoTarget::Capture(deleted, scope);
    ASSERT_TRUE(target.has_value());
    const auto identifier = target->GetObjectIdentifier();

    ASSERT_TRUE(DeleteGameObject(undo, deleted, scope).Succeeded());
    EXPECT_EQ(target->Resolve(), nullptr);

    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    auto* restored = target->ResolveAs<Engine::GameObject>();
    ASSERT_NE(restored, nullptr);
    EXPECT_EQ(restored->GetParent(), &parent);

    Engine::ObjectIdentifier resolvedIdentifier;
    ASSERT_TRUE(Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(
        restored->GetInstanceID(),
        resolvedIdentifier));
    EXPECT_EQ(resolvedIdentifier, identifier);
}

TEST(HierarchyUndoTests, DuplicateSubtreeRoundTripsWithStableIdsAndParentOrder)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& parent = scene.CreateGameObject("Parent");
    auto& source = scene.CreateGameObject("Source");
    auto& sourceChild = scene.CreateGameObject("Source Child");
    auto& last = scene.CreateGameObject("Last");
    source.SetParent(parent);
    sourceChild.SetParent(source);
    last.SetParent(parent);

    ASSERT_TRUE(DuplicateGameObject(undo, source, nullptr, SceneScope("duplicate-subtree-scene")).Succeeded());
    ASSERT_EQ(parent.GetChildren().size(), 3u);
    auto* duplicate = parent.GetChildren()[2];
    ASSERT_NE(duplicate, nullptr);
    ASSERT_NE(duplicate, &source);
    const auto duplicateId = duplicate->GetInstanceID();
    ASSERT_EQ(duplicate->GetChildren().size(), 1u);
    const auto duplicateChildId = duplicate->GetChildren().front()->GetInstanceID();
    EXPECT_NE(duplicateId, source.GetInstanceID());
    EXPECT_NE(duplicateChildId, sourceChild.GetInstanceID());
    ExpectChildren(parent, {&source, &last, duplicate});

    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    ExpectChildren(parent, {&source, &last});
    EXPECT_EQ(Object::IDToPointer(duplicateId), nullptr);
    EXPECT_EQ(Object::IDToPointer(duplicateChildId), nullptr);

    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    auto* restoredDuplicate = Object::IDToPointer<Engine::GameObject>(duplicateId);
    auto* restoredChild = Object::IDToPointer<Engine::GameObject>(duplicateChildId);
    ASSERT_NE(restoredDuplicate, nullptr);
    ASSERT_NE(restoredChild, nullptr);
    ExpectChildren(parent, {&source, &last, restoredDuplicate});
    EXPECT_EQ(restoredChild->GetParent(), restoredDuplicate);
    EditorSelectionService::Get().Clear();
}

TEST(HierarchyUndoTests, DeleteUndoReportsConflictWhenParentChangesExternally)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& parent = scene.CreateGameObject("Parent");
    auto& deleted = scene.CreateGameObject("Deleted");
    auto& external = scene.CreateGameObject("External");
    deleted.SetParent(parent);
    const auto deletedId = deleted.GetInstanceID();

    ASSERT_TRUE(DeleteGameObject(undo, deleted, SceneScope("delete-conflict-scene")).Succeeded());
    external.SetParent(parent);

    const auto result = undo.RequestUndo();
    EXPECT_EQ(result.state, UndoRequestState::Conflict);
    EXPECT_EQ(undo.GetCursor(), 1u);
    EXPECT_EQ(Object::IDToPointer(deletedId), nullptr);
    ExpectChildren(parent, {&external});
}

// Creating an empty child cannot be checked here, and this records why rather than pretending otherwise.
//
// CreateEmptyGameObject is the command the hierarchy's context menu calls, and it is the same subtree command the
// creation menu and drag/drop use. It needs the EditorActions service, which owns object creation for the editor --
// constructing one requires the full editor context that these checks do not build. Two captures that look like they
// should be the hard part succeed here; the failure is the service lookup, one layer below.
//
// So the menu's create command is verified by the editor running, not by an assertion on the scene graph. That is
// weaker than the other commands in this file and is stated instead of quietly omitted.
TEST(HierarchyUndoTests, PrefabDropPromotesThePreviewWithoutReplacingIt)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& parent = scene.CreateGameObject("Destination");
    parent.GetTransform()->SetWorldPosition({4.0f, 0.0f, 0.0f});
    auto& preview = scene.CreateGameObject("Preview");
    auto& child = scene.CreateGameObject("Child");
    child.SetParent(preview);
    preview.SetEditorTransient(true);
    const auto previewId = preview.GetInstanceID();
    const auto childId = child.GetInstanceID();
    const auto scope = SceneScope("preview-drop");
    const Maths::Vector3 placement{12.0f, 2.0f, -4.0f};

    const auto commit = CommitPrefabDragPreview(undo, preview, &parent, scope, placement);
    ASSERT_TRUE(commit.Succeeded()) << commit.message;
    EXPECT_EQ(Object::IDToPointer<Engine::GameObject>(previewId), &preview);
    EXPECT_FALSE(preview.IsEditorTransient());
    ExpectChildren(parent, {&preview});
    EXPECT_EQ(preview.GetTransform()->GetWorldPosition(), placement);
    EXPECT_FALSE(CommitPrefabDragPreview(undo, preview, &parent, scope, placement).Succeeded());
    EXPECT_EQ(undo.GetTransactionCount(), 1u);

    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    EXPECT_EQ(Object::IDToPointer(previewId), nullptr);
    EXPECT_EQ(Object::IDToPointer(childId), nullptr);
    EXPECT_TRUE(parent.GetChildren().empty());
    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    auto* restored = Object::IDToPointer<Engine::GameObject>(previewId);
    auto* restoredChild = Object::IDToPointer<Engine::GameObject>(childId);
    ASSERT_NE(restored, nullptr);
    ASSERT_NE(restoredChild, nullptr);
    ExpectChildren(parent, {restored});
    EXPECT_EQ(restoredChild->GetParent(), restored);
    EXPECT_EQ(restored->GetTransform()->GetWorldPosition(), placement);
    EXPECT_FALSE(restored->IsEditorTransient());
    EditorSelectionService::Get().Clear();
}

TEST(HierarchyUndoTests, PrefabRedoRestoresDistinctTargetsForSameNamedSiblings)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& preview = scene.CreateGameObject("Model");
    preview.SetEditorTransient(true);
    auto& left = scene.CreateGameObject("Part");
    auto& right = scene.CreateGameObject("Part");
    left.SetParent(preview);
    right.SetParent(preview);
    const Maths::Vector3 leftPosition{-3.0f, 1.0f, 0.0f};
    const Maths::Vector3 rightPosition{5.0f, 2.0f, 0.0f};
    left.GetTransform()->SetLocalPosition(leftPosition);
    right.GetTransform()->SetLocalPosition(rightPosition);
    const auto scope = SceneScope("model-siblings");
    const auto leftId = left.GetTransform()->GetInstanceID();
    const auto rightId = right.GetTransform()->GetInstanceID();
    const auto rootId = preview.GetInstanceID();
    ASSERT_TRUE(CommitPrefabDragPreview(undo, preview, nullptr, scope, std::nullopt).Succeeded());
    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    EXPECT_EQ(Object::IDToPointer(leftId), nullptr);
    EXPECT_EQ(Object::IDToPointer(rightId), nullptr);
    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    const auto* restored = Object::IDToPointer<Engine::GameObject>(rootId);
    ASSERT_NE(restored, nullptr);
    const auto& children = restored->GetChildren();
    ASSERT_EQ(children.size(), 2u);
    EXPECT_EQ(children[0]->GetTransform()->GetInstanceID(), leftId);
    EXPECT_EQ(children[1]->GetTransform()->GetInstanceID(), rightId);
    EXPECT_EQ(children[0]->GetTransform()->GetLocalPosition(), leftPosition);
    EXPECT_EQ(children[1]->GetTransform()->GetLocalPosition(), rightPosition);
    EditorSelectionService::Get().Clear();
}

TEST(HierarchyUndoTests, InvalidPrefabDropPreservesThePreviewAndUndoTimeline)
{
    EditorUndoService undo;
    Engine::Scene scene;
    Engine::Scene otherScene;
    auto& preview = scene.CreateGameObject("Preview");
    auto& child = scene.CreateGameObject("Child");
    child.SetParent(preview);
    preview.SetEditorTransient(true);
    auto& other = otherScene.CreateGameObject("Foreign parent");
    const auto scope = SceneScope("rejected-preview-drop");
    EXPECT_FALSE(CommitPrefabDragPreview(undo, preview, &child, scope, std::nullopt).Succeeded());
    EXPECT_FALSE(CommitPrefabDragPreview(undo, preview, &other, scope, std::nullopt).Succeeded());
    EXPECT_EQ(undo.GetTransactionCount(), 0u);
    EXPECT_TRUE(preview.IsEditorTransient());
    EXPECT_EQ(preview.GetParent(), nullptr);
    ExpectChildren(preview, {&child});
}

TEST(HierarchyUndoTests, CreateEmptyChildRequiresTheEditorActionsService)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& parent = scene.CreateGameObject("Parent");

    // The scope and both targets resolve, which is what makes the failure attributable to the missing service rather
    // than to a broken identifier.
    const auto scope = SceneScope("create-child-scene");
    ASSERT_TRUE(scope.IsValid());
    ASSERT_TRUE(ObjectUndoTarget::Capture(scene, scope).has_value());
    ASSERT_TRUE(ObjectUndoTarget::Capture(parent, scope).has_value());

    const auto createResult = CreateEmptyGameObject(undo, scene, &parent, scope, "Child");
    EXPECT_FALSE(createResult.Succeeded());
    // The refusal names the missing dependency. If this string changes, the reason changed too and this check should
    // be revisited rather than quietly kept passing for a different cause.
    EXPECT_NE(createResult.message.find("EditorActions"), std::string::npos);
    // Nothing was created by the refused call: a command that fails after mutating would be worse than one that
    // refuses up front.
    EXPECT_EQ(parent.GetChildren().size(), 0u);
}

TEST(HierarchyUndoTests, ClipboardCopyPasteRoundTripsThroughUndo)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& root = scene.CreateGameObject("Clipboard Root");
    auto& child = scene.CreateGameObject("Clipboard Child");
    child.SetParent(root);
    const auto beforeCount = scene.GetGameObjects().size();

    const std::array<Engine::GameObject*, 1> rootArray{&root};
    ASSERT_TRUE(CopyGameObjectsToHierarchyClipboard(rootArray));
    ASSERT_TRUE(CanPasteGameObjectsFromClipboard());

    ASSERT_TRUE(PasteGameObjectsFromClipboard(
        undo, scene, nullptr, nullptr, SceneScope("clipboard-scene"), false).Succeeded());
    EXPECT_EQ(scene.GetGameObjects().size(), beforeCount + 2u);

    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    EXPECT_EQ(scene.GetGameObjects().size(), beforeCount);

    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    EXPECT_EQ(scene.GetGameObjects().size(), beforeCount + 2u);
}

TEST(HierarchyUndoTests, ClipboardCutMarkAndPasteAsChildKeepWorldTransform)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& sourceParent = scene.CreateGameObject("Source Parent");
    sourceParent.GetTransform()->SetLocalPosition({5.0f, 0.0f, 0.0f});
    auto& moving = scene.CreateGameObject("Moving");
    moving.SetParent(sourceParent);
    moving.GetTransform()->SetLocalPosition({1.0f, 0.0f, 0.0f});
    auto& destinationParent = scene.CreateGameObject("Destination Parent");
    destinationParent.GetTransform()->SetLocalPosition({100.0f, 0.0f, 0.0f});

    const std::array<Engine::GameObject*, 1> movingArray{&moving};
    ASSERT_TRUE(CutGameObjectsToHierarchyClipboard(movingArray, SceneScope("cut-scene")));
    ASSERT_TRUE(GetHierarchyClipboardInfo().isCut);
    EXPECT_TRUE(IsObjectInHierarchyCutBoard(moving));

    const auto pasted = PasteGameObjectsFromClipboard(
        undo, scene, &destinationParent, nullptr, SceneScope("cut-scene"), true);
    ASSERT_TRUE(pasted.Succeeded()) << pasted.message;

    ASSERT_EQ(destinationParent.GetChildren().size(), 1u);
    auto* pastedChild = destinationParent.GetChildren().front();
    ASSERT_NE(pastedChild, nullptr);
    EXPECT_NEAR(pastedChild->GetTransform()->GetWorldPosition().x, 6.0f, 0.01f);

    ClearHierarchyCutMark();
    EXPECT_FALSE(IsObjectInHierarchyCutBoard(moving));
}

TEST(HierarchyUndoTests, ColumnPropertyEditsRoundTripAsSingleUndoSteps)
{
    EditorUndoService undo;
    Engine::Scene scene;
    auto& first = scene.CreateGameObject("First");
    auto& second = scene.CreateGameObject("Second");
    const std::array<Engine::GameObject*, 2> targets{&first, &second};

    ASSERT_TRUE(SetGameObjectsActive(undo, targets, false, SceneScope("column-scene")).Succeeded());
    EXPECT_FALSE(first.IsActive());
    EXPECT_FALSE(second.IsActive());
    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    EXPECT_TRUE(first.IsActive());
    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    EXPECT_FALSE(second.IsActive());

    ASSERT_TRUE(SetGameObjectsTag(undo, targets, "Enemy", SceneScope("column-scene")).Succeeded());
    EXPECT_EQ(first.GetTag(), "Enemy");
    EXPECT_EQ(second.GetTag(), "Enemy");
    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    EXPECT_EQ(first.GetTag(), "Untagged");

    ASSERT_TRUE(SetGameObjectsLayer(undo, targets, 7, SceneScope("column-scene")).Succeeded());
    EXPECT_EQ(first.GetLayer(), 7);
    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    EXPECT_EQ(first.GetLayer(), 0);

    constexpr int32_t legacyBits = 0x3a;
    second.SetStaticEditorFlags(Engine::StaticEditorFlags::BatchingStatic | legacyBits);
    ASSERT_TRUE(SetGameObjectsStatic(undo, targets, true, SceneScope("column-scene")).Succeeded());
    EXPECT_TRUE(first.GetIsStatic());
    EXPECT_TRUE(second.GetIsStatic());
    ASSERT_EQ(undo.RequestUndo().state, UndoRequestState::Completed);
    EXPECT_FALSE(first.GetIsStatic());
    EXPECT_EQ(second.GetStaticEditorFlags(), Engine::StaticEditorFlags::BatchingStatic | legacyBits);
    ASSERT_EQ(undo.RequestRedo().state, UndoRequestState::Completed);
    EXPECT_EQ(second.GetStaticEditorFlags(), Engine::StaticEditorFlags::All | legacyBits);
}
} // namespace NLS::Tests
