#include "Panels/Hierarchy.h"
#include "Panels/EditorPanelPrimitives.h"

#include "Core/EditorActions.h"
#include "Core/EditorResources.h"
#include "Core/SceneSelection.h"
#include "Assets/PrefabEditorWorkflow.h"
#include "Icons/ComponentIcons.h"
#include "Icons/EditorTheme.h"
#include "Icons/IconPainter.h"
#include "Debug/Logger.h"
#include "Engine/GameObject.h"
#include "Components/AnimatorComponent.h"
#include "Components/AudioSourceComponent.h"
#include "Components/CameraComponent.h"
#include "Components/CharacterControllerComponent.h"
#include "Components/LightComponent.h"
#include "Components/ParticleSystemComponent.h"
#include "Components/PhysicsColliderComponent.h"
#include "Components/RigidbodyComponent.h"
#include "Components/SkyBoxComponent.h"
#include "Components/UICanvasComponent.h"
#include "Assets/AssetDatabase.h"
#include "Assets/EditorAssetPath.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Assets/EditorAssetDragPayload.h"
#include "Assets/PrefabUtilityFacade.h"
#include <Reflection/Type.h>
#include <Reflection/Variant.h>
#include "Rendering/Settings/ELightType.h"
#include "Hierarchy/HierarchyRules.h"
#include "Panels/HierarchyUndo.h"
#include <Windowing/Inputs/EKey.h>
#include "Panels/HierarchyPreferences.h"
#include "Panels/MenuBar.h"
#include "Panels/SceneView.h"
#include "Settings/EditorPrefs.h"
#include "SceneSystem/SceneManager.h"
#include "Shortcuts/EditorCommandInvocation.h"
#include "Undo/SceneUndoScopeResolver.h"
#include <Windowing/Dialogs/OpenFileDialog.h>
#include <Windowing/Dialogs/SaveFileDialog.h>

#include <UI/Controls/Button.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/GenericMenuElement.h>
#include <UI/Controls/Scroller.h>
#include <UI/Controls/Toggle.h>
#include <UI/Controls/DisclosureArrow.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/PanelTreeBuilders.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/VisualPanel.h>
#include <UI/Layout/UIScrollRegion.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <filesystem>
#include <limits>

namespace NLS::Editor
{
namespace
{
constexpr float kRowHeight = 18.0f;
constexpr float kIndent = 14.0f;

uint64_t MixHierarchyRevision(uint64_t hash, const uint64_t value)
{
    hash ^= value;
    hash *= 1099511628211ull;
    return hash;
}

uint64_t MixHierarchyRevisionText(uint64_t hash, const std::string_view text)
{
    hash = MixHierarchyRevision(hash, text.size());
    for (const char character : text)
        hash = MixHierarchyRevision(hash, static_cast<uint8_t>(character));
    return hash;
}
constexpr float kUtilityWidth = 16.0f;
constexpr float kHierarchyIconSize = 16.0f;
// Column-header height and stage-header height (the stage header is 25; the window's
// column header is 20).
constexpr float kColumnHeaderHeight = 20.0f;
constexpr float kStageHeaderHeight = 25.0f;
constexpr float kScrollbarWidth = 13.0f;
constexpr double kDragAutoExpandSeconds = 0.7;

// Column descriptors, mirroring HierarchyWindowDefaultColumns: Visibility and
// Picking are the default-visible utility columns; Active/Tag/Layer/Static are
// optional (default hidden). The Name column is implicit and stretchable.
struct HierarchyColumnDesc
{
    const char* id;
    const char* title;
    float defaultWidth;
    bool defaultVisible;
    bool utility;
};
constexpr std::array<HierarchyColumnDesc, 6> kHierarchyColumnDescs {{
    {"Visibility", "", 16.0f, true, true},
    {"Picking", "", 16.0f, true, true},
    {"Active", "Active", 52.0f, false, false},
    {"Tag", "Tag", 100.0f, false, false},
    {"Layer", "Layer", 84.0f, false, false},
    {"Static", "Static", 64.0f, false, false},
}};

// Default column order: utility columns, Name, then the optional value columns. Effective
// order merges the persisted order with any columns it does not mention yet.
[[nodiscard]] std::vector<std::string> EffectiveColumnOrder(const HierarchyTreeState& state)
{
    const std::array<const char*, 7> defaults {"Visibility", "Picking", "Name", "Active", "Tag", "Layer", "Static"};
    std::vector<std::string> order;
    const auto known = [](const std::string& id) {
        if (id == "Name")
            return true;
        for (const auto& desc : kHierarchyColumnDescs)
            if (id == desc.id)
                return true;
        return false;
    };
    for (const auto& id : state.columnOrder)
    {
        if (known(id) && std::find(order.begin(), order.end(), id) == order.end())
            order.push_back(id);
    }
    for (const auto* id : defaults)
    {
        if (std::find(order.begin(), order.end(), id) == order.end())
            order.emplace_back(id);
    }
    return order;
}
constexpr float kSearchHeight = 26.0f;
constexpr float kPathHeight = 20.0f;
constexpr float kDragThresholdSquared = 16.0f;
constexpr uint64_t kViewportIdentity = 0xc25baa5e02a0b700ull;
constexpr uint64_t kRenameEditorIdentity = 0xc25baa5e02a0b701ull;
// Context-menu sentinels that are not scene/object identities.
constexpr uint64_t kCreateMenuIdentity = 0xc25baa5e02a0b702ull;
constexpr uint64_t kBackgroundMenuIdentity = 0xc25baa5e02a0b703ull;
constexpr uint64_t kColumnMenuIdentity = 0xc25baa5e02a0b704ull;
constexpr uint64_t kDragReplaceMenuIdentity = 0xc25baa5e02a0b705ull;
// Seeds the per-block identities of the query-builder controls, which repeat once per block.
constexpr uint64_t kQueryBlockIdentitySeed = 0xc25baa5e02a0b706ull;

// Per-row control roles. A row's utility buttons share one name across every row, so they need an
// identity that tells them apart; reconciling a rebuild matches by identity alone, and a row whose
// buttons all came back as identity 0 would have its pressed control replaced mid-gesture.
enum class RowControl : uint8_t
{
    Visibility,
    Picking,
    Foldout,
    VisibilityIcon,
    PickingIcon,
    FoldoutArrow,
    SceneOptions,
    TagCell,
    LayerCell,
    StaticToggle,
    ActiveToggle
};

[[nodiscard]] uint64_t RowControlIdentity(const uint64_t rowIdentity, const RowControl role)
{
    return MixHierarchyRevision(rowIdentity, static_cast<uint64_t>(role) + 1u);
}

// Query-builder blocks repeat the same three controls per block, so they need the same treatment.
enum class QueryBlockControl : uint8_t
{
    Kind,
    Value,
    Remove
};

[[nodiscard]] uint64_t QueryBlockControlIdentity(const size_t blockIndex, const QueryBlockControl role)
{
    const auto roleValue = static_cast<uint64_t>(role) + 1u;
    const auto blockValue = (static_cast<uint64_t>(blockIndex) + 1u) * 8u;
    return MixHierarchyRevision(kQueryBlockIdentitySeed, blockValue + roleValue);
}

bool IsHierarchyDragActionKeyDown()
{
    if (!Core::ServiceLocator::Contains<Context>())
        return false;
    auto* inputManager = Core::ServiceLocator::Get<Context>().inputManager.get();
    if (!inputManager)
        return false;
    const auto keys = inputManager->GetInputSystem().GetDirectButtons(NLS::Input::DeviceKind::Keyboard);
    const auto keyDown = [&keys](const NLS::Windowing::EKey key)
    {
        const auto index = static_cast<size_t>(key);
        return index < keys.size() && keys[index];
    };
#if defined(__APPLE__)
    return keyDown(NLS::Windowing::EKey::KEY_LEFT_SUPER) || keyDown(NLS::Windowing::EKey::KEY_RIGHT_SUPER);
#else
    return keyDown(NLS::Windowing::EKey::KEY_LEFT_CONTROL) || keyDown(NLS::Windowing::EKey::KEY_RIGHT_CONTROL);
#endif
}
constexpr uint64_t kCellEditorIdentity = 0xc25baa5e02a0b705ull;

uint64_t RowIdentity(const Object& object)
{
    const auto handle = object.GetHandle();
    return (static_cast<uint64_t>(handle.generation) << 32u) | static_cast<uint32_t>(handle.instanceID);
}

float DistanceSquared(Maths::Vector2 lhs, Maths::Vector2 rhs)
{
    const float x = lhs.x - rhs.x;
    const float y = lhs.y - rhs.y;
    return x * x + y * y;
}

Maths::Rect PanelBounds(const UI::UIElement& element)
{
    auto bounds = element.GetLayoutRect();
    for (auto* parent = element.GetParent(); parent; parent = parent->GetParent())
    {
        const auto& rect = parent->GetLayoutRect();
        bounds.x += rect.x;
        bounds.y += rect.y;
    }
    return bounds;
}

void Place(UI::UIElement& element, float x, float y, float width, float height, bool clip = false)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.anchorMin = layout.anchorMax = {};
    layout.positionEdges = {x, y, 0.0f, 0.0f};
    layout.positionEdgeMask = 0b0011u;
    layout.size = {width, height};
    layout.clipChildren = clip;
    element.SetLayout(layout);
}

UndoScopeId UndoScopeFor(const Engine::GameObject& object)
{
    const auto* scene = object.GetScene();
    return scene ? ResolveSceneUndoScope(*scene) : UndoScopeId{};
}

Maths::Color HierarchyPrefabLabelColor(const PrefabHierarchyColorToken token)
{
    switch (token)
    {
    case PrefabHierarchyColorToken::ConnectedRoot: return {0.54f, 0.75f, 1.0f, 1.0f};
    case PrefabHierarchyColorToken::ConnectedChild: return {0.47f, 0.67f, 0.93f, 1.0f};
    case PrefabHierarchyColorToken::Override: return {0.55f, 0.78f, 1.0f, 1.0f};
    case PrefabHierarchyColorToken::Missing: return {1.0f, 0.40f, 0.38f, 1.0f};
    case PrefabHierarchyColorToken::GeneratedReadOnly: return {0.61f, 0.64f, 0.69f, 1.0f};
    case PrefabHierarchyColorToken::Pending: return {1.0f, 0.75f, 0.33f, 1.0f};
    case PrefabHierarchyColorToken::Unpacked: return {0.82f, 0.76f, 0.65f, 1.0f};
    default: return {0.86f, 0.87f, 0.89f, 1.0f};
    }
}
}

Hierarchy::Hierarchy(const std::string& title, bool opened, SceneSource sceneSource,
    IconPainter* iconPainter, SceneListSource sceneListSource)
    : Panel({.name = title, .identity = title, .dock = UI::EPanelDock::Left,
        .opened = opened, .minSize = {240.0f, 200.0f}}),
      m_sceneSource(std::move(sceneSource)),
      m_iconPainter(iconPainter),
      m_sceneListSource(std::move(sceneListSource))
{
    LoadPersistedViewState();
}

Hierarchy::~Hierarchy()
{
    CloseContextMenu();
    if (s_lastInteractedHierarchy == this)
        s_lastInteractedHierarchy = nullptr;
    SavePersistedViewState();
}

Hierarchy* Hierarchy::s_lastInteractedHierarchy = nullptr;

uint64_t Hierarchy::GetItemsRevision(const std::vector<Engine::Scene*>& scenes) const
{
    uint64_t hash = MixHierarchyRevision(1469598103934665603ull, GetHierarchyOrderRevision());
    hash = MixHierarchyRevision(hash, static_cast<uint64_t>(m_treeState.sortMode));
    hash = MixHierarchyRevision(hash, scenes.size());
    for (const auto* scene : scenes)
    {
        if (scene == nullptr)
        {
            hash = MixHierarchyRevision(hash, 0u);
            continue;
        }
        hash = MixHierarchyRevision(hash, reinterpret_cast<uintptr_t>(scene));
        hash = MixHierarchyRevision(hash, scene->GetFastAccessComponentsRevision());
        hash = MixHierarchyRevision(hash, scene->GetHierarchyRevision());
    }
    return hash == 0u ? 1u : hash;
}

uint64_t Hierarchy::GetRowsRevision(const uint64_t itemsRevision) const
{
    uint64_t hash = itemsRevision;
    hash = MixHierarchyRevisionText(hash, m_treeState.searchString);
    hash = MixHierarchyRevision(hash, static_cast<uint64_t>(m_treeState.searchMode));
    hash = MixHierarchyRevision(hash, m_treeState.expandedIds.size());
    for (const uint64_t identity : m_treeState.expandedIds)
        hash = MixHierarchyRevision(hash, identity);
    hash = MixHierarchyRevision(hash, m_collapsedScenes.size());
    for (const uint64_t identity : m_collapsedScenes)
        hash = MixHierarchyRevision(hash, identity);
    return hash == 0u ? 1u : hash;
}

void Hierarchy::PrepareContent()
{
    const auto displayedScenes = DisplayedScenes();
    ObserveContent(GetRowsRevision(GetItemsRevision(displayedScenes)), DisplayedScene(), GetGameObjectIconRevision(), EditorSelectionService::Get().GetSelection().revision);
    ObserveContent(m_treeState.selectedIds, m_treeState.lastClickedId, m_defaultParentIdentity, IsLocked());
    ObserveContent(m_contextMenuIdentity, m_contextMenuAnchor.x, m_contextMenuAnchor.y, m_contextMenuBackground, m_columnMenuOpen);
    ObserveContent(m_renameIdentity, m_cellEditIdentity, m_cellEditKind);
    ObserveContent(m_dragging, m_dragRows, m_dropTarget.identity, m_dropTarget.placement, m_externalAssetDrag, m_pressedIdentity);
    ObserveContent(m_treeState.stretchNameColumn, m_treeState.columnOrder, m_queryBuilderOpen);
    for (const auto& column : m_treeState.columns)
        ObserveContent(column.visible, column.width);
    for (const auto& block : m_queryBlocks)
        ObserveContent(block.kind, block.value);

    if (Core::ServiceLocator::Contains<EditorActions>())
    {
        if (auto* sceneView = Core::ServiceLocator::Get<EditorActions>().GetPanelsManager()
                .TryGetPanelAs<SceneView>("Scene View"))
        {
            for (const auto* scene : displayedScenes)
                if (scene != nullptr)
                    ObserveContent(sceneView->GetSceneVisibilityRevision(*scene));
        }
    }
    const auto now = std::chrono::steady_clock::now();
    if (m_pingIdentity != 0u && now < m_pingUntil)
    {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(m_pingUntil - now);
        ObserveContent(m_pingIdentity, remaining.count() / 150);
    }
}

Engine::Scene* Hierarchy::DisplayedScene() const
{
    if (m_sceneSource)
        return m_sceneSource();
    if (!Core::ServiceLocator::Contains<Context>())
        return nullptr;
    auto& context = Core::ServiceLocator::Get<Context>();
    if (context.activePrefabStage && context.activePrefabStage->stageScene)
        return context.activePrefabStage->stageScene.get();
    return context.sceneManager.GetCurrentScene();
}

std::vector<Engine::Scene*> Hierarchy::DisplayedScenes() const
{
    if (m_sceneListSource)
        return m_sceneListSource();
    if (m_sceneSource)
    {
        if (auto* scene = m_sceneSource())
            return {scene};
        return {};
    }
    if (!Core::ServiceLocator::Contains<Context>())
        return {};
    const auto& context = Core::ServiceLocator::Get<Context>();
    if (context.activePrefabStage && context.activePrefabStage->stageScene)
        return {context.activePrefabStage->stageScene.get()};
    if (context.sceneManager.IsPlaySandboxActive())
    {
        if (auto* scene = context.sceneManager.GetCurrentScene())
            return {scene};
        return {};
    }
    std::vector<Engine::Scene*> scenes;
    for (const auto& info : context.sceneManager.GetLoadedScenes())
        if (info.scene)
            scenes.push_back(info.scene);
    return scenes;
}

Engine::Scene* Hierarchy::ResolveSceneHeader(const uint64_t identity) const
{
    const auto found = m_sceneByIdentity.find(identity);
    return found == m_sceneByIdentity.end() ? nullptr : found->second;
}

std::string Hierarchy::SceneHeaderTitle(const Engine::Scene& scene) const
{
    if (Core::ServiceLocator::Contains<Context>())
    {
        const auto& context = Core::ServiceLocator::Get<Context>();
        if (context.activePrefabStage && context.activePrefabStage->stageScene.get() == &scene)
        {
            const auto& stage = *context.activePrefabStage;
            auto name = stage.prefabAssetPath.empty()
                ? std::string("Prefab Stage")
                : std::filesystem::path(stage.prefabAssetPath).stem().string();
            if (stage.dirty)
                name += '*';
            return "Prefab Stage: " + name;
        }
    }

    if (!Core::ServiceLocator::Contains<Context>())
        return "Untitled Scene";
    const auto& manager = Core::ServiceLocator::Get<Context>().sceneManager;
    for (const auto& info : manager.GetLoadedScenes())
    {
        if (info.scene != &scene)
            continue;
        auto title = info.name.empty() ? std::string("Untitled Scene") : info.name;
        if (info.dirty)
            title += '*';
        return title;
    }
    return "Untitled Scene";
}

Engine::GameObject* Hierarchy::ResolveObject(const uint64_t identity) const
{
    if (!m_objectIdentities.contains(identity))
        return nullptr;
    const Object::Handle handle{std::bit_cast<InstanceID>(static_cast<uint32_t>(identity)),
        static_cast<uint32_t>(identity >> 32u)};
    auto* object = Object::HandleToPointer<Engine::GameObject>(handle);
    return object && object->GetScene() != nullptr && !object->IsEditorTransient() ? object : nullptr;
}

void Hierarchy::AppendSceneItems(const Engine::Scene& source, const uint64_t sceneIdentity)
{
    const auto* scene = &source;
    // The scene registry contains every object. Transform order comes from the roots and each parent's child list.
    struct PendingItem { const Engine::GameObject* object; uint32_t depth; };
    std::vector<PendingItem> pending;
    const auto& objects = scene->GetGameObjects();
    const auto sortedChildren = [&](const auto& siblings) {
        std::vector<Engine::GameObject*> ordered;
        ordered.reserve(siblings.size());
        for (auto* sibling : siblings)
        {
            if (sibling && sibling->GetScene() == scene && !sibling->IsEditorTransient())
                ordered.push_back(sibling);
        }
        if (m_treeState.sortMode == HierarchySortMode::Alphabetical)
        {
            std::stable_sort(ordered.begin(), ordered.end(),
                [](const Engine::GameObject* left, const Engine::GameObject* right) {
                    return CompareHierarchyNamesNaturally(left->GetName(), right->GetName()) < 0;
                });
        }
        return ordered;
    };
    {
        std::vector<Engine::GameObject*> roots;
        for (auto* object : objects)
        {
            if (object && (object->GetParent() == nullptr || object->GetParent()->GetScene() != scene))
                roots.push_back(object);
        }
        auto ordered = sortedChildren(roots);
        std::reverse(ordered.begin(), ordered.end());
        for (auto* root : ordered)
            pending.push_back({root, 1u});
    }

    const auto visibleObject = [scene](const Engine::GameObject* object) {
        return object && object->GetScene() == scene && !object->IsEditorTransient();
    };
    m_items.reserve(m_items.size() + objects.size());
    while (!pending.empty())
    {
        const auto [object, depth] = pending.back();
        pending.pop_back();
        if (!visibleObject(object))
            continue;
        const auto identity = RowIdentity(*object);
        if (!m_objectIdentities.insert(identity).second)
            continue;
        const auto& children = object->GetChildren();
        HierarchyTreeItem item{identity, depth, std::string(object->GetName()), std::any_of(children.begin(), children.end(), visibleObject), {}, sceneIdentity};
        item.searchTypes.emplace_back(object->GetType().GetName());
        for (const auto& component : object->GetComponents())
            if (component)
                item.searchTypes.emplace_back(component->GetType().GetName());
        m_items.push_back(std::move(item));
        {
            auto ordered = sortedChildren(children);
            std::reverse(ordered.begin(), ordered.end());
            for (auto* child : ordered)
                pending.push_back({child, depth + 1u});
        }
    }
}

void Hierarchy::SyncSelection()
{
    const auto& selection = EditorSelectionService::Get().GetSelection();
    // A locked hierarchy keeps showing the selection it was locked on; only
    // selections made from inside this panel (m_acceptSelectionSync) pass.
    if (IsLocked() && !m_acceptSelectionSync)
    {
        m_selectionRevision = selection.revision;
        return;
    }
    m_selectionRevision = selection.revision;
    m_treeState.selectedIds.clear();
    for (const auto& target : selection.targets)
    {
        if (!target.IsObjectTarget())
            continue;
        const auto* object = Object::IDToPointer<Engine::GameObject>(target.instanceId);
        if (object && m_objectIdentities.contains(RowIdentity(*object)) &&
            InspectorTargetHandle::FromObject(*object, target.kind) == target)
            m_treeState.selectedIds.push_back(RowIdentity(*object));
    }
    if (std::find(m_treeState.selectedIds.begin(), m_treeState.selectedIds.end(), m_treeState.lastClickedId) ==
        m_treeState.selectedIds.end())
        m_treeState.lastClickedId = m_treeState.selectedIds.empty() ? 0u : m_treeState.selectedIds.back();
}

