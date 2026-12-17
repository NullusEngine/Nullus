#include "Panels/ProjectSettingsWindow.h"
#include "Panels/EditorPanelPrimitives.h"

#include <ServiceLocator.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/TextField.h>
#include <UI/Controls/ScrollView.h>

#include <algorithm>
#include <array>

#include "Core/Context.h"
#include "Core/EditorInteractionBlocker.h"
#include "Core/PanelsManager.h"
#include "Inspector/ProjectSettingsTargetAdapter.h"
#include "Settings/EditorSettings.h"
#include "Settings/EditorSettingsPersistence.h"
#include "Settings/TagLayerSettings.h"
#include "Undo/EditorUndoService.h"

namespace NLS::Editor
{
namespace
{
constexpr float kRowHeight = 25.0f;
constexpr float kRowStep = 29.0f;
constexpr float kSidebarWidth = 150.0f;

void Place(UI::UIElement& child, float x, float y, float width, float height)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {(std::max)(0.0f, width), (std::max)(0.0f, height)};
    layout.clipChildren = true;
    child.SetLayout(layout);
}

EditorUndoService* TryGetUndoService()
{
    return NLS::Core::ServiceLocator::Contains<EditorUndoService>()
        ? &NLS::Core::ServiceLocator::Get<EditorUndoService>()
        : nullptr;
}
}

ProjectSettingsWindow::ProjectSettingsWindow(const std::string& title, bool opened, PanelsManager& panels)
    : UI::Panel({.name = title, .identity = "project-settings-window", .dock = UI::EPanelDock::Floating,
          .opened = false, .persistLayout = false}),
      m_panels(panels), m_inspector("Project Settings Properties", true)
{
    ProjectSettingsTargetAdapter::BindRegistry(m_registry);
    m_inspector.SetPropertyCommitted([this](const PropertyNode& property) {
        if (property.target.kind != InspectorTargetKind::ProjectSettings)
            return;
        const auto* setting = m_registry.Find(property.target.resourcePath);
        bool restart = false;
        if (setting != nullptr)
        {
            const auto field = setting->type.GetField(property.fieldName);
            restart = field.IsValid() && field.GetMeta().HasTag("RequiresRestart");
        }
        PersistProjectSettings(property.displayName.c_str(), restart);
    });
    SetOpened(opened);
    if (auto* undo = TryGetUndoService())
    {
        m_undoHistoryListener = undo->SubscribeHistoryChanged([this](const UndoHistoryEvent& event) {
            HandleUndoHistoryEvent(event);
        });
    }
}

ProjectSettingsWindow::~ProjectSettingsWindow()
{
    if (m_undoHistoryListener != 0u)
    {
        if (auto* undo = TryGetUndoService())
            undo->UnsubscribeHistoryChanged(m_undoHistoryListener);
    }
    if (IsOpened()) SetProjectSettingsWindowBlocksSceneInput(false);
    ProjectSettingsTargetAdapter::UnbindRegistry(m_registry);
}

void ProjectSettingsWindow::OnOpenChanged(bool opened)
{
    SetProjectSettingsWindowBlocksSceneInput(opened);
    if (!opened)
        return;
    EnsureInitialized();
    const auto surface = m_panels.GetSurfaceSize();
    const float width = (std::min)(860.0f, surface.x);
    const float height = (std::min)(560.0f, surface.y);
    SetRect({(surface.x - width) * 0.5f, (surface.y - height) * 0.5f, width, height});
}

void ProjectSettingsWindow::EnsureInitialized()
{
    if (m_initialized)
        return;
    EditorSettings::RegisterSettingObjects(m_registry);
    if (!NLS::Core::ServiceLocator::Contains<Context>())
    {
        EditorSettingsPersistence::Load(
            EditorSettingsPersistence::ResolveProjectSettingsPath({}), m_registry);
    }
    m_initialized = true;
}

