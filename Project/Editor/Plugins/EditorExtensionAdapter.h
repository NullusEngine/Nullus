#pragma once
#include "Plugins/PluginManager.h"
#include <map>

namespace NLS::Editor { class PanelsManager; class PluginInspectorAdapter; }
namespace NLS::Editor
{
class EditorExtensionAdapter
{
public:
    EditorExtensionAdapter(PanelsManager& panels, NLS::Plugins::PluginManager& manager, NLS::Plugins::PluginHost& host);
    ~EditorExtensionAdapter();
    void Sync();
private:
    void Clear();
    PanelsManager& m_panels;
    NLS::Plugins::PluginManager& m_manager;
    NLS::Plugins::PluginHost& m_host;
    std::vector<std::string> m_panelIds, m_commandPaths;
    std::vector<std::string> m_shortcutIds;
    uint64_t m_revision = UINT64_MAX;
    std::unique_ptr<PluginInspectorAdapter> m_inspectors;
};
}