void Hierarchy::SetSearchText(std::string text)
{
    if (m_treeState.searchString != text)
    {
        m_treeState.SetSearch(std::move(text));
        m_treeState.scrollOffset = 0.0f;
        SyncSearchWithSceneView();
    }
}

void Hierarchy::SyncSearchWithSceneView()
{
    if (!Core::ServiceLocator::Contains<EditorActions>())
        return;
    auto* sceneView = Core::ServiceLocator::Get<EditorActions>().GetPanelsManager()
        .TryGetPanelAs<SceneView>("Scene View");
    if (sceneView != nullptr)
    {
        // The Scene View filter speaks plain name text only; pass the name
        // terms of the hierarchy query so a t:Camera type search does not
        // turn into a literal name search that hides everything.
        const auto terms = ParseHierarchySearchTerms(m_treeState.searchString, m_treeState.searchMode);
        std::string nameQuery;
        for (const auto& name : terms.names)
        {
            if (!nameQuery.empty())
                nameQuery += ' ';
            nameQuery += name;
        }
        sceneView->SetSceneSearchQuery(std::move(nameQuery));
    }
}

void Hierarchy::SetSearchMode(const HierarchySearchMode mode)
{
    if (m_treeState.searchMode == mode)
        return;
    m_treeState.SetSearchMode(mode);
    m_treeState.scrollOffset = 0.0f;
}

void Hierarchy::SetScrollOffset(const float offset)
{
    if (!std::isfinite(offset))
        return;
    const float contentHeight = static_cast<float>(m_displayedRowCount) * kRowHeight;
    m_treeState.scrollOffset = UI::UIScrollRange{contentHeight, m_viewport.height}.Clamp(offset);
}

void Hierarchy::SetExpanded(const uint64_t identity, const bool expanded)
{
    if (m_sceneHeaders.contains(identity))
    {
        if (expanded)
            m_collapsedScenes.erase(identity);
        else
            m_collapsedScenes.insert(identity);
        return;
    }
    m_treeState.SetExpanded(identity, expanded);
}

bool Hierarchy::IsExpanded(const uint64_t identity) const
{
    if (m_sceneHeaders.contains(identity))
        return !m_collapsedScenes.contains(identity);
    return m_treeState.IsExpanded(identity);
}

bool Hierarchy::SelectIdentity(const uint64_t identity, const SelectionOperation operation)
{
    const auto* object = ResolveObject(identity);
    if (!object)
        return false;
    InspectorTargetSet candidates;
    candidates.targets.push_back(InspectorTargetHandle::FromObject(*object, InspectorTargetKind::GameObject));
    EditorSelectionService::Get().ApplySelection(std::move(candidates), operation);
    m_treeState.lastClickedId = identity;
    m_acceptSelectionSync = true;
    SyncSelection();
    m_acceptSelectionSync = false;
    return true;
}

void Hierarchy::SelectRow(const uint64_t identity, const uint32_t modifiers)
{
    if (!(modifiers & UI::UIInputModifierShift))
    {
        constexpr auto action = UI::UIInputModifierControl | UI::UIInputModifierSuper;
        SelectIdentity(identity, (modifiers & action) ? SelectionOperation::Toggle : SelectionOperation::Replace);
        return;
    }
    InspectorTargetSet targets;
    for (const auto id : m_treeState.SelectRange(m_visibleRowIdentities, m_treeState.lastClickedId, identity))
    {
        if (const auto* object = ResolveObject(id))
        {
            targets.targets.push_back(InspectorTargetHandle::FromObject(*object, InspectorTargetKind::GameObject));
            if (identity == id)
                targets.activeTarget = targets.targets.back();
        }
    }
    if (targets.Empty())
        return;
    EditorSelectionService::Get().SetSelection(std::move(targets));
    m_treeState.lastClickedId = identity;
    m_acceptSelectionSync = true;
    SyncSelection();
    m_acceptSelectionSync = false;
}

void Hierarchy::EnsureRowVisible(const uint64_t identity)
{
    const auto it = m_displayIndexByIdentity.find(identity);
    if (it == m_displayIndexByIdentity.end() || m_viewport.height <= 0.0f)
        return;
    const float rowTop = static_cast<float>(it->second) * kRowHeight;
    const UI::UIScrollRange range{static_cast<float>(m_displayedRowCount) * kRowHeight, m_viewport.height};
    SetScrollOffset(range.Reveal(GetScrollOffset(), rowTop, rowTop + kRowHeight));
}

bool Hierarchy::MoveSelection(const int offset)
{
    const auto next = m_treeState.OffsetIdentity(m_visibleRowIdentities, offset);
    if (!SelectIdentity(next))
        return false;
    EnsureRowVisible(next);
    RequestContentFocus(kViewportIdentity);
    return true;
}

bool Hierarchy::ChangeSelectedExpansion(const bool expanded)
{
    if (!m_treeState.searchString.empty())
        return false;
    bool changed = false;
    for (const auto id : m_treeState.selectedIds)
    {
        if (const auto* object = ResolveObject(id); object && !object->GetChildren().empty() && IsExpanded(id) != expanded)
        {
            SetExpanded(id, expanded);
            changed = true;
        }
    }
    if (changed || m_treeState.selectedIds.size() != 1u)
        return changed;

    const auto* active = ResolveObject(m_treeState.lastClickedId);
    if (!active)
        return false;
    if (!expanded && active->GetParent())
    {
        const auto parent = RowIdentity(*active->GetParent());
        if (SelectIdentity(parent))
        {
            EnsureRowVisible(parent);
            RequestContentFocus(kViewportIdentity);
            return true;
        }
    }
    if (expanded && IsExpanded(m_treeState.lastClickedId) && !active->GetChildren().empty())
        return MoveSelection(1);
    return false;
}

void Hierarchy::CollapseAll()
{
    m_treeState.expandedIds.clear();
    m_collapsedScenes = m_sceneHeaders;
}

void Hierarchy::ExpandAll()
{
    m_collapsedScenes.clear();
    for (const auto identity : m_objectIdentities)
        if (const auto* object = ResolveObject(identity); object && !object->GetChildren().empty())
            SetExpanded(identity, true);
}

void Hierarchy::PingIdentity(const uint64_t identity)
{
    m_pingIdentity = identity;
    m_pingUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
    if (const auto* object = ResolveObject(identity))
    {
        for (auto* parent = object->GetParent(); parent; parent = parent->GetParent())
            SetExpanded(RowIdentity(*parent), true);
    }
    EnsureRowVisible(identity);
    InvalidateBuild();
}

bool Hierarchy::IsColumnVisible(const std::string& columnId) const
{
    const HierarchyColumnDesc* desc = nullptr;
    for (const auto& candidate : kHierarchyColumnDescs)
        if (columnId == candidate.id)
            desc = &candidate;
    if (desc == nullptr)
        return false;
    for (const auto& column : m_treeState.columns)
        if (column.id == columnId)
            return column.visible;
    return desc->defaultVisible;
}

void Hierarchy::SetColumnVisible(const std::string& columnId, const bool visible)
{
    float width = 0.0f;
    for (const auto& desc : kHierarchyColumnDescs)
        if (columnId == desc.id)
            width = desc.defaultWidth;
    for (auto& column : m_treeState.columns)
    {
        if (column.id == columnId)
        {
            column.visible = visible;
            return;
        }
    }
    m_treeState.columns.push_back({columnId, visible, width});
}

std::vector<std::string> Hierarchy::GetColumnOrder() const
{
    return EffectiveColumnOrder(m_treeState);
}

void Hierarchy::MoveColumn(const std::string& columnId, const size_t newIndex)
{
    auto order = EffectiveColumnOrder(m_treeState);
    const auto found = std::find(order.begin(), order.end(), columnId);
    if (found == order.end())
        return;
    order.erase(found);
    const auto clamped = std::min(newIndex, order.size());
    order.insert(order.begin() + static_cast<std::ptrdiff_t>(clamped), columnId);
    m_treeState.columnOrder = std::move(order);
}

std::string Hierarchy::BuildQueryString(const std::vector<QueryBlock>& blocks)
{
    std::string result;
    const auto appendTerm = [&result](std::string term) {
        if (term.empty())
            return;
        if (!result.empty())
            result += ' ';
        result += std::move(term);
    };
    const auto quoted = [](const std::string& value) {
        const bool needsQuotes = value.find_first_of(" ,\t*?\"") != std::string::npos;
        return needsQuotes ? "\"" + value + "\"" : value;
    };
    for (const auto& block : blocks)
    {
        if (block.value.empty())
            continue;
        switch (block.kind)
        {
        case 1: appendTerm("t:" + block.value); break;
        case 2: appendTerm("-t:" + block.value); break;
        case 3: appendTerm("-" + quoted(block.value)); break;
        default: appendTerm(quoted(block.value)); break;
        }
    }
    return result;
}

std::string Hierarchy::CurrentStageKey() const
{
    if (Core::ServiceLocator::Contains<Context>())
    {
        const auto& context = Core::ServiceLocator::Get<Context>();
        if (context.activePrefabStage)
        {
            const auto& path = context.activePrefabStage->prefabAssetPath;
            return "prefab:" + (path.empty() ? std::string("stage") : path);
        }
    }
    return "main";
}

void Hierarchy::CaptureStageSnapshot(const std::string& key)
{
    if (key.empty())
        return;
    StageViewSnapshot snapshot;
    snapshot.expandedIds = m_treeState.expandedIds;
    snapshot.collapsedScenes = m_collapsedScenes;
    snapshot.scrollOffset = m_treeState.scrollOffset;
    snapshot.searchString = m_treeState.searchString;
    snapshot.searchMode = m_treeState.searchMode;
    snapshot.sortMode = m_treeState.sortMode;
    snapshot.columns = m_treeState.columns;
    snapshot.columnOrder = m_treeState.columnOrder;
    snapshot.stretchNameColumn = m_treeState.stretchNameColumn;
    m_stageSnapshots[key] = std::move(snapshot);
}

void Hierarchy::RestoreStageSnapshot(const std::string& key)
{
    const auto found = m_stageSnapshots.find(key);
    if (found == m_stageSnapshots.end())
    {
        // A stage not visited yet starts clean (an empty search), except the main stage keeps
        // the persisted state.
        m_treeState.expandedIds.clear();
        m_collapsedScenes.clear();
        m_treeState.scrollOffset = 0.0f;
        m_treeState.searchString.clear();
        m_treeState.searchMode = HierarchySearchMode::All;
        return;
    }
    const auto& snapshot = found->second;
    m_treeState.expandedIds = snapshot.expandedIds;
    m_collapsedScenes = snapshot.collapsedScenes;
    m_treeState.scrollOffset = snapshot.scrollOffset;
    m_treeState.searchString = snapshot.searchString;
    m_treeState.searchMode = snapshot.searchMode;
    m_treeState.sortMode = snapshot.sortMode;
    m_treeState.columns = snapshot.columns;
    m_treeState.columnOrder = snapshot.columnOrder;
    m_treeState.stretchNameColumn = snapshot.stretchNameColumn;
}

void Hierarchy::SavePersistedViewState()
{
    auto& prefs = EditorPrefs::Instance();
    std::string expanded;
    for (const auto id : m_treeState.expandedIds)
    {
        if (!expanded.empty())
            expanded += ',';
        expanded += std::to_string(id);
    }
    prefs.SetString("HierarchyWindow.Expanded", expanded);
    prefs.SetFloat("HierarchyWindow.ScrollOffset", m_treeState.scrollOffset);
    // Search text is intentionally not restored: it is transient window
    // Search text is intentionally not restored: it is transient window state, and restoring a
    // stale filter here would hide rows in an unrelated session (and test).
    prefs.DeleteKey("HierarchyWindow.Search");
    prefs.DeleteKey("HierarchyWindow.SearchMode");
    // Sort mode is likewise session state, not restored (see search above).
    prefs.DeleteKey("HierarchyWindow.SortMode");
    prefs.SetBool("HierarchyWindow.StretchName", m_treeState.stretchNameColumn);
    std::string columns;
    for (const auto& column : m_treeState.columns)
    {
        if (!columns.empty())
            columns += ';';
        columns += column.id + ":" + (column.visible ? "1" : "0") + ":" + std::to_string(column.width);
    }
    prefs.SetString("HierarchyWindow.Columns", columns);
    std::string order;
    for (const auto& columnId : m_treeState.columnOrder)
    {
        if (!order.empty())
            order += ',';
        order += columnId;
    }
    prefs.SetString("HierarchyWindow.ColumnOrder", order);
    prefs.Sync();
}

void Hierarchy::LoadPersistedViewState()
{
    if (m_persistedLoaded)
        return;
    m_persistedLoaded = true;
    auto& prefs = EditorPrefs::Instance();
    if (!prefs.Has("HierarchyWindow.Expanded") && !prefs.Has("HierarchyWindow.Columns"))
        return;
    const auto expanded = prefs.GetString("HierarchyWindow.Expanded", {});
    size_t position = 0;
    while (position < expanded.size())
    {
        const auto comma = expanded.find(',', position);
        const auto token = expanded.substr(position, comma == std::string::npos ? comma : comma - position);
        if (!token.empty())
        {
            try
            {
                m_treeState.expandedIds.insert(std::stoull(token));
            }
            catch (...)
            {
            }
        }
        if (comma == std::string::npos)
            break;
        position = comma + 1u;
    }
    m_treeState.scrollOffset = static_cast<float>(prefs.GetFloat("HierarchyWindow.ScrollOffset", 0.0));
    (void)prefs;
    m_treeState.stretchNameColumn = prefs.GetBool("HierarchyWindow.StretchName", true);
    const auto columns = prefs.GetString("HierarchyWindow.Columns", {});
    size_t columnPosition = 0;
    while (columnPosition < columns.size())
    {
        const auto semi = columns.find(';', columnPosition);
        const auto entry = columns.substr(columnPosition, semi == std::string::npos ? semi : semi - columnPosition);
        const auto firstColon = entry.find(':');
        const auto secondColon = firstColon == std::string::npos ? firstColon : entry.find(':', firstColon + 1u);
        if (firstColon != std::string::npos && secondColon != std::string::npos)
        {
            HierarchyColumnState column;
            column.id = entry.substr(0, firstColon);
            column.visible = entry.substr(firstColon + 1u, secondColon - firstColon - 1u) == "1";
            try
            {
                column.width = std::stof(entry.substr(secondColon + 1u));
            }
            catch (...)
            {
                column.width = 0.0f;
            }
            if (!column.id.empty())
                m_treeState.columns.push_back(std::move(column));
        }
        if (semi == std::string::npos)
            break;
        columnPosition = semi + 1u;
    }
    const auto order = prefs.GetString("HierarchyWindow.ColumnOrder", {});
    size_t orderPosition = 0;
    while (orderPosition < order.size())
    {
        const auto comma = order.find(',', orderPosition);
        const auto token = order.substr(orderPosition, comma == std::string::npos ? comma : comma - orderPosition);
        if (!token.empty())
            m_treeState.columnOrder.push_back(token);
        if (comma == std::string::npos)
            break;
        orderPosition = comma + 1u;
    }
}

std::vector<Engine::GameObject*> Hierarchy::CollectSelectedObjects() const
{
    std::vector<Engine::GameObject*> objects;
    objects.reserve(m_treeState.selectedIds.size());
    for (const auto id : m_treeState.selectedIds)
        if (auto* object = ResolveObject(id))
            objects.push_back(object);
    return objects;
}

Engine::GameObject* Hierarchy::GetDefaultParentObject() const
{
    return ResolveDefaultParent();
}

Engine::GameObject* Hierarchy::ResolveDefaultParent() const
{
    return m_defaultParentIdentity != 0u ? ResolveObject(m_defaultParentIdentity) : nullptr;
}

void Hierarchy::SetExpandedRecursive(const uint64_t identity, const bool expanded)
{
    const auto* root = ResolveObject(identity);
    if (root == nullptr)
        return;
    std::vector<const Engine::GameObject*> pending{root};
    while (!pending.empty())
    {
        const auto* object = pending.back();
        pending.pop_back();
        if (!object->GetChildren().empty())
            SetExpanded(RowIdentity(*object), expanded);
        for (auto* child : object->GetChildren())
            if (child != nullptr)
                pending.push_back(child);
    }
}

void Hierarchy::FrameAndRenameCreated()
{
    if (!HierarchyPreferences::RenameNewObjects())
        return;
    // Frame+rename of a new object goes to the last interacted hierarchy window, so creation
    // from menus renames in the window the user is working in.
    Hierarchy* target = s_lastInteractedHierarchy != nullptr ? s_lastInteractedHierarchy : this;
    target->m_pendingRenameCreated = true;
}

void Hierarchy::CopyCutSelection(const bool cut)
{
    auto objects = CollectSelectedObjects();
    if (objects.empty())
        return;
    const auto roots = GetSceneSelectionRoots(objects);
    if (roots.empty())
        return;
    const bool ok = cut
        ? CutGameObjectsToHierarchyClipboard(roots, UndoScopeFor(*roots.front()))
        : CopyGameObjectsToHierarchyClipboard(roots);
    if (!ok)
    {
        NLS_LOG_WARNING(cut ? "Hierarchy could not cut the selected objects."
                            : "Hierarchy could not copy the selected objects.");
        return;
    }
    InvalidateBuild();
}

void Hierarchy::PasteClipboard(const bool asChild, const bool keepWorldTransform)
{
    if (!Core::ServiceLocator::Contains<EditorUndoService>())
    {
        NLS_LOG_WARNING("Hierarchy: no undo service in the locator; paste was not applied");
        return;
    }
    if (!CanPasteGameObjectsFromClipboard())
        return;
    auto& undoService = Core::ServiceLocator::Get<EditorUndoService>();
    const bool wasCut = GetHierarchyClipboardInfo().isCut;

    Engine::GameObject* active = ResolveObject(m_treeState.lastClickedId);
    if (active == nullptr)
    {
        const auto selected = CollectSelectedObjects();
        active = selected.empty() ? nullptr : selected.front();
    }
    Engine::GameObject* parent = nullptr;
    Engine::GameObject* afterSibling = nullptr;
    Engine::Scene* scene = nullptr;
    if (asChild)
    {
        parent = active != nullptr ? active : ResolveDefaultParent();
        scene = parent != nullptr ? parent->GetScene() : DisplayedScene();
    }
    else if (active != nullptr)
    {
        parent = active->GetParent();
        afterSibling = active;
        scene = active->GetScene();
    }
    else
    {
        parent = ResolveDefaultParent();
        scene = parent != nullptr ? parent->GetScene() : DisplayedScene();
    }
    if (scene == nullptr)
        return;

    if (wasCut)
    {
        std::vector<Engine::GameObject*> cutObjects;
        for (const auto id : m_objectIdentities)
        {
            if (auto* object = ResolveObject(id);
                object != nullptr && IsObjectInHierarchyCutBoard(*object))
                cutObjects.push_back(object);
        }
        ClearHierarchyCutMark();
        if (!cutObjects.empty())
        {
            const auto result = DeleteGameObjects(undoService, cutObjects, UndoScopeFor(*cutObjects.front()));
            if (!result.Succeeded())
                NLS_LOG_WARNING("Hierarchy: cut sources could not be removed before paste: " + result.message);
        }
    }

    const auto result = PasteGameObjectsFromClipboard(
        undoService, *scene, parent, afterSibling, ResolveSceneUndoScope(*scene), keepWorldTransform);
    if (!result.Succeeded())
        NLS_LOG_WARNING("Hierarchy could not paste the clipboard objects: " + result.message);
    InvalidateBuild();
}

void Hierarchy::ClearSelection()
{
    EditorSelectionService::Get().Clear();
    m_treeState.ClearSelection();
    m_acceptSelectionSync = true;
    SyncSelection();
    m_acceptSelectionSync = false;
}

void Hierarchy::SelectAllVisible()
{
    InspectorTargetSet targets;
    targets.targets.reserve(m_visibleRowIdentities.size());
    for (const auto identity : m_visibleRowIdentities)
        if (const auto* object = ResolveObject(identity))
            targets.targets.push_back(InspectorTargetHandle::FromObject(*object, InspectorTargetKind::GameObject));
    EditorSelectionService::Get().SetSelection(std::move(targets));
    m_treeState.SelectAll(m_visibleRowIdentities);
    m_acceptSelectionSync = true;
    SyncSelection();
    m_acceptSelectionSync = false;
}

