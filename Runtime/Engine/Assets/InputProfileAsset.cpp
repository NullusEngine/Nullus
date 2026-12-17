#include "InputProfileAsset.h"

#include "Assets/AssetLoadService.h"
#include "Serialize/ObjectReferenceResolver.h"
#include <Core/Inputs/InputSerialization.h>
#include <Core/ServiceLocator.h>

namespace NLS::Engine
{
bool InputProfileAsset::SetVersion(Core::ResourceHandle<Core::InputProfileDefinition> version)
{
    const auto pin = version.Pin();
    if (!pin)
        return false;
    std::lock_guard lock(m_mutex);
    if (m_version.Get() != pin.Get())
    {
        auto owner = pin.Share();
        m_definition = std::shared_ptr<const Input::InputProfile>(owner, &owner->data);
        m_version = std::move(version);
    }
    return true;
}

std::shared_ptr<const Input::InputProfile> InputProfileAsset::GetDefinition() const
{
    std::lock_guard lock(m_mutex);
    return m_definition;
}

std::shared_ptr<InputProfileAsset> LoadInputProfileAsset(
    const ObjectIdentifier& identifier,
    std::string& error)
{
    return LoadPublishedObject<InputProfileAsset, Core::InputProfileDefinition>(identifier, error);
}
}
