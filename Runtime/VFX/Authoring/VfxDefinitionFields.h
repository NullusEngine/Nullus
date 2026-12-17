#pragma once

#include "VfxLibrary.h"
#include <Serialize/AssetDefinitionSerializer.h>
#include <Json/json.hpp>

namespace NLS::VFX
{
template<class T>
nlohmann::json WriteDefinitionFields(const T& asset)
{
    return Core::AssetDefinitionSerializer::SerializeFields(meta::Variant(asset, meta::variant_policy::NoCopy {}));
}

template<class T>
void ReadDefinitionFields(const nlohmann::json& source, T& asset, std::initializer_list<std::string_view> required = {})
{
    meta::Variant target(asset, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionSerializer::DeserializeFields(target, source, required);
}
}
