#include "Panels/ProfilerPanel.h"
#include "Panels/ProfilerModuleRegistry.h"

#include <UI/Controls/DisclosureArrow.h>
#include <UI/Controls/Scroller.h>
#include <UI/Controls/Toggle.h>

#include <algorithm>

namespace NLS::Editor
{
void ProfilerPanel::AttachScrollable(UI::UIElement& parent, std::unique_ptr<UI::UIElement> content, const std::string& id, float right)
{
    auto& view = static_cast<UI::ScrollView&>(parent.AddChild(std::move(content)));
    auto bar = std::make_unique<UI::Scroller>(id);
    bar->SetAccessibilityLabel("Vertical scroll");
    const auto& layout = view.GetLayout();
    RetainedEditorForm::Place(*bar, {right - kScrollWidth, layout.offsetMin.y, kScrollWidth, layout.size.y});
    // Keep both siblings in the retained tree even when the thumb is hidden.
    bar->BindScrollView(&view);
    parent.AddChild(std::move(bar));
}

void ProfilerPanel::OnOpenChanged(const bool opened)
{
    if (!opened)
        m_moduleMenu = ModuleMenu::Closed;
}

void ProfilerPanel::OnFocusChanged(const bool focused)
{
    if (!focused)
        m_moduleMenu = ModuleMenu::Closed;
}

void ProfilerPanel::AppendModuleMenu(UI::UIElement& root, const float width, const float height)
{
    auto& registry = ProfilerModuleRegistry::Instance();
    const auto& modules = registry.Modules();
    const auto dismiss = [this](UI::UIEvent& event)
    {
        m_moduleMenu = ModuleMenu::Closed;
        MarkContentDirty();
        event.StopPropagation();
        event.PreventDefault();
    };
    root.AddEventListener(UI::UIEventType::KeyDown, [dismiss](UI::UIEvent& event)
                          {
        if (event.keyCode == 27u)
            dismiss(event); },
                          true);
    auto backdrop = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "modules/backdrop");
    backdrop->SetInteractive(true);
    backdrop->SetBackgroundColor({0, 0, 0, 0});
    RetainedEditorForm::Place(*backdrop, {0, 0, width, height});
    backdrop->AddEventListener(UI::UIEventType::PointerDown, dismiss);
    backdrop->AddEventListener(UI::UIEventType::ContextMenu, dismiss);
    root.AddChild(std::move(backdrop));

