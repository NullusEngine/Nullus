#pragma once

#include "EngineDef.h"
#include <filesystem>
#include <Input/InputAction.h>
#include <Core/ResourceManagement/ResourceHandle.h>
#include <Reflection/Macros.h>
#include <Reflection/Object.h>
#include <Serialize/ObjectRef.h>
#include "Assets/InputProfileAsset.generated.h"
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace NLS::Core { struct InputProfileDefinition; }

namespace NLS::Engine
{

CLASS(NLS_ENGINE_API InputProfileAsset) : public NLS::Object
{
public:
    GENERATED_BODY()
    bool SetVersion(Core::ResourceHandle<Core::InputProfileDefinition> version);
    std::shared_ptr<const Input::InputProfile> GetDefinition() const;

private:
    std::shared_ptr<const Input::InputProfile> m_definition;
    Core::ResourceHandle<Core::InputProfileDefinition> m_version;
    mutable std::mutex m_mutex;
};

NLS_ENGINE_API std::shared_ptr<InputProfileAsset> LoadInputProfileAsset(
    const ObjectIdentifier& identifier,
    std::string& error);
}
