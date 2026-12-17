#include "InputActionsAsset.h"
#include "Assets/AssetLoadService.h"
#include "Serialize/ObjectReferenceResolver.h"
#include <Core/Inputs/InputSerialization.h>
#include <Core/ServiceLocator.h>

namespace NLS::Engine
{
bool InputActionsAsset::SetVersion(Core::ResourceHandle<Core::InputActionsDefinition> version)
{
    const auto pin = version.Pin();
    if (!pin || !pin->compiledInput)
        return false;
    std::lock_guard lock(m_mutex);
    if (m_version.Get() != pin.Get())
    {
        m_definition = pin->compiledInput;
        m_version = std::move(version);
    }
    return true;
}

std::shared_ptr<const Input::CompiledInput> InputActionsAsset::GetDefinition() const
{
    std::lock_guard lock(m_mutex);
    return m_definition;
}
void InputActionsAsset::ApplyTo(Input::InputUser& user) const { user.SetDefinition(GetDefinition()); }
std::shared_ptr<InputActionsAsset> LoadInputActionsAsset(const ObjectIdentifier& identifier, std::string& error)
{
    return LoadPublishedObject<InputActionsAsset, Core::InputActionsDefinition>(identifier, error);
}
}
