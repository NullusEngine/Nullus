#include "Panels/ShortcutConflictWindow.h"
#include "Panels/EditorPanelPrimitives.h"

#include <ServiceLocator.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>

#include <algorithm>

#include "Core/EditorInteractionBlocker.h"
#include "Core/PanelsManager.h"
#include "Shortcuts/EditorShortcutBindingEdits.h"

namespace NLS::Editor
{
namespace
{
constexpr float kRowHeight = 25.0f;
constexpr float kRowStep = 29.0f;
constexpr float kWindowWidth = 550.0f;

void Place(UI::UIElement& child, float x, float y, float width, float height)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {(std::max)(0.0f, width), (std::max)(0.0f, height)};
    layout.clipChildren = true;
    child.SetLayout(layout);
}
}

ShortcutConflictWindow::ShortcutConflictWindow(const std::string& title, PanelsManager& panels)
    : UI::Panel({.name = title, .identity = "shortcut-conflict", .dock = UI::EPanelDock::Floating,
          .opened = false, .persistLayout = false}), m_panels(panels)
{
}

ShortcutConflictWindow::~ShortcutConflictWindow()
{
    if (IsOpened()) SetEditorModalSceneInputBlocked("ShortcutConflict", false);
}

void ShortcutConflictWindow::OnOpenChanged(bool opened)
{
    SetEditorModalSceneInputBlocked("ShortcutConflict", opened);
    if (!opened)
        m_conflict.reset();
}

void ShortcutConflictWindow::ShowConflict(const ShortcutRuntimeConflict& conflict)
{
    m_conflict = conflict;
    MarkContentDirty();
    m_closeRequested = false;
    const auto surface = m_panels.GetSurfaceSize();
    const float rows = static_cast<float>(conflict.candidateIds.size());
    const float height = (std::min)(600.0f, (std::max)(250.0f, 90.0f + rows * kRowStep));
    const float width = (std::min)(kWindowWidth, surface.x);
    SetRect({(surface.x - width) * 0.5f, (surface.y - height) * 0.5f, width, height});
    SetOpened(true);
    Focus();
}

void ShortcutConflictWindow::Perform(const std::string& commandId, bool rebind)
{
    auto& shortcuts = NLS_SERVICE(EditorShortcutService);
    if (rebind && m_conflict && !m_conflict->binding.parts.empty())
    {
        const auto key = static_cast<Windowing::EKey>(m_conflict->binding.parts.front().path.control);
        shortcuts.EnsureEditableProfile();
        for (const auto& candidate : m_conflict->candidateIds)
        {
            if (candidate == commandId)
                continue;
            const int slot = shortcuts.GetSlotIndexForKey(candidate, key);
            if (slot < 0)
                continue;
            Input::BindingOverride clear;
            clear.state = Input::OverrideState::ExplicitlyUnbound;
            std::string error;
            (void)ApplyShortcutSlot(candidate, static_cast<size_t>(slot), clear, error, true);
        }
    }
    InvocationContext context;
    context.source = CommandSource::Shortcut;
    (void)shortcuts.ExecuteCommandForced(commandId, context);
    m_closeRequested = true;
    MarkContentDirty();
}

std::unique_ptr<UI::UIElement> ShortcutConflictWindow::BuildContent(float width, float height)
{
    if (std::exchange(m_closeRequested, false))
    {
        Close();
        return {};
    }
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "shortcut-conflict");
    Place(*root, 0, 0, width, height);
    ApplyPanelSurface(*root);
    if (!m_conflict)
        return root;

    auto& shortcuts = NLS_SERVICE(EditorShortcutService);
    auto title = std::make_unique<UI::Label>("title");
    title->SetText("Binding Conflict");
    title->AddClass("editor-panel-header");
    Place(*title, 8, 6, width - 16, 22);
    root->AddChild(std::move(title));

    auto message = std::make_unique<UI::Label>("message");
    message->SetText("This key is assigned to multiple commands. Choose one to perform, or rebind the key to it (clearing it from the others).");
    Place(*message, 8, 30, width - 16, 36);
    root->AddChild(std::move(message));

    float y = 72.0f;
    for (const auto& candidateId : m_conflict->candidateIds)
    {
        const ShortcutDescriptor* descriptor = nullptr;
        for (const auto* command : shortcuts.GetCommands())
            if (command->id == candidateId)
                descriptor = command;
        const std::string bindingText = [&] {
            if (candidateId == m_conflict->commandId)
                return shortcuts.GetBindingSlotDisplayText(candidateId, m_conflict->slot);
            if (!m_conflict->binding.parts.empty())
            {
                const auto key = static_cast<Windowing::EKey>(m_conflict->binding.parts.front().path.control);
                const int slot = shortcuts.GetSlotIndexForKey(candidateId, key);
                if (slot >= 0)
                    return shortcuts.GetBindingSlotDisplayText(candidateId, static_cast<size_t>(slot));
            }
            return shortcuts.GetBindingDisplayText(candidateId);
        }();
        auto name = std::make_unique<UI::Label>("candidate/" + candidateId);
        name->SetText(descriptor != nullptr ? descriptor->displayName : candidateId);
        Place(*name, 8, y, 250, kRowHeight);
        root->AddChild(std::move(name));
        auto binding = std::make_unique<UI::Label>("binding/" + candidateId);
        binding->SetText(bindingText);
        Place(*binding, 262, y, 120, kRowHeight);
        root->AddChild(std::move(binding));

        auto perform = std::make_unique<UI::Button>("perform/" + candidateId);
        perform->SetText("Perform");
        if (m_conflict->clutch)
        {
            perform->SetEnabled(false);
            perform->SetTooltip("Continuous (Clutch) activations can only be rebound, not performed once");
        }
        ApplyPanelControl(*perform);
        Place(*perform, width - 196, y, 90, kRowHeight);
        perform->AddEventListener(UI::UIEventType::Click, [this, candidateId](UI::UIEvent&) { Perform(candidateId, false); });
        root->AddChild(std::move(perform));

        auto rebind = std::make_unique<UI::Button>("rebind/" + candidateId);
        rebind->SetText("Rebind");
        ApplyPanelControl(*rebind);
        Place(*rebind, width - 102, y, 94, kRowHeight);
        rebind->AddEventListener(UI::UIEventType::Click, [this, candidateId](UI::UIEvent&) { Perform(candidateId, true); });
        root->AddChild(std::move(rebind));
        y += kRowStep;
    }

    auto cancel = std::make_unique<UI::Button>("cancel");
    cancel->SetText("Cancel");
    ApplyPanelControl(*cancel);
    Place(*cancel, width - 102, height - 33, 94, kRowHeight);
    cancel->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&)
                             {
        m_closeRequested = true;
        MarkContentDirty(); });
    root->AddChild(std::move(cancel));
    return root;
}
}
