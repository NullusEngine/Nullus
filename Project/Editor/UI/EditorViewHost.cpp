#include "UI/EditorViewHost.h"
#include "UI/PanelDocking.h"

#include "Core/PanelsManager.h"
#include "Core/EditorStyle.h"
#include "Icons/Generated/IconIds.generated.h"
#include <Debug/Logger.h>
#include <UI/Core/UIModalState.h>
#include <UI/Panels/PanelView.h>
#include <UI/Panels/Panel.h>
#include <UI/Rendering/UIDrawSnapshot.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace NLS::Editor
{
namespace
{
// A legacy file is one main tree. Each W record starts another tree in the same preorder format.
std::string_view DockTreeForWindow(std::string_view layout, const std::string_view identity = {})
{
    constexpr std::string_view marker = "\nW\t";
    if (identity.empty())
        return layout.substr(0, layout.find(marker));

    while (true)
    {
        const auto start = layout.find(marker);
        if (start == std::string_view::npos)
            return {};
        layout.remove_prefix(start + marker.size());
        const auto end = layout.find('\n');
        if (end == std::string_view::npos)
            return {};
        if (layout.substr(0, end) == identity)
        {
            layout.remove_prefix(end + 1u);
            return layout.substr(0, layout.find(marker));
        }
        layout.remove_prefix(end);
    }
}

bool DispatchAndFocusPanel(auto& target, const UI::UIInputEvent& input, PanelsManager* panels)
{
    const bool handled = target.Dispatch(input);
    if (panels && (input.type == UI::UIEventType::PointerDown || input.type == UI::UIEventType::ContextMenu))
    {
        if (auto* selected = dynamic_cast<UI::PanelView*>(target.GetSelectedAt(input.position)))
            panels->GetRegistry().SetFocused(selected->GetSourcePanel().GetIdentity());
    }
    return handled;
}
} // namespace

EditorViewHost::~EditorViewHost() = default;

std::unique_ptr<UI::PanelView> EditorViewHost::CreatePanelView(UI::Panel& panel)
{
    auto entity = m_entities.find(panel.GetIdentity());
    if (entity == m_entities.end())
        entity = m_entities.emplace(panel.GetIdentity(),
                                    UI::EntityId{m_nextEntityIndex++, 1u})
                     .first;
    panel.SetStyleSheet(GetEditorNSSTheme());
    return std::make_unique<UI::PanelView>(panel, entity->second);
}

UI::GUIView& EditorViewHost::EnsurePaneView(UI::Panel& panel)
{
    const auto found = m_paneViews.find(panel.GetIdentity());
    if (found != m_paneViews.end())
    {
        found->second->SetTitle(panel.GetName());
        found->second->SetFocused(panel.IsFocused());
        found->second->SetHasUnsavedChanges(panel.HasUnsavedChanges());
        return *found->second;
    }
    auto pane = CreatePanelView(panel);
    UI::GUIView& reference = *pane;
    reference.SetFocused(panel.IsFocused());
    reference.SetHasUnsavedChanges(panel.HasUnsavedChanges());
    m_paneViews.emplace(panel.GetIdentity(), std::move(pane));
    return reference;
}

void EditorViewHost::EnsureMainWindow()
{
    if (m_mainWindow != nullptr)
        return;
    m_mainWindow = std::make_unique<UI::DockWindow>("main", true);
    auto root = std::make_unique<UI::SplitView>(UI::DockSplitOrientation::Vertical);
    root->SetDrawSeparators(false);
    auto workspace = std::make_unique<UI::SplitView>(UI::DockSplitOrientation::Horizontal);
    workspace->SetDrawSeparators(true);
    m_workspace = workspace.get();
    root->AddChild(std::move(workspace), static_cast<std::size_t>(-1), 1.0f);
    m_mainWindow->SetRoot(std::move(root));
    m_mainWindow->SetWorkspaceView(m_workspace);
    m_mainWindowBuilt = false;
}

void EditorViewHost::ApplyAreaMetrics(UI::DockArea& area) const
{
    area.SetTabHeight(GetEditorMetrics().tabHeight);
    area.SetTabFontSize(static_cast<uint16_t>(GetEditorMetrics().tabFontSize));
}

void EditorViewHost::AttachTabMenu(UI::DockArea& area, UI::DockWindow* window)
{
    UI::DockArea* areaPointer = &area;
    // Floating windows draw their own caption buttons at the right of the tab strip; the main
    // window keeps only the shared window menu because the OS supplies its caption buttons.
    // Caption buttons sit at the top-right of the floating window only.
    const bool floating = window != nullptr && window != m_mainWindow.get() && static_cast<bool>(m_floatingWindowPresenter);
    area.SetWindowControlsVisible(floating && IsTopRightArea(area));
    area.SetWindowControlHandler([this, areaPointer](UI::DockArea::WindowControl control)
                                 {
        if (m_floatingWindowControl == nullptr || areaPointer == nullptr)
            return;
        if (auto* areaWindow = areaPointer->GetWindow(); areaWindow != nullptr)
            m_floatingWindowControl(*areaWindow, control); });
    area.SetTabActionAllowed([this, areaPointer]()
                             { return areaPointer->GetWindow() != m_mainWindow.get()
                                      || (m_workspace != nullptr && m_workspace->GetPaneCount() > 1u); });
    area.SetPaneClosableProvider([](const UI::GUIView& view)
                                 {
        const auto* panelView = dynamic_cast<const UI::PanelView*>(&view);
        return panelView == nullptr || panelView->GetSourcePanel().IsClosable(); });
    area.SetPaneCanMaximizeProvider([](const UI::GUIView& view)
                                    {
        const auto* panelView = dynamic_cast<const UI::PanelView*>(&view);
        return panelView == nullptr || panelView->GetSourcePanel().CanMaximize(); });
    area.SetTabAddedHandler([](UI::GUIView& view)
                            {
        if (auto* panelView = dynamic_cast<UI::PanelView*>(&view))
            panelView->GetSourcePanel().OnAddedAsTab(); });
    area.SetTabRemovedHandler([](UI::GUIView& view)
                              {
        if (auto* panelView = dynamic_cast<UI::PanelView*>(&view))
            panelView->GetSourcePanel().OnBeforeRemovedAsTab(); });
    area.SetTabDetachedHandler([](UI::GUIView& view)
                               {
        if (auto* panelView = dynamic_cast<UI::PanelView*>(&view))
            panelView->GetSourcePanel().OnTabDetached(); });
    area.SetTabDraggingHandler([](UI::GUIView& view)
                               {
        if (auto* panelView = dynamic_cast<UI::PanelView*>(&view))
            panelView->GetSourcePanel().OnTabDragging(); });
    area.SetTabMenuHost(
        [this]()
        {
            std::vector<std::string> names;
            if (m_panels == nullptr)
                return names;
            for (const auto& panel : m_panels->GetRegistry().GetPanels())
                if (panel && (!panel->IsOpened() || panel->GetTabFactory()) && panel->GetSpec().fixedHeight <= 0.0f
                    && (!m_excludedPanel || !m_excludedPanel(*panel)))
                    names.push_back(panel->GetName());
            return names;
        },
        [this, areaPointer](const std::string& name)
        {
            if (m_panels == nullptr || areaPointer == nullptr)
                return;
            const auto& panels = m_panels->GetRegistry().GetPanels();
            const auto found = std::find_if(panels.begin(), panels.end(), [&name](const auto& candidate)
                                            { return candidate && candidate->GetName() == name && (!candidate->IsOpened() || candidate->GetTabFactory()); });
            if (found == panels.end())
                return;
            auto* panel = found->get();
            if (panel->IsOpened())
            {
                panel = m_panels->CreateAdditionalTab(*panel);
                if (!panel)
                    return;
            }
            auto* targetWindow = areaPointer->GetWindow();
            if (targetWindow && !targetWindow->IsMainWindow())
            {
                panel->SetDock(UI::EPanelDock::Floating);
                panel->SetFloatingGroup(targetWindow->GetIdentity());
                panel->SetRect(targetWindow->GetRect());
            }
            else
                SetPanelDockForZone(*panel, UI::DockDropZone::Center);
            panel->SetOpened(true);
            auto& view = EnsurePaneView(*panel);
            DetachPaneEverywhere(view);
            areaPointer->AddPane(view);
            (void)areaPointer->Select(areaPointer->GetPaneCount() - 1u);
            panel->Focus();
        },
        [this](UI::Panel& panel, UI::GenericMenu& menu)
        {
            if (m_panels && m_panels->IsDockspace())
                AppendPanelDockMenu(panel, m_panels->GetRegistry(), menu);
        });
    UpdateTabExtraButtons(area);
}

void EditorViewHost::UpdateTabExtraButtons(UI::DockArea& area)
{
    std::vector<UI::DockArea::TabExtraButton> buttons;
    UI::Panel* selected = nullptr;
    if (auto* panelView = dynamic_cast<UI::PanelView*>(area.GetSelected()))
        selected = &panelView->GetSourcePanel();

    if (selected != nullptr && selected->IsLockable())
    {
        UI::DockArea::TabExtraButton lock;
        lock.id = "lock/" + selected->GetIdentity();
        if (m_tabIconResolver)
            lock.icon = m_tabIconResolver(selected->IsLocked() ? InspectorLock : InspectorUnlock);
        lock.tooltip = selected->IsLocked() ? "Unlock" : "Lock";
        lock.active = selected->IsLocked();
        lock.onClick = [selected]
        { selected->SetLocked(!selected->IsLocked()); };
        buttons.push_back(std::move(lock));
    }

    if (selected != nullptr && selected->GetDataModeCount() > 1u)
    {
        const uint32_t mode = selected->GetDataMode();
        UI::DockArea::TabExtraButton dataMode;
        dataMode.id = "data/" + selected->GetIdentity() + "/" + std::to_string(mode);
        if (m_tabIconResolver)
            dataMode.icon = m_tabIconResolver(InspectorLayer);
        dataMode.tooltip = selected->GetDataModeName(mode);
        dataMode.active = mode != 0u;
        dataMode.onClick = [selected]
        {
            const uint32_t count = selected->GetDataModeCount();
            if (count > 1u)
                (void)selected->SetDataMode((selected->GetDataMode() + 1u) % count);
        };
        buttons.push_back(std::move(dataMode));
    }

    if (selected != nullptr)
    {
        auto actions = selected->GetWindowActions();
        // Window actions are ordered by priority and skipped when their validate handler refuses.
        std::stable_sort(actions.begin(), actions.end(), [](const UI::Panel::WindowActionButton& lhs, const UI::Panel::WindowActionButton& rhs)
                         { return lhs.priority < rhs.priority; });
        for (const auto& action : actions)
        {
            if (action.validate && !action.validate())
                continue;
            UI::DockArea::TabExtraButton button;
            button.id = "action/" + selected->GetIdentity() + "/" + action.id;
            button.glyph = action.glyph;
            if (!action.iconId.empty() && m_tabIconResolver)
                button.icon = m_tabIconResolver(IconId{action.iconId});
            button.tooltip = action.tooltip;
            button.width = action.width;
            button.active = action.active;
            button.onClick = action.onClick;
            buttons.push_back(std::move(button));
        }
    }

    area.SetTabExtraButtons(std::move(buttons));
}

void EditorViewHost::DetachPaneEverywhere(UI::GUIView& view)
{
    auto detachFrom = [&view](UI::DockWindow& window)
    {
        if (window.GetMaximizedView() == &view)
            window.ToggleMaximize(view);
        std::vector<UI::DockArea*> areas;
        window.CollectAreas(areas);
        for (auto* area : areas)
            if (area != nullptr && area->ContainsPane(view))
                (void)area->DetachPane(view);
    };
    if (m_mainWindow != nullptr)
        detachFrom(*m_mainWindow);
    for (const auto& window : m_floatingDocks)
        if (window != nullptr)
            detachFrom(*window);
}

void EditorViewHost::RemovePaneView(const std::string& identity)
{
    const auto found = m_paneViews.find(identity);
    if (found == m_paneViews.end())
        return;
    DetachPaneEverywhere(*found->second);
    m_paneViews.erase(found);
}

void EditorViewHost::ClosePane(const std::string& identity)
{
    RemovePaneView(identity);
    if (auto* panel = m_panels ? m_panels->GetRegistry().Find(identity) : nullptr)
        panel->Close();
}

void EditorViewHost::ErasePaneViewsNotIn(const std::unordered_set<std::string>& keep)
{
    std::vector<std::string> remove;
    for (const auto& entry : m_paneViews)
        if (keep.find(entry.first) == keep.end())
            remove.push_back(entry.first);
    for (const auto& identity : remove)
        RemovePaneView(identity);
}

UI::DockArea* EditorViewHost::EnsureDefaultWorkspaceArea()
{
    if (m_workspace == nullptr)
        return nullptr;
    if (auto* first = m_workspace->GetFirstArea())
        return first;
    auto area = std::make_unique<UI::DockArea>("workspace/default");
    ApplyAreaMetrics(*area);
    area->SetTabStripVisible(true);
    auto& reference = m_workspace->AddChild(std::move(area),
                                            static_cast<std::size_t>(-1),
                                            1.0f);
    return static_cast<UI::DockArea*>(&reference);
}

void EditorViewHost::ReconcileFixedAreas(const std::vector<PanelPlacement>& top,
                                         const std::vector<PanelPlacement>& bottom)
{
    if (m_mainWindow == nullptr || m_workspace == nullptr)
        return;
    auto* root = dynamic_cast<UI::SplitView*>(m_mainWindow->GetRoot());
    if (root == nullptr)
        return;

    auto workspaceOwned = root->RemoveChild(*m_workspace);
    if (workspaceOwned == nullptr)
        return;
    root->ClearChildren();

    std::size_t index = 0u;
    for (const auto& placement : top)
    {
        if (placement.panel == nullptr)
            continue;
        auto area = std::make_unique<UI::DockArea>("fixed/" + placement.panel->GetIdentity());
        ApplyAreaMetrics(*area);
        area->SetTabStripVisible(false);
        area->SetFixedSize(placement.panel->GetSpec().fixedHeight);
        auto& reference = root->AddChild(std::move(area), index++, 1.0f);
        auto* dockArea = static_cast<UI::DockArea*>(&reference);
        auto& view = EnsurePaneView(*placement.panel);
        DetachPaneEverywhere(view);
        dockArea->AddPane(view);
        AttachTabMenu(*dockArea, m_mainWindow.get());
    }

    root->AddChild(std::move(workspaceOwned), index++, 1.0f);

    for (auto it = bottom.rbegin(); it != bottom.rend(); ++it)
    {
        const auto& placement = *it;
        if (placement.panel == nullptr)
            continue;
        auto area = std::make_unique<UI::DockArea>("fixed/" + placement.panel->GetIdentity());
        ApplyAreaMetrics(*area);
        area->SetTabStripVisible(false);
        area->SetFixedSize(placement.panel->GetSpec().fixedHeight);
        auto& reference = root->AddChild(std::move(area), index++, 1.0f);
        auto* dockArea = static_cast<UI::DockArea*>(&reference);
        auto& view = EnsurePaneView(*placement.panel);
        DetachPaneEverywhere(view);
        dockArea->AddPane(view);
        AttachTabMenu(*dockArea, m_mainWindow.get());
    }
}

void EditorViewHost::PruneEmptyWorkspaceAreas()
{
    if (m_workspace == nullptr)
        return;
    std::vector<UI::DockArea*> areas;
    m_workspace->CollectAreas(areas);
    for (auto* area : areas)
    {
        if (area == nullptr || area->GetPaneCount() != 0u)
            continue;
        auto* parent = area->GetParent();
        if (parent == nullptr)
            continue;
        (void)parent->RemoveChild(*area);
    }
    m_workspace->PruneEmpty();
}

void EditorViewHost::PlaceMissingPanes(const std::vector<PanelPlacement>& workspace, std::vector<PanelPlacement>& floating)
{
    std::vector<const PanelPlacement*> pending;
    for (const auto& placement : workspace)
    {
        if (placement.panel && !m_workspace->FindAreaContaining(EnsurePaneView(*placement.panel)))
            pending.push_back(&placement);
    }
    if (pending.empty())
        return;

    // Establish the document group before any edge groups, regardless of registration order.
    std::stable_partition(pending.begin(), pending.end(), [](const auto* placement)
                          { return placement->dock == UI::EPanelDock::Center; });
    const auto findAnchor = [this](const std::string& identity) -> UI::DockArea*
    {
        const auto found = m_paneViews.find(identity);
        return found == m_paneViews.end() ? nullptr : m_workspace->FindAreaContaining(*found->second);
    };

    while (!pending.empty())
    {
        auto next = std::find_if(pending.begin(), pending.end(), [&](const auto* placement)
                                 { return placement->tabWith.empty() || findAnchor(placement->tabWith); });
        // Missing anchors and cycles fall back to the panel's own dock.
        if (next == pending.end())
            next = pending.begin();
        const auto& placement = **next;
        pending.erase(next);
        auto& panel = *placement.panel;
        auto& view = EnsurePaneView(panel);
        DetachPaneEverywhere(view);
        auto* area = placement.tabWith.empty() ? nullptr : findAnchor(placement.tabWith);
        if (!area && placement.dock == UI::EPanelDock::Floating)
        {
            if (panel.GetDock() != UI::EPanelDock::Floating)
                panel.SetRect({});
            panel.SetDock(UI::EPanelDock::Floating);
            floating.push_back(placement);
            continue;
        }
        panel.SetDock(area ? UI::EPanelDock::Center : placement.dock);
        if (!area)
            area = FindDefaultDockArea(*m_workspace, panel.GetDock());
        if (!area && m_workspace->GetFirstArea() && panel.GetDock() != UI::EPanelDock::Center)
        {
            const auto side = panel.GetDock();
            const bool vertical = side == UI::EPanelDock::Top || side == UI::EPanelDock::Bottom;
            const auto& rect = m_workspace->GetRect();
            const float extent = vertical ? rect.height : rect.width;
            const float ratio = m_panels->GetDockLayout().GetSideRatio(side);
            area = m_workspace->InsertRootDock(view, DefaultDockZone(side), extent * ratio, "workspace/" + panel.GetIdentity());
            if (area)
            {
                panel.OnAddedAsTab();
                continue;
            }
        }
        if (!area)
            area = EnsureDefaultWorkspaceArea();
        if (area)
        {
            area->AddPane(view);
            (void)area->Select(area->GetPaneCount() - 1u);
        }
    }
}

void EditorViewHost::ReconcileWorkspace(const std::vector<PanelPlacement>& workspace,
                                        std::vector<PanelPlacement>& floating,
                                        const bool rebuildLayout)
{
    if (m_workspace == nullptr)
        return;

    std::unordered_set<std::string> desired;
    for (const auto& placement : workspace)
        if (placement.panel != nullptr)
            desired.insert(placement.panel->GetIdentity());

    // Panes that left the workspace are detached before the tree can be rebuilt. Their GUIView
    // stays alive in the host store until the panel closes or moves to a native window.
    std::vector<UI::DockArea*> areas;
    m_workspace->CollectAreas(areas);
    for (auto* area : areas)
    {
        if (area == nullptr)
            continue;
        for (std::size_t index = 0u; index < area->GetPaneCount();)
        {
            auto* pane = area->GetPane(index);
            if (pane != nullptr && desired.find(pane->GetIdentity()) != desired.end())
            {
                ++index;
                continue;
            }
            if (pane != nullptr)
                (void)area->DetachPane(*pane);
        }
    }

    const bool firstBuild = !m_mainWindowBuilt;
    if (rebuildLayout || firstBuild)
    {
        if (auto* maximized = m_mainWindow->GetMaximizedView())
            m_mainWindow->ToggleMaximize(*maximized);
        const auto savedLayout = DockTreeForWindow(m_panels->GetWorkspaceLayout());
        if (!savedLayout.empty())
        {
            const auto lookup = [this, &desired](std::string_view identity) -> UI::GUIView*
            {
                if (desired.find(std::string(identity)) == desired.end())
                    return nullptr;
                const auto found = m_paneViews.find(std::string(identity));
                return found != m_paneViews.end() ? found->second.get() : nullptr;
            };
            std::string error;
            if (!m_workspace->RestoreLayout(savedLayout, lookup, &error))
                NLS_LOG_WARNING("Could not restore editor workspace dock tree: " + error);
        }
        PruneEmptyWorkspaceAreas();
    }

    PlaceMissingPanes(workspace, floating);

    if (m_workspace->GetFirstArea() != nullptr)
    {
        std::vector<UI::DockArea*> currentAreas;
        m_workspace->CollectAreas(currentAreas);
        for (auto* area : currentAreas)
        {
            if (area == nullptr)
                continue;
            ApplyAreaMetrics(*area);
            area->SetTabStripVisible(true);
            AttachTabMenu(*area, m_mainWindow.get());
        }
    }
    PruneEmptyWorkspaceAreas();
}

void EditorViewHost::ReconcileFloatingWindows(const std::vector<PanelPlacement>& floating,
                                              const bool applySavedRects)
{
    struct DesiredWindow
    {
        std::string identity;
        std::vector<UI::Panel*> panels;
        NLS::Maths::Rect rect{};
        bool showTitleStrip = false;
    };
    std::vector<DesiredWindow> desired;
    std::unordered_map<std::string, std::size_t> desiredIndex;
    for (const auto& placement : floating)
    {
        if (placement.panel == nullptr)
            continue;
        auto* panel = placement.panel;
        const std::string group = panel->GetFloatingGroup();
        const std::string identity = group.empty() ? "float/" + panel->GetIdentity() : group;
        auto found = desiredIndex.find(identity);
        if (found == desiredIndex.end())
        {
            desiredIndex.emplace(identity, desired.size());
            DesiredWindow window;
            window.identity = identity;
            window.rect = panel->GetRect();
            desired.push_back(std::move(window));
            found = desiredIndex.find(identity);
        }
        auto& window = desired[found->second];
        window.panels.push_back(panel);
        window.showTitleStrip = window.showTitleStrip || panel->GetSpec().showTitleStrip;
        if (window.panels.size() == 1u)
            window.rect = panel->GetRect();
    }

    m_floatingDocks.erase(std::remove_if(m_floatingDocks.begin(), m_floatingDocks.end(), [&desiredIndex](const std::unique_ptr<UI::DockWindow>& window)
                                         { return window == nullptr || desiredIndex.find(window->GetIdentity()) == desiredIndex.end(); }),
                          m_floatingDocks.end());

    auto findWindow = [this](const std::string& identity) -> UI::DockWindow*
    {
        for (const auto& window : m_floatingDocks)
            if (window != nullptr && window->GetIdentity() == identity)
                return window.get();
        return nullptr;
    };

    for (const auto& wanted : desired)
    {
        UI::DockWindow* window = findWindow(wanted.identity);
        if (window == nullptr)
        {
            auto created = std::make_unique<UI::DockWindow>(wanted.identity, false);
            window = created.get();
            window->SetRoot(std::make_unique<UI::SplitView>());
            m_floatingDocks.push_back(std::move(created));
        }

        window->SetFloatingBorder(wanted.showTitleStrip);
        if (window->GetRoot() == nullptr)
            window->SetRoot(std::make_unique<UI::SplitView>());
        auto& root = static_cast<UI::SplitView&>(*window->GetRoot());
        if (applySavedRects)
        {
            const auto saved = DockTreeForWindow(m_panels->GetWorkspaceLayout(), wanted.identity);
            if (auto* maximized = window->GetMaximizedView())
                window->ToggleMaximize(*maximized);
            root.ClearChildren();
            if (!saved.empty())
            {
                std::unordered_set<std::string> remaining;
                for (const auto* panel : wanted.panels)
                    remaining.insert(panel->GetIdentity());
                const auto lookup = [this, &remaining](const std::string_view identity) -> UI::GUIView*
                {
                    const std::string key(identity);
                    return remaining.erase(key) ? m_paneViews.at(key).get() : nullptr;
                };
                std::string error;
                if (!root.RestoreLayout(saved, lookup, &error))
                    NLS_LOG_WARNING("Could not restore floating dock " + wanted.identity + ": " + error);
            }
        }
        window->SetDPI(m_dpi);
        window->SetCursorChangedCallback(m_cursorChanged);
        window->SetTabHeight(GetEditorMetrics().tabHeight);
        window->SetTabFontSize(static_cast<uint16_t>(GetEditorMetrics().tabFontSize));
        window->SetWindowControlHandler([this, window](UI::DockWindowControl control)
                                        {
            if (m_floatingWindowControl == nullptr)
                return;
            UI::DockArea::WindowControl areaControl = UI::DockArea::WindowControl::Close;
            switch (control)
            {
            case UI::DockWindowControl::Minimize: areaControl = UI::DockArea::WindowControl::Minimize; break;
            case UI::DockWindowControl::Maximize: areaControl = UI::DockArea::WindowControl::Maximize; break;
            case UI::DockWindowControl::Close: areaControl = UI::DockArea::WindowControl::Close; break;
            }
            m_floatingWindowControl(*window, areaControl); });
        if (wanted.rect.width > 0.0f && wanted.rect.height > 0.0f && (applySavedRects || window->GetRect().width <= 0.0f || window->GetRect().height <= 0.0f))
        {
            const auto& saved = wanted.rect;
            window->SetRect({saved.x, saved.y, (std::max)(1.0f, saved.width), (std::max)(1.0f, saved.height)});
        }
        else if (window->GetRect().width <= 0.0f || window->GetRect().height <= 0.0f)
        {
            window->SetRect(DefaultFloatingRect(wanted.panels.front()->GetSpec(), m_surface));
        }

        std::vector<UI::DockArea*> areas;
        window->CollectAreas(areas);
        for (auto* area : areas)
        {
            if (area == nullptr)
                continue;
            for (std::size_t index = 0u; index < area->GetPaneCount();)
            {
                auto* pane = area->GetPane(index);
                const bool keep = pane != nullptr && std::any_of(wanted.panels.begin(), wanted.panels.end(), [pane](UI::Panel* panel)
                                                                 { return panel != nullptr && panel->GetIdentity() == pane->GetIdentity(); });
                if (keep)
                {
                    ++index;
                    continue;
                }
                if (pane != nullptr)
                    (void)area->DetachPane(*pane);
            }
        }

        for (auto* area : areas)
            if (area->GetPaneCount() == 0u && area->GetParent())
                (void)area->GetParent()->RemoveChild(*area);
        root.PruneEmpty();

        for (auto* panel : wanted.panels)
        {
            if (panel == nullptr)
                continue;
            auto& view = EnsurePaneView(*panel);
            auto* area = window->FindAreaContaining(view);
            if (area == nullptr)
            {
                area = window->GetFirstArea();
                if (area == nullptr)
                {
                    auto created = std::make_unique<UI::DockArea>(wanted.identity + "/root");
                    ApplyAreaMetrics(*created);
                    created->SetTabStripVisible(wanted.showTitleStrip);
                    area = static_cast<UI::DockArea*>(&root.AddChild(std::move(created)));
                    AttachTabMenu(*area, window);
                }
                DetachPaneEverywhere(view);
                area->AddPane(view);
                (void)area->Select(area->GetPaneCount() - 1u);
            }
        }

        areas.clear();
        window->CollectAreas(areas);
        for (auto* area : areas)
        {
            if (area == nullptr)
                continue;
            area->SetTabStripVisible(wanted.showTitleStrip);
            ApplyAreaMetrics(*area);
            AttachTabMenu(*area, window);
        }

        UpdateFloatingPanelRects(*window);
    }
}

void EditorViewHost::UpdateFloatingPanelRects(UI::DockWindow& window)
{
    const auto windowRect = window.GetRect();
    std::vector<UI::DockArea*> areas;
    window.CollectAreas(areas);
    for (auto* area : areas)
    {
        if (area == nullptr)
            continue;
        for (std::size_t index = 0u; index < area->GetPaneCount(); ++index)
        {
            if (auto* pane = dynamic_cast<UI::PanelView*>(area->GetPane(index)))
                pane->GetSourcePanel().SetRect(windowRect);
        }
    }
}

void EditorViewHost::Sync(PanelsManager& panels, const Maths::Vector2 surface,
                          const uint64_t frameId, const std::function<void(UI::UICursor)>& cursorChanged)
{
    (void)frameId;
    m_surface = surface;
    m_cursorChanged = cursorChanged;
    m_panels = &panels;
    panels.SetSurfaceSize(surface);

    // Reflow replaces the active splitter state and invalidates the pointer's initial offset.
    if (IsTabDragActive() || IsSplitterDragging())
        return;

    if (m_dragSession.active)
        EndDragSession(false);
    EnsureMainWindow();
    m_mainWindow->SetDPI(m_dpi);
    m_mainWindow->SetTabHeight(GetEditorMetrics().tabHeight);
    m_mainWindow->SetTabFontSize(static_cast<uint16_t>(GetEditorMetrics().tabFontSize));
    m_mainWindow->SetCursorChangedCallback(m_cursorChanged);

    const bool layoutChanged = panels.GetWorkspaceLayoutRevision() != m_appliedWorkspaceLayoutRevision;
    const bool rebuildWorkspace = layoutChanged || !m_mainWindowBuilt;
    std::vector<PanelPlacement> workspace;
    std::vector<PanelPlacement> top;
    std::vector<PanelPlacement> bottom;
    std::vector<PanelPlacement> floating;
    std::unordered_set<std::string> keep;
    for (const auto& panel : panels.GetRegistry().GetPanels())
    {
        if (!panel || !panel->IsOpened())
            continue;
        if (m_excludedPanel && m_excludedPanel(*panel))
            continue;
        if (!m_floatingWindowPresenter && m_nativeWindowPanel && m_nativeWindowPanel(*panel))
            continue;
        keep.insert(panel->GetIdentity());

        PanelPlacement placement;
        placement.panel = panel.get();
        placement.dock = panel->GetDock();
        if (!panels.IsDockspace())
        {
            floating.push_back(placement);
            continue;
        }
        const auto& spec = panel->GetSpec();
        if (spec.fixedHeight > 0.0f && (spec.dock == UI::EPanelDock::Top || spec.dock == UI::EPanelDock::Bottom))
        {
            (spec.dock == UI::EPanelDock::Top ? top : bottom).push_back(placement);
            continue;
        }
        const bool opening = !m_paneViews.contains(panel->GetIdentity()) && spec.persistLayout && spec.showTitleStrip;
        const auto& rect = panel->GetRect();
        const bool restoreFloating = rebuildWorkspace && spec.dock == UI::EPanelDock::Floating
                                     && (!panel->GetFloatingGroup().empty() || (rect.width > 0.0f && rect.height > 0.0f));
        if (opening && !restoreFloating)
        {
            placement.tabWith = spec.dockWith;
            if (const auto preference = GetPanelDockPreference(*panel))
            {
                placement.dock = preference->dock;
                placement.tabWith = preference->tabWith;
            }
            else if (!rebuildWorkspace && panel->GetFloatingGroup().empty())
                placement.dock = panel->GetDefaultDock();
        }
        if (spec.dock == UI::EPanelDock::Floating && placement.dock == UI::EPanelDock::Floating && placement.tabWith.empty())
        {
            floating.push_back(placement);
            continue;
        }
        workspace.push_back(placement);
    }

    for (const auto& placement : workspace)
        if (placement.panel != nullptr)
            (void)EnsurePaneView(*placement.panel);
    for (const auto& placement : top)
        if (placement.panel != nullptr)
            (void)EnsurePaneView(*placement.panel);
    for (const auto& placement : bottom)
        if (placement.panel != nullptr)
            (void)EnsurePaneView(*placement.panel);
    for (const auto& placement : floating)
        if (placement.panel != nullptr)
            (void)EnsurePaneView(*placement.panel);

    ErasePaneViewsNotIn(keep);
    panels.ReleaseClosedTabs();

    m_floatingDocks.erase(std::remove_if(m_floatingDocks.begin(), m_floatingDocks.end(), [](const std::unique_ptr<UI::DockWindow>& window)
                                         { return window == nullptr; }),
                          m_floatingDocks.end());
    std::vector<std::string> previousFloatingIdentities;
    for (const auto& window : m_floatingDocks)
        if (window != nullptr)
            previousFloatingIdentities.push_back(window->GetIdentity());
    ReconcileFixedAreas(top, bottom);
    if (rebuildWorkspace)
        m_mainWindow->SetRect({0.0f, 0.0f, surface.x, surface.y});
    ReconcileWorkspace(workspace, floating, rebuildWorkspace);
    ReconcileFloatingWindows(floating, rebuildWorkspace);

    if (m_floatingWindowPresenter)
    {
        for (const auto& previous : previousFloatingIdentities)
        {
            const bool stillPresent = std::any_of(m_floatingDocks.begin(), m_floatingDocks.end(), [&previous](const std::unique_ptr<UI::DockWindow>& window)
                                                  { return window != nullptr && window->GetIdentity() == previous; });
            if (!stillPresent && m_floatingWindowCloser)
                m_floatingWindowCloser(previous);
        }
        for (const auto& window : m_floatingDocks)
        {
            if (window == nullptr)
                continue;
            std::string title;
            std::vector<UI::DockArea*> areas;
            window->CollectAreas(areas);
            for (auto* area : areas)
            {
                if (area == nullptr || area->GetSelected() == nullptr)
                    continue;
                title = area->GetSelected()->GetTitle();
                if (area->GetSelected()->HasUnsavedChanges())
                    title += " *";
                break;
            }
            m_floatingWindowPresenter(*window, title);
        }
    }

    m_mainWindow->SetRect({0.0f, 0.0f, surface.x, surface.y});
    if (m_workspace != nullptr)
        m_mainWindow->SetMaximizeArea(m_workspace->GetRect());
    if (auto* maximized = m_mainWindow->GetMaximizedArea())
        UpdateTabExtraButtons(*maximized);
    UpdateMainPanelRects();

    if (m_nativeDockAreasEnabled && m_mainWindow != nullptr)
    {
        std::unordered_set<UI::DockArea*> nativeAreas;
        if (m_workspace != nullptr)
        {
            std::vector<UI::DockArea*> workspaceAreas;
            m_workspace->CollectAreas(workspaceAreas);
            nativeAreas.insert(workspaceAreas.begin(), workspaceAreas.end());
        }
        std::vector<UI::DockArea*> areas;
        m_mainWindow->CollectAreas(areas);
        for (auto* area : areas)
            if (area != nullptr)
                area->SetNativeSurface(nativeAreas.find(area) != nativeAreas.end());
    }

    auto captured = m_workspace->CaptureLayout();
    for (const auto& window : m_floatingDocks)
    {
        const auto* root = static_cast<const UI::SplitView*>(window->GetRoot());
        if (!root || root->GetPaneCount() == 0u)
            continue;
        if (captured.empty())
            captured = "L\t0\n";
        captured += "W\t" + window->GetIdentity() + "\n";
        captured += root->CaptureLayout();
    }
    if (!captured.empty() && captured != panels.GetWorkspaceLayout())
        panels.SetWorkspaceLayout(std::move(captured));
    m_appliedWorkspaceLayoutRevision = panels.GetWorkspaceLayoutRevision();
    m_mainWindowBuilt = true;
}

bool EditorViewHost::BuildFrame(UI::UIDrawSnapshot& snapshot, const uint64_t frameId)
{
    snapshot.ResetGeometry();
    snapshot.viewportWidth = static_cast<uint32_t>(m_surface.x);
    snapshot.viewportHeight = static_cast<uint32_t>(m_surface.y);
    snapshot.dpiScale = 1.0f;
    snapshot.frameId = frameId;

    bool painted = false;
    if (m_nativeDockAreasEnabled && m_workspace != nullptr)
    {
        // The child surfaces normally cover this rectangle. When they are hidden for a parent-rendered
        // menu or a maximized pane, the workspace still needs its editor background rather than a hole.
        const auto& rect = m_workspace->GetRect();
        snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height, {0.145f, 0.15f, 0.17f, 1.0f}, UI::UIClipIndexNone, 0u, 0u);
        painted = true;
    }
    if (m_mainWindow != nullptr)
        painted = m_mainWindow->BuildFrame(snapshot, frameId) || painted;
    if (!m_floatingWindowPresenter)
    {
        for (const auto& window : m_floatingDocks)
            if (window != nullptr)
                painted = window->BuildFrame(snapshot, frameId) || painted;
    }
    return painted;
}

