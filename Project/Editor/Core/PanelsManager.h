#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "UI/Panels/DockLayout.h"
#include "UI/Panels/DockLayoutPersistence.h"
#include "UI/Panels/Panel.h"

namespace NLS::UI
{
}

namespace NLS::Editor
{
// Handle the creation and storage of UI panels
//
// The registry owns the panels. This manager provides identity lookup and dock geometry for EditorViewHost.
// The editor's label map is separate from panel identity because labels are user-facing while identities key layouts.
class PanelsManager
{
public:
    PanelsManager();

    /**
     * @brief Creates another numbered tab without reusing an existing layout identity.
     * @param primary Panel that provides the instance factory.
     * @return The registered panel, or null for single-instance types.
     */
    [[nodiscard]] UI::Panel* CreateAdditionalTab(const UI::Panel& primary);

    /**
     * @brief Releases closed factory-created tabs after the host has detached their views.
     */
    void ReleaseClosedTabs();

    /**
    * Create a panel and register it
    *
    * The constructor arguments are forwarded. A panel is constructed with its own spec -- a title, an open state --
    * rather than the window settings the deleted PanelWindow type took, because presentation is the panel's now.
    *
    * @param p_id    the editor's label for the panel
    * @param p_args  forwarded to the panel's constructor
    */
    template<typename T, typename... Args>
    T& CreatePanel(const std::string& p_id, Args&&... p_args)
    {
        static_assert(std::is_base_of_v<UI::Panel, T>,
            "a panel must derive from NLS::UI::Panel; the ImGui window type it used to derive from is gone");

        // The registry takes ownership, and the canvas is told about the registry rather than about each panel.
        auto panel = std::make_unique<T>(p_id, std::forward<Args>(p_args)...);
        T& instance = static_cast<T&>(m_panelRegistry.Add(std::move(panel)));

        // The id the editor uses. Distinct from the panel's own identity, which the layout and focus are keyed by.
        m_panels[p_id] = &instance;
        return instance;
    }

    /**
    * Adds a panel created outside this manager, for example a scripted editor window built at runtime from a managed
    * descriptor. The registry takes ownership so the menu and the canvas always reference a live object.
    */
    UI::Panel& AddPanel(const std::string& p_id, std::unique_ptr<UI::Panel> p_panel)
    {
        UI::Panel& stored = m_panelRegistry.Add(std::move(p_panel));
        m_panels[p_id] = &stored;
        return stored;
    }

    /**
    * Returns the panel identified by the given id casted in the given type
    * @param p_id
    */
    template<typename T>
    T& GetPanelAs(const std::string& p_id)
    {
        return *static_cast<T*>(m_panels[p_id]);
    }

    template<typename T>
    const T& GetPanelAs(const std::string& p_id) const
    {
        return *static_cast<const T*>(m_panels.at(p_id));
    }

    /// <summary>
    /// Returns true when a panel with the given id is already stored.
    /// </summary>
    bool HasPanel(const std::string& p_id) const { return m_panels.find(p_id) != m_panels.end(); }

    /// <summary>
    /// Returns the panel stored under `p_id` as `T`, or null when there is no panel there or it is a different
    /// type.
    ///
    /// GetPanelAs is a static_cast and trusts the caller about both the id and the type. That trust broke once:
    /// after the default hierarchy view changed to a different type, a call site that still named the old type
    /// received the new panel cast to it and invoked a method on it, which crashed the editor during startup.
    /// Dynamic_cast costs a check and makes that class of mistake impossible.
    /// </summary>
    template<typename T>
    T* TryGetPanelAs(const std::string& p_id)
    {
        const auto found = m_panels.find(p_id);
        if (found == m_panels.end())
            return nullptr;

        return dynamic_cast<T*>(found->second);
    }

    // Called at a frame boundary by the editor host.
    bool RemovePanel(const std::string& p_id);

    void DestroyPanels();

    using Layout = std::vector<UI::SavedPanelState>;
    [[nodiscard]] Layout CaptureLayout() const;
    void RestoreLayout(const Layout& layout);
    void InitializeLayout(const std::filesystem::path& path);
    void ResetLayout();
    bool SaveLayout();

    // nested dock tree in the reference layout persisted beside the panel state file. The
    // tree owns split direction, ratio, tab groups, and the selected tab in each
    // leaf; panel state still owns open/floating flags and panel identity.
    void SetWorkspaceLayout(std::string layout);
    [[nodiscard]] const std::string& GetWorkspaceLayout() const { return m_workspaceLayout; }
    [[nodiscard]] const std::string& GetDefaultWorkspaceLayout() const { return m_defaultWorkspaceLayout; }
    // Bumped whenever a layout action replaces the workspace tree (reset, preset, custom layout). The
    // host rebuilds its dock tree every frame and captures the live tree back into the manager; it reads
    // this revision to tell a user dock edit from a layout it must apply before capturing.
    [[nodiscard]] uint64_t GetWorkspaceLayoutRevision() const { return m_workspaceLayoutRevision; }

    // Named layouts live below UserSettings/Layouts. Names are sanitized before they become
    // file names.
    [[nodiscard]] std::vector<std::string> ListCustomLayouts() const;
    bool SaveCustomLayout(std::string_view name);
    bool LoadCustomLayout(std::string_view name);
    bool DeleteCustomLayout(std::string_view name);
    [[nodiscard]] std::filesystem::path GetCustomLayoutDirectory() const;

    // The panels this manager owns, by identity. Handed to the canvas by the editor, which is what arranges and
    // paints them.
    [[nodiscard]] UI::PanelRegistry& GetRegistry() { return m_panelRegistry; }
    void SetSurfaceSize(Maths::Vector2 size);
    // Off keeps the rectangle the caller gave each panel; on arranges dock slots.
    void SetDockspace(bool dockspace) { m_dockspace = dockspace; }
    [[nodiscard]] bool IsDockspace() const { return m_dockspace; }
    void ArrangePanels();
    [[nodiscard]] NLS::Maths::Rect GetArrangedRect(const UI::Panel& panel) const;
    [[nodiscard]] UI::DockLayout& GetDockLayout();
    [[nodiscard]] Maths::Vector2 GetSurfaceSize() const;

    // The editor's id -> panel map, for a caller that wants to iterate the ids rather than the panels.
    [[nodiscard]] const std::unordered_map<std::string, UI::Panel*>& GetPanels() const { return m_panels; }

private:
    UI::DockLayout m_ownedLayout;
    UI::DockLayout* m_dockLayout = &m_ownedLayout;
    Maths::Vector2 m_surfaceSize {};
    bool m_dockspace = true;
    std::vector<std::pair<std::string, NLS::Maths::Rect>> m_arranged;
    UI::DockLayoutPersistence m_layoutPersistence;
    std::filesystem::path m_layoutPath;
    std::filesystem::path m_workspaceLayoutPath;
    Layout m_defaultLayout;
    std::string m_workspaceLayout;
    std::string m_defaultWorkspaceLayout;
    std::string m_lastSavedWorkspaceLayout;
    uint64_t m_workspaceLayoutRevision = 0u;

    // Owns panels and supplies their dock geometry.
    UI::PanelRegistry m_panelRegistry;
    // The editor's label for each panel, which is not the panel's identity: the label is shown and translated,
    // the identity is what focus and the layout are keyed by.
    std::unordered_map<std::string, UI::Panel*> m_panels;
    std::unordered_set<std::string> m_additionalTabs;
};
} // namespace NLS::Editor