std::unique_ptr<UI::UIElement> Hierarchy::BuildContent(const float width, const float height)
{
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy");
    Place(*root, 0.0f, 0.0f, width, height, true);
    ApplyPanelSurface(*root);
    root->AddEventListener(UI::UIEventType::KeyDown, [this](UI::UIEvent& event) { HandleKey(event); });

    const auto displayedScenes = DisplayedScenes();
    auto* activeScene = DisplayedScene();
    {
        const auto stageKey = CurrentStageKey();
        if (m_loadedStageKey.empty())
            m_loadedStageKey = stageKey;
        else if (stageKey != m_loadedStageKey)
        {
            CaptureStageSnapshot(m_loadedStageKey);
            RestoreStageSnapshot(stageKey);
            m_loadedStageKey = stageKey;
        }
    }
    const bool searching = !m_treeState.searchString.empty();
    const uint64_t itemsRevision = GetItemsRevision(displayedScenes);
    const bool itemsChanged = m_itemsRevision != itemsRevision;
    if (itemsChanged)
    {
        m_items.clear();
        m_objectIdentities.clear();
        m_sceneHeaders.clear();
        m_sceneByIdentity.clear();
        for (auto* scene : displayedScenes)
        {
            if (!scene)
                continue;
            const auto identity = RowIdentity(*scene);
            m_sceneHeaders.insert(identity);
            m_sceneByIdentity.emplace(identity, scene);
            m_items.push_back({identity, 0u, {}, true, {}, identity, true, true});
            AppendSceneItems(*scene, identity);
        }
        m_itemsRevision = itemsRevision;
    }
    m_sceneHeader = m_items.empty() ? 0u : m_items.front().identity;
    if (activeScene && m_sceneHeaders.contains(RowIdentity(*activeScene)))
        m_sceneHeader = RowIdentity(*activeScene);
    const bool selectionChanged = m_selectionRevision != EditorSelectionService::Get().GetSelection().revision;
    const bool followSelection = selectionChanged && !IsLocked();
    SyncSelection();
    if (followSelection && !searching)
    {
        for (const auto id : m_treeState.selectedIds)
        {
            const auto* object = ResolveObject(id);
            if (object && object->GetScene())
                m_collapsedScenes.erase(RowIdentity(*object->GetScene()));
            for (auto* parent = object ? object->GetParent() : nullptr; parent; parent = parent->GetParent())
            {
                const auto parentId = RowIdentity(*parent);
                if (!m_objectIdentities.contains(parentId))
                    break;
                SetExpanded(parentId, true);
            }
        }
    }
    const auto rowsRevision = GetRowsRevision(itemsRevision);
    if (m_rowsRevision != rowsRevision)
    {
        for (auto& item : m_items)
            if (item.isSceneHeader)
                item.sceneExpanded = searching || !m_collapsedScenes.contains(item.identity);
        m_rows = m_treeState.ProjectRows(m_items);
        m_displayIndexByIdentity.clear();
        m_displayIndexByIdentity.reserve(m_rows.size());
        m_visibleRowIdentities.clear();
        m_visibleRowIdentities.reserve(m_rows.size());
        for (std::size_t index = 0u; index < m_rows.size(); ++index)
        {
            const auto& item = m_items[m_rows[index].itemIndex];
            m_displayIndexByIdentity.emplace(item.identity, index);
            if (!item.isSceneHeader)
                m_visibleRowIdentities.push_back(item.identity);
        }
        m_displayedRowCount = m_rows.size();
        m_searchMatchCount = searching ? m_visibleRowIdentities.size() : 0u;
        m_rowsRevision = rowsRevision;
    }
    const auto& rows = m_rows;
    if (m_pendingRenameCreated)
    {
        m_pendingRenameCreated = false;
        if (m_treeState.selectedIds.size() == 1u &&
            std::find(m_visibleRowIdentities.begin(), m_visibleRowIdentities.end(),
                m_treeState.selectedIds.front()) != m_visibleRowIdentities.end())
        {
            BeginRename(m_treeState.selectedIds.front());
        }
    }

    // Toolbar order: create dropdown, search-mode dropdown (legacy mode only; the new window
    // encodes the mode in the query), the search field itself, the result count, then the sort
    // dropdown.
    auto create = std::make_unique<UI::Button>("hierarchy-create");
    create->SetText("+");
    create->SetTooltip("Create new GameObject");
    ApplyPanelControl(*create);
    Place(*create, 4.0f, 3.0f, 26.0f, 20.0f);
    create->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event) {
        if (m_contextMenuIdentity == kCreateMenuIdentity)
        {
            CloseContextMenu();
        }
        else
        {
            CloseContextMenu();
            m_contextMenuBackground = true;
            m_contextMenuIdentity = kCreateMenuIdentity;
            m_contextMenuAnchor = {30.0f, kSearchHeight};
        }
        event.StopPropagation();
    });
    root->AddChild(std::move(create));

    const bool showModeDropdown =
        HierarchyPreferences::UseLegacyHierarchy() || !HierarchyPreferences::UseQueryBuilder();
    float toolbarX = 34.0f;
    if (showModeDropdown)
    {
        auto mode = std::make_unique<UI::Dropdown>("hierarchy-search-mode");
        UI::DropdownOptions modeOptions;
        modeOptions.items = {"All", "Name", "Type"};
        modeOptions.selected = static_cast<int32_t>(m_treeState.searchMode);
        modeOptions.visibleRowCount = 3u;
        (void)mode->Synchronize(modeOptions);
        Place(*mode, toolbarX, 3.0f, 54.0f, 20.0f);
        mode->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
            const auto selectedMode = static_cast<const UI::Dropdown&>(*event.target).GetSelected();
            if (selectedMode >= static_cast<int32_t>(HierarchySearchMode::All) &&
                selectedMode <= static_cast<int32_t>(HierarchySearchMode::Type))
                SetSearchMode(static_cast<HierarchySearchMode>(selectedMode));
        });
        root->AddChild(std::move(mode));
        toolbarX += 58.0f;
    }

    const bool showQueryBuilderButton =
        HierarchyPreferences::UseQueryBuilder() && !HierarchyPreferences::UseLegacyHierarchy();
    if (showQueryBuilderButton)
    {
        auto filterButton = std::make_unique<UI::Button>("hierarchy-query-builder-toggle");
        filterButton->SetText("Filter");
        filterButton->SetTooltip("Toggle query builder");
        ApplyPanelControl(*filterButton, m_queryBuilderOpen);
        Place(*filterButton, toolbarX, 3.0f, 44.0f, 20.0f);
        filterButton->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event) {
            m_queryBuilderOpen = !m_queryBuilderOpen;
            if (m_queryBuilderOpen)
                m_queryBlocksSeeded = false;
            event.StopPropagation();
        });
        root->AddChild(std::move(filterButton));
        toolbarX += 48.0f;
    }

    const float sortWidth = 78.0f;
    const float sortX = std::max(toolbarX, width - 4.0f - sortWidth);
    const float countWidth = searching ? 30.0f : 0.0f;
    const float countX = sortX - (searching ? countWidth + 4.0f : 0.0f);

    auto search = std::make_unique<UI::TextField>("hierarchy-search");
    search->SetIdentity(UI::kTreeSearchFieldIdentity);
    UI::TextFieldOptions searchOptions;
    searchOptions.placeholder = "Search Hierarchy";
    searchOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
    search->Synchronize(m_treeState.searchString, searchOptions);
    Place(*search, toolbarX, 3.0f, std::max(1.0f, countX - toolbarX - 4.0f), 20.0f);
    ApplyPanelSearchField(*search);
    search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
        SetSearchText(static_cast<const UI::TextField&>(*event.target).GetEditBuffer());
    });
    root->AddChild(std::move(search));

    if (searching)
    {
        auto countLabel = std::make_unique<UI::Label>("hierarchy-search-count");
        countLabel->SetText(std::to_string(m_searchMatchCount));
        countLabel->SetTooltip("Search results");
        countLabel->SetInteractive(false);
        Place(*countLabel, countX, 3.0f, countWidth, 20.0f);
        root->AddChild(std::move(countLabel));
    }

    {
        auto sort = std::make_unique<UI::Dropdown>("hierarchy-sort-mode");
        UI::DropdownOptions sortOptions;
        sortOptions.items = {"Child Order", "Alphabetical"};
        sortOptions.selected = static_cast<int32_t>(m_treeState.sortMode);
        sortOptions.visibleRowCount = 2u;
        (void)sort->Synchronize(sortOptions);
        sort->SetTooltip("Hierarchy sorting method");
        Place(*sort, sortX, 3.0f, sortWidth, 20.0f);
        sort->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
            const auto selectedMode = static_cast<const UI::Dropdown&>(*event.target).GetSelected();
            if (selectedMode >= 0 && selectedMode <= 1)
            {
                SetSortMode(static_cast<HierarchySortMode>(selectedMode));
                SavePersistedViewState();
            }
        });
        root->AddChild(std::move(sort));
    }

    if (m_queryBuilderOpen && showQueryBuilderButton && !m_queryBlocksSeeded)
    {
        m_queryBlocks.clear();
        const auto seedTerms = ParseHierarchySearchTerms(m_treeState.searchString, m_treeState.searchMode);
        for (const auto& name : seedTerms.names)
            m_queryBlocks.push_back({0, name});
        for (const auto& type : seedTerms.types)
            m_queryBlocks.push_back({1, type});
        for (const auto& type : seedTerms.excludeTypes)
            m_queryBlocks.push_back({2, type});
        for (const auto& name : seedTerms.excludeNames)
            m_queryBlocks.push_back({3, name});
        m_queryBlocksSeeded = true;
    }
    const float builderH = (m_queryBuilderOpen && showQueryBuilderButton)
        ? 2.0f + (static_cast<float>(m_queryBlocks.size()) + 1.0f) * 22.0f
        : 0.0f;
    const auto* pathObject = m_treeState.searchString.empty() ? nullptr : ResolveObject(m_treeState.lastClickedId);
    Engine::Scene* stageScene = nullptr;
    const PrefabStageState* prefabStage = nullptr;
    if (Core::ServiceLocator::Contains<Context>())
    {
        const auto& context = Core::ServiceLocator::Get<Context>();
        if (context.activePrefabStage && context.activePrefabStage->stageScene)
        {
            prefabStage = &context.activePrefabStage.value();
            stageScene = context.activePrefabStage->stageScene.get();
        }
    }
    const float stageHeaderH = prefabStage != nullptr ? kStageHeaderHeight : 0.0f;
    const bool showColumnHeader = !HierarchyPreferences::UseLegacyHierarchy();
    const float columnHeaderH = showColumnHeader ? kColumnHeaderHeight : 0.0f;
    const float pathHeight = pathObject && height > kSearchHeight + builderH + stageHeaderH + columnHeaderH + kPathHeight + kRowHeight
        ? kPathHeight
        : 0.0f;
    m_viewport = {0.0f, kSearchHeight + builderH + stageHeaderH + columnHeaderH, width,
        std::max(0.0f, height - kSearchHeight - builderH - stageHeaderH - columnHeaderH - pathHeight)};
    const auto columnWidthFor = [this](const char* id, const float fallback) {
        for (const auto& column : m_treeState.columns)
            if (column.id == id && column.width > 0.0f)
                return column.width;
        return fallback;
    };
    const auto descriptorWidth = [](const std::string& id) {
        for (const auto& desc : kHierarchyColumnDescs)
            if (id == desc.id)
                return desc.defaultWidth;
        return 100.0f;
    };
    const auto columnOrderNow = EffectiveColumnOrder(m_treeState);
    const float contentHeight = static_cast<float>(rows.size()) * kRowHeight;
    const bool needsScrollbar = contentHeight > m_viewport.height + 1.0f && m_viewport.height > 0.0f;
    const float rowWidth = std::max(1.0f, width - (needsScrollbar ? kScrollbarWidth : 0.0f));
    float fixedColumnsW = 0.0f;
    for (const auto& columnId : columnOrderNow)
    {
        if (columnId != "Name" && IsColumnVisible(columnId))
            fixedColumnsW += columnWidthFor(columnId.c_str(), descriptorWidth(columnId));
    }
    const float nameColumnAvailable = std::max(1.0f, rowWidth - fixedColumnsW);
    const float nameColumnWanted = m_treeState.stretchNameColumn
        ? nameColumnAvailable
        : std::min(nameColumnAvailable, columnWidthFor("Name", 200.0f));
    auto& columnLayouts = m_columnLayouts;
    columnLayouts.clear();
    {
        float cursorX = 0.0f;
        for (const auto& columnId : columnOrderNow)
        {
            if (columnId == "Name")
            {
                columnLayouts.push_back({columnId, cursorX, nameColumnWanted, true});
                cursorX += nameColumnWanted;
            }
            else if (IsColumnVisible(columnId))
            {
                const float w = columnWidthFor(columnId.c_str(), descriptorWidth(columnId));
                columnLayouts.push_back({columnId, cursorX, w, true});
                cursorX += w;
            }
            else
            {
                columnLayouts.push_back({columnId, cursorX, 0.0f, false});
            }
        }
    }
    const float visibilityX = GetColumnLayout("Visibility").x;
    const float pickingX = GetColumnLayout("Picking").x;
    const float visibilityW = GetColumnLayout("Visibility").width;
    const float pickingW = GetColumnLayout("Picking").width;
    const float activeW = GetColumnLayout("Active").width;
    const float tagW = GetColumnLayout("Tag").width;
    const float layerW = GetColumnLayout("Layer").width;
    const float staticW = GetColumnLayout("Static").width;
    const float nameColumnX = GetColumnLayout("Name").x;
    const float nameColumnW = GetColumnLayout("Name").width;
    const float activeX = GetColumnLayout("Active").x;
    const float tagX = GetColumnLayout("Tag").x;
    const float layerX = GetColumnLayout("Layer").x;
    const float staticX = GetColumnLayout("Static").x;

    if (prefabStage != nullptr && stageScene != nullptr)
    {
        auto stageBar = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy-stage-header");
        stageBar->AddClass("editor-stage-header");
        stageBar->SetInteractive(true);
        Place(*stageBar, 0.0f, kSearchHeight + builderH, width, stageHeaderH, true);
        auto back = std::make_unique<UI::Button>("hierarchy-stage-back");
        back->SetText("<");
        back->SetTooltip("Back");
        ApplyPanelControl(*back);
        Place(*back, 2.0f, 2.0f, 22.0f, stageHeaderH - 4.0f);
        back->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event) {
            if (Core::ServiceLocator::Contains<EditorActions>())
                static_cast<void>(Core::ServiceLocator::Get<EditorActions>().CloseActivePrefabStage(true));
            event.StopPropagation();
        });
        stageBar->AddChild(std::move(back));
        auto stageTitle = std::make_unique<UI::Label>("hierarchy-stage-title");
        stageTitle->SetText(SceneHeaderTitle(*stageScene));
        {
            auto style = stageTitle->GetStyle();
            style.fontWeight = 700u;
            stageTitle->SetStyle(style);
        }
        stageTitle->SetInteractive(true);
        stageTitle->SetTooltip(prefabStage->prefabAssetPath);
        Place(*stageTitle, 28.0f, 2.0f, std::max(1.0f, width - 60.0f), stageHeaderH - 4.0f);
        const auto stagePath = prefabStage->prefabAssetPath;
        stageTitle->AddEventListener(UI::UIEventType::Click, [stagePath](UI::UIEvent&) {
            if (!stagePath.empty() && Core::ServiceLocator::Contains<EditorActions>())
                static_cast<void>(Core::ServiceLocator::Get<EditorActions>().PingAsset(stagePath));
        });
        stageBar->AddChild(std::move(stageTitle));
        auto stageOptions = std::make_unique<UI::Label>("hierarchy-stage-options");
        stageOptions->SetText("...");
        stageOptions->SetInteractive(true);
        Place(*stageOptions, std::max(28.0f, width - 26.0f), 2.0f, 24.0f, stageHeaderH - 4.0f);
        const auto stageIdentity = RowIdentity(*stageScene);
        stageOptions->AddEventListener(UI::UIEventType::Click, [this, stageIdentity](UI::UIEvent& event) {
            CloseContextMenu();
            m_contextMenuBackground = false;
            m_contextMenuIdentity = stageIdentity;
            m_contextMenuAnchor = {event.position.x, event.position.y};
            event.StopPropagation();
        });
        stageBar->AddChild(std::move(stageOptions));
        root->AddChild(std::move(stageBar));
    }

    if (builderH > 0.0f)
    {
        auto builderBar = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy-query-builder");
        builderBar->AddClass("editor-panel-toolbar");
        builderBar->SetInteractive(true);
        Place(*builderBar, 0.0f, kSearchHeight, width, builderH, true);
        auto builderLabel = std::make_unique<UI::Label>("hierarchy-query-builder-label");
        builderLabel->SetText("Query:");
        builderLabel->SetInteractive(false);
        Place(*builderLabel, 4.0f, 2.0f, 44.0f, 20.0f);
        builderBar->AddChild(std::move(builderLabel));

        const std::array<const char*, 4> kindItems {"Text", "Type (t:)", "Exclude Type (-t:)", "Exclude Name (-)"};
        float rowY = 2.0f;
        for (size_t blockIndex = 0; blockIndex < m_queryBlocks.size(); ++blockIndex)
        {
            const auto& block = m_queryBlocks[blockIndex];
            auto kindDropdown = std::make_unique<UI::Dropdown>("hierarchy-query-block-kind");
            kindDropdown->SetIdentity(QueryBlockControlIdentity(blockIndex, QueryBlockControl::Kind));
            UI::DropdownOptions kindOptions;
            kindOptions.items.assign(kindItems.begin(), kindItems.end());
            kindOptions.selected = block.kind;
            kindOptions.visibleRowCount = 4u;
            (void)kindDropdown->Synchronize(kindOptions);
            Place(*kindDropdown, 52.0f, rowY, 120.0f, 20.0f);
            kindDropdown->AddEventListener(UI::UIEventType::ValueChanged, [this, blockIndex](UI::UIEvent& event) {
                const auto selected = static_cast<const UI::Dropdown&>(*event.target).GetSelected();
                if (selected >= 0 && selected <= 3 && blockIndex < m_queryBlocks.size())
                {
                    m_queryBlocks[blockIndex].kind = static_cast<int>(selected);
                    SetSearchText(BuildQueryString(m_queryBlocks));
                }
                event.StopPropagation();
            });
            builderBar->AddChild(std::move(kindDropdown));

            auto valueField = std::make_unique<UI::TextField>("hierarchy-query-block-value");
            valueField->SetIdentity(QueryBlockControlIdentity(blockIndex, QueryBlockControl::Value));
            UI::TextFieldOptions valueOptions;
            valueOptions.placeholder = block.kind == 0 || block.kind == 3 ? "Name text" : "Component type";
            valueOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
            valueField->Synchronize(block.value, valueOptions);
            Place(*valueField, 176.0f, rowY, std::max(1.0f, width - 176.0f - 30.0f), 20.0f);
            ApplyPanelSearchField(*valueField);
            valueField->AddEventListener(UI::UIEventType::ValueChanged, [this, blockIndex](UI::UIEvent& event) {
                if (blockIndex < m_queryBlocks.size())
                {
                    m_queryBlocks[blockIndex].value =
                        static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
                    SetSearchText(BuildQueryString(m_queryBlocks));
                }
            });
            builderBar->AddChild(std::move(valueField));

            auto removeButton = std::make_unique<UI::Button>("hierarchy-query-block-remove");
            removeButton->SetIdentity(QueryBlockControlIdentity(blockIndex, QueryBlockControl::Remove));
            removeButton->SetText("x");
            removeButton->SetTooltip("Remove filter block");
            ApplyPanelControl(*removeButton);
            Place(*removeButton, width - 28.0f, rowY, 24.0f, 20.0f);
            removeButton->AddEventListener(UI::UIEventType::Click, [this, blockIndex](UI::UIEvent& event) {
                if (blockIndex < m_queryBlocks.size())
                {
                    m_queryBlocks.erase(m_queryBlocks.begin() + static_cast<std::ptrdiff_t>(blockIndex));
                    SetSearchText(BuildQueryString(m_queryBlocks));
                }
                event.StopPropagation();
            });
            builderBar->AddChild(std::move(removeButton));
            rowY += 22.0f;
        }

        auto addDropdown = std::make_unique<UI::Dropdown>("hierarchy-query-block-add");
        UI::DropdownOptions addOptions;
        addOptions.items = {"+ Add block", "Text", "Type (t:)", "Exclude Type (-t:)", "Exclude Name (-)"};
        addOptions.selected = 0;
        addOptions.visibleRowCount = 5u;
        (void)addDropdown->Synchronize(addOptions);
        Place(*addDropdown, 52.0f, rowY, 150.0f, 20.0f);
        addDropdown->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
            const auto selected = static_cast<const UI::Dropdown&>(*event.target).GetSelected();
            if (selected >= 1 && selected <= 4)
            {
                m_queryBlocks.push_back({static_cast<int>(selected - 1), {}});
                m_queryBlocksSeeded = true;
                InvalidateBuild();
            }
            event.StopPropagation();
        });
        builderBar->AddChild(std::move(addDropdown));
        root->AddChild(std::move(builderBar));
    }

    if (showColumnHeader)
    {
        auto header = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy-column-header");
        header->AddClass("editor-column-header");
        header->SetInteractive(true);
        Place(*header, 0.0f, kSearchHeight + builderH + stageHeaderH, rowWidth, columnHeaderH, true);
        header->AddEventListener(UI::UIEventType::ContextMenu, [this](UI::UIEvent& event) {
            CloseContextMenu();
            m_columnMenuOpen = true;
            m_contextMenuBackground = false;
            m_contextMenuIdentity = kColumnMenuIdentity;
            m_contextMenuAnchor = {event.position.x, event.position.y};
            event.StopPropagation();
        });
        {
            struct ResizeBorder { std::string id; float right; float minW; float maxW; float currentW; };
            std::vector<ResizeBorder> borders;
            for (const auto& layout : columnLayouts)
            {
                if (!layout.visible)
                    continue;
                const bool utility = layout.id == "Visibility" || layout.id == "Picking";
                const bool name = layout.id == "Name";
                borders.push_back({layout.id.c_str(), layout.x + layout.width,
                    utility ? 12.0f : (name ? 60.0f : 48.0f),
                    utility ? 48.0f : (name ? 4000.0f : 400.0f), layout.width});
            }
            header->AddEventListener(UI::UIEventType::PointerDown, [this, borders, columnLayouts](UI::UIEvent& event) {
                for (const auto& border : borders)
                {
                    if (std::abs(event.position.x - border.right) <= 5.0f)
                    {
                        m_columnResizeId = border.id;
                        m_columnResizeStartX = event.position.x;
                        m_columnResizeStartW = border.currentW;
                        event.requestPointerCapture = true;
                        event.StopPropagation();
                        return;
                    }
                }
                // Not on a resize border: start a column reorder drag.
                for (const auto& layout : columnLayouts)
                {
                    if (layout.visible && event.position.x >= layout.x &&
                        event.position.x < layout.x + layout.width)
                    {
                        m_columnDragId = layout.id;
                        m_columnResizeStartX = event.position.x;
                        event.requestPointerCapture = true;
                        event.StopPropagation();
                        return;
                    }
                }
            });
            header->AddEventListener(UI::UIEventType::PointerMove, [this, borders, columnLayouts](UI::UIEvent& event) {
                if (!m_columnDragId.empty())
                {
                    // Live reorder: when the pointer crosses another visible
                    // column's center, move the dragged column there.
                    const auto order = EffectiveColumnOrder(m_treeState);
                    const auto currentIt = std::find(order.begin(), order.end(), m_columnDragId);
                    if (currentIt != order.end())
                    {
                        const auto currentIndex = static_cast<size_t>(currentIt - order.begin());
                        size_t targetIndex = currentIndex;
                        for (size_t i = 0; i < columnLayouts.size(); ++i)
                        {
                            const auto& layout = columnLayouts[i];
                            if (!layout.visible)
                                continue;
                            if (event.position.x < layout.x + layout.width * 0.5f)
                            {
                                targetIndex = i;
                                break;
                            }
                            targetIndex = i;
                        }
                        if (targetIndex != currentIndex)
                            MoveColumn(m_columnDragId, targetIndex);
                    }
                    event.StopPropagation();
                    return;
                }
                if (m_columnResizeId.empty())
                    return;
                float minW = 48.0f;
                float maxW = 400.0f;
                for (const auto& border : borders)
                {
                    if (m_columnResizeId == border.id)
                    {
                        minW = border.minW;
                        maxW = border.maxW;
                        break;
                    }
                }
                const float newW = std::clamp(
                    m_columnResizeStartW + (event.position.x - m_columnResizeStartX), minW, maxW);
                bool found = false;
                for (auto& column : m_treeState.columns)
                {
                    if (column.id == m_columnResizeId)
                    {
                        column.width = newW;
                        found = true;
                        break;
                    }
                }
                if (!found)
                {
                    m_treeState.columns.push_back(
                        {m_columnResizeId, m_columnResizeId == "Name" ? true : IsColumnVisible(m_columnResizeId), newW});
                }
                if (m_columnResizeId == "Name")
                    m_treeState.stretchNameColumn = false;
                event.StopPropagation();
            });
            header->AddEventListener(UI::UIEventType::PointerUp, [this](UI::UIEvent& event) {
                if (!m_columnDragId.empty())
                {
                    m_columnDragId.clear();
                    SavePersistedViewState();
                    event.StopPropagation();
                    return;
                }
                if (!m_columnResizeId.empty())
                {
                    m_columnResizeId.clear();
                    SavePersistedViewState();
                    event.StopPropagation();
                }
            });
        }
        const auto addHeaderLabel = [&header](const char* name, const char* text, const float x, const float w,
            const char* tooltip) {
            if (w <= 0.0f)
                return;
            auto label = std::make_unique<UI::Label>(name);
            label->SetText(text);
            label->AddClass("editor-column-header");
            if (tooltip != nullptr && tooltip[0] != '\0')
                label->SetTooltip(tooltip);
            label->SetInteractive(false);
            Place(*label, x, 0.0f, w, kColumnHeaderHeight);
            header->AddChild(std::move(label));
        };
        addHeaderLabel("hierarchy-column-visibility", "", visibilityX + 2.0f, visibilityW,
            "Change visibility of a scene object");
        addHeaderLabel("hierarchy-column-picking", "", pickingX + 2.0f, pickingW,
            "Change picking of a scene object");
        if (m_iconPainter != nullptr)
        {
            if (visibilityW > 0.0f)
            {
                if (auto icon = m_iconPainter->MakeIconElement("hierarchy-column-visibility-icon",
                        IconId{"editor.icon.toolbar.visibility"}, {14.0f, 14.0f}, IconState::Normal))
                {
                    Place(*icon, visibilityX + 3.0f, 3.0f, 14.0f, 14.0f);
                    header->AddChild(std::move(icon));
                }
            }
            if (pickingW > 0.0f)
            {
                if (auto icon = m_iconPainter->MakeIconElement("hierarchy-column-picking-icon",
                        IconId{"editor.icon.toolbar.picking"}, {14.0f, 14.0f}, IconState::Normal))
                {
                    Place(*icon, pickingX + 3.0f, 3.0f, 14.0f, 14.0f);
                    header->AddChild(std::move(icon));
                }
            }
        }
        addHeaderLabel("hierarchy-column-name", "Name", nameColumnX + 4.0f, nameColumnW, nullptr);
        addHeaderLabel("hierarchy-column-active", "Active", activeX + 4.0f, activeW, nullptr);
        addHeaderLabel("hierarchy-column-tag", "Tag", tagX + 4.0f, tagW, "GameObject Tag");
        addHeaderLabel("hierarchy-column-layer", "Layer", layerX + 4.0f, layerW, "GameObject Layer");
        addHeaderLabel("hierarchy-column-static", "Static", staticX + 4.0f, staticW, "Is GameObject Static");
        root->AddChild(std::move(header));
    }
    SetScrollOffset(GetScrollOffset());
    if (followSelection)
        EnsureRowVisible(m_treeState.lastClickedId);
    if (m_renameIdentity && std::find(m_visibleRowIdentities.begin(), m_visibleRowIdentities.end(), m_renameIdentity) ==
        m_visibleRowIdentities.end())
        EndRename(false);
    m_drawnScrollOffset = GetScrollOffset();

    auto viewport = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy-rows");
    viewport->SetIdentity(kViewportIdentity);
    viewport->SetInteractive(true);
    viewport->SetFocusable(true);
    Place(*viewport, 0.0f, m_viewport.y, rowWidth, m_viewport.height, true);
    const UI::UIScrollRange scrollRange{contentHeight, m_viewport.height};
    UI::BindVerticalScroll(*viewport, scrollRange, m_treeState.scrollOffset, kRowHeight * 3.0f, [this](UI::UIElement&)
                           {
        if (m_renameIdentity)
            EndRename(true); });
    viewport->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event) {
        if (event.target == event.currentTarget)
            ClearSelection();
    });
    viewport->AddEventListener(UI::UIEventType::ContextMenu, [this](UI::UIEvent& event) {
        if (OpenContextMenuAt(event.position.x, event.position.y))
            event.StopPropagation();
    });

    PopulateViewport(*viewport);
    root->AddChild(std::move(viewport));
    if (needsScrollbar)
    {
        auto scrollbar = std::make_unique<UI::Scroller>("hierarchy-scrollbar");
        scrollbar->SetDirection(UI::UISliderDirection::Vertical);
        // A Scroller starts hidden until BindScrollView reveals it; this bar is driven manually.
        scrollbar->SetVisible(true);
        scrollbar->SetPageSize(m_viewport.height / contentHeight);
        const float maxOffset = scrollRange.Maximum();
        scrollbar->SetFieldValue(maxOffset > 0.0f ? m_drawnScrollOffset / maxOffset : 0.0f);
        scrollbar->OnValueChanged = [this, maxOffset](float value)
        {
            if (maxOffset > 0.0f && value != GetScrollOffset() / maxOffset)
                SetScrollOffset(value * maxOffset);
        };
        Place(*scrollbar, width - kScrollbarWidth, m_viewport.y, kScrollbarWidth, m_viewport.height);
        root->AddChild(std::move(scrollbar));
    }
    if (pathHeight > 0.0f)
    {
        std::vector<std::string_view> segments;
        for (auto* object = pathObject; object && m_objectIdentities.contains(RowIdentity(*object)); object = object->GetParent())
            segments.push_back(object->GetName());
        std::string path;
        for (auto it = segments.rbegin(); it != segments.rend(); ++it)
        {
            if (!path.empty())
                path += " / ";
            path += *it;
        }
        auto label = std::make_unique<UI::Label>("hierarchy-search-path");
        if (m_treeState.selectedIds.size() > 1u)
            label->SetText(std::to_string(m_treeState.selectedIds.size()) + " objects selected");
        else
            label->SetText("Path: " + std::move(path));
        Place(*label, 8.0f, height - pathHeight, std::max(1.0f, width - 16.0f), pathHeight);
        root->AddChild(std::move(label));
    }
    if (!m_contextMenuHosted && m_contextMenuIdentity != 0u && !IsContextMenuOpen())
        BuildOpenContextMenu({}, {width, height});
    if (!m_contextMenuHosted && IsContextMenuOpen())
    {
        auto element = std::make_unique<UI::GenericMenuElement>(*m_contextMenuControl, "hierarchy-context-menu");
        Place(*element, 0.0f, 0.0f, width, height);
        element->Tick();
        element->SetClosedHandler([this]
                                  { CloseContextMenu(); });
        root->AddChild(std::move(element));
    }
    return root;
}