void EditorViewHost::FlushHostRequests()
{
    auto flushWindow = [this](UI::DockWindow& window)
    {
        std::vector<UI::DockArea*> areas;
        window.CollectAreas(areas);
        for (auto* area : areas)
        {
            if (area == nullptr)
                continue;
            UI::DockArea::ExternalDropRequest request;
            if (area->ConsumeExternalDrop(request))
            {
                (void)HandleExternalDrop(*area, request);
                return true;
            }
            UI::GUIView* closing = nullptr;
            if (area->ConsumeCloseRequest(closing))
            {
                if (auto* panelView = dynamic_cast<UI::PanelView*>(closing))
                {
                    auto& panel = panelView->GetSourcePanel();
                    if (panel.CanClose())
                    {
                        const bool restoreFocus = panel.IsFocused();
                        const auto identity = panel.GetIdentity();
                        ClosePane(identity);
                        if (restoreFocus && m_panels->GetRegistry().GetFocused() == nullptr)
                        {
                            if (auto* selected = dynamic_cast<UI::PanelView*>(area->GetSelected()))
                                selected->GetSourcePanel().Focus();
                        }
                    }
                }
                return true;
            }
            (void)area->ConsumeMaximizeChange();
        }
        (void)window.ConsumeMaximizeChange();
        return false;
    };

    if (m_mainWindow != nullptr && flushWindow(*m_mainWindow))
        return;
    for (const auto& window : m_floatingDocks)
        if (window != nullptr && flushWindow(*window))
            return;
}

