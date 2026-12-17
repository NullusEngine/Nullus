#pragma once
#include "PluginHost.h"
#include "Manifest.h"
#include "Core/Assets/PluginAssetPath.h"
#include "Platform/Process/InterprocessFileLock.h"
#include <optional>

namespace NLS::Plugins
{
class NLS_PLUGINS_API PluginCatalog
{
public:
    void Discover(const std::filesystem::path& root);
    void Add(PluginManifest manifest);
    const std::vector<PluginManifest>& Candidates() const { return m_candidates; }
    const std::vector<std::string>& Diagnostics() const { return m_diagnostics; }
private:
    std::vector<PluginManifest> m_candidates;
    std::vector<std::string> m_diagnostics;
};

struct ProjectPluginConfiguration
{
    struct LockedPackage { std::string id, version, source, hash; };
    std::vector<ResolveRequest> dependencies;
    std::map<std::string, bool> enabled;
    std::map<std::string, std::string> locked;
    std::string fingerprint;
    std::string engineDefaultsFingerprint;
    std::vector<LockedPackage> packages;
};
NLS_PLUGINS_API void AddLockedProjectPackages(PluginCatalog& catalog, const std::filesystem::path& project,
    const ProjectPluginConfiguration& config, std::vector<std::shared_ptr<Platform::InterprocessFileLock>>& leases);
enum class ProjectSwitchResult { Reuse, RestartRequired, Invalid, Pending };

class PluginManager;
class NLS_PLUGINS_API PluginSession
{
public:
    uint64_t Generation() const { return generation; }
    const std::filesystem::path& ProjectRoot() const { return projectRoot; }
    const std::vector<PluginManifest>& Active() const { return active; }
    bool IsClosed() const { return closed; }
private:
    friend class PluginManager;
    std::filesystem::path projectRoot,engineRoot;
    std::vector<PluginManifest> active;
    std::map<std::string,std::string> fingerprints;
    Core::PluginContentRoots contentRoots;
    uint64_t generation=1;
    bool prePlay=false,closed=false,player=false;
    std::vector<std::shared_ptr<Platform::InterprocessFileLock>> cacheLeases;
};

class NLS_PLUGINS_API PluginManager
{
public:
    PluginManager(PluginHost& host, Core::HostKind kind);
    PluginCatalog& Catalog() { return m_catalog; }
    void AddSourceFactory(const std::string& target, std::function<std::unique_ptr<Core::IModule>()> factory,std::string inputHash = {});
    bool OpenProject(const std::filesystem::path& project, const std::filesystem::path& enginePlugins = {});
    bool OpenPlayer(const std::filesystem::path& installRoot);
    bool LoadSelection(const std::vector<ResolveRequest>& requests, const std::map<std::string, std::string>& locked = {});
    bool Advance(Core::LoadingPhase phase);
    void DispatchRuntime(uint32_t event, double deltaSeconds = 0);
    void Pump();
    void Close();
    ProjectSwitchResult CompareProject(const std::vector<PluginManifest>& selection) const;
    ProjectSwitchResult RequestProjectSwitch(const std::filesystem::path& project, bool allowRestart = false);
    bool HasPendingProjectSwitch() const { return m_pending.has_value(); }
    bool ProjectSwitchNeedsRestart() const { return m_pendingRestart; }
    std::filesystem::path PendingProjectRoot() const;
    void CancelProjectSwitch();
    // Application lifecycle boundary: old panels, scenes, tasks and services
    // must already be destroyed. PreEngine runs before the new Context exists.
    bool CompleteProjectSwitch();
    const std::vector<PluginManifest>& Active() const { return m_session.active; }
    const PluginSession& Session() const { return m_session; }
    const std::string& LastError() const { return m_error; }
    uint64_t SessionGeneration() const { return m_session.generation; }
    const std::filesystem::path& ProjectRoot() const { return m_session.projectRoot; }
    const std::filesystem::path& EnginePluginRoot() const { return m_session.engineRoot; }
    Core::PluginContentRoots& ContentRoots() { return m_session.contentRoots; }
    static ProjectPluginConfiguration ReadConfiguration(const std::filesystem::path& project,const std::filesystem::path& enginePlugins = {});
private:
    PluginHost& m_host;
    Core::HostKind m_kind;
    PluginCatalog m_catalog;
    struct SourceFactory { std::function<std::unique_ptr<Core::IModule>()> create; std::string inputHash; };
    std::map<std::string,SourceFactory> m_sources;
    PluginSession m_session;
    std::optional<PluginSession> m_pending;
    std::string m_pendingFingerprint;
    std::string m_pendingDefaultsFingerprint;
    bool m_pendingRestart = false;
    std::string m_error;
};
}
