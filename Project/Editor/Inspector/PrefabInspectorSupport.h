#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "Inspector/InspectorTypes.h"

namespace NLS::Editor
{
class PrefabInstanceRegistry;
}

namespace NLS::Editor
{
// The Inspector keeps only stable target handles. This service resolves the
// live prefab instance when a menu is opened or an action is executed.
enum class PrefabInspectorActionKind : uint8_t
{
    Apply,
    Revert
};

struct PrefabInspectorAction
{
    PrefabInspectorActionKind kind = PrefabInspectorActionKind::Apply;
    std::string label;
    std::string tooltip;
    bool enabled = false;
};

// Holds the discovered prefab override snapshot for one Inspector revision.
// Inspector controls can query as many property nodes as they need without
// re-discovering the same prefab graph for every row.
class PrefabOverrideQuery final
{
public:
    PrefabOverrideQuery();
    ~PrefabOverrideQuery();

    PrefabOverrideQuery(const PrefabOverrideQuery&) = delete;
    PrefabOverrideQuery& operator=(const PrefabOverrideQuery&) = delete;

    // Starts one marker refresh. The per-instance index and its node lookup
    // tables persist across selections; content changes call InvalidateAll()
    // explicitly so a later selection cannot reuse stale markers.
    void BeginRefresh();
    void InvalidateAll();

    [[nodiscard]] PrefabOverrideState GetState(const PropertyNode& node);
    [[nodiscard]] bool HasInstance(const InspectorTargetHandle& target) const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// Re-evaluate override presentation without rebuilding field serialization.
// This keeps ordinary property previews from allocating a new widget/model
// tree while still updating prefab markers after an edit transaction ends.
void RefreshPrefabOverrideStates(InspectorPresentation& presentation);
void RefreshPrefabOverrideStates(
    InspectorPresentation& presentation,
    PrefabOverrideQuery& query);

/** @brief Identifies the prefab instance state that supplies Inspector override markers.
 * @return The current registry revision, or zero when prefab services are unavailable.
 */
[[nodiscard]] uint64_t GetPrefabInspectorRevision();
[[nodiscard]] PrefabOverrideState GetPrefabOverrideState(const PropertyNode& node);
// True when the component exists only on the prefab instance (an Added Component override).
// That component's titlebar is tinted and its title rendered in bold.
[[nodiscard]] bool IsAddedPrefabComponent(const PropertyNode& componentNode);
// True when the selection resolves to a connected prefab instance (not unpacked).
[[nodiscard]] bool IsPrefabInstanceTarget(const InspectorTargetSet& targets);
// Source components that the prefab instance no longer has (Removed Component overrides).
struct RemovedPrefabComponent
{
    std::string typeName;
    std::string displayName;
    std::string sourceObjectId;
};
[[nodiscard]] std::vector<RemovedPrefabComponent> GetRemovedPrefabComponents(
    const InspectorTargetSet& targets);
bool RestoreRemovedPrefabComponent(const InspectorTargetSet& targets,
    const std::string& sourceObjectId, std::string& error);
// Prefab source metadata for the Inspector header. The display name is cheap (derived from the
// instance's sub-asset key); the asset path resolves through the asset database on demand and is
// cached per asset id.
[[nodiscard]] std::string GetPrefabSourceDisplayName(const InspectorTargetSet& targets);
[[nodiscard]] std::string ResolvePrefabSourceAssetPath(const InspectorTargetSet& targets);
[[nodiscard]] std::string GetPrefabSourceSubAssetKey(const InspectorTargetSet& targets);
[[nodiscard]] std::vector<PrefabInspectorAction> GetPrefabInspectorActions(const PropertyNode& node);
[[nodiscard]] std::vector<PrefabInspectorAction> GetPrefabInspectorActions(const InspectorTargetSet& targets);

// One row in the Prefab Overrides menu. `identity` is a stable key derived from the patch so an
// action can re-resolve the override after the menu was built (the menu outlives the build frame).
struct PrefabOverrideMenuItem
{
    std::string label;
    std::string identity;
    bool canApply = false;
    bool canRevert = false;
};
[[nodiscard]] std::vector<PrefabOverrideMenuItem> GetPrefabOverrideMenuItems(
    const InspectorTargetSet& targets);
bool ExecutePrefabOverrideMenuItem(
    const InspectorTargetSet& targets,
    const std::string& identity,
    PrefabInspectorActionKind action,
    std::string& error);

bool ExecutePrefabInspectorAction(
    const PropertyNode& node,
    PrefabInspectorActionKind action,
    std::string& error);
bool ExecutePrefabInspectorAction(
    const InspectorTargetSet& targets,
    PrefabInspectorActionKind action,
    std::string& error);

#if defined(NLS_ENABLE_TEST_HOOKS)
namespace TestHooks
{
// Keeps Prefab Inspector action tests independent of the graphics-heavy editor
// context while exercising the same menu and Undo entry points as production.
class ScopedPrefabInspectorServicesForTesting final
{
public:
    explicit ScopedPrefabInspectorServicesForTesting(
        PrefabInstanceRegistry& instanceRegistry,
        std::filesystem::path projectAssetsPath = {});
    ~ScopedPrefabInspectorServicesForTesting();

    ScopedPrefabInspectorServicesForTesting(const ScopedPrefabInspectorServicesForTesting&) = delete;
    ScopedPrefabInspectorServicesForTesting& operator=(const ScopedPrefabInspectorServicesForTesting&) = delete;

private:
    PrefabInstanceRegistry* m_previousInstanceRegistry = nullptr;
    std::filesystem::path m_previousProjectAssetsPath;
};

// Number of cold override-discovery passes performed by PrefabOverrideQuery
// since the last reset. Lets tests prove a selection refresh reused the index
// instead of rescanning the prefab graph.
[[nodiscard]] uint64_t GetPrefabOverrideMarkerDiscoveryCountForTesting();
void ResetPrefabOverrideMarkerDiscoveryCountForTesting();
} // namespace TestHooks
#endif
} // namespace NLS::Editor