UI::DockWindow* EditorViewHost::FindDragWindow() const
{
    const auto active = [](const auto& window)
    {
        return window && (window->IsSplitterDragging() || window->IsTabDragActive());
    };
    if (active(m_mainWindow))
        return m_mainWindow.get();
    const auto found = std::find_if(m_floatingDocks.begin(), m_floatingDocks.end(), active);
    return found != m_floatingDocks.end() ? found->get() : nullptr;
}

UI::DockWindow* EditorViewHost::FindPointerInteractionWindow(const uint32_t pointerId) const
{
    if (m_mainWindow && m_mainWindow->FindPointerInteractionArea(pointerId))
        return m_mainWindow.get();
    if (!m_floatingWindowPresenter)
        for (const auto& candidate : m_floatingDocks)
            if (candidate && candidate->FindPointerInteractionArea(pointerId))
                return candidate.get();
    return nullptr;
}

bool EditorViewHost::HasActivePointerInteraction(const uint32_t pointerId) const
{
    return FindDragWindow() != nullptr || FindPointerInteractionWindow(pointerId) != nullptr;
}

bool EditorViewHost::Dispatch(const UI::UIInputEvent& input)
{
    if (input.type == UI::UIEventType::KeyDown && input.keyCode == 27u && IsTabDragActive())
    {
        CancelTabDrag();
        // The dock consumed this key itself, so no control owns it. Leaving the previous key's
        // answer here would make the next query describe an event that already finished.
        m_lastKeyConsumed = false;
        return true;
    }
    const bool continuation = input.type == UI::UIEventType::PointerUp || input.type == UI::UIEventType::PointerMove || input.type == UI::UIEventType::PointerCancel;
    const bool focusRequest = input.type == UI::UIEventType::PointerDown || input.type == UI::UIEventType::ContextMenu;
    const bool pointer = continuation || focusRequest || input.type == UI::UIEventType::Scroll;

    // Reset before every routing branch: a path that cannot report consumption (a floating window
    // that dispatches to its own panel) must not leave the previous key's answer behind.
    if (!pointer)
        m_lastKeyConsumed = false;

    if (!pointer)
    {
        if (m_panels != nullptr)
        {
            if (auto* focused = m_panels->GetRegistry().GetFocused())
            {
                const bool delivered = focused->DispatchAt(input);
                m_lastKeyConsumed = focused->WasLastKeyConsumed();
                return delivered;
            }
        }
        std::vector<UI::DockWindow*> windows;
        windows.push_back(m_mainWindow.get());
        if (!m_floatingWindowPresenter)
            for (const auto& window : m_floatingDocks)
                windows.push_back(window.get());
        for (auto* window : windows)
        {
            if (window == nullptr)
                continue;
            std::vector<UI::DockArea*> areas;
            window->CollectAreas(areas);
            for (auto* area : areas)
            {
                if (area == nullptr)
                    continue;
                for (std::size_t index = 0u; index < area->GetPaneCount(); ++index)
                    if (auto* pane = dynamic_cast<UI::PanelView*>(area->GetPane(index)))
                    {
                        const bool delivered = pane->GetSourcePanel().DispatchAt(input);
                        m_lastKeyConsumed = pane->GetSourcePanel().WasLastKeyConsumed();
                        return delivered;
                    }
            }
        }
        return false;
    }

    if (auto* source = FindDragWindow())
        return DispatchWindowInput(*source, input);

    if (continuation)
    {
        if (auto* window = FindPointerInteractionWindow(input.pointerId))
        {
            const bool handled = window->Dispatch(input);
            FlushHostRequests();
            return handled;
        }
    }

    auto dispatchWindow = [this, &input](UI::DockWindow& window) -> bool
    {
        const auto& rect = window.GetRect();
        if (input.position.x < rect.x || input.position.x > rect.x + rect.width || input.position.y < rect.y || input.position.y > rect.y + rect.height)
            return false;
        return DispatchAndFocusPanel(window, input, m_panels);
    };

    if (!m_floatingWindowPresenter)
    {
        for (auto it = m_floatingDocks.rbegin(); it != m_floatingDocks.rend(); ++it)
        {
            if (*it == nullptr)
                continue;
            if (dispatchWindow(**it))
            {
                FlushHostRequests();
                return true;
            }
        }
    }
    if (m_mainWindow != nullptr && dispatchWindow(*m_mainWindow))
    {
        FlushHostRequests();
        return true;
    }
    FlushHostRequests();
    return false;
}

