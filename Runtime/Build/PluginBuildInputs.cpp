#include "PluginBuildInputs.h"
#include "Core/Filesystem/FileSystem.h"

#include "Filesystem/FileSystemQuery.h"
#include "Plugins/RuntimeDeployment.h"
#include "Core/Assets/ContentHash.h"
#include "Core/Assets/ArtifactManifest.h"
#include "Core/Assets/PluginAssetPath.h"
#include "Core/Assets/AssetMeta.h"
#include "Core/Assets/ImportedAssetDB.h"
#include "Platform/Process/Process.h"
#include <set>
#include <algorithm>
namespace NLS::Build
{
PluginBuildInputs::PluginBuildInputs(const std::filesystem::path& project,const std::string& platform,const std::filesystem::path& enginePlugins) : m_project(project)
{
    using namespace Core;
    m_enginePlugins=enginePlugins.empty() ? Platform::ResolveInstallResourceRoots().installRoot/"Plugins" : enginePlugins;
    const auto configuration = Plugins::PluginManager::ReadConfiguration(project,m_enginePlugins); m_configuration = configuration.fingerprint;
    m_defaultsFingerprint=configuration.engineDefaultsFingerprint;
    Plugins::PluginCatalog catalog; catalog.Discover(m_enginePlugins); catalog.Discover(project / "Plugins"); Plugins::AddLockedProjectPackages(catalog,project,configuration,m_leases);
    auto requests = configuration.dependencies;
    requests.erase(std::remove_if(requests.begin(),requests.end(),[&](const auto& r) { const auto found = configuration.enabled.find(r.id); return found == configuration.enabled.end() || !found->second; }),requests.end());
    for (const auto& [id,enabled] : configuration.enabled)
        if (enabled && std::none_of(requests.begin(),requests.end(),[&](const auto& r) { return r.id == id; })) requests.push_back({id,"*",{}});
    const auto resolved = Plugins::ResolvePlugins(requests,catalog.Candidates(),platform,configuration.locked);
    if (!resolved.succeeded) throw std::runtime_error(resolved.error);
    if (resolved.ordered.empty()) return;
    m_cookRoot = project / "Library/PluginCook" / NLS::Guid::New().ToString();
    NLS::Core::GetFileSystem().CreatePath((m_cookRoot/"Assets").generic_string());
    std::string fingerprint = m_configuration+m_defaultsFingerprint;
    std::string currentStep = "scanning plugin content";
    try
    {
        for (const auto& plugin : resolved.ordered)
        {
            currentStep = "hashing plugin content";
            const auto contentHash = HashContentDirectory(plugin.root,100000,UINT64_C(4)*1024*1024*1024,true);
            m_packages[plugin.id]=contentHash;
            m_inputs.emplace_back(plugin.root,contentHash); fingerprint += plugin.id + ":" + contentHash + "\n";
            for (const auto& mount : plugin.content)
            {
                currentStep = "resolving plugin mount";
                if (mount.editorOnly) continue;
                const auto physical = Plugins::ResolvePluginPath(plugin.root,mount.path);
                std::set<std::string> contentNames;
                for (const auto& entry : std::filesystem::recursive_directory_iterator(physical))
                {
                    const auto utf8=entry.path().lexically_relative(physical).generic_u8string();
                    contentNames.insert(NormalizePluginAssetPath({reinterpret_cast<const char*>(utf8.data()),utf8.size()}));
                }
                for (const auto& keep : mount.runtimeKeep)
                    if (!contentNames.count(keep)) throw std::runtime_error("plugin runtime keep path is missing: " + keep);
                const auto logical = std::filesystem::path("Assets/Plugins") / plugin.id / mount.name;
                m_runtimeMounts.push_back(logical.generic_string()+"/");
                std::set<std::string> aliases;
                for (const auto& entry : std::filesystem::recursive_directory_iterator(physical))
                {
                    if (entry.is_symlink()) throw std::runtime_error("plugin Cook refuses symbolic links");
                    const auto pathUtf8 = entry.path().lexically_relative(physical).generic_u8string();
                    const auto relative = NormalizePluginAssetPath({reinterpret_cast<const char*>(pathUtf8.data()),pathUtf8.size()});
                    if (!aliases.insert(PluginAssetCollisionKey(relative)).second) throw std::runtime_error("plugin Cook path alias conflict");
                    if (!entry.is_regular_file() || entry.path().extension() == ".meta") continue;
                    currentStep = "staging plugin asset " + relative;
                    const auto target = m_cookRoot / logical / FilesystemQuery::FromUtf8Path(relative);
                    std::filesystem::create_directories(target.parent_path());
                    std::error_code copyError;
                    if (!std::filesystem::copy_file(
                            entry.path(), target, std::filesystem::copy_options::none, copyError))
                        throw std::runtime_error("plugin asset could not be staged: " + NLS::Core::FilesystemQuery::ToUtf8Path(entry.path()) + " (" + copyError.message() + ")");
                    currentStep = "loading plugin metadata " + relative;
                    const auto loaded = AssetMeta::Load(GetAssetMetaPath(entry.path()));
                    if (!loaded && NLS::Core::FilesystemQuery::IsRegularFile(GetAssetMetaPath(entry.path())).value) throw std::runtime_error("plugin resource metadata is invalid");
                    currentStep = "creating plugin metadata " + relative;
                    auto meta = loaded.value_or(AssetMeta::CreateForAsset(entry.path()));
                    // Control flow only: no reachable .meta means the GUID is derived instead.
                    if (!NLS::Core::FilesystemQuery::IsRegularFile(GetAssetMetaPath(entry.path())).value) meta.id = AssetId(PluginAssetGuid(plugin.id,mount.name,relative));
                    // The ordinary Cook metadata hash now includes plugin code
                    // and import configuration inputs, independently of GUID.
                    meta.settings["nullus.plugin.inputs"] = contentHash;
                    currentStep = "saving plugin metadata " + relative;
                    if (!meta.Save(GetAssetMetaPath(target))) throw std::runtime_error("cannot write virtual plugin Cook metadata");
                    const bool retained = std::any_of(mount.runtimeKeep.begin(),mount.runtimeKeep.end(),[&](const auto& keep) {
                        return relative == keep || relative.rfind(keep + "/",0) == 0;
                    });
                    if (retained)
                    {
                        if (meta.assetType != AssetType::Unknown) m_keepGuids.push_back(meta.id.ToString());
                        const auto rawPath = (logical / FilesystemQuery::FromUtf8Path(relative)).generic_u8string();
                        m_rawFiles.push_back({std::string(reinterpret_cast<const char*>(rawPath.data()),rawPath.size()),target,entry.file_size(),"plugin-runtime-keep:" + plugin.id});
                    }
                }
            }
        }
        m_fingerprint = ToHexString(ComputeSha256(reinterpret_cast<const uint8_t*>(fingerprint.data()),fingerprint.size()));
        currentStep = "checking plugin inputs";
        if (!IsCurrent()) throw std::runtime_error("plugin inputs changed while preparing Cook");
    }
    catch (const std::exception& exception)
    {
        (void)NLS::Core::GetFileSystem().Delete(m_cookRoot.string(), /*recurse=*/true);
        throw std::runtime_error("Plugin Cook failed while " + currentStep + ": " + exception.what());
    }
    catch (...)
    {
        (void)NLS::Core::GetFileSystem().Delete(m_cookRoot.string(), /*recurse=*/true);
        throw;
    }
}
PluginBuildInputs::~PluginBuildInputs() { if (!m_cookRoot.empty()) { std::error_code ignored; (void)NLS::Core::GetFileSystem().Delete(m_cookRoot.string(), /*recurse=*/true);; } }
bool PluginBuildInputs::IsCurrent() const
{
    try
    {
        const auto configuration=Plugins::PluginManager::ReadConfiguration(m_project,m_enginePlugins);
        if (configuration.fingerprint != m_configuration || configuration.engineDefaultsFingerprint!=m_defaultsFingerprint) return false;
        for (const auto& [root,hash] : m_inputs)
            if (Core::HashContentDirectory(root,100000,UINT64_C(4)*1024*1024*1024,true) != hash) return false;
        return true;
    }
    catch (...) { return false; }
}
bool PluginBuildInputs::ValidateArtifacts(const DependencyCollectionResult& collection,const std::filesystem::path& path,
    const std::string& target,std::string* error) const
{
    try
    {
        std::set<std::string> selected;
        for (const auto& artifact : collection.artifacts) selected.insert(artifact.artifactPath);
        Core::ImportedAssetDB database;
        if (!database.Load(path)) throw std::runtime_error("cannot validate plugin artifact producers: "+database.GetLastError());
        for (const auto& record : database.GetRecords())
        {
            if (record.targetPlatform!=target || !selected.count(record.artifactPath)) continue;
            if (record.sourcePath.rfind("Assets/Plugins/",0)==0 && std::none_of(m_runtimeMounts.begin(),m_runtimeMounts.end(),[&](const auto& mount) { return record.sourcePath.rfind(mount,0)==0; }))
                throw std::runtime_error("runtime artifact refers to disabled, missing or Editor-only plugin content: "+record.sourcePath);
            const auto manifest=database.BuildManifestForSource(record.sourceAssetId,target); if (!manifest) continue;
            for (const auto& dependency : manifest->dependencies)
                if (dependency.kind==Core::AssetDependencyKind::PostprocessorVersion && dependency.value.rfind("plugin-package:",0)==0)
                {
                    const auto producer=m_packages.find(dependency.value.substr(15));
                    if (producer==m_packages.end() || producer->second!=dependency.hashOrVersion)
                        throw std::runtime_error("artifact plugin producer changed or is disabled; recook with the selected plugin: "+dependency.value.substr(15));
                }
        }
        return true;
    }
    catch (const std::exception& exception) { if (error) *error=exception.what(); return false; }
}
}