void Hierarchy::UpdateContent(UI::UIElement& root, float, float)
{
    if (m_drawnScrollOffset == GetScrollOffset())
        return;
    auto* viewport = root.FindByName("hierarchy-rows");
    auto* scrollbar = dynamic_cast<UI::Scroller*>(root.FindByName("hierarchy-scrollbar"));
    if (!viewport || !scrollbar || m_renameIdentity || m_cellEditIdentity || m_dragging || m_externalAssetDrag || IsContextMenuOpen())
    {
        MarkContentDirty();
        return;
    }

    m_drawnScrollOffset = GetScrollOffset();
    PopulateViewport(*viewport);
    const float maxOffset = UI::UIScrollRange{static_cast<float>(m_displayedRowCount) * kRowHeight, m_viewport.height}.Maximum();
    scrollbar->SetFieldValue(maxOffset > 0.0f ? m_drawnScrollOffset / maxOffset : 0.0f);
}

const Hierarchy::ColumnLayout& Hierarchy::GetColumnLayout(const std::string_view id) const
{
    for (const auto& layout : m_columnLayouts)
        if (layout.id == id)
            return layout;
    static const ColumnLayout hidden;
    return hidden;
}

void Hierarchy::PopulateViewport(UI::UIElement& viewport)
{
    const float rowWidth = viewport.GetAuthoredLayout().size.x;
    const auto& visibilityColumn = GetColumnLayout("Visibility");
    const auto& pickingColumn = GetColumnLayout("Picking");
    const auto& nameColumn = GetColumnLayout("Name");
    const auto& activeColumn = GetColumnLayout("Active");
    const auto& tagColumn = GetColumnLayout("Tag");
    const auto& layerColumn = GetColumnLayout("Layer");
    const auto& staticColumn = GetColumnLayout("Static");
    const float utilityW = nameColumn.x;
    const bool searching = !m_treeState.searchString.empty();
    auto* activeScene = DisplayedScene();
    const auto& rows = m_rows;
    const auto& items = m_items;
    auto* sceneView = Core::ServiceLocator::Contains<EditorActions>()
        ? Core::ServiceLocator::Get<EditorActions>().GetPanelsManager().TryGetPanelAs<SceneView>("Scene View")
        : nullptr;
    const std::unordered_set<uint64_t> selected(m_treeState.selectedIds.begin(), m_treeState.selectedIds.end());
    const auto visibleRows = UI::UIVisibleRows::Calculate(rows.size(), kRowHeight, m_drawnScrollOffset, m_viewport.height);
    const auto first = visibleRows.first;
    const auto end = visibleRows.end;
    const auto& children = viewport.GetChildren();
    for (size_t index = children.size(); index > 0u; --index)
    {
        auto& row = *children[index - 1u];
        const auto previous = m_displayIndexByIdentity.find(row.GetIdentity());
        if (previous == m_displayIndexByIdentity.end() || previous->second < first || previous->second >= end || m_sceneHeaders.contains(row.GetIdentity()))
            viewport.RemoveChild(row);
    }
    size_t insertionIndex = 0u;
    const auto addSceneHeader = [&](const HierarchyTreeItem& item, const float y)
    {
        auto* headerScene = ResolveSceneHeader(item.identity);
        if (!headerScene)
            return;
        auto header = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy-scene");
        header->SetIdentity(item.identity);
        header->SetInteractive(true);
        Place(*header, 0.0f, y, rowWidth, kRowHeight, true);
        const bool rootDrop = m_dropTarget.placement == DropPlacement::SceneRoot && m_dropTarget.identity == item.identity;
        const bool activeHeader = headerScene == activeScene;
        // The selection colour belongs to the selection, not to "this is the active scene": an always-blue
        // header reads as a selected object and makes the real selection look wrong in a screenshot. The
        // active scene is still marked, but with a quieter class of its own.
        ApplyPanelRow(*header, selected.contains(item.identity), rootDrop);
        header->AddClass("editor-scene-header");
        if (activeHeader)
            header->AddClass("editor-scene-header--active");
        for (const auto& [barX, barW] : {std::pair{visibilityColumn.x, visibilityColumn.width}, std::pair{pickingColumn.x, pickingColumn.width}})
        {
            if (barW <= 0.0f)
                continue;
            auto utilityBar = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy-scene-utility-bar");
            utilityBar->AddClass("editor-utility-bar");
            utilityBar->SetInteractive(false);
            Place(*utilityBar, barX, 0.0f, barW, kRowHeight);
            header->AddChild(std::move(utilityBar));
        }
        if (sceneView != nullptr)
        {
            const auto sceneObjects = headerScene->GetGameObjects();
            if (visibilityColumn.width > 0.0f)
            {
                bool allHidden = true;
                for (auto* sceneObject : sceneObjects)
                {
                    if (sceneObject && !sceneView->IsObjectHidden(*sceneObject))
                    {
                        allHidden = false;
                        break;
                    }
                }
                auto eye = std::make_unique<UI::Button>("hierarchy-scene-visibility");
                eye->SetIdentity(RowControlIdentity(item.identity, RowControl::Visibility));
                eye->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
                eye->SetTooltip("Change visibility of a scene object");
                Place(*eye, visibilityColumn.x, 1.0f, visibilityColumn.width, kRowHeight - 2.0f);
                if (m_iconPainter)
                {
                    auto icon = m_iconPainter->MakeIconElement("hierarchy-scene-visibility-icon",
                        IconId{allHidden ? "editor.icon.toolbar.visibility.off" : "editor.icon.toolbar.visibility"},
                        {14.0f, 14.0f}, IconState::Normal);
                    if (icon)
                    {
                        icon->SetIdentity(RowControlIdentity(item.identity, RowControl::VisibilityIcon));
                        Place(*icon, 1.0f, 1.0f, 14.0f, 14.0f);
                        eye->AddChild(std::move(icon));
                    }
                }
                const auto sceneIdentity = item.identity;
                eye->AddEventListener(UI::UIEventType::Click, [this, sceneIdentity](UI::UIEvent& event) {
                    if (!Core::ServiceLocator::Contains<EditorActions>())
                        return;
                    auto* view = Core::ServiceLocator::Get<EditorActions>().GetPanelsManager()
                        .TryGetPanelAs<SceneView>("Scene View");
                    auto* targetScene = ResolveSceneHeader(sceneIdentity);
                    if (view == nullptr || targetScene == nullptr)
                        return;
                    bool anyVisible = false;
                    for (auto* sceneObject : targetScene->GetGameObjects())
                        if (sceneObject && !view->IsObjectHidden(*sceneObject))
                            anyVisible = true;
                    for (auto* sceneObject : targetScene->GetGameObjects())
                        if (sceneObject)
                            view->SetObjectVisibility(*sceneObject, !anyVisible, false);
                    event.StopPropagation();
                });
                header->AddChild(std::move(eye));
            }
            if (pickingColumn.width > 0.0f)
            {
                bool allDisabled = true;
                for (auto* sceneObject : sceneObjects)
                {
                    if (sceneObject && !sceneView->IsObjectPickingDisabledSelf(*sceneObject))
                    {
                        allDisabled = false;
                        break;
                    }
                }
                auto hand = std::make_unique<UI::Button>("hierarchy-scene-picking");
                hand->SetIdentity(RowControlIdentity(item.identity, RowControl::Picking));
                hand->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
                hand->SetTooltip("Change picking of a scene object");
                Place(*hand, pickingColumn.x, 1.0f, pickingColumn.width, kRowHeight - 2.0f);
                if (m_iconPainter)
                {
                    auto icon = m_iconPainter->MakeIconElement("hierarchy-scene-picking-icon",
                        IconId{allDisabled ? "editor.icon.toolbar.picking.off" : "editor.icon.toolbar.picking"},
                        {14.0f, 14.0f}, IconState::Normal);
                    if (icon)
                    {
                        icon->SetIdentity(RowControlIdentity(item.identity, RowControl::PickingIcon));
                        Place(*icon, 1.0f, 1.0f, 14.0f, 14.0f);
                        hand->AddChild(std::move(icon));
                    }
                }
                const auto sceneIdentity = item.identity;
                hand->AddEventListener(UI::UIEventType::Click, [this, sceneIdentity](UI::UIEvent& event) {
                    if (!Core::ServiceLocator::Contains<EditorActions>())
                        return;
                    auto* view = Core::ServiceLocator::Get<EditorActions>().GetPanelsManager()
                        .TryGetPanelAs<SceneView>("Scene View");
                    auto* targetScene = ResolveSceneHeader(sceneIdentity);
                    if (view == nullptr || targetScene == nullptr)
                        return;
                    bool anyEnabled = false;
                    for (auto* sceneObject : targetScene->GetGameObjects())
                        if (sceneObject && !view->IsObjectPickingDisabledSelf(*sceneObject))
                            anyEnabled = true;
                    for (auto* sceneObject : targetScene->GetGameObjects())
                        if (sceneObject)
                            view->SetObjectPicking(*sceneObject, !anyEnabled, false);
                    event.StopPropagation();
                });
                header->AddChild(std::move(hand));
            }
        }
        auto fold = std::make_unique<UI::Button>("hierarchy-scene-foldout");
        fold->AddClass("editor-foldout-button");
        fold->SetIdentity(RowControlIdentity(item.identity, RowControl::Foldout));
        auto disclosure = std::make_unique<UI::DisclosureArrow>(
            "hierarchy-scene-foldout-arrow", item.sceneExpanded
                ? UI::DisclosureArrowDirection::Down : UI::DisclosureArrowDirection::Right);
        disclosure->SetIdentity(RowControlIdentity(item.identity, RowControl::FoldoutArrow));
        Place(*disclosure, 6.0f, 0.0f, 10.0f, kRowHeight);
        fold->AddChild(std::move(disclosure));
        fold->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
        Place(*fold, utilityW + 2.0f, 0.0f, 18.0f, kRowHeight);
        fold->AddEventListener(UI::UIEventType::Click, [this, identity = item.identity](UI::UIEvent& event) {
            if (m_collapsedScenes.erase(identity) == 0u)
                m_collapsedScenes.insert(identity);
            event.StopPropagation();
        });
        header->AddChild(std::move(fold));
        const bool prefabStage = Core::ServiceLocator::Contains<Context>() &&
            Core::ServiceLocator::Get<Context>().activePrefabStage &&
            Core::ServiceLocator::Get<Context>().activePrefabStage->stageScene.get() == headerScene;
        if (m_iconPainter)
        {
            auto icon = m_iconPainter->MakeIconElement("hierarchy-scene-icon",
                IconId{prefabStage ? "editor.icon.asset.prefab" : "editor.icon.asset.scene"},
                {16.0f, 16.0f}, IconState::Normal);
            if (icon)
            {
                Place(*icon, utilityW + 24.0f, 1.0f, 16.0f, 16.0f);
                header->AddChild(std::move(icon));
            }
        }
        auto title = std::make_unique<UI::Label>("hierarchy-scene-title");
        title->SetText(SceneHeaderTitle(*headerScene));
        auto titleStyle = title->GetStyle();
        const bool lightTheme = GetEditorThemeKind() == EditorThemeKind::Light;
        titleStyle.color = lightTheme
            ? (activeHeader ? Maths::Color{0.13f, 0.14f, 0.16f, 1.0f} : Maths::Color{0.38f, 0.40f, 0.44f, 1.0f})
            : (activeHeader ? Maths::Color{0.96f, 0.97f, 0.99f, 1.0f} : Maths::Color{0.75f, 0.77f, 0.80f, 1.0f});
        titleStyle.fontWeight = 700u;
        title->SetStyle(titleStyle);
        title->SetInteractive(false);
        Place(*title, utilityW + 44.0f, 0.0f, std::max(1.0f, rowWidth - utilityW - 72.0f), kRowHeight);
        header->AddChild(std::move(title));
        auto options = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy-scene-options");
        options->SetIdentity(RowControlIdentity(item.identity, RowControl::SceneOptions));
        options->SetInteractive(true);
        Place(*options, std::max(44.0f, rowWidth - 26.0f), 0.0f, 24.0f, kRowHeight);
        auto ellipsis = std::make_unique<UI::Label>("hierarchy-scene-options-label");
        ellipsis->SetText("...");
        ellipsis->SetInteractive(false);
        Place(*ellipsis, 0.0f, 0.0f, 24.0f, kRowHeight);
        options->AddChild(std::move(ellipsis));
        options->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event) {
            OpenContextMenuAt(event.position.x, event.position.y);
            event.StopPropagation();
        });
        header->AddChild(std::move(options));
        if (!searching)
        {
            header->AddEventListener(UI::UIEventType::Click, [this, identity = item.identity](UI::UIEvent& event) {
                if (event.target == event.currentTarget)
                {
                    if (event.clickCount == 2u && Core::ServiceLocator::Contains<Context>())
                    {
                        if (auto* scene = ResolveSceneHeader(identity))
                        {
                            auto& manager = Core::ServiceLocator::Get<Context>().sceneManager;
                            if (manager.IsLoadedScene(*scene))
                                static_cast<void>(manager.SetActiveScene(*scene));
                            m_collapsedScenes.erase(identity);
                        }
                    }
                    else
                    {
                        if (m_collapsedScenes.erase(identity) == 0u)
                            m_collapsedScenes.insert(identity);
                    }
                }
                event.StopPropagation();
            });
        }
        viewport.InsertChild(insertionIndex++, std::move(header));
    };
    for (auto index = first; index < end; ++index)
    {
        const auto& projection = rows[index];
        const auto& item = items[projection.itemIndex];
        const float y = static_cast<float>(index) * kRowHeight - m_drawnScrollOffset;
        if (item.isSceneHeader)
        {
            addSceneHeader(item, y);
            continue;
        }
        if (insertionIndex < children.size() && children[insertionIndex]->GetIdentity() == item.identity)
        {
            Place(*children[insertionIndex], 0.0f, y, rowWidth, kRowHeight, true);
            ++insertionIndex;
            continue;
        }
        const auto depth = projection.depth;
        const float indent = utilityW + kIndent * static_cast<float>(depth);
        auto row = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy-row");
        row->SetIdentity(item.identity);
        row->SetInteractive(true);
        row->SetFocusable(true);
        Place(*row, 0.0f, y, rowWidth, kRowHeight, true);
        const auto drop = m_dropTarget.identity == item.identity ? m_dropTarget.placement : DropPlacement::None;
        const auto* object = ResolveObject(item.identity);
        PrefabHierarchyPresentation prefabPresentation;
        if (object && Core::ServiceLocator::Contains<Context>())
            prefabPresentation = Core::ServiceLocator::Get<Context>().prefabInstanceRegistry.GetPresentation(*object);
        const bool objectActive = object && object->IsActive();
        const bool visibilityAvailable = sceneView && object;
        const bool objectHidden = visibilityAvailable && sceneView->IsObjectHidden(*object);
        const bool objectPickingDisabled = visibilityAvailable && sceneView->IsObjectPickingDisabledSelf(*object);
        const bool inCutBoard = object && IsObjectInHierarchyCutBoard(*object);
        const bool isSelectedRow = selected.contains(item.identity);
        ApplyPanelRow(*row, isSelectedRow, drop == DropPlacement::Upon);
        if (HierarchyPreferences::AlternatingRowBackground() && index % 2u == 1u)
            row->AddClass("editor-row--alt");
        if (isSelectedRow && !IsFocused())
            row->AddClass("editor-row--selected-no-focus");
        if (m_pingIdentity == item.identity && std::chrono::steady_clock::now() < m_pingUntil)
        {
            const auto remainingMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                m_pingUntil - std::chrono::steady_clock::now()).count();
            row->AddClass((remainingMs / 150) % 2 == 0 ? "editor-row--ping-a" : "editor-row--ping-b");
        }
        for (const auto& [barX, barW] : {std::pair{visibilityColumn.x, visibilityColumn.width}, std::pair{pickingColumn.x, pickingColumn.width}})
        {
            if (barW <= 0.0f)
                continue;
            auto utilityBar = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy-utility-bar");
            utilityBar->AddClass("editor-utility-bar");
            utilityBar->SetInteractive(false);
            Place(*utilityBar, barX, 0.0f, barW, kRowHeight);
            row->AddChild(std::move(utilityBar));
        }
        // Mixed utility states: self state differs from at least one descendant.
        bool visibilityMixed = false;
        bool pickingMixed = false;
        if (object && visibilityAvailable && object->GetTransform() != nullptr)
        {
            std::vector<const Engine::GameObject*> stack(object->GetChildren().begin(), object->GetChildren().end());
            while (!stack.empty())
            {
                const auto* descendant = stack.back();
                stack.pop_back();
                if (descendant == nullptr)
                    continue;
                if (sceneView->IsObjectHidden(*descendant) != objectHidden)
                    visibilityMixed = true;
                if (sceneView->IsObjectPickingDisabledSelf(*descendant) != objectPickingDisabled)
                    pickingMixed = true;
                for (auto* child : descendant->GetChildren())
                    if (child != nullptr)
                        stack.push_back(child);
            }
        }

        if (visibilityColumn.visible)
        {
        auto visibility = std::make_unique<UI::Button>("hierarchy-visibility");
        visibility->SetIdentity(RowControlIdentity(item.identity, RowControl::Visibility));
        visibility->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
        visibility->SetEnabled(visibilityAvailable);
        visibility->SetTooltip(visibilityMixed
            ? "Change visibility of a scene object (Alt: this object only)"
            : "Change visibility of a scene object");
        Place(*visibility, visibilityColumn.x, 1.0f, visibilityColumn.width, kRowHeight - 2.0f);
        if (m_iconPainter)
        {
            const IconId visibilityIcon{objectHidden || visibilityMixed
                ? "editor.icon.toolbar.visibility.off"
                : "editor.icon.toolbar.visibility"};
            auto eye = m_iconPainter->MakeIconElement("hierarchy-visibility-icon", visibilityIcon,
                {14.0f, 14.0f}, visibilityAvailable ? IconState::Normal : IconState::Disabled);
            if (eye)
            {
                eye->SetIdentity(RowControlIdentity(item.identity, RowControl::VisibilityIcon));
                Place(*eye, 1.0f, 1.0f, 14.0f, 14.0f);
                visibility->AddChild(std::move(eye));
            }
        }
        visibility->AddEventListener(UI::UIEventType::Click, [this, identity = item.identity](UI::UIEvent& event) {
            auto* target = ResolveObject(identity);
            if (target && Core::ServiceLocator::Contains<EditorActions>())
            {
                auto* view = Core::ServiceLocator::Get<EditorActions>().GetPanelsManager()
                    .TryGetPanelAs<SceneView>("Scene View");
                if (view)
                {
                    const bool includeChildren = (event.modifiers & UI::UIInputModifierAlt) == 0u;
                    view->SetObjectVisibility(*target, view->IsObjectHidden(*target), includeChildren);
                }
            }
            event.StopPropagation();
        });
        row->AddChild(std::move(visibility));
        }

        if (pickingColumn.visible)
        {
            auto picking = std::make_unique<UI::Button>("hierarchy-picking");
            picking->SetIdentity(RowControlIdentity(item.identity, RowControl::Picking));
            picking->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
            picking->SetEnabled(visibilityAvailable);
            picking->SetTooltip("Change picking of a scene object (Alt: this object only)");
            Place(*picking, pickingColumn.x, 1.0f, pickingColumn.width, kRowHeight - 2.0f);
            if (m_iconPainter)
            {
                const IconId pickingIcon{objectPickingDisabled || pickingMixed
                    ? "editor.icon.toolbar.picking.off"
                    : "editor.icon.toolbar.picking"};
                auto hand = m_iconPainter->MakeIconElement("hierarchy-picking-icon", pickingIcon,
                    {14.0f, 14.0f}, visibilityAvailable ? IconState::Normal : IconState::Disabled);
                if (hand)
                {
                    hand->SetIdentity(RowControlIdentity(item.identity, RowControl::PickingIcon));
                    Place(*hand, 1.0f, 1.0f, 14.0f, 14.0f);
                    picking->AddChild(std::move(hand));
                }
            }
            picking->AddEventListener(UI::UIEventType::Click, [this, identity = item.identity](UI::UIEvent& event) {
                auto* target = ResolveObject(identity);
                if (target && Core::ServiceLocator::Contains<EditorActions>())
                {
                    auto* view = Core::ServiceLocator::Get<EditorActions>().GetPanelsManager()
                        .TryGetPanelAs<SceneView>("Scene View");
                    if (view)
                    {
                        const bool includeChildren = (event.modifiers & UI::UIInputModifierAlt) == 0u;
                        const bool enabled = view->IsObjectPickingDisabledSelf(*target);
                        view->SetObjectPicking(*target, enabled, includeChildren);
                    }
                }
                event.StopPropagation();
            });
            row->AddChild(std::move(picking));
        }

        if (prefabPresentation.hasOverrides || prefabPresentation.missingAsset)
        {
            auto marker = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy-prefab-marker");
            const auto markerColor = prefabPresentation.missingAsset
                ? Maths::Color{0.92f, 0.32f, 0.30f, 1.0f}
                : Maths::Color{0.28f, 0.63f, 0.94f, 1.0f};
            marker->SetBackgroundColor(markerColor);
            Place(*marker, utilityW, 1.0f, 2.0f, kRowHeight - 2.0f);
            row->AddChild(std::move(marker));
        }

        if (projection.hasChildren)
        {
            auto fold = std::make_unique<UI::Button>("hierarchy-foldout");
            fold->AddClass("editor-foldout-button");
            fold->SetIdentity(RowControlIdentity(item.identity, RowControl::Foldout));
            auto disclosure = std::make_unique<UI::DisclosureArrow>(
                "hierarchy-foldout-arrow", projection.expanded
                    ? UI::DisclosureArrowDirection::Down : UI::DisclosureArrowDirection::Right);
            disclosure->SetIdentity(RowControlIdentity(item.identity, RowControl::FoldoutArrow));
            Place(*disclosure, 2.0f, 0.0f, 10.0f, kRowHeight);
            fold->AddChild(std::move(disclosure));
            fold->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
            Place(*fold, indent, 0.0f, kIndent, kRowHeight);
            fold->AddEventListener(UI::UIEventType::Click, [this, id = item.identity](UI::UIEvent& event) {
                if (ResolveObject(id))
                {
                    if ((event.modifiers & UI::UIInputModifierAlt) != 0u)
                        SetExpandedRecursive(id, !IsExpanded(id));
                    else
                        SetExpanded(id, !IsExpanded(id));
                }
                RequestContentFocus(kViewportIdentity);
                event.StopPropagation();
            });
            row->AddChild(std::move(fold));
        }

        const float iconLeft = indent + kIndent;
        if (m_iconPainter && object)
        {
            const auto state = !objectActive || objectHidden || inCutBoard ? IconState::Disabled
                : selected.contains(item.identity) ? IconState::Selected
                : row->IsHovered() ? IconState::Hovered : IconState::Normal;
            auto icon = m_iconPainter->MakeIconElement(
                "hierarchy-object-icon", ResolveGameObjectIcon(*object), {kHierarchyIconSize, kHierarchyIconSize}, state);
            if (icon)
            {
                Place(*icon, iconLeft, 1.0f, kHierarchyIconSize, kHierarchyIconSize);
                row->AddChild(std::move(icon));
            }
        }

        const float textLeft = iconLeft + kHierarchyIconSize + 4.0f;
        const float textWidth = std::max(1.0f, nameColumn.x + nameColumn.width - textLeft - 4.0f);
        if (item.identity == m_renameIdentity)
        {
            auto field = std::make_unique<UI::TextField>("hierarchy-rename");
            field->SetIdentity(kRenameEditorIdentity);
            field->Synchronize(m_renameDraft, UI::TextFieldOptions{});
            Place(*field, textLeft, 0.0f, textWidth, kRowHeight);
            field->AddEventListener(UI::UIEventType::FocusGained, [](UI::UIEvent& event) {
                (void)static_cast<UI::TextField&>(*event.target).BeginEdit(true);
            });
            field->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
                m_renameDraft = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
            });
            field->AddEventListener(UI::UIEventType::FocusLost, [this](UI::UIEvent&) { EndRename(true, false); });
            row->AddChild(std::move(field));
        }
        else
        {
            auto label = std::make_unique<UI::Label>("hierarchy-name");
            label->SetText(item.name);
            label->SetTooltip(item.name);
            auto style = label->GetStyle();
            // The default token keeps the themed row text color; only prefab
            // states override it. (The near-white default once made row names
            // unreadable in the light skin.)
            if (prefabPresentation.color != PrefabHierarchyColorToken::Default)
                style.color = HierarchyPrefabLabelColor(prefabPresentation.color);
            if (item.identity == m_defaultParentIdentity)
                style.fontWeight = 700u;
            if (!objectActive || objectHidden)
                style.color = {0.56f, 0.58f, 0.61f, 0.78f};
            else if (inCutBoard)
                style.color = {0.56f, 0.58f, 0.61f, 0.55f};
            label->SetStyle(style);
            label->SetInteractive(false);
            Place(*label, textLeft, 0.0f, textWidth, kRowHeight);
            row->AddChild(std::move(label));
        }

        if (object != nullptr && activeColumn.visible)
        {
            auto activeToggle = std::make_unique<UI::Toggle>("hierarchy-active-toggle");
            activeToggle->SetIdentity(RowControlIdentity(item.identity, RowControl::ActiveToggle));
            UI::ToggleOptions activeOptions;
            activeOptions.isOn = objectActive;
            if (isSelectedRow)
            {
                for (const auto otherId : m_treeState.selectedIds)
                {
                    if (const auto* other = ResolveObject(otherId);
                        other != nullptr && other->IsActive() != objectActive)
                        activeOptions.isMixed = true;
                }
            }
            activeToggle->Synchronize(activeOptions);
            activeToggle->SetTooltip("Active");
            Place(*activeToggle, activeColumn.x + 4.0f, 2.0f, 16.0f, kRowHeight - 4.0f);
            const auto rowIdentity = item.identity;
            activeToggle->AddEventListener(UI::UIEventType::ValueChanged, [this, rowIdentity](UI::UIEvent& event) {
                auto* rowObject = ResolveObject(rowIdentity);
                if (rowObject == nullptr || !Core::ServiceLocator::Contains<EditorUndoService>())
                    return;
                const bool active = static_cast<const UI::Toggle&>(*event.target).IsOn();
                auto targets = CollectSelectedObjects();
                if (std::find(targets.begin(), targets.end(), rowObject) == targets.end())
                    targets = {rowObject};
                const auto result = SetGameObjectsActive(
                    Core::ServiceLocator::Get<EditorUndoService>(), targets, active, UndoScopeFor(*rowObject));
                if (!result.Succeeded())
                    NLS_LOG_WARNING("Hierarchy could not set Active: " + result.message);
                event.StopPropagation();
            });
            row->AddChild(std::move(activeToggle));
        }

        const auto addTagLayerCell = [&](const int kind, const float cellX, const float cellW, const std::string& text) {
            if (object == nullptr || cellW <= 0.0f)
                return;
            if (m_cellEditIdentity == item.identity && m_cellEditKind == kind)
            {
                auto field = std::make_unique<UI::TextField>(kind == 1 ? "hierarchy-tag-editor" : "hierarchy-layer-editor");
                field->SetIdentity(kCellEditorIdentity);
                field->Synchronize(m_cellEditDraft, UI::TextFieldOptions{});
                Place(*field, cellX + 2.0f, 0.0f, std::max(1.0f, cellW - 4.0f), kRowHeight);
                field->AddEventListener(UI::UIEventType::FocusGained, [](UI::UIEvent& event) {
                    (void)static_cast<UI::TextField&>(*event.target).BeginEdit(true);
                });
                field->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
                    m_cellEditDraft = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
                });
                field->AddEventListener(UI::UIEventType::FocusLost, [this](UI::UIEvent&) { EndCellEdit(true, false); });
                row->AddChild(std::move(field));
                return;
            }
            auto cell = std::make_unique<UI::Label>(kind == 1 ? "hierarchy-tag-cell" : "hierarchy-layer-cell");
            cell->SetIdentity(RowControlIdentity(item.identity, kind == 1 ? RowControl::TagCell : RowControl::LayerCell));
            cell->SetText(text);
            cell->SetTooltip(kind == 1 ? "Click to edit Tag" : "Click to edit Layer");
            cell->SetInteractive(true);
            Place(*cell, cellX + 4.0f, 0.0f, std::max(1.0f, cellW - 6.0f), kRowHeight);
            const auto rowIdentity = item.identity;
            cell->AddEventListener(UI::UIEventType::Click, [this, rowIdentity, kind](UI::UIEvent& event) {
                BeginCellEdit(rowIdentity, kind);
                event.StopPropagation();
            });
            row->AddChild(std::move(cell));
        };
        if (object != nullptr && tagColumn.visible)
            addTagLayerCell(1, tagColumn.x, tagColumn.width, object->GetTag());
        if (object != nullptr && layerColumn.visible)
            addTagLayerCell(2, layerColumn.x, layerColumn.width, std::to_string(object->GetLayer()));

        if (object != nullptr && staticColumn.visible)
        {
            auto staticToggle = std::make_unique<UI::Toggle>("hierarchy-static-toggle");
            staticToggle->SetIdentity(RowControlIdentity(item.identity, RowControl::StaticToggle));
            UI::ToggleOptions staticOptions;
            const auto flags = object->GetStaticEditorFlags() & Engine::StaticEditorFlags::All;
            staticOptions.isOn = flags == Engine::StaticEditorFlags::All;
            staticOptions.isMixed = !staticOptions.isOn && flags != 0;
            if (isSelectedRow)
            {
                for (const auto otherId : m_treeState.selectedIds)
                {
                    if (const auto* other = ResolveObject(otherId);
                        other != nullptr && (other->GetStaticEditorFlags() & Engine::StaticEditorFlags::All) != flags)
                        staticOptions.isMixed = true;
                }
            }
            if (staticOptions.isMixed)
                staticOptions.isOn = false;
            staticToggle->Synchronize(staticOptions);
            staticToggle->SetTooltip("Static");
            Place(*staticToggle, staticColumn.x + 4.0f, 2.0f, 16.0f, kRowHeight - 4.0f);
            const auto rowIdentity = item.identity;
            staticToggle->AddEventListener(UI::UIEventType::ValueChanged, [this, rowIdentity](UI::UIEvent& event) {
                auto* rowObject = ResolveObject(rowIdentity);
                if (rowObject == nullptr || !Core::ServiceLocator::Contains<EditorUndoService>())
                    return;
                const bool value = static_cast<const UI::Toggle&>(*event.target).IsOn();
                auto targets = CollectSelectedObjects();
                if (std::find(targets.begin(), targets.end(), rowObject) == targets.end())
                    targets = {rowObject};
                const auto result = SetGameObjectsStatic(
                    Core::ServiceLocator::Get<EditorUndoService>(), targets, value, UndoScopeFor(*rowObject));
                if (!result.Succeeded())
                    NLS_LOG_WARNING("Hierarchy could not set Static: " + result.message);
                event.StopPropagation();
            });
            row->AddChild(std::move(staticToggle));
        }

        if (drop == DropPlacement::Before || drop == DropPlacement::After)
        {
            auto line = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "hierarchy-insertion-line");
            line->SetBackgroundColor({0.42f, 0.72f, 0.96f, 1.0f});
            Place(*line, indent, drop == DropPlacement::Before ? 0.0f : kRowHeight - 2.0f,
                std::max(1.0f, rowWidth - indent), 2.0f);
            row->AddChild(std::move(line));
        }
        BindRowEvents(*row, item.identity);
        viewport.InsertChild(insertionIndex++, std::move(row));
    }
    if (first > 0u)
    {
        const auto sceneId = items[rows[first - 1u].itemIndex].sceneIdentity;
        const auto header = m_displayIndexByIdentity.find(sceneId);
        if (header != m_displayIndexByIdentity.end() && header->second < first)
            addSceneHeader(items[rows[header->second].itemIndex], 0.0f);
    }
    if (rows.empty())
    {
        auto empty = std::make_unique<UI::Label>("hierarchy-empty");
        empty->SetText(m_treeState.searchString.empty() ? "No objects in this scene" : "No matching objects");
        Place(*empty, 8.0f, 0.0f, std::max(1.0f, rowWidth - 16.0f), kRowHeight);
        viewport.AddChild(std::move(empty));
    }
}