bool EditorViewHost::DispatchNativeDockArea(UI::DockArea& area, const UI::UIInputEvent& input)
{
    // A sibling HWND may already have updated the registry while this pane still has
    // text queued before its focus loss. Its local focus is valid until that event.
    if (input.device == UI::UIInputDevice::Text || input.device == UI::UIInputDevice::Ime)
    {
        m_lastKeyConsumed = false;
        auto* selected = area.GetSelected();
        return selected && selected->Dispatch(input);
    }
    const bool continuation = input.type == UI::UIEventType::PointerUp || input.type == UI::UIEventType::PointerMove || input.type == UI::UIEventType::PointerCancel;
    const bool focusRequest = input.type == UI::UIEventType::PointerDown || input.type == UI::UIEventType::ContextMenu;
    const bool pointer = continuation || focusRequest || input.type == UI::UIEventType::Scroll;
    if (!pointer)
        return Dispatch(input);

    if (auto* source = FindDragWindow())
        return DispatchWindowInput(*source, input);
    if (continuation && m_mainWindow && m_mainWindow->FindPointerInteractionArea(input.pointerId))
        return Dispatch(input);

    // Native leaves cover the splitter hit band. The split tree handles the band
    // and skips native leaves, so their content still receives just one event.
    const bool hitTestSplitter = input.type == UI::UIEventType::PointerDown || input.type == UI::UIEventType::PointerMove;
    const bool allowSplitter = hitTestSplitter && area.IsNativeSurface() && !area.IsTabMenuOpen() && !UI::UIModalState::IsModal();
    if (allowSplitter && m_mainWindow != nullptr && m_mainWindow->Dispatch(input))
    {
        FlushHostRequests();
        return true;
    }

    const bool handled = DispatchAndFocusPanel(area, input, m_panels);
    FlushHostRequests();
    return handled;
}

