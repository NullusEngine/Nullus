#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <unordered_set>
#include <vector>

namespace NLS::Editor
{
// Aggregate picking state of a set of objects.
enum class ScenePickingState : uint8_t
{
    AllEnabled,
    AllDisabled,
    Mixed
};

// Editor-only visibility. Object activation and the shared render store are untouched.
class SceneVisibilityState
{
public:
    void BindScene(const void* scene, int32_t instanceId = 0)
    {
        if (scene == m_scene && instanceId == m_sceneInstanceId) return;
        m_scene = scene;
        m_sceneInstanceId = instanceId;
        ShowAll();
    }
    void SetHidden(std::span<const int32_t> ids, bool hidden)
    {
        bool changed = false;
        for (const auto id : ids)
            if (id != 0) changed |= hidden ? m_hidden.insert(id).second : m_hidden.erase(id) != 0;
        if (changed) ++m_revision;
    }
    // Picking is the Scene View's per-object pickability, independent of visibility: an object
    // can be visible yet not pickable.
    void SetPickingDisabled(std::span<const int32_t> ids, bool disabled)
    {
        bool changed = false;
        for (const auto id : ids)
            if (id != 0) changed |= disabled ? m_pickingDisabled.insert(id).second : m_pickingDisabled.erase(id) != 0;
        if (changed) ++m_revision;
    }
    [[nodiscard]] bool IsPickingDisabled(int32_t id) const
    {
        return id != 0 && m_pickingDisabled.contains(id);
    }
    [[nodiscard]] bool HasPickingDisabledObjects() const { return !m_pickingDisabled.empty(); }
    [[nodiscard]] ScenePickingState GetPickingState(std::span<const int32_t> ids) const
    {
        bool anyEnabled = false;
        bool anyDisabled = false;
        for (const auto id : ids)
        {
            if (id == 0) continue;
            if (m_pickingDisabled.contains(id)) anyDisabled = true;
            else anyEnabled = true;
        }
        if (anyEnabled && anyDisabled) return ScenePickingState::Mixed;
        return anyDisabled ? ScenePickingState::AllDisabled : ScenePickingState::AllEnabled;
    }
    void EnablePicking(std::span<const int32_t> ids) { SetPickingDisabled(ids, false); }
    void DisablePicking(std::span<const int32_t> ids) { SetPickingDisabled(ids, true); }
    // Scene View search is a transient filter, not a user visibility edit: it never shows in
    // IsHidden (the Hierarchy must not dim rows) but does feed the renderer's hidden ids.
    void ReplaceSearchHidden(std::span<const int32_t> ids)
    {
        std::unordered_set<int32_t> next;
        for (const auto id : ids)
            if (id != 0)
                next.insert(id);
        if (next == m_searchHidden)
            return;
        m_searchHidden = std::move(next);
        ++m_revision;
    }
    void ClearSearchHidden()
    {
        if (m_searchHidden.empty())
            return;
        m_searchHidden.clear();
        ++m_revision;
    }
    [[nodiscard]] bool IsSearchHidden(int32_t id) const { return m_searchHidden.contains(id); }
    [[nodiscard]] std::vector<int32_t> CaptureSearchHiddenIds(std::span<const int32_t> sceneIds) const
    {
        std::vector<int32_t> result;
        for (const auto id : sceneIds)
            if (m_searchHidden.contains(id))
                result.push_back(id);
        std::sort(result.begin(), result.end());
        result.erase(std::unique(result.begin(), result.end()), result.end());
        return result;
    }
    void Isolate(std::span<const int32_t> visibleIds)
    {
        m_isolated = {visibleIds.begin(), visibleIds.end()};
        m_isolating = !m_isolated.empty();
        ++m_revision;
    }
    void ExitIsolation()
    {
        if (!m_isolating) return;
        m_isolating = false;
        m_isolated.clear();
        ++m_revision;
    }
    void ShowAll()
    {
        m_hidden.clear();
        m_searchHidden.clear();
        m_pickingDisabled.clear();
        m_isolated.clear();
        m_isolating = false;
        ++m_revision;
    }
    bool IsHidden(int32_t id) const
    {
        return m_hidden.contains(id) || (m_isolating && !m_isolated.contains(id));
    }
    bool HasHiddenObjects() const { return !m_hidden.empty() || m_isolating; }
    bool IsIsolating() const { return m_isolating; }
    uint64_t Revision() const { return m_revision; }
    std::vector<int32_t> CaptureHiddenIds(std::span<const int32_t> sceneIds, bool enabled) const
    {
        std::vector<int32_t> result;
        if (enabled)
            for (const auto id : sceneIds)
                if (IsHidden(id)) result.push_back(id);
        std::sort(result.begin(), result.end());
        result.erase(std::unique(result.begin(), result.end()), result.end());
        return result;
    }
private:
    const void* m_scene = nullptr;
    int32_t m_sceneInstanceId = 0;
    std::unordered_set<int32_t> m_hidden;
    std::unordered_set<int32_t> m_searchHidden;
    std::unordered_set<int32_t> m_pickingDisabled;
    std::unordered_set<int32_t> m_isolated;
    uint64_t m_revision = 0;
    bool m_isolating = false;
};
}
