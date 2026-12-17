#include "Panels/ProjectSettings.h"
#include "Panels/EditorPanelPrimitives.h"

#include <Reflection/Field.h>
#include <Reflection/RuntimeMetaProperties.h>
#include <Reflection/Variant.h>
#include <ServiceLocator.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/TextField.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>

#include "../Core/Context.h"
#include "Core/Editor.h"
#include "Core/EditorInteractionBlocker.h"
#include "Core/EditorStyle.h"
#include "Inspector/InspectorUndo.h"
#include "Inspector/InspectorTypes.h"
#include "Core/PanelsManager.h"
#include "Inspector/ProjectSettingsTargetAdapter.h"
#include "Settings/EditorPrefs.h"
#include "Settings/EditorSettings.h"
#include "Settings/EditorSettingsPersistence.h"
#include "Undo/EditorUndoService.h"

namespace
{
constexpr float kSettingsWidth = 860.0f;
constexpr float kSettingsHeight = 560.0f;
constexpr float kDefaultSplitterWidth = 150.0f;
constexpr float kMinSplitterWidth = 120.0f;
constexpr float kMaxSplitterWidth = 320.0f;
constexpr float kToolbarHeight = 29.0f;
constexpr float kHeaderHeight = 24.0f;
constexpr float kFooterHeight = 28.0f;
// These are persisted in EditorPrefs under the same keys.
constexpr const char* kSplitterKey = "SettingsWindow_m_SplitterPos";
constexpr const char* kCurrentProviderKey = "SettingsWindow_Preferences_current_provider";
constexpr const char* kSearchKey = "SettingsWindow_SearchText";

bool RequiresRestart(const NLS::meta::Field& p_field)
{
    return p_field.GetMeta().HasTag("RequiresRestart");
}

NLS::Editor::EditorUndoService* TryGetUndoService()
{
    return NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>()
        ? &NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>()
        : nullptr;
}

NLS::Editor::UndoScopeId MakeProjectSettingsUndoScope(const std::string& p_settingId)
{
    return NLS::Editor::MakeInspectorUndoScope(
        NLS::Editor::InspectorTargetHandle::FromAsset(
            NLS::Editor::InspectorTargetKind::ProjectSettings,
            p_settingId));
}

bool AffectsProjectSettings(const NLS::Editor::UndoHistoryEvent& p_event)
{
    return std::any_of(
        p_event.scopes.begin(),
        p_event.scopes.end(),
        [](const NLS::Editor::UndoScopeId& scope)
        {
            return scope.kind == NLS::Editor::UndoScopeKind::ProjectSettings;
        });
}

std::string CategoryGroup(const std::string& categoryPath)
{
    const auto slash = categoryPath.find('/');
    return slash == std::string::npos ? categoryPath : categoryPath.substr(0, slash);
}

void PlaceElement(NLS::UI::UIElement& element, float x, float y, float w, float h)
{
    auto layout = element.GetLayout();
    layout.mode = NLS::UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {(std::max)(0.0f, w), (std::max)(0.0f, h)};
    layout.clipChildren = true;
    element.SetLayout(layout);
}
}

