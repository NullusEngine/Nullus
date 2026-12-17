#include "EditorExtensionAdapter.h"
#include "PluginInspectorAdapter.h"
#include "Core/PanelsManager.h"
#include "Panels/EditorTopBar.h"
#include "UI/Panels/Panel.h"
#include "Plugins/SDK/NullusPlugin.h"
#include "Core/ServiceLocator.h"
#include "Shortcuts/EditorShortcutService.h"

namespace NLS::Editor
{
namespace
{
class ExtensionPanel final : public UI::Panel
{
public:
    ExtensionPanel(const std::string& id, NLS::Core::ExtensionLease lease)
        : Panel({id, id, UI::EPanelDock::Center, false}), m_lease(std::move(lease)) {}

    void PrepareContent() override
    {
        NLS::Core::ExtensionCall call{NLS_PLUGIN_EVENT_EDITOR_DRAW};
        m_lease.Invoke(call);
    }
private:
    NLS::Core::ExtensionLease m_lease;
};
}
EditorExtensionAdapter::EditorExtensionAdapter(PanelsManager& panels, NLS::Plugins::PluginManager& manager, NLS::Plugins::PluginHost& host)
    : m_panels(panels), m_manager(manager), m_host(host)
{
    if (NLS::Core::ServiceLocator::Contains<NLS::Core::ExtensionRequests>())
        m_inspectors=std::make_unique<PluginInspectorAdapter>(NLS::Core::ServiceLocator::Get<NLS::Core::ExtensionRequests>());
    Sync();
}
EditorExtensionAdapter::~EditorExtensionAdapter() { Clear(); }
void EditorExtensionAdapter::Clear()
{
    if (m_inspectors) m_inspectors->Clear();
    if (m_panels.HasPanel("Editor Top Bar"))
    {
        auto& top = m_panels.GetPanelAs<EditorTopBar>("Editor Top Bar");
        for (const auto& path : m_commandPaths) top.UnregisterCommand(path);
    }
    for (const auto& id : m_panelIds) m_panels.RemovePanel(id);
    if (NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
        for (const auto& id : m_shortcutIds) NLS::Core::ServiceLocator::Get<EditorShortcutService>().GetRegistry().UnregisterCommand(id);
    m_shortcutIds.clear();
    m_panelIds.clear(); m_commandPaths.clear();
}
void EditorExtensionAdapter::Sync()
{
    const auto revision = m_host.Extensions().Revision();
    if (m_revision == revision || !m_panels.HasPanel("Editor Top Bar")) return;
    if (NLS::Core::ServiceLocator::Contains<NLS::Core::ExtensionRequests>())
        NLS::Core::ServiceLocator::Get<NLS::Core::ExtensionRequests>().Refresh();
    Clear(); m_revision = revision;
    if (m_inspectors) m_inspectors->Sync();
    auto& top = m_panels.GetPanelAs<EditorTopBar>("Editor Top Bar");
    for (auto& lease : m_host.Extensions().FindKind("editor.panel"))
    {
        const auto id = lease.Descriptor()->id;
        if (m_panels.HasPanel(id)) continue;
        m_panels.AddPanel(id, std::make_unique<ExtensionPanel>(id, std::move(lease)));
        m_panelIds.push_back(id);
        const auto path = "Window/" + id;
        if (top.RegisterCommand(path, [this, id] {
            if (auto* panel = m_panels.TryGetPanelAs<UI::Panel>(id))
            {
                panel->Open();
                m_panels.GetRegistry().SetFocused(panel->GetIdentity());
            }
        })) m_commandPaths.push_back(path);
    }
    for (auto& lease : m_host.Extensions().FindKind("editor.command"))
    {
        const auto id = lease.Descriptor()->id;
        const auto path = "Tools/" + id;
        if (NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
        {
            ShortcutCommand command;
            command.id = "plugin.extension." + id; command.displayName = id; command.category = "Plugins";
            command.execute = [this,id] { auto current = m_host.Extensions().Find(id); NLS::Core::ExtensionCall call{NLS_PLUGIN_EVENT_COMMAND}; current.Invoke(call); };
            if (NLS::Core::ServiceLocator::Get<EditorShortcutService>().RegisterCommand(command)) m_shortcutIds.push_back(command.id);
        }
        if (top.RegisterCommand(path, [this, id] {
            auto current = m_host.Extensions().Find(id);
            NLS::Core::ExtensionCall call{NLS_PLUGIN_EVENT_COMMAND}; current.Invoke(call);
        })) m_commandPaths.push_back(path);
    }
}
}
