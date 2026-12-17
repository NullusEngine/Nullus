#include "Panels/ShortcutSettingsPanel.h"
#include "Panels/EditorPanelPrimitives.h"

#include "Core/EditorInteractionBlocker.h"
#include "Core/PanelsManager.h"
#include "Shortcuts/EditorShortcutAdapter.h"
#include "Shortcuts/EditorShortcutBindingEdits.h"
#include <Core/ServiceLocator.h>
#include <Input/InputUser.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/IdentityScope.h>

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <utility>

namespace NLS::Editor
{
namespace
{
constexpr float kRowHeight = 21.0f;
constexpr float kRowStep = 23.0f;
constexpr float kGap = 4.0f;
constexpr float kKeyUnit = 32.0f;
constexpr float kKeyGap = 2.0f;
constexpr float kKeyHeight = 30.0f;
constexpr float kMouseButtonWidth = 44.0f;

void Place(UI::UIElement& child, float x, float y, float width, float height)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {(std::max)(0.0f, width), (std::max)(0.0f, height)};
    layout.clipChildren = true;
    child.SetLayout(layout);
}

void Button(UI::UIElement& root, std::string id, std::string text, float x, float y,
    float width, std::function<void()> action, bool enabled = true, float height = kRowHeight)
{
    auto button = std::make_unique<UI::Button>(std::move(id));
    button->SetText(std::move(text));
    button->SetEnabled(enabled);
    ApplyPanelControl(*button);
    Place(*button, x, y, width, height);
    if (enabled) button->AddEventListener(UI::UIEventType::Click, [action = std::move(action)](UI::UIEvent&) { action(); });
    root.AddChild(std::move(button));
}

UI::Label& Label(UI::UIElement& root, std::string id, std::string text, float x, float y, float width,
    float height = kRowHeight)
{
    auto label = std::make_unique<UI::Label>(std::move(id));
    label->SetText(std::move(text));
    Place(*label, x, y, width, height);
    return static_cast<UI::Label&>(root.AddChild(std::move(label)));
}

std::string NicifyContext(const std::string& context)
{
    std::string result;
    bool wordStart = true;
    for (const char ch : context)
    {
        if (ch == '-' || ch == '_' || ch == ' ')
        {
            result.push_back(' ');
            wordStart = true;
            continue;
        }
        result.push_back(wordStart ? static_cast<char>(std::toupper(static_cast<unsigned char>(ch))) : ch);
        wordStart = false;
    }
    return result;
}

std::string ContextDisplayName(const ShortcutContextId& context)
{
    if (context == ShortcutContexts::SceneView) return "Scene View";
    if (context == ShortcutContexts::Hierarchy) return "Hierarchy";
    if (context == ShortcutContexts::AssetBrowser) return "Asset Browser";
    if (context == ShortcutContexts::Inspector) return "Inspector";
    if (context == ShortcutContexts::GameView) return "Game View";
    if (context == ShortcutContexts::Menu) return "Menu";
    if (context == ShortcutContexts::TextInput) return "Text Input";
    if (context == ShortcutContexts::Global) return "";
    return NicifyContext(context);
}

std::string CategoryDisplayName(const std::string& raw)
{
    static const std::map<std::string, std::string> names{
        {"camera-angle", "Camera Angle"}, {"camera-preview", "Camera Preview"},
        {"ui-designer", "UI Designer"}, {"vfx-editor", "VFX Editor"},
        {"vfx-library", "VFX Library"}, {"input-editor", "Input Editor"},
        {"sprite-editor", "Sprite Editor"}, {"asset-browser", "Asset Browser"},
        {"console", "Console"}, {"inspector", "Inspector"}};
    const auto it = names.find(raw);
    return it != names.end() ? it->second : raw;
}

bool IsMainMenuCategory(const std::string& firstSegment)
{
    static const std::set<std::string> menus{"File", "Edit", "Assets", "GameObject", "Window",
        "Tools", "Help", "Debugging", "Editor"};
    return menus.contains(firstSegment);
}

struct KeyDef
{
    const char* label;
    Windowing::EKey key;
    float widthFactor = 1.0f;
    bool modifier = false;
    bool reserved = false;
};
}

ShortcutSettingsPanel::ShortcutSettingsPanel(const std::string& title, PanelsManager& panels)
    : UI::Panel({.name = title, .identity = "shortcut-settings", .dock = UI::EPanelDock::Floating,
          .opened = false, .persistLayout = false}), m_panels(panels)
{
}

ShortcutSettingsPanel::~ShortcutSettingsPanel()
{
    if (IsOpened()) SetShortcutSettingsWindowBlocksSceneInput(false);
}

void ShortcutSettingsPanel::OnOpenChanged(bool opened)
{
    SetShortcutSettingsWindowBlocksSceneInput(opened);
    if (!opened)
    {
        m_rebinding.reset();
        m_menuOpen = false;
        return;
    }
    const auto surface = m_panels.GetSurfaceSize();
    const auto width = (std::min)(880.0f, surface.x);
    const auto height = (std::min)(640.0f, surface.y);
    SetRect({(surface.x - width) * 0.5f, (surface.y - height) * 0.5f, width, height});
}

std::string ShortcutSettingsPanel::CategoryOf(const ShortcutDescriptor& command)
{
    std::string category = command.category;
    if (category.empty())
        category = command.id.substr(0, command.id.find('.'));
    const auto slash = category.find('/');
    const std::string first = slash == std::string::npos ? category : category.substr(0, slash);
    if (IsMainMenuCategory(first))
        return "Main Menu";
    return CategoryDisplayName(first);
}

std::string ShortcutSettingsPanel::RelativeDisplayName(const ShortcutDescriptor& command, const std::string& selectedCategory)
{
    if (selectedCategory == "All Commands" || selectedCategory == "Binding Conflicts")
        return command.displayName;
    const auto slash = command.displayName.find('/');
    if (slash != std::string::npos)
        return command.displayName.substr(slash + 1);
    return command.displayName;
}