namespace NLS::Editor
{
ProjectSettings::ProjectSettings(const std::string& title, bool opened, PanelsManager& panels)
    : UI::Panel({.name = title, .identity = "project-settings", .dock = UI::EPanelDock::Floating,
          .opened = false, .persistLayout = false}), m_panels(panels), m_inspector("Settings Properties", true)
{
    ProjectSettingsTargetAdapter::BindRegistry(m_registry);
    m_inspector.SetPropertyCommitted([this](const NLS::Editor::PropertyNode& property)
    {
        if (property.target.kind != NLS::Editor::InspectorTargetKind::ProjectSettings)
            return;

        const auto* setting = m_registry.Find(property.target.resourcePath);
        if (setting == nullptr)
            return;

        MarkContentDirty();
        m_dirtySettings.insert(setting->id);
        const auto field = setting->type.GetField(property.fieldName);
        if (field.IsValid() && RequiresRestart(field))
            m_restartRequiredFields.insert(setting->id + "." + property.fieldName);
        ApplyLiveSettings();
        if (setting->id == "editor.general" && property.fieldName == "darkTheme")
        {
            SetEditorThemeKind(EditorSettings::GetGeneralSettingsObject().darkTheme
                ? EditorThemeKind::Dark : EditorThemeKind::Light);
            SaveEditorTheme();
        }
        // Apply-on-change: persist immediately so a crash or kill cannot lose edits, instead of
        // waiting for window close.
        SaveIfDirty();
    });
    SetOpened(opened);
    if (auto* undo = TryGetUndoService())
    {
        m_undoHistoryListener = undo->SubscribeHistoryChanged([this](const UndoHistoryEvent& event)
        {
            HandleUndoHistoryEvent(event);
        });
    }
}

ProjectSettings::~ProjectSettings()
{
    if (m_undoHistoryListener != 0u)
    {
        if (auto* undo = TryGetUndoService())
            undo->UnsubscribeHistoryChanged(m_undoHistoryListener);
    }
    SaveIfDirty();
    if (IsOpened()) SetSettingsWindowBlocksSceneInput(false);
    NLS::Editor::ProjectSettingsTargetAdapter::UnbindRegistry(m_registry);
}

void ProjectSettings::OnOpenChanged(bool opened)
{
    SetSettingsWindowBlocksSceneInput(opened);
    if (!opened) { SaveIfDirty(); return; }
    EnsureInitialized();
    const auto surface = m_panels.GetSurfaceSize();
    const float width = (std::min)(kSettingsWidth, surface.x);
    const float height = (std::min)(kSettingsHeight, surface.y);
    SetRect({(surface.x - width) * 0.5f, (surface.y - height) * 0.5f, width, height});
}

std::string ProjectSettings::ChooseSelectionAfterSearch(
    const EditorSettingsRegistry& p_registry,
    const std::string& p_currentSelection,
    const std::string& p_searchText)
{
    const auto visible = p_registry.SearchByScope(p_searchText, EditorSettingPersistenceScope::User);
    if (visible.empty())
        return {};

    const auto currentIt = std::find_if(
        visible.begin(),
        visible.end(),
        [&p_currentSelection](const EditorSettingObject* p_object)
        {
            return p_object != nullptr && p_object->id == p_currentSelection;
        });
    if (currentIt != visible.end())
        return p_currentSelection;

    return visible.front()->id;
}

void ProjectSettings::LoadWindowState()
{
    auto& prefs = EditorPrefs::Instance();
    const double splitter = prefs.GetFloat(kSplitterKey, kDefaultSplitterWidth);
    if (splitter > 0.0)
        m_splitterWidth = (std::clamp)(static_cast<float>(splitter), kMinSplitterWidth, kMaxSplitterWidth);
    if (m_searchText.empty())
        m_searchText = prefs.GetString(kSearchKey, "");
    if (m_selectedSettingId.empty())
        m_selectedSettingId = prefs.GetString(kCurrentProviderKey, "");
    m_windowStateLoaded = true;
}

void ProjectSettings::EnsureInitialized()
{
    if (m_initialized)
        return;

    EditorSettings::RegisterSettingObjects(m_registry);
    if (!m_windowStateLoaded)
        LoadWindowState();
    // Context loaded these shared objects before the editor panels were created.
    // Loading again here would discard edits made through the Scene toolbar.
    if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::Context>())
        EditorSettingsPersistence::Load(GetSettingsPath(), m_registry);
    // The theme file is authoritative; reflect it into the General page.
    EditorSettings::GetGeneralSettingsObject().darkTheme = GetEditorThemeKind() == EditorThemeKind::Dark;
    m_initialized = true;
}