void ProjectSettingsWindow::PersistProjectSettings(const char* labelText, bool restart)
{
    MarkContentDirty();
    if (!NLS::Core::ServiceLocator::Contains<Context>())
        return;
    auto& context = NLS::Core::ServiceLocator::Get<Context>();
    const auto path = EditorSettingsPersistence::ResolveProjectSettingsPath(
        std::filesystem::path(context.projectPath));
    if (!EditorSettingsPersistence::SaveProjectSettings(path, m_registry))
    {
        m_statusText = std::string("Could not save project settings to ") + path.string();
        return;
    }
    context.ApplyProjectSettings();
    m_statusText = std::string(labelText != nullptr ? labelText : "Change") +
        (restart ? " saved. Restart the editor to apply." : " saved.");
}

void ProjectSettingsWindow::HandleUndoHistoryEvent(const UndoHistoryEvent& event)
{
    if (event.kind != UndoHistoryEventKind::CommandApplied)
        return;
    const bool affects = std::any_of(event.scopes.begin(), event.scopes.end(), [](const UndoScopeId& scope) {
        return scope.kind == UndoScopeKind::ProjectSettings;
    });
    if (!affects)
        return;
    PersistProjectSettings("Change", false);
}

void ProjectSettingsWindow::PrepareContent()
{
    EnsureInitialized();
    if (m_boundRegistryRevision != m_registry.GetRevision())
    {
        InspectorTargetSet targets;
        if (const auto* setting = m_registry.Find(m_page))
        {
            targets.targets.push_back(InspectorTargetHandle::FromAsset(
                InspectorTargetKind::ProjectSettings, setting->id, {}, setting->type.GetName()));
        }
        m_inspector.SetEmbeddedTargets(std::move(targets), m_searchText);
        m_boundRegistryRevision = m_registry.GetRevision();
        MarkContentDirty();
    }
    const bool customPage = m_page == "tags" || m_page == "layers";
    ObserveContent(m_closeRequested, customPage, customPage ? TagLayerSettings::GetRevision() : m_inspector.SynchronizeContent());
}

