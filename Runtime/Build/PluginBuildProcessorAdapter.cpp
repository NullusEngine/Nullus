#include "PluginBuildProcessorAdapter.h"
#include "Core/Filesystem/FileSystem.h"

#include "Filesystem/FileSystemQuery.h"
#include "Core/ServiceLocator.h"
#include "Core/Assets/ContentHash.h"
#include "Core/Assets/PluginAssetPath.h"
#include <fstream>
#include <algorithm>
#include <set>

namespace NLS::Build
{
namespace
{
std::string Utf8(const std::filesystem::path& path)
{ const auto value=path.generic_u8string(); return {reinterpret_cast<const char*>(value.data()),value.size()}; }
}
PluginBuildProcessorAdapter::PluginBuildProcessorAdapter()
{
    using namespace Core;
    if (!Core::ServiceLocator::Contains<ExtensionRequests>()) return;
    m_requests=&Core::ServiceLocator::Get<ExtensionRequests>(); m_lifetime=m_requests->Lifetime();
    m_processors=m_requests->Descriptions("build.processor");
    for (const auto& processor : m_processors) m_receipts+=processor.id+":"+processor.implementationFingerprint+":"+processor.options.dump()+"\n";
}
bool PluginBuildProcessorAdapter::IsCurrent() const
{
    if (m_processors.empty()) return true;
    return !m_lifetime.expired() && std::all_of(m_processors.begin(),m_processors.end(),[&](const auto& processor) { return m_requests->IsCurrent(processor); });
}
std::string PluginBuildProcessorAdapter::Fingerprint() const
{
    if (m_processors.empty()) return {};
    return Core::ToHexString(Core::ComputeSha256(reinterpret_cast<const uint8_t*>(m_receipts.data()),m_receipts.size()));
}
void PluginBuildProcessorAdapter::Run(const std::string& phase,BuildContext& context,const PluginBuildInputs& inputs,BuildReport& report)
{
    if (!IsCurrent()) throw std::runtime_error("build processor module/session changed; restart or retry the build");
    if (!m_processors.empty())
        if (const auto project=m_requests->ProjectRoot(); !project.empty() && !std::filesystem::equivalent(project,context.projectRoot))
            throw std::runtime_error("build processors belong to another project; use that project's tool host");
    for (const auto& processor : m_processors)
    {
        const auto phases=processor.options.value("phases",std::vector<std::string>{"pre-freeze"});
        if (std::find(phases.begin(),phases.end(),phase)==phases.end()) continue;
        if (processor.id.empty() || processor.id.size()>256 || processor.id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")!=std::string::npos)
            throw std::runtime_error("build processor ID is not a portable output namespace");
        if (const auto dot=processor.ownerModule.find_last_of('.'); dot!=std::string::npos && processor.implementationFingerprint.size()>=64)
        {
            const auto package=inputs.PackageFingerprints().find(processor.ownerModule.substr(0,dot));
            if (package==inputs.PackageFingerprints().end() || package->second!=processor.implementationFingerprint.substr(0,64))
                throw std::runtime_error("running build processor differs from target plugin selection; restart required: "+processor.id);
        }
        const auto response=m_requests->Invoke(processor,13,{{"schemaVersion",1},{"operation",phase},{"projectRoot",Utf8(context.projectRoot)},
            {"stagingRoot",Utf8(context.stagingRoot)},{"outputRoot",Utf8(context.outputRoot)},
            {"platform",ToString(context.profile.target.platform)},{"architecture",ToString(context.profile.target.architecture)},
            {"configuration",BuildModeConfiguration(context.profile.mode)},{"productName",context.product.productName}},context.cancel);
        if (response.contains("keepAssetPaths"))
        {
            if (phase!="pre-freeze") throw std::runtime_error("build keep rules may only change before input freeze");
            for (const auto& path : response.at("keepAssetPaths").get<std::vector<std::string>>())
                if (std::find(context.profile.keepAssetPaths.begin(),context.profile.keepAssetPaths.end(),path)==context.profile.keepAssetPaths.end()) context.profile.keepAssetPaths.push_back(path);
        }
        if (response.contains("files"))
        {
            if (phase!="post-assemble") throw std::runtime_error("build extension files require the assembly boundary");
            const auto& files=response.at("files"); if (!files.is_array() || files.size()>1024) throw std::runtime_error("build processor output count limit exceeded");
            std::set<std::string> aliases;
            const auto base=context.stagingRoot/"BuildExtensions"/processor.id;
            for (const auto& file : files)
            {
                const auto relative=Core::NormalizePluginAssetPath(file.at("path").get<std::string>());
                if (!aliases.insert(Core::PluginAssetCollisionKey(relative)).second) throw std::runtime_error("build processor output path alias conflict");
                const auto target=base/std::filesystem::u8path(relative);
                const auto canonicalRoot=std::filesystem::canonical(context.stagingRoot);
                const auto resolved=std::filesystem::weakly_canonical(target);
                const auto inside=resolved.lexically_relative(canonicalRoot);
                if (inside.empty() || inside.is_absolute() || *inside.begin()=="..") throw std::runtime_error("build processor output escapes its staging root");
                // The throw is the intended behaviour; a failed query is equivalent to "no existing
                // target", which is the case that proceeds.
                if (NLS::Core::FilesystemQuery::Exists(target).value) throw std::runtime_error("build processor cannot overwrite staged output");
                const auto text=file.at("text").get<std::string>();
                {
                    // Fail-fast preserved: the throwing create_directories aborted the processor call, and the
                    // rewrite still does. The empty guard keeps a bare filename from failing on a path with no
                    // parent, which `create_directories("")` silently allowed.
                    const auto parent = target.parent_path();
                    std::string directoryDiagnostics;
                    if (!parent.empty() &&
                        !NLS::Core::GetFileSystem().CreatePath(parent.string(), &directoryDiagnostics))
                        throw std::runtime_error("plugin build processor output directory could not be created: " +
                            parent.string() + " (" + directoryDiagnostics + ")");
                }
                std::ofstream output(target,std::ios::binary);
                output.write(text.data(),text.size()); output.close(); if (!output) throw std::runtime_error("build processor output cannot be written");
            }
        }
        m_receipts+=processor.id+":"+phase+":"+response.dump()+"\n";
        report.AddDiagnostic(DiagnosticSeverity::Info,"build-plugin-processor","Build extension completed: "+processor.id,phase);
        if (!IsCurrent() || !inputs.IsCurrent()) throw std::runtime_error("plugin inputs changed during build processor execution");
    }
}
}