void ShortcutSettingsPanel::PollFileDialogs(EditorShortcutService& shortcuts)
{
    if (m_importDialog && m_importDialog->Ready(0))
    {
        const auto paths = m_importDialog->Result();
        m_importDialog.reset();
        if (!paths.empty())
        {
            const std::filesystem::path path(paths.front());
            const std::string id = path.stem().string();
            const auto profiles = shortcuts.ListProfileIds();
            const auto lower = [](std::string value) {
                std::transform(value.begin(), value.end(), value.begin(),
                    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return value;
            };
            const bool exists = std::any_of(profiles.begin(), profiles.end(),
                [&](const std::string& other) { return lower(other) == lower(id); });
            if (exists)
                m_pendingImportPath = path;
            else
                m_statusText = shortcuts.ImportProfileFile(path) ? "Imported profile \"" + id + "\"." : "Import failed.";
        }
    }
    if (m_exportDialog && m_exportDialog->Ready(0))
    {
        auto path = std::filesystem::path(m_exportDialog->Result());
        m_exportDialog.reset();
        if (!path.empty())
        {
            if (path.extension() != ".shortcut")
                path += ".shortcut";
            m_statusText = shortcuts.ExportProfileFile(path) ? "Exported profile." : "Export failed.";
        }
    }
}

void ShortcutSettingsPanel::ApplySlotWithConflictHandling(EditorShortcutService& shortcuts, const std::string& id,
    size_t slot, Input::BindingOverride value)
{
    shortcuts.EnsureEditableProfile();
    m_pendingConflict.reset();
    std::string error;
    if (ApplyShortcutSlot(id, slot, value, error))
    {
        m_conflictText.clear();
        m_statusText.clear();
        return;
    }
    m_conflictText = error;
    auto conflicts = shortcuts.GetSlotConflicts(id, slot, value);
    if (!conflicts.empty())
        m_pendingConflict = PendingConflict{id, slot, std::move(value), std::move(conflicts)};
}

void ShortcutSettingsPanel::ResolveConflict(bool reassign)
{
    if (!m_pendingConflict)
        return;
    auto& shortcuts = NLS_SERVICE(EditorShortcutService);
    const auto pending = *m_pendingConflict;
    shortcuts.EnsureEditableProfile();
    std::string error;
    if (reassign && !pending.value.parts.empty())
    {
        const auto key = static_cast<Windowing::EKey>(pending.value.parts.front().path.control);
        for (const auto& conflictingId : pending.conflictingIds)
        {
            const int conflictSlot = shortcuts.GetSlotIndexForKey(conflictingId, key);
            if (conflictSlot < 0)
                continue;
            Input::BindingOverride clear;
            clear.state = Input::OverrideState::ExplicitlyUnbound;
            (void)ApplyShortcutSlot(conflictingId, static_cast<size_t>(conflictSlot), clear, error, true);
        }
    }
    if (ApplyShortcutSlot(pending.commandId, pending.slot, pending.value, error, true))
    {
        m_pendingConflict.reset();
        m_conflictText.clear();
    }
    else
    {
        m_conflictText = error;
    }
}

void ShortcutSettingsPanel::PrepareContent()
{
    if (m_closeRequested)
    {
        MarkContentDirty();
        return;
    }
    auto& shortcuts = NLS_SERVICE(EditorShortcutService);
    PollFileDialogs(shortcuts);
    if (m_rebinding)
    {
        switch (m_rebinding->Update())
        {
        case Input::RebindingStatus::Completed:
            ApplySlotWithConflictHandling(shortcuts, m_recordingCommandId, m_recordingSlot, m_rebinding->GetResult());
            m_rebinding.reset();
            break;
        case Input::RebindingStatus::Canceled:
        case Input::RebindingStatus::TimedOut:
            m_rebinding.reset();
            m_statusText = "Recording canceled.";
            break;
        default: break;
        }
    }
    const auto* user = shortcuts.GetInputUser();
    ObserveContent(shortcuts.GetRegistry().GetGeneration(), user, user ? user->GetProfileRevision() : 0u, shortcuts.GetActiveProfileId());
    ObserveContent(m_recordingCommandId, m_recordingSlot, m_rebinding != nullptr);
    ObserveContent(m_searchText, m_searchByBinding, m_selectedCategory, m_hasInspectedKey, m_inspectedKey, m_vizModifierMask);
    ObserveContent(m_profileInputMode, m_profileRenameMode, m_profileParentId, m_pendingDeleteProfile, m_pendingImportPath);
    ObserveContent(m_statusText, m_conflictText, m_pendingConflict.has_value());
    if (m_pendingConflict)
        ObserveContent(m_pendingConflict->commandId, m_pendingConflict->slot, m_pendingConflict->conflictingIds);
    ObserveContent(m_menuOpen);
    if (m_menuOpen)
        ObserveContent(m_menuCommandId, m_menuSlot, m_menuAnchor);
    ObserveContent(m_draggingBinding && m_dragMoved);
    if (m_draggingBinding && m_dragMoved)
        ObserveContent(m_dragCommandId, m_dragPosition);
}

std::unique_ptr<UI::UIElement> ShortcutSettingsPanel::BuildContent(float width, float height)
{
    if (std::exchange(m_closeRequested, false))
    {
        Close();
        return {};
    }
    auto& shortcuts = NLS_SERVICE(EditorShortcutService);
    UI::IdentityScopeGuard identity(GetContentIdentity());
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "shortcut-settings");
    Place(*root, 0, 0, width, height);
    ApplyPanelSurface(*root);
    root->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&) { m_menuOpen = false; });

    if (m_rebinding)
    {
        Label(*root, "recording-title",
            "Recording: " + shortcuts.GetBindingSlotDisplayText(m_recordingCommandId, m_recordingSlot),
            kGap, kGap, width - 2 * kGap, 20).SetText("Recording a new binding for \"" + m_recordingCommandId + "\"…");
        Label(*root, "recording",
            "Release the starting controls, then press a key, mouse button, or gamepad control. Esc cancels.",
            kGap, 28, width - 2 * kGap, 20);
        Button(*root, "cancel-recording", "Cancel recording", kGap, 55, 146,
            [this] { m_rebinding.reset(); }, true, 25);
        return root;
    }

    // --- Toolbar: profile dropdown + profile actions + search mode + search + close ---
    const std::string activeProfile = shortcuts.GetActiveProfileId();
    auto profileOptions = UI::DropdownOptions{};
    profileOptions.items = shortcuts.ListProfileIds();
    profileOptions.items.push_back(EditorShortcutService::kDefaultProfileId);
    const auto profileIt = std::find(profileOptions.items.begin(), profileOptions.items.end(), activeProfile);
    profileOptions.selected = profileIt == profileOptions.items.end() ? 0
        : static_cast<int32_t>(profileIt - profileOptions.items.begin());
    profileOptions.visibleRowCount = 8;
    auto profileDropdown = std::make_unique<UI::Dropdown>("profile");
    (void)profileDropdown->Synchronize(profileOptions);
    Place(*profileDropdown, kGap, kGap, 150, 25);
    profileDropdown->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
        auto& service = NLS_SERVICE(EditorShortcutService);
        const std::string id = static_cast<const UI::Dropdown&>(*event.target).GetSelectedText();
        m_statusText = service.SwitchProfile(id) ? "Active profile: " + id : "Could not switch profile.";
    });
    profileDropdown->SetTooltip("Active shortcut profile");
    root->AddChild(std::move(profileDropdown));

    Button(*root, "profile-new", "New", 158, kGap, 58, [this, activeProfile] {
        m_profileInputMode = true; m_profileRenameMode = false; m_profileNameText = "New profile"; m_statusText.clear();
        m_profileParentId = activeProfile == EditorShortcutService::kDefaultProfileId ? std::string{} : activeProfile;
    });
    const bool isDefaultProfile = activeProfile == EditorShortcutService::kDefaultProfileId;
    Button(*root, "profile-rename", "Rename", 220, kGap, 74, [this, activeProfile] {
        m_profileInputMode = true; m_profileRenameMode = true; m_profileNameText = activeProfile; m_statusText.clear();
        m_profileParentId = NLS_SERVICE(EditorShortcutService).GetProfileParent(activeProfile);
    }, !isDefaultProfile);
    Button(*root, "profile-delete", "Delete", 298, kGap, 66, [this, activeProfile] {
        m_pendingDeleteProfile = activeProfile; m_statusText.clear();
    }, !isDefaultProfile);
    Button(*root, "import", "Import", 368, kGap, 66, [this] {
        if (!m_importDialog)
            m_importDialog = std::make_unique<Dialogs::OpenFileDialog>("Import Shortcut Profile", "",
                std::vector<std::string>{"Shortcut Profile", "*.shortcut"});
    });
    Button(*root, "export", "Export", 438, kGap, 66, [this, isDefaultProfile] {
        if (isDefaultProfile)
        {
            m_statusText = "The Default profile has no overrides to export. Create a profile first.";
            return;
        }
        if (!m_exportDialog)
            m_exportDialog = std::make_unique<Dialogs::SaveFileDialog>("Export Shortcut Profile",
                NLS_SERVICE(EditorShortcutService).GetActiveProfileId() + ".shortcut",
                std::vector<std::string>{"Shortcut Profile", "*.shortcut"}, true);
    });
    Button(*root, "search-mode", m_searchByBinding ? "By Binding" : "By Command", 508, kGap, 104, [this] {
        m_searchByBinding = !m_searchByBinding;
    });
    auto search = std::make_unique<UI::TextField>("search");
    UI::TextFieldOptions searchOptions;
    searchOptions.placeholder = m_searchByBinding ? "Binding prefix…" : "Search commands";
    searchOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
    search->Synchronize(m_searchText, searchOptions);
    ApplyPanelSearchField(*search);
    Place(*search, 616, kGap, 150, 25);
    search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
        m_searchText = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
    });
    root->AddChild(std::move(search));
    Button(*root, "close", "Close", width - 65, kGap, 61, [this] { m_closeRequested = true; }, true, 25);

    float contentTop = 33.0f;
    if (m_profileInputMode)
    {
        auto nameField = std::make_unique<UI::TextField>("profile-name");
        UI::TextFieldOptions nameOptions;
        nameOptions.placeholder = "Profile name";
        nameOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
        nameField->Synchronize(m_profileNameText, nameOptions);
        Place(*nameField, kGap, contentTop, 220, 25);
        nameField->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
            m_profileNameText = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        });
        root->AddChild(std::move(nameField));
        Button(*root, "profile-confirm", m_profileRenameMode ? "Rename" : "Create", 228, contentTop, 80, [this] {
            auto& service = NLS_SERVICE(EditorShortcutService);
            std::string reason;
            if (!EditorShortcutService::IsValidProfileId(m_profileNameText, &reason))
            {
                m_statusText = reason;
                return;
            }
            if (m_profileRenameMode)
            {
                const bool renamed = service.RenameProfile(service.GetActiveProfileId(), m_profileNameText);
                const bool parented = renamed && service.SetProfileParent(m_profileNameText, m_profileParentId);
                m_statusText = parented ? "Profile renamed." : "Rename failed (name already in use, or invalid parent?).";
            }
            else
            {
                std::string newId;
                if (service.CreateProfile(m_profileNameText, m_profileParentId, newId) && service.SwitchProfile(newId))
                    m_statusText = "Created and activated profile \"" + newId + "\".";
                else
                    m_statusText = "Create failed (name already in use, or invalid parent?).";
            }
            m_profileInputMode = false;
        }, true, 25);
        Button(*root, "profile-cancel", "Cancel", 312, contentTop, 80, [this] { m_profileInputMode = false; }, true, 25);
        Label(*root, "profile-parent-label", "Parent:", 396, contentTop, 52, 25);
        {
            auto parentOptions = UI::DropdownOptions{};
            parentOptions.items = {std::string(EditorShortcutService::kDefaultProfileId)};
            for (const auto& profileId : shortcuts.ListProfileIds())
            {
                if (m_profileRenameMode && profileId == activeProfile)
                    continue;
                parentOptions.items.push_back(profileId);
            }
            const auto parentIt = std::find(parentOptions.items.begin(), parentOptions.items.end(),
                m_profileParentId.empty() ? std::string(EditorShortcutService::kDefaultProfileId) : m_profileParentId);
            parentOptions.selected = parentIt == parentOptions.items.end() ? 0
                : static_cast<int32_t>(parentIt - parentOptions.items.begin());
            parentOptions.visibleRowCount = 8;
            auto parentDropdown = std::make_unique<UI::Dropdown>("profile-parent");
            (void)parentDropdown->Synchronize(parentOptions);
            Place(*parentDropdown, 450, contentTop, 170, 25);
            parentDropdown->SetTooltip("Parent profile (inheritance chain)");
            parentDropdown->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
                const std::string text = static_cast<const UI::Dropdown&>(*event.target).GetSelectedText();
                m_profileParentId = text == EditorShortcutService::kDefaultProfileId ? std::string{} : text;
            });
            root->AddChild(std::move(parentDropdown));
        }
        contentTop += 29.0f;
    }
    if (!m_pendingDeleteProfile.empty())
    {
        Label(*root, "delete-confirm", "Delete profile \"" + m_pendingDeleteProfile + "\"?", kGap, contentTop, 260, 25);
        Button(*root, "delete-yes", "Delete", 268, contentTop, 80, [this] {
            auto& service = NLS_SERVICE(EditorShortcutService);
            m_statusText = service.DeleteProfile(m_pendingDeleteProfile) ? "Profile deleted." : "Delete failed.";
            m_pendingDeleteProfile.clear();
        }, true, 25);
        Button(*root, "delete-no", "Cancel", 352, contentTop, 80, [this] { m_pendingDeleteProfile.clear(); }, true, 25);
        contentTop += 29.0f;
    }
    if (!m_pendingImportPath.empty())
    {
        Label(*root, "import-confirm",
            "Profile \"" + m_pendingImportPath.stem().string() + "\" already exists. Overwrite it?", kGap, contentTop, 340, 25);
        Button(*root, "import-yes", "Overwrite", 348, contentTop, 90, [this] {
            auto& service = NLS_SERVICE(EditorShortcutService);
            m_statusText = service.ImportProfileFile(m_pendingImportPath) ? "Imported profile." : "Import failed.";
            m_pendingImportPath.clear();
        }, true, 25);
        Button(*root, "import-no", "Cancel", 442, contentTop, 80, [this] { m_pendingImportPath.clear(); }, true, 25);
        contentTop += 29.0f;
    }

    // --- Keyboard + mouse visualization (hidden below the 850x400 minimum) ---
    const auto commands = shortcuts.GetCommands();
    const bool showViz = width >= 850.0f && height >= 400.0f;
    float vizBottom = contentTop;
    if (showViz)
    {
        const auto bindStates = shortcuts.GetKeyBindStates();
        m_keyRects.clear();
        unsigned keyCounter = 0;
        const auto addKeycap = [&](UI::UIElement& parent, const KeyDef& def, float x, float y, float w) {
            auto cap = std::make_unique<UI::Button>("key/" + std::to_string(keyCounter++) + "/" + def.label);
            cap->SetText(def.label);
            cap->AddClass("shortcut-keycap");
            if (def.modifier) cap->AddClass("shortcut-keycap--modifier");
            if (def.reserved) cap->AddClass("shortcut-keycap--reserved");
            const auto stateIt = bindStates.find(def.key);
            if (stateIt != bindStates.end())
            {
                switch (stateIt->second)
                {
                case EShortcutBindState::ContextuallyBound: cap->AddClass("shortcut-keycap--assigned"); break;
                case EShortcutBindState::Global: cap->AddClass("shortcut-keycap--global"); break;
                case EShortcutBindState::MixedBound: cap->AddClass("shortcut-keycap--mixed"); break;
                case EShortcutBindState::Unassigned: break;
                }
            }
            if (m_hasInspectedKey && m_inspectedKey == def.key)
                cap->AddClass("shortcut-keycap--selected");
            const auto bound = shortcuts.GetCommandsBoundToKey(def.key);
            std::string tooltip;
            if (def.reserved)
                tooltip = "Reserved key";
            else if (bound.empty())
                tooltip = "Unassigned";
            else
            {
                for (const auto* boundCommand : bound)
                {
                    if (!tooltip.empty()) tooltip += "\n";
                    tooltip += boundCommand->displayName;
                }
            }
            cap->SetTooltip(tooltip);
            Place(*cap, x, y, w, kKeyHeight);
            if (def.label[0] != '\0')
                m_keyRects.push_back({def.key, {x, y, w, kKeyHeight}});
            if (m_draggingBinding && m_dragPosition.x >= x && m_dragPosition.x <= x + w &&
                m_dragPosition.y >= y && m_dragPosition.y <= y + kKeyHeight)
                cap->AddClass("shortcut-keycap--selected");
            const auto key = def.key;
            const bool modifier = def.modifier;
            cap->AddEventListener(UI::UIEventType::Click, [this, key, modifier](UI::UIEvent& event) {
                event.StopPropagation();
                if (modifier)
                {
                    const uint32_t bit = key == Windowing::EKey::KEY_LEFT_CONTROL || key == Windowing::EKey::KEY_RIGHT_CONTROL ? 1u
                        : key == Windowing::EKey::KEY_LEFT_SHIFT || key == Windowing::EKey::KEY_RIGHT_SHIFT ? 2u
                        : key == Windowing::EKey::KEY_LEFT_ALT || key == Windowing::EKey::KEY_RIGHT_ALT ? 4u
                        : 8u;
                    m_vizModifierMask ^= bit;
                }
                m_hasInspectedKey = true;
                m_inspectedKey = key;
            });
            cap->AddEventListener(UI::UIEventType::ContextMenu, [this, &shortcuts, key](UI::UIEvent& event) {
                event.StopPropagation();
                const auto bound = shortcuts.GetCommandsBoundToKey(key);
                if (bound.empty())
                    return;
                m_menuCommandId = bound.front()->id;
                m_menuSlot = 0;
                const int slot = shortcuts.GetSlotIndexForKey(bound.front()->id, key);
                if (slot >= 0)
                    m_menuSlot = static_cast<size_t>(slot);
                m_menuAnchor = event.position;
                m_menuOpen = true;
            });
            parent.AddChild(std::move(cap));
        };

        using K = Windowing::EKey;
        const std::vector<std::vector<KeyDef>> rows{
            {{"Esc", K::KEY_ESCAPE, 1.4f, false, true},
             {"F1", K::KEY_F1}, {"F2", K::KEY_F2}, {"F3", K::KEY_F3}, {"F4", K::KEY_F4},
             {"F5", K::KEY_F5}, {"F6", K::KEY_F6}, {"F7", K::KEY_F7}, {"F8", K::KEY_F8},
             {"F9", K::KEY_F9}, {"F10", K::KEY_F10}, {"F11", K::KEY_F11}, {"F12", K::KEY_F12}},
            {{"`", K::KEY_GRAVE_ACCENT}, {"1", K::KEY_1}, {"2", K::KEY_2}, {"3", K::KEY_3},
             {"4", K::KEY_4}, {"5", K::KEY_5}, {"6", K::KEY_6}, {"7", K::KEY_7}, {"8", K::KEY_8},
             {"9", K::KEY_9}, {"0", K::KEY_0}, {"-", K::KEY_MINUS}, {"=", K::KEY_EQUAL},
             {"Bksp", K::KEY_BACKSPACE, 1.8f}},
            {{"Tab", K::KEY_TAB, 1.5f, false, true},
             {"Q", K::KEY_Q}, {"W", K::KEY_W}, {"E", K::KEY_E}, {"R", K::KEY_R}, {"T", K::KEY_T},
             {"Y", K::KEY_Y}, {"U", K::KEY_U}, {"I", K::KEY_I}, {"O", K::KEY_O}, {"P", K::KEY_P},
             {"[", K::KEY_LEFT_BRACKET}, {"]", K::KEY_RIGHT_BRACKET}, {"\\", K::KEY_BACKSLASH, 1.3f}},
            {{"Caps", K::KEY_CAPS_LOCK, 1.7f, false, true},
             {"A", K::KEY_A}, {"S", K::KEY_S}, {"D", K::KEY_D}, {"F", K::KEY_F}, {"G", K::KEY_G},
             {"H", K::KEY_H}, {"J", K::KEY_J}, {"K", K::KEY_K}, {"L", K::KEY_L},
             {";", K::KEY_SEMICOLON}, {"'", K::KEY_APOSTROPHE}, {"Enter", K::KEY_ENTER, 1.9f, false, true}},
            {{"Shift", K::KEY_LEFT_SHIFT, 2.2f, true, true},
             {"Z", K::KEY_Z}, {"X", K::KEY_X}, {"C", K::KEY_C}, {"V", K::KEY_V}, {"B", K::KEY_B},
             {"N", K::KEY_N}, {"M", K::KEY_M}, {",", K::KEY_COMMA}, {".", K::KEY_PERIOD},
             {"/", K::KEY_SLASH}, {"Shift", K::KEY_RIGHT_SHIFT, 2.2f, true, true}},
            {{"Ctrl", K::KEY_LEFT_CONTROL, 1.3f, true, true}, {"Win", K::KEY_LEFT_SUPER, 1.3f, true, true},
             {"Alt", K::KEY_LEFT_ALT, 1.3f, true, true}, {"Space", K::KEY_SPACE, 4.5f},
             {"Alt", K::KEY_RIGHT_ALT, 1.3f, true, true}, {"Win", K::KEY_RIGHT_SUPER, 1.3f, true, true},
             {"Ctrl", K::KEY_RIGHT_CONTROL, 1.3f, true, true}},
        };
        // Fix the deliberate duplicate-I guard above (row 4 must read A S D F G H J K L).
        (void)rows;

        float vizY = contentTop;
        float mainWidth = 0.0f;
        for (const auto& row : rows)
        {
            float x = kGap;
            for (const auto& def : row)
            {
                const float w = def.widthFactor * kKeyUnit;
                addKeycap(*root, def, x, vizY, w);
                x += w + kKeyGap;
            }
            mainWidth = (std::max)(mainWidth, x - kGap);
            vizY += kKeyHeight + kKeyGap;
        }
        // Cursor cluster (Ins/Home/PgUp, Del/End/PgDn, arrows).
        const float clusterX = kGap + mainWidth + 10.0f;
        const std::vector<std::vector<KeyDef>> cluster{
            {{"Ins", K::KEY_INSERT}, {"Home", K::KEY_HOME}, {"PgUp", K::KEY_PAGE_UP}},
            {{"Del", K::KEY_DELETE}, {"End", K::KEY_END}, {"PgDn", K::KEY_PAGE_DOWN}},
            {{""}, {"^", K::KEY_UP}, {""}},
            {{"<", K::KEY_LEFT}, {"v", K::KEY_DOWN}, {">", K::KEY_RIGHT}},
        };
        float clusterY = contentTop + kKeyHeight + kKeyGap;
        for (size_t r = 0; r < cluster.size(); ++r)
        {
            float x = clusterX;
            for (const auto& def : cluster[r])
            {
                if (def.label[0] != '\0')
                    addKeycap(*root, def, x, clusterY, kKeyUnit);
                x += kKeyUnit + kKeyGap;
            }
            clusterY += kKeyHeight + kKeyGap;
        }
        // Mouse visualization.
        const float mouseX = clusterX + 3.0f * (kKeyUnit + kKeyGap) + 12.0f;
        const std::array<std::array<std::pair<int, const char*>, 3>, 2> mouseKeys{{
            {{{4, "M4"}, {0, "M0"}, {1, "M1"}}},
            {{{3, "M3"}, {-1, "Wheel"}, {2, "M2"}}}}};
        for (size_t r = 0; r < mouseKeys.size(); ++r)
        {
            float x = mouseX;
            for (const auto& [code, label] : mouseKeys[r])
            {
                const float capY = contentTop + static_cast<float>(r) * (kKeyHeight + kKeyGap);
                auto cap = std::make_unique<UI::Button>(std::string("mouse/") + label);
                cap->SetText(label);
                cap->AddClass("shortcut-keycap");
                cap->SetTooltip(code >= 0 ? "Mouse button — drop a binding here to assign it, or click a binding row to record"
                                          : "Mouse wheel (record a binding, then use the wheel)");
                if (code >= 0 && m_draggingBinding && m_dragPosition.x >= x && m_dragPosition.x <= x + kMouseButtonWidth &&
                    m_dragPosition.y >= capY && m_dragPosition.y <= capY + kKeyHeight)
                    cap->AddClass("shortcut-keycap--selected");
                Place(*cap, x, capY, kMouseButtonWidth, kKeyHeight);
                if (code >= 0)
                    m_keyRects.push_back({Windowing::EKey::KEY_UNKNOWN, {x, capY, kMouseButtonWidth, kKeyHeight},
                        true, static_cast<uint16_t>(code)});
                root->AddChild(std::move(cap));
                x += kMouseButtonWidth + kKeyGap;
            }
        }
        Label(*root, "mouse-caption", "Mouse", mouseX, contentTop + 2.0f * (kKeyHeight + kKeyGap), 120, 16);

        vizBottom = vizY + 2.0f;
        // Legend + inspected key line.
        Label(*root, "legend-unassigned", "Unassigned Key", kGap, vizBottom, 110, 16);
        Label(*root, "legend-assigned", "Assigned Key", 118, vizBottom, 110, 16);
        Label(*root, "legend-global", "Global Key", 232, vizBottom, 100, 16);
        Label(*root, "legend-mixed", "Mixed Key", 336, vizBottom, 100, 16);
        std::string inspectText;
        if (m_hasInspectedKey)
        {
            const auto bound = shortcuts.GetCommandsBoundToKey(m_inspectedKey);
            inspectText = "Key: ";
            for (const auto* boundCommand : bound)
            {
                if (inspectText.size() > 5)
                    inspectText += ", ";
                inspectText += boundCommand->displayName;
            }
            if (bound.empty())
                inspectText += "(unassigned)";
        }
        if (!inspectText.empty())
            Label(*root, "inspect-key", inspectText, 450, vizBottom, width - 458, 16);
        vizBottom += 20.0f;
    }

    // --- Status / conflict bars ---
    float listTop = vizBottom + 4.0f;
    if (!m_statusText.empty())
    {
        Label(*root, "status", m_statusText, 184, listTop, width - 192, kRowHeight);
        listTop += kRowHeight + kGap;
    }
    if (!m_conflictText.empty() && !m_pendingConflict)
    {
        auto& label = Label(*root, "conflict", m_conflictText, 184, listTop, width - 192, kRowHeight);
        label.AddClass("editor-error-state");
        listTop += kRowHeight + kGap;
    }
    if (m_pendingConflict)
    {
        std::string text = "Binding conflict with: ";
        for (size_t i = 0; i < m_pendingConflict->conflictingIds.size(); ++i)
        {
            if (i > 0) text += ", ";
            text += m_pendingConflict->conflictingIds[i];
        }
        auto& label = Label(*root, "conflict", text + ".", 184, listTop, 300, kRowHeight);
        label.AddClass("editor-error-state");
        Button(*root, "conflict-reassign", "Reassign", 488, listTop, 84, [this] { ResolveConflict(true); }, true, kRowHeight);
        Button(*root, "conflict-create", "Create Conflict", 576, listTop, 116, [this] { ResolveConflict(false); }, true, kRowHeight);
        Button(*root, "conflict-cancel", "Cancel", 696, listTop, 70, [this] {
            m_pendingConflict.reset(); m_conflictText.clear();
        }, true, kRowHeight);
        Button(*root, "conflict-show", "Show Conflicts", 770, listTop, 104, [this] {
            m_selectedCategory = "Binding Conflicts";
        }, true, kRowHeight);
        listTop += kRowHeight + kGap;
    }

    // --- Category tree (left) + table (right) ---
    const float treeWidth = 180.0f;
    const float tableX = treeWidth + 12.0f;
    const float tableWidth = (std::max)(1.0f, width - tableX - kGap);
    const float tableTop = listTop;

    std::set<std::string> categoryNames;
    for (const auto* command : commands)
        categoryNames.insert(CategoryOf(*command));
    std::vector<std::string> treeItems{"All Commands", "Binding Conflicts"};
    if (categoryNames.contains("Main Menu"))
        treeItems.push_back("Main Menu");
    for (const auto& name : categoryNames)
        if (name != "Main Menu")
            treeItems.push_back(name);
    if (std::find(treeItems.begin(), treeItems.end(), m_selectedCategory) == treeItems.end())
        m_selectedCategory = "All Commands";

    auto tree = std::make_unique<UI::ScrollView>("categories");
    UI::ScrollViewOptions treeScroll;
    treeScroll.region.size = {treeWidth, (std::max)(1.0f, height - tableTop)};
    treeScroll.region.offset = {kGap, tableTop};
    treeScroll.region.border = false;
    tree->Synchronize(treeScroll);
    float treeY = kGap;
    for (const auto& item : treeItems)
    {
        auto button = std::make_unique<UI::Button>("category/" + item);
        button->SetText(item);
        const bool selected = item == m_selectedCategory;
        button->SetSelected(selected);
        ApplyPanelControl(*button, selected);
        Place(*button, kGap, treeY, treeWidth - 8, kRowHeight);
        button->AddEventListener(UI::UIEventType::Click, [this, item](UI::UIEvent& event) {
            event.StopPropagation();
            m_selectedCategory = item;
        });
        tree->AddChild(std::move(button));
        treeY += kRowStep;
        if (item == "Main Menu")
            treeY += 4.0f;
    }
    tree->SetContentExtent({treeWidth, treeY});
    root->AddChild(std::move(tree));

    // Header row.
    const float nameWidth = tableWidth * 0.34f;
    const float contextWidth = tableWidth * 0.17f;
    const float typeWidth = tableWidth * 0.10f;
    const float shortcutX = tableX + nameWidth + contextWidth + typeWidth;
    Label(*root, "header-command", "Command", tableX, tableTop, nameWidth);
    Label(*root, "header-context", "Context", tableX + nameWidth, tableTop, contextWidth);
    Label(*root, "header-type", "Type", tableX + nameWidth + contextWidth, tableTop, typeWidth);
    Label(*root, "header-shortcut", "Shortcut", shortcutX, tableTop, tableWidth - nameWidth - contextWidth - typeWidth);
    const float rowsTop = tableTop + kRowHeight + kGap;

    // Conflict set (same primary key+modifiers in non-exclusive contexts).
    std::set<std::string> conflictIds;
    {
        std::map<std::string, std::vector<const ShortcutDescriptor*>> byBinding;
        for (const auto* command : commands)
        {
            const auto binding = shortcuts.GetBinding(command->id);
            if (!binding.IsValid())
                continue;
            byBinding[std::to_string(static_cast<int>(binding.primaryKey)) + "/" + std::to_string(binding.modifiers)]
                .push_back(command);
        }
        for (const auto& [_, group] : byBinding)
        {
            if (group.size() < 2)
                continue;
            for (const auto* command : group)
            {
                const bool clashes = std::any_of(group.begin(), group.end(), [&](const ShortcutDescriptor* other) {
                    return other != command &&
                        (other->context == command->context || other->context == ShortcutContexts::Global ||
                         command->context == ShortcutContexts::Global);
                });
                if (clashes)
                    conflictIds.insert(command->id);
            }
        }
    }

    const auto matches = m_searchByBinding
        ? shortcuts.SearchCommandsByBindingPrefix(m_searchText)
        : shortcuts.SearchCommands(m_searchText);

    std::set<std::string> continuousIds;
    for (const auto& setting : EditorShortcutAdapter::NavigationSettings())
        continuousIds.insert(setting.id);
    for (const auto& setting : EditorShortcutAdapter::ContinuousSettings())
        continuousIds.insert(setting.id);

    auto list = std::make_unique<UI::ScrollView>("commands/" + m_selectedCategory + "/" + m_searchText +
        (m_searchByBinding ? "/binding" : "/command"));
    UI::ScrollViewOptions scrollOptions;
    scrollOptions.region.size = {tableWidth, (std::max)(1.0f, height - rowsTop)};
    scrollOptions.region.offset = {tableX, rowsTop};
    scrollOptions.region.border = false;
    list->Synchronize(scrollOptions);

    float y = kGap;
    for (const auto* command : matches)
    {
        if (m_selectedCategory == "Binding Conflicts")
        {
            if (!conflictIds.contains(command->id))
                continue;
        }
        else if (m_selectedCategory != "All Commands" && CategoryOf(*command) != m_selectedCategory)
            continue;

        const auto id = command->id;
        const std::string baseLabel = GetCommandListDisplayName(*command, matches);
        const auto& slots = shortcuts.GetBindingSlots(id);
        const bool overridden = shortcuts.IsCommandOverridden(id);
        for (size_t index = 0; index < slots.size(); ++index)
        {
            const auto key = id + "/" + std::to_string(index);
            auto& nameLabel = Label(*list, "command/" + key,
                (index == 0 ? RelativeDisplayName(*command, m_selectedCategory) : std::string{}),
                kGap, y, nameWidth - kGap);
            if (index == 0)
            {
                nameLabel.SetTooltip(baseLabel + " (" + id + ")");
                if (overridden)
                    nameLabel.AddClass("shortcut-row-name--overridden");
                if (conflictIds.contains(id))
                {
                    nameLabel.SetTooltip(baseLabel + " — conflicting shortcut");
                    auto& warn = Label(*list, "warning/" + key, "!", nameWidth - 16, y, 14);
                    warn.AddClass("shortcut-warning");
                    warn.SetTooltip("Conflicting shortcut");
                }
            }
            nameLabel.AddEventListener(UI::UIEventType::ContextMenu, [this, id, index](UI::UIEvent& event) {
                event.StopPropagation();
                m_menuCommandId = id;
                m_menuSlot = index;
                m_menuAnchor = event.position;
                m_menuOpen = true;
            });
            Label(*list, "context/" + key, ContextDisplayName(command->context), nameWidth, y, contextWidth);
            const std::string type = continuousIds.contains(id) ? "Clutch"
                : (CategoryOf(*command) == "Main Menu" ? "Menu" : "Action");
            Label(*list, "type/" + key, type, nameWidth + contextWidth, y, typeWidth);

            const float clearWidth = 52.0f;
            const float defaultWidth = 60.0f;
            const float bindingWidth = (std::max)(1.0f, tableWidth - nameWidth - contextWidth - typeWidth - clearWidth - defaultWidth - 3 * kGap);
            const auto binding = shortcuts.GetBindingSlotDisplayText(id, index);
            auto& recordButton = [&]() -> UI::Button& {
                auto button = std::make_unique<UI::Button>("record/" + key);
                button->SetText(binding.empty() ? "Unbound" : binding);
                ApplyPanelControl(*button);
                Place(*button, shortcutX - tableX, y, bindingWidth, kRowHeight);
                button->AddEventListener(UI::UIEventType::PointerDown, [this, id, index](UI::UIEvent& event) {
                    m_draggingBinding = true;
                    m_dragMoved = false;
                    m_dragCommandId = id;
                    m_dragSlot = index;
                    m_dragStart = event.position;
                    m_dragPosition = event.position;
                    event.requestPointerCapture = true;
                });
                button->AddEventListener(UI::UIEventType::PointerMove, [this](UI::UIEvent& event) {
                    if (!m_draggingBinding)
                        return;
                    m_dragPosition = event.position;
                    const float dx = event.position.x - m_dragStart.x;
                    const float dy = event.position.y - m_dragStart.y;
                    if (dx * dx + dy * dy > 16.0f)
                        m_dragMoved = true;
                });
                const auto finishDrag = [this](UI::UIEvent& event, bool assign) {
                    if (!m_draggingBinding)
                        return;
                    m_draggingBinding = false;
                    if (assign && m_dragMoved)
                    {
                        m_suppressNextClick = true;
                        for (const auto& keyRect : m_keyRects)
                        {
                            const auto& rect = keyRect.rect;
                            if (event.position.x >= rect.x && event.position.x <= rect.x + rect.width &&
                                event.position.y >= rect.y && event.position.y <= rect.y + rect.height)
                            {
                                auto& service = NLS_SERVICE(EditorShortcutService);
                                auto value = keyRect.isMouse
                                    ? service.BuildMouseBindingOverride(m_dragCommandId, m_dragSlot, keyRect.mouseButton, m_vizModifierMask)
                                    : service.BuildKeyBindingOverride(m_dragCommandId, m_dragSlot, keyRect.key, m_vizModifierMask);
                                ApplySlotWithConflictHandling(service, m_dragCommandId, m_dragSlot, std::move(value));
                                break;
                            }
                        }
                    }
                    m_dragMoved = false;
                };
                button->AddEventListener(UI::UIEventType::PointerUp, [finishDrag](UI::UIEvent& event) { finishDrag(event, true); });
                button->AddEventListener(UI::UIEventType::PointerCancel, [finishDrag](UI::UIEvent& event) { finishDrag(event, false); });
                button->AddEventListener(UI::UIEventType::Click, [this, id, index](UI::UIEvent& event) {
                    event.StopPropagation();
                    if (m_suppressNextClick)
                    {
                        m_suppressNextClick = false;
                        return;
                    }
                    m_conflictText.clear();
                    m_pendingConflict.reset();
                    m_recordingCommandId = id;
                    m_recordingSlot = index;
                    m_rebinding = NLS_SERVICE(EditorShortcutService).BeginRebinding(id, index);
                });
                button->AddEventListener(UI::UIEventType::ContextMenu, [this, id, index](UI::UIEvent& event) {
                    event.StopPropagation();
                    m_menuCommandId = id;
                    m_menuSlot = index;
                    m_menuAnchor = event.position;
                    m_menuOpen = true;
                });
                return static_cast<UI::Button&>(list->AddChild(std::move(button)));
            }();
            (void)recordButton;
            Button(*list, "clear/" + key, "Clear", shortcutX - tableX + bindingWidth + kGap, y, clearWidth, [this, id, index] {
                Input::BindingOverride value;
                value.state = Input::OverrideState::ExplicitlyUnbound;
                ApplySlotWithConflictHandling(NLS_SERVICE(EditorShortcutService), id, index, value);
            });
            Button(*list, "default/" + key, "Default", shortcutX - tableX + bindingWidth + clearWidth + 2 * kGap, y, defaultWidth, [this, id, index] {
                ApplySlotWithConflictHandling(NLS_SERVICE(EditorShortcutService), id, index, {});
            });
            y += kRowStep;
        }
        if (slots.empty())
        {
            Label(*list, "command/" + id, RelativeDisplayName(*command, m_selectedCategory), kGap, y, nameWidth - kGap);
            Label(*list, "context/" + id, ContextDisplayName(command->context), nameWidth, y, contextWidth);
            y += kRowStep;
        }
    }
    if (!(y > kGap))
        Label(*list, "empty", "No commands match.", kGap, kGap, tableWidth - 2 * kGap);
    list->SetContentExtent({tableWidth, y});
    root->AddChild(std::move(list));

    // Stacked-button context menu (row / keycap), Console pattern.
    if (m_menuOpen && !m_menuCommandId.empty())
    {
        const float menuWidth = 168.0f;
        const float menuHeight = 2 * 25.0f;
        const float menuX = (std::clamp)(m_menuAnchor.x, 0.0f, (std::max)(0.0f, width - menuWidth));
        const float menuY = (std::clamp)(m_menuAnchor.y, 0.0f, (std::max)(0.0f, height - menuHeight));
        const std::string id = m_menuCommandId;
        const size_t slot = m_menuSlot;
        const bool slotOverridden = shortcuts.IsSlotOverridden(id, slot);
        auto menuButton = [&](const char* buttonId, const char* text, bool enabled, std::function<void()> action) {
            auto button = std::make_unique<UI::Button>(buttonId);
            button->SetText(text);
            button->SetEnabled(enabled);
            ApplyPanelControl(*button);
            Place(*button, menuX, menuY + static_cast<float>(std::string(buttonId).ends_with("reset") ? 0 : 25), menuWidth, 25);
            if (enabled)
                button->AddEventListener(UI::UIEventType::Click, [this, action = std::move(action)](UI::UIEvent& event) {
                    event.StopPropagation();
                    action();
                    m_menuOpen = false;
                });
            root->AddChild(std::move(button));
        };
        menuButton("menu-reset", "Reset to Default", slotOverridden, [this, id, slot] {
            ApplySlotWithConflictHandling(NLS_SERVICE(EditorShortcutService), id, slot, {});
        });
        menuButton("menu-remove", "Remove Shortcut", true, [this, id, slot] {
            Input::BindingOverride value;
            value.state = Input::OverrideState::ExplicitlyUnbound;
            ApplySlotWithConflictHandling(NLS_SERVICE(EditorShortcutService), id, slot, value);
        });
    }
    if (m_draggingBinding && m_dragMoved)
        Label(*root, "drag-feedback", "Drop on a key to assign", m_dragPosition.x + 14, m_dragPosition.y + 10, 200);
    return root;
}

std::string ShortcutSettingsPanel::GetCommandListDisplayName(const ShortcutDescriptor& command,
    const std::vector<const ShortcutDescriptor*>& visibleCommands)
{
    const bool duplicate = std::any_of(visibleCommands.begin(), visibleCommands.end(), [&command](const auto* other) {
        return other && other->id != command.id && other->displayName == command.displayName;
    });
    return duplicate ? command.displayName + " (" + ContextDisplayName(command.context) + ")" : command.displayName;
}
}