void EditorViewHost::FocusNativeDockArea(UI::DockArea& area)
{
    if (m_panels == nullptr)
        return;
    if (auto* selected = dynamic_cast<UI::PanelView*>(area.GetSelected()))
        m_panels->GetRegistry().SetFocused(selected->GetSourcePanel().GetIdentity());
}

void EditorViewHost::UpdatePointerHover(const Maths::Vector2 position, const bool updateCursor)
{
    if (!m_panels)
        return;
    auto* hovered = FindWindowAt(position, false);
    auto* selected = hovered ? dynamic_cast<UI::PanelView*>(hovered->GetSelectedAt(position)) : nullptr;
    for (const auto& panel : m_panels->GetRegistry().GetPanels())
        panel->SetHovered(selected && panel.get() == &selected->GetSourcePanel());

    // Scene input needs the hovered pane before queued moves have been dispatched.
    if (!updateCursor)
        return;

    auto* owner = FindDragWindow();
    if (!owner)
        owner = hovered;

    // A fast jump may leave a window without a final pointer event. Release it before the new owner claims the cursor.
    if (m_mainWindow && m_mainWindow.get() != owner)
        m_mainWindow->UpdateSplitterCursorHover(position, false);
    for (const auto& window : m_floatingDocks)
        if (window && window.get() != owner)
            window->UpdateSplitterCursorHover(position, false);
    const bool splitterCursor = owner && owner->UpdateSplitterCursorHover(position);

    if (!m_cursorChanged || splitterCursor || (owner && owner->IsTabDragActive()) || UI::UIModalState::IsModal())
    {
        m_panelCursorActive = false;
        return;
    }

    // Unfocused native panes can receive WM_SETCURSOR without a routed pointer move.
    Maths::Vector2 local{};
    auto* panel = FindPanelContentAt(position, local);
    // A panel that owns the pointer keeps the pointer's shape even while the pointer is outside it:
    // a scrub that reverts to an arrow past the panel's edge reads as the drag having ended.
    if (panel == nullptr)
    {
        for (const auto& candidate : m_panels->GetRegistry().GetPanels())
        {
            if (candidate != nullptr && candidate->HasPointerCapture())
            {
                panel = candidate.get();
                local = position;
                break;
            }
        }
    }
    const auto cursor = panel ? panel->GetCursorAt(local) : UI::UICursor::Default;
    if (cursor != UI::UICursor::Default || m_panelCursorActive)
        m_cursorChanged(cursor);
    m_panelCursorActive = cursor != UI::UICursor::Default;
}

bool EditorViewHost::IsTabDragActive() const
{
    auto check = [](const std::unique_ptr<UI::DockWindow>& window)
    {
        return window != nullptr && window->IsTabDragActive();
    };
    if (check(m_mainWindow))
        return true;
    return std::any_of(m_floatingDocks.begin(), m_floatingDocks.end(), check);
}

bool EditorViewHost::IsDraggingTab() const
{
    auto check = [](const std::unique_ptr<UI::DockWindow>& window)
    {
        return window != nullptr && window->IsDraggingTab();
    };
    if (check(m_mainWindow))
        return true;
    return std::any_of(m_floatingDocks.begin(), m_floatingDocks.end(), check);
}

bool EditorViewHost::IsSplitterDragging() const
{
    auto check = [](const std::unique_ptr<UI::DockWindow>& window)
    {
        return window != nullptr && window->IsSplitterDragging();
    };
    if (check(m_mainWindow))
        return true;
    return std::any_of(m_floatingDocks.begin(), m_floatingDocks.end(), check);
}

void EditorViewHost::CancelTabDrag()
{
    if (m_mainWindow != nullptr)
        m_mainWindow->CancelTabDrag();
    for (const auto& window : m_floatingDocks)
        if (window != nullptr)
            window->CancelTabDrag();
    EndDragSession(false);
}

