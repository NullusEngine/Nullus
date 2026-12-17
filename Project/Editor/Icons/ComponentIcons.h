#pragma once

#include <Reflection/Type.h>

#include "Icons/EditorIconCatalog.h"

namespace NLS::Scripting { struct ScriptTypeDescriptor; }
namespace NLS::Engine
{
class Component;
class GameObject;
} // namespace NLS::Engine

namespace NLS::Editor
{
/**
 * @brief Assign an icon and invalidate cached editor rows, including during undo.
 * @param object GameObject to update.
 * @param id Registered icon ID or an empty string to use component icons.
 */
void SetGameObjectIcon(Engine::GameObject& object, const std::string& id);

/**
 * @brief Track object icon changes without invalidating scene rendering.
 * @return Revision used by editor panels that cache object icons.
 */
[[nodiscard]] uint64_t GetGameObjectIconRevision();

/**
 * @brief Resolves the object icon shared by Hierarchy and Inspector.
 * @param object Object whose explicit icon takes precedence over its components.
 * @return The most specific icon available or the default asset icon.
 */
[[nodiscard]] IconId ResolveGameObjectIcon(const Engine::GameObject& object);

// Reads the component's Icon metadata, then its nearest annotated base class.
// Resolve at draw time so reflection reloads do not leave cached metadata alive.
[[nodiscard]] IconId ResolveComponentIcon(const meta::Type& componentType,
    const NLS::Scripting::ScriptTypeDescriptor* scriptType = nullptr);
[[nodiscard]] IconId ResolveComponentIcon(const Engine::Component& component);
} // namespace NLS::Editor
