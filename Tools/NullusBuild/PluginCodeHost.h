#pragma once
#include "Plugins/ApplicationPlugins.h"
#include "Scripting/CoreClrScriptBackend.h"
#include "Scripting/LuaScriptBackend.h"

class PluginCodeHost
{
public:
    explicit PluginCodeHost(const std::filesystem::path& project);
    ~PluginCodeHost();
private:
    void Clear();
    std::unique_ptr<NLS::Scripting::CoreClrScriptBackend> m_clr;
    std::unique_ptr<NLS::Scripting::LuaScriptBackend> m_lua;
    NLS::Core::ScriptModuleProvider m_provider;
    std::unique_ptr<NLS::Plugins::ApplicationPlugins> m_plugins;
};