void ProjectSettings::PrepareContent()
{
    EnsureInitialized();
    if (m_boundRegistryRevision != m_registry.GetRevision())
    {
        m_selectedSettingId = ChooseSelectionAfterSearch(m_registry, m_selectedSettingId, m_searchText);
        InspectorTargetSet targets;
        if (const auto* setting = m_registry.Find(m_selectedSettingId))
        {
            targets.targets.push_back(InspectorTargetHandle::FromAsset(
                InspectorTargetKind::ProjectSettings, setting->id, {}, setting->type.GetName()));
        }
        m_inspector.SetEmbeddedTargets(std::move(targets), m_searchText);
        m_boundRegistryRevision = m_registry.GetRevision();
        MarkContentDirty();
    }
    ObserveContent(m_closeRequested, m_splitterWidth, m_inspector.SynchronizeContent());
}

std::unique_ptr<UI::UIElement> ProjectSettings::BuildContent(float width, float height)
{
    if (std::exchange(m_closeRequested, false)) { Close(); return {}; }
    if (m_boundRegistryRevision != m_registry.GetRevision())
        (void)SynchronizeContent();
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "settings");
    PlaceElement(*root, 0, 0, width, height);
    ApplyPanelSurface(*root);

    // Toolbar: search (300 wide), page reset, close.
    auto search = std::make_unique<UI::TextField>("settings-search");
    UI::TextFieldOptions options;
    options.placeholder = "Search settings";
    options.commitMode = UI::ETextFieldCommitMode::Continuous;
    search->Synchronize(m_searchText, options);
    ApplyPanelSearchField(*search);
    search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
        m_searchText = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        m_boundRegistryRevision = 0u;
        EditorPrefs::Instance().SetString(kSearchKey, m_searchText);
    });
    const float searchWidth = (std::min)(300.0f, (std::max)(80.0f, width - 260.0f));
    PlaceElement(*search, 4, 4, searchWidth, 25);
    root->AddChild(std::move(search));

    const bool hasSelection = m_registry.Find(m_selectedSettingId) != nullptr;
    auto reset = std::make_unique<UI::Button>("settings-reset");
    reset->SetText("Reset to Defaults");
    const bool canReset = hasSelection && m_dirtySettings.contains(m_selectedSettingId);
    reset->SetEnabled(canReset);
    ApplyPanelControl(*reset);
    if (canReset)
        reset->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&) { ResetSelectedSettings(); });
    PlaceElement(*reset, 4 + searchWidth + 4, 4, 120, 25);
    root->AddChild(std::move(reset));

    auto close = std::make_unique<UI::Button>("settings-close");
    close->SetText("Close");
    ApplyPanelControl(*close);
    close->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&) { m_closeRequested = true; });
    PlaceElement(*close, width - 60, 4, 56, 25);
    root->AddChild(std::move(close));

    const float categoryWidth = (std::clamp)(m_splitterWidth, kMinSplitterWidth,
        (std::min)(kMaxSplitterWidth, (std::max)(kMinSplitterWidth, width * 0.45f)));
    const float bodyTop = kToolbarHeight;
    const float bodyHeight = (std::max)(1.0f, height - bodyTop - 4);

    // Left: category tree (grouped by first path segment).
    auto categories = std::make_unique<UI::ScrollView>("settings-categories");
    UI::ScrollViewOptions scroll;
    scroll.region.size = {categoryWidth, bodyHeight};
    scroll.region.offset = {4, bodyTop};
    scroll.region.border = false;
    categories->Synchronize(scroll);
    float y = 4;
    std::string currentGroup;
    for (const auto* object : m_registry.SearchByScope(m_searchText, EditorSettingPersistenceScope::User))
    {
        const std::string group = CategoryGroup(object->categoryPath);
        if (group != currentGroup)
        {
            currentGroup = group;
            auto header = std::make_unique<UI::Label>("settings-group/" + group);
            header->SetText(group);
            header->AddClass("editor-panel-header");
            PlaceElement(*header, 6, y, categoryWidth - 12, 20);
            categories->AddChild(std::move(header));
            y += 24;
        }
        auto button = std::make_unique<UI::Button>(object->id);
        std::string text = object->displayName;
        if (m_dirtySettings.contains(object->id))
            text += " *";
        button->SetText(std::move(text));
        button->SetSelected(object->id == m_selectedSettingId);
        ApplyPanelControl(*button, object->id == m_selectedSettingId);
        const std::string id = object->id;
        button->AddEventListener(UI::UIEventType::Click, [this, id](UI::UIEvent&) {
            m_selectedSettingId = id;
            m_boundRegistryRevision = 0u;
            EditorPrefs::Instance().SetString(kCurrentProviderKey, id);
        });
        PlaceElement(*button, 14, y, categoryWidth - 20, 25);
        categories->AddChild(std::move(button));
        y += 29;
    }
    categories->SetContentExtent({categoryWidth, y});
    root->AddChild(std::move(categories));

    // Splitter between tree and detail (drag to resize, persisted).
    auto& splitter = AddPanelSplitter(*root, "settings-splitter", categoryWidth + 2, bodyTop, 4, bodyHeight);
    splitter.AddEventListener(UI::UIEventType::PointerDown, [this](UI::UIEvent& event) {
        m_draggingSplitter = true;
        event.requestPointerCapture = true;
    });
    splitter.AddEventListener(UI::UIEventType::PointerMove, [this](UI::UIEvent& event) {
        if (m_draggingSplitter)
            m_splitterWidth = (std::clamp)(event.position.x - 4.0f, kMinSplitterWidth, kMaxSplitterWidth);
    });
    const auto finishSplit = [this](UI::UIEvent&) {
        if (!std::exchange(m_draggingSplitter, false))
            return;
        MarkContentDirty();
        EditorPrefs::Instance().SetFloat(kSplitterKey, m_splitterWidth);
    };
    splitter.AddEventListener(UI::UIEventType::PointerUp, finishSplit);
    splitter.AddEventListener(UI::UIEventType::PointerCancel, finishSplit);

    const float detailX = categoryWidth + 10;
    const float detailWidth = (std::max)(1.0f, width - detailX - 4);
    const float footerHeight = m_restartRequiredFields.empty() && m_saveError.empty() ? 0.0f : kFooterHeight;

    if (const auto* selected = m_registry.Find(m_selectedSettingId))
    {
        // Header: page title.
        auto header = std::make_unique<UI::Label>("settings-header");
        header->SetText(selected->displayName);
        header->AddClass("editor-panel-header");
        PlaceElement(*header, detailX, bodyTop + 2, detailWidth, kHeaderHeight);
        root->AddChild(std::move(header));

        const float detailY = bodyTop + kHeaderHeight + 2;
        const float detailHeight = (std::max)(1.0f, height - detailY - footerHeight - 4);
        auto detail = m_inspector.BuildContent(detailWidth, detailHeight);
        PlaceElement(*detail, detailX, detailY, detailWidth, detailHeight);
        root->AddChild(std::move(detail));
    }
    else
    {
        AddPanelEmptyState(*root, "settings-empty",
            m_searchText.empty() ? "No settings pages are registered." : "No settings match \"" + m_searchText + "\".",
            detailX, bodyTop + 8, detailWidth);
    }

    if (!m_restartRequiredFields.empty())
    {
        auto restart = std::make_unique<UI::Label>("settings-restart");
        restart->SetText("Some changes require restart to take effect.");
        restart->AddClass("editor-error-state");
        PlaceElement(*restart, detailX, height - kFooterHeight - 2, detailWidth, 20);
        root->AddChild(std::move(restart));
    }
    if (!m_saveError.empty())
    {
        auto error = std::make_unique<UI::Label>("settings-save-error");
        error->SetText(m_saveError);
        error->AddClass("editor-error-state");
        PlaceElement(*error, detailX, height - (m_restartRequiredFields.empty() ? kFooterHeight : 2 * kFooterHeight) - 2, detailWidth, 20);
        root->AddChild(std::move(error));
    }
    return root;
}