void Hierarchy::HandleKey(UI::UIEvent& event)
{
    if (event.keyCode == 27u && m_contextMenuIdentity)
    {
        CloseContextMenu();
        event.StopPropagation();
        return;
    }
    if (event.keyCode == 27u && GetHierarchyClipboardInfo().isCut)
    {
        ClearHierarchyCutMark();
        InvalidateBuild();
        event.StopPropagation();
        return;
    }
    if (event.target && event.target->AcceptsTextInput())
    {
        if (event.target->GetIdentity() == kCellEditorIdentity && (event.keyCode == 13u || event.keyCode == 27u))
        {
            m_cellEditDraft = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
            EndCellEdit(event.keyCode == 13u);
            event.PreventDefault();
            event.StopPropagation();
        }
        else if (event.target->GetIdentity() == kRenameEditorIdentity && (event.keyCode == 13u || event.keyCode == 27u))
        {
            m_renameDraft = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
            EndRename(event.keyCode == 13u);
            event.PreventDefault();
            event.StopPropagation();
        }
        return;
    }
    constexpr auto action = UI::UIInputModifierControl | UI::UIInputModifierSuper;
    if (event.keyCode == 65u && (event.modifiers & action))
    {
        SelectAllVisible();
        event.StopPropagation();
        return;
    }
    if ((event.modifiers & action) != 0u)
    {
        bool handledClipboard = true;
        switch (event.keyCode)
        {
        case 88u: CopyCutSelection(true); break; // Ctrl+X
        case 67u: CopyCutSelection(false); break; // Ctrl+C
        case 86u: PasteClipboard(false, false); break; // Ctrl+V
        default: handledClipboard = false; break;
        }
        if (handledClipboard)
        {
            event.StopPropagation();
            return;
        }
    }
    bool handled = false;
    switch (event.keyCode)
    {
    case 33u: handled = MoveSelection(-std::max(1, static_cast<int>(m_viewport.height / kRowHeight))); break;
    case 34u: handled = MoveSelection(std::max(1, static_cast<int>(m_viewport.height / kRowHeight))); break;
    case 35u: handled = MoveSelection(std::numeric_limits<int>::max()); break;
    case 36u: handled = MoveSelection(std::numeric_limits<int>::min()); break;
    case 37u:
        if ((event.modifiers & UI::UIInputModifierAlt) != 0u)
        {
            for (const auto id : m_treeState.selectedIds)
                SetExpandedRecursive(id, false);
            handled = true;
        }
        else
            handled = ChangeSelectedExpansion(false);
        break;
    case 38u: handled = MoveSelection(-1); break;
    case 39u:
        if ((event.modifiers & UI::UIInputModifierAlt) != 0u)
        {
            for (const auto id : m_treeState.selectedIds)
                SetExpandedRecursive(id, true);
            handled = true;
        }
        else
            handled = ChangeSelectedExpansion(true);
        break;
    case 40u: handled = MoveSelection(1); break;
    case 70u: // F: frame the active selection in the Scene View
        if (const auto* object = ResolveObject(m_treeState.lastClickedId))
        {
            FrameObject(*object);
            handled = true;
        }
        break;
    case 113u:
        if (m_treeState.selectedIds.size() == 1u)
            handled = BeginRename(m_treeState.selectedIds.front());
        break;
    default: break;
    }
    if (handled)
        event.StopPropagation();
}

