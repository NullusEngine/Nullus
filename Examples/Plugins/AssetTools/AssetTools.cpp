#include <NullusPlugin.h>
#include <Json/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace
{
using Json=nlohmann::json;
NlsPluginHeader Header(uint32_t size) { return {size,NLS_PLUGIN_ABI_MAJOR,NLS_PLUGIN_ABI_MINOR,0}; }
NlsPluginString Text(const std::string& value) { return {value.data(),value.size()}; }
struct State;
struct Entry { State* owner; int kind; };
struct State
{
    NlsPluginHostApi host{};
    NlsPluginHandle tokens[3]{};
    Entry entries[3]{{this,0},{this,1},{this,2}};
    bool stopped=false;
};
Json Input(State& state,NlsPluginHandle call)
{
    uint64_t size=0;
    auto result=state.host.read_call_input(state.host.host_context,state.host.owner,call,nullptr,0,&size);
    if ((result!=NLS_PLUGIN_BUFFER_TOO_SMALL && result!=NLS_PLUGIN_OK) || size>1024*1024) throw std::runtime_error("request input is unavailable");
    auto* memory=state.host.alloc(size+1); if (!memory) throw std::bad_alloc();
    struct Buffer { State& state; void* memory; ~Buffer() { state.host.free(memory); } } buffer{state,memory};
    if (state.host.read_call_input(state.host.host_context,state.host.owner,call,memory,size,&size)!=NLS_PLUGIN_OK) throw std::runtime_error("request input expired");
    return Json::parse(static_cast<const char*>(memory),static_cast<const char*>(memory)+size);
}
NlsPluginResult NLS_PLUGIN_CALL Invoke(void* context,NlsPluginCall* call)
{
    auto& entry=*static_cast<Entry*>(context); auto& state=*entry.owner;
    if (!call || state.stopped) return NLS_PLUGIN_UNAVAILABLE;
    Json response;
    try
    {
        const auto input=Input(state,call->value);
        if (call->event==NLS_PLUGIN_EVENT_DESCRIBE)
        {
            if (entry.kind==0) response={{"metadataKey","NullusPluginScalar"},{"control","float"},{"minimum",0},{"maximum",100},{"slider",true}};
            else if (entry.kind==1) response={{"extensions",Json::array({".nullusloc"})},{"assetType","localization"},{"version",1}};
            else response={{"phases",Json::array({"pre-freeze","post-assemble"})},{"version",1}};
        }
        else if (entry.kind==0 && call->event==NLS_PLUGIN_EVENT_INSPECT)
            response={{"value",std::clamp(std::round(input.at("value").get<double>()*2)/2,0.0,100.0)}};
        else if (entry.kind==1 && call->event==NLS_PLUGIN_EVENT_IMPORT)
        {
            if (input.at("operation")=="dependencies") response={{"files",Json::array()},{"assets",Json::array()}};
            else
            {
                const auto source=std::filesystem::u8path(input.at("sourcePath").get<std::string>());
                if (std::filesystem::file_size(source)>16*1024*1024) throw std::runtime_error("sample localization source exceeds 16 MiB");
                std::ifstream file(source,std::ios::binary); if (!file) throw std::runtime_error("cannot read localization source");
                Json entries=Json::object(); std::string line;
                auto locale=input.at("settings").value("LOCALE",std::string("en"));
                while (std::getline(file,line))
                {
                    if (!line.empty() && line.back()=='\r') line.pop_back();
                    if (line.empty() || line[0]=='#') continue;
                    const auto split=line.find('='); if (split==std::string::npos || !split) throw std::runtime_error("localization lines must be key=value");
                    const auto key=line.substr(0,split); if (entries.contains(key)) throw std::runtime_error("duplicate localization key");
                    entries[key]=line.substr(split+1);
                }
                const auto output=std::filesystem::u8path(input.at("outputDirectory").get<std::string>())/"table.json";
                const auto payload=Json{{"version",1},{"locale",locale},{"entries",std::move(entries)}}.dump();
                std::ofstream write(output,std::ios::binary); write.write(payload.data(),payload.size()); write.close();
                if (!write) throw std::runtime_error("cannot write localization output");
                response={{"primarySubAssetKey","table"},{"artifacts",Json::array({{{"subAssetKey","table"},{"artifactType","localization"},
                    {"loaderId","localization"},{"file","table.json"}}})}};
            }
        }
        else if (entry.kind==2 && call->event==NLS_PLUGIN_EVENT_BUILD)
        {
            if (input.at("operation")=="pre-freeze")
            {
                const auto asset=std::filesystem::u8path(input.at("projectRoot").get<std::string>())/"Assets/PluginGreeting.nullusloc";
                response={{"keepAssetPaths",std::filesystem::is_regular_file(asset) ? Json::array({"Assets/PluginGreeting.nullusloc"}) : Json::array()}};
            }
            else response={{"files",Json::array({{{"path","build-stamp.txt"},{"text","Asset Tools processed "+input.at("productName").get<std::string>()+"\n"}}})}};
        }
        else throw std::runtime_error("unsupported Asset Tools request");
    }
    catch (const std::exception& error) { response={{"error",error.what()}}; }
    try { const auto text=response.dump(); return state.host.write_call_output(state.host.host_context,state.host.owner,call->value,Text(text)); }
    catch (...) { return NLS_PLUGIN_FAILED; }
}
NlsPluginResult NLS_PLUGIN_CALL Create(const NlsPluginHostApi* host,void** output)
{
    if (!host || !output || host->header.struct_size<sizeof(NlsPluginHostApi) || !(host->capabilities & NLS_PLUGIN_HOST_CAP_REQUESTS)) return NLS_PLUGIN_UNAVAILABLE;
    auto* state=new (std::nothrow) State; if (!state) return NLS_PLUGIN_FAILED;
    state->host=*host; *output=state; return NLS_PLUGIN_OK;
}
NlsPluginResult NLS_PLUGIN_CALL Startup(void* value)
{
    try
    {
    auto& state=*static_cast<State*>(value);
    const char* ids[]{"org.nullus.sample.assettools.scalar","org.nullus.sample.assettools.localization","org.nullus.sample.assettools.build"};
    const char* kinds[]{"editor.inspector","asset.importer","build.processor"};
    for (size_t i=0;i<3;++i)
    {
        const std::string id=ids[i],kind=kinds[i];
        NlsPluginExtension extension{Header(sizeof(NlsPluginExtension)),Text(id),Text(kind),100,0,&state.entries[i],Invoke,nullptr};
        const auto result=state.host.register_extension(state.host.host_context,state.host.owner,&extension,&state.tokens[i]);
        if (result!=NLS_PLUGIN_OK) return result;
    }
    return NLS_PLUGIN_OK;
    }
    catch (...) { return NLS_PLUGIN_FAILED; }
}
void NLS_PLUGIN_CALL Stop(void* value) { static_cast<State*>(value)->stopped=true; }
void NLS_PLUGIN_CALL Clean(void* value)
{
    auto& state=*static_cast<State*>(value); state.stopped=true;
    for (auto& token : state.tokens) { if (token) state.host.unregister_extension(state.host.host_context,state.host.owner,token); token=0; }
}
void NLS_PLUGIN_CALL Destroy(void* value) { delete static_cast<State*>(value); }
NlsPluginResult NLS_PLUGIN_CALL Stopped(void*) { return NLS_PLUGIN_OK; }
}
extern "C" NLS_PLUGIN_EXPORT NlsPluginResult NLS_PLUGIN_CALL NullusPlugin_QueryApi(uint32_t major,uint32_t minor,NlsPluginApi* api)
{
    if (major!=NLS_PLUGIN_ABI_MAJOR || !api || api->header.struct_size<sizeof(*api)) return NLS_PLUGIN_INVALID;
    *api={Header(sizeof(*api)),NLS_PLUGIN_CAP_SAFE_UNLOAD | NLS_PLUGIN_CAP_PROJECT_REINITIALIZE,NLS_PLUGIN_OS,NLS_PLUGIN_ARCH,64,1,
        {"C++ runtime owned by plugin",27},Create,Startup,Stop,Clean,Clean,Destroy,Stopped};
    api->header.abi_minor=(std::min)(minor,NLS_PLUGIN_ABI_MINOR); return NLS_PLUGIN_OK;
}
