#pragma once

#include <optional>
#include <string>
#include <span>

#include <Math/Vector3.h>
#include <Engine/PrimitiveType.h>
#include "Undo/EditorUndoService.h"

namespace NLS::Engine
{
class GameObject;
class Scene;
}

namespace NLS::Editor
{
struct EditorAssetDragPayload;
}

namespace NLS::Scripting
{
struct ScriptAsset;
}

namespace NLS::Editor
{
// Changes when a forest command changes the displayed hierarchy order.
[[nodiscard]] uint64_t GetHierarchyOrderRevision();
[[nodiscard]] ExecuteResult DeleteGameObjects(EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects, UndoScopeId scope);
[[nodiscard]] ExecuteResult DuplicateGameObjects(EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects, UndoScopeId scope);
[[nodiscard]] ExecuteResult ReparentGameObjects(EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects, Engine::GameObject* parent, UndoScopeId scope);

struct HierarchyDropLocation
{
    Engine::Scene* destinationScene = nullptr;
    Engine::GameObject* parent = nullptr;
    // Without a sibling, append to the parent's children or to the scene roots.
    const Engine::GameObject* sibling = nullptr;
    bool afterSibling = false;
};

[[nodiscard]] ExecuteResult MoveGameObjectsInHierarchy(EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects, HierarchyDropLocation location, UndoScopeId scope);

// These entry points are deliberately independent from the Hierarchy widget.
// Commands retain ObjectIdentifiers through ObjectUndoTarget, so a rebuilt
// panel cannot leave a history entry with a dangling UI or GameObject pointer.
[[nodiscard]] ExecuteResult RenameGameObject(
    EditorUndoService& undoService,
    Engine::GameObject& gameObject,
    std::string newName,
    UndoScopeId scope);

// Column edits (Active/Tag/Layer cells): one undo step for the whole target set, acting on
// the selection.
[[nodiscard]] ExecuteResult SetGameObjectsActive(
    EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects,
    bool active,
    UndoScopeId scope);
[[nodiscard]] ExecuteResult SetGameObjectsTag(
    EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects,
    std::string tag,
    UndoScopeId scope);
[[nodiscard]] ExecuteResult SetGameObjectsLayer(
    EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects,
    int layer,
    UndoScopeId scope);
[[nodiscard]] ExecuteResult SetGameObjectsStatic(
    EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects,
    bool isStatic,
    UndoScopeId scope);

// A null newParent represents moving the GameObject to the scene root. Root
// ordering is not represented by the engine, while parent child ordering is
// captured and restored by the command.
[[nodiscard]] ExecuteResult ReparentGameObject(
    EditorUndoService& undoService,
    Engine::GameObject& gameObject,
    Engine::GameObject* newParent,
    UndoScopeId scope);

[[nodiscard]] ExecuteResult AddScriptComponent(
    EditorUndoService& undoService,
    Engine::GameObject& gameObject,
    const ::NLS::Scripting::ScriptAsset& scriptAsset,
    UndoScopeId scope);

[[nodiscard]] ExecuteResult DeleteGameObject(
    EditorUndoService& undoService,
    Engine::GameObject& gameObject,
    UndoScopeId scope);

[[nodiscard]] ExecuteResult DuplicateGameObject(
    EditorUndoService& undoService,
    Engine::GameObject& gameObject,
    Engine::GameObject* forcedParent,
    UndoScopeId scope);

/**
 * @brief Promotes a transient drag preview into the hierarchy as one undoable creation.
 * @param undoService Undo timeline for the destination scene.
 * @param preview Live, unparented preview root to retain.
 * @param parent Destination parent, or null for the scene root.
 * @param scope Undo scope of the destination scene.
 * @param placement World position selected by the Scene View.
 * @return The result of recording the creation.
 */
[[nodiscard]] ExecuteResult CommitPrefabDragPreview(
    EditorUndoService& undoService,
    Engine::GameObject& preview,
    Engine::GameObject* parent,
    UndoScopeId scope,
    std::optional<Maths::Vector3> placement);

[[nodiscard]] ExecuteResult CreateGameObjectFromAsset(
    EditorUndoService& undoService,
    const EditorAssetDragPayload& payload,
    Engine::Scene& scene,
    Engine::GameObject* parent,
    UndoScopeId scope,
    std::optional<Maths::Vector3> placementOverride = std::nullopt,
    std::optional<size_t> requestedSiblingIndex = std::nullopt);

[[nodiscard]] ExecuteResult CreateGameObjectFromAsset(
    EditorUndoService& undoService,
    std::string resourcePath,
    Engine::Scene& scene,
    Engine::GameObject* parent,
    UndoScopeId scope,
    std::optional<Maths::Vector3> placementOverride = std::nullopt,
    std::optional<size_t> requestedSiblingIndex = std::nullopt);

// Menu-driven creation uses the same subtree command as drag/drop and
// duplicate. The command captures a durable subtree snapshot immediately
// after its first successful creation, so later Redo never retains a raw
// GameObject pointer or invokes a UI callback.
[[nodiscard]] ExecuteResult CreateEmptyGameObject(
    EditorUndoService& undoService,
    Engine::Scene& scene,
    Engine::GameObject* parent,
    UndoScopeId scope,
    std::string name = {},
    std::optional<size_t> requestedSiblingIndex = std::nullopt);

[[nodiscard]] ExecuteResult CreatePrimitiveGameObject(
    EditorUndoService& undoService,
    Engine::Scene& scene,
    Engine::GameObject* parent,
    Engine::PrimitiveType primitiveType,
    UndoScopeId scope);

[[nodiscard]] ExecuteResult CreateGameObjectWithComponent(
    EditorUndoService& undoService,
    Engine::Scene& scene,
    Engine::GameObject* parent,
    std::string componentTypeName,
    UndoScopeId scope);

// Hierarchy clipboard. Copy captures durable subtree documents, so a paste works across
// scenes and after the source scene closed. Cut is copy plus a cut mark: the sources stay in
// place (greyed) until a paste consumes them or the mark is cleared.
struct HierarchyClipboardInfo
{
    size_t rootCount = 0u;
    bool isCut = false;
    std::string firstRootName;
    };

    bool CopyGameObjectsToHierarchyClipboard(
        std::span<Engine::GameObject* const> objects);
    bool CutGameObjectsToHierarchyClipboard(
        std::span<Engine::GameObject* const> objects, UndoScopeId scope);
    [[nodiscard]] HierarchyClipboardInfo GetHierarchyClipboardInfo();
    void ClearHierarchyCutMark();
    [[nodiscard]] bool IsObjectInHierarchyCutBoard(const Engine::GameObject& object);
    [[nodiscard]] bool CanPasteGameObjectsFromClipboard();

    // Pastes every clipboard root under `parent` (scene root when null),
    // inserting after `afterSibling` when given. `keepWorldTransform` re-applies each root's
    // world transform captured at copy time (paste as child, keeping the world transform).
    [[nodiscard]] ExecuteResult PasteGameObjectsFromClipboard(
        EditorUndoService& undoService,
        Engine::Scene& scene,
        Engine::GameObject* parent,
        Engine::GameObject* afterSibling,
        UndoScopeId scope,
        bool keepWorldTransform);

} // namespace NLS::Editor
