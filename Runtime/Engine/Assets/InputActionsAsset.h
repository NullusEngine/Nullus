#pragma once
#include <filesystem>
#include "EngineDef.h"
#include <Input/InputUser.h>
#include <Core/ResourceManagement/ResourceHandle.h>
#include <Reflection/Object.h>
#include <Reflection/Macros.h>
#include <Serialize/ObjectRef.h>
#include "Assets/InputActionsAsset.generated.h"
#include <memory>
#include <mutex>

namespace NLS::Core { struct InputActionsDefinition; }

namespace NLS::Engine
{
CLASS(NLS_ENGINE_API InputActionsAsset) : public NLS::Object
{
public:
    GENERATED_BODY()
    bool SetVersion(Core::ResourceHandle<Core::InputActionsDefinition> version);
    std::shared_ptr<const Input::CompiledInput> GetDefinition() const;
    // Publish reloads on the host input boundary. Users keep independent state,
    // stable-ID subscriptions and valid profile overrides.
    void ApplyTo(Input::InputUser& user) const;
private:
    std::shared_ptr<const Input::CompiledInput> m_definition;
    Core::ResourceHandle<Core::InputActionsDefinition> m_version;
    mutable std::mutex m_mutex;
};
NLS_ENGINE_API std::shared_ptr<InputActionsAsset> LoadInputActionsAsset(const ObjectIdentifier& identifier, std::string& error);
}