UI::Panel* EditorViewHost::GetDraggedPanel() const
{
    auto find = [](const std::unique_ptr<UI::DockWindow>& window) -> UI::Panel*
    {
        if (window == nullptr)
            return nullptr;
        std::vector<UI::DockArea*> areas;
        window->CollectAreas(areas);
        for (auto* area : areas)
        {
            if (area == nullptr || !area->IsTabDragActive())
                continue;
            if (auto* view = dynamic_cast<UI::PanelView*>(area->GetDragView()))
                return &view->GetSourcePanel();
        }
        return nullptr;
    };
    if (auto* panel = find(m_mainWindow))
        return panel;
    for (const auto& window : m_floatingDocks)
        if (auto* panel = find(window))
            return panel;
    return nullptr;
}

bool EditorViewHost::GetDragWindowState(NLS::Maths::Vector2& dragPoint, bool& hasTarget,
                                        NLS::Maths::Rect& targetRect, bool& tabSlot, NLS::Maths::Vector2& paneSize) const
{
    auto find = [&](const std::unique_ptr<UI::DockWindow>& window) -> bool
    {
        if (window == nullptr)
            return false;
        std::vector<UI::DockArea*> areas;
        window->CollectAreas(areas);
        for (auto* area : areas)
        {
            if (area == nullptr || !area->IsTabDragActive() || area->GetDragView() == nullptr)
                continue;
            dragPoint = area->GetDragPoint();
            hasTarget = area->GetDragFeedbackRect(targetRect);
            tabSlot = hasTarget && area->IsDragFeedbackTab();
            const auto viewRect = area->GetRect();
            paneSize = {viewRect.width, viewRect.height};
            return true;
        }
        return false;
    };
    bool found = false;
    if (find(m_mainWindow))
        found = true;
    if (!found)
        for (const auto& window : m_floatingDocks)
            if (find(window))
            {
                found = true;
                break;
            }
    if (!found)
        return false;
    if (m_dragSession.active)
    {
        dragPoint = m_dragSession.point;
        if (m_dragSession.targetWindow != nullptr && (m_dragSession.targetArea != nullptr || m_dragSession.rootWindow))
        {
            hasTarget = m_dragSession.targetRect.width > 0.0f && m_dragSession.targetRect.height > 0.0f;
            targetRect = m_dragSession.targetRect;
            tabSlot = hasTarget && m_dragSession.tabSlot;
        }
    }
    return true;
}

std::string EditorViewHost::GetDraggedPaneTitle() const
{
    if (auto* panel = GetDraggedPanel())
        return panel->GetName();
    return {};
}

UI::Panel* EditorViewHost::FindPanelContentAt(const Maths::Vector2 point, Maths::Vector2& local) const
{
    auto* window = FindWindowAt(point, false);
    auto* view = window ? dynamic_cast<UI::PanelView*>(window->GetSelectedAt(point)) : nullptr;
    if (!view || !view->GetSourcePanel().IsOpened())
        return nullptr;
    const auto& rect = view->GetRect();
    if (point.x < rect.x || point.x >= rect.x + rect.width || point.y < rect.y || point.y >= rect.y + rect.height)
        return nullptr;
    local = {point.x - rect.x, point.y - rect.y};
    return &view->GetSourcePanel();
}

UI::DockArea* EditorViewHost::FindDockContaining(const std::string& paneTitle) const
{
    auto find = [&paneTitle](const std::unique_ptr<UI::DockWindow>& window) -> UI::DockArea*
    {
        if (window == nullptr)
            return nullptr;
        std::vector<UI::DockArea*> areas;
        window->CollectAreas(areas);
        for (auto* area : areas)
        {
            if (area == nullptr)
                continue;
            for (std::size_t index = 0u; index < area->GetPaneCount(); ++index)
            {
                const auto* pane = area->GetPane(index);
                if (pane != nullptr && pane->GetTitle() == paneTitle)
                    return area;
            }
        }
        return nullptr;
    };
    if (auto* area = find(m_mainWindow))
        return area;
    for (const auto& window : m_floatingDocks)
        if (auto* area = find(window))
            return area;
    return nullptr;
}

void EditorViewHost::UpdateMainPanelRects()
{
    if (m_mainWindow == nullptr)
        return;
    std::vector<UI::DockArea*> areas;
    m_mainWindow->CollectAreas(areas);
    for (auto* area : areas)
    {
        if (area == nullptr)
            continue;
        for (std::size_t index = 0u; index < area->GetPaneCount(); ++index)
        {
            auto* pane = dynamic_cast<UI::PanelView*>(area->GetPane(index));
            if (pane != nullptr)
                pane->GetSourcePanel().SetRect(pane->GetRect());
        }
    }
}

bool EditorViewHost::BeginDragSession()
{
    if (m_dragSession.active)
        return true;
    auto scan = [this](UI::DockWindow& window) -> bool
    {
        std::vector<UI::DockArea*> areas;
        window.CollectAreas(areas);
        for (auto* area : areas)
        {
            if (area == nullptr || !area->IsTabDragActive() || area->GetDragView() == nullptr)
                continue;
            m_dragSession = {};
            m_dragSession.active = true;
            m_dragSession.sourceArea = area;
            m_dragSession.sourceWindow = &window;
            m_dragSession.view = area->GetDragView();
            area->SetSuppressDragGhost(static_cast<bool>(m_floatingWindowPresenter));
            return true;
        }
        return false;
    };
    if (m_mainWindow != nullptr && scan(*m_mainWindow))
        return true;
    for (const auto& window : m_floatingDocks)
        if (window != nullptr && scan(*window))
            return true;
    return false;
}

bool EditorViewHost::UpdateDragSession(const UI::UIInputEvent& input)
{
    if (!BeginDragSession())
        return false;
    if (m_dragSession.view == nullptr || m_dragSession.sourceArea == nullptr)
    {
        EndDragSession(false);
        return false;
    }
    m_dragSession.point = input.position;
    m_dragSession.dragging = m_dragSession.sourceArea->IsDraggingTab();
    if (m_dragSession.dragging)
        ComputeDragTarget(input.position);
    return true;
}

UI::DockWindow* EditorViewHost::FindWindowAt(const Maths::Vector2 point, const bool includeDockEdges) const
{
    const auto accepts = [this, point, includeDockEdges](const UI::DockWindow& window)
    {
        if (includeDockEdges && window.IsMaximized())
            return false;
        // A floating window which will disappear with its last tab cannot be its own target.
        if (includeDockEdges && !window.IsMainWindow() && &window == m_dragSession.sourceWindow && window.GetPaneCount() == 1u)
            return false;
        const auto& rect = window.GetRect();
        if (point.x >= rect.x && point.x < rect.x + rect.width && point.y >= rect.y && point.y < rect.y + rect.height)
            return true;
        if (!includeDockEdges || (&window == m_dragSession.sourceWindow && window.GetPaneCount() == 1u))
            return false;
        const auto* root = DragRootForWindow(window);
        Maths::Rect preview{};
        return root && root->HitTestRootDropZone(point, preview) != UI::DockDropZone::None;
    };
    if (m_floatingWindowPicker)
    {
        if (auto* window = m_floatingWindowPicker(accepts))
            return window;
    }
    else
    {
        for (auto it = m_floatingDocks.rbegin(); it != m_floatingDocks.rend(); ++it)
            if (*it && accepts(**it))
                return it->get();
    }
    return m_mainWindow && accepts(*m_mainWindow) ? m_mainWindow.get() : nullptr;
}

UI::DockWindow* EditorViewHost::FindWindowForArea(const UI::DockArea& area) const
{
    auto contains = [&area](const UI::DockWindow& window)
    {
        std::vector<UI::DockArea*> areas;
        window.CollectAreas(areas);
        return std::find(areas.begin(), areas.end(), &area) != areas.end();
    };
    if (m_mainWindow != nullptr && contains(*m_mainWindow))
        return m_mainWindow.get();
    for (const auto& window : m_floatingDocks)
        if (window != nullptr && contains(*window))
            return window.get();
    return nullptr;
}

UI::SplitView* EditorViewHost::DragRootForWindow(const UI::DockWindow& window) const
{
    if (window.IsMainWindow())
        return m_workspace;
    return dynamic_cast<UI::SplitView*>(window.GetRoot());
}

bool EditorViewHost::IsWorkspaceArea(const UI::DockArea& area) const
{
    if (m_workspace == nullptr)
        return false;
    std::vector<UI::DockArea*> areas;
    m_workspace->CollectAreas(areas);
    return std::find(areas.begin(), areas.end(), &area) != areas.end();
}

bool EditorViewHost::IsTopRightArea(const UI::DockArea& area) const
{
    auto* window = area.GetWindow();
    if (window == nullptr || window->GetRoot() == nullptr)
        return false;
    // The root rect is the window's content area (inside its borders); the area is top-right when
    // it touches that rect's top and right edges.
    const auto& rootRect = window->GetRoot()->GetRect();
    const auto& areaRect = area.GetRect();
    const bool top = areaRect.y <= rootRect.y + 0.5f;
    const bool right = areaRect.x + areaRect.width >= rootRect.x + rootRect.width - 0.5f;
    return top && right;
}

void EditorViewHost::ClearDragPreview()
{
    auto clearWindow = [](UI::DockWindow& window)
    {
        std::vector<UI::DockArea*> areas;
        window.CollectAreas(areas);
        for (auto* area : areas)
            if (area != nullptr && area->HasExternalDropPreview())
                area->ClearExternalDropPreview();
    };
    if (m_mainWindow != nullptr)
        clearWindow(*m_mainWindow);
    for (const auto& window : m_floatingDocks)
        if (window != nullptr)
            clearWindow(*window);
    m_dragPreviewArea = nullptr;
}

void EditorViewHost::EndDragSession(const bool cancelSource)
{
    if (cancelSource && m_dragSession.sourceArea != nullptr)
        m_dragSession.sourceArea->CancelTabDrag();
    ClearDragPreview();
    m_dragSession = {};
}

