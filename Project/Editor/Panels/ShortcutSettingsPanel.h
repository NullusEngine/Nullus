#pragma once

#include "Shortcuts/EditorShortcutService.h"
#include <UI/Panels/Panel.h>
#include <Windowing/Dialogs/OpenFileDialog.h>
#include <Windowing/Dialogs/SaveFileDialog.h>

namespace NLS::Editor
{
class PanelsManager;

    // Shortcut Manager layout: profile toolbar, keyboard/mouse visualization, category tree on
    // the left, and a four-column command table (Command / Context / Type / Shortcut) on the
    // right.
class ShortcutSettingsPanel final : public UI::Panel
{
public:
    ShortcutSettingsPanel(const std::string& title, PanelsManager& panels);
    ~ShortcutSettingsPanel() override;
    /// @brief Polls profile dialogs and active binding recordings before updating shortcut controls.
    void PrepareContent() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

    static std::string GetCommandListDisplayName(const ShortcutDescriptor& command,
        const std::vector<const ShortcutDescriptor*>& visibleCommands);
    static std::string CategoryOf(const ShortcutDescriptor& command);
    static std::string RelativeDisplayName(const ShortcutDescriptor& command, const std::string& selectedCategory);

protected:
    void OnOpenChanged(bool opened) override;

private:
    struct PendingConflict
    {
        std::string commandId;
        size_t slot = 0;
        Input::BindingOverride value;
        std::vector<std::string> conflictingIds;
    };

    void PollFileDialogs(EditorShortcutService& shortcuts);
    void ApplySlotWithConflictHandling(EditorShortcutService& shortcuts, const std::string& id, size_t slot,
        Input::BindingOverride value);
    void ResolveConflict(bool reassign);

    PanelsManager& m_panels;
    std::string m_searchText;
    std::string m_selectedCategory = "All Commands";
    std::string m_recordingCommandId;
    size_t m_recordingSlot = 0;
    std::unique_ptr<Input::RebindingSession> m_rebinding;
    std::string m_conflictText;
    std::string m_statusText;
    bool m_closeRequested = false;

    bool m_searchByBinding = false;
    std::string m_selectedCommandId;
    bool m_hasInspectedKey = false;
    Windowing::EKey m_inspectedKey = Windowing::EKey::KEY_UNKNOWN;
    uint32_t m_vizModifierMask = 0;

    bool m_profileInputMode = false;
    bool m_profileRenameMode = false;
    std::string m_profileNameText;
    std::string m_profileParentId;
    std::string m_pendingDeleteProfile;
    std::filesystem::path m_pendingImportPath;
    std::unique_ptr<Dialogs::OpenFileDialog> m_importDialog;
    std::unique_ptr<Dialogs::SaveFileDialog> m_exportDialog;

    std::optional<PendingConflict> m_pendingConflict;

    // Drag a binding row onto a keycap to assign that key.
    struct KeyRect
    {
        Windowing::EKey key = Windowing::EKey::KEY_UNKNOWN;
        Maths::Rect rect{};
        bool isMouse = false;
        uint16_t mouseButton = 0;
    };
    std::vector<KeyRect> m_keyRects;
    bool m_draggingBinding = false;
    bool m_dragMoved = false;
    bool m_suppressNextClick = false;
    std::string m_dragCommandId;
    size_t m_dragSlot = 0;
    Maths::Vector2 m_dragStart{};
    Maths::Vector2 m_dragPosition{};

    // Stacked-button context menu (Console pattern) for rows and keycaps.
    std::string m_menuCommandId;
    size_t m_menuSlot = 0;
    Maths::Vector2 m_menuAnchor{};
    bool m_menuOpen = false;
};
}
