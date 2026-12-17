#pragma once
#include "UI/Panels/Panel.h"
#include "Plugins/PluginManager.h"
#include "Packages/PackageManager.h"
#include <optional>

namespace NLS::Editor
{
class PluginManagerPanel final : public UI::Panel
{
public:
    PluginManagerPanel(NLS::Plugins::PluginManager& manager, NLS::Plugins::PluginHost& host);
    ~PluginManagerPanel() override;
    void CancelPending();
    /// @brief Detects completed package operations and changes in the running plugin set.
    void PrepareContent() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
protected:
    void OnOpenChanged(bool opened) override;
private:
    struct State;
    void Start(const std::string& title, std::function<NLS::Packages::PackageResult()> operation);
    void Refresh();
    NLS::Plugins::PluginManager& m_manager;
    NLS::Plugins::PluginHost& m_host;
    std::shared_ptr<NLS::Packages::PackageManager> m_packages;
    std::shared_ptr<State> m_state;
    std::string m_selected;
    std::string m_query, m_source, m_packageId, m_version = "*", m_revision, m_project;
    NLS::Packages::PackageSourceKind m_sourceKind = NLS::Packages::PackageSourceKind::Directory;
    std::optional<NLS::Packages::PackageRequest> m_pendingInstall;
    std::optional<std::pair<std::string, std::string>> m_pendingApproval;
    bool m_projectRestartRequired = false;
};
}