UI::UIElement* Hierarchy::HitRow(const Maths::Vector2 position)
{
    auto* panel = GetVisualPanel();
    auto* root = panel ? panel->GetRoot() : nullptr;
    for (auto* target = root ? root->HitTest(position) : nullptr; target; target = target->GetParent())
    {
        const auto id = target->GetIdentity();
        if (id == kViewportIdentity || m_sceneHeaders.contains(id) || m_objectIdentities.contains(id))
            return target;
    }
    return nullptr;
}

uint64_t Hierarchy::RowAt(const Maths::Vector2 position)
{
    const auto* row = HitRow(position);
    return row && (m_objectIdentities.contains(row->GetIdentity()) || m_sceneHeaders.contains(row->GetIdentity()))
        ? row->GetIdentity() : 0u;
}

void Hierarchy::BeginDrag(const uint64_t identity)
{
    m_expandedBeforeDrag = m_treeState.expandedIds;
    m_dragAutoExpanded = false;
    m_dragHoverIdentity = 0u;
    SyncSelection();
    const std::unordered_set<uint64_t> selected(m_treeState.selectedIds.begin(), m_treeState.selectedIds.end());
    std::vector<uint64_t> candidates;
    if (selected.contains(identity))
    {
        for (const auto row : m_visibleRowIdentities)
            if (selected.contains(row))
                candidates.push_back(row);
        for (const auto id : m_treeState.selectedIds)
            if (std::find(candidates.begin(), candidates.end(), id) == candidates.end())
                candidates.push_back(id);
    }
    else
    {
        SelectIdentity(identity);
        candidates.push_back(identity);
    }
    std::vector<Engine::GameObject*> objects;
    for (const auto id : candidates)
        if (auto* object = ResolveObject(id))
            objects.push_back(object);
    for (const auto* root : GetSceneSelectionRoots(objects))
        m_dragRows.push_back(RowIdentity(*root));
    m_dragging = true;

    if (m_sceneObjectDragStarter)
    {
        std::vector<InspectorTargetHandle> targets;
        targets.reserve(m_dragRows.size());
        for (const auto id : m_dragRows)
            if (const auto* object = ResolveObject(id))
                targets.push_back(InspectorTargetHandle::FromObject(
                    *object, InspectorTargetKind::GameObject));
        if (!targets.empty())
            m_sceneObjectDragStarter(std::move(targets));
    }
}

Hierarchy::DropTarget Hierarchy::GetDropTarget(const Maths::Vector2 position)
{
    if (m_dragRows.empty())
        return {};
    const auto* row = HitRow(position);
    if (!row)
        return {};
    const auto identity = row->GetIdentity();
    if (identity == kViewportIdentity)
        return m_sceneHeader ? DropTarget{m_sceneHeader, DropPlacement::SceneRoot} : DropTarget{};
    if (m_sceneHeaders.contains(identity))
        return {identity, DropPlacement::SceneRoot};
    const auto* item = ResolveObject(identity);
    if (!item)
        return {};
    auto placement = DropPlacement::Upon;
    if (m_treeState.searchString.empty())
    {
        constexpr float edge = 4.0f;
        const auto bounds = PanelBounds(*row);
        if (position.y < bounds.y + edge)
            placement = DropPlacement::Before;
        else if (position.y >= bounds.y + bounds.height - edge)
            placement = DropPlacement::After;
    }
    const auto* parent = placement == DropPlacement::Upon ? item : item->GetParent();
    for (const auto id : m_dragRows)
    {
        const auto* object = ResolveObject(id);
        if (!object || object == item || WouldCreateParentCycle(*object, parent))
            return {};
    }
    return {identity, placement};
}

Hierarchy::DropTarget Hierarchy::GetExternalAssetDropTarget(const Maths::Vector2 position)
{
    const auto* row = HitRow(position);
    if (!row)
    {
        const bool insideViewport = position.x >= m_viewport.x && position.x < m_viewport.x + m_viewport.width && position.y >= m_viewport.y && position.y < m_viewport.y + m_viewport.height;
        return insideViewport && m_sceneHeader != 0u ? DropTarget{m_sceneHeader, DropPlacement::SceneRoot} : DropTarget{};
    }
    const auto identity = row->GetIdentity();
    if (identity == kViewportIdentity)
        return m_sceneHeader ? DropTarget{m_sceneHeader, DropPlacement::SceneRoot} : DropTarget{};
    if (m_sceneHeaders.contains(identity))
        return {identity, DropPlacement::SceneRoot};
    const auto* item = ResolveObject(identity);
    if (!item)
        return {};
    auto placement = DropPlacement::Upon;
    if (m_treeState.searchString.empty())
    {
        // A 4px drop-between edge is used for hierarchy rows (CanBeParent is unconditionally
        // true for GameObject items).
        constexpr float edge = 4.0f;
        const auto bounds = PanelBounds(*row);
        if (position.y < bounds.y + edge)
            placement = DropPlacement::Before;
        else if (position.y >= bounds.y + bounds.height - edge)
            placement = DropPlacement::After;
    }

    DropTarget result{identity, placement};
    if (placement == DropPlacement::Before || placement == DropPlacement::After)
    {
        const auto* parent = item->GetParent();
        size_t index = 0u;
        bool found = false;
        if (parent != nullptr)
        {
            const auto& siblings = parent->GetChildren();
            for (size_t i = 0; i < siblings.size(); ++i)
            {
                if (siblings[i] == item)
                {
                    index = i;
                    found = true;
                    break;
                }
            }
        }
        else if (const auto* scene = item->GetScene())
        {
            for (auto* candidate : scene->GetGameObjects())
            {
                if (!candidate || candidate->HasParent() || candidate->IsEditorTransient())
                    continue;
                if (candidate == item)
                {
                    found = true;
                    break;
                }
                ++index;
            }
        }
        if (found)
            result.siblingIndex = placement == DropPlacement::After ? index + 1u : index;
    }
    return result;
}

