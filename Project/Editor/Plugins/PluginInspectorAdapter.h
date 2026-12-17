#pragma once
#include "Core/Modules/ExtensionRequests.h"

namespace NLS::Editor
{
struct InspectorPropertyDrawerContext;
bool ApplyPluginInspectorValue(NLS::Core::ExtensionRequests& requests,const NLS::Core::RequestExtensionDescription& description,
    const nlohmann::json& value,InspectorPropertyDrawerContext& context);
class PluginInspectorAdapter
{
public:
    explicit PluginInspectorAdapter(NLS::Core::ExtensionRequests& requests) : m_requests(requests) {}
    ~PluginInspectorAdapter();
    void Sync();
    void Clear();
    const std::vector<std::string>& Diagnostics() const { return m_diagnostics; }
private:
    NLS::Core::ExtensionRequests& m_requests;
    std::vector<std::string> m_ids, m_diagnostics;
};
}
