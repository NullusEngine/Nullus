#pragma once
#include "BuildDependencyCollector.h"
#include "Plugins/PluginManager.h"
namespace NLS::Build
{
// Metadata-only build adapter: no plugin DLL or source build script is run.
class NLS_BUILD_API PluginBuildInputs
{
public:
    PluginBuildInputs(const std::filesystem::path& project,const std::string& platform,const std::filesystem::path& enginePlugins = {});
    ~PluginBuildInputs();
    PluginBuildInputs(const PluginBuildInputs&) = delete;
    bool IsCurrent() const;
    const std::filesystem::path& CookRoot() const { return m_cookRoot; }
    const std::vector<std::string>& KeepGuids() const { return m_keepGuids; }
    const std::vector<CollectedRawFile>& RawFiles() const { return m_rawFiles; }
    const std::string& Fingerprint() const { return m_fingerprint; }
    const std::map<std::string,std::string>& PackageFingerprints() const { return m_packages; }
    bool ValidateArtifacts(const DependencyCollectionResult& collection,const std::filesystem::path& database,
        const std::string& target,std::string* error) const;
private:
    std::filesystem::path m_project,m_cookRoot;
    std::filesystem::path m_enginePlugins;
    std::string m_defaultsFingerprint;
    std::string m_configuration,m_fingerprint;
    std::vector<std::pair<std::filesystem::path,std::string>> m_inputs;
    std::vector<std::shared_ptr<Platform::InterprocessFileLock>> m_leases;
    std::vector<std::string> m_keepGuids;
    std::vector<CollectedRawFile> m_rawFiles;
    std::map<std::string,std::string> m_packages;
    std::vector<std::string> m_runtimeMounts;
};
}