DragVisualMode Hierarchy::HandleExternalAssetDrag(const EditorAssetDragPayload* payload,
                                                  const Maths::Vector2 localPosition, const bool delivered)
{
    const auto payloadType = payload ? GetEditorAssetDragPayloadArtifactType(*payload) : Core::ArtifactType::Unknown;
    const bool prefab = payloadType == Core::ArtifactType::Prefab || payloadType == Core::ArtifactType::Model;
    if (!payload || (!prefab && !ResolveSpriteDragPayload(*payload)))
    {
        if (m_externalAssetDrag)
        {
            m_externalAssetDrag = false;
            m_dropTarget = {};
            MarkContentDirty();
        }
        if (m_externalDragAutoExpanded)
        {
            m_treeState.expandedIds = m_expandedBeforeExternalDrag;
            m_externalDragAutoExpanded = false;
        }
        m_externalDragHoverIdentity = 0u;
        m_expandedBeforeExternalDrag.clear();
        m_dragReplaceMenuOpenedForDrag = false;
        return payload ? DragVisualMode::Rejected : DragVisualMode::None;
    }

    const auto target = GetExternalAssetDropTarget(localPosition);
    if (!m_externalAssetDrag)
    {
        CloseContextMenu();
        m_expandedBeforeExternalDrag = m_treeState.expandedIds;
        m_externalDragAutoExpanded = false;
        m_externalDragHoverIdentity = 0u;
    }
    m_externalAssetDrag = true;
    m_dropTarget = target;

    if (target.placement == DropPlacement::Upon && target.identity != 0u)
    {
        auto* hovered = ResolveObject(target.identity);
        if (hovered && !hovered->GetChildren().empty() && !IsExpanded(target.identity))
        {
            const auto now = std::chrono::steady_clock::now();
            if (m_externalDragHoverIdentity != target.identity)
            {
                m_externalDragHoverIdentity = target.identity;
                m_externalDragHoverSince = now;
            }
            else if (now - m_externalDragHoverSince >= std::chrono::milliseconds(700))
            {
                SetExpanded(target.identity, true);
                m_externalDragAutoExpanded = true;
            }
        }
        else
        {
            m_externalDragHoverIdentity = 0u;
        }
    }
    else
    {
        m_externalDragHoverIdentity = 0u;
    }

    if (m_viewport.height > 0.0f)
    {
        const auto now = std::chrono::steady_clock::now();
        if (now - m_lastExternalEdgeScroll >= std::chrono::milliseconds(80))
        {
            constexpr float edge = 28.0f;
            if (localPosition.y < m_viewport.y + edge)
            {
                SetScrollOffset(GetScrollOffset() - kRowHeight);
                m_lastExternalEdgeScroll = now;
            }
            else if (localPosition.y > m_viewport.y + m_viewport.height - edge)
            {
                SetScrollOffset(GetScrollOffset() + kRowHeight);
                m_lastExternalEdgeScroll = now;
            }
        }
    }

    // The release still needs the scene and object identities backing the displayed rows.
    MarkContentDirty();
    const bool offerReplace = prefab && target.placement == DropPlacement::Upon && !m_dragReplaceMenuOpenedForDrag && IsHierarchyDragActionKeyDown();
    if (!delivered)
    {
        if (offerReplace)
            return DragVisualMode::Link;
        return target.placement != DropPlacement::None ? DragVisualMode::Copy : DragVisualMode::Rejected;
    }

    m_externalAssetDrag = false;
    m_dropTarget = {};
    m_externalDragHoverIdentity = 0u;
    m_externalDragAutoExpanded = false;
    m_expandedBeforeExternalDrag.clear();
    if (target.placement == DropPlacement::None || !NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
        return DragVisualMode::Rejected;

    if (offerReplace && Core::ServiceLocator::Contains<Context>())
    {
        auto* targetObject = ResolveObject(target.identity);
        auto& context = Core::ServiceLocator::Get<Context>();
        EditorAssetDragDropBridge bridge(context.projectAssetsPath);
        auto artifact = targetObject ? bridge.TryLoadImportedPrefabArtifactShared(
                                           GetEditorAssetDragPayloadPath(*payload),
                                           GetEditorAssetDragPayloadSubAssetKey(*payload)) :
                                       nullptr;
        if (!targetObject || !artifact || artifact->assetId != GetEditorAssetDragPayloadAssetId(*payload))
        {
            return DragVisualMode::Rejected;
        }

        const auto items = PrefabUtilityFacade().GetDragReplaceMenuItems(
            *targetObject, *artifact, context.prefabInstanceRegistry);
        if (items.empty())
            return DragVisualMode::Rejected;

        CloseContextMenu();
        m_dragReplaceTargetIdentity = target.identity;
        m_dragReplaceArtifact = std::move(artifact);
        m_dragReplacePrefabSubAssetKey = GetEditorAssetDragPayloadSubAssetKey(*payload);
        m_dragReplacePayload = *payload;
        m_dragReplaceMenuOpenedForDrag = true;

        m_contextMenuIdentity = kDragReplaceMenuIdentity;
        m_contextMenuAnchor = localPosition;
        return DragVisualMode::Link;
    }

    Engine::Scene* scene = nullptr;
    Engine::GameObject* parent = nullptr;
    if (target.placement == DropPlacement::SceneRoot)
        scene = ResolveSceneHeader(target.identity);
    else if (auto* object = ResolveObject(target.identity))
    {
        scene = object->GetScene();
        parent = target.placement == DropPlacement::Upon ? object : object->GetParent();
    }
    if (scene == nullptr)
        return DragVisualMode::Rejected;

    std::optional<size_t> requestedSiblingIndex;
    if (target.siblingIndex != static_cast<size_t>(-1))
        requestedSiblingIndex = target.siblingIndex;
    const auto result = CreateGameObjectFromAsset(
        NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>(),
        *payload,
        *scene,
        parent,
        ResolveSceneUndoScope(*scene),
        std::nullopt,
        requestedSiblingIndex);
    if (!result.Succeeded())
    {
        NLS_LOG_WARNING("Hierarchy could not create a GameObject from the dropped asset: " + result.message);
        return DragVisualMode::Rejected;
    }
    return DragVisualMode::Copy;
}

void Hierarchy::ApplyDrop(const DropTarget& target)
{
    if (target.placement == DropPlacement::None || !Core::ServiceLocator::Contains<EditorUndoService>())
        return;
    std::vector<Engine::GameObject*> objects;
    for (const auto id : m_dragRows)
    {
        auto* object = ResolveObject(id);
        if (!object)
            return;
        objects.push_back(object);
    }
    if (objects.empty())
        return;

    HierarchyDropLocation location;
    auto* targetObject = ResolveObject(target.identity);
    if (target.placement == DropPlacement::SceneRoot)
    {
        location.destinationScene = ResolveSceneHeader(target.identity);
        if (!location.destinationScene)
            return;
    }
    else
    {
        if (!targetObject)
            return;
        location.destinationScene = targetObject->GetScene();
        if (target.placement == DropPlacement::Upon)
            location.parent = targetObject;
        else
        {
            location.parent = targetObject->GetParent();
            location.sibling = targetObject;
            location.afterSibling = target.placement == DropPlacement::After;
        }
    }
    const auto result = MoveGameObjectsInHierarchy(Core::ServiceLocator::Get<EditorUndoService>(),
        objects, location, UndoScopeFor(*objects.front()));
    if (!result.Succeeded())
    {
        NLS_LOG_WARNING("Hierarchy could not move the selected objects: " + result.message);
        return;
    }
    if (target.placement == DropPlacement::Upon)
        SetExpanded(target.identity, true);
    else if (target.placement == DropPlacement::SceneRoot)
        m_collapsedScenes.erase(target.identity);
}

void Hierarchy::CancelDrag()
{
    m_pressedIdentity = 0u;
    m_dropTarget = {};
    m_dragging = false;
    m_dragRows.clear();
    m_dragHoverIdentity = 0u;
    if (m_dragAutoExpanded)
    {
        // Revert the auto-expansions a cancelled drag caused.
        m_treeState.expandedIds = m_expandedBeforeDrag;
        m_dragAutoExpanded = false;
    }
}

void Hierarchy::CreateRootGameObject()
{
    auto* scene = DisplayedScene();
    if (!scene || !Core::ServiceLocator::Contains<EditorUndoService>())
        return;
    auto* parent = ResolveDefaultParent();
    if (parent == nullptr && Core::ServiceLocator::Contains<Context>())
    {
        auto& context = Core::ServiceLocator::Get<Context>();
        if (context.activePrefabStage && context.activePrefabStage->stageScene.get() == scene)
            parent = context.activePrefabStage->stageRoot;
    }
    if (parent != nullptr)
        scene = parent->GetScene() != nullptr ? parent->GetScene() : scene;
    const auto scope = ResolveSceneUndoScope(*scene);
    const auto result = CreateEmptyGameObject(
        Core::ServiceLocator::Get<EditorUndoService>(), *scene, parent, scope, "GameObject");
    if (!result.Succeeded())
        NLS_LOG_WARNING("Hierarchy could not create a root GameObject: " + result.message);
    else
        FrameAndRenameCreated();
}

void Hierarchy::BindRowEvents(UI::UIElement& row, const uint64_t identity)
{
    row.AddEventListener(UI::UIEventType::PointerDown, [this, identity](UI::UIEvent& event) {
        if (event.target != event.currentTarget)
            return;
        CancelDrag();
        m_pressedIdentity = identity;
        m_pressPosition = event.position;
        event.requestPointerCapture = true;
    });
    row.AddEventListener(UI::UIEventType::PointerMove, [this, identity](UI::UIEvent& event) {
        if (m_pressedIdentity != identity)
            return;
        if (!m_dragging && DistanceSquared(m_pressPosition, event.position) >= kDragThresholdSquared)
            BeginDrag(identity);
        if (m_dragging)
        {
            const auto now = std::chrono::steady_clock::now();
            // Edge auto-scroll while dragging near the viewport borders.
            if (m_viewport.height > 0.0f &&
                now - m_lastEdgeScroll >= std::chrono::milliseconds(80))
            {
                constexpr float edge = 28.0f;
                if (event.position.y < m_viewport.y + edge)
                {
                    SetScrollOffset(GetScrollOffset() - kRowHeight);
                    m_lastEdgeScroll = now;
                }
                else if (event.position.y > m_viewport.y + m_viewport.height - edge)
                {
                    SetScrollOffset(GetScrollOffset() + kRowHeight);
                    m_lastEdgeScroll = now;
                }
            }
            // Auto-expand a collapsed row after hovering it for 0.7s
            // (drop-expand timeout is 0.7s).
            const auto hover = RowAt(event.position);
            if (hover != m_dragHoverIdentity)
            {
                m_dragHoverIdentity = hover;
                m_dragHoverSince = now;
            }
            else if (hover != 0u && !m_sceneHeaders.contains(hover) && !IsExpanded(hover) &&
                now - m_dragHoverSince >= std::chrono::duration<double>(kDragAutoExpandSeconds))
            {
                if (const auto* hovered = ResolveObject(hover);
                    hovered != nullptr && !hovered->GetChildren().empty())
                {
                    SetExpanded(hover, true);
                    m_dragAutoExpanded = true;
                }
            }
            m_dropTarget = GetDropTarget(event.position);
            event.StopPropagation();
        }
    });
    row.AddEventListener(UI::UIEventType::PointerUp, [this, identity](UI::UIEvent& event) {
        if (m_pressedIdentity != identity)
            return;
        if (m_dragging)
        {
            ApplyDrop(GetDropTarget(event.position));
            m_dragAutoExpanded = false;
        }
        else if (RowAt(event.position) == identity)
        {
            SelectRow(identity, event.modifiers);
            if (event.clickCount == 2u && event.modifiers == 0u)
            {
                if (const auto* object = ResolveObject(identity))
                    FrameObject(*object);
            }
            RequestContentFocus(kViewportIdentity);
        }
        CancelDrag();
        event.StopPropagation();
    });
    row.AddEventListener(UI::UIEventType::PointerCancel, [this, identity](UI::UIEvent&) {
        if (m_pressedIdentity == identity)
            CancelDrag();
    });
}

void Hierarchy::BeginCellEdit(const uint64_t identity, const int kind)
{
    const auto* object = ResolveObject(identity);
    if (object == nullptr)
        return;
    if (m_cellEditIdentity != 0u && m_cellEditIdentity != identity)
        EndCellEdit(true, false);
    m_cellEditIdentity = identity;
    m_cellEditKind = kind;
    m_cellEditDraft = kind == 1 ? object->GetTag() : std::to_string(object->GetLayer());
    RequestContentFocus(kCellEditorIdentity);
    InvalidateBuild();
}

void Hierarchy::EndCellEdit(const bool accept, const bool restoreFocus)
{
    const auto identity = std::exchange(m_cellEditIdentity, 0u);
    const int kind = std::exchange(m_cellEditKind, 0);
    auto draft = std::move(m_cellEditDraft);
    m_cellEditDraft.clear();
    if (accept && identity != 0u && Core::ServiceLocator::Contains<EditorUndoService>())
    {
        if (auto* object = ResolveObject(identity))
        {
            auto targets = CollectSelectedObjects();
            if (std::find(targets.begin(), targets.end(), object) == targets.end())
                targets = {object};
            auto& undoService = Core::ServiceLocator::Get<EditorUndoService>();
            const auto scope = UndoScopeFor(*object);
            ExecuteResult result;
            if (kind == 1)
            {
                result = SetGameObjectsTag(undoService, targets, draft, scope);
            }
            else
            {
                int layer = 0;
                try
                {
                    layer = std::stoi(draft);
                }
                catch (...)
                {
                    result = {};
                }
                if (kind == 2 && result.message.empty())
                    result = SetGameObjectsLayer(undoService, targets, layer, scope);
            }
            if (!result.message.empty() && !result.Succeeded())
                NLS_LOG_WARNING("Hierarchy could not edit the cell value: " + result.message);
        }
    }
    if (restoreFocus)
        RequestContentFocus(kViewportIdentity);
    InvalidateBuild();
}

bool Hierarchy::BeginRename(const uint64_t identity)
{
    const auto* object = ResolveObject(identity);
    if (!object || std::find(m_visibleRowIdentities.begin(), m_visibleRowIdentities.end(), identity) == m_visibleRowIdentities.end())
        return false;
    if (!Core::ServiceLocator::Contains<EditorUndoService>())
        return false;
    EnsureRowVisible(identity);
    m_renameIdentity = identity;
    m_renameDraft = object->GetName();
    RequestContentFocus(kRenameEditorIdentity);
    return true;
}

void Hierarchy::EndRename(const bool accept, const bool restoreFocus)
{
    const auto identity = std::exchange(m_renameIdentity, 0u);
    if (!identity)
        return;
    auto draft = std::move(m_renameDraft);
    m_renameDraft.clear();
    if (accept && !draft.empty())
    {
        auto* object = ResolveObject(identity);
        if (object && object->GetName() != draft && Core::ServiceLocator::Contains<EditorUndoService>())
        {
            const auto result = RenameGameObject(Core::ServiceLocator::Get<EditorUndoService>(), *object, draft, UndoScopeFor(*object));
            if (result.Succeeded())
                InvalidateBuild();
            else
                NLS_LOG_WARNING("Hierarchy could not rename the selected object: " + result.message);
        }
    }
    if (restoreFocus)
        RequestContentFocus(kViewportIdentity);
}

void Hierarchy::OnFocusChanged(const bool focused)
{
    if (focused)
        s_lastInteractedHierarchy = this;
    if (!focused && !m_contextMenuHosted)
    {
        EndRename(true, false);
        EndCellEdit(true, false);
        CloseContextMenu();
        CancelDrag();
        SavePersistedViewState();
    }
}

void Hierarchy::FrameObject(const Engine::GameObject& object) const
{
    m_pingIdentity = RowIdentity(object);
    m_pingUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
    if (!Core::ServiceLocator::Contains<EditorShortcutService>())
        return;
    InvocationContext invocation;
    invocation.source = CommandSource::Menu;
    invocation.targetInstance = object.GetInstanceID();
    (void)InvokeEditorCommand("edit.frame-selection-hierarchy", invocation);
}

void Hierarchy::InvalidateBuild()
{
    MarkContentDirty();
    m_objectIdentities.clear();
    m_visibleRowIdentities.clear();
    m_sceneHeaders.clear();
    m_sceneByIdentity.clear();
    m_displayIndexByIdentity.clear();
    m_displayedRowCount = 0u;
    m_itemsRevision = 0u;
    m_rowsRevision = 0u;
    m_items.clear();
    m_rows.clear();
    CloseContextMenu();
}

bool Hierarchy::TryGetFirstRowCentre(Maths::Vector2& out)
{
    const auto* panel = GetVisualPanel();
    auto* viewport = panel ? panel->GetTree().FindByIdentity(kViewportIdentity) : nullptr;
    if (!viewport)
        return false;
    const auto bounds = viewport->GetLayoutRect();
    Maths::Vector2 origin{bounds.x, bounds.y};
    for (auto* parent = viewport->GetParent(); parent != nullptr; parent = parent->GetParent())
    {
        const auto& parentBounds = parent->GetLayoutRect();
        origin += Maths::Vector2{parentBounds.x, parentBounds.y};
    }
    for (const auto& row : viewport->GetChildren())
    {
        if (!m_objectIdentities.contains(row->GetIdentity()))
            continue;
        const auto rect = row->GetLayoutRect();
        const float top = std::max(0.0f, rect.y);
        const float bottom = std::min(bounds.height, rect.y + rect.height);
        if (bottom <= top || rect.width <= 0.0f)
            continue;
        out = origin + Maths::Vector2{rect.x + rect.width * 0.5f, (top + bottom) * 0.5f};
        return RowAt(out) == row->GetIdentity();
    }
    return false;
}

bool Hierarchy::OpenContextMenuAt(const float x, const float y)
{
    const auto identity = RowAt({x, y});
    if (identity == 0u)
    {
        // Right-click on the empty viewport background: open the create/paste menu there
        // instead of nothing.
        const auto* hit = HitRow({x, y});
        if (hit != nullptr && hit->GetIdentity() == kViewportIdentity)
        {
            CloseContextMenu();
            m_contextMenuBackground = true;
            m_contextMenuIdentity = kBackgroundMenuIdentity;
            m_contextMenuAnchor = {x, y};
            return true;
        }
        return false;
    }
    CloseContextMenu();
    if (!m_sceneHeaders.contains(identity))
    {
        const auto* object = ResolveObject(identity);
        if (!object)
            return false;
        if (!EditorSelectionService::Get().Contains(
                InspectorTargetHandle::FromObject(*object, InspectorTargetKind::GameObject)))
            SelectIdentity(identity);
    }
    m_contextMenuIdentity = identity;
    m_contextMenuAnchor = {x, y};
    return true;
}

void Hierarchy::CloseContextMenu()
{
    m_contextMenuControl->Close();
    m_contextMenuHosted = false;
    m_contextMenuIdentity = 0u;
    m_contextMenuRowCount = 0u;
    m_contextMenuBackground = false;
    m_columnMenuOpen = false;
    m_dragReplaceTargetIdentity = 0u;
    m_dragReplaceArtifact.reset();
    m_dragReplacePrefabSubAssetKey.clear();
}

void Hierarchy::SyncContextMenu(MenuBar& popup, const Maths::Vector2 surface, const UI::Panel* focused)
{
    if (m_contextMenuIdentity == 0u)
        return;
    if (!IsOpened() || (m_contextMenuHosted && !IsContextMenuOpen()))
    {
        const bool restoreFocus = m_contextMenuHosted && IsOpened() && focused == nullptr;
        CloseContextMenu();
        if (restoreFocus)
            Focus();
        return;
    }
    if (IsContextMenuOpen() || surface.x <= 0.0f || surface.y <= 0.0f)
        return;

    const auto& rect = GetRect();
    BuildOpenContextMenu({rect.x, rect.y}, surface);
    if (IsContextMenuOpen())
    {
        // Focus moves to the popup while its actions still need the original row.
        m_contextMenuHosted = true;
        popup.ShowContextMenu(m_contextMenuControl);
        // A refused native window leaves the menu painted by the docked panel instead.
        if (!popup.IsHostedNatively())
            m_contextMenuHosted = false;
    }
}

void Hierarchy::BuildOpenContextMenu(const Maths::Vector2 origin, const Maths::Vector2 surface)
{
    auto& menu = *m_contextMenuControl;
    menu.Clear();
    menu.SetMetrics(18.0f, 9.0f, 4.0f);
    if (m_contextMenuIdentity == kDragReplaceMenuIdentity)
        BuildDragReplaceMenu();
    else
        BuildContextMenuItems();
    m_contextMenuRowCount = menu.GetItemCount();
    if (m_contextMenuRowCount == 0u)
    {
        CloseContextMenu();
        return;
    }
    menu.ShowAt(origin + m_contextMenuAnchor, {0.0f, 0.0f, surface.x, surface.y});
}

void Hierarchy::BuildDragReplaceMenu()
{
    auto* target = ResolveObject(m_dragReplaceTargetIdentity);
    if (!target || !m_dragReplaceArtifact || !Core::ServiceLocator::Contains<Context>())
    {
        CloseContextMenu();
        return;
    }

    auto& registry = Core::ServiceLocator::Get<Context>().prefabInstanceRegistry;
    const auto items = PrefabUtilityFacade().GetDragReplaceMenuItems(
        *target, *m_dragReplaceArtifact, registry);
    if (items.empty())
    {
        CloseContextMenu();
        return;
    }

    for (const auto& item : items)
    {
        if (item.separator)
            m_contextMenuControl->AddSeparator();
        else if (!item.enabled)
            m_contextMenuControl->AddDisabledItem(item.text);
        else
        {
            m_contextMenuControl->AddItem(
                item.text,
                [this, action = item.action]
                { ExecuteDragReplaceMenuAction(action); });
        }
    }
}

void Hierarchy::ExecuteDragReplaceMenuAction(const PrefabDragReplaceAction action)
{
    auto* target = ResolveObject(m_dragReplaceTargetIdentity);
    if (!target || !m_dragReplaceArtifact)
        return;

    if (action == PrefabDragReplaceAction::Cancel)
        return;

    if (action == PrefabDragReplaceAction::AddAsChild)
    {
        auto* scene = target->GetScene();
        if (scene && Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
        {
            const auto result = CreateGameObjectFromAsset(
                Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>(),
                m_dragReplacePayload,
                *scene,
                target,
                ResolveSceneUndoScope(*scene));
            if (!result.Succeeded())
            {
                NLS_LOG_WARNING(
                    "Hierarchy could not add the dragged prefab as a child: " + result.message);
            }
        }
        return;
    }

    if (!Core::ServiceLocator::Contains<Context>())
        return;
    auto& context = Core::ServiceLocator::Get<Context>();
    const auto result = PrefabUtilityFacade().ExecuteDragReplaceAction(
        action,
        *target,
        *m_dragReplaceArtifact,
        m_dragReplaceArtifact->assetId,
        m_dragReplacePrefabSubAssetKey,
        context.prefabInstanceRegistry,
        {});
    if (result.status != PrefabOperationStatus::Committed)
    {
        NLS_LOG_WARNING(
            "Hierarchy drag-replace action failed: " +
            (result.diagnostics.empty() ? std::string {} : result.diagnostics.front().message));
    }
    InvalidateBuild();
}

void Hierarchy::BuildContextMenuItems()
{
    const bool isSentinelMenu = m_contextMenuIdentity == kCreateMenuIdentity
                                || m_contextMenuIdentity == kBackgroundMenuIdentity || m_contextMenuIdentity == kColumnMenuIdentity;
    if (!isSentinelMenu &&
        ResolveSceneHeader(m_contextMenuIdentity) == nullptr && ResolveObject(m_contextMenuIdentity) == nullptr)
    {
        CloseContextMenu();
        return;
    }

    struct MenuRow
    {
        std::string label;
        ContextCommand action = ContextCommand::None;
        uint32_t depth = 0u;
        bool submenu = false;
        bool enabled = true;
        Engine::PrimitiveType primitive = Engine::PrimitiveType::Cube;
        std::string componentTypeName;
        bool separator = false;
        std::string columnId;
        std::string shortcut;
        bool checkable = false;
        bool checked = false;
    };

    std::vector<MenuRow> rows;
    const auto addTop = [&rows](std::string label, const ContextCommand action,
        const bool submenu = false, const bool enabled = true, std::string shortcut = {})
    {
        rows.push_back({std::move(label), action, 0u, submenu, enabled, Engine::PrimitiveType::Cube, {}, false, {}, std::move(shortcut), false, false});
    };
    const auto addChild = [&rows](std::string label, const ContextCommand action, const uint32_t depth,
        const bool submenu = false, const Engine::PrimitiveType primitive = Engine::PrimitiveType::Cube,
        std::string componentTypeName = {})
    {
        rows.push_back({std::move(label), action, depth, submenu, true, primitive, std::move(componentTypeName), false, {}, {}, false, false});
    };
    const auto addSeparator = [&rows]() {
        rows.push_back({{}, ContextCommand::None, 0u, false, true, Engine::PrimitiveType::Cube, {}, true, {}, {}, false, false});
    };
    const auto addColumnRow = [this, &rows](const std::string& columnId, std::string label) {
        rows.push_back({std::move(label), ContextCommand::ToggleColumn, 0u, false, true,
            Engine::PrimitiveType::Cube, {}, false, columnId, {}, true, IsColumnVisible(columnId)});
    };

    // The shared Create tree, used by the toolbar dropdown, the background menu and the object
    // menu with different roots.
    const auto addCreateRows = [&rows, &addChild](const bool includeParent) {
        const uint32_t childDepth = includeParent ? 1u : 0u;
        const uint32_t leafDepth = childDepth + 1u;
        if (includeParent)
            rows.push_back({"Create...", ContextCommand::None, 0u, true, true, Engine::PrimitiveType::Cube, {}, false, {}});
        addChild("Create Empty", ContextCommand::CreateEmptyChild, childDepth);

        addChild("2D Objects", ContextCommand::None, childDepth, true);
        addChild("Sprite", ContextCommand::CreateWithComponent, leafDepth, false, Engine::PrimitiveType::Cube,
            NLS_TYPEOF(Engine::SpriteRendererComponent).GetName());

        addChild("3D Objects", ContextCommand::None, childDepth, true);
        const std::array<Engine::PrimitiveType, 10> primitives {
            Engine::PrimitiveType::Cube, Engine::PrimitiveType::Sphere, Engine::PrimitiveType::Cone,
            Engine::PrimitiveType::Cylinder, Engine::PrimitiveType::Plane, Engine::PrimitiveType::Gear,
            Engine::PrimitiveType::Helix, Engine::PrimitiveType::Pipe, Engine::PrimitiveType::Pyramid,
            Engine::PrimitiveType::Torus};
        for (const auto primitive : primitives)
            addChild(Engine::GetPrimitiveName(primitive), ContextCommand::CreatePrimitive, leafDepth, false, primitive);

        addChild("Physicals", ContextCommand::None, childDepth, true);
        addChild("Rigidbody", ContextCommand::CreateWithComponent, leafDepth, false, Engine::PrimitiveType::Cube,
            NLS_TYPEOF(Engine::RigidbodyComponent).GetName());
        addChild("Box Collider", ContextCommand::CreateWithComponent, leafDepth, false, Engine::PrimitiveType::Cube,
            NLS_TYPEOF(Engine::PhysicsColliderComponent).GetName());
        addChild("Character Controller", ContextCommand::CreateWithComponent, leafDepth, false, Engine::PrimitiveType::Cube,
            NLS_TYPEOF(Engine::CharacterControllerComponent).GetName());

        addChild("Lights", ContextCommand::None, childDepth, true);
        addChild("Light", ContextCommand::CreateWithComponent, leafDepth, false, Engine::PrimitiveType::Cube,
            NLS_TYPEOF(Engine::LightComponent).GetName());

        addChild("Audio", ContextCommand::None, childDepth, true);
        addChild("Audio Source", ContextCommand::CreateWithComponent, leafDepth, false, Engine::PrimitiveType::Cube,
            NLS_TYPEOF(Engine::AudioSourceComponent).GetName());

        addChild("Effects", ContextCommand::None, childDepth, true);
        addChild("Particle System", ContextCommand::CreateWithComponent, leafDepth, false, Engine::PrimitiveType::Cube,
            NLS_TYPEOF(Engine::ParticleSystemComponent).GetName());

        addChild("UI", ContextCommand::None, childDepth, true);
        addChild("Canvas", ContextCommand::CreateWithComponent, leafDepth, false, Engine::PrimitiveType::Cube,
            NLS_TYPEOF(Engine::UICanvasComponent).GetName());

        addChild("Animation", ContextCommand::None, childDepth, true);
        addChild("Animator", ContextCommand::CreateWithComponent, leafDepth, false, Engine::PrimitiveType::Cube,
            NLS_TYPEOF(Engine::AnimatorComponent).GetName());

        addChild("Others", ContextCommand::None, childDepth, true);
        addChild("Camera", ContextCommand::CreateWithComponent, leafDepth, false, Engine::PrimitiveType::Cube,
            NLS_TYPEOF(Engine::CameraComponent).GetName());
        addChild("Skybox", ContextCommand::CreateWithComponent, leafDepth, false, Engine::PrimitiveType::Cube,
            NLS_TYPEOF(Engine::SkyBoxComponent).GetName());
    };

    if (m_columnMenuOpen || m_contextMenuIdentity == kColumnMenuIdentity)
    {
        for (const auto& desc : kHierarchyColumnDescs)
        {
            const std::string title = desc.utility
                ? (std::string(desc.id) == "Visibility" ? "Visibility" : "Picking")
                : desc.title;
            addColumnRow(desc.id, title);
        }
        addSeparator();
        addTop("Auto stretch Name Column", ContextCommand::ToggleStretchName);
        rows.back().checkable = true;
        rows.back().checked = m_treeState.stretchNameColumn;
        addTop("Reset Columns", ContextCommand::ResetColumnsCmd);
    }
    else if (m_contextMenuIdentity == kCreateMenuIdentity)
    {
        addCreateRows(false);
    }
    else if (m_contextMenuIdentity == kBackgroundMenuIdentity)
    {
        const bool canPaste = CanPasteGameObjectsFromClipboard();
        addTop("Paste", ContextCommand::Paste, false, canPaste);
        addTop("Paste Special", ContextCommand::None, true, canPaste);
        addChild("Paste as Child (Keep Local Transform)", ContextCommand::PasteAsChildLocal, 1u);
        addChild("Paste as Child (Keep World Transform)", ContextCommand::PasteAsChildWorld, 1u);
        addSeparator();
        addCreateRows(true);
        addSeparator();
        addTop("Select All", ContextCommand::SelectAll);
        addSeparator();
        addTop("Expand All", ContextCommand::ExpandAllCmd);
        addTop("Collapse All", ContextCommand::CollapseAllCmd);
    }
    else if (auto* scene = ResolveSceneHeader(m_contextMenuIdentity))
    {
        const bool hasContext = Core::ServiceLocator::Contains<Context>();
        const auto sceneCount = hasContext
            ? Core::ServiceLocator::Get<Context>().sceneManager.GetLoadedScenes().size() : 0u;
        const auto sourcePath = hasContext
            ? Core::ServiceLocator::Get<Context>().sceneManager.GetSceneSourcePath(*scene) : std::string{};
        const bool active = hasContext && Core::ServiceLocator::Get<Context>().sceneManager.GetCurrentScene() == scene;
        const bool playing = hasContext && Core::ServiceLocator::Get<Context>().sceneManager.IsPlaySandboxActive();
        const bool isPrefabStage = hasContext && Core::ServiceLocator::Get<Context>().activePrefabStage &&
            Core::ServiceLocator::Get<Context>().activePrefabStage->stageScene.get() == scene;
        if (isPrefabStage)
        {
            const bool dirty = Core::ServiceLocator::Get<Context>().activePrefabStage->dirty;
            addTop("Save Prefab", ContextCommand::SavePrefabStage, false, dirty && !playing);
            addTop("Exit Prefab Stage", ContextCommand::ClosePrefabStage, false, !playing);
        }
        else
        {
            addTop("Set Active Scene", ContextCommand::SetActiveScene, false, !active && !playing);
            addSeparator();
            addTop("Save Scene", ContextCommand::SaveScene, false, !sourcePath.empty() && !playing);
            addTop("Save Scene As…", ContextCommand::SaveSceneAs, false, !playing);
            if (sceneCount > 1u)
                addTop("Save All", ContextCommand::SaveAllScenes, false, !playing);
            addSeparator();
            addTop("Unload Scene", ContextCommand::UnloadScene, false, sceneCount > 1u && !playing);
            addTop("Remove Scene", ContextCommand::RemoveScene, false, sceneCount > 1u && !playing);
            {
                bool dirty = false;
                if (hasContext)
                {
                    for (const auto& info : Core::ServiceLocator::Get<Context>().sceneManager.GetLoadedScenes())
                        if (info.scene == scene)
                            dirty = info.dirty;
                }
                addTop("Discard Changes", ContextCommand::DiscardSceneChanges, false,
                    dirty && !sourcePath.empty() && !playing);
            }
            addSeparator();
            addTop("Find In Project", ContextCommand::FindSceneInProject, false, !sourcePath.empty());
            addTop("Add New Scene", ContextCommand::AddNewScene, false, !playing);
            addTop("Add Scene…", ContextCommand::LoadSceneAdditive, false, !playing);
        }
    }
    else
    {
        // Object menu order: clipboard, rename/delete, selection, find references, visibility,
        // default parent, prefab, create.
        const bool hasSelection = !m_treeState.selectedIds.empty();
        const bool canPaste = CanPasteGameObjectsFromClipboard();
        addTop("Focus", ContextCommand::Focus, false, true, "F");
        addTop("Cut", ContextCommand::Cut, false, hasSelection, "Ctrl+X");
        addTop("Copy", ContextCommand::Copy, false, hasSelection, "Ctrl+C");
        addTop("Paste", ContextCommand::Paste, false, canPaste, "Ctrl+V");
        addTop("Paste Special", ContextCommand::None, true, canPaste);
        addChild("Paste as Child (Keep Local Transform)", ContextCommand::PasteAsChildLocal, 1u);
        addChild("Paste as Child (Keep World Transform)", ContextCommand::PasteAsChildWorld, 1u);
        addSeparator();
        addTop("Rename", ContextCommand::Rename, false, m_treeState.selectedIds.size() == 1u, "F2");
        addTop("Duplicate", ContextCommand::Duplicate, false, hasSelection, "Ctrl+D");
        addTop("Delete", ContextCommand::Delete, false, hasSelection, "Del");
        addSeparator();
        addTop("Select All", ContextCommand::SelectAll, false, true, "Ctrl+A");
        addTop("Deselect All", ContextCommand::DeselectAll, false, hasSelection);
        addTop("Invert Selection", ContextCommand::InvertSelection, false, hasSelection);
        addTop("Select Children", ContextCommand::SelectChildren, false, hasSelection);
        addSeparator();
        addTop("Find References In Scene", ContextCommand::FindReferences, false, hasSelection);
        addSeparator();

    // Scene Visibility is a submenu because its four rows are variations of one decision; listed inline they would
    // bury the commands below them.
    addTop("Scene Visibility", ContextCommand::None, true);
    addChild("Hide (with children)", ContextCommand::HideWithChildren, 1u);
    addChild("Show (with children)", ContextCommand::ShowWithChildren, 1u);
    addChild("Hide this object", ContextCommand::HideThisObject, 1u);
    addChild("Show this object", ContextCommand::ShowThisObject, 1u);

    if (m_defaultParentIdentity == m_contextMenuIdentity)
        addTop("Clear Default Parent", ContextCommand::ClearDefaultParent);
    else
        addTop("Set as Default Parent", ContextCommand::SetDefaultParent);

    if (auto* menuObject = ResolveObject(m_contextMenuIdentity);
        menuObject != nullptr && Core::ServiceLocator::Contains<Context>())
    {
        auto& registry = Core::ServiceLocator::Get<Context>().prefabInstanceRegistry;
        if (const auto* record = registry.FindRootInstance(*menuObject))
        {
            const bool isInstanceRoot = record->instanceRoot == menuObject;
            addSeparator();
            addTop("Prefab", ContextCommand::None, true);
            addChild("Open in Context", ContextCommand::OpenPrefabContext, 1u);
            addChild("Select Asset", ContextCommand::SelectPrefabAsset, 1u);
            addChild("Select Root", ContextCommand::SelectPrefabRoot, 1u);
            // Select Root is only meaningful below the root; keep it present
            // but the handler no-ops at the root.
            rows.back().enabled = !isInstanceRoot;
            addChild("Unpack", ContextCommand::UnpackPrefab, 1u, false, Engine::PrimitiveType::Cube, {});
            rows.back().enabled = isInstanceRoot;
            addChild("Unpack Completely", ContextCommand::UnpackPrefabCompletely, 1u, false, Engine::PrimitiveType::Cube, {});
            rows.back().enabled = isInstanceRoot;
        }
    }

    addSeparator();
    addCreateRows(true);
    }

    // Convert the flat depth rows into the shared GenericMenu's nested item
    // tree. The menu owns hover/submenu/scroll state across rebuilds; leaf
    // actions dispatch through the same ContextCommandBinding table.
    std::function<std::vector<UI::GenericMenuItem>(size_t&, uint32_t)> buildLevel;
    buildLevel = [this, &rows, &buildLevel](size_t& index, const uint32_t depth) {
            std::vector<UI::GenericMenuItem> items;
            while (index < rows.size())
            {
                const auto& row = rows[index];
                if (row.depth < depth)
                    break;
                const size_t flatIndex = index;
                ++index;
                UI::GenericMenuItem item;
                if (row.separator)
                {
                    item.separator = true;
                    items.push_back(std::move(item));
                    continue;
                }
                item.label = row.label;
                item.shortcut = row.shortcut;
                item.enabled = row.enabled;
                item.checked = row.checked;
                if (row.submenu)
                {
                    item.submenu = buildLevel(index, depth + 1u);
                }
                else
                {
                    const ContextCommandBinding binding{
                        row.action, flatIndex, false, row.primitive, row.componentTypeName, row.columnId};
                    item.action = [this, binding]() { HandleContextCommand(binding); };
                }
                items.push_back(std::move(item));
            }
            return items;
        };
    size_t cursor = 0;
    auto rootItems = buildLevel(cursor, 0u);

    for (auto& item : rootItems)
    {
        if (item.separator)
            m_contextMenuControl->AddSeparator();
        else if (!item.submenu.empty())
            m_contextMenuControl->AddSubmenu(item.label, std::move(item.submenu), item.enabled);
        else
            m_contextMenuControl->AddItem(item.label, std::move(item.action), item.checked, item.enabled, item.shortcut);
    }
}

void Hierarchy::HandleContextCommand(const ContextCommandBinding& binding)
{
    const auto command = binding.action;
    if (command == ContextCommand::ToggleColumn)
    {
        SetColumnVisible(binding.columnId, !IsColumnVisible(binding.columnId));
        SavePersistedViewState();
        return;
    }
    if (command == ContextCommand::ResetColumnsCmd)
    {
        ResetColumns();
        SavePersistedViewState();
        return;
    }
    if (command == ContextCommand::ToggleStretchName)
    {
        m_treeState.stretchNameColumn = !m_treeState.stretchNameColumn;
        SavePersistedViewState();
        return;
    }

    if (m_contextMenuIdentity == kBackgroundMenuIdentity || m_contextMenuIdentity == kCreateMenuIdentity)
    {
        switch (command)
        {
        case ContextCommand::Paste: PasteClipboard(false, false); return;
        case ContextCommand::PasteAsChildLocal: PasteClipboard(true, false); return;
        case ContextCommand::PasteAsChildWorld: PasteClipboard(true, true); return;
        case ContextCommand::SelectAll: SelectAllVisible(); return;
        case ContextCommand::ExpandAllCmd: ExpandAll(); return;
        case ContextCommand::CollapseAllCmd: CollapseAll(); return;
        case ContextCommand::CreateEmptyChild:
        case ContextCommand::CreatePrimitive:
        case ContextCommand::CreateWithComponent:
        {
            if (!Core::ServiceLocator::Contains<EditorUndoService>())
            {
                NLS_LOG_WARNING("Hierarchy: no undo service in the locator; creation was not applied");
                return;
            }
            auto* parent = ResolveDefaultParent();
            auto* scene = parent != nullptr ? parent->GetScene() : DisplayedScene();
            if (scene == nullptr)
                return;
            auto& undoService = Core::ServiceLocator::Get<EditorUndoService>();
            const auto scope = ResolveSceneUndoScope(*scene);
            const auto report = [this](const NLS::Editor::ExecuteResult& result) {
                if (!result.Succeeded())
                    NLS_LOG_WARNING("Hierarchy: creation was refused: " + result.message);
                else
                    FrameAndRenameCreated();
            };
            if (command == ContextCommand::CreateEmptyChild)
                report(CreateEmptyGameObject(undoService, *scene, parent, scope, "GameObject"));
            else if (command == ContextCommand::CreatePrimitive)
                report(CreatePrimitiveGameObject(undoService, *scene, parent, binding.primitive, scope));
            else
                report(CreateGameObjectWithComponent(undoService, *scene, parent, binding.componentTypeName, scope));
            return;
        }
        default:
            return;
        }
    }

    auto* targetScene = ResolveSceneHeader(m_contextMenuIdentity);
    if (targetScene != nullptr)
    {
        if (!Core::ServiceLocator::Contains<Context>())
            return;
        auto& context = Core::ServiceLocator::Get<Context>();
        auto& manager = context.sceneManager;
        switch (binding.action)
        {
        case ContextCommand::SavePrefabStage:
            if (Core::ServiceLocator::Contains<EditorActions>())
                static_cast<void>(Core::ServiceLocator::Get<EditorActions>().SaveActivePrefabStage());
            return;
        case ContextCommand::ClosePrefabStage:
            if (Core::ServiceLocator::Contains<EditorActions>())
                static_cast<void>(Core::ServiceLocator::Get<EditorActions>().CloseActivePrefabStage(true));
            return;
        case ContextCommand::SetActiveScene:
            static_cast<void>(manager.SetActiveScene(*targetScene));
            return;
        case ContextCommand::SaveScene:
        {
            const auto path = manager.GetSceneSourcePath(*targetScene);
            if (!path.empty())
            {
                if (Core::ServiceLocator::Contains<EditorActions>())
                    static_cast<void>(Core::ServiceLocator::Get<EditorActions>().SaveSceneTo(*targetScene, path));
                else
                    static_cast<void>(manager.SaveScene(*targetScene, path));
            }
            return;
        }
        case ContextCommand::SaveSceneAs:
            if (Core::ServiceLocator::Contains<EditorActions>())
                Core::ServiceLocator::Get<EditorActions>().SaveSceneAs(*targetScene);
            return;
        case ContextCommand::SaveAllScenes:
            if (!Core::ServiceLocator::Contains<EditorActions>())
                return;
            for (const auto& info : manager.GetLoadedScenes())
            {
                if (!info.scene)
                    continue;
                if (info.sourcePath.empty())
                    Core::ServiceLocator::Get<EditorActions>().SaveSceneAs(*info.scene);
                else
                    static_cast<void>(Core::ServiceLocator::Get<EditorActions>().SaveSceneTo(*info.scene, info.sourcePath));
            }
            return;
        case ContextCommand::LoadSceneAdditive:
        {
            NLS::Dialogs::OpenFileDialog dialog("Add Scene", context.projectAssetsPath, {"Nullus Scene", "*.scene"});
            for (const auto& path : dialog.Result())
            {
                const bool loaded = Core::ServiceLocator::Contains<EditorActions>()
                    ? Core::ServiceLocator::Get<EditorActions>().LoadSceneAdditiveFromDisk(path, true)
                    : manager.LoadSceneAdditive(path, true);
                if (!loaded)
                    NLS_LOG_WARNING("Hierarchy could not add scene: " + path);
            }
            return;
        }
        case ContextCommand::RemoveScene:
            static_cast<void>(manager.UnloadScene(*targetScene));
            return;
        case ContextCommand::UnloadScene:
            static_cast<void>(manager.UnloadScene(*targetScene));
            return;
        case ContextCommand::DiscardSceneChanges:
        {
            const auto path = manager.GetSceneSourcePath(*targetScene);
            if (path.empty())
                return;
            const bool wasActive = manager.GetCurrentScene() == targetScene;
            static_cast<void>(manager.UnloadScene(*targetScene));
            if (!manager.LoadSceneAdditive(path, true))
            {
                NLS_LOG_WARNING("Hierarchy could not reload the discarded scene: " + path);
                return;
            }
            if (wasActive)
            {
                for (const auto& info : manager.GetLoadedScenes())
                {
                    if (info.scene != nullptr && info.sourcePath == path)
                    {
                        static_cast<void>(manager.SetActiveScene(*info.scene));
                        break;
                    }
                }
            }
            return;
        }
        case ContextCommand::FindSceneInProject:
        {
            const auto path = manager.GetSceneSourcePath(*targetScene);
            if (!path.empty() && Core::ServiceLocator::Contains<EditorActions>())
                static_cast<void>(Core::ServiceLocator::Get<EditorActions>().PingAsset(path));
            return;
        }
        case ContextCommand::AddNewScene:
            static_cast<void>(manager.CreateEmptyAdditiveScene("New Scene"));
            return;
        default:
            return;
        }
    }

    auto* target = ResolveObject(m_contextMenuIdentity);
    if (target == nullptr)
        return;
    Engine::GameObject& object = *target;
    switch (command)
    {
    case ContextCommand::Focus:
        FrameObject(object);
        return;
    case ContextCommand::Rename:
        BeginRename(m_contextMenuIdentity);
        return;
    case ContextCommand::Cut:
        CopyCutSelection(true);
        return;
    case ContextCommand::Copy:
        CopyCutSelection(false);
        return;
    case ContextCommand::Paste:
        PasteClipboard(false, false);
        return;
    case ContextCommand::PasteAsChildLocal:
        PasteClipboard(true, false);
        return;
    case ContextCommand::PasteAsChildWorld:
        PasteClipboard(true, true);
        return;
    case ContextCommand::SelectAll:
        SelectAllVisible();
        return;
    case ContextCommand::DeselectAll:
        ClearSelection();
        return;
    case ContextCommand::InvertSelection:
    {
        const std::unordered_set<uint64_t> selectedSet(
            m_treeState.selectedIds.begin(), m_treeState.selectedIds.end());
        InspectorTargetSet targets;
        for (const auto id : m_visibleRowIdentities)
        {
            if (!selectedSet.contains(id))
            {
                if (const auto* inverted = ResolveObject(id))
                    targets.targets.push_back(InspectorTargetHandle::FromObject(
                        *inverted, InspectorTargetKind::GameObject));
            }
        }
        EditorSelectionService::Get().SetSelection(std::move(targets));
        m_acceptSelectionSync = true;
        SyncSelection();
        m_acceptSelectionSync = false;
        return;
    }
    case ContextCommand::SelectChildren:
    {
        InspectorTargetSet targets;
        for (auto* selectedObject : CollectSelectedObjects())
        {
            for (auto* child : selectedObject->GetChildren())
            {
                if (child != nullptr)
                    targets.targets.push_back(InspectorTargetHandle::FromObject(
                        *child, InspectorTargetKind::GameObject));
            }
        }
        EditorSelectionService::Get().SetSelection(std::move(targets));
        m_acceptSelectionSync = true;
        SyncSelection();
        m_acceptSelectionSync = false;
        return;
    }
    case ContextCommand::FindReferences:
    {
        std::vector<const NLS::Object*> wanted;
        wanted.push_back(&object);
        if (const auto* transform = object.GetTransform())
            wanted.push_back(transform);
        for (const auto& component : object.GetComponents())
            if (component)
                wanted.push_back(component.get());
        const auto referencesTarget = [&wanted](NLS::Object* candidate) {
            return candidate != nullptr &&
                std::find(wanted.begin(), wanted.end(), candidate) != wanted.end();
        };
        std::vector<Engine::GameObject*> found;
        for (auto* scene : DisplayedScenes())
        {
            if (scene == nullptr)
                continue;
            for (auto* candidateObject : scene->GetGameObjects())
            {
                if (candidateObject == nullptr || candidateObject == &object)
                    continue;
                bool references = false;
                for (const auto& component : candidateObject->GetComponents())
                {
                    if (!component)
                        continue;
                    const auto type = component->GetType();
                    if (!type.IsValid())
                        continue;
                    const meta::Variant instance(component.get(), type, meta::raw_object);
                    for (const auto& field : type.GetFields())
                    {
                        const auto value = field.GetValue(instance);
                        if (value.IsValid() && referencesTarget(value.GetObjectPointer()))
                        {
                            references = true;
                            break;
                        }
                    }
                    if (references)
                        break;
                }
                if (references)
                    found.push_back(candidateObject);
            }
        }
        InspectorTargetSet targets;
        for (auto* referencing : found)
            targets.targets.push_back(InspectorTargetHandle::FromObject(
                *referencing, InspectorTargetKind::GameObject));
        EditorSelectionService::Get().SetSelection(std::move(targets));
        m_acceptSelectionSync = true;
        SyncSelection();
        m_acceptSelectionSync = false;
        NLS_LOG_INFO("Hierarchy: Find References In Scene found " + std::to_string(found.size()) +
            " GameObject(s) referencing '" + object.GetName() + "'.");
        return;
    }
    case ContextCommand::SetDefaultParent:
        m_defaultParentIdentity = m_contextMenuIdentity;
        InvalidateBuild();
        return;
    case ContextCommand::ClearDefaultParent:
        m_defaultParentIdentity = 0u;
        InvalidateBuild();
        return;
    case ContextCommand::OpenPrefabContext:
    case ContextCommand::SelectPrefabAsset:
    case ContextCommand::SelectPrefabRoot:
    case ContextCommand::UnpackPrefab:
    case ContextCommand::UnpackPrefabCompletely:
    {
        if (!Core::ServiceLocator::Contains<Context>())
            return;
        auto& context = Core::ServiceLocator::Get<Context>();
        auto* record = context.prefabInstanceRegistry.FindRootInstance(object);
        if (record == nullptr)
        {
            NLS_LOG_WARNING("Hierarchy: '" + object.GetName() + "' is not part of a prefab instance.");
            return;
        }
        if (command == ContextCommand::SelectPrefabRoot)
        {
            if (record->instanceRoot != nullptr && record->instanceRoot != &object)
                SelectIdentity(RowIdentity(*record->instanceRoot));
            return;
        }
        if (command == ContextCommand::UnpackPrefab || command == ContextCommand::UnpackPrefabCompletely)
        {
            const auto result = PrefabUtilityFacade {}.UnpackPrefabInstance(
                *record,
                command == ContextCommand::UnpackPrefabCompletely
                    ? PrefabUnpackMode::Completely
                    : PrefabUnpackMode::OutermostRoot);
            if (result.status != PrefabOperationStatus::Committed)
                NLS_LOG_WARNING("Hierarchy: unpacking '" + object.GetName() + "' was refused.");
            else
                InvalidateBuild();
            return;
        }
        const auto projectRoot = std::filesystem::path(context.projectAssetsPath).parent_path();
        const auto databaseRoots = MakeProjectEditorAssetRoots(projectRoot);
        if (!NLS::Editor::AssetDatabase::Refresh(databaseRoots))
        {
            NLS_LOG_WARNING("Hierarchy: the asset database could not be refreshed for the prefab asset path.");
            return;
        }
        const auto assetPath = NLS::Editor::AssetDatabase::GUIDToAssetPath(record->prefabAssetId.ToString(), databaseRoots);
        if (assetPath.empty() || !Core::ServiceLocator::Contains<EditorActions>())
        {
            NLS_LOG_WARNING("Hierarchy: the prefab asset path could not be resolved.");
            return;
        }
        if (command == ContextCommand::OpenPrefabContext)
        {
            std::string error;
            if (!Core::ServiceLocator::Get<EditorActions>().OpenPrefabStageFromAsset(
                    assetPath, record->prefabSubAssetKey, error))
                NLS_LOG_WARNING("Hierarchy could not open the prefab stage: " + error);
        }
        else
        {
            static_cast<void>(Core::ServiceLocator::Get<EditorActions>().PingAsset(assetPath));
        }
        return;
    }
    default:
        break;
    }

    if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
    {
        NLS_LOG_WARNING("Hierarchy: no undo service in the locator; the command was not applied");
        return;
    }
    auto& undoService = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>();

    const auto scope = UndoScopeFor(object);

    std::array<Engine::GameObject*, 1> single {&object};

    switch (command)
    {
    case ContextCommand::HideWithChildren:
    case ContextCommand::ShowWithChildren:
    case ContextCommand::HideThisObject:
    case ContextCommand::ShowThisObject:
    {
        // Visibility is a Scene View concern: the view owns what is drawn and the state it derives from. The hierarchy
        // asks the view instead of writing a flag of its own, so hiding a row here and hiding it there are one act.
        //
        // A missing Scene View is reported rather than silently ignored -- a command that appears to do nothing because
        // the panel is closed is a bug report waiting to happen.
        if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
        {
            NLS_LOG_WARNING("Hierarchy: no EditorActions service; the visibility command was not applied");
            break;
        }
        auto* sceneView = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>()
            .GetPanelsManager()
            .TryGetPanelAs<NLS::Editor::SceneView>("Scene View");
        if (sceneView == nullptr)
        {
            NLS_LOG_WARNING("Hierarchy: the Scene View is unavailable; the visibility command was not applied");
            break;
        }

        const bool visible = command == ContextCommand::ShowWithChildren ||
            command == ContextCommand::ShowThisObject;
        const bool includeChildren = command == ContextCommand::HideWithChildren ||
            command == ContextCommand::ShowWithChildren;
        sceneView->SetObjectVisibility(object, visible, includeChildren);
        break;
    }
    case ContextCommand::Duplicate:
    {
        const auto result = DuplicateGameObjects(undoService, single, scope);
        if (!result.Succeeded())
            NLS_LOG_WARNING("Hierarchy: duplicate of '" + object.GetName() + "' was refused");
        break;
    }
    case ContextCommand::Delete:
    {
        const auto result = DeleteGameObjects(undoService, single, scope);
        if (!result.Succeeded())
            NLS_LOG_WARNING("Hierarchy: delete of '" + object.GetName() + "' was refused");
        break;
    }
    case ContextCommand::CreateEmptyChild:
    case ContextCommand::CreatePrimitive:
    case ContextCommand::CreateWithComponent:
    {
        // All three creation commands share the same shape: resolve the scene, call the subtree command that the
        // creation menu and drag/drop also use, and report a refusal rather than leaving the scene half-changed.
        auto* scene = object.GetScene();
        if (scene == nullptr)
        {
            NLS_LOG_WARNING("Hierarchy: cannot create a child of '" + object.GetName() +
                "' because it has no scene");
            break;
        }

        const auto report = [this, &object](const NLS::Editor::ExecuteResult& result)
        {
            if (!result.Succeeded())
                NLS_LOG_WARNING("Hierarchy: creation under '" + object.GetName() +
                    "' was refused: " + result.message);
            else
                FrameAndRenameCreated();
        };

        if (command == ContextCommand::CreateEmptyChild)
        {
            // A created object gets a name of its own rather than the engine's default, so the tree reads as a new
            // object rather than as another copy of whatever the default is.
            report(CreateEmptyGameObject(
                undoService, *scene, &object, scope, "GameObject"));
        }
        else if (command == ContextCommand::CreatePrimitive)
        {
            report(CreatePrimitiveGameObject(
                undoService, *scene, &object, binding.primitive, scope));
        }
        else
        {
            // The component type arrives as the name the reflection registry knows, which is what the creation command
            // resolves. Passing a name rather than a type keeps this dispatcher free of a template over every component
            // the menu can create.
            report(CreateGameObjectWithComponent(
                undoService, *scene, &object, binding.componentTypeName, scope));
        }
        break;
    }
    case ContextCommand::None:
    default:
        break;
    }
}
}
