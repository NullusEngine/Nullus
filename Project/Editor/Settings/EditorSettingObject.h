#pragma once

#include <Reflection/Object.h>
#include <Reflection/Type.h>
#include <Reflection/Variant.h>

#include <functional>
#include <string>

namespace NLS::Editor
{
enum class EditorSettingPersistenceScope
{
    Project,
    User
};

struct EditorSettingObject
{
    std::string id;
    std::string displayName;
    std::string categoryPath;
    EditorSettingPersistenceScope scope = EditorSettingPersistenceScope::User;
    std::function<meta::Variant()> makeVariant;
    // A fresh default-constructed copy, used to reset the page to defaults.
    std::function<meta::Variant()> makeDefaultVariant;
    meta::Type type = meta::Type::Invalid();

    bool IsValid() const
    {
        return !id.empty() && !displayName.empty() && !categoryPath.empty() && type.IsValid() && makeVariant != nullptr;
    }
};
}
