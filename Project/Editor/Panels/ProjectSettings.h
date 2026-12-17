#pragma once

#include "Panels/Inspector.h"

#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "Settings/EditorSettingsRegistry.h"

namespace NLS::Editor
{
class PanelsManager;
}

namespace NLS::Editor
{
struct UndoHistoryEvent;
}

namespace NLS::Editor
{
// The Preferences window (User scope) and Project Settings window share one SettingsWindow
// shell; this panel is the Preferences side. The class and identity keep their historical
// names so existing layouts keep resolving,
// while the window presents (and is titled) as Preferences.
class ProjectSettings : public UI::Panel
{
public:
    ProjectSettings(const std::string& title, bool opened, PanelsManager& panels);
    ~ProjectSettings() override;
    bool IsModalOpen() const { return IsOpened(); }
    /** @brief Synchronizes the active page and its embedded inspector. */
    void PrepareContent() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

    static std::string ChooseSelectionAfterSearch(
        const EditorSettingsRegistry& p_registry,
        const std::string& p_currentSelection,
        const std::string& p_searchText);

protected:
    void OnOpenChanged(bool opened) override;

private:
    void EnsureInitialized();
    void LoadWindowState();
    void ApplyLiveSettings();
    void HandleUndoHistoryEvent(const UndoHistoryEvent& p_event);
    void SynchronizeDirtySettingsFromUndo();
    [[nodiscard]] bool HasUnsavedSettings() const;
    void SaveIfDirty();
    void ResetSelectedSettings();
    std::filesystem::path GetSettingsPath() const;

private:
    EditorSettingsRegistry& m_registry = EditorSettingsRegistry::SharedRegistry();
    uint64_t m_boundRegistryRevision = 0u;
    bool m_initialized = false;
    bool m_windowStateLoaded = false;
    bool m_closeRequested = false;
    bool m_draggingSplitter = false;
    float m_splitterWidth = 150.0f;
    std::string m_searchText;
    std::string m_selectedSettingId;
    std::set<std::string> m_dirtySettings;
    std::set<std::string> m_restartRequiredFields;
    std::string m_saveError;
    PanelsManager& m_panels;
    Inspector m_inspector;
    uint64_t m_undoHistoryListener = 0u;
};
}
