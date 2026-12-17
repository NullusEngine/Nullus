#pragma once

#include "Panels/Inspector.h"
#include "Settings/EditorSettingsRegistry.h"
#include <UI/Panels/Panel.h>

#include <cstdint>
#include <memory>
#include <string>

namespace NLS::Editor
{
class PanelsManager;
struct UndoHistoryEvent;
}

namespace NLS::Editor
{
// The Project Settings window (Project scope). Category pages are the discovered Project-scope
// settings objects, rendered whole-page by the embedded Inspector; Tags & Layers are project
// lists edited directly.
// All edits persist to the serialized settings objects under
// ProjectSettings/ (the single source of truth).
class ProjectSettingsWindow final : public UI::Panel
{
public:
    ProjectSettingsWindow(const std::string& title, bool opened, PanelsManager& panels);
    ~ProjectSettingsWindow() override;
    /** @brief Synchronizes the active page and its embedded inspector. */
    void PrepareContent() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

protected:
    void OnOpenChanged(bool opened) override;

private:
    void EnsureInitialized();
    void PersistProjectSettings(const char* labelText, bool restart);
    void HandleUndoHistoryEvent(const UndoHistoryEvent& event);

    PanelsManager& m_panels;
    EditorSettingsRegistry& m_registry = EditorSettingsRegistry::SharedRegistry();
    Inspector m_inspector;
    uint64_t m_boundRegistryRevision = 0u;
    bool m_initialized = false;
    bool m_closeRequested = false;
    std::string m_statusText;
    std::string m_page = "editor.project.player";
    std::string m_searchText;
    uint64_t m_undoHistoryListener = 0u;
};
}