void ProjectSettings::ResetSelectedSettings()
{
    if (m_selectedSettingId.empty())
        return;
    if (!EditorSettingsPersistence::ResetToDefaults(m_registry, m_selectedSettingId))
        return;
    m_dirtySettings.erase(m_selectedSettingId);
    std::erase_if(m_restartRequiredFields, [this](const std::string& field) {
        return field.starts_with(m_selectedSettingId + ".");
    });
    ApplyLiveSettings();
    m_inspector.Refresh();
    // Persist directly (dirty tracking was just cleared for this page).
    if (!EditorSettingsPersistence::Save(GetSettingsPath(), m_registry))
        m_saveError = "Could not save settings to " + GetSettingsPath().string();
    else
        m_saveError.clear();
}

void ProjectSettings::ApplyLiveSettings()
{
    if (NLS::Core::ServiceLocator::Contains<NLS::Editor::Context>())
        NLS::Core::ServiceLocator::Get<NLS::Editor::Context>().ApplyEditorSettings();
    if (NLS::Core::ServiceLocator::Contains<NLS::Editor::Editor>())
        NLS::Core::ServiceLocator::Get<NLS::Editor::Editor>().SyncConsoleSettings();
}

void ProjectSettings::HandleUndoHistoryEvent(const UndoHistoryEvent& p_event)
{
    if (p_event.kind != UndoHistoryEventKind::CommandApplied || !AffectsProjectSettings(p_event))
        return;

    // Inspector property commands already restored the reflected values. Apply
    // the derived runtime state after an initial edit, Undo, or Redo.
    ApplyLiveSettings();
    SynchronizeDirtySettingsFromUndo();
    MarkContentDirty();
}

