#pragma once
#include "ScriptingDef.h"
struct lua_State;
namespace NLS::Scripting
{
// Installs the production value API into Nullus.ECS on an existing Lua state.
// World ownership and lifetime are supplied by ECS::WorldBinding.
NLS_SCRIPTING_API void InstallEcsLuaBindings(lua_State* state);
}