    constexpr float rowHeight = 26;
    constexpr float toolbarHeight = 30;
    const bool configure = m_moduleMenu == ModuleMenu::Configure;
    const bool confirm = m_moduleMenu == ModuleMenu::ConfirmReset;
    const float popupWidth = (std::min)(width - 8, configure ? 390.0f : 250.0f);
    const float rowsHeight = (static_cast<float>(modules.size()) + (configure ? 0 : 1)) * rowHeight;
    const float footerHeight = configure ? 62.0f : toolbarHeight;
    const float popupHeight = (std::min)(height - 28, confirm ? 94.0f : rowsHeight + footerHeight + 2);
    auto popup = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "modules/popup");
    popup->AddClass("editor-menu-popup");
    popup->SetInteractive(true);
    popup->SetAccessibilityLabel("Profiler Modules");
    RetainedEditorForm::Place(*popup, {4, 23, popupWidth, popupHeight});
    if (confirm)
    {
        auto& title = AddShellLabel(*popup, "modules/confirm-title", "Restore default modules?", 9, popupWidth - 18);
        RetainedEditorForm::Place(title, {9, 6, popupWidth - 18, 21});
        auto& note = AddShellLabel(*popup, "modules/confirm-note", "All custom modules will be deleted.", 9, popupWidth - 18);
        RetainedEditorForm::Place(note, {9, 30, popupWidth - 18, 20});
        auto& controls = AddPanelToolbar(*popup, "modules/confirm-actions", 1, 60, popupWidth - 2, toolbarHeight);
        AddShellButton(controls, "modules/cancel", "Cancel", 4, 100, [this]
                       { m_moduleMenu = ModuleMenu::Modules;
                       MarkContentDirty(); });
        AddShellButton(controls, "modules/confirm", "Restore Defaults", 108, popupWidth - 114, [this]
                       {
            ProfilerModuleRegistry::Instance().ResetDefaults();
            m_highlightsVisible = true;
            m_pinnedModules.clear();
            m_newModuleName.clear();
            m_newModuleCategory.clear();
            ActivateModule("cpu");
            m_moduleMenu = ModuleMenu::Closed;
                       MarkContentDirty(); });
        root.AddChild(std::move(popup));
        return;
    }

    const float listHeight = (std::max)(1.0f, popupHeight - footerHeight - 2);
    const float listWidth = popupWidth - 2 - (rowsHeight > listHeight ? kScrollWidth : 0);
    auto list = std::make_unique<UI::ScrollView>(configure ? "modules/config-list" : "modules/list");
    UI::ScrollViewOptions options;
    options.region.size = {listWidth, listHeight};
    options.region.offset = {1, 1};
    options.region.border = false;
    list->Synchronize(options);
    list->SetContentExtent({listWidth, rowsHeight});

    float y = 0;
    const auto addToggle = [&](const std::string& id, const std::string& caption, bool enabled, float space, std::function<void(bool)> apply)
    {
        auto toggle = std::make_unique<UI::Toggle>(id);
        UI::ToggleOptions options;
        options.rowLayout = true;
        options.markSide = 16;
        options.isOn = enabled;
        toggle->Synchronize(options);
        toggle->SetFocusable(true);
        toggle->SetAccessibilityLabel(caption);
        toggle->SetTooltip(caption);
        toggle->AddClass("editor-menu-row");
        RetainedEditorForm::Place(*toggle, {0, y, space, rowHeight});
        auto& label = AddShellLabel(*toggle, "name", caption, 28, space - 30);
        label.SetInteractive(false);
        RetainedEditorForm::Place(label, {28, 4, space - 30, 18});
        toggle->AddEventListener(UI::UIEventType::ValueChanged, [apply = std::move(apply)](UI::UIEvent& event)
                                 { apply(static_cast<const UI::Toggle&>(*event.target).IsOn()); });
        list->AddChild(std::move(toggle));
    };
    if (!configure)
    {
        addToggle("modules/highlights", "Highlights", m_highlightsVisible, listWidth, [this](bool enabled)
                  {
            m_highlightsVisible = enabled;
            MarkContentDirty();
            SavePreferences(); });
        y += rowHeight;
    }
    for (size_t i = 0; i < modules.size(); ++i)
    {
        const auto& module = modules[i];
        const auto& id = module.id;
        const float actionWidth = configure ? 114.0f : 50.0f;
        const float actionsX = listWidth - actionWidth;
        addToggle("modules/toggle/" + id, module.displayName, module.enabled, actionsX, [this, id](bool enabled)
                  {
            auto& registry = ProfilerModuleRegistry::Instance();
            registry.SetEnabled(id, enabled);
            if (!enabled && GetActiveModuleId() == id)
            {
                const auto& remaining = registry.Modules();
                const auto next = std::find_if(remaining.begin(), remaining.end(), [](const auto& entry) { return entry.enabled; });
                if (next != remaining.end())
                    ActivateModule(next->id);
            }
            else if (enabled && !registry.IsEnabled(GetActiveModuleId()))
                ActivateModule(id); });
        if (configure)
        {
            const auto addMove = [&](const int direction, const float x, const bool available)
            {
                const bool up = direction < 0;
                auto& button = AddShellButton(*list, std::string(up ? "modules/up/" : "modules/down/") + id, {}, x, 23, [id, direction]
                                              { ProfilerModuleRegistry::Instance().Move(id, direction); },
                                              false,
                                              available);
                button.SetTooltip(up ? "Move up" : "Move down");
                button.SetAccessibilityLabel(button.GetTooltip());
                RetainedEditorForm::Place(button, {x, y + 3, 23, 20});
                auto arrow = std::make_unique<UI::DisclosureArrow>("arrow", up ? UI::DisclosureArrowDirection::Up : UI::DisclosureArrowDirection::Down);
                RetainedEditorForm::Place(*arrow, {5, 4, 12, 12});
                button.AddChild(std::move(arrow));
            };
            addMove(-1, actionsX, i > 0);
            addMove(1, actionsX + 24, i + 1 < modules.size());
            if (module.dynamic)
            {
                auto& remove = AddShellButton(*list, "modules/remove/" + id, "Remove", actionsX + 48, 64, [this, id]
                                              {
                    auto& registry = ProfilerModuleRegistry::Instance();
                    if (!registry.RemoveDynamicModule(id))
                        return;
                    std::erase(m_pinnedModules, id);
                    if (GetActiveModuleId() == id)
                    {
                        const auto& modules = registry.Modules();
                        const auto active = std::find_if(modules.begin(), modules.end(), [](const auto& item) { return item.enabled; });
                        ActivateModule(active != modules.end() ? active->id : "cpu");
                    }
                    SavePreferences(); });
                RetainedEditorForm::Place(remove, {actionsX + 48, y + 3, 64, 20});
            }
        }
        else
        {
            const bool pinned = std::find(m_pinnedModules.begin(), m_pinnedModules.end(), id) != m_pinnedModules.end();
            const bool canPin = pinned || m_pinnedModules.size() < kMaxPinnedModules;
            auto& pin = AddShellButton(*list, "modules/pin/" + id, pinned ? "Unpin" : "Pin", actionsX, 48, [this, id]
                                       { ToggleModulePin(id); },
                                       pinned,
                                       canPin);
            pin.SetTooltip(canPin ? (pinned ? "Unpin module" : "Pin module") : "Up to four pinned modules");
            RetainedEditorForm::Place(pin, {actionsX, y + 3, 48, 20});
        }
        y += rowHeight;
    }
    AttachScrollable(*popup, std::move(list), configure ? "modules/config-scrollbar" : "modules/scrollbar", popupWidth - 1);
    auto& footer = AddPanelToolbar(*popup, "modules/actions", 1, listHeight + 1, popupWidth - 2, footerHeight);
    if (configure)
    {
        const auto addInput = [&](std::string id, std::string placeholder, std::string& value, float x, float w)
        {
            auto field = std::make_unique<UI::TextField>(std::move(id));
            UI::TextFieldOptions fieldOptions;
            fieldOptions.placeholder = std::move(placeholder);
            fieldOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
            field->Synchronize(value, fieldOptions);
            ApplyPanelSearchField(*field);
            RetainedEditorForm::Place(*field, {x, 4, w, 21});
            field->AddEventListener(UI::UIEventType::ValueChanged, [this, target = &value](UI::UIEvent& event)
                                    { *target = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
                                      MarkContentDirty(); });
            footer.AddChild(std::move(field));
        };
        addInput("modules/name", "Module name", m_newModuleName, 4, 168);
        addInput("modules/category", "Counter category", m_newModuleCategory, 176, popupWidth - 183);
        auto& add = AddShellButton(footer, "modules/add", "Add Counter Module", 4, 168, [this]
                                   {
            const auto id = ProfilerModuleRegistry::Instance().AddDynamicModule(m_newModuleName, m_newModuleCategory);
            if (!id.empty())
            {
                m_newModuleName.clear();
                m_newModuleCategory.clear();
                ActivateModule(id);
                m_moduleMenu = ModuleMenu::Modules;
                MarkContentDirty();
            } },
                                   false,
                                   !m_newModuleName.empty() && !m_newModuleCategory.empty());
        RetainedEditorForm::Place(add, {4, 31, 168, 23});
        auto& done = AddShellButton(footer, "modules/done", "Done", popupWidth - 72, 65, [this]
                                    { m_moduleMenu = ModuleMenu::Modules;
                       MarkContentDirty(); });
        RetainedEditorForm::Place(done, {popupWidth - 72, 31, 65, 23});
    }
    else
    {
        auto& configureButton = AddShellButton(footer, "modules/configure", "Configure", 4, 100, [this]
                                               { m_moduleMenu = ModuleMenu::Configure;
                       MarkContentDirty(); });
        auto& reset = AddShellButton(footer, "modules/restore", "Restore Defaults", 108, popupWidth - 114, [this]
                                     { m_moduleMenu = ModuleMenu::ConfirmReset;
                       MarkContentDirty(); });
        RetainedEditorForm::Place(configureButton, {4, 4, 100, 22});
        RetainedEditorForm::Place(reset, {108, 4, popupWidth - 114, 22});
    }
    root.AddChild(std::move(popup));
}
} // namespace NLS::Editor
