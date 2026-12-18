#include "Panels/HierarchyUndo.h"
#include "Undo/EditorUndoMutationContext.h"
#include "Undo/ObjectUndoTarget.h"
#include "Undo/SceneUndoScopeResolver.h"

#include "Assets/AssetImporterFacade.h"
#include "Assets/EditorAssetDragPayload.h"
#include "Assets/EditorAssetPath.h"
#include "Assets/EditorAssetPathUtils.h"
#include "Core/EditorActions.h"
#include "Core/SceneSelection.h"
#include <Components/TransformComponent.h>
#include "Inspector/EditorSelectionService.h"

#include <Components/Component.h>
#include <GameObject.h>
#include <Object/Object.h>
#include <Reflection/Type.h>
#include <SceneSystem/Scene.h>
#include <Scripting/ScriptComponent.h>
#include <Scripting/ScriptTypes.h>
#include <Serialize/ObjectGraphInstantiator.h>
#include <Serialize/ObjectGraphSerializer.h>
#include <ServiceLocator.h>
#include <Utils/String.h>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace NLS::Editor
{
namespace
{

constexpr size_t kNoSiblingIndex = std::numeric_limits<size_t>::max();
uint64_t g_hierarchyOrderRevision = 0;

[[nodiscard]] UndoRequestResult Failed(std::string message)
{
    return {UndoRequestState::Failed, std::move(message), 0u};
}

[[nodiscard]] UndoRequestResult NoChange(std::string message)
{
    return {UndoRequestState::Completed, std::move(message), 0u};
}

[[nodiscard]] Engine::GameObject* ResolveGameObject(const ObjectUndoTarget& target)
{
    return target.ResolveAs<Engine::GameObject>();
}

[[nodiscard]] Engine::GameObject* ResolveGameObject(const std::optional<ObjectUndoTarget>& target)
{
    return target.has_value() ? ResolveGameObject(*target) : nullptr;
}

[[nodiscard]] Engine::Scene* ResolveScene(const ObjectUndoTarget& target)
{
    return target.ResolveAs<Engine::Scene>();
}

[[nodiscard]] std::optional<size_t> FindSiblingIndex(
    const Engine::GameObject& child,
    const Engine::GameObject* parent)
{
    if (parent == nullptr)
        return std::nullopt;

    const auto& children = parent->GetChildren();
    const auto it = std::find(children.begin(), children.end(), &child);
    if (it == children.end())
        return std::nullopt;
    return static_cast<size_t>(std::distance(children.begin(), it));
}

[[nodiscard]] std::optional<std::vector<ObjectUndoTarget>> SnapshotChildren(
    const Engine::GameObject* parent,
    const UndoScopeId& scope)
{
    std::vector<ObjectUndoTarget> snapshot;
    if (parent == nullptr)
        return snapshot;

    const auto& children = parent->GetChildren();
    snapshot.reserve(children.size());
    for (auto* child : children)
    {
        if (child == nullptr)
            return std::nullopt;
        auto target = ObjectUndoTarget::Capture(*child, scope);
        if (!target.has_value())
            return std::nullopt;
        snapshot.push_back(std::move(*target));
    }
    return snapshot;
}

void EraseChildFromSnapshot(
    std::vector<ObjectUndoTarget>& snapshot,
    const ObjectUndoTarget& child)
{
    const auto found = std::find_if(
        snapshot.begin(),
        snapshot.end(),
        [&child](const ObjectUndoTarget& candidate)
        {
            return candidate.HasSameObjectIdentifier(child);
        });
    if (found != snapshot.end())
        snapshot.erase(found);
}

void InsertChildIntoSnapshot(
    std::vector<ObjectUndoTarget>& snapshot,
    ObjectUndoTarget child,
    const size_t desiredIndex)
{
    snapshot.insert(
        snapshot.begin() + static_cast<std::ptrdiff_t>(std::min(desiredIndex, snapshot.size())),
        std::move(child));
}

[[nodiscard]] UndoValidationResult ValidateChildrenSnapshot(
    const std::optional<ObjectUndoTarget>& parentTarget,
    const std::vector<ObjectUndoTarget>& expectedChildren)
{
    if (!parentTarget.has_value())
        return expectedChildren.empty()
            ? UndoValidationResult::Ready()
            : UndoValidationResult::Failed("A root hierarchy cannot have a child ordering snapshot.");

    auto* parent = ResolveGameObject(*parentTarget);
    if (parent == nullptr)
        return UndoValidationResult::Stale("A hierarchy parent no longer exists.");

    const auto& children = parent->GetChildren();
    if (children.size() != expectedChildren.size())
        return UndoValidationResult::Conflict("The hierarchy child list changed outside the Undo timeline.");

    for (size_t index = 0u; index < children.size(); ++index)
    {
        auto* expectedChild = ResolveGameObject(expectedChildren[index]);
        if (expectedChild == nullptr)
            return UndoValidationResult::Stale("A hierarchy child no longer exists.");
        if (children[index] != expectedChild)
            return UndoValidationResult::Conflict("The hierarchy child order changed outside the Undo timeline.");
    }

    return UndoValidationResult::Ready();
}

[[nodiscard]] bool RestoreSiblingIndex(
    Engine::GameObject& child,
    Engine::GameObject& parent,
    const size_t desiredIndex)
{
    auto& children = parent.GetChildren();
    const auto found = std::find(children.begin(), children.end(), &child);
    if (found == children.end())
        return false;

    auto* childPointer = *found;
    children.erase(found);
    const auto insertionIndex = std::min(desiredIndex, children.size());
    children.insert(children.begin() + static_cast<std::ptrdiff_t>(insertionIndex), childPointer);
    return true;
}

[[nodiscard]] std::optional<std::vector<ObjectUndoTarget>> CaptureSceneRoots(
    const Engine::Scene& scene, const UndoScopeId& scope);
[[nodiscard]] bool RestoreSceneRootOrder(
    Engine::Scene& scene, const std::vector<ObjectUndoTarget>& expected);

void MarkOwningSceneDirty(Engine::GameObject& gameObject)
{
    if (NLS::Core::ServiceLocator::Contains<EditorActions>())
        NLS::Core::ServiceLocator::Get<EditorActions>().MarkOwningSceneDirty(gameObject);
}

[[nodiscard]] UndoValidationResult ValidateHierarchyState(
    const ObjectUndoTarget& childTarget,
    const std::optional<ObjectUndoTarget>& expectedParentTarget,
    const size_t expectedSiblingIndex,
    const std::optional<ObjectUndoTarget>& targetParentTarget,
    const std::vector<ObjectUndoTarget>& expectedOldParentChildren,
    const std::vector<ObjectUndoTarget>& expectedNewParentChildren,
    const std::optional<ObjectUndoTarget>& oldParentTarget,
    const std::optional<ObjectUndoTarget>& newParentTarget)
{
    auto* child = ResolveGameObject(childTarget);
    if (child == nullptr)
        return UndoValidationResult::Stale("The GameObject no longer exists.");

    auto* expectedParent = ResolveGameObject(expectedParentTarget);
    if (expectedParentTarget.has_value() && expectedParent == nullptr)
        return UndoValidationResult::Stale("The previous hierarchy parent no longer exists.");

    auto* targetParent = ResolveGameObject(targetParentTarget);
    if (targetParentTarget.has_value() && targetParent == nullptr)
        return UndoValidationResult::Stale("The destination hierarchy parent no longer exists.");

    if (child->GetParent() != expectedParent)
        return UndoValidationResult::Conflict("The GameObject hierarchy changed outside the Undo timeline.");

    if (expectedParent != nullptr)
    {
        const auto actualIndex = FindSiblingIndex(*child, expectedParent);
        if (!actualIndex.has_value() || *actualIndex != expectedSiblingIndex)
            return UndoValidationResult::Conflict("The GameObject sibling order changed outside the Undo timeline.");
    }

    if (targetParent != nullptr && (targetParent == child || targetParent->IsDescendantOf(child)))
        return UndoValidationResult::Conflict("The target parent would create a hierarchy cycle.");

    const auto oldParentValidation = ValidateChildrenSnapshot(oldParentTarget, expectedOldParentChildren);
    if (oldParentValidation.state != UndoValidationState::Ready)
        return oldParentValidation;

    const auto newParentValidation = ValidateChildrenSnapshot(newParentTarget, expectedNewParentChildren);
    if (newParentValidation.state != UndoValidationState::Ready)
        return newParentValidation;

    return UndoValidationResult::Ready();
}

[[nodiscard]] UndoStartResult ApplyHierarchyState(
    const ObjectUndoTarget& childTarget,
    const std::optional<ObjectUndoTarget>& targetParentTarget,
    const size_t targetSiblingIndex)
{
    NLS_EDITOR_UNDO_REQUIRE_MUTATION_CONTEXT("changing the GameObject hierarchy");
    auto* child = ResolveGameObject(childTarget);
    if (child == nullptr)
        return UndoStartResult::Failed("The GameObject no longer exists.");

    auto* targetParent = ResolveGameObject(targetParentTarget);
    if (targetParentTarget.has_value() && targetParent == nullptr)
        return UndoStartResult::Failed("The destination hierarchy parent no longer exists.");

    if (targetParent != nullptr)
    {
        child->SetParent(*targetParent);
        if (!RestoreSiblingIndex(*child, *targetParent, targetSiblingIndex))
            return UndoStartResult::Failed("The GameObject could not be inserted into the destination hierarchy.");
    }
    else if (child->HasParent())
    {
        child->DetachFromParent();
    }

    MarkOwningSceneDirty(*child);
    return UndoStartResult::Completed();
}

using Engine::Component;
using Engine::Scene;
using Engine::ObjectGraphDocument;
using Engine::ObjectGraphInstantiator;
using Engine::ObjectId;
using Engine::ObjectRecord;
using Engine::PrefabDocument;
using Engine::PropertyRecord;
using Engine::PropertyValue;

struct SubtreeLocation
{
    ObjectUndoTarget scene;
    std::optional<ObjectUndoTarget> parent;
    size_t siblingIndex = kNoSiblingIndex;
    std::vector<ObjectUndoTarget> beforeParentChildren;
    std::vector<ObjectUndoTarget> afterParentChildren;
};

struct SubtreeSnapshot
{
    PrefabDocument prefab;
    std::unordered_map<ObjectId, ObjectUndoTarget> objectTargets;
    ObjectUndoTarget root;
};

// World transform captured for a clipboard root at copy time, so a
// "paste as child (keep world transform)" can re-apply it after attach.
struct ClipboardWorldTransform
{
    Maths::Vector3 position{};
    Maths::Vector3 scale{1.0f, 1.0f, 1.0f};
    Maths::Quaternion rotation{};
};

using SnapshotRecords = std::unordered_map<ObjectId, const ObjectRecord*>;

[[nodiscard]] SnapshotRecords IndexSnapshotRecords(const ObjectGraphDocument& document)
{
    SnapshotRecords records;
    records.reserve(document.objects.size());
    for (const auto& record : document.objects)
        records.emplace(record.id, &record);
    return records;
}

[[nodiscard]] ObjectRecord* FindMutableRecord(ObjectGraphDocument& document, const ObjectId& id)
{
    const auto found = std::find_if(
        document.objects.begin(),
        document.objects.end(),
        [&id](const ObjectRecord& record) { return record.id == id; });
    return found == document.objects.end() ? nullptr : &*found;
}

[[nodiscard]] const PropertyRecord* FindProperty(const ObjectRecord& record, const std::string_view name)
{
    const auto found = std::find_if(
        record.properties.begin(),
        record.properties.end(),
        [name](const PropertyRecord& property) { return property.name == name; });
    return found == record.properties.end() ? nullptr : &*found;
}

[[nodiscard]] PropertyRecord* FindMutableProperty(ObjectRecord& record, const std::string_view name)
{
    const auto found = std::find_if(
        record.properties.begin(),
        record.properties.end(),
        [name](const PropertyRecord& property) { return property.name == name; });
    return found == record.properties.end() ? nullptr : &*found;
}

[[nodiscard]] bool NormalizeSnapshotRootParent(PrefabDocument& prefab)
{
    auto* root = FindMutableRecord(prefab.graph, prefab.graph.root);
    if (root == nullptr)
        return false;

    if (auto* parent = FindMutableProperty(*root, "parent"))
    {
        parent->value = PropertyValue::Null();
        return true;
    }

    root->properties.push_back({"parent", PropertyValue::Null()});
    return true;
}

[[nodiscard]] bool CaptureSubtreeObjectTargets(
    const SnapshotRecords& records,
    const ObjectId& objectId,
    Engine::GameObject& gameObject,
    const UndoScopeId& scope,
    std::unordered_map<ObjectId, ObjectUndoTarget>& objectTargets)
{
    const auto found = records.find(objectId);
    const auto* record = found == records.end() ? nullptr : found->second;
    auto gameObjectTarget = ObjectUndoTarget::Capture(gameObject, scope);
    if (record == nullptr || !gameObjectTarget.has_value() ||
        !objectTargets.emplace(objectId, std::move(*gameObjectTarget)).second)
        return false;

    const auto* componentProperty = FindProperty(*record, "components");
    if (componentProperty == nullptr || componentProperty->value.GetKind() != PropertyValue::Kind::Array)
        return false;

    const auto& components = gameObject.GetComponents();
    size_t componentIndex = 0u;
    for (const auto& reference : componentProperty->value.GetArray())
    {
        while (componentIndex < components.size() && components[componentIndex] == nullptr)
            ++componentIndex;
        if (componentIndex >= components.size() || reference.GetKind() != PropertyValue::Kind::OwnedReference)
            return false;
        auto componentTarget = ObjectUndoTarget::Capture(*components[componentIndex], scope);
        if (!componentTarget.has_value() ||
            !objectTargets.emplace(reference.GetObjectId(), std::move(*componentTarget)).second)
            return false;
        ++componentIndex;
    }
    while (componentIndex < components.size())
    {
        if (components[componentIndex] != nullptr)
            return false;
        ++componentIndex;
    }

    const auto* childrenProperty = FindProperty(*record, "children");
    if (childrenProperty == nullptr || childrenProperty->value.GetKind() != PropertyValue::Kind::Array)
        return false;

    const auto& children = gameObject.GetChildren();
    size_t childIndex = 0u;
    for (const auto& reference : childrenProperty->value.GetArray())
    {
        while (childIndex < children.size() && children[childIndex] == nullptr)
            ++childIndex;
        if (childIndex >= children.size() || reference.GetKind() != PropertyValue::Kind::OwnedReference)
            return false;
        if (!CaptureSubtreeObjectTargets(
                records,
                reference.GetObjectId(),
                *children[childIndex],
                scope,
                objectTargets))
            return false;
        ++childIndex;
    }
    while (childIndex < children.size())
    {
        if (children[childIndex] != nullptr)
            return false;
        ++childIndex;
    }
    return true;
}

[[nodiscard]] std::optional<SubtreeSnapshot> CaptureSubtree(
    Engine::GameObject& root,
    const UndoScopeId& scope)
{
    if (root.GetScene() == nullptr)
        return std::nullopt;

    SubtreeSnapshot snapshot;
    snapshot.prefab = Engine::ObjectGraphSerializer::SerializeSceneSubtree(root);
    snapshot.objectTargets.reserve(snapshot.prefab.graph.objects.size());
    if (!NormalizeSnapshotRootParent(snapshot.prefab) || !CaptureSubtreeObjectTargets(IndexSnapshotRecords(snapshot.prefab.graph), snapshot.prefab.graph.root, root, scope, snapshot.objectTargets))
    {
        return std::nullopt;
    }
    const auto rootTarget = snapshot.objectTargets.find(snapshot.prefab.graph.root);
    if (rootTarget == snapshot.objectTargets.end())
        return std::nullopt;
    snapshot.root = rootTarget->second;
    return snapshot;
}

[[nodiscard]] size_t EstimateSnapshotBytes(const SubtreeSnapshot& snapshot)
{
    size_t bytes = sizeof(SubtreeSnapshot) + snapshot.objectTargets.size() *
        (sizeof(ObjectId) + sizeof(ObjectUndoTarget));
    for (const auto& record : snapshot.prefab.graph.objects)
    {
        bytes += sizeof(ObjectRecord) + record.typeName.size() + record.debugName.size() + record.debugPath.size();
        for (const auto& property : record.properties)
            bytes += sizeof(PropertyRecord) + property.name.size();
    }
    return bytes;
}

[[nodiscard]] std::optional<SubtreeLocation> CaptureDeletionLocation(
    Engine::GameObject& root,
    const UndoScopeId& scope)
{
    SubtreeLocation location;
    auto* scene = root.GetScene();
    auto* parent = root.GetParent();
    if (scene == nullptr)
        return std::nullopt;
    auto sceneTarget = ObjectUndoTarget::Capture(*scene, scope);
    auto rootTarget = ObjectUndoTarget::Capture(root, scope);
    if (!sceneTarget.has_value() || !rootTarget.has_value())
        return std::nullopt;
    location.scene = std::move(*sceneTarget);
    if (parent != nullptr)
    {
        auto parentTarget = ObjectUndoTarget::Capture(*parent, scope);
        if (!parentTarget.has_value())
            return std::nullopt;
        location.parent = std::move(*parentTarget);
    }
    location.siblingIndex = parent != nullptr
        ? FindSiblingIndex(root, parent).value_or(kNoSiblingIndex)
        : kNoSiblingIndex;
    auto beforeChildren = SnapshotChildren(parent, scope);
    if (!beforeChildren.has_value())
        return std::nullopt;
    location.beforeParentChildren = std::move(*beforeChildren);
    location.afterParentChildren = location.beforeParentChildren;
    EraseChildFromSnapshot(location.afterParentChildren, *rootTarget);
    return location;
}

[[nodiscard]] std::optional<SubtreeLocation> CaptureCreationLocation(
    Scene& scene,
    Engine::GameObject* parent,
    const UndoScopeId& scope)
{
    SubtreeLocation location;
    auto sceneTarget = ObjectUndoTarget::Capture(scene, scope);
    if (!sceneTarget.has_value())
        return std::nullopt;
    location.scene = std::move(*sceneTarget);
    if (parent != nullptr)
    {
        auto parentTarget = ObjectUndoTarget::Capture(*parent, scope);
        if (!parentTarget.has_value())
            return std::nullopt;
        location.parent = std::move(*parentTarget);
    }
    auto beforeChildren = SnapshotChildren(parent, scope);
    if (!beforeChildren.has_value())
        return std::nullopt;
    location.beforeParentChildren = std::move(*beforeChildren);
    return location;
}

[[nodiscard]] bool FinalizeCreationLocation(
    SubtreeLocation& location,
    const Engine::GameObject& root,
    const UndoScopeId& scope)
{
    auto* parent = ResolveGameObject(location.parent);
    if (root.GetParent() != parent)
        return false;
    location.siblingIndex = parent != nullptr
        ? FindSiblingIndex(root, parent).value_or(kNoSiblingIndex)
        : kNoSiblingIndex;
    if (parent != nullptr && location.siblingIndex == kNoSiblingIndex)
        return false;
    auto afterChildren = SnapshotChildren(parent, scope);
    if (!afterChildren.has_value())
        return false;
    location.afterParentChildren = std::move(*afterChildren);
    return true;
}

[[nodiscard]] UndoValidationResult ValidateLocation(
    const SubtreeLocation& location,
    const std::vector<ObjectUndoTarget>& expectedChildren)
{
    auto* scene = ResolveScene(location.scene);
    if (scene == nullptr)
        return UndoValidationResult::Stale("The owning Scene no longer exists.");
    if (!location.parent.has_value())
        return UndoValidationResult::Ready();

    auto* parent = ResolveGameObject(location.parent);
    if (parent == nullptr || parent->GetScene() != scene)
        return UndoValidationResult::Stale("The hierarchy parent no longer exists.");
    return ValidateChildrenSnapshot(location.parent, expectedChildren);
}

[[nodiscard]] UndoValidationResult ValidateSubtreeAbsent(
    const SubtreeSnapshot& snapshot,
    const SubtreeLocation& location,
    const std::vector<ObjectUndoTarget>& expectedParentChildren)
{
    const auto locationValidation = ValidateLocation(location, expectedParentChildren);
    if (locationValidation.state != UndoValidationState::Ready)
        return locationValidation;

    for (const auto& [objectId, target] : snapshot.objectTargets)
    {
        static_cast<void>(objectId);
        if (!target.IsValid())
            return UndoValidationResult::Failed("The hierarchy snapshot contains an invalid object target.");
        if (target.Resolve() != nullptr)
            return UndoValidationResult::Conflict("A deleted hierarchy object target is now occupied.");
    }
    return UndoValidationResult::Ready();
}

[[nodiscard]] UndoValidationResult ValidateSubtreePresent(
    const SubtreeSnapshot& snapshot,
    const SubtreeLocation& location,
    const std::vector<ObjectUndoTarget>& expectedParentChildren)
{
    const auto locationValidation = ValidateLocation(location, expectedParentChildren);
    if (locationValidation.state != UndoValidationState::Ready)
        return locationValidation;

    auto* root = ResolveGameObject(snapshot.root);
    if (root == nullptr)
        return UndoValidationResult::Stale("The hierarchy root no longer exists.");
    auto* scene = ResolveScene(location.scene);
    auto* parent = ResolveGameObject(location.parent);
    if (root->GetScene() != scene || root->GetParent() != parent)
        return UndoValidationResult::Conflict("The hierarchy root moved outside the Undo timeline.");
    if (parent != nullptr)
    {
        const auto actualIndex = FindSiblingIndex(*root, parent);
        if (!actualIndex.has_value() || *actualIndex != location.siblingIndex)
            return UndoValidationResult::Conflict("The hierarchy root sibling order changed outside the Undo timeline.");
    }

    for (const auto& [objectId, target] : snapshot.objectTargets)
    {
        static_cast<void>(objectId);
        if (target.Resolve() == nullptr)
            return UndoValidationResult::Stale("A hierarchy subtree object no longer exists.");
    }
    return UndoValidationResult::Ready();
}

[[nodiscard]] bool AttachAtLocation(
    Engine::GameObject& root,
    const SubtreeLocation& location)
{
    auto* parent = ResolveGameObject(location.parent);
    if (location.parent.has_value() && parent == nullptr)
        return false;
    if (parent == nullptr)
    {
        if (root.HasParent())
            root.DetachFromParent();
        return true;
    }

    root.SetParent(*parent);
    return RestoreSiblingIndex(root, *parent, location.siblingIndex);
}

[[nodiscard]] bool DestroySubtreeImmediately(Scene& scene, Engine::GameObject& root)
{
    // Marking first runs prefab-resource cleanup listeners. Scene destruction
    // is deliberately immediate so the IDs are unavailable only until Undo.
    root.MarkAsDestroy();
    return scene.DestroyGameObject(root);
}

[[nodiscard]] bool MapRestoredSnapshotObjects(
    const SubtreeSnapshot& snapshot,
    const Engine::PrefabInstantiationResult& instantiation,
    std::unordered_map<ObjectId, Object*>& liveObjects)
{
    liveObjects.clear();
    liveObjects.reserve(snapshot.objectTargets.size());
    const auto records = IndexSnapshotRecords(snapshot.prefab.graph);
    for (const auto& [gameObject, objectId] : instantiation.sourceByInstanceObject)
    {
        if (gameObject == nullptr || !liveObjects.emplace(objectId, gameObject).second)
            return false;

        const auto found = records.find(objectId);
        const auto* componentProperty = found == records.end() ? nullptr : FindProperty(*found->second, "components");
        if (componentProperty == nullptr || componentProperty->value.GetKind() != PropertyValue::Kind::Array)
            return false;

        const auto& components = gameObject->GetComponents();
        size_t componentIndex = 0u;
        for (const auto& reference : componentProperty->value.GetArray())
        {
            while (componentIndex < components.size() && components[componentIndex] == nullptr)
                ++componentIndex;
            if (componentIndex >= components.size() || reference.GetKind() != PropertyValue::Kind::OwnedReference ||
                !liveObjects.emplace(reference.GetObjectId(), components[componentIndex].get()).second)
            {
                return false;
            }
            ++componentIndex;
        }
        while (componentIndex < components.size())
        {
            if (components[componentIndex] != nullptr)
                return false;
            ++componentIndex;
        }
    }
    return liveObjects.size() == snapshot.objectTargets.size();
}

struct RestoreSubtreeResult
{
    Engine::GameObject* root = nullptr;
    std::string message;
    bool rollbackFailed = false;
};

[[nodiscard]] RestoreSubtreeResult RestoreSubtree(
    const SubtreeSnapshot& snapshot,
    const SubtreeLocation& location)
{
    NLS_EDITOR_UNDO_REQUIRE_MUTATION_CONTEXT("restoring a GameObject hierarchy subtree");
    auto* scene = ResolveScene(location.scene);
    if (scene == nullptr)
        return {nullptr, "The owning Scene no longer exists."};

    auto& persistentManager = Engine::PersistentManager::Instance();
    std::vector<const ObjectUndoTarget*> reservations;
    reservations.reserve(snapshot.objectTargets.size());
    for (const auto& [objectId, target] : snapshot.objectTargets)
    {
        static_cast<void>(objectId);
        if (!target.IsValid() ||
            !persistentManager.ReserveObjectIdentifier(target.GetObjectIdentifier()))
        {
            for (const auto* reserved : reservations)
                persistentManager.ReleaseReservedObjectIdentifier(reserved->GetObjectIdentifier());
            return {nullptr, "A restored hierarchy object identifier is already occupied."};
        }
        reservations.push_back(&target);
    }

    auto releaseReservations = [&persistentManager, &reservations]()
    {
        for (const auto* reserved : reservations)
            persistentManager.ReleaseReservedObjectIdentifier(reserved->GetObjectIdentifier());
    };

    Engine::LoadPolicy policy;
    policy.missingAssetPolicy = Engine::MissingAssetPolicy::Preserve;
    policy.invalidReferencePolicy = Engine::InvalidReferencePolicy::Preserve;
    policy.deferAssetReferenceResolution = true;
    policy.skipDeferredAssetReferenceCacheLookup = true;
    const auto instantiation = ObjectGraphInstantiator::InstantiatePrefabGraph(snapshot.prefab.graph, *scene, policy);
    if (instantiation.root == nullptr)
    {
        releaseReservations();
        return {nullptr, "The hierarchy subtree ObjectGraph could not be instantiated."};
    }

    auto cleanupInstantiated = [&scene, root = instantiation.root, &releaseReservations]()
    {
        if (root != nullptr && root->GetScene() == scene)
            static_cast<void>(DestroySubtreeImmediately(*scene, *root));
        releaseReservations();
    };

    std::unordered_map<ObjectId, Object*> liveObjects;
    if (!MapRestoredSnapshotObjects(snapshot, instantiation, liveObjects))
    {
        cleanupInstantiated();
        return {nullptr, "The restored hierarchy subtree does not match its ObjectGraph snapshot."};
    }

    for (const auto& [objectId, target] : snapshot.objectTargets)
    {
        const auto found = liveObjects.find(objectId);
        if (found == liveObjects.end() || found->second == nullptr || !target.IsValid())
        {
            cleanupInstantiated();
            return {nullptr, "The restored hierarchy subtree is missing a stable object mapping."};
        }

        // Bind via the persistent identifier. PersistentManager performs the
        // short-lived InstanceID lookup internally and refuses an occupied
        // target, so the command itself never stores or reuses an InstanceID.
        if (target.Resolve() != nullptr ||
            persistentManager.BindObjectIdentifier(
                *found->second,
                target.GetObjectIdentifier()) == InstanceID_None ||
            !target.Matches(*found->second) ||
            !persistentManager.BindObjectGraphId(*scene, *found->second, objectId))
        {
            cleanupInstantiated();
            return {nullptr, "The restored hierarchy subtree could not reclaim its stable object identifiers."};
        }
    }

    if (ResolveGameObject(snapshot.root) != instantiation.root || !AttachAtLocation(*instantiation.root, location))
    {
        cleanupInstantiated();
        return {nullptr, "The restored hierarchy subtree could not be placed at its original location."};
    }

    MarkOwningSceneDirty(*instantiation.root);
    return {instantiation.root, {}};
}

[[nodiscard]] Engine::GameObject* InstantiateSubtreeWithoutStableIds(
    const PrefabDocument& prefab,
    Scene& scene,
    const SubtreeLocation& location)
{
    Engine::LoadPolicy policy;
    policy.missingAssetPolicy = Engine::MissingAssetPolicy::Preserve;
    policy.invalidReferencePolicy = Engine::InvalidReferencePolicy::Preserve;
    policy.deferAssetReferenceResolution = true;
    policy.skipDeferredAssetReferenceCacheLookup = true;
    const auto instantiation = ObjectGraphInstantiator::InstantiatePrefabGraph(prefab.graph, scene, policy);
    if (instantiation.root == nullptr)
        return nullptr;
    if (AttachAtLocation(*instantiation.root, location))
        return instantiation.root;

    static_cast<void>(DestroySubtreeImmediately(scene, *instantiation.root));
    return nullptr;
}

struct UndoSelectionTarget
{
    InspectorTargetKind kind = InspectorTargetKind::None;
    std::optional<ObjectUndoTarget> object;
    std::string assetId;
    std::string resourcePath;
    std::string typeName;
};

struct UndoSelectionSnapshot
{
    std::vector<UndoSelectionTarget> targets;
    std::optional<size_t> activeIndex;
};

[[nodiscard]] UndoSelectionSnapshot CaptureSelection(const UndoScopeId& scope)
{
    UndoSelectionSnapshot snapshot;
    const auto& selection = EditorSelectionService::Get().GetSelection();
    snapshot.targets.reserve(selection.targets.size());
    for (const auto& target : selection.targets)
    {
        UndoSelectionTarget captured;
        captured.kind = target.kind;
        captured.assetId = target.assetId;
        captured.resourcePath = target.resourcePath;
        captured.typeName = target.typeName;
        if (target.IsObjectTarget())
        {
            auto* object = Object::IDToPointer(target.instanceId);
            if (object == nullptr)
                continue;
            captured.object = ObjectUndoTarget::Capture(*object, scope);
            if (!captured.object.has_value())
                continue;
        }
        if (selection.Active() && target == *selection.Active()) snapshot.activeIndex = snapshot.targets.size();
        snapshot.targets.push_back(std::move(captured));
    }
    return snapshot;
}

[[nodiscard]] UndoSelectionSnapshot SelectionWithoutSubtree(
    UndoSelectionSnapshot selection,
    const SubtreeSnapshot& snapshot)
{
    selection.targets.erase(
        std::remove_if(
            selection.targets.begin(),
            selection.targets.end(),
            [&snapshot](const UndoSelectionTarget& target)
            {
                if (!target.object.has_value())
                    return false;
                return std::any_of(
                    snapshot.objectTargets.begin(),
                    snapshot.objectTargets.end(),
                    [&target](const auto& entry)
                    {
                        return entry.second.HasSameObjectIdentifier(*target.object);
                    });
            }),
        selection.targets.end());
    return selection;
}

[[nodiscard]] UndoSelectionSnapshot SelectionForGameObject(
    Engine::GameObject& gameObject,
    const UndoScopeId& scope)
{
    UndoSelectionSnapshot selection;
    auto target = ObjectUndoTarget::Capture(gameObject, scope);
    if (!target.has_value())
        return selection;
    selection.targets.push_back({InspectorTargetKind::GameObject, std::move(*target), {}, {}, {}});
    return selection;
}

void RestoreSelection(const UndoSelectionSnapshot& snapshot)
{
    InspectorTargetSet selection;
    selection.targets.reserve(snapshot.targets.size());
    Engine::GameObject* primaryGameObject = nullptr;
    for (size_t index = 0; index < snapshot.targets.size(); ++index)
    {
        const auto& target = snapshot.targets[index];
        if (target.object.has_value())
        {
            auto* object = target.object->Resolve();
            if (object == nullptr)
                continue;
            if (target.kind == InspectorTargetKind::GameObject && primaryGameObject == nullptr)
                primaryGameObject = dynamic_cast<Engine::GameObject*>(object);
            selection.targets.push_back(InspectorTargetHandle::FromObject(*object, target.kind));
            if (snapshot.activeIndex == index) selection.activeTarget = selection.targets.back();
            continue;
        }

        selection.targets.push_back(InspectorTargetHandle::FromAsset(
            target.kind,
            target.resourcePath,
            target.assetId,
            target.typeName));
        if (snapshot.activeIndex == index) selection.activeTarget = selection.targets.back();
    }
    selection.Normalize();

    if (NLS::Core::ServiceLocator::Contains<EditorActions>())
    {
        auto& actions = NLS::Core::ServiceLocator::Get<EditorActions>();
        if (selection.IsSingleTarget() && primaryGameObject != nullptr)
        {
            actions.SelectGameObject(*primaryGameObject);
            return;
        }
        if (selection.Empty())
        {
            actions.UnselectGameObject();
            return;
        }
    }
    EditorSelectionService::Get().SetSelection(std::move(selection));
}

[[nodiscard]] std::string MakeDuplicateName(
    const Engine::GameObject& source,
    const Scene& scene,
    const Engine::GameObject* parent)
{
    const auto& adjacent = parent != nullptr ? parent->GetChildren() : scene.GetGameObjects();
    return NLS::Utils::String::GenerateUnique(source.GetName(), [&adjacent, parent](std::string candidate)
    {
        return std::none_of(adjacent.begin(), adjacent.end(), [&candidate, parent](const Engine::GameObject* gameObject)
        {
            return gameObject != nullptr && (parent != nullptr || !gameObject->HasParent()) &&
                gameObject->GetName() == candidate;
        });
    });
}

enum class SubtreeCommandKind : uint8_t
{
    Delete,
    Duplicate,
    AssetPayload,
    AssetPath,
    Empty,
    Primitive,
    Component,
    Clipboard
};

// Shared only so a delayed completion can tell whether its pending asset
// creation is still the live one without touching a possibly destroyed
// command object.
struct PendingAssetCreationState
{
    uint64_t generation = 0u;
    bool active = false;
};

class SubtreeUndoCommand final : public IEditorUndoCommand
{
public:
    SubtreeUndoCommand(
        UndoCommandInfo info,
        SubtreeCommandKind kind,
        SubtreeLocation location,
        UndoSelectionSnapshot selectionBefore,
        std::optional<SubtreeSnapshot> snapshot = std::nullopt,
        std::optional<SubtreeSnapshot> duplicateSource = std::nullopt,
        std::optional<ObjectUndoTarget> duplicateSourceTarget = std::nullopt,
        EditorAssetDragPayload payload = {},
        std::string resourcePath = {},
        std::optional<Maths::Vector3> placementOverride = std::nullopt,
        std::optional<Engine::PrimitiveType> primitiveType = std::nullopt,
        std::string componentTypeName = {},
        std::string initialName = {},
        std::optional<PrefabDocument> clipboardDocument = std::nullopt,
        std::optional<ClipboardWorldTransform> clipboardWorld = std::nullopt,
        bool keepWorldTransform = false)
        : m_info(std::move(info))
        , m_kind(kind)
        , m_location(std::move(location))
        , m_selectionBefore(std::move(selectionBefore))
        , m_snapshot(std::move(snapshot))
        , m_duplicateSource(std::move(duplicateSource))
        , m_duplicateSourceTarget(std::move(duplicateSourceTarget))
        , m_payload(payload)
        , m_resourcePath(std::move(resourcePath))
        , m_placementOverride(std::move(placementOverride))
        , m_primitiveType(primitiveType)
        , m_componentTypeName(std::move(componentTypeName))
        , m_initialName(std::move(initialName))
        , m_clipboardDocument(std::move(clipboardDocument))
        , m_clipboardWorld(std::move(clipboardWorld))
        , m_keepWorldTransform(keepWorldTransform)
    {
    }

    SubtreeUndoCommand(UndoCommandInfo info,
                       SubtreeLocation location,
                       UndoSelectionSnapshot selectionBefore,
                       Engine::GameObject& preview,
                       std::optional<Maths::Vector3> placement)
        : SubtreeUndoCommand(std::move(info), SubtreeCommandKind::AssetPayload,
                             std::move(location), std::move(selectionBefore))
    {
        m_previewRoot = preview.GetHandle();
        m_placementOverride = placement;
    }
    [[nodiscard]] UndoCommandInfo GetInfo() const override
    {
        return m_info;
    }

    [[nodiscard]] bool MayCompleteAsynchronously() const override
    {
        return !m_previewRoot && (m_kind == SubtreeCommandKind::AssetPayload || m_kind == SubtreeCommandKind::AssetPath);
    }

    [[nodiscard]] UndoValidationResult Validate(
        const UndoDirection direction,
        const UndoExecutionContext& context) const override
    {
        if (m_assetCreationPending && context.IsOperationCurrent())
            return UndoValidationResult::Conflict("The dragged asset is still importing.");

        if (m_kind == SubtreeCommandKind::Delete)
        {
            if (!m_snapshot.has_value())
                return UndoValidationResult::Failed("The deleted hierarchy subtree has no recovery snapshot.");
            return direction == UndoDirection::Undo
                ? ValidateSubtreeAbsent(*m_snapshot, m_location, m_location.afterParentChildren)
                : ValidateSubtreePresent(*m_snapshot, m_location, m_location.beforeParentChildren);
        }

        if (direction == UndoDirection::Undo)
        {
            if (!m_snapshot.has_value())
                return UndoValidationResult::Failed("The created hierarchy subtree has no recovery snapshot.");
            return ValidateSubtreePresent(*m_snapshot, m_location, m_location.afterParentChildren);
        }

        if (m_snapshot.has_value())
            return ValidateSubtreeAbsent(*m_snapshot, m_location, m_location.beforeParentChildren);

        const auto locationValidation = ValidateLocation(m_location, m_location.beforeParentChildren);
        if (locationValidation.state != UndoValidationState::Ready)
            return locationValidation;
        if (m_previewRoot)
        {
            const auto* preview = Object::HandleToPointer<Engine::GameObject>(*m_previewRoot);
            if (!preview || !preview->IsAlive() || preview->GetScene() != ResolveScene(m_location.scene))
                return UndoValidationResult::Stale("The drag preview is no longer in the destination scene.");
            if (!preview->IsEditorTransient() || preview->GetParent())
                return UndoValidationResult::Conflict("The drag preview was already committed or reparented.");
            const auto* parent = ResolveGameObject(m_location.parent);
            if (parent && (parent == preview || parent->IsDescendantOf(preview) || parent->IsEditorTransient()))
                return UndoValidationResult::Conflict("Cannot drop a preview into a transient hierarchy.");
            return UndoValidationResult::Ready();
        }
        if (m_kind == SubtreeCommandKind::Duplicate)
        {
            auto* source = ResolveGameObject(m_duplicateSourceTarget);
            if (source == nullptr || source->GetScene() != ResolveScene(m_location.scene))
                return UndoValidationResult::Stale("The GameObject to duplicate no longer exists.");
            if (!m_duplicateSource.has_value())
                return UndoValidationResult::Failed("The duplicated hierarchy subtree has no source snapshot.");
        }
        else if (m_kind == SubtreeCommandKind::Clipboard)
        {
            if (!m_clipboardDocument.has_value())
                return UndoValidationResult::Failed("The hierarchy clipboard is empty.");
        }
        else if (!NLS::Core::ServiceLocator::Contains<EditorActions>())
        {
            return UndoValidationResult::Failed("The EditorActions service is unavailable for hierarchy creation.");
        }

        if (m_kind == SubtreeCommandKind::Primitive && !m_primitiveType.has_value())
            return UndoValidationResult::Failed("The primitive type is unavailable for hierarchy creation.");
        if (m_kind == SubtreeCommandKind::Component)
        {
            const auto componentType = meta::Type::GetFromName(m_componentTypeName);
            if (!componentType.IsValid() || !componentType.DerivesFrom(NLS_TYPEOF(Component)))
                return UndoValidationResult::Failed("The component type is unavailable for hierarchy creation.");
        }
        return UndoValidationResult::Ready();
    }

    UndoStartResult Apply(
        const UndoDirection direction,
        const UndoExecutionContext& context,
        UndoCompletion completion) override
    {
        NLS_EDITOR_UNDO_REQUIRE_MUTATION_CONTEXT("changing a hierarchy subtree");
        if (m_kind == SubtreeCommandKind::Delete)
        {
            if (direction == UndoDirection::Undo)
                return RestoreDeletedSubtree();
            return DeleteCreatedSubtree();
        }

        if (direction == UndoDirection::Undo)
            return DeleteCreatedSubtree();
        return m_snapshot.has_value()
            ? RestoreCreatedSubtree()
            : CreateInitialSubtree(context, std::move(completion));
    }

    bool TryMergeFrom(const IEditorUndoCommand&) override
    {
        // Hierarchy subtrees are structural changes and must never time-merge.
        return false;
    }

private:
    [[nodiscard]] UndoStartResult DeleteCreatedSubtree()
    {
        if (!m_snapshot.has_value())
            return UndoStartResult::Failed("The hierarchy subtree has no recovery snapshot.");
        auto* scene = ResolveScene(m_location.scene);
        auto* root = ResolveGameObject(m_snapshot->root);
        if (scene == nullptr || root == nullptr || root->GetScene() != scene)
            return UndoStartResult::Failed("The hierarchy subtree no longer exists.");
        MarkOwningSceneDirty(*root);
        if (!DestroySubtreeImmediately(*scene, *root))
            return UndoStartResult::Failed("The hierarchy subtree could not be removed.");

        RestoreSelection(m_selectionBefore);
        return UndoStartResult::Completed();
    }

    [[nodiscard]] UndoStartResult RestoreDeletedSubtree()
    {
        if (!m_snapshot.has_value())
            return UndoStartResult::Failed("The deleted hierarchy subtree has no recovery snapshot.");
        const auto result = RestoreSubtree(*m_snapshot, m_location);
        if (result.root == nullptr)
            return UndoStartResult::Failed(result.message, result.rollbackFailed);
        RestoreSelection(m_selectionBefore);
        return UndoStartResult::Completed();
    }

    [[nodiscard]] UndoStartResult RestoreCreatedSubtree()
    {
        if (!m_snapshot.has_value())
            return UndoStartResult::Failed("The created hierarchy subtree has no recovery snapshot.");
        const auto result = RestoreSubtree(*m_snapshot, m_location);
        if (result.root == nullptr)
            return UndoStartResult::Failed(result.message, result.rollbackFailed);
        RestoreSelection(m_selectionAfter);
        return UndoStartResult::Completed();
    }

    [[nodiscard]] UndoStartResult CreateInitialSubtree(
        const UndoExecutionContext& context,
        UndoCompletion completion)
    {
        auto* scene = ResolveScene(m_location.scene);
        if (scene == nullptr)
            return UndoStartResult::Failed("The owning Scene no longer exists.");

        if (m_previewRoot)
        {
            auto* preview = Object::HandleToPointer<Engine::GameObject>(*m_previewRoot);
            if (!preview || preview->GetScene() != scene || !preview->IsEditorTransient())
                return UndoStartResult::Failed("The drag preview is no longer available.");
            preview->SetEditorTransient(false);
            if (auto* parent = ResolveGameObject(m_location.parent))
                preview->SetParent(*parent);
            if (m_placementOverride && preview->GetTransform())
                preview->GetTransform()->SetWorldPosition(*m_placementOverride);
            return FinalizeCreatedSubtree(*scene, *preview);
        }
        Engine::GameObject* created = nullptr;
        if (m_kind == SubtreeCommandKind::Duplicate)
        {
            auto* source = ResolveGameObject(m_duplicateSourceTarget);
            if (source == nullptr || !m_duplicateSource.has_value())
                return UndoStartResult::Failed("The GameObject to duplicate no longer exists.");
            created = InstantiateSubtreeWithoutStableIds(m_duplicateSource->prefab, *scene, m_location);
            if (created != nullptr)
            {
                const auto* parent = ResolveGameObject(m_location.parent);
                created->SetName(MakeDuplicateName(*source, *scene, parent));
            }
        }
        else if (m_kind == SubtreeCommandKind::Clipboard)
        {
            if (!m_clipboardDocument.has_value())
                return UndoStartResult::Failed("The hierarchy clipboard is empty.");
            created = InstantiateSubtreeWithoutStableIds(*m_clipboardDocument, *scene, m_location);
            if (created != nullptr && m_keepWorldTransform && m_clipboardWorld.has_value())
            {
                if (auto* transform = created->GetTransform())
                {
                    transform->SetWorldPosition(m_clipboardWorld->position);
                    transform->SetWorldRotation(m_clipboardWorld->rotation);
                    transform->SetWorldScale(m_clipboardWorld->scale);
                }
            }
        }
        else
        {
            if (!NLS::Core::ServiceLocator::Contains<EditorActions>())
                return UndoStartResult::Failed("The EditorActions service is unavailable for hierarchy creation.");
            auto& actions = NLS::Core::ServiceLocator::Get<EditorActions>();
            auto* parent = ResolveGameObject(m_location.parent);
            switch (m_kind)
            {
            case SubtreeCommandKind::AssetPayload:
            case SubtreeCommandKind::AssetPath:
                if (!completion)
                {
                    created = m_kind == SubtreeCommandKind::AssetPayload
                        ? actions.CreateGameObjectFromAssetBlocking(m_payload, true, parent, m_placementOverride)
                        : actions.CreateGameObjectFromAssetBlocking(m_resourcePath, true, parent, m_placementOverride);
                    break;
                }
                {
                    const auto attempt = TryCreateAssetImmediately(actions, *scene, parent);
                    if (attempt.created != nullptr)
                    {
                        created = attempt.created;
                        break;
                    }
                    if (!attempt.pendingImport)
                        return UndoStartResult::Failed(
                            attempt.message.empty() ? "The hierarchy subtree could not be created." : attempt.message);
                    return SchedulePendingAssetCreation(actions, context, std::move(completion));
                }
            case SubtreeCommandKind::Empty:
                created = actions.CreateEmptyGameObject(true, parent, m_initialName);
                break;
            case SubtreeCommandKind::Primitive:
                if (!m_primitiveType.has_value())
                    return UndoStartResult::Failed("The primitive type is unavailable for hierarchy creation.");
                created = actions.CreatePrimitive(*m_primitiveType, true, parent);
                break;
            case SubtreeCommandKind::Component:
            {
                const auto componentType = meta::Type::GetFromName(m_componentTypeName);
                if (!componentType.IsValid() || !componentType.DerivesFrom(NLS_TYPEOF(Component)))
                    return UndoStartResult::Failed("The component type is unavailable for hierarchy creation.");

                created = actions.CreateEmptyGameObject(false, parent);
                if (created == nullptr)
                    break;
                if (created->AddComponent(componentType) == nullptr)
                {
                    const bool cleaned = DestroySubtreeImmediately(*scene, *created);
                    return UndoStartResult::Failed(
                        "The component could not be added to the created GameObject.",
                        !cleaned);
                }
                created->SetName(componentType.GetName());
                actions.SelectGameObject(*created);
                break;
            }
            case SubtreeCommandKind::Delete:
            case SubtreeCommandKind::Duplicate:
                return UndoStartResult::Failed("The hierarchy creation command has an invalid kind.");
            }
        }

        if (created == nullptr)
            return UndoStartResult::Failed("The hierarchy subtree could not be created.");
        return FinalizeCreatedSubtree(*scene, *created);
    }

    [[nodiscard]] UndoStartResult FinalizeCreatedSubtree(Engine::Scene& scene, Engine::GameObject& created)
    {
        if (created.GetScene() != &scene)
            return UndoStartResult::Failed("The hierarchy subtree could not be created.");
        if (!m_info.scopes.empty() && m_location.siblingIndex != kNoSiblingIndex)
        {
            bool applied = false;
            if (auto* parent = ResolveGameObject(m_location.parent))
            {
                applied = RestoreSiblingIndex(created, *parent, m_location.siblingIndex);
            }
            else if (!m_location.parent.has_value())
            {
                auto roots = CaptureSceneRoots(scene, m_info.scopes.front());
                if (roots)
                {
                    if (auto createdTarget = ObjectUndoTarget::Capture(created, m_info.scopes.front()))
                    {
                        std::erase_if(
                            *roots,
                            [&createdTarget](const ObjectUndoTarget& candidate)
                            {
                                return candidate.HasSameObjectIdentifier(*createdTarget);
                            });
                        const auto insertAt = (std::min)(m_location.siblingIndex, roots->size());
                        roots->insert(
                            roots->begin() + static_cast<std::ptrdiff_t>(insertAt),
                            std::move(*createdTarget));
                        applied = RestoreSceneRootOrder(scene, *roots);
                    }
                }
            }
            if (!applied)
            {
                const bool cleaned = DestroySubtreeImmediately(scene, created);
                return UndoStartResult::Failed(
                    "The created hierarchy subtree could not be placed at its requested sibling index.",
                    !cleaned);
            }
        }
        if (m_info.scopes.empty() || !FinalizeCreationLocation(m_location, created, m_info.scopes.front()))
        {
            const bool cleaned = DestroySubtreeImmediately(scene, created);
            return UndoStartResult::Failed(
                "The created hierarchy subtree could not be placed at its requested location.",
                !cleaned);
        }

        auto snapshot = m_info.scopes.empty() ? std::optional<SubtreeSnapshot>{} : CaptureSubtree(created, m_info.scopes.front());
        if (!snapshot.has_value())
        {
            const bool cleaned = DestroySubtreeImmediately(scene, created);
            return UndoStartResult::Failed(
                "The created hierarchy subtree could not be captured for Undo.",
                !cleaned);
        }

        m_snapshot = std::move(snapshot);
        m_selectionAfter = m_info.scopes.empty() ? UndoSelectionSnapshot{} : SelectionForGameObject(created, m_info.scopes.front());
        MarkOwningSceneDirty(created);
        RestoreSelection(m_selectionAfter);
        return UndoStartResult::Completed();
    }

    struct ImmediateAssetCreation
    {
        Engine::GameObject* created = nullptr;
        bool pendingImport = false;
        std::string message;
    };

    std::string AssetPathForCreation() const
    {
        return m_kind == SubtreeCommandKind::AssetPath
            ? m_resourcePath
            : GetEditorAssetDragPayloadPath(m_payload);
    }

    // Creation that never imports: succeeds only when the artifact is already
    // current, otherwise reports that a background import is needed.
    [[nodiscard]] ImmediateAssetCreation TryCreateAssetImmediately(
        EditorActions& actions,
        Engine::Scene& scene,
        Engine::GameObject* parent)
    {
        ImmediateAssetCreation attempt;
        auto& context = actions.GetContext();
        const std::string assetPath = AssetPathForCreation();

        if (m_kind == SubtreeCommandKind::AssetPath && IsBuiltInResourcePath(assetPath))
        {
            attempt.created = actions.CreateGameObjectFromAsset(assetPath, true, parent, m_placementOverride);
            return attempt;
        }
        const auto sprite = m_kind == SubtreeCommandKind::AssetPath
            ? ResolveSpriteDragPayload(assetPath, context.projectAssetsPath)
            : ResolveSpriteDragPayload(m_payload);
        if (sprite.has_value())
        {
            attempt.created = actions.CreateGameObjectFromAsset(*sprite, true, parent, m_placementOverride);
            return attempt;
        }

        EditorAssetDragDropBridge bridge(context.projectAssetsPath);
        auto result = m_kind == SubtreeCommandKind::AssetPath
            ? bridge.DropModelAssetIntoHierarchy(
                assetPath, scene, {}, &context.prefabInstanceRegistry, parent, &context.importProgressTracker)
            : bridge.DropImportedAssetHandleIntoHierarchy(
                m_payload, scene, {}, &context.prefabInstanceRegistry, parent, &context.importProgressTracker);
        if (result.handled &&
            result.dragDrop.status == DragDropOperationStatus::Committed &&
            result.dragDrop.instance.has_value() &&
            result.dragDrop.instance->instanceRoot != nullptr)
        {
            auto* created = result.dragDrop.instance->instanceRoot;
            if (m_placementOverride.has_value() && created->GetTransform() != nullptr)
                created->GetTransform()->SetWorldPosition(*m_placementOverride);
            if (result.dragDrop.deferredAssetReferenceResolutionRequested)
            {
                PrefabInstanceAssetResolutionOptions options;
                options.hideRootUntilRendererResourcesReady = true;
                options.keepRootRenderingSuppressedOnFailure = true;
                options.rendererDependencyTemplates = result.dragDrop.rendererDependencyTemplates;
                actions.QueuePrefabInstanceAssetResolution(
                    result.dragDrop.instance.has_value() ? &*result.dragDrop.instance : nullptr,
                    result.dragDrop.sharedArtifact != nullptr
                        ? result.dragDrop.sharedArtifact.get()
                        : (result.dragDrop.artifact.has_value() ? &*result.dragDrop.artifact : nullptr),
                    assetPath,
                    {},
                    options);
            }
            attempt.created = created;
            return attempt;
        }

        attempt.pendingImport = result.pendingImport;
        for (const auto& diagnostic : result.dragDrop.diagnostics)
        {
            if (attempt.message.empty())
                attempt.message = diagnostic.message;
            if (diagnostic.code == "dragdrop-asset-import-pending" ||
                diagnostic.code == "dragdrop-asset-artifact-missing" ||
                diagnostic.code == "dragdrop-renderer-dependency-missing")
            {
                attempt.pendingImport = true;
            }
        }
        if (attempt.message.empty())
            attempt.message = "The dragged asset has no committed prefab artifact yet.";
        return attempt;
    }

    [[nodiscard]] UndoStartResult SchedulePendingAssetCreation(
        EditorActions& actions,
        const UndoExecutionContext& context,
        UndoCompletion completion)
    {
        const std::string assetPath = AssetPathForCreation();
        if (assetPath.empty())
            return UndoStartResult::Failed("The dragged asset path is empty.");

        auto assetsPath = std::filesystem::path(actions.GetContext().projectAssetsPath).lexically_normal();
        while (!assetsPath.empty() && !assetsPath.has_filename())
            assetsPath = assetsPath.parent_path();
        const auto roots = MakeProjectEditorAssetRoots(assetsPath.parent_path());

        const uint64_t generation = ++m_pendingAssetState->generation;
        m_pendingAssetState->active = true;
        m_assetCreationPending = true;
        auto* actionsPtr = &actions;
        auto finishOnMainThread = [this, state = m_pendingAssetState, context, generation, completion = std::move(completion)](
            const bool imported, std::string importError) mutable
        {
            CompletePendingAssetCreation(state, context, generation, imported, std::move(importError), std::move(completion));
        };
        const bool scheduled = actions.TrackBackgroundTask(
            [roots, assetPath, actionsPtr, finishOnMainThread]() mutable
            {
                bool imported = false;
                std::string importError;
                try
                {
                    AssetImporterFacade importer(roots);
                    imported = importer.SaveAndReimport(
                        assetPath, actionsPtr->GetContext().importProgressTracker);
                    if (!imported)
                    {
                        for (const auto& diagnostic : importer.GetDiagnostics())
                        {
                            importError = diagnostic.message.empty() ? diagnostic.code : diagnostic.message;
                            break;
                        }
                        if (importError.empty())
                            importError = "The dragged asset could not be imported.";
                    }
                }
                catch (const std::exception& exception)
                {
                    importError = exception.what();
                }
                catch (...)
                {
                    importError = "The dragged asset import failed with an unknown error.";
                }
                actionsPtr->DelayAction(
                    [finishOnMainThread, imported, importError]() mutable
                    {
                        finishOnMainThread(imported, std::move(importError));
                    },
                    1);
            });
        if (!scheduled)
        {
            m_pendingAssetState->active = false;
            m_assetCreationPending = false;
            return UndoStartResult::Failed("The dragged asset import could not be scheduled.");
        }
        return UndoStartResult::Pending();
    }

    void CompletePendingAssetCreation(
        const std::shared_ptr<PendingAssetCreationState>& state,
        const UndoExecutionContext& context,
        const uint64_t generation,
        const bool imported,
        std::string importError,
        UndoCompletion completion)
    {
        const auto fail = [&completion](std::string message, const bool rollbackFailed = false)
        {
            if (completion)
                completion(UndoCompletionResult::Failed(std::move(message), rollbackFailed));
        };
        if (!state->active || state->generation != generation || !context.IsOperationCurrent())
        {
            state->active = false;
            fail("The dragged asset drop was superseded.");
            return;
        }
        auto lease = context.TryAcquireOperationMutation();
        if (!lease)
        {
            state->active = false;
            fail("The dragged asset drop was superseded.");
            return;
        }
        state->active = false;
        m_assetCreationPending = false;
        if (!imported)
        {
            lease.Release();
            fail(importError.empty() ? "The dragged asset could not be imported." : std::move(importError));
            return;
        }
        if (!NLS::Core::ServiceLocator::Contains<EditorActions>())
        {
            lease.Release();
            fail("The EditorActions service is unavailable for hierarchy creation.");
            return;
        }
        auto* scene = ResolveScene(m_location.scene);
        if (scene == nullptr)
        {
            lease.Release();
            fail("The owning Scene no longer exists.");
            return;
        }
        auto* parent = ResolveGameObject(m_location.parent);
        auto& actions = NLS::Core::ServiceLocator::Get<EditorActions>();
        const auto attempt = TryCreateAssetImmediately(actions, *scene, parent);
        if (attempt.created == nullptr)
        {
            lease.Release();
            fail(attempt.pendingImport
                ? "The dragged asset is still importing."
                : (attempt.message.empty() ? "The hierarchy subtree could not be created." : attempt.message));
            return;
        }
        const auto finalized = FinalizeCreatedSubtree(*scene, *attempt.created);
        lease.Release();
        if (finalized.state == UndoStartState::Completed)
        {
            if (completion)
                completion(UndoCompletionResult::Succeeded());
        }
        else
        {
            fail(finalized.message, finalized.rollbackFailed);
        }
    }

    UndoCommandInfo m_info;
    SubtreeCommandKind m_kind = SubtreeCommandKind::Delete;
    SubtreeLocation m_location;
    UndoSelectionSnapshot m_selectionBefore;
    UndoSelectionSnapshot m_selectionAfter;
    std::optional<SubtreeSnapshot> m_snapshot;
    std::optional<SubtreeSnapshot> m_duplicateSource;
    std::optional<ObjectUndoTarget> m_duplicateSourceTarget;
    std::optional<Object::Handle> m_previewRoot;
    EditorAssetDragPayload m_payload {};
    std::string m_resourcePath;
    std::optional<Maths::Vector3> m_placementOverride;
    std::optional<Engine::PrimitiveType> m_primitiveType;
    std::string m_componentTypeName;
    std::string m_initialName;
    std::optional<PrefabDocument> m_clipboardDocument;
    std::optional<ClipboardWorldTransform> m_clipboardWorld;
    bool m_keepWorldTransform = false;
    bool m_assetCreationPending = false;
    std::shared_ptr<PendingAssetCreationState> m_pendingAssetState =
        std::make_shared<PendingAssetCreationState>();
};

// One undo step that sets a single GameObject property on a whole target set
// (the Active/Tag/Layer columns act on the selection).
template <typename TValue>
class SetGameObjectsPropertyCommand final : public IEditorUndoCommand
{
public:
    using Getter = std::function<TValue(Engine::GameObject&)>;
    using Setter = std::function<void(Engine::GameObject&, const TValue&)>;

    struct Entry
    {
        ObjectUndoTarget target;
        TValue before;
    };

    SetGameObjectsPropertyCommand(
        UndoCommandInfo info,
        std::vector<Entry> entries,
        TValue after,
        Getter getter,
        Setter setter)
        : m_info(std::move(info))
        , m_entries(std::move(entries))
        , m_after(std::move(after))
        , m_getter(std::move(getter))
        , m_setter(std::move(setter))
    {
    }

    [[nodiscard]] UndoCommandInfo GetInfo() const override { return m_info; }

    [[nodiscard]] UndoValidationResult Validate(
        const UndoDirection direction,
        const UndoExecutionContext&) const override
    {
        for (const auto& entry : m_entries)
        {
            auto* object = entry.target.template ResolveAs<Engine::GameObject>();
            if (object == nullptr)
                return UndoValidationResult::Stale("A GameObject edited in the hierarchy no longer exists.");
            const auto& expected = direction == UndoDirection::Undo ? m_after : entry.before;
            if (!(m_getter(*object) == expected))
                return UndoValidationResult::Conflict("A GameObject changed outside the Undo timeline.");
        }
        return UndoValidationResult::Ready();
    }

    UndoStartResult Apply(const UndoDirection direction, const UndoExecutionContext&, UndoCompletion) override
    {
        NLS_EDITOR_UNDO_REQUIRE_MUTATION_CONTEXT("changing hierarchy object properties");
        for (const auto& entry : m_entries)
        {
            auto* object = entry.target.template ResolveAs<Engine::GameObject>();
            if (object == nullptr)
                return UndoStartResult::Failed("A GameObject edited in the hierarchy no longer exists.");
            m_setter(*object, direction == UndoDirection::Undo ? entry.before : m_after);
            MarkOwningSceneDirty(*object);
        }
        return UndoStartResult::Completed();
    }

    bool TryMergeFrom(const IEditorUndoCommand&) override { return false; }

private:
    UndoCommandInfo m_info;
    std::vector<Entry> m_entries;
    TValue m_after;
    Getter m_getter;
    Setter m_setter;
};

[[nodiscard]] ::NLS::Scripting::ScriptComponent* FindScriptComponent(
    Engine::GameObject& gameObject,
    const std::optional<ObjectUndoTarget>& componentTarget)
{
    if (!componentTarget.has_value())
        return nullptr;

    auto* component = componentTarget->ResolveAs<::NLS::Scripting::ScriptComponent>();
    return component != nullptr && component->gameobject() == &gameObject
        ? component
        : nullptr;
}

[[nodiscard]] bool IsSameScriptAsset(
    const ::NLS::Scripting::ScriptAsset& left,
    const ::NLS::Scripting::ScriptAsset& right)
{
    return left.assetId == right.assetId && left.language == right.language &&
        left.sourcePath == right.sourcePath && left.sourceText == right.sourceText &&
        left.scriptType == right.scriptType && left.contentHash == right.contentHash &&
        left.isComponent == right.isComponent;
}

class AddScriptComponentCommand final : public IEditorUndoCommand
{
public:
    AddScriptComponentCommand(
        UndoCommandInfo info,
        ObjectUndoTarget owner,
        ::NLS::Scripting::ScriptAsset asset)
        : m_info(std::move(info))
        , m_owner(std::move(owner))
        , m_asset(std::move(asset))
    {
    }

    [[nodiscard]] UndoCommandInfo GetInfo() const override
    {
        return m_info;
    }

    [[nodiscard]] UndoValidationResult Validate(
        const UndoDirection direction,
        const UndoExecutionContext&) const override
    {
        auto* owner = ResolveGameObject(m_owner);
        if (owner == nullptr)
            return UndoValidationResult::Stale("The ScriptComponent owner no longer exists.");
        if (direction == UndoDirection::Undo)
        {
            auto* component = FindScriptComponent(*owner, m_component);
            if (component == nullptr)
                return UndoValidationResult::Stale("The ScriptComponent no longer exists.");
            return IsSameScriptAsset(component->GetScriptAsset(), m_asset)
                ? UndoValidationResult::Ready()
                : UndoValidationResult::Conflict("The ScriptComponent changed outside the Undo timeline.");
        }
        if (m_component.has_value() && m_component->Resolve() != nullptr)
            return UndoValidationResult::Conflict("The ScriptComponent identifier is already occupied.");
        return UndoValidationResult::Ready();
    }

    UndoStartResult Apply(
        const UndoDirection direction,
        const UndoExecutionContext&,
        UndoCompletion) override
    {
        NLS_EDITOR_UNDO_REQUIRE_MUTATION_CONTEXT("adding or removing a ScriptComponent");
        auto* owner = ResolveGameObject(m_owner);
        if (owner == nullptr)
            return UndoStartResult::Failed("The ScriptComponent owner no longer exists.");

        if (direction == UndoDirection::Undo)
        {
            auto* component = FindScriptComponent(*owner, m_component);
            if (component == nullptr || !owner->RemoveComponent(component))
                return UndoStartResult::Failed("The ScriptComponent could not be removed.");
            MarkOwningSceneDirty(*owner);
            return UndoStartResult::Completed();
        }

        auto& persistentManager = Engine::PersistentManager::Instance();
        const bool restoringStableComponent = m_component.has_value();
        if (restoringStableComponent &&
            !persistentManager.ReserveObjectIdentifier(m_component->GetObjectIdentifier()))
        {
            return UndoStartResult::Failed("The ScriptComponent identifier is already occupied.");
        }
        auto* component = owner->AddComponent<::NLS::Scripting::ScriptComponent>();
        if (component == nullptr)
        {
            if (restoringStableComponent)
                persistentManager.ReleaseReservedObjectIdentifier(m_component->GetObjectIdentifier());
            return UndoStartResult::Failed("The ScriptComponent could not be created.");
        }
        if (!m_component.has_value())
        {
            if (m_info.scopes.empty())
            {
                const bool removed = owner->RemoveComponent(component);
                return UndoStartResult::Failed("The ScriptComponent command has no stable Undo scope.", !removed);
            }
            m_component = ObjectUndoTarget::Capture(*component, m_info.scopes.front());
            if (!m_component.has_value())
            {
                const bool removed = owner->RemoveComponent(component);
                return UndoStartResult::Failed("The ScriptComponent could not capture a stable object identifier.", !removed);
            }
        }
        else
        {
            if (persistentManager.BindObjectIdentifier(
                    *component,
                    m_component->GetObjectIdentifier()) == InstanceID_None ||
                !m_component->Matches(*component))
            {
                const bool removed = owner->RemoveComponent(component);
                persistentManager.ReleaseReservedObjectIdentifier(m_component->GetObjectIdentifier());
                return UndoStartResult::Failed("The ScriptComponent could not reclaim its stable object identifier.", !removed);
            }
        }
        component->SetScriptAsset(m_asset);
        MarkOwningSceneDirty(*owner);
        return UndoStartResult::Completed();
    }

    bool TryMergeFrom(const IEditorUndoCommand&) override
    {
        return false;
    }

private:
    UndoCommandInfo m_info;
    ObjectUndoTarget m_owner;
    std::optional<ObjectUndoTarget> m_component;
    ::NLS::Scripting::ScriptAsset m_asset;
};

class RenameGameObjectCommand final : public IEditorUndoCommand
{
public:
    RenameGameObjectCommand(
        UndoCommandInfo info,
        ObjectUndoTarget gameObject,
        std::string before,
        std::string after)
        : m_info(std::move(info))
        , m_gameObject(std::move(gameObject))
        , m_before(std::move(before))
        , m_after(std::move(after))
    {
    }

    [[nodiscard]] UndoCommandInfo GetInfo() const override
    {
        return m_info;
    }

    [[nodiscard]] UndoValidationResult Validate(
        const UndoDirection direction,
        const UndoExecutionContext&) const override
    {
        auto* gameObject = ResolveGameObject(m_gameObject);
        if (gameObject == nullptr)
            return UndoValidationResult::Stale("The renamed GameObject no longer exists.");

        const auto& expectedName = direction == UndoDirection::Undo ? m_after : m_before;
        return gameObject->GetName() == expectedName
            ? UndoValidationResult::Ready()
            : UndoValidationResult::Conflict("The GameObject name changed outside the Undo timeline.");
    }

    UndoStartResult Apply(
        const UndoDirection direction,
        const UndoExecutionContext&,
        UndoCompletion) override
    {
        NLS_EDITOR_UNDO_REQUIRE_MUTATION_CONTEXT("renaming a GameObject");
        auto* gameObject = ResolveGameObject(m_gameObject);
        if (gameObject == nullptr)
            return UndoStartResult::Failed("The renamed GameObject no longer exists.");

        gameObject->SetName(direction == UndoDirection::Undo ? m_before : m_after);
        MarkOwningSceneDirty(*gameObject);
        return UndoStartResult::Completed();
    }

    bool TryMergeFrom(const IEditorUndoCommand& newer) override
    {
        const auto* rename = dynamic_cast<const RenameGameObjectCommand*>(&newer);
        if (rename == nullptr || !rename->m_gameObject.HasSameObjectIdentifier(m_gameObject) ||
            m_after != rename->m_before)
            return false;

        m_after = rename->m_after;
        return true;
    }

private:
    UndoCommandInfo m_info;
    ObjectUndoTarget m_gameObject;
    std::string m_before;
    std::string m_after;
};

class ReparentGameObjectCommand final : public IEditorUndoCommand
{
public:
    ReparentGameObjectCommand(
        UndoCommandInfo info,
        ObjectUndoTarget child,
        std::optional<ObjectUndoTarget> oldParent,
        const size_t oldSiblingIndex,
        std::optional<ObjectUndoTarget> newParent,
        const size_t newSiblingIndex,
        std::vector<ObjectUndoTarget> beforeOldParentChildren,
        std::vector<ObjectUndoTarget> afterOldParentChildren,
        std::vector<ObjectUndoTarget> beforeNewParentChildren,
        std::vector<ObjectUndoTarget> afterNewParentChildren)
        : m_info(std::move(info))
        , m_child(std::move(child))
        , m_oldParent(std::move(oldParent))
        , m_oldSiblingIndex(oldSiblingIndex)
        , m_newParent(std::move(newParent))
        , m_newSiblingIndex(newSiblingIndex)
        , m_beforeOldParentChildren(std::move(beforeOldParentChildren))
        , m_afterOldParentChildren(std::move(afterOldParentChildren))
        , m_beforeNewParentChildren(std::move(beforeNewParentChildren))
        , m_afterNewParentChildren(std::move(afterNewParentChildren))
    {
    }

    [[nodiscard]] UndoCommandInfo GetInfo() const override
    {
        return m_info;
    }

    [[nodiscard]] UndoValidationResult Validate(
        const UndoDirection direction,
        const UndoExecutionContext&) const override
    {
        if (direction == UndoDirection::Undo)
        {
            return ValidateHierarchyState(
                m_child,
                m_newParent,
                m_newSiblingIndex,
                m_oldParent,
                m_afterOldParentChildren,
                m_afterNewParentChildren,
                m_oldParent,
                m_newParent);
        }

        return ValidateHierarchyState(
            m_child,
            m_oldParent,
            m_oldSiblingIndex,
            m_newParent,
            m_beforeOldParentChildren,
            m_beforeNewParentChildren,
            m_oldParent,
            m_newParent);
    }

    UndoStartResult Apply(
        const UndoDirection direction,
        const UndoExecutionContext&,
        UndoCompletion) override
    {
        if (direction == UndoDirection::Undo)
            return ApplyHierarchyState(m_child, m_oldParent, m_oldSiblingIndex);
        return ApplyHierarchyState(m_child, m_newParent, m_newSiblingIndex);
    }

    bool TryMergeFrom(const IEditorUndoCommand&) override
    {
        // Reparenting is structural and must never time-merge.
        return false;
    }

private:
    UndoCommandInfo m_info;
    ObjectUndoTarget m_child;
    std::optional<ObjectUndoTarget> m_oldParent;
    size_t m_oldSiblingIndex = kNoSiblingIndex;
    std::optional<ObjectUndoTarget> m_newParent;
    size_t m_newSiblingIndex = kNoSiblingIndex;
    std::vector<ObjectUndoTarget> m_beforeOldParentChildren;
    std::vector<ObjectUndoTarget> m_afterOldParentChildren;
    std::vector<ObjectUndoTarget> m_beforeNewParentChildren;
    std::vector<ObjectUndoTarget> m_afterNewParentChildren;
};

enum class ForestOperation { Delete, Duplicate, Reparent };

struct ForestParentState
{
    ObjectUndoTarget parent;
    std::vector<ObjectUndoTarget> children;
};
struct ForestTransform
{
    Maths::Vector3 position, scale;
    Maths::Quaternion rotation;
};
struct WorldTransform
{
    Maths::Vector3 position, scale;
    Maths::Quaternion rotation;
};
WorldTransform ReadWorldTransform(const Engine::GameObject& object)
{
    const auto& transform = *object.GetTransform();
    return {transform.GetWorldPosition(), transform.GetWorldScale(), transform.GetWorldRotation()};
}
void WriteWorldTransform(Engine::GameObject& object, const WorldTransform& value)
{
    auto& transform = *object.GetTransform();
    transform.SetWorldPosition(value.position);
    transform.SetWorldRotation(value.rotation);
    transform.SetWorldScale(value.scale);
}
ForestTransform ReadForestTransform(const Engine::GameObject& object)
{
    const auto& transform = *object.GetTransform();
    return {transform.GetLocalPosition(), transform.GetLocalScale(), transform.GetLocalRotation()};
}
void WriteForestTransform(Engine::GameObject& object, const ForestTransform& value)
{
    auto& transform = *object.GetTransform();
    transform.SetLocalPosition(value.position); transform.SetLocalRotation(value.rotation); transform.SetLocalScale(value.scale);
}
struct ForestEntry
{
    ObjectUndoTarget source;
    SubtreeSnapshot snapshot;
    SubtreeLocation location;
    std::optional<ObjectUndoTarget> oldParent;
    size_t oldIndex = kNoSiblingIndex, newIndex = kNoSiblingIndex;
    ForestTransform before, after;
};

[[nodiscard]] std::optional<std::vector<ObjectUndoTarget>> CaptureSceneRoots(
    const Scene& scene, const UndoScopeId& scope)
{
    std::vector<ObjectUndoTarget> roots;
    for (auto* object : scene.GetGameObjects())
    {
        if (!object || object->HasParent() || object->IsEditorTransient()) continue;
        auto target = ObjectUndoTarget::Capture(*object, scope);
        if (!target) return std::nullopt;
        roots.push_back(std::move(*target));
    }
    return roots;
}

[[nodiscard]] bool SceneRootsMatch(const Scene& scene, const std::vector<ObjectUndoTarget>& expected)
{
    size_t index = 0;
    for (auto* object : scene.GetGameObjects())
    {
        if (!object || object->HasParent() || object->IsEditorTransient()) continue;
        if (index >= expected.size() || expected[index++].ResolveAs<Engine::GameObject>() != object) return false;
    }
    return index == expected.size();
}

[[nodiscard]] bool RestoreSceneRootOrder(Scene& scene, const std::vector<ObjectUndoTarget>& expected)
{
    std::vector<Engine::GameObject*> ordered;
    std::unordered_set<Engine::GameObject*> members;
    ordered.reserve(expected.size());
    for (const auto& target : expected)
    {
        auto* object = target.ResolveAs<Engine::GameObject>();
        if (!object || object->GetScene() != &scene || object->HasParent() || object->IsEditorTransient() ||
            !members.insert(object).second) return false;
        ordered.push_back(object);
    }
    size_t count = 0;
    for (auto* object : scene.GetGameObjects())
    {
        if (!object || object->HasParent() || object->IsEditorTransient()) continue;
        if (!members.contains(object)) return false;
        ++count;
    }
    if (count != ordered.size()) return false;
    size_t index = 0;
    for (auto& object : scene.GetGameObjects())
        if (object && !object->HasParent() && !object->IsEditorTransient()) object = ordered[index++];
    return true;
}

[[nodiscard]] bool RestoreChildOrder(Engine::GameObject& parent, const std::vector<ObjectUndoTarget>& order)
{
    auto& children = parent.GetChildren();
    if (children.size() != order.size())
        return false;
    std::unordered_set<Engine::GameObject*> remaining(children.begin(), children.end());
    std::vector<Engine::GameObject*> sorted;
    sorted.reserve(order.size());
    for (const auto& target : order)
    {
        auto* child = ResolveGameObject(target);
        if (!child || child->GetParent() != &parent || remaining.erase(child) == 0u)
            return false;
        sorted.push_back(child);
    }
    children = std::move(sorted);
    return true;
}

// A forest is one command. Parent child lists are validated at the operation
// boundary, rather than comparing each sibling's intermediate state with the
// final state (which makes ordinary composite subtree commands conflict).
class ForestUndoCommand final : public IEditorUndoCommand
{
public:
    ForestUndoCommand(UndoCommandInfo info, ForestOperation operation, ObjectUndoTarget scene,
        std::vector<ForestEntry> entries, std::optional<ObjectUndoTarget> parent,
        std::vector<ForestParentState> parents, std::vector<ObjectUndoTarget> roots, UndoSelectionSnapshot selection,
        std::optional<std::vector<ObjectUndoTarget>> dropOrder)
        : m_info(std::move(info)), m_operation(operation), m_scene(std::move(scene)),
          m_entries(std::move(entries)), m_parent(std::move(parent)),
          m_beforeParents(std::move(parents)), m_beforeRoots(std::move(roots)), m_beforeSelection(std::move(selection)),
          m_dropOrder(std::move(dropOrder)) {}
    UndoCommandInfo GetInfo() const override { return m_info; }
    bool TryMergeFrom(const IEditorUndoCommand&) override { return false; }
    UndoValidationResult Validate(UndoDirection direction, const UndoExecutionContext&) const override
    {
        auto* scene = ResolveScene(m_scene);
        if (!scene) return UndoValidationResult::Stale("The selected objects' Scene no longer exists.");
        if (m_parent && !ResolveGameObject(m_parent)) return UndoValidationResult::Stale("The destination parent no longer exists.");
        const auto& roots = m_initialized && direction == UndoDirection::Undo ? m_afterRoots : m_beforeRoots;
        if (!SceneRootsMatch(*scene, roots)) return UndoValidationResult::Conflict("The Scene root order changed outside the Undo timeline.");
        const auto& parents = m_initialized && direction == UndoDirection::Undo ? m_afterParents : m_beforeParents;
        for (const auto& parent : parents)
        {
            const auto result = ValidateChildrenSnapshot(parent.parent, parent.children);
            if (result.state != UndoValidationState::Ready) return result;
        }
        for (const auto& entry : m_entries)
        {
            const bool present = !m_initialized || m_operation == ForestOperation::Reparent ||
                (m_operation == ForestOperation::Delete ? direction == UndoDirection::Redo : direction == UndoDirection::Undo);
            const auto& target = !m_initialized || m_operation == ForestOperation::Reparent ? entry.source : entry.snapshot.root;
            auto* object = ResolveGameObject(target);
            if (present && (!object || object->GetScene() != scene)) return UndoValidationResult::Stale("A selected hierarchy subtree no longer exists.");
            if (present)
            {
                const auto& expectedParent = !m_initialized ? entry.oldParent : m_operation == ForestOperation::Reparent
                    ? (direction == UndoDirection::Undo ? m_parent : entry.oldParent) : entry.location.parent;
                if (object->GetParent() != ResolveGameObject(expectedParent))
                    return UndoValidationResult::Conflict("A selected hierarchy root moved outside the Undo timeline.");
                if (m_operation != ForestOperation::Reparent)
                    for (const auto& [id, member] : entry.snapshot.objectTargets)
                        if (!member.Resolve()) return UndoValidationResult::Stale("A selected subtree object no longer exists.");
            }
            if (!present)
                for (const auto& [id, member] : entry.snapshot.objectTargets)
                    if (member.Resolve()) return UndoValidationResult::Conflict("A restored hierarchy identifier is already in use.");
        }
        return UndoValidationResult::Ready();
    }
    UndoStartResult Apply(UndoDirection direction, const UndoExecutionContext&, UndoCompletion) override
    {
        EditorSelectionUpdate selectionUpdate;
        const bool initial = !m_initialized;
        std::vector<size_t> applied;
        UndoStartResult failure = UndoStartResult::Completed();
        for (size_t step = 0; step < m_entries.size(); ++step)
        {
            const size_t index = direction == UndoDirection::Redo ? step : m_entries.size() - 1 - step;
            auto result = ApplyEntry(m_entries[index], direction, initial);
            if (result.state != UndoStartState::Completed) { failure = result; break; }
            applied.push_back(index);
        }
        if (initial && m_dropOrder && failure.state == UndoStartState::Completed)
        {
            auto* scene = ResolveScene(m_scene);
            auto* parent = ResolveGameObject(m_parent);
            const bool ordered = parent ? RestoreChildOrder(*parent, *m_dropOrder)
                : !m_parent && scene && RestoreSceneRootOrder(*scene, *m_dropOrder);
            if (!ordered)
                failure = UndoStartResult::Failed("The destination order could not be applied.");
        }
        if (failure.state != UndoStartState::Completed)
        {
            bool rollbackFailed = failure.rollbackFailed;
            const auto reverse = direction == UndoDirection::Redo ? UndoDirection::Undo : UndoDirection::Redo;
            for (auto it = applied.rbegin(); it != applied.rend(); ++it)
                rollbackFailed |= ApplyEntry(m_entries[*it], reverse, false).state != UndoStartState::Completed;
            rollbackFailed |= !RestoreOrders(reverse);
            ++g_hierarchyOrderRevision;
            RestoreSelection(direction == UndoDirection::Redo ? m_beforeSelection : m_afterSelection);
            return UndoStartResult::Failed(failure.message, rollbackFailed);
        }
        if (initial)
        {
            m_afterParents = m_beforeParents;
            auto* scene = ResolveScene(m_scene);
            auto roots = scene ? CaptureSceneRoots(*scene, m_info.scopes.front()) : std::nullopt;
            bool captured = roots.has_value();
            if (roots) m_afterRoots = std::move(*roots);
            for (auto& parent : m_afterParents)
                if (auto* object = ResolveGameObject(parent.parent))
                {
                    if (auto children = SnapshotChildren(object, m_info.scopes.front())) parent.children = std::move(*children);
                    else captured = false;
                }
                else captured = false;
            if (!captured)
            {
                bool rollbackFailed = false;
                for (auto it = applied.rbegin(); it != applied.rend(); ++it)
                    rollbackFailed |= ApplyEntry(m_entries[*it], UndoDirection::Undo, false).state != UndoStartState::Completed;
                rollbackFailed |= !RestoreOrders(UndoDirection::Undo);
                ++g_hierarchyOrderRevision;
                RestoreSelection(m_beforeSelection);
                return UndoStartResult::Failed("The resulting hierarchy could not be captured for Undo.", rollbackFailed);
            }
            if (m_operation == ForestOperation::Duplicate) SelectDuplicates();
            else RestoreSelection(m_beforeSelection);
            m_afterSelection = CaptureSelection(m_info.scopes.front());
            m_initialized = true;
            m_info.estimatedBytes = sizeof(*this);
            for (const auto& entry : m_entries) m_info.estimatedBytes += EstimateSnapshotBytes(entry.snapshot);
        }
        else
        {
            if (!RestoreOrders(direction))
            {
                bool rollbackFailed = false;
                const auto reverse = direction == UndoDirection::Redo ? UndoDirection::Undo : UndoDirection::Redo;
                for (auto it = applied.rbegin(); it != applied.rend(); ++it)
                    rollbackFailed |= ApplyEntry(m_entries[*it], reverse, false).state != UndoStartState::Completed;
                rollbackFailed |= !RestoreOrders(reverse);
                ++g_hierarchyOrderRevision;
                RestoreSelection(direction == UndoDirection::Redo ? m_beforeSelection : m_afterSelection);
                return UndoStartResult::Failed("The hierarchy order could not be restored.", rollbackFailed);
            }
            RestoreSelection(direction == UndoDirection::Undo ? m_beforeSelection : m_afterSelection);
        }
        ++g_hierarchyOrderRevision;
        return UndoStartResult::Completed();
    }
private:
    [[nodiscard]] bool RestoreOrders(UndoDirection direction) const
    {
        auto* scene = ResolveScene(m_scene);
        const bool undo = direction == UndoDirection::Undo;
        bool restored = scene && RestoreSceneRootOrder(*scene, undo ? m_beforeRoots : m_afterRoots);
        if (m_dropOrder)
        {
            for (const auto& state : undo ? m_beforeParents : m_afterParents)
            {
                auto* parent = ResolveGameObject(state.parent);
                restored &= parent && RestoreChildOrder(*parent, state.children);
            }
        }
        return restored;
    }

    UndoStartResult ApplyEntry(ForestEntry& entry, UndoDirection direction, bool initial)
    {
        auto* scene = ResolveScene(m_scene);
        if (!scene) return UndoStartResult::Failed("The owning Scene no longer exists.");
        if (m_operation == ForestOperation::Reparent)
        {
            auto* object = ResolveGameObject(entry.source);
            if (!object || !object->GetTransform()) return UndoStartResult::Failed("The transform no longer exists.");
            const auto& destination = direction == UndoDirection::Undo ? entry.oldParent : m_parent;
            if (m_dropOrder && object->GetParent() == ResolveGameObject(destination))
            {
                // An order-only move keeps the parent and transform throughout the command.
                if (initial)
                    entry.after = entry.before;
                MarkOwningSceneDirty(*object);
                return UndoStartResult::Completed();
            }
            if (initial)
            {
                auto* oldParent = object->GetParent();
                entry.oldIndex = oldParent ? FindSiblingIndex(*object, oldParent).value_or(kNoSiblingIndex) : kNoSiblingIndex;
                auto* parent = ResolveGameObject(m_parent);
                entry.newIndex = parent ? parent->GetChildren().size() : kNoSiblingIndex;
                const auto position = object->GetTransform()->GetWorldPosition();
                const auto rotation = object->GetTransform()->GetWorldRotation();
                const auto scale = object->GetTransform()->GetWorldScale();
                auto result = ApplyHierarchyState(entry.source, m_parent, entry.newIndex);
                if (result.state != UndoStartState::Completed) return result;
                object->GetTransform()->SetWorldPosition(position); object->GetTransform()->SetWorldRotation(rotation);
                object->GetTransform()->SetWorldScale(scale);
                entry.after = ReadForestTransform(*object);
                return UndoStartResult::Completed();
            }
            auto result = ApplyHierarchyState(entry.source, direction == UndoDirection::Undo ? entry.oldParent : m_parent,
                direction == UndoDirection::Undo ? entry.oldIndex : entry.newIndex);
            if (result.state == UndoStartState::Completed)
                WriteForestTransform(*object, direction == UndoDirection::Undo ? entry.before : entry.after);
            return result;
        }
        const bool remove = m_operation == ForestOperation::Delete ? direction == UndoDirection::Redo : direction == UndoDirection::Undo;
        if (remove)
        {
            auto* root = ResolveGameObject(entry.snapshot.root);
            if (!root) return UndoStartResult::Failed("The selected subtree no longer exists.");
            if (initial)
            {
                auto location = CaptureDeletionLocation(*root, m_info.scopes.front());
                if (!location) return UndoStartResult::Failed("The subtree location could not be captured.");
                entry.location = std::move(*location);
            }
            MarkOwningSceneDirty(*root);
            return DestroySubtreeImmediately(*scene, *root) ? UndoStartResult::Completed() : UndoStartResult::Failed("The selected subtree could not be deleted.");
        }
        if (initial)
        {
            auto* source = ResolveGameObject(entry.source);
            if (!source) return UndoStartResult::Failed("The duplicate source no longer exists.");
            auto location = CaptureCreationLocation(*scene, source->GetParent(), m_info.scopes.front());
            if (!location) return UndoStartResult::Failed("The duplicate location could not be captured.");
            entry.location = std::move(*location);
            auto* copy = InstantiateSubtreeWithoutStableIds(entry.snapshot.prefab, *scene, entry.location);
            if (!copy) return UndoStartResult::Failed("The selected subtree could not be duplicated.");
            copy->SetName(MakeDuplicateName(*source, *scene, source->GetParent()));
            auto snapshot = CaptureSubtree(*copy, m_info.scopes.front());
            if (!snapshot || !FinalizeCreationLocation(entry.location, *copy, m_info.scopes.front()))
            {
                const bool cleaned = DestroySubtreeImmediately(*scene, *copy);
                return UndoStartResult::Failed("The duplicate could not be captured for Undo.", !cleaned);
            }
            entry.snapshot = std::move(*snapshot);
            MarkOwningSceneDirty(*copy);
            return UndoStartResult::Completed();
        }
        const auto restored = RestoreSubtree(entry.snapshot, entry.location);
        return restored.root ? UndoStartResult::Completed() : UndoStartResult::Failed(restored.message, restored.rollbackFailed);
    }
    void SelectDuplicates()
    {
        auto selected = m_beforeSelection;
        for (auto& target : selected.targets)
        {
            auto* object = target.object ? target.object->ResolveAs<Engine::GameObject>() : nullptr;
            if (!object) continue;
            for (const auto& entry : m_entries)
            {
                auto* source = ResolveGameObject(entry.source);
                std::vector<size_t> path;
                auto* cursor = object;
                while (cursor && cursor != source)
                {
                    auto* parent = cursor->GetParent();
                    if (!parent) break;
                    path.push_back(FindSiblingIndex(*cursor, parent).value_or(kNoSiblingIndex));
                    cursor = parent;
                }
                if (cursor != source) continue;
                auto* copy = ResolveGameObject(entry.snapshot.root);
                for (auto it = path.rbegin(); copy && it != path.rend(); ++it)
                    copy = *it < copy->GetChildren().size() ? copy->GetChildren()[*it] : nullptr;
                if (copy) target.object = ObjectUndoTarget::Capture(*copy, m_info.scopes.front());
                break;
            }
        }
        RestoreSelection(selected);
    }
    UndoCommandInfo m_info;
    ForestOperation m_operation;
    ObjectUndoTarget m_scene;
    std::vector<ForestEntry> m_entries;
    std::optional<ObjectUndoTarget> m_parent;
    std::vector<ForestParentState> m_beforeParents, m_afterParents;
    std::vector<ObjectUndoTarget> m_beforeRoots, m_afterRoots;
    UndoSelectionSnapshot m_beforeSelection, m_afterSelection;
    std::optional<std::vector<ObjectUndoTarget>> m_dropOrder;
    bool m_initialized = false;
};

struct CrossSceneMoveEntry
{
    ObjectUndoTarget object;
    std::optional<ObjectUndoTarget> sourceParent;
    size_t sourceSiblingIndex = kNoSiblingIndex;
    WorldTransform world;
};

[[nodiscard]] std::optional<std::vector<ForestParentState>> CaptureParentStates(
    const std::vector<Engine::GameObject*>& objects, const UndoScopeId& scope)
{
    std::vector<ForestParentState> states;
    std::unordered_set<Engine::GameObject*> captured;
    for (auto* object : objects)
    {
        auto* parent = object ? object->GetParent() : nullptr;
        if (!parent || !captured.insert(parent).second)
            continue;
        auto target = ObjectUndoTarget::Capture(*parent, scope);
        auto children = SnapshotChildren(parent, scope);
        if (!target || !children)
            return std::nullopt;
        states.push_back({std::move(*target), std::move(*children)});
    }
    return states;
}

[[nodiscard]] bool RefreshParentStates(
    const std::vector<ForestParentState>& before,
    const UndoScopeId& scope,
    std::vector<ForestParentState>& after)
{
    after = before;
    for (auto& state : after)
    {
        auto* parent = ResolveGameObject(state.parent);
        auto children = parent ? SnapshotChildren(parent, scope) : std::nullopt;
        if (!children)
            return false;
        state.children = std::move(*children);
    }
    return true;
}

[[nodiscard]] bool ValidateParentStates(const std::vector<ForestParentState>& states)
{
    for (const auto& state : states)
    {
        const auto validation = ValidateChildrenSnapshot(state.parent, state.children);
        if (validation.state != UndoValidationState::Ready)
            return false;
    }
    return true;
}

[[nodiscard]] bool RestoreParentStates(const std::vector<ForestParentState>& states)
{
    bool restored = true;
    for (const auto& state : states)
    {
        auto* parent = ResolveGameObject(state.parent);
        restored &= parent && RestoreChildOrder(*parent, state.children);
    }
    return restored;
}

void MarkSceneDirtyForUndo(Engine::Scene& scene)
{
    if (NLS::Core::ServiceLocator::Contains<Context>() &&
        NLS::Core::ServiceLocator::Get<Context>().sceneManager.IsLoadedScene(scene))
        NLS::Core::ServiceLocator::Get<Context>().sceneManager.MarkSceneDirty(scene);
    else
        scene.MarkRenderContentChanged();
}

class CrossSceneMoveUndoCommand final : public IEditorUndoCommand
{
public:
    CrossSceneMoveUndoCommand(
        UndoCommandInfo info,
        ObjectUndoTarget sourceScene,
        ObjectUndoTarget destinationScene,
        UndoScopeId sourceScope,
        UndoScopeId destinationScope,
        std::vector<CrossSceneMoveEntry> entries,
        std::optional<ObjectUndoTarget> destinationParent,
        std::vector<ObjectUndoTarget> beforeSourceRoots,
        std::vector<ObjectUndoTarget> beforeDestinationRoots,
        std::vector<ForestParentState> beforeSourceParents,
        std::optional<ForestParentState> beforeDestinationParent,
        std::vector<ObjectUndoTarget> destinationOrderAfter,
        UndoSelectionSnapshot beforeSelection)
        : m_info(std::move(info)),
          m_sourceScene(std::move(sourceScene)),
          m_destinationScene(std::move(destinationScene)),
          m_sourceScope(std::move(sourceScope)),
          m_destinationScope(std::move(destinationScope)),
          m_entries(std::move(entries)),
          m_destinationParent(std::move(destinationParent)),
          m_beforeSourceRoots(std::move(beforeSourceRoots)),
          m_beforeDestinationRoots(std::move(beforeDestinationRoots)),
          m_beforeSourceParents(std::move(beforeSourceParents)),
          m_beforeDestinationParent(std::move(beforeDestinationParent)),
          m_destinationOrderAfter(std::move(destinationOrderAfter)),
          m_beforeSelection(std::move(beforeSelection))
    {
    }

    UndoCommandInfo GetInfo() const override { return m_info; }
    bool TryMergeFrom(const IEditorUndoCommand&) override { return false; }

    UndoValidationResult Validate(const UndoDirection direction, const UndoExecutionContext&) const override
    {
        auto* source = ResolveScene(m_sourceScene);
        auto* destination = ResolveScene(m_destinationScene);
        if (!source || !destination)
            return UndoValidationResult::Stale("A Scene involved in the hierarchy move no longer exists.");
        const bool expectAfter = m_initialized && direction == UndoDirection::Undo;
        if (!SceneRootsMatch(*source, expectAfter ? m_afterSourceRoots : m_beforeSourceRoots) ||
            !SceneRootsMatch(*destination, expectAfter ? m_afterDestinationRoots : m_beforeDestinationRoots))
            return UndoValidationResult::Conflict("A Scene root order changed outside the Undo timeline.");

        const auto& sourceParents = expectAfter ? m_afterSourceParents : m_beforeSourceParents;
        if (!ValidateParentStates(sourceParents))
            return UndoValidationResult::Conflict("A source hierarchy child list changed outside the Undo timeline.");
        if (m_destinationParent)
        {
            const auto& destinationParent = expectAfter ? m_afterDestinationParent : m_beforeDestinationParent;
            if (!destinationParent || !ValidateParentStates({*destinationParent}))
                return UndoValidationResult::Conflict("The destination hierarchy child list changed outside the Undo timeline.");
        }

        for (const auto& entry : m_entries)
        {
            auto* object = ResolveGameObject(entry.object);
            if (!object)
                return UndoValidationResult::Stale("A moved GameObject no longer exists.");
            auto* expectedScene = expectAfter ? destination : source;
            const auto& expectedParentTarget = expectAfter ? m_destinationParent : entry.sourceParent;
            if (object->GetScene() != expectedScene || object->GetParent() != ResolveGameObject(expectedParentTarget))
                return UndoValidationResult::Conflict("A moved GameObject changed hierarchy outside the Undo timeline.");
        }
        return UndoValidationResult::Ready();
    }

    UndoStartResult Apply(const UndoDirection direction, const UndoExecutionContext&, UndoCompletion) override
    {
        EditorSelectionUpdate selectionUpdate;
        const auto result = direction == UndoDirection::Undo ? MoveBackward() : MoveForward(!m_initialized);
        if (result.state != UndoStartState::Completed)
            return result;
        ++g_hierarchyOrderRevision;
        return UndoStartResult::Completed();
    }

private:
    [[nodiscard]] bool RestoreDestinationOrder() const
    {
        auto* destination = ResolveScene(m_destinationScene);
        if (!destination)
            return false;
        if (m_destinationParent)
        {
            auto* parent = ResolveGameObject(m_destinationParent);
            return parent && RestoreChildOrder(*parent, m_destinationOrderAfter);
        }
        return RestoreSceneRootOrder(*destination, m_destinationOrderAfter);
    }

    [[nodiscard]] bool RestoreBeforeOrders() const
    {
        auto* source = ResolveScene(m_sourceScene);
        auto* destination = ResolveScene(m_destinationScene);
        if (!source || !destination)
            return false;
        bool restored = RestoreSceneRootOrder(*source, m_beforeSourceRoots) &&
            RestoreSceneRootOrder(*destination, m_beforeDestinationRoots);
        restored &= RestoreParentStates(m_beforeSourceParents);
        if (m_beforeDestinationParent)
            restored &= RestoreParentStates({*m_beforeDestinationParent});
        return restored;
    }

    [[nodiscard]] bool RestoreAfterOrders() const
    {
        auto* source = ResolveScene(m_sourceScene);
        auto* destination = ResolveScene(m_destinationScene);
        if (!source || !destination)
            return false;
        bool restored = RestoreSceneRootOrder(*source, m_afterSourceRoots) &&
            RestoreSceneRootOrder(*destination, m_afterDestinationRoots);
        restored &= RestoreParentStates(m_afterSourceParents);
        if (m_afterDestinationParent)
            restored &= RestoreParentStates({*m_afterDestinationParent});
        return restored;
    }

    bool MoveForwardEntry(const CrossSceneMoveEntry& entry)
    {
        auto* source = ResolveScene(m_sourceScene);
        auto* destination = ResolveScene(m_destinationScene);
        auto* object = ResolveGameObject(entry.object);
        if (!source || !destination || !object || object->GetScene() != source ||
            !source->TransferGameObjectSubtreeTo(*destination, *object))
            return false;
        if (m_destinationParent)
        {
            auto* parent = ResolveGameObject(m_destinationParent);
            if (!parent)
                return false;
            object->SetParent(*parent);
        }
        WriteWorldTransform(*object, entry.world);
        return true;
    }

    bool MoveBackwardEntry(const CrossSceneMoveEntry& entry)
    {
        auto* source = ResolveScene(m_sourceScene);
        auto* destination = ResolveScene(m_destinationScene);
        auto* object = ResolveGameObject(entry.object);
        if (!source || !destination || !object || object->GetScene() != destination ||
            !destination->TransferGameObjectSubtreeTo(*source, *object))
            return false;
        if (entry.sourceParent)
        {
            auto* parent = ResolveGameObject(entry.sourceParent);
            if (!parent)
                return false;
            object->SetParent(*parent);
            if (!RestoreSiblingIndex(*object, *parent, entry.sourceSiblingIndex))
                return false;
        }
        WriteWorldTransform(*object, entry.world);
        return true;
    }

    UndoStartResult RollbackForward(const std::vector<size_t>& moved, std::string message)
    {
        bool rollbackFailed = false;
        for (auto it = moved.rbegin(); it != moved.rend(); ++it)
            rollbackFailed |= !MoveBackwardEntry(m_entries[*it]);
        rollbackFailed |= !RestoreBeforeOrders();
        if (auto* source = ResolveScene(m_sourceScene)) MarkSceneDirtyForUndo(*source);
        if (auto* destination = ResolveScene(m_destinationScene)) MarkSceneDirtyForUndo(*destination);
        RestoreSelection(m_beforeSelection);
        ++g_hierarchyOrderRevision;
        return UndoStartResult::Failed(std::move(message), rollbackFailed);
    }

    UndoStartResult MoveForward(const bool initial)
    {
        std::vector<size_t> moved;
        moved.reserve(m_entries.size());
        for (size_t index = 0u; index < m_entries.size(); ++index)
        {
            if (!MoveForwardEntry(m_entries[index]))
                return RollbackForward(moved, "A GameObject could not move into the destination Scene.");
            moved.push_back(index);
        }
        if (!RestoreDestinationOrder())
            return RollbackForward(moved, "The destination hierarchy order could not be applied.");

        auto* source = ResolveScene(m_sourceScene);
        auto* destination = ResolveScene(m_destinationScene);
        const auto sourceRoots = source ? CaptureSceneRoots(*source, m_sourceScope) : std::nullopt;
        const auto destinationRoots = destination ? CaptureSceneRoots(*destination, m_destinationScope) : std::nullopt;
        if (!sourceRoots || !destinationRoots)
            return RollbackForward(moved, "The resulting Scene roots could not be captured for Undo.");
        if (initial)
        {
            m_afterSourceRoots = *sourceRoots;
            m_afterDestinationRoots = *destinationRoots;
            if (!RefreshParentStates(m_beforeSourceParents, m_sourceScope, m_afterSourceParents))
                return RollbackForward(moved, "The resulting source child order could not be captured.");
            if (m_beforeDestinationParent)
            {
                std::vector<ForestParentState> before{*m_beforeDestinationParent};
                std::vector<ForestParentState> after;
                if (!RefreshParentStates(before, m_destinationScope, after))
                    return RollbackForward(moved, "The resulting destination child order could not be captured.");
                m_afterDestinationParent = std::move(after.front());
            }
            m_afterSelection = CaptureSelection(m_destinationScope);
            m_initialized = true;
        }
        else if (!RestoreAfterOrders())
        {
            return RollbackForward(moved, "The saved destination order could not be restored for Redo.");
        }

        MarkSceneDirtyForUndo(*source);
        MarkSceneDirtyForUndo(*destination);
        RestoreSelection(m_afterSelection);
        return UndoStartResult::Completed();
    }

    UndoStartResult MoveBackward()
    {
        if (!m_initialized)
            return UndoStartResult::Failed("The cross-scene hierarchy move has not been applied.");
        std::vector<size_t> moved;
        moved.reserve(m_entries.size());
        for (size_t reverse = m_entries.size(); reverse > 0u; --reverse)
        {
            const size_t index = reverse - 1u;
            if (!MoveBackwardEntry(m_entries[index]))
            {
                bool rollbackFailed = false;
                for (auto it = moved.rbegin(); it != moved.rend(); ++it)
                    rollbackFailed |= !MoveForwardEntry(m_entries[*it]);
                rollbackFailed |= !RestoreAfterOrders();
                ++g_hierarchyOrderRevision;
                return UndoStartResult::Failed("A GameObject could not return to its source Scene.", rollbackFailed);
            }
            moved.push_back(index);
        }
        if (!RestoreBeforeOrders())
        {
            bool rollbackFailed = false;
            for (auto it = moved.rbegin(); it != moved.rend(); ++it)
                rollbackFailed |= !MoveForwardEntry(m_entries[*it]);
            rollbackFailed |= !RestoreAfterOrders();
            ++g_hierarchyOrderRevision;
            return UndoStartResult::Failed("The source hierarchy order could not be restored.", rollbackFailed);
        }
        if (auto* source = ResolveScene(m_sourceScene)) MarkSceneDirtyForUndo(*source);
        if (auto* destination = ResolveScene(m_destinationScene)) MarkSceneDirtyForUndo(*destination);
        RestoreSelection(m_beforeSelection);
        return UndoStartResult::Completed();
    }

    UndoCommandInfo m_info;
    ObjectUndoTarget m_sourceScene;
    ObjectUndoTarget m_destinationScene;
    UndoScopeId m_sourceScope;
    UndoScopeId m_destinationScope;
    std::vector<CrossSceneMoveEntry> m_entries;
    std::optional<ObjectUndoTarget> m_destinationParent;
    std::vector<ObjectUndoTarget> m_beforeSourceRoots;
    std::vector<ObjectUndoTarget> m_afterSourceRoots;
    std::vector<ObjectUndoTarget> m_beforeDestinationRoots;
    std::vector<ObjectUndoTarget> m_afterDestinationRoots;
    std::vector<ForestParentState> m_beforeSourceParents;
    std::vector<ForestParentState> m_afterSourceParents;
    std::optional<ForestParentState> m_beforeDestinationParent;
    std::optional<ForestParentState> m_afterDestinationParent;
    std::vector<ObjectUndoTarget> m_destinationOrderAfter;
    UndoSelectionSnapshot m_beforeSelection;
    UndoSelectionSnapshot m_afterSelection;
    bool m_initialized = false;
};

[[nodiscard]] UndoCommandInfo BuildInfo(
    std::string label,
    UndoScopeId scope,
    const ObjectUndoTarget& target,
    const std::string_view property = {})
{
    UndoCommandInfo info;
    info.label = std::move(label);
    info.sourceModule = "Hierarchy";
    info.scopes = {std::move(scope)};
    info.affected = {
        target.GetAffectedKey() + (property.empty() ? std::string {} : "/" + std::string(property))};
    return info;
}
} // namespace

uint64_t GetHierarchyOrderRevision() { return g_hierarchyOrderRevision; }

static ExecuteResult ExecuteCrossSceneMove(
    EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects,
    const HierarchyDropLocation& location,
    UndoScopeId sourceScope,
    UndoScopeId destinationScope)
{
    if (!sourceScope.IsValid() || location.destinationScene == nullptr)
        return Failed("The source or destination Scene has no stable Undo scope.");
    auto roots = GetSceneSelectionRoots(objects);
    if (roots.empty())
        return NoChange("No GameObjects are selected.");
    auto* sourceScene = roots.front()->GetScene();
    auto* destinationScene = location.destinationScene;
    if (!sourceScene || sourceScene == destinationScene)
        return Failed("A cross-scene move requires two different loaded Scenes.");
    if (!destinationScope.IsValid())
        destinationScope = ResolveSceneUndoScope(*destinationScene);
    if (!destinationScope.IsValid())
        return Failed("The destination Scene has no stable Undo scope.");
    if (location.parent && location.parent->GetScene() != destinationScene)
        return Failed("The destination parent belongs to a different Scene.");
    for (auto* root : roots)
        if (!root || root->GetScene() != sourceScene || root->IsEditorTransient())
            return Failed("All moved objects must belong to one editable source Scene.");
    if (location.parent)
    {
        const auto scale = location.parent->GetTransform()->GetWorldScale();
        if (std::abs(scale.x) < 1.e-6f || std::abs(scale.y) < 1.e-6f || std::abs(scale.z) < 1.e-6f)
            return Failed("The destination parent has a non-invertible transform.");
    }

    auto sourceSceneTarget = ObjectUndoTarget::Capture(*sourceScene, sourceScope);
    auto destinationSceneTarget = ObjectUndoTarget::Capture(*destinationScene, destinationScope);
    auto sourceRoots = CaptureSceneRoots(*sourceScene, sourceScope);
    auto destinationRoots = CaptureSceneRoots(*destinationScene, destinationScope);
    auto sourceParents = CaptureParentStates(roots, sourceScope);
    if (!sourceSceneTarget || !destinationSceneTarget || !sourceRoots || !destinationRoots || !sourceParents)
        return Failed("Source or destination Scene hierarchy could not be captured for Undo.");

    std::optional<ObjectUndoTarget> destinationParent;
    std::optional<ForestParentState> destinationParentState;
    if (location.parent)
    {
        destinationParent = ObjectUndoTarget::Capture(*location.parent, destinationScope);
        auto children = SnapshotChildren(location.parent, destinationScope);
        if (!destinationParent || !children)
            return Failed("The destination parent order could not be captured for Undo.");
        destinationParentState = ForestParentState{*destinationParent, std::move(*children)};
    }
    auto destinationOrder = location.parent ? SnapshotChildren(location.parent, destinationScope) : destinationRoots;
    if (!destinationOrder)
        return Failed("The destination insertion order could not be captured for Undo.");
    auto insertion = destinationOrder->end();
    if (location.sibling)
    {
        if (location.sibling->GetScene() != destinationScene || location.sibling->GetParent() != location.parent)
            return Failed("The sibling insertion target does not belong to the destination group.");
        insertion = std::find_if(destinationOrder->begin(), destinationOrder->end(), [&](const auto& target) {
            return target.template ResolveAs<Engine::GameObject>() == location.sibling;
        });
        if (insertion == destinationOrder->end())
            return Failed("The sibling insertion target could not be captured.");
        if (location.afterSibling)
            ++insertion;
    }
    const auto insertionIndex = static_cast<size_t>(insertion - destinationOrder->begin());

    std::vector<CrossSceneMoveEntry> entries;
    std::vector<ObjectUndoTarget> movedTargets;
    entries.reserve(roots.size());
    movedTargets.reserve(roots.size());
    UndoCommandInfo info;
    info.label = "Move GameObjects Between Scenes";
    info.sourceModule = "Hierarchy";
    info.scopes = {sourceScope};
    if (destinationScope != sourceScope)
        info.scopes.push_back(destinationScope);
    for (auto* root : roots)
    {
        auto target = ObjectUndoTarget::Capture(*root, sourceScope);
        if (!target)
            return Failed("A moved GameObject could not capture a stable Undo target.");
        std::optional<ObjectUndoTarget> sourceParent;
        size_t sourceSiblingIndex = kNoSiblingIndex;
        if (auto* parent = root->GetParent())
        {
            sourceParent = ObjectUndoTarget::Capture(*parent, sourceScope);
            sourceSiblingIndex = FindSiblingIndex(*root, parent).value_or(kNoSiblingIndex);
            if (!sourceParent || sourceSiblingIndex == kNoSiblingIndex)
                return Failed("The source sibling order could not capture stable Undo targets.");
        }
        info.affected.push_back(target->GetAffectedKey());
        movedTargets.push_back(*target);
        entries.push_back({std::move(*target), std::move(sourceParent), sourceSiblingIndex, ReadWorldTransform(*root)});
    }
    auto destinationOrderAfter = *destinationOrder;
    auto stableInsertion = destinationOrderAfter.begin() + static_cast<std::ptrdiff_t>(insertionIndex);
    destinationOrderAfter.insert(stableInsertion, movedTargets.begin(), movedTargets.end());
    auto selectionBefore = CaptureSelection(sourceScope);
    return undoService.Execute(std::make_unique<CrossSceneMoveUndoCommand>(
        std::move(info), std::move(*sourceSceneTarget), std::move(*destinationSceneTarget),
        std::move(sourceScope), std::move(destinationScope), std::move(entries),
        std::move(destinationParent), std::move(*sourceRoots), std::move(*destinationRoots),
        std::move(*sourceParents), std::move(destinationParentState), std::move(destinationOrderAfter),
        std::move(selectionBefore)));
}

static ExecuteResult ExecuteForest(EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects, Engine::GameObject* newParent,
    UndoScopeId scope, ForestOperation operation, const HierarchyDropLocation* drop = nullptr)
{
    if (!scope.IsValid()) return Failed("The selection has no stable Undo scope.");
    auto roots = GetSceneSelectionRoots(objects);
    if (roots.empty()) return NoChange("No GameObjects are selected.");
    auto* scene = roots.front()->GetScene();
    if (!scene) return Failed("The selected GameObjects are not owned by a Scene.");
    if (operation == ForestOperation::Reparent && drop && drop->destinationScene &&
        drop->destinationScene != scene)
        return ExecuteCrossSceneMove(undoService, objects, *drop, scope,
            ResolveSceneUndoScope(*drop->destinationScene));
    if (newParent && newParent->GetScene() != scene) return Failed("The destination belongs to another Scene.");
    for (auto* root : roots)
    {
        if (root->GetScene() != scene || root->IsEditorTransient()) return Failed("All selected objects must belong to the same working Scene.");
        if (operation == ForestOperation::Reparent && newParent &&
            (newParent == root || newParent->IsDescendantOf(root))) return Failed("A selection cannot be parented to itself or its descendants.");
    }
    if (operation == ForestOperation::Reparent)
    {
        if (newParent)
        {
            const auto scale = newParent->GetTransform()->GetWorldScale();
            if (std::abs(scale.x) < 1.e-6f || std::abs(scale.y) < 1.e-6f || std::abs(scale.z) < 1.e-6f)
                return Failed("The destination parent has a non-invertible transform.");
        }
        if (!drop)
        {
            std::erase_if(roots, [newParent](const auto* object) { return object->GetParent() == newParent; });
            if (roots.empty()) return NoChange("The selected GameObjects already have that parent.");
        }
    }
    auto sceneTarget = ObjectUndoTarget::Capture(*scene, scope);
    auto sceneRoots = CaptureSceneRoots(*scene, scope);
    auto parentTarget = newParent ? ObjectUndoTarget::Capture(*newParent, scope) : std::optional<ObjectUndoTarget>{};
    if (!sceneTarget || !sceneRoots || (newParent && !parentTarget)) return Failed("The selection's Scene or destination could not be captured.");
    std::vector<ForestEntry> entries;
    std::vector<ForestParentState> parents;
    std::unordered_set<Engine::GameObject*> capturedParents;
    const auto captureParent = [&](Engine::GameObject* parent)
    {
        if (!parent || !capturedParents.insert(parent).second) return true;
        auto target = ObjectUndoTarget::Capture(*parent, scope);
        auto children = SnapshotChildren(parent, scope);
        if (!target || !children) return false;
        parents.push_back({std::move(*target), std::move(*children)});
        return true;
    };
    UndoCommandInfo info;
    info.label = operation == ForestOperation::Delete ? "Delete GameObjects" : operation == ForestOperation::Duplicate ? "Duplicate GameObjects" : "Reparent GameObjects";
    info.sourceModule = "Hierarchy"; info.scopes = {scope};
    for (auto* root : roots)
    {
        auto target = ObjectUndoTarget::Capture(*root, scope);
        if (!target || !captureParent(root->GetParent())) return Failed("A selected hierarchy location could not be captured.");
        ForestEntry entry;
        entry.source = *target;
        if (root->GetParent()) entry.oldParent = ObjectUndoTarget::Capture(*root->GetParent(), scope);
        entry.before = ReadForestTransform(*root);
        if (operation != ForestOperation::Reparent)
        {
            auto snapshot = CaptureSubtree(*root, scope);
            if (!snapshot) return Failed("A selected subtree could not be captured for Undo.");
            entry.snapshot = std::move(*snapshot);
            info.estimatedBytes += EstimateSnapshotBytes(entry.snapshot);
        }
        info.affected.push_back(target->GetAffectedKey());
        entries.push_back(std::move(entry));
    }
    if (!captureParent(newParent)) return Failed("The destination hierarchy could not be captured.");

    std::optional<std::vector<ObjectUndoTarget>> dropOrder;
    if (drop)
    {
        const auto destination = newParent ? SnapshotChildren(newParent, scope) : sceneRoots;
        if (!destination)
            return Failed("The destination sibling order could not be captured.");
        const std::unordered_set<const Engine::GameObject*> moved(roots.begin(), roots.end());
        auto sorted = *destination;
        std::erase_if(sorted, [&moved](const auto& target) { return moved.contains(ResolveGameObject(target)); });
        auto insertion = sorted.end();
        if (drop->sibling)
        {
            insertion = std::find_if(sorted.begin(), sorted.end(), [drop](const auto& target) {
                return ResolveGameObject(target) == drop->sibling;
            });
            if (insertion == sorted.end())
                return Failed("The insertion reference is moving or belongs to another hierarchy.");
            if (drop->afterSibling)
                ++insertion;
        }
        const auto index = static_cast<size_t>(insertion - sorted.begin());
        sorted.reserve(sorted.size() + entries.size());
        std::vector<ObjectUndoTarget> inserted;
        inserted.reserve(entries.size());
        for (const auto& entry : entries)
            inserted.push_back(entry.source);
        sorted.insert(sorted.begin() + static_cast<std::ptrdiff_t>(index), inserted.begin(), inserted.end());
        if (sorted.size() == destination->size() && std::equal(sorted.begin(), sorted.end(), destination->begin(),
            [](const auto& left, const auto& right) { return left.HasSameObjectIdentifier(right); }))
            return NoChange("The selected GameObjects are already in that order.");
        dropOrder = std::move(sorted);
    }
    return undoService.Execute(std::make_unique<ForestUndoCommand>(std::move(info), operation, std::move(*sceneTarget),
        std::move(entries), std::move(parentTarget), std::move(parents), std::move(*sceneRoots), CaptureSelection(scope), std::move(dropOrder)));
}

ExecuteResult DeleteGameObjects(EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects, UndoScopeId scope)
{
    return ExecuteForest(undoService, objects, nullptr, std::move(scope), ForestOperation::Delete);
}
ExecuteResult DuplicateGameObjects(EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects, UndoScopeId scope)
{
    return ExecuteForest(undoService, objects, nullptr, std::move(scope), ForestOperation::Duplicate);
}

namespace
{
struct HierarchyClipboardEntry
{
    PrefabDocument document;
    std::string name;
    ClipboardWorldTransform world;
};

struct HierarchyClipboardState
{
    std::vector<HierarchyClipboardEntry> entries;
    std::vector<ObjectUndoTarget> cutTargets;
    bool isCut = false;
};

HierarchyClipboardState& ClipboardState()
{
    static HierarchyClipboardState state;
    return state;
}

bool CaptureClipboardEntries(
    std::span<Engine::GameObject* const> objects,
    bool cut,
    const UndoScopeId& cutScope)
{
    std::vector<HierarchyClipboardEntry> entries;
    entries.reserve(objects.size());
    for (auto* object : objects)
    {
        if (object == nullptr || object->GetScene() == nullptr)
            continue;
        HierarchyClipboardEntry entry;
        entry.document = Engine::ObjectGraphSerializer::SerializeSceneSubtree(*object);
        if (!NormalizeSnapshotRootParent(entry.document))
            return false;
        entry.name = object->GetName();
        if (const auto* transform = object->GetTransform())
        {
            entry.world.position = transform->GetWorldPosition();
            entry.world.scale = transform->GetWorldScale();
            entry.world.rotation = transform->GetWorldRotation();
        }
        entries.push_back(std::move(entry));
    }
    if (entries.empty())
        return false;

    auto& state = ClipboardState();
    state.entries = std::move(entries);
    state.isCut = cut;
    state.cutTargets.clear();
    if (cut)
    {
        for (auto* object : objects)
        {
            if (object == nullptr)
                continue;
            if (auto target = ObjectUndoTarget::Capture(*object, cutScope))
                state.cutTargets.push_back(std::move(*target));
        }
    }
    return true;
}
} // namespace

bool CopyGameObjectsToHierarchyClipboard(std::span<Engine::GameObject* const> objects)
{
    return CaptureClipboardEntries(objects, false, {});
}

bool CutGameObjectsToHierarchyClipboard(
    std::span<Engine::GameObject* const> objects, UndoScopeId scope)
{
    return CaptureClipboardEntries(objects, true, scope);
}

HierarchyClipboardInfo GetHierarchyClipboardInfo()
{
    const auto& state = ClipboardState();
    return {state.entries.size(), state.isCut,
        state.entries.empty() ? std::string {} : state.entries.front().name};
}

void ClearHierarchyCutMark()
{
    auto& state = ClipboardState();
    state.isCut = false;
    state.cutTargets.clear();
}

bool IsObjectInHierarchyCutBoard(const Engine::GameObject& object)
{
    const auto& state = ClipboardState();
    if (!state.isCut)
        return false;
    return std::any_of(state.cutTargets.begin(), state.cutTargets.end(),
        [&object](const ObjectUndoTarget& target)
        {
            return target.ResolveAs<Engine::GameObject>() == &object;
        });
}

bool CanPasteGameObjectsFromClipboard()
{
    return !ClipboardState().entries.empty();
}

ExecuteResult PasteGameObjectsFromClipboard(
    EditorUndoService& undoService,
    Engine::Scene& scene,
    Engine::GameObject* parent,
    Engine::GameObject* afterSibling,
    UndoScopeId scope,
    bool keepWorldTransform)
{
    if (!scope.IsValid())
        return Failed("The paste has no stable Undo scope.");
    // Copy the entries out first: executing a command must not observe a
    // clipboard another command rewrites.
    const auto entries = ClipboardState().entries;
    if (entries.empty())
        return Failed("The hierarchy clipboard is empty.");
    if (afterSibling != nullptr)
    {
        if (afterSibling->GetScene() != &scene)
            return Failed("The paste sibling belongs to another Scene.");
        if (parent == nullptr)
            parent = afterSibling->GetParent();
        else if (parent != afterSibling->GetParent())
            return Failed("The paste sibling is not a child of the paste parent.");
    }
    if (parent != nullptr && parent->GetScene() != &scene)
        return Failed("The paste parent belongs to another Scene.");

    ExecuteResult last = Failed("The hierarchy clipboard is empty.");
    for (const auto& entry : entries)
    {
        auto location = CaptureCreationLocation(scene, parent, scope);
        if (!location.has_value())
            return Failed("The paste hierarchy location could not be captured for Undo.");
        if (parent != nullptr)
        {
            location->siblingIndex = location->beforeParentChildren.size();
            if (afterSibling != nullptr)
            {
                const auto& siblings = parent->GetChildren();
                for (size_t index = 0; index < siblings.size(); ++index)
                {
                    if (siblings[index] == afterSibling)
                    {
                        location->siblingIndex = index + 1u;
                        break;
                    }
                }
            }
        }
        auto selectionBefore = CaptureSelection(scope);
        auto info = BuildInfo("Paste GameObject", scope, location->scene, "children");
        info.estimatedBytes = sizeof(SubtreeLocation) + sizeof(PrefabDocument) +
            entry.document.graph.objects.size() * 512u +
            location->beforeParentChildren.size() * sizeof(ObjectUndoTarget);
        last = undoService.Execute(std::make_unique<SubtreeUndoCommand>(
            std::move(info),
            SubtreeCommandKind::Clipboard,
            std::move(*location),
            std::move(selectionBefore),
            std::nullopt,
            std::nullopt,
            std::nullopt,
            EditorAssetDragPayload {},
            std::string {},
            std::nullopt,
            std::nullopt,
            std::string {},
            std::string {},
            entry.document,
            entry.world,
            keepWorldTransform));
        if (!last.Succeeded())
            return last;
    }
    return last;
}
ExecuteResult ReparentGameObjects(EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects, Engine::GameObject* parent, UndoScopeId scope)
{
    return ExecuteForest(undoService, objects, parent, std::move(scope), ForestOperation::Reparent);
}

ExecuteResult MoveGameObjectsInHierarchy(EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects, HierarchyDropLocation location, UndoScopeId scope)
{
    return ExecuteForest(undoService, objects, location.parent, std::move(scope), ForestOperation::Reparent, &location);
}

ExecuteResult RenameGameObject(
    EditorUndoService& undoService,
    Engine::GameObject& gameObject,
    std::string newName,
    UndoScopeId scope)
{
    if (!scope.IsValid())
        return Failed("The GameObject has no stable Undo scope.");

    const auto before = gameObject.GetName();
    if (before == newName)
        return NoChange("The GameObject name is unchanged.");

    auto target = ObjectUndoTarget::Capture(gameObject, scope);
    if (!target.has_value())
        return Failed("The GameObject could not capture a stable Undo target.");

    auto info = BuildInfo("Rename GameObject", std::move(scope), *target, "name");
    info.mergeKey = "hierarchy:" + target->GetAffectedKey() + ":name";
    info.allowMerge = true;
    info.estimatedBytes = sizeof(ObjectUndoTarget) + before.size() + newName.size();
    return undoService.Execute(std::make_unique<RenameGameObjectCommand>(
        std::move(info),
        std::move(*target),
        before,
        std::move(newName)));
}

template <typename TValue>
[[nodiscard]] ExecuteResult ExecuteSetGameObjectsProperty(
    EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects,
    const TValue& after,
    const UndoScopeId& scope,
    const char* label,
    const char* property,
    typename SetGameObjectsPropertyCommand<TValue>::Getter getter,
    typename SetGameObjectsPropertyCommand<TValue>::Setter setter)
{
    using Command = SetGameObjectsPropertyCommand<TValue>;
    if (!scope.IsValid())
        return Failed("The hierarchy property edit has no stable Undo scope.");
    std::vector<typename Command::Entry> entries;
    entries.reserve(objects.size());
    for (auto* object : objects)
    {
        if (object == nullptr || object->GetScene() == nullptr)
            continue;
        auto target = ObjectUndoTarget::Capture(*object, scope);
        if (!target.has_value())
            return Failed("A hierarchy object could not capture a stable Undo target.");
        entries.push_back({std::move(*target), getter(*object)});
    }
    if (entries.empty())
        return Failed("No GameObject was edited in the hierarchy.");
    auto info = BuildInfo(label, scope, entries.front().target, property);
    info.estimatedBytes = entries.size() * (sizeof(ObjectUndoTarget) + sizeof(TValue));
    return undoService.Execute(std::make_unique<Command>(
        std::move(info), std::move(entries), after, std::move(getter), std::move(setter)));
}


ExecuteResult SetGameObjectsActive(
    EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects,
    bool active,
    UndoScopeId scope)
{
    return ExecuteSetGameObjectsProperty<bool>(
        undoService, objects, active, scope, "Set Active", "active",
        [](Engine::GameObject& object) { return object.IsActive(); },
        [](Engine::GameObject& object, const bool& value) { object.SetActive(value); });
}

ExecuteResult SetGameObjectsTag(
    EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects,
    std::string tag,
    UndoScopeId scope)
{
    return ExecuteSetGameObjectsProperty<std::string>(
        undoService, objects, std::move(tag), scope, "Set Tag", "tag",
        [](Engine::GameObject& object) { return object.GetTag(); },
        [](Engine::GameObject& object, const std::string& value) { object.SetTag(value); });
}

ExecuteResult SetGameObjectsLayer(
    EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects,
    int layer,
    UndoScopeId scope)
{
    return ExecuteSetGameObjectsProperty<int>(
        undoService, objects, layer, scope, "Set Layer", "layer",
        [](Engine::GameObject& object) { return object.GetLayer(); },
        [](Engine::GameObject& object, const int& value) { object.SetLayer(value); });
}

ExecuteResult SetGameObjectsStatic(
    EditorUndoService& undoService,
    std::span<Engine::GameObject* const> objects,
    bool isStatic,
    UndoScopeId scope)
{
    return ExecuteSetGameObjectsProperty<int32_t>(
        undoService, objects, isStatic ? Engine::StaticEditorFlags::All : 0, scope, "Set Static", "staticEditorFlags", [](Engine::GameObject& object)
        { return object.GetStaticEditorFlags() & Engine::StaticEditorFlags::All; },
        [](Engine::GameObject& object, const int32_t& value)
        { object.SetStaticEditorFlags((object.GetStaticEditorFlags() & ~Engine::StaticEditorFlags::All) | value); });
}

ExecuteResult ReparentGameObject(
    EditorUndoService& undoService,
    Engine::GameObject& gameObject,
    Engine::GameObject* newParent,
    UndoScopeId scope)
{
    if (!scope.IsValid())
        return Failed("The GameObject has no stable Undo scope.");
    if (newParent == &gameObject)
        return {UndoRequestState::Conflict, "A GameObject cannot be its own parent.", 0u};
    if (newParent != nullptr && newParent->IsDescendantOf(&gameObject))
        return {UndoRequestState::Conflict, "A GameObject cannot be parented to one of its descendants.", 0u};

    auto* oldParent = gameObject.GetParent();
    if (oldParent == newParent)
        return NoChange("The GameObject is already parented to the selected target.");

    const auto oldSiblingIndex = oldParent != nullptr
        ? FindSiblingIndex(gameObject, oldParent).value_or(kNoSiblingIndex)
        : kNoSiblingIndex;
    if (oldParent != nullptr && oldSiblingIndex == kNoSiblingIndex)
        return Failed("The GameObject is missing from its current parent child list.");

    const auto newSiblingIndex = newParent != nullptr
        ? newParent->GetChildren().size()
        : kNoSiblingIndex;
    auto childTarget = ObjectUndoTarget::Capture(gameObject, scope);
    if (!childTarget.has_value())
        return Failed("The GameObject could not capture a stable Undo target.");
    std::optional<ObjectUndoTarget> oldParentTarget;
    if (oldParent != nullptr)
    {
        oldParentTarget = ObjectUndoTarget::Capture(*oldParent, scope);
        if (!oldParentTarget.has_value())
            return Failed("The previous hierarchy parent could not capture a stable Undo target.");
    }
    std::optional<ObjectUndoTarget> newParentTarget;
    if (newParent != nullptr)
    {
        newParentTarget = ObjectUndoTarget::Capture(*newParent, scope);
        if (!newParentTarget.has_value())
            return Failed("The destination hierarchy parent could not capture a stable Undo target.");
    }
    auto beforeOldParentChildren = SnapshotChildren(oldParent, scope);
    auto beforeNewParentChildren = SnapshotChildren(newParent, scope);
    if (!beforeOldParentChildren.has_value() || !beforeNewParentChildren.has_value())
        return Failed("The hierarchy child order could not capture stable Undo targets.");
    auto afterOldParentChildren = *beforeOldParentChildren;
    EraseChildFromSnapshot(afterOldParentChildren, *childTarget);
    auto afterNewParentChildren = *beforeNewParentChildren;
    if (newParent != nullptr)
        InsertChildIntoSnapshot(afterNewParentChildren, *childTarget, newSiblingIndex);

    auto info = BuildInfo("Reparent GameObject", std::move(scope), *childTarget, "parent");
    info.estimatedBytes =
        sizeof(ObjectUndoTarget) * (3u + beforeOldParentChildren->size() + afterOldParentChildren.size() +
            beforeNewParentChildren->size() + afterNewParentChildren.size()) +
        sizeof(size_t) * 2u;
    return undoService.Execute(std::make_unique<ReparentGameObjectCommand>(
        std::move(info),
        std::move(*childTarget),
        std::move(oldParentTarget),
        oldSiblingIndex,
        std::move(newParentTarget),
        newSiblingIndex,
        std::move(*beforeOldParentChildren),
        std::move(afterOldParentChildren),
        std::move(*beforeNewParentChildren),
        std::move(afterNewParentChildren)));
}

ExecuteResult AddScriptComponent(
    EditorUndoService& undoService,
    Engine::GameObject& gameObject,
    const ::NLS::Scripting::ScriptAsset& scriptAsset,
    UndoScopeId scope)
{
    if (!scope.IsValid())
        return Failed("The GameObject has no stable Undo scope.");
    if (!scriptAsset.isComponent)
        return Failed("Only Behaviour scripts can be added as ScriptComponents.");

    auto ownerTarget = ObjectUndoTarget::Capture(gameObject, scope);
    if (!ownerTarget.has_value())
        return Failed("The ScriptComponent owner could not capture a stable Undo target.");
    auto info = BuildInfo("Add Script Component", std::move(scope), *ownerTarget, "components");
    info.estimatedBytes = sizeof(ObjectUndoTarget) + sizeof(::NLS::Scripting::ScriptAsset) +
        scriptAsset.sourcePath.size() + scriptAsset.sourceText.size();
    return undoService.Execute(std::make_unique<AddScriptComponentCommand>(
        std::move(info), std::move(*ownerTarget), scriptAsset));
}

ExecuteResult DeleteGameObject(
    EditorUndoService& undoService,
    Engine::GameObject& gameObject,
    UndoScopeId scope)
{
    if (!scope.IsValid())
        return Failed("The GameObject has no stable Undo scope.");
    if (gameObject.GetScene() == nullptr)
        return Failed("The GameObject is not owned by a Scene.");

    auto target = ObjectUndoTarget::Capture(gameObject, scope);
    auto snapshot = CaptureSubtree(gameObject, scope);
    if (!target.has_value() || !snapshot.has_value())
        return Failed("The GameObject subtree could not be captured for Undo.");
    auto location = CaptureDeletionLocation(gameObject, scope);
    if (!location.has_value() || !location->scene.IsValid() ||
        (location->parent.has_value() && location->siblingIndex == kNoSiblingIndex))
    {
        return Failed("The GameObject hierarchy location could not be captured for Undo.");
    }

    auto info = BuildInfo("Delete GameObject", std::move(scope), *target);
    info.estimatedBytes = EstimateSnapshotBytes(*snapshot) +
        sizeof(SubtreeLocation) +
        (location->beforeParentChildren.size() + location->afterParentChildren.size()) * sizeof(ObjectUndoTarget);
    return undoService.Execute(std::make_unique<SubtreeUndoCommand>(
        std::move(info),
        SubtreeCommandKind::Delete,
        std::move(*location),
        CaptureSelection(target->GetScope()),
        std::move(snapshot)));
}

ExecuteResult DuplicateGameObject(
    EditorUndoService& undoService,
    Engine::GameObject& gameObject,
    Engine::GameObject* forcedParent,
    UndoScopeId scope)
{
    if (!scope.IsValid())
        return Failed("The GameObject has no stable Undo scope.");
    auto* scene = gameObject.GetScene();
    if (scene == nullptr)
        return Failed("The GameObject is not owned by a Scene.");
    auto* parent = forcedParent != nullptr ? forcedParent : gameObject.GetParent();
    if (parent != nullptr && parent->GetScene() != scene)
        return Failed("The duplicate destination parent belongs to another Scene.");

    auto sourceTarget = ObjectUndoTarget::Capture(gameObject, scope);
    auto sourceSnapshot = CaptureSubtree(gameObject, scope);
    if (!sourceTarget.has_value() || !sourceSnapshot.has_value())
        return Failed("The GameObject subtree could not be captured for duplication.");
    auto location = CaptureCreationLocation(*scene, parent, scope);
    if (!location.has_value())
        return Failed("The duplicate hierarchy location could not be captured for Undo.");
    if (parent != nullptr)
        location->siblingIndex = location->beforeParentChildren.size();

    auto selectionBefore = CaptureSelection(scope);
    auto info = BuildInfo("Duplicate GameObject", std::move(scope), *sourceTarget);
    info.estimatedBytes = EstimateSnapshotBytes(*sourceSnapshot) + sizeof(SubtreeLocation) +
        location->beforeParentChildren.size() * sizeof(ObjectUndoTarget);
    return undoService.Execute(std::make_unique<SubtreeUndoCommand>(
        std::move(info),
        SubtreeCommandKind::Duplicate,
        std::move(*location),
        std::move(selectionBefore),
        std::nullopt,
        std::move(sourceSnapshot),
        std::move(sourceTarget)));
}

ExecuteResult CommitPrefabDragPreview(
    EditorUndoService& undoService,
    Engine::GameObject& preview,
    Engine::GameObject* parent,
    UndoScopeId scope,
    std::optional<Maths::Vector3> placement)
{
    auto* scene = preview.GetScene();
    if (!scope.IsValid() || !scene || !preview.IsAlive() || !preview.IsEditorTransient() || preview.GetParent())
        return Failed("The prefab preview cannot be committed.");
    if (parent && (!parent->IsAlive() || parent->GetScene() != scene || parent == &preview || parent->IsEditorTransient() || parent->IsDescendantOf(&preview)))
        return Failed("Invalid destination for the prefab preview.");

    auto location = CaptureCreationLocation(*scene, parent, scope);
    if (!location)
        return Failed("The prefab drop location could not be captured for Undo.");
    auto info = BuildInfo("Create GameObject From Asset", scope, location->scene, "asset-drop");
    info.estimatedBytes = sizeof(SubtreeLocation) + location->beforeParentChildren.size() * sizeof(ObjectUndoTarget);
    return undoService.Execute(std::make_unique<SubtreeUndoCommand>(
        std::move(info), std::move(*location), CaptureSelection(scope), preview, placement));
}
ExecuteResult CreateGameObjectFromAsset(
    EditorUndoService& undoService,
    const EditorAssetDragPayload& payload,
    Engine::Scene& scene,
    Engine::GameObject* parent,
    UndoScopeId scope,
    std::optional<Maths::Vector3> placementOverride,
    std::optional<size_t> requestedSiblingIndex)
{
    if (!scope.IsValid())
        return Failed("The asset drop has no stable Undo scope.");
    if (parent != nullptr && parent->GetScene() != &scene)
        return Failed("The asset drop target belongs to another Scene.");

    auto location = CaptureCreationLocation(scene, parent, scope);
    if (!location.has_value())
        return Failed("The asset drop hierarchy location could not be captured for Undo.");
    if (requestedSiblingIndex.has_value())
        location->siblingIndex = *requestedSiblingIndex;
    else if (parent != nullptr)
        location->siblingIndex = location->beforeParentChildren.size();
    auto selectionBefore = CaptureSelection(scope);
    auto info = BuildInfo("Create GameObject From Asset", std::move(scope), location->scene, "asset-drop");
    info.estimatedBytes = sizeof(EditorAssetDragPayload) + sizeof(SubtreeLocation) + location->beforeParentChildren.size() * sizeof(ObjectUndoTarget) + (placementOverride.has_value() ? sizeof(Maths::Vector3) : 0u);
    return undoService.Execute(std::make_unique<SubtreeUndoCommand>(
        std::move(info),
        SubtreeCommandKind::AssetPayload,
        std::move(*location),
        std::move(selectionBefore),
        std::nullopt,
        std::nullopt,
        std::nullopt,
        payload,
        std::string{},
        std::move(placementOverride)));
}

ExecuteResult CreateGameObjectFromAsset(
    EditorUndoService& undoService,
    std::string resourcePath,
    Engine::Scene& scene,
    Engine::GameObject* parent,
    UndoScopeId scope,
    std::optional<Maths::Vector3> placementOverride,
    std::optional<size_t> requestedSiblingIndex)
{
    if (!scope.IsValid())
        return Failed("The asset drop has no stable Undo scope.");
    if (resourcePath.empty())
        return Failed("The asset drop path is empty.");
    if (parent != nullptr && parent->GetScene() != &scene)
        return Failed("The asset drop target belongs to another Scene.");

    auto location = CaptureCreationLocation(scene, parent, scope);
    if (!location.has_value())
        return Failed("The asset drop hierarchy location could not be captured for Undo.");
    if (requestedSiblingIndex.has_value())
        location->siblingIndex = *requestedSiblingIndex;
    else if (parent != nullptr)
        location->siblingIndex = location->beforeParentChildren.size();
    auto selectionBefore = CaptureSelection(scope);
    auto info = BuildInfo("Create GameObject From Asset", std::move(scope), location->scene, "asset-drop");
    info.estimatedBytes = sizeof(SubtreeLocation) + resourcePath.size() + location->beforeParentChildren.size() * sizeof(ObjectUndoTarget) + (placementOverride.has_value() ? sizeof(Maths::Vector3) : 0u);
    return undoService.Execute(std::make_unique<SubtreeUndoCommand>(
        std::move(info),
        SubtreeCommandKind::AssetPath,
        std::move(*location),
        std::move(selectionBefore),
        std::nullopt,
        std::nullopt,
        std::nullopt,
        EditorAssetDragPayload{},
        std::move(resourcePath),
        std::move(placementOverride)));
}

ExecuteResult CreateEmptyGameObject(
    EditorUndoService& undoService,
    Engine::Scene& scene,
    Engine::GameObject* parent,
    UndoScopeId scope,
    std::string name,
    std::optional<size_t> requestedSiblingIndex)
{
    if (!scope.IsValid())
        return Failed("The GameObject creation has no stable Undo scope.");
    if (parent != nullptr && parent->GetScene() != &scene)
        return Failed("The creation parent belongs to another Scene.");

    auto location = CaptureCreationLocation(scene, parent, scope);
    if (!location.has_value())
        return Failed("The GameObject creation location could not be captured for Undo.");
    if (requestedSiblingIndex.has_value())
        location->siblingIndex = *requestedSiblingIndex;
    else if (parent != nullptr)
        location->siblingIndex = location->beforeParentChildren.size();
    auto selectionBefore = CaptureSelection(scope);
    auto info = BuildInfo("Create Empty GameObject", std::move(scope), location->scene, "create");
    info.estimatedBytes = sizeof(SubtreeLocation) + name.size() + location->beforeParentChildren.size() * sizeof(ObjectUndoTarget);
    return undoService.Execute(std::make_unique<SubtreeUndoCommand>(
        std::move(info),
        SubtreeCommandKind::Empty,
        std::move(*location),
        std::move(selectionBefore),
        std::nullopt,
        std::nullopt,
        std::nullopt,
        EditorAssetDragPayload{},
        std::string{},
        std::nullopt,
        std::nullopt,
        std::string{},
        std::move(name)));
}

ExecuteResult CreatePrimitiveGameObject(
    EditorUndoService& undoService,
    Engine::Scene& scene,
    Engine::GameObject* parent,
    const Engine::PrimitiveType primitiveType,
    UndoScopeId scope)
{
    if (!scope.IsValid())
        return Failed("The primitive creation has no stable Undo scope.");
    if (parent != nullptr && parent->GetScene() != &scene)
        return Failed("The creation parent belongs to another Scene.");

    auto location = CaptureCreationLocation(scene, parent, scope);
    if (!location.has_value())
        return Failed("The primitive creation location could not be captured for Undo.");
    if (parent != nullptr)
        location->siblingIndex = location->beforeParentChildren.size();
    auto selectionBefore = CaptureSelection(scope);
    auto info = BuildInfo(
        std::string("Create ") + Engine::GetPrimitiveName(primitiveType),
        std::move(scope),
        location->scene,
        "create");
    info.estimatedBytes = sizeof(SubtreeLocation) + sizeof(primitiveType) +
        location->beforeParentChildren.size() * sizeof(ObjectUndoTarget);
    return undoService.Execute(std::make_unique<SubtreeUndoCommand>(
        std::move(info),
        SubtreeCommandKind::Primitive,
        std::move(*location),
        std::move(selectionBefore),
        std::nullopt,
        std::nullopt,
        std::nullopt,
        EditorAssetDragPayload {},
        std::string {},
        std::nullopt,
        primitiveType));
}

ExecuteResult CreateGameObjectWithComponent(
    EditorUndoService& undoService,
    Engine::Scene& scene,
    Engine::GameObject* parent,
    std::string componentTypeName,
    UndoScopeId scope)
{
    if (!scope.IsValid())
        return Failed("The component GameObject creation has no stable Undo scope.");
    if (parent != nullptr && parent->GetScene() != &scene)
        return Failed("The creation parent belongs to another Scene.");
    const auto componentType = meta::Type::GetFromName(componentTypeName);
    if (!componentType.IsValid() || !componentType.DerivesFrom(NLS_TYPEOF(Component)))
        return Failed("The requested component type is unavailable.");

    auto location = CaptureCreationLocation(scene, parent, scope);
    if (!location.has_value())
        return Failed("The component GameObject creation location could not be captured for Undo.");
    if (parent != nullptr)
        location->siblingIndex = location->beforeParentChildren.size();
    auto selectionBefore = CaptureSelection(scope);
    auto info = BuildInfo(
        "Create " + componentType.GetName(),
        std::move(scope),
        location->scene,
        "create");
    info.estimatedBytes = sizeof(SubtreeLocation) + componentTypeName.size() +
        location->beforeParentChildren.size() * sizeof(ObjectUndoTarget);
    return undoService.Execute(std::make_unique<SubtreeUndoCommand>(
        std::move(info),
        SubtreeCommandKind::Component,
        std::move(*location),
        std::move(selectionBefore),
        std::nullopt,
        std::nullopt,
        std::nullopt,
        EditorAssetDragPayload {},
        std::string {},
        std::nullopt,
        std::nullopt,
        std::move(componentTypeName)));
}


} // namespace NLS::Editor