void EditorViewHost::ComputeDragTarget(const Maths::Vector2 point)
{
    auto& session = m_dragSession;
    session.targetWindow = nullptr;
    session.targetArea = nullptr;
    session.targetRoot = nullptr;
    session.zone = UI::DockDropZone::None;
    session.rootWindow = false;
    session.tabSlot = false;
    session.tabInsertIndex = static_cast<std::size_t>(-1);
    session.targetRect = {};
    session.point = point;
    if (!session.active || session.sourceArea == nullptr)
        return;

    auto* window = FindWindowAt(point, true);
    if (window != session.sourceWindow)
        session.sourceArea->ClearTransientDragPreview();
    if (window == nullptr)
        return;
    session.targetWindow = window;

    // s_IgnoreDockingForView: when the dragged tab is the only pane of the window it came
    // from, that window cannot dock it back. Releasing there floats the pane instead of splitting
    // the leaf that is about to be destroyed.
    if (session.sourceArea->GetPaneCount() == 1u && window->GetFirstArea() == session.sourceArea && window->GetPaneCount() == 1u)
        return;

    // The window's root split view is asked before any child: a pointer near the outer border
    // splits the whole content area, not just the leaf under the pointer.
    if (auto* root = DragRootForWindow(*window))
    {
        NLS::Maths::Rect rootPreview{};
        const auto rootZone = root->HitTestRootDropZone(point, rootPreview);
        if (rootZone != UI::DockDropZone::None && rootPreview.width > 0.0f && rootPreview.height > 0.0f)
        {
            session.sourceArea->ClearTransientDragPreview();
            session.targetRoot = root;
            session.rootWindow = true;
            session.zone = rootZone;
            session.targetRect = rootPreview;
            auto* painter = window->FindAreaAt(point);
            if (painter == nullptr)
                painter = window->GetFirstArea();
            if (painter != nullptr)
            {
                painter->ShowExternalDropPreview(rootZone, rootPreview, false, static_cast<std::size_t>(-1), 0.0f);
                m_dragPreviewArea = painter;
            }
            return;
        }
    }

    auto* area = window->FindAreaAt(point);
    if (area == nullptr || area == session.sourceArea)
        return;
    if (window == m_mainWindow.get() && !IsWorkspaceArea(*area))
        return;

    if (area->IsTabStripVisible())
    {
        std::size_t insertIndex = static_cast<std::size_t>(-1);
        NLS::Maths::Rect slot{};
        if (area->GetTabInsertionAt(point, insertIndex, slot))
        {
            const float dragWidth = session.sourceArea->GetDragTabWidth();
            session.targetArea = area;
            session.tabSlot = true;
            session.tabInsertIndex = insertIndex;
            session.targetRect = {point.x - dragWidth * 0.25f, slot.y, dragWidth, slot.height};
            area->ShowExternalDropPreview(UI::DockDropZone::None, slot, true, insertIndex, dragWidth);
            m_dragPreviewArea = area;
            return;
        }
    }

    const auto zone = area->HitTestPaneDropZone(point);
    session.targetArea = area;
    if (zone != UI::DockDropZone::None)
    {
        session.zone = zone;
        session.targetRect = area->GetPaneDropPreviewRect(zone);
        area->ShowExternalDropPreview(zone, session.targetRect, false, static_cast<std::size_t>(-1), 0.0f);
        m_dragPreviewArea = area;
        return;
    }

    // The centre of a pane is the Window drop: releasing there floats the pane.
    session.zone = UI::DockDropZone::Center;
}

void EditorViewHost::PruneSourceArea(UI::DockArea& area)
{
    if (area.GetPaneCount() != 0u)
        return;
    if (auto* window = FindWindowForArea(area))
    {
        window->PruneArea(area);
        return;
    }
    if (auto* parent = area.GetParent())
        (void)parent->RemoveChild(area);
}

void EditorViewHost::SetPanelDockForZone(UI::Panel& panel, const UI::DockDropZone zone)
{
    panel.SetFloatingGroup({});
    switch (zone)
    {
        case UI::DockDropZone::Left:
            panel.SetDock(UI::EPanelDock::Left);
            break;
        case UI::DockDropZone::Right:
            panel.SetDock(UI::EPanelDock::Right);
            break;
        case UI::DockDropZone::Top:
            panel.SetDock(UI::EPanelDock::Top);
            break;
        case UI::DockDropZone::Bottom:
            panel.SetDock(UI::EPanelDock::Bottom);
            break;
        default:
            panel.SetDock(UI::EPanelDock::Center);
            break;
    }
}

void EditorViewHost::FloatDraggedPane(UI::GUIView& view, const Maths::Vector2 point)
{
    auto* panelView = dynamic_cast<UI::PanelView*>(&view);
    if (panelView == nullptr)
        return;
    auto& panel = panelView->GetSourcePanel();
    const auto previousRect = panel.GetRect();
    const float width = (std::max)(360.0f, previousRect.width);
    const float height = (std::max)(240.0f, previousRect.height);
    DetachPaneEverywhere(view);
    panel.SetDock(UI::EPanelDock::Floating);
    const auto base = "float/" + panel.GetIdentity();
    std::string group = base;
    for (unsigned suffix = 2u; std::any_of(m_floatingDocks.begin(), m_floatingDocks.end(), [&group](const auto& window)
                                           { return window && window->GetIdentity() == group && window->GetPaneCount() != 0u; });
         ++suffix)
        group = base + "/" + std::to_string(suffix);
    panel.SetFloatingGroup(std::move(group));
    panel.SetRect({point.x - width * 0.5f, point.y - height * 0.5f, width, height});
    // A presenter renders floating groups in native windows on the next Sync; without one, fall back
    // to the old immediate native-window handler.
    if (!m_floatingWindowPresenter && m_floatToNativeWindow && m_floatToNativeWindow(panel, point, {width, height}))
        RemovePaneView(panel.GetIdentity());
}

bool EditorViewHost::HandleExternalDrop(UI::DockArea& source,
                                        const UI::DockArea::ExternalDropRequest& request)
{
    auto* panelView = dynamic_cast<UI::PanelView*>(request.view);
    if (panelView == nullptr || m_panels == nullptr)
        return false;
    UI::Panel& panel = panelView->GetSourcePanel();
    UI::GUIView& view = *request.view;

    // The source area has already reset its own drag state when it decided the pointer left it, so
    // the host session is the only place that still knows the dragged view. Rebuild it if the
    // pointer-up arrived without a preceding move.
    if (!m_dragSession.active || m_dragSession.view != &view)
    {
        m_dragSession = {};
        m_dragSession.active = true;
        m_dragSession.sourceArea = &source;
        m_dragSession.sourceWindow = FindWindowForArea(source);
        m_dragSession.view = &view;
    }
    ClearDragPreview();
    ComputeDragTarget(request.point);
    const auto target = m_dragSession;
    ClearDragPreview();
    m_dragSession = {};

    if (target.targetWindow != nullptr && target.rootWindow && target.targetRoot != nullptr)
    {
        // OnTabDetached is invoked before PerformDrop moves the pane.
        panel.OnTabDetached();
        DetachPaneEverywhere(view);
        const bool vertical = target.zone == UI::DockDropZone::Top || target.zone == UI::DockDropZone::Bottom;
        const float thickness = vertical ? target.targetRect.height : target.targetRect.width;
        PruneSourceArea(source);
        auto* area = target.targetRoot->InsertRootDock(view, target.zone, thickness, "root-drop/" + view.GetIdentity());
        if (area == nullptr)
            return false;
        ApplyAreaMetrics(*area);
        area->SetTabStripVisible(true);
        AttachTabMenu(*area, target.targetWindow);
        panel.OnAddedAsTab();
        if (target.targetWindow != m_mainWindow.get())
        {
            panel.SetDock(UI::EPanelDock::Floating);
            panel.SetFloatingGroup(target.targetWindow->GetIdentity());
            panel.SetRect(target.targetWindow->GetRect());
        }
        else
            SetPanelDockForZone(panel, target.zone);
        return true;
    }

    if (target.targetWindow != nullptr && target.targetArea != nullptr)
    {
        auto* area = target.targetArea;
        auto applyTargetPlacement = [this, &panel, &view, &target](UI::DockDropZone zone)
        {
            if (target.targetWindow != m_mainWindow.get())
            {
                // Docking into a floating window keeps the panel in that window's tab group, so the
                // next Sync does not flatten it back into a separate window.
                panel.SetDock(UI::EPanelDock::Floating);
                panel.SetFloatingGroup(target.targetWindow->GetIdentity());
                panel.SetRect(target.targetWindow->GetRect());
                return;
            }
            SetPanelDockForZone(panel, zone);
        };
        if (target.tabSlot && target.tabInsertIndex != static_cast<std::size_t>(-1))
        {
            panel.OnTabDetached();
            DetachPaneEverywhere(view);
            const bool inserted = area->InsertPane(view, target.tabInsertIndex);
            PruneSourceArea(source);
            if (!inserted)
                return false;
            ApplyAreaMetrics(*area);
            area->SetTabStripVisible(true);
            AttachTabMenu(*area, target.targetWindow);
            applyTargetPlacement(UI::DockDropZone::Center);
            return true;
        }
        if (target.zone != UI::DockDropZone::None && target.zone != UI::DockDropZone::Center)
        {
            panel.OnTabDetached();
            // DockPane finds the source only inside the target window, so a pane moving between
            // windows has to leave its old area first.
            DetachPaneEverywhere(view);
            const bool docked = target.targetWindow->DockPane(view, target.zone, area);
            PruneSourceArea(source);
            if (!docked)
                return false;
            auto* inserted = target.targetWindow->FindAreaContaining(view);
            if (inserted == nullptr)
                return false;
            ApplyAreaMetrics(*inserted);
            inserted->SetTabStripVisible(true);
            AttachTabMenu(*inserted, target.targetWindow);
            panel.OnAddedAsTab();
            applyTargetPlacement(target.zone);
            return true;
        }
    }

    DetachPaneEverywhere(view);
    PruneSourceArea(source);
    FloatDraggedPane(view, request.point);
    panel.OnTabNewWindow();
    return true;
}

