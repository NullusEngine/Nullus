#pragma once
#include "BuildPipeline.h"
#include "PluginBuildInputs.h"
#include "Core/Modules/ExtensionRequests.h"

namespace NLS::Build
{
class NLS_BUILD_API PluginBuildProcessorAdapter
{
public:
    PluginBuildProcessorAdapter();
    void Run(const std::string& phase,BuildContext& context,const PluginBuildInputs& inputs,BuildReport& report);
    std::string Fingerprint() const;
    bool IsCurrent() const;
private:
    Core::ExtensionRequests* m_requests=nullptr;
    std::weak_ptr<const void> m_lifetime;
    std::vector<Core::RequestExtensionDescription> m_processors;
    std::string m_receipts;
};
}
