#pragma once
#include "ModuleSystem.h"
#include "Containers/Vector.h"
#include <Json/json.hpp>
#include <optional>
#include <filesystem>

namespace NLS::Core
{
struct RequestExtensionDescription
{
    std::string id, kind, implementationFingerprint;
    int32_t priority=0;
    nlohmann::json options;
    std::string ownerModule;
    uint64_t registryRevision=0;
};
// Derived metadata cache, with no registration API or independent authority.
// Every execution still enters the original ExtensionRegistry's owner gate.
class NLS_CORE_API ExtensionRequests
{
public:
    explicit ExtensionRequests(ExtensionRegistry& registry) : m_registry(registry) {}
    ~ExtensionRequests();
    void Refresh();
    std::vector<RequestExtensionDescription> Descriptions(const std::string& kind) const;
    std::optional<RequestExtensionDescription> ImporterFor(const std::filesystem::path& source) const;
    nlohmann::json Invoke(const std::string& id,uint32_t event,const nlohmann::json& input,const std::atomic_bool* cancel = nullptr) const;
    nlohmann::json Invoke(const RequestExtensionDescription& description,uint32_t event,const nlohmann::json& input,const std::atomic_bool* cancel = nullptr) const;
    std::vector<std::string> Diagnostics() const;
    bool IsCurrent(const RequestExtensionDescription& description) const;
    std::weak_ptr<const void> Lifetime() const { return m_lifetime; }
    void BindProject(std::filesystem::path project);
    std::filesystem::path ProjectRoot() const;
private:
    ExtensionRegistry& m_registry;
    std::thread::id m_thread=std::this_thread::get_id();
    uint64_t m_revision=UINT64_MAX;
    mutable std::mutex m_mutex;
    NLS::Vector<RequestExtensionDescription, NLS::Base::AllocationCategory::Engine> m_descriptions;
    NLS::Vector<std::string, NLS::Base::AllocationCategory::Engine> m_diagnostics;
    std::filesystem::path m_project;
    std::shared_ptr<const void> m_lifetime=std::make_shared<int>(0);
};
}
