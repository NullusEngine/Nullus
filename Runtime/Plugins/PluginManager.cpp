#include "PluginManager.h"

#include "Filesystem/FileSystemQuery.h"
#include "ScriptModuleAdapter.h"
#include "Core/Assets/ContentHash.h"
#include "SDK/NullusPlugin.h"
#include "RuntimeDeployment.h"
#include "ProjectPluginState.h"
#include "Platform/Process/InterprocessFileLock.h"
#include "Platform/Modules/NativeLibrary.h"
#include "Platform/Process/Process.h"
#include "Core/Modules/ExtensionRequests.h"
#include <Json/json.hpp>
#include <algorithm>
#include <fstream>
#include <set>

namespace NLS::Plugins
{
using namespace Core;
namespace
{
nlohmann::json ReadJson(const std::filesystem::path& path)
{
    if (!NLS::Core::FilesystemQuery::Exists(path).value) return nlohmann::json::object();
    {
        // A bare file_size THROWS on an unreadable file; the typed query does not. Both "cannot be
        // sized" and "too large" must still throw, because a metadata file that exists but cannot
        // be read is exactly the corrupt-input case this guard exists for.
        const NLS::Core::QueryResult<uint64_t> metadataSize =
            NLS::Core::FilesystemQuery::FileSize(path);
        if (!metadataSize.Ok() || metadataSize.value > 8 * 1024 * 1024) throw std::runtime_error("plugin/project metadata size limit exceeded");
    }
    std::ifstream stream(path); if (!stream) throw std::runtime_error("cannot read " + NLS::Core::FilesystemQuery::ToUtf8Path(path));
    return nlohmann::json::parse(stream);
}
bool Includes(const std::vector<std::string>& values, const std::string& value)
{ return values.empty() || std::find(values.begin(), values.end(), value) != values.end(); }
Core::PluginContentRoots ContentRootsFor(const std::vector<PluginManifest>& selection,
    const std::filesystem::path& project,HostKind kind,
    const std::vector<std::shared_ptr<Platform::InterprocessFileLock>>& leases)
{
    Core::PluginContentRoots roots;
    const auto contentLease=std::make_shared<std::vector<std::shared_ptr<Platform::InterprocessFileLock>>>(leases);
    for (const auto& plugin : selection) for (const auto& mount : plugin.content)
    {
        if (kind==HostKind::Game && mount.editorOnly) continue;
        const auto physical=ResolvePluginPath(plugin.root,mount.path);
        if (!NLS::Core::FilesystemQuery::IsDirectory(physical).value) throw std::runtime_error("plugin content directory missing: "+NLS::Core::FilesystemQuery::ToUtf8Path(physical));
        std::set<std::string> aliases;
        for (const auto& file : std::filesystem::recursive_directory_iterator(physical))
        {
            if (file.is_symlink()) throw std::runtime_error("plugin content symbolic link is not supported");
            const auto rel=file.path().lexically_relative(physical).generic_u8string();
            if (!aliases.insert(Core::PluginAssetCollisionKey(std::string(reinterpret_cast<const char*>(rel.data()),rel.size()))).second)
                throw std::runtime_error("plugin content path normalization/case conflict");
        }
        roots.roots.push_back({physical,project/"Assets/Plugins"/plugin.id/mount.name,project/"Library/Plugins"/plugin.id/mount.name,
            "nullus.plugin.asset.v1:"+plugin.id+":"+mount.name,mount.editorOnly});
        auto& root=roots.roots.back(); root.contentLease=contentLease; root.importInputs.push_back(plugin.root/"plugin.json");
        for (const auto& module : plugin.modules) if (!module.binary.empty())
        {
            auto binary=module.binary;
            if (std::filesystem::path(binary).extension().empty()) binary+=HostPlatform()=="Windows" ? ".dll" : HostPlatform()=="macOS" ? ".dylib" : ".so";
            const auto path=ResolvePluginPath(plugin.root,binary);
            if (NLS::Core::FilesystemQuery::IsRegularFile(path).value) root.importInputs.push_back(path);
        }
        if (NLS::Core::FilesystemQuery::IsRegularFile(plugin.root/"Binaries/build-info.json").value) root.importInputs.push_back(plugin.root/"Binaries/build-info.json");
    }
    return roots;
}
}
void PluginCatalog::Add(PluginManifest manifest)
{
    for (auto& existing : m_candidates)
        if (existing.id == manifest.id && existing.source == manifest.source)
        { existing = std::move(manifest); return; }
    m_candidates.push_back(std::move(manifest));
}
void PluginCatalog::Discover(const std::filesystem::path& root)
{
    if (!NLS::Core::FilesystemQuery::IsDirectory(root).value) return;
    std::vector<std::filesystem::path> manifests;
    if (NLS::Core::FilesystemQuery::IsRegularFile(root / "plugin.json").value) manifests.push_back(root / "plugin.json");
    else for (const auto& entry : std::filesystem::directory_iterator(root))
        if (entry.is_directory() && NLS::Core::FilesystemQuery::IsRegularFile(entry.path() / "plugin.json").value) manifests.push_back(entry.path() / "plugin.json");
    std::sort(manifests.begin(), manifests.end());
    for (const auto& path : manifests)
        try { Add(PluginManifest::Read(path)); }
        catch (const std::exception& e) { m_diagnostics.push_back(NLS::Core::FilesystemQuery::ToUtf8Path(path) + ": " + e.what()); }
}
PluginManager::PluginManager(PluginHost& host, HostKind kind) : m_host(host), m_kind(kind) {}
void PluginManager::AddSourceFactory(const std::string& target, std::function<std::unique_ptr<IModule>()> factory,std::string inputHash)
{
    if (!m_sources.emplace(target,SourceFactory{std::move(factory),std::move(inputHash)}).second) throw std::logic_error("duplicate source plugin target: " + target);
}
ProjectPluginConfiguration PluginManager::ReadConfiguration(const std::filesystem::path& project,const std::filesystem::path& enginePlugins)
{
    Platform::InterprocessFileLock projectLock(project / "Packages/.write.lock");
    RecoverProjectPluginStateLocked(project);
    ProjectPluginConfiguration config;
    config.fingerprint = ProjectPluginStateFingerprintLocked(project);
    const auto manifest = ReadJson(project / "Packages/manifest.json");
    const auto validateSchema=[](const nlohmann::json& value) {
        if (!value.empty() && value.value("schemaVersion",0)!=1) throw std::runtime_error("unsupported project plugin schema version");
    };
    validateSchema(manifest);
    if (manifest.contains("dependencies"))
        for (auto it = manifest["dependencies"].begin(); it != manifest["dependencies"].end(); ++it)
        {
            const auto& value = it.value();
            config.dependencies.push_back({it.key(), value.is_string() ? value.get<std::string>() : value.at("version").get<std::string>(),
                value.is_object() ? value.value("source", "") : ""});
        }
    const auto plugins = ReadJson(project / "Packages/plugins.json");
    validateSchema(plugins);
    if (plugins.contains("enabled")) config.enabled = plugins.at("enabled").get<std::map<std::string, bool>>();
    const auto lock = ReadJson(project / "Packages/packages-lock.json");
    validateSchema(lock);
    if (lock.contains("packages"))
        for (const auto& package : lock["packages"])
        {
            const auto id = package.at("id").get<std::string>(), version = package.at("version").get<std::string>();
            config.locked[id] = version;
            config.packages.push_back({id,version,package.at("source").get<std::string>(),package.at("hash").get<std::string>()});
        }
    if (!enginePlugins.empty())
    {
        const auto path=enginePlugins/"defaults.json";
        config.engineDefaultsFingerprint=NLS::Core::FilesystemQuery::IsRegularFile(path).value ? HashPluginFile(path) : std::string{};
        const auto defaults=ReadJson(path);
        if (defaults.contains("schemaVersion") && defaults.at("schemaVersion")!=1) throw std::runtime_error("unsupported engine plugin defaults schema");
        if (defaults.contains("enabled")) for (auto it=defaults["enabled"].begin();it!=defaults["enabled"].end();++it)
            if (!config.enabled.count(it.key())) config.enabled[it.key()]=it.value().get<bool>();
        const auto after=NLS::Core::FilesystemQuery::IsRegularFile(path).value ? HashPluginFile(path) : std::string{};
        if (after!=config.engineDefaultsFingerprint) throw std::runtime_error("engine plugin defaults changed while reading configuration");
    }
    return config;
}
void AddLockedProjectPackages(PluginCatalog& catalog, const std::filesystem::path& project,
    const ProjectPluginConfiguration& config, std::vector<std::shared_ptr<Platform::InterprocessFileLock>>& leases)
{
    for (const auto& package : config.packages)
    {
        if (package.hash.size() != 64 || !std::all_of(package.hash.begin(),package.hash.end(),[](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
            throw std::runtime_error("invalid locked package content hash");
        const auto cache = project / "Library/PackageCache";
        leases.push_back(std::make_shared<Platform::InterprocessFileLock>(cache / ".locks" / (package.hash + ".lock"),false));
        const auto root = cache / package.hash / "content";
        if (Core::HashContentDirectory(root) != package.hash) throw std::runtime_error("locked plugin cache integrity mismatch: " + package.id);
        auto manifest = PluginManifest::Read(root / "plugin.json");
        if (manifest.id != package.id || manifest.version.String() != package.version) throw std::runtime_error("locked plugin identity mismatch");
        manifest.source = package.source; catalog.Add(std::move(manifest));
    }
}
bool PluginManager::OpenProject(const std::filesystem::path& project, const std::filesystem::path& enginePlugins)
{
    try
    {
        if (!m_session.active.empty() && std::filesystem::weakly_canonical(project) != m_session.projectRoot)
            throw std::runtime_error("project switch requires comparison and a new application lifecycle; restart required");
        m_session.projectRoot = std::filesystem::weakly_canonical(project);
        m_session.engineRoot = enginePlugins;
        m_catalog.Discover(enginePlugins); m_catalog.Discover(m_session.projectRoot / "Plugins");
        auto config = ReadConfiguration(m_session.projectRoot,enginePlugins);
        AddLockedProjectPackages(m_catalog,m_session.projectRoot,config,m_session.cacheLeases);
        if (ReadConfiguration(m_session.projectRoot).fingerprint != config.fingerprint) throw std::runtime_error("plugin configuration changed while opening project; retry");
        auto requests = config.dependencies;
        requests.erase(std::remove_if(requests.begin(), requests.end(), [&](const auto& r) {
            auto it = config.enabled.find(r.id); return it == config.enabled.end() || !it->second;
        }), requests.end());
        for (const auto& [id, enabled] : config.enabled)
            if (enabled && std::none_of(requests.begin(), requests.end(), [&](const auto& r) { return r.id == id; })) requests.push_back({id, "*", {}});
        auto resolved = ResolvePlugins(requests, m_catalog.Candidates(), HostPlatform(), config.locked);
        if (!resolved.succeeded) throw std::runtime_error(resolved.error);
        for (const auto& selected : resolved.ordered)
            if (auto it = config.enabled.find(selected.id); it != config.enabled.end() && !it->second)
                throw std::runtime_error("enabled plugin requires explicitly disabled dependency: " + selected.id);
        return LoadSelection(requests, config.locked);
    }
    catch (const std::exception& e) { m_error = e.what(); return false; }
}
bool PluginManager::LoadSelection(const std::vector<ResolveRequest>& requests, const std::map<std::string, std::string>& locked)
{
    auto resolved = ResolvePlugins(requests, m_catalog.Candidates(), HostPlatform(), locked);
    if (!resolved.succeeded) { m_error = resolved.error; return false; }
    if (!m_session.active.empty())
    {
        if (CompareProject(resolved.ordered) != ProjectSwitchResult::Reuse) { m_error = "plugin selection changed; restart required"; return false; }
        return true;
    }
    try
    {
        // Validate the entire target selection before loading any binary code.
        auto contentRoots=ContentRootsFor(resolved.ordered,m_session.projectRoot,m_kind,m_session.cacheLeases);
        const auto codeLease=std::make_shared<decltype(m_session.cacheLeases)>(m_session.cacheLeases);
        std::map<std::string,std::string> privateLibraries;
        for (const auto& plugin : resolved.ordered)
        {
            if (m_kind == HostKind::Game && !plugin.modules.empty() &&
                std::none_of(plugin.modules.begin(),plugin.modules.end(),[](const auto& m) {
                    return (m.descriptor.hosts & static_cast<uint32_t>(HostKind::Game)) &&
                        (m.descriptor.type == ModuleType::Runtime || m.descriptor.type == ModuleType::ThirdParty);
                }) && std::none_of(plugin.content.begin(),plugin.content.end(),[](const auto& c) { return !c.editorOnly; })) continue;
            if (!Includes(plugin.architectures, HostArchitecture()) || !Satisfies(SemVersion::Parse(NLS_ENGINE_VERSION_STRING), plugin.engineVersion))
                throw std::runtime_error("incompatible engine or architecture: " + plugin.id);
            if (m_kind == HostKind::Game && !plugin.canPackage) throw std::runtime_error("plugin cannot run in Player: " + plugin.id);
            for (const auto& module : plugin.modules)
            {
                if (!(module.descriptor.hosts & static_cast<uint32_t>(m_kind))) continue;
                if (m_kind == HostKind::Game && (module.descriptor.type == ModuleType::Editor || module.descriptor.type == ModuleType::Developer)) continue;
                if (!module.sourceTarget.empty())
                {
                    const auto found=m_sources.find(module.sourceTarget);
                    if (found==m_sources.end()) throw std::runtime_error("source plugin was not compiled for this host: " + module.sourceTarget);
                    if (!found->second.inputHash.empty() && found->second.inputHash != (m_session.player ? module.sourceBuildHash : HashPluginBuildInputs(plugin.root)))
                        throw std::runtime_error("source plugin host build is stale: " + module.sourceTarget);
                }
                if (!module.binary.empty())
                {
                    auto binary=module.binary;
                    if (std::filesystem::path(binary).extension().empty()) binary += HostPlatform()=="Windows" ? ".dll" : HostPlatform()=="macOS" ? ".dylib" : ".so";
                    Platform::NativeLibrary::ValidateTarget(ResolvePluginPath(plugin.root,binary),HostPlatform(),HostArchitecture());
                }
                if (module.scriptBackend.empty()) for (const auto& dependency : module.runtimeDependencies)
                {
                    auto name=NLS::Core::FilesystemQuery::ToUtf8Path(std::filesystem::u8path(dependency).filename());
                    std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c) { return c>='A'&&c<='Z' ? c+'a'-'A' : c; });
                    const auto hash=HashPluginFile(ResolvePluginPath(plugin.root,dependency));
                    const auto [entry,inserted]=privateLibraries.emplace(name,hash);
                    if (!inserted && entry->second!=hash) throw std::runtime_error("conflicting native dependency versions in one process: " + name);
                }
            }
        }
        for (const auto& plugin : resolved.ordered)
            for (const auto& module : plugin.modules)
            {
                auto descriptor = module.descriptor;
                descriptor.implementationFingerprint=Core::HashContentDirectory(plugin.root,100000,UINT64_C(4)*1024*1024*1024,true);
                if (!module.sourceTarget.empty()) descriptor.implementationFingerprint+=":"+HashPluginFile(Platform::GetCurrentExecutablePath());
                if (!(descriptor.hosts & static_cast<uint32_t>(m_kind))) continue;
                if (m_kind == HostKind::Game && (descriptor.type == ModuleType::Editor || descriptor.type == ModuleType::Developer)) continue;
                for (const auto& dep : plugin.dependencies)
                {
                    if (!Includes(dep.platforms, HostPlatform())) continue;
                    const auto found = std::find_if(resolved.ordered.begin(), resolved.ordered.end(), [&](const auto& p) { return p.id == dep.id; });
                    if (found == resolved.ordered.end()) continue;
                    if (!dep.optional && descriptor.type == ModuleType::Runtime && !found->modules.empty() &&
                        std::none_of(found->modules.begin(),found->modules.end(),[](const auto& m) {
                            return m.descriptor.type == ModuleType::Runtime || m.descriptor.type == ModuleType::ThirdParty;
                        })) throw std::runtime_error("Runtime plugin dependency only provides Editor/Developer modules: " + plugin.id + " -> " + dep.id);
                    for (const auto& dm : found->modules)
                        if ((dm.descriptor.hosts & static_cast<uint32_t>(m_kind)) &&
                            dm.descriptor.type != ModuleType::Editor && dm.descriptor.type != ModuleType::Developer)
                            descriptor.dependencies.push_back(dm.descriptor.id);
                }
                if (!module.binary.empty())
                {
                    auto relative = module.binary;
#ifdef _WIN32
                    if (std::filesystem::path(relative).extension().empty()) relative += ".dll";
#elif defined(__APPLE__)
                    if (std::filesystem::path(relative).extension().empty()) relative += ".dylib";
#else
                    if (std::filesystem::path(relative).extension().empty()) relative += ".so";
#endif
                    std::vector<std::filesystem::path> dependencies;
                    for (const auto& dependency : module.runtimeDependencies) dependencies.push_back(ResolvePluginPath(plugin.root,dependency));
                    if (!m_host.RegisterBinary(descriptor, ResolvePluginPath(plugin.root, relative),dependencies,plugin.root,codeLease)) throw std::runtime_error(m_host.LastError());
                }
                else if (!module.scriptBackend.empty())
                {
                    const auto path = ResolvePluginPath(plugin.root,module.script);
                    if (!m_host.Modules().Register(descriptor,[backend=module.scriptBackend,path,entry=module.entry,codeLease] {
                        return std::make_unique<ScriptModuleAdapter>(backend,path,entry);
                    })) throw std::runtime_error(m_host.Modules().LastError());
                }
                else
                {
                    auto factory = m_sources.find(module.sourceTarget);
                    if (factory == m_sources.end()) throw std::runtime_error("source plugin was not compiled for this host: " + module.sourceTarget);
                    const auto expected = m_session.player ? module.sourceBuildHash : HashPluginBuildInputs(plugin.root);
                    if (!factory->second.inputHash.empty() && expected != factory->second.inputHash)
                        throw std::runtime_error("source plugin host build is stale: " + module.sourceTarget);
                    if (!m_host.Modules().Register(descriptor, factory->second.create)) throw std::runtime_error(m_host.Modules().LastError());
                }
            }
        if (!m_host.Modules().Validate()) throw std::runtime_error(m_host.Modules().LastError());
        for (const auto& plugin : resolved.ordered)
            m_session.fingerprints[plugin.id] = Core::HashContentDirectory(plugin.root,100000,UINT64_C(4)*1024*1024*1024,true);
        m_session.contentRoots=std::move(contentRoots);
        m_session.active = std::move(resolved.ordered); m_session.closed = false; return Advance(LoadingPhase::PreEngine);
    }
    catch (const std::exception& e) { m_error = e.what(); return false; }
}
bool PluginManager::OpenPlayer(const std::filesystem::path& installRoot)
{
    try
    {
        m_session.projectRoot = std::filesystem::weakly_canonical(installRoot);
        m_session.player = true;
        const auto descriptor = ReadJson(m_session.projectRoot / "Player.info");
        if (!descriptor.empty() && NLS::Core::FilesystemQuery::IsRegularFile(m_session.projectRoot / "Plugins/runtime-plugins.json"))
            if (descriptor.value("pluginManifestPath",std::string{}) != "Plugins/runtime-plugins.json" ||
                descriptor.value("pluginManifestHash",std::string{}) != HashPluginFile(m_session.projectRoot / "Plugins/runtime-plugins.json"))
                throw std::runtime_error("Player descriptor/plugin manifest integrity mismatch");
        const auto runtime = ReadJson(m_session.projectRoot / "Plugins/runtime-plugins.json");
        std::vector<ResolveRequest> requests;
        if (!runtime.empty())
        {
            if (runtime.at("schemaVersion").get<uint32_t>() != 1) throw std::runtime_error("unsupported runtime plugin manifest");
            if (runtime.at("platform").get<std::string>() != HostPlatform() || runtime.at("architecture").get<std::string>() != HostArchitecture())
                throw std::runtime_error("runtime plugin deployment target mismatch");
            for (auto it = runtime.at("files").begin(); it != runtime.at("files").end(); ++it)
                if (HashPluginFile(ResolvePluginPath(m_session.projectRoot,it.key())) != it.value().get<std::string>())
                    throw std::runtime_error("runtime plugin content integrity mismatch: " + it.key());
            for (const auto& plugin : runtime.at("plugins"))
            {
                const auto manifestPath = ResolvePluginPath(m_session.projectRoot, plugin.at("manifest").get<std::string>());
                auto manifest = PluginManifest::Read(manifestPath);
                if (manifest.id != plugin.at("id").get<std::string>() || manifest.version.String() != plugin.at("version").get<std::string>())
                    throw std::runtime_error("runtime plugin identity mismatch");
                requests.push_back({manifest.id, manifest.version.String(), manifest.source});
                m_catalog.Add(std::move(manifest));
            }
        }
        return LoadSelection(requests);
    }
    catch (const std::exception& e) { m_error = e.what(); return false; }
}
bool PluginManager::Advance(LoadingPhase phase)
{
    if (m_session.closed) return false;
    if (!m_host.Modules().StartThrough(phase)) { m_error = m_host.Modules().LastError(); return false; }
    if (Core::ServiceLocator::Contains<ExtensionRequests>()) Core::ServiceLocator::Get<ExtensionRequests>().Refresh();
    return true;
}
void PluginManager::DispatchRuntime(uint32_t event, double deltaSeconds)
{
    if (m_session.closed) return;
    if (!m_session.prePlay) { if (!Advance(LoadingPhase::PrePlay)) return; m_session.prePlay = true; }
    for (auto& lease : m_host.Extensions().FindKind("runtime.play"))
    { ExtensionCall call{event, deltaSeconds}; lease.Invoke(call); }
}
void PluginManager::Pump()
{
    m_host.Modules().Pump(); m_host.Extensions().PumpRequests(); m_host.Modules().Pump();
    if (Core::ServiceLocator::Contains<ExtensionRequests>()) Core::ServiceLocator::Get<ExtensionRequests>().Refresh();
}
void PluginManager::Close()
{
    if (m_session.closed) return;
    m_session.closed = true; ++m_session.generation; m_host.Modules().ShutdownAll();
}
std::filesystem::path PluginManager::PendingProjectRoot() const
{ return m_pending ? m_pending->projectRoot : std::filesystem::path{}; }
void PluginManager::CancelProjectSwitch()
{ m_pending.reset(); m_pendingRestart=false; m_pendingFingerprint.clear(); m_pendingDefaultsFingerprint.clear(); }
ProjectSwitchResult PluginManager::RequestProjectSwitch(const std::filesystem::path& path,bool allowRestart)
{
    try
    {
        if (m_kind!=HostKind::Editor || m_session.player || m_session.closed || m_pending)
            throw std::runtime_error("project switch is unavailable in the current lifecycle");
        auto project=std::filesystem::weakly_canonical(path);
        if (project.extension()==".nullus" && NLS::Core::FilesystemQuery::IsRegularFile(project).value) project=project.parent_path();
        if (!NLS::Core::FilesystemQuery::IsDirectory(project).value) throw std::runtime_error("target project directory is missing");
        PluginSession next; next.projectRoot=project; next.engineRoot=m_session.engineRoot;
        PluginCatalog catalog; catalog.Discover(next.engineRoot); catalog.Discover(project/"Plugins");
        const auto config=ReadConfiguration(project,next.engineRoot); auto enabled=config.enabled;
        AddLockedProjectPackages(catalog,project,config,next.cacheLeases);
        auto requests=config.dependencies;
        std::erase_if(requests,[&](const auto& request) { return !enabled.count(request.id) || !enabled.at(request.id); });
        for (const auto& [id,value] : enabled) if (value && std::none_of(requests.begin(),requests.end(),[&](const auto& r) { return r.id==id; })) requests.push_back({id,"*",{}});
        auto resolved=ResolvePlugins(requests,catalog.Candidates(),HostPlatform(),config.locked);
        if (!resolved.succeeded) throw std::runtime_error(resolved.error);
        for (const auto& plugin : resolved.ordered)
        {
            if (enabled.count(plugin.id) && !enabled.at(plugin.id)) throw std::runtime_error("target project requires a disabled plugin: "+plugin.id);
            next.fingerprints[plugin.id]=Core::HashContentDirectory(plugin.root,100000,UINT64_C(4)*1024*1024*1024,true);
        }
        next.active=std::move(resolved.ordered);
        next.contentRoots=ContentRootsFor(next.active,project,m_kind,next.cacheLeases);
        if (ReadConfiguration(project).fingerprint!=config.fingerprint) throw std::runtime_error("target project changed during comparison; retry");
        const bool restart=CompareProject(next.active)!=ProjectSwitchResult::Reuse || !m_host.Modules().CanReinitializeProject();
        if (project==m_session.projectRoot && !restart) return ProjectSwitchResult::Reuse;
        if (restart && !allowRestart) { m_error="native version, source, state or reinitialization capability differs; restart required"; return ProjectSwitchResult::RestartRequired; }
        m_pending=std::move(next); m_pendingFingerprint=config.fingerprint; m_pendingDefaultsFingerprint=config.engineDefaultsFingerprint; m_pendingRestart=restart; m_error.clear();
        return ProjectSwitchResult::Pending;
    }
    catch (const std::exception& error) { m_error=error.what(); return ProjectSwitchResult::Invalid; }
}
bool PluginManager::CompleteProjectSwitch()
{
    try
    {
        if (!m_pending || m_pendingRestart || !m_session.closed) throw std::runtime_error("project switch requires a completed application boundary");
        const auto configuration=ReadConfiguration(m_pending->projectRoot,m_pending->engineRoot);
        if (configuration.fingerprint!=m_pendingFingerprint || configuration.engineDefaultsFingerprint!=m_pendingDefaultsFingerprint) throw std::runtime_error("target project/defaults changed while closing the old application");
        for (const auto& plugin : m_pending->active)
            if (m_pending->fingerprints.at(plugin.id)!=Core::HashContentDirectory(plugin.root,100000,UINT64_C(4)*1024*1024*1024,true))
                throw std::runtime_error("target plugin changed while closing the old application");
        if (!m_host.Modules().ResetProjectInstances()) throw std::runtime_error(m_host.Modules().LastError());
        const auto generation=m_session.generation;
        m_session=std::move(*m_pending); m_session.generation=generation; m_session.closed=false;
        for (const auto& plugin : m_session.active) m_catalog.Add(plugin);
        CancelProjectSwitch(); m_error.clear(); return Advance(LoadingPhase::PreEngine);
    }
    catch (const std::exception& error) { m_error=error.what(); return false; }
}
ProjectSwitchResult PluginManager::CompareProject(const std::vector<PluginManifest>& selection) const
{
    if (selection.size() != m_session.active.size()) return ProjectSwitchResult::RestartRequired;
    for (const auto& current : m_session.active)
    {
        auto next = std::find_if(selection.begin(), selection.end(), [&](const auto& p) { return p.id == current.id; });
        if (next == selection.end() || next->version != current.version || next->source != current.source || next->raw != current.raw)
            return ProjectSwitchResult::RestartRequired;
        try
        {
            if (m_session.fingerprints.at(current.id) != Core::HashContentDirectory(next->root,100000,UINT64_C(4)*1024*1024*1024,true))
                return ProjectSwitchResult::RestartRequired;
        }
        catch (...) { return ProjectSwitchResult::RestartRequired; }
    }
    return ProjectSwitchResult::Reuse;
}
}
