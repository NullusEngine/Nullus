#include "ExtensionRequests.h"
#include <algorithm>
#include <stdexcept>

namespace NLS::Core
{
namespace
{
nlohmann::json Response(ExtensionRegistry& registry,const std::string& id,uint32_t event,const nlohmann::json& input,const std::atomic_bool* cancel,uint64_t revision)
{
    const auto text=input.dump(); ExtensionCall call{event,0,0,text,{}}; call.expectedRegistryRevision=revision;
    if (!registry.Dispatch(id,call,cancel)) throw std::runtime_error("plugin request failed or was revoked: "+id);
    if (call.output.empty() || call.output.size()>1024*1024) throw std::runtime_error("plugin response is empty or exceeds 1 MiB: "+id);
    auto result=nlohmann::json::parse(call.output,[](int depth,nlohmann::json::parse_event_t,nlohmann::json&) {
        if (depth>64) throw std::runtime_error("plugin response nesting limit exceeded"); return true;
    });
    if (!result.is_object() || result.value("schemaVersion",1)!=1) throw std::runtime_error("unsupported plugin response schema: "+id);
    if (result.contains("error")) throw std::runtime_error(id+": "+result.at("error").get<std::string>());
    return result;
}
}
nlohmann::json ExtensionRequests::Invoke(const std::string& id,uint32_t event,const nlohmann::json& input,const std::atomic_bool* cancel) const
{
    return Response(m_registry,id,event,input,cancel,0);
}
nlohmann::json ExtensionRequests::Invoke(const RequestExtensionDescription& description,uint32_t event,const nlohmann::json& input,const std::atomic_bool* cancel) const
{
    if (!IsCurrent(description)) throw std::runtime_error("plugin request belongs to an expired module/session: "+description.id);
    return Response(m_registry,description.id,event,input,cancel,description.registryRevision);
}
ExtensionRequests::~ExtensionRequests() = default;

void ExtensionRequests::Refresh()
{
    if (std::this_thread::get_id()!=m_thread) throw std::logic_error("extension description refresh requires the host thread");
    const auto revision=m_registry.Revision(); if (m_revision==revision) return;
    std::vector<RequestExtensionDescription> descriptions; std::vector<std::string> diagnostics;
    for (const auto* kind : {"editor.inspector","asset.importer","build.processor"})
        for (const auto& lease : m_registry.FindKind(kind))
        {
            const auto descriptor=*lease.Descriptor();
            try
            {
                auto options=Invoke(descriptor.id,10,{{"schemaVersion",1},{"operation","describe"}});
                if (std::string_view(kind)=="asset.importer")
                {
                    const auto extensions=options.at("extensions").get<std::vector<std::string>>();
                    if (extensions.empty() || extensions.size()>64 || !options.at("assetType").is_string() ||
                        !options.at("version").is_number_integer() || options.at("version").get<int64_t>()<=0 ||
                        options.at("version").get<int64_t>()>UINT32_MAX) throw std::runtime_error("invalid importer description: "+descriptor.id);
                    for (const auto& extension : extensions)
                        if (extension.size()<2 || extension.size()>64 || extension[0]!='.' ||
                            extension.find_first_not_of(".abcdefghijklmnopqrstuvwxyz0123456789_-",1)!=std::string::npos)
                            throw std::runtime_error("importer extensions must be canonical lowercase suffixes: "+descriptor.id);
                }
                descriptions.push_back({descriptor.id,kind,descriptor.implementationFingerprint,descriptor.priority,std::move(options),descriptor.ownerModule,revision});
            }
            catch (const std::exception& error) { diagnostics.push_back(error.what()); }
        }
    { std::lock_guard lock(m_mutex); m_descriptions=std::move(descriptions); m_diagnostics=std::move(diagnostics); }
    m_revision=revision;
}
std::vector<RequestExtensionDescription> ExtensionRequests::Descriptions(const std::string& kind) const
{
    std::lock_guard lock(m_mutex); std::vector<RequestExtensionDescription> result;
    for (const auto& entry : m_descriptions) if (entry.kind==kind) result.push_back(entry);
    return result;
}
std::optional<RequestExtensionDescription> ExtensionRequests::ImporterFor(const std::filesystem::path& source) const
{
    auto extension=source.extension().generic_u8string();
    std::string key(reinterpret_cast<const char*>(extension.data()),extension.size());
    std::transform(key.begin(),key.end(),key.begin(),[](unsigned char c) { return c>='A'&&c<='Z' ? c+'a'-'A' : c; });
    for (const auto& entry : Descriptions("asset.importer"))
        for (const auto& supported : entry.options.value("extensions",std::vector<std::string>{}))
            if (supported==key) return entry;
    return {};
}
std::vector<std::string> ExtensionRequests::Diagnostics() const
{ std::lock_guard lock(m_mutex); return std::vector<std::string>(m_diagnostics.begin(), m_diagnostics.end()); }
bool ExtensionRequests::IsCurrent(const RequestExtensionDescription& description) const
{
    if (description.registryRevision!=m_registry.Revision()) return false;
    auto lease=m_registry.Find(description.id);
    return lease && lease.Descriptor()->implementationFingerprint==description.implementationFingerprint;
}
void ExtensionRequests::BindProject(std::filesystem::path project)
{ std::lock_guard lock(m_mutex); m_project=std::move(project); }
std::filesystem::path ExtensionRequests::ProjectRoot() const
{ std::lock_guard lock(m_mutex); return m_project; }
}