bool EditorViewHost::DockPanelIntoWorkspace(UI::Panel& panel, const Maths::Vector2 localPoint)
{
    if (!m_workspace || !m_mainWindow || m_mainWindow->IsMaximized())
        return false;
    auto& view = EnsurePaneView(panel);
    DetachPaneEverywhere(view);
    auto zone = m_workspace->HitTestDropZone(localPoint);
    if (zone == UI::DockDropZone::None)
        zone = UI::DockDropZone::Center;
    auto* target = m_workspace->FindAreaAt(localPoint);
    if (target == nullptr)
        target = m_workspace->GetFirstArea();
    if (target == nullptr)
        target = EnsureDefaultWorkspaceArea();
    if (!m_mainWindow->DockPane(view, zone, target))
        return false;
    SetPanelDockForZone(panel, zone);
    return true;
}

std::string EditorViewHost::DebugDockSummary() const
{
    std::string summary;
    auto append = [&summary](const UI::DockWindow& window)
    {
        if (!summary.empty())
            summary += "; ";
        const auto rect = window.GetRect();
        summary += window.GetIdentity() + "@" + std::to_string(rect.x) + "," + std::to_string(rect.y) + "," + std::to_string(rect.width) + "," + std::to_string(rect.height) + " panes=" + std::to_string(window.GetPaneCount());
    };
    if (m_mainWindow != nullptr)
        append(*m_mainWindow);
    for (const auto& window : m_floatingDocks)
        if (window != nullptr)
            append(*window);
    return summary.empty() ? "<none>" : summary;
}

void EditorViewHost::SetFloatToNativeWindowHandler(FloatToNativeWindowHandler handler)
{
    m_floatToNativeWindow = std::move(handler);
}

void EditorViewHost::SetNativeWindowPanelPredicate(std::function<bool(const UI::Panel&)> predicate)
{
    m_nativeWindowPanel = std::move(predicate);
}

void EditorViewHost::SetFloatingWindowPresenter(FloatingWindowPresenter presenter,
                                                FloatingWindowCloser closer)
{
    m_floatingWindowPresenter = std::move(presenter);
    m_floatingWindowCloser = std::move(closer);
}

void EditorViewHost::SetNativeFloatingRect(const std::string& identity, const Maths::Rect rect)
{
    for (const auto& window : m_floatingDocks)
    {
        if (window == nullptr || window->GetIdentity() != identity)
            continue;
        const auto current = window->GetRect();
        if (std::abs(current.x - rect.x) > 0.5f || std::abs(current.y - rect.y) > 0.5f || std::abs(current.width - rect.width) > 0.5f || std::abs(current.height - rect.height) > 0.5f)
        {
            window->SetRect({rect.x, rect.y, (std::max)(1.0f, rect.width), (std::max)(1.0f, rect.height)});
            UpdateFloatingPanelRects(*window);
        }
        return;
    }
}

bool EditorViewHost::DispatchNativeFloating(UI::DockWindow& window, const UI::UIInputEvent& localInput)
{
    if (localInput.type == UI::UIEventType::KeyDown && localInput.keyCode == 27u && IsTabDragActive())
        return Dispatch(localInput);
    if (localInput.device == UI::UIInputDevice::Keyboard || localInput.device == UI::UIInputDevice::Text || localInput.device == UI::UIInputDevice::Ime)
    {
        const auto* focused = m_panels ? m_panels->GetRegistry().GetFocused() : nullptr;
        if (!focused)
            return false;
        const auto pane = m_paneViews.find(focused->GetIdentity());
        return pane != m_paneViews.end() && window.ContainsPane(*pane->second) && Dispatch(localInput);
    }
    UI::UIInputEvent input = localInput;
    const auto& rect = window.GetRect();
    input.position.x += rect.x;
    input.position.y += rect.y;
    if (auto* source = FindDragWindow())
        return DispatchWindowInput(*source, input);
    return DispatchWindowInput(window, input);
}

bool EditorViewHost::DispatchWindowInput(UI::DockWindow& window, const UI::UIInputEvent& input)
{
    if (const auto* source = window.FindActiveTabDragArea(); source && !source->OwnsTabDragEvent(input))
        return false;
    if (input.type == UI::UIEventType::PointerMove || input.type == UI::UIEventType::PointerUp)
        ClearDragPreview();

    // A floating window or the workspace edge can cover the source leaf. Resolve the same
    // destination as the preview before the leaf handles a local reorder or split.
    if (input.type == UI::UIEventType::PointerUp && window.IsDraggingTab() && UpdateDragSession(input))
    {
        auto* source = m_dragSession.sourceArea;
        if (m_dragSession.rootWindow || m_dragSession.targetWindow != &window)
        {
            const UI::DockArea::ExternalDropRequest request{m_dragSession.view, input.position};
            source->CancelTabDrag();
            return HandleExternalDrop(*source, request);
        }
    }
    const bool handled = DispatchAndFocusPanel(window, input, m_panels);
    if (input.type == UI::UIEventType::PointerMove)
        (void)UpdateDragSession(input);
    FlushHostRequests();
    if (input.type == UI::UIEventType::PointerUp || input.type == UI::UIEventType::PointerCancel)
    {
        ClearDragPreview();
        EndDragSession(false);
    }
    return handled;
}

bool EditorViewHost::CloseNativeFloating(const std::string& identity)
{
    auto found = std::find_if(m_floatingDocks.begin(), m_floatingDocks.end(), [&identity](const std::unique_ptr<UI::DockWindow>& window)
                              { return window != nullptr && window->GetIdentity() == identity; });
    if (found == m_floatingDocks.end())
        return true;
    std::vector<std::string> closing;
    std::vector<UI::DockArea*> areas;
    found->get()->CollectAreas(areas);
    for (auto* area : areas)
    {
        if (area == nullptr)
            continue;
        for (std::size_t index = 0u; index < area->GetPaneCount(); ++index)
        {
            if (auto* pane = dynamic_cast<UI::PanelView*>(area->GetPane(index)))
                closing.push_back(pane->GetSourcePanel().GetIdentity());
        }
    }
    for (const auto& panelIdentity : closing)
    {
        if (auto* panel = m_panels != nullptr ? m_panels->GetRegistry().Find(panelIdentity) : nullptr)
        {
            if (!panel->CanClose())
                return false;
        }
    }
    for (const auto& panelIdentity : closing)
        ClosePane(panelIdentity);
    m_floatingDocks.erase(found);
    return true;
}

void EditorViewHost::UpdateExternalAssetTabHover(const Maths::Vector2 point, const bool dragging)
{
    const bool draggingEnabled = dragging && !UI::UIModalState::IsModal();
    const auto* target = draggingEnabled ? FindWindowAt(point, false) : nullptr;
    auto updateWindow = [&point, target](UI::DockWindow& window)
    {
        std::vector<UI::DockArea*> areas;
        window.CollectAreas(areas);
        for (auto* area : areas)
        {
            if (area == nullptr)
                continue;
            const auto& rect = area->GetRect();
            const bool inside = point.x >= rect.x && point.x < rect.x + rect.width && point.y >= rect.y && point.y < rect.y + rect.height;
            area->UpdateExternalTabHover(point, target == &window && !window.IsMaximized() && inside);
        }
    };
    if (m_mainWindow != nullptr)
        updateWindow(*m_mainWindow);
    for (const auto& window : m_floatingDocks)
        if (window != nullptr)
            updateWindow(*window);
}

bool EditorViewHost::HandleExternalFileDrop(const std::vector<std::string>& paths,
                                            const Maths::Vector2 point)
{
    if (paths.empty() || UI::UIModalState::IsModal() || !m_mainWindow || m_mainWindow->IsMaximized())
        return false;
    auto* area = m_mainWindow->FindAreaAt(point);
    if (!area || !area->IsTabStripVisible() || area->HitTestTab(point) == static_cast<std::size_t>(-1))
        return false;
    (void)area->SelectAt(point);
    return true;
}

void EditorViewHost::SetDPI(const float pixelsPerPoint)
{
    if (!(pixelsPerPoint > 0.0f))
        return;
    m_dpi = pixelsPerPoint;
    if (m_mainWindow != nullptr)
        m_mainWindow->SetDPI(m_dpi);
    for (const auto& window : m_floatingDocks)
        if (window != nullptr)
            window->SetDPI(m_dpi);
}

void EditorViewHost::CancelInput(const bool cancelDrags)
{
    if (cancelDrags)
    {
        CancelTabDrag();
        if (m_mainWindow != nullptr)
            m_mainWindow->CancelSplitterDrag();
        for (const auto& window : m_floatingDocks)
            if (window != nullptr)
                window->CancelSplitterDrag();
    }
    for (const auto& [identity, view] : m_paneViews)
        if (view != nullptr)
            view->CancelInput();
}

void EditorViewHost::Clear()
{
    m_dragSession = {};
    m_dragPreviewArea = nullptr;
    m_floatingWindowPresenter = nullptr;
    m_floatingWindowCloser = nullptr;
    m_floatingDocks.clear();
    m_mainWindow.reset();
    m_workspace = nullptr;
    m_paneViews.clear();
    m_entities.clear();
    m_appliedWorkspaceLayoutRevision = 0u;
    m_mainWindowBuilt = false;
    m_panels = nullptr;
}
} // namespace NLS::Editor