void ProjectSettings::SynchronizeDirtySettingsFromUndo()
{
    const auto* undo = TryGetUndoService();
    if (undo == nullptr)
        return;

    for (const auto* settingPtr : m_registry.GetObjectsByScope(EditorSettingPersistenceScope::User))
    {
        const auto& setting = *settingPtr;
        const auto scope = MakeProjectSettingsUndoScope(setting.id);
        if (undo->GetScopeState(scope).IsDirty())
            m_dirtySettings.insert(setting.id);
        else
            m_dirtySettings.erase(setting.id);
    }
}

bool ProjectSettings::HasUnsavedSettings() const
{
    if (!m_dirtySettings.empty())
        return true;

    const auto* undo = TryGetUndoService();
    if (undo == nullptr)
        return false;

    const auto userObjects = m_registry.GetObjectsByScope(EditorSettingPersistenceScope::User);
    return std::any_of(
        userObjects.begin(),
        userObjects.end(),
        [undo](const EditorSettingObject* setting)
        {
            return setting != nullptr && undo->GetScopeState(MakeProjectSettingsUndoScope(setting->id)).IsDirty();
        });
}

void ProjectSettings::SaveIfDirty()
{
    if (!HasUnsavedSettings())
        return;

    if (!EditorSettingsPersistence::Save(GetSettingsPath(), m_registry))
    {
        m_saveError = "Could not save settings to " + GetSettingsPath().string();
        return;
    }
    m_saveError.clear();

    m_dirtySettings.clear();
    if (auto* undo = TryGetUndoService())
    {
        // The persistence file is a complete snapshot of the registry, so a
        // successful write establishes save points for every included setting.
        for (const auto& setting : m_registry.GetObjects())
            undo->MarkSaved(MakeProjectSettingsUndoScope(setting.id));
    }
}


std::filesystem::path ProjectSettings::GetSettingsPath() const
{
    return EditorSettingsPersistence::UserSettingsPath();
}
}
