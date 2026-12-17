#include "PluginCodeHost.h"
#include "Plugins/SourcePluginRegistry.h"
#include "Scripting/ScriptApiManifest.h"
#include "Platform/Process/Process.h"

PluginCodeHost::PluginCodeHost(const std::filesystem::path& project)
{
    using namespace NLS;
    const auto executable=Platform::GetCurrentExecutablePath().parent_path();
    try
    {
        m_plugins=std::make_unique<Plugins::ApplicationPlugins>(Core::HostKind::Build,project,
            Platform::ResolveInstallResourceRoots().installRoot/"Plugins",false,Plugins::RegisterCompiledSourcePlugins);
        bool lua=false,clr=false;
        for (const auto& plugin : m_plugins->Manager().Active()) for (const auto& module : plugin.modules)
            if (module.descriptor.hosts & static_cast<uint32_t>(Core::HostKind::Build))
            { lua|=module.scriptBackend=="Lua"; clr|=module.scriptBackend=="CSharp"; }
        Scripting::ScriptApiDatabase api;
        if (clr)
        {
            const auto manifest=Scripting::ScriptApiManifest::Read(executable/"Scripts/Api",api);
            if (!manifest.Succeeded()) throw std::runtime_error(manifest.message);
            const auto managed=executable/"Managed";
            m_clr=std::make_unique<Scripting::CoreClrScriptBackend>();
            auto dotnet=executable/"dotnet-runtime";
#ifdef NLS_TOOL_DOTNET_ROOT
            if (!std::filesystem::is_directory(dotnet/"host/fxr")) dotnet=std::filesystem::path(NLS_TOOL_DOTNET_ROOT);
#endif
            m_clr->SetDotnetRoot(dotnet);
            m_clr->SetHostArtifacts(managed/"GameScripts.runtimeconfig.json",managed/"GameScripts.dll");
            const auto initialized=m_clr->Initialize(api); if (!initialized.Succeeded()) throw std::runtime_error(initialized.message);
        }
        if (lua)
        {
            m_lua=std::make_unique<Scripting::LuaScriptBackend>();
            const auto initialized=m_lua->Initialize(api); if (!initialized.Succeeded()) throw std::runtime_error(initialized.message);
        }
        m_provider.create=[this](const std::string& backend,const std::filesystem::path& path,const std::string& entry) -> std::unique_ptr<Core::IModule> {
            if (backend=="Lua" && m_lua) return m_lua->CreatePluginModule(path);
            if (backend=="CSharp" && m_clr) return m_clr->CreatePluginModule(path,entry);
            return {};
        };
        Core::ServiceLocator::Provide(m_provider);
        if (!m_plugins->Manager().Advance(Core::LoadingPhase::PostEngine)) throw std::runtime_error(m_plugins->Manager().LastError());
    }
    catch (...) { Clear(); throw; }
}
void PluginCodeHost::Clear()
{
    m_plugins.reset();
    using namespace NLS;
    if (Core::ServiceLocator::Contains<Core::ScriptModuleProvider>() &&
        &Core::ServiceLocator::Get<Core::ScriptModuleProvider>()==&m_provider) Core::ServiceLocator::Remove<Core::ScriptModuleProvider>();
    if (m_lua) m_lua->Shutdown(); if (m_clr) m_clr->Shutdown();
}
PluginCodeHost::~PluginCodeHost() { Clear(); }