std::unique_ptr<UI::UIElement> ProjectSettingsWindow::BuildContent(float width, float height)
{
    if (std::exchange(m_closeRequested, false)) { Close(); return {}; }
    if (m_boundRegistryRevision != m_registry.GetRevision())
        (void)SynchronizeContent();
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "project-settings-window");
    Place(*root, 0, 0, width, height);
    ApplyPanelSurface(*root);

    auto title = std::make_unique<UI::Label>("title");
    title->SetText("Project Settings");
    title->AddClass("editor-panel-header");
    Place(*title, 8, 4, 300, 25);
    root->AddChild(std::move(title));

    auto close = std::make_unique<UI::Button>("close");
    close->SetText("Close");
    ApplyPanelControl(*close);
    close->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&) { m_closeRequested = true; });
    Place(*close, width - 60, 4, 56, 25);
    root->AddChild(std::move(close));

    const float contentX = kSidebarWidth + 24.0f;
    const float contentWidth = (std::max)(1.0f, width - contentX - 8);

    // Sidebar: discovered Project pages in their declared order, then custom pages.
    const auto projectObjects = m_registry.GetObjectsByScope(EditorSettingPersistenceScope::Project);
    static constexpr std::array<const char*, 3> pageOrder{"Player", "Graphics", "Debugging"};
    const auto pageLess = [](const EditorSettingObject* left, const EditorSettingObject* right) {
        const auto rank = [](const EditorSettingObject* object) {
            for (size_t i = 0; i < pageOrder.size(); ++i)
                if (object->displayName == pageOrder[i])
                    return static_cast<int>(i);
            return static_cast<int>(pageOrder.size());
        };
        return rank(left) < rank(right);
    };
    std::vector<const EditorSettingObject*> ordered = projectObjects;
    std::sort(ordered.begin(), ordered.end(), pageLess);

    float pageY = 40.0f;
    const auto sidebarButton = [&](const std::string& id, const std::string& label) {
        auto button = std::make_unique<UI::Button>("page/" + id);
        button->SetText(label);
        const bool selected = m_page == id;
        button->SetSelected(selected);
        ApplyPanelControl(*button, selected);
        Place(*button, 8, pageY, kSidebarWidth, 25);
        button->AddEventListener(UI::UIEventType::Click, [this, id](UI::UIEvent&)
                                 {
            if (m_page == id)
                return;
            m_page = id;
            m_boundRegistryRevision = 0u; });
        root->AddChild(std::move(button));
        pageY += kRowStep;
    };
    for (const auto* object : ordered)
        sidebarButton(object->id, object->displayName);
    sidebarButton("tags", "Tags");
    sidebarButton("layers", "Layers");
    AddPanelSplitter(*root, "project-pages-splitter", kSidebarWidth + 16, 36, 4,
        (std::max)(1.0f, height - 72));

    const bool isCustomPage = m_page == "tags" || m_page == "layers";
    const EditorSettingObject* selectedObject = m_registry.Find(m_page);

    if (!isCustomPage && selectedObject != nullptr)
    {
        // Search field (mirrors Preferences toolbar search).
        auto search = std::make_unique<UI::TextField>("project-search");
        UI::TextFieldOptions options;
        options.placeholder = "Search settings";
        options.commitMode = UI::ETextFieldCommitMode::Continuous;
        search->Synchronize(m_searchText, options);
        ApplyPanelSearchField(*search);
        Place(*search, contentX, 36, (std::min)(300.0f, contentWidth), 25);
        search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
            m_searchText = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
            m_boundRegistryRevision = 0u;
        });
        root->AddChild(std::move(search));

        auto header = std::make_unique<UI::Label>("page-header");
        header->SetText(selectedObject->displayName);
        header->AddClass("editor-panel-header");
        Place(*header, contentX, 66, contentWidth, 22);
        root->AddChild(std::move(header));

        const float detailY = 92.0f;
        const float detailHeight = (std::max)(1.0f, height - detailY - 34);
        auto detail = m_inspector.BuildContent(contentWidth, detailHeight);
        Place(*detail, contentX, detailY, contentWidth, detailHeight);
        root->AddChild(std::move(detail));
    }
    else
    {
        if (!NLS::Core::ServiceLocator::Contains<Context>())
        {
            auto label = std::make_unique<UI::Label>("no-context");
            label->SetText("No project is loaded.");
            label->AddClass("editor-error-state");
            Place(*label, contentX, 40, contentWidth, kRowHeight);
            root->AddChild(std::move(label));
        }
        else
        {
            auto& context = NLS::Core::ServiceLocator::Get<Context>();
            const auto persistTagLayers = [this, &context]()
            {
                MarkContentDirty();
                if (!TagLayerSettings::SaveToProject(std::filesystem::path(context.projectPath)))
                    m_statusText = "Could not save ProjectSettings/tag-layer-settings.json.";
                else
                    m_statusText = "Tags & Layers saved.";
            };
            auto list = std::make_unique<UI::ScrollView>("fields");
            UI::ScrollViewOptions scroll;
            scroll.region.size = {contentWidth, (std::max)(1.0f, height - 76)};
            scroll.region.offset = {contentX, 36};
            scroll.region.border = false;
            list->Synchronize(scroll);

            float y = 4.0f;
            const float labelWidth = (std::min)(260.0f, (std::max)(120.0f, contentWidth * 0.42f));
            const float fieldX = labelWidth + 12.0f;
            auto header = std::make_unique<UI::Label>("page-title");
            header->SetText(m_page == "tags" ? "Tags" : "Layers");
            header->AddClass("editor-panel-header");
            Place(*header, 4, y, contentWidth - 8, 20);
            list->AddChild(std::move(header));
            y += 26.0f;

            if (m_page == "tags")
            {
                const auto tags = TagLayerSettings::GetTags();
                for (size_t index = 0; index < tags.size(); ++index)
                {
                    auto label = std::make_unique<UI::Label>(std::string("label/tag/") + std::to_string(index));
                    label->SetText("Tag " + std::to_string(index));
                    Place(*label, 4, y, labelWidth, kRowHeight);
                    list->AddChild(std::move(label));
                    auto field = std::make_unique<UI::TextField>(std::string("field/tag/") + std::to_string(index));
                    UI::TextFieldOptions options;
                    options.commitMode = UI::ETextFieldCommitMode::SingleLine;
                    field->Synchronize(tags[index], options);
                    ApplyPanelSearchField(*field);
                    if (index == 0)
                        field->SetEnabled(false);
                    Place(*field, fieldX, y, 220, kRowHeight);
                    const size_t tagIndex = index;
                    field->AddEventListener(UI::UIEventType::ValueChanged,
                        [this, persistTagLayers, tagIndex](UI::UIEvent& event) mutable {
                            const std::string text = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
                            auto copy = TagLayerSettings::GetTags();
                            if (tagIndex >= copy.size())
                                return;
                            copy[tagIndex] = text;
                            if (!TagLayerSettings::SetTags(copy))
                            {
                                m_statusText = "Duplicate tag name; change rejected.";
                                MarkContentDirty();
                            }
                            else
                                persistTagLayers();
                        });
                    list->AddChild(std::move(field));
                    if (index > 0)
                    {
                        auto remove = std::make_unique<UI::Button>(std::string("remove/tag/") + std::to_string(index));
                        remove->SetText("-");
                        remove->SetTooltip("Remove tag");
                        ApplyPanelControl(*remove);
                        Place(*remove, fieldX + 228, y, 48, kRowHeight);
                        remove->AddEventListener(UI::UIEventType::Click, [this, persistTagLayers, tagIndex](UI::UIEvent&) {
                            auto copy = TagLayerSettings::GetTags();
                            if (tagIndex < copy.size() && copy.size() > 1)
                            {
                                copy.erase(copy.begin() + static_cast<std::ptrdiff_t>(tagIndex));
                                if (TagLayerSettings::SetTags(copy))
                                    persistTagLayers();
                            }
                        });
                        list->AddChild(std::move(remove));
                    }
                    y += kRowStep;
                }
                auto addTag = std::make_unique<UI::Button>("add-tag");
                addTag->SetText("Add Tag");
                ApplyPanelControl(*addTag);
                Place(*addTag, fieldX, y, 100, kRowHeight);
                addTag->AddEventListener(UI::UIEventType::Click, [this, persistTagLayers](UI::UIEvent&) {
                    auto copy = TagLayerSettings::GetTags();
                    std::string name = "New Tag";
                    for (size_t suffix = 1; std::find(copy.begin(), copy.end(), name) != copy.end(); ++suffix)
                        name = "New Tag " + std::to_string(suffix);
                    copy.push_back(name);
                    if (TagLayerSettings::SetTags(copy))
                        persistTagLayers();
                });
                list->AddChild(std::move(addTag));
                y += kRowStep;
            }
            else
            {
                const auto layers = TagLayerSettings::GetLayers();
                for (size_t index = TagLayerSettings::FirstUserLayer; index < TagLayerSettings::LayerCount; ++index)
                {
                    auto label = std::make_unique<UI::Label>(std::string("label/layer/") + std::to_string(index));
                    label->SetText("Layer " + std::to_string(index));
                    Place(*label, 4, y, labelWidth, kRowHeight);
                    list->AddChild(std::move(label));
                    auto field = std::make_unique<UI::TextField>(std::string("field/layer/") + std::to_string(index));
                    UI::TextFieldOptions options;
                    options.commitMode = UI::ETextFieldCommitMode::SingleLine;
                    field->Synchronize(layers[index], options);
                    ApplyPanelSearchField(*field);
                    Place(*field, fieldX, y, 220, kRowHeight);
                    const size_t layerIndex = index;
                    field->AddEventListener(UI::UIEventType::ValueChanged,
                        [this, persistTagLayers, layerIndex](UI::UIEvent& event) mutable {
                            const std::string text = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
                            auto copy = TagLayerSettings::GetLayers();
                            copy[layerIndex] = text;
                            (void)TagLayerSettings::SetLayers(copy);
                            persistTagLayers();
                        });
                    list->AddChild(std::move(field));
                    y += kRowStep;
                }
            }

            list->SetContentExtent({contentWidth, y});
            root->AddChild(std::move(list));
        }
    }

    auto footer = std::make_unique<UI::Label>("footer");
    footer->SetText(m_statusText.empty()
        ? "Changes are saved to ProjectSettings/editor-settings.json immediately."
        : m_statusText);
    if (!m_statusText.empty())
        footer->AddClass("editor-error-state");
    Place(*footer, 8, height - 30, width - 16, 20);
    root->AddChild(std::move(footer));
    return root;
}
}
