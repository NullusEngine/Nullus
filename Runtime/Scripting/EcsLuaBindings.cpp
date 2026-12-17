#include "EcsLuaBindings.h"
#include <ECS/Interop/ScriptWorld.h>
#include <algorithm>
#include <cmath>
#include <unordered_set>

#if NLS_HAS_LUA_VM
extern "C" {
#include <lua.h>
#include <lauxlib.h>
}
#endif

namespace NLS::Scripting
{
#if NLS_HAS_LUA_VM
namespace
{
using Json = ECS::ComponentJson;
using ECS::Operation;
constexpr const char* EntityMeta = "Nullus.ECS.Entity";
constexpr const char* WorldMeta = "Nullus.ECS.World";
constexpr const char* ArrayMeta = "Nullus.ECS.Array";
constexpr const char* NullMeta = "Nullus.ECS.Null";
struct WorldValue { uint64_t id; };
struct EntityValue { ECS::Entity value; };
void Require(bool valid, const char* message) { if (!valid) throw std::invalid_argument(message); }
std::string String(lua_State* state, int index)
{
    Require(lua_type(state, index) == LUA_TSTRING, "ECS expects a string");
    size_t size = 0; const auto* value = lua_tolstring(state, index, &size);
    Require(size <= 1024 * 1024, "ECS string exceeds the byte limit");
    return {value, size};
}
WorldValue& World(lua_State* state, int index)
{
    auto* value = static_cast<WorldValue*>(luaL_testudata(state, index, WorldMeta));
    Require(value != nullptr, "Expected an ECS World value"); return *value;
}
EntityValue& Entity(lua_State* state, int index)
{
    auto* value = static_cast<EntityValue*>(luaL_testudata(state, index, EntityMeta));
    Require(value != nullptr, "Expected an ECS Entity value"); return *value;
}
Json Read(lua_State* state, int index, std::unordered_set<const void*>& path, size_t& bytes, size_t depth = 0)
{
    Require(depth <= 32, "ECS Lua table nesting exceeds 32 levels"); index = lua_absindex(state, index);
    bytes += 8; Require(bytes <= 1024 * 1024, "ECS Lua value exceeds the byte limit");
    switch (lua_type(state, index))
    {
    case LUA_TNIL: return nullptr;
    case LUA_TBOOLEAN: return bool(lua_toboolean(state, index));
    case LUA_TSTRING: {
        auto value = String(state, index); bytes += value.size();
        Require(bytes <= 1024 * 1024, "ECS Lua value exceeds the byte limit"); return value;
    }
    case LUA_TNUMBER:
        if (lua_isinteger(state, index)) return int64_t(lua_tointeger(state, index));
        Require(std::isfinite(lua_tonumber(state, index)), "ECS Lua numbers must be finite"); return lua_tonumber(state, index);
    case LUA_TUSERDATA:
        if (luaL_testudata(state, index, NullMeta)) return nullptr;
        return {{"$entity", ECS::EntityId(Entity(state, index).value)}};
    case LUA_TTABLE: break;
    default: throw std::invalid_argument("ECS component values cannot contain functions, threads or native pointers");
    }
    const auto* identity = lua_topointer(state, index);
    Require(path.insert(identity).second, "Cyclic ECS Lua table");
    struct Remove { std::unordered_set<const void*>& path; const void* value; ~Remove() { path.erase(value); } } remove{path, identity};
    Json object = Json::object(), array = Json::array(); bool numeric = false, named = false;
    size_t count = 0, maximum = 0;
    lua_pushnil(state);
    while (lua_next(state, index))
    {
        Require(++count <= 65536, "ECS Lua table exceeds 65536 entries");
        if (lua_type(state, -2) == LUA_TSTRING)
        {
            named = true; auto key = String(state, -2); bytes += key.size();
            Require(bytes <= 1024 * 1024, "ECS Lua value exceeds the byte limit");
            object[std::move(key)] = Read(state, -1, path, bytes, depth + 1);
        }
        else
        {
            Require(lua_isinteger(state, -2), "ECS Lua table keys must be strings or consecutive positive integers");
            const auto key = lua_tointeger(state, -2); Require(key > 0 && key <= 65536, "ECS Lua array key is out of range");
            numeric = true; maximum = std::max(maximum, size_t(key));
        }
        lua_pop(state, 1);
    }
    Require(!(numeric && named), "ECS Lua tables cannot mix string and array keys");
    if (!numeric)
    {
        bool arrayType = false;
        if (!named && lua_getmetatable(state, index))
        { luaL_getmetatable(state, ArrayMeta); arrayType = lua_rawequal(state, -1, -2); lua_pop(state, 2); }
        return arrayType ? array : object;
    }
    Require(count == maximum, "ECS Lua arrays cannot contain holes");
    for (size_t i = 1; i <= maximum; ++i)
    { lua_rawgeti(state, index, lua_Integer(i)); array.push_back(Read(state, -1, path, bytes, depth + 1)); lua_pop(state, 1); }
    return array;
}
Json Read(lua_State* state, int index)
{ std::unordered_set<const void*> path; size_t bytes = 0; return Read(state, index, path, bytes); }
void PushEntity(lua_State* state, std::string_view id)
{
    const auto value = ECS::ParseEntityId(id);
    auto* destination = static_cast<EntityValue*>(lua_newuserdatauv(state, sizeof(EntityValue), 0));
    destination->value = value; luaL_setmetatable(state, EntityMeta);
}
void Push(lua_State* state, const Json& value)
{
    if (value.is_object() && value.size() == 1 && value.contains("$entity"))
    { PushEntity(state, value.at("$entity").get_ref<const std::string&>()); return; }
    if (value.is_null()) { (void)lua_newuserdatauv(state, 1, 0); luaL_setmetatable(state, NullMeta); }
    else if (value.is_boolean()) lua_pushboolean(state, value.get<bool>());
    else if (value.is_number_integer()) lua_pushinteger(state, value.get<int64_t>());
    else if (value.is_number_float()) lua_pushnumber(state, value.get<double>());
    else if (value.is_string()) { const auto& text = value.get_ref<const std::string&>(); lua_pushlstring(state, text.data(), text.size()); }
    else
    {
        lua_newtable(state);
        if (value.is_array())
        {
            luaL_setmetatable(state, ArrayMeta);
            for (size_t i = 0; i < value.size(); ++i) { Push(state, value[i]); lua_rawseti(state, -2, lua_Integer(i + 1)); }
        }
        else for (const auto& [key, child] : value.items()) { Push(state, child); lua_setfield(state, -2, key.c_str()); }
    }
}
Json Call(Operation operation, Json request)
{
    const auto text = request.dump(); const char* output = nullptr; uint32_t size = 0;
    const auto code = ECS::NlsEcsInvoke(uint32_t(operation), text.data(), uint32_t(text.size()), &output, &size);
    if (code != 0)
    {
        const auto error = size ? Json::parse(output, output + size).value("error", "ECS operation failed") : "ECS operation failed";
        throw std::runtime_error(error);
    }
    return Json::parse(output, output + size);
}
template<int (*Function)(lua_State*)> int Guard(lua_State* state)
{
    const int top = lua_gettop(state);
    try { return Function(state); }
    catch (const std::exception& error) { lua_settop(state, top); lua_pushstring(state, error.what()); }
    catch (...) { lua_settop(state, top); lua_pushliteral(state, "ECS native operation failed"); }
    return lua_error(state);
}
int DefaultWorld(lua_State* state)
{
    const auto response = Call(Operation::DefaultWorld, Json::object());
    const auto id = response.at("world").get<std::string>();
    if (id == "0") { lua_pushnil(state); return 1; }
    auto* value = static_cast<WorldValue*>(lua_newuserdatauv(state, sizeof(WorldValue), 0));
    value->id = std::stoull(id); luaL_setmetatable(state, WorldMeta); return 1;
}
int WorldOperation(lua_State* state)
{
    const auto operation = Operation(lua_tointeger(state, lua_upvalueindex(1)));
    const auto& world = World(state, 1); Json request{{"world", std::to_string(world.id)}};
    if (operation == Operation::Register)
    {
        request["name"] = String(state, 2);
        request["default"] = lua_isnoneornil(state, 3) ? Json::object() : Read(state, 3);
        const auto options = lua_isnoneornil(state, 4) ? Json::object() : Read(state, 4);
        Require(options.is_object(), "ECS registration options must be a table");
        request["version"] = options.value("version", Json(1)); request["kind"] = options.value("kind", "Data");
    }
    else if (operation == Operation::Query || operation == Operation::Count)
    {
        auto query = lua_isnoneornil(state, 2) ? Json::object() : Read(state, 2);
        Require(query.is_object(), "ECS query expects a filter table");
        query["world"] = std::to_string(world.id); request = std::move(query);
    }
    else if (operation != Operation::Create && operation != Operation::Types && operation != Operation::ChangeToken)
    {
        request["entity"] = ECS::EntityId(Entity(state, 2).value);
        if (operation != Operation::Destroy && operation != Operation::IsAlive)
        {
            request["type"] = String(state, 3);
            if ((operation == Operation::Add || operation == Operation::Set) && !lua_isnone(state, 4)) request["data"] = Read(state, 4);
            if (operation == Operation::Enable) { Require(lua_isboolean(state, 4), "ECS enable flag must be Boolean"); request["enabled"] = bool(lua_toboolean(state, 4)); }
        }
    }
    auto response = Call(operation, std::move(request));
    switch (operation)
    {
    case Operation::Create: PushEntity(state, response.at("entity").get_ref<const std::string&>()); return 1;
    case Operation::Query:
        lua_newtable(state);
        for (size_t i = 0; i < response.at("entities").size(); ++i)
        { PushEntity(state, response["entities"][i].get_ref<const std::string&>()); lua_rawseti(state, -2, lua_Integer(i + 1)); }
        lua_pushinteger(state, std::stoll(response.at("count").get<std::string>())); return 2;
    case Operation::Count: lua_pushinteger(state, std::stoll(response.at("count").get<std::string>())); return 1;
    case Operation::Get: Push(state, response.at("data")); return 1;
    case Operation::Has: lua_pushboolean(state, response.at("has").get<bool>()); return 1;
    case Operation::IsAlive: lua_pushboolean(state, response.at("alive").get<bool>()); return 1;
    case Operation::IsEnabled: lua_pushboolean(state, response.at("enabled").get<bool>()); return 1;
    case Operation::Remove: lua_pushboolean(state, response.at("removed").get<bool>()); return 1;
    case Operation::Types: Push(state, response.at("types")); return 1;
    case Operation::ChangeToken: Push(state, response.at("version")); return 1;
    case Operation::Register: Push(state, response.at("id")); return 1;
    default: return 0;
    }
}
int EntityIndex(lua_State* state)
{
    const auto& entity = Entity(state, 1).value; const auto key = String(state, 2);
    if (key == "id") { Push(state, ECS::EntityId(entity)); return 1; }
    if (key == "world") { Push(state, std::to_string(entity.world)); return 1; }
    if (key == "index") { lua_pushinteger(state, entity.index); return 1; }
    if (key == "generation") { lua_pushinteger(state, entity.generation); return 1; }
    if (key == "alive") { Push(state, Call(Operation::IsAlive, {{"world", std::to_string(entity.world)}, {"entity", ECS::EntityId(entity)}}).at("alive")); return 1; }
    lua_pushnil(state); return 1;
}
int EntityEqual(lua_State* state)
{ lua_pushboolean(state, Entity(state, 1).value == Entity(state, 2).value); return 1; }
int Array(lua_State* state)
{
    if (lua_isnoneornil(state, 1)) lua_newtable(state);
    else { Require(lua_istable(state, 1), "ECS.Array expects a table"); lua_pushvalue(state, 1); }
    luaL_setmetatable(state, ArrayMeta); return 1;
}
int Immutable(lua_State*) { throw std::invalid_argument("ECS World and Entity handles are immutable values"); }
}
#endif
void InstallEcsLuaBindings(lua_State* state)
{
#if NLS_HAS_LUA_VM
    luaL_newmetatable(state, ArrayMeta); lua_pop(state, 1);
    luaL_newmetatable(state, NullMeta); lua_pop(state, 1);
    luaL_newmetatable(state, EntityMeta);
    lua_pushcfunction(state, &Guard<EntityIndex>); lua_setfield(state, -2, "__index");
    lua_pushcfunction(state, &Guard<EntityEqual>); lua_setfield(state, -2, "__eq");
    lua_pushcfunction(state, &Guard<Immutable>); lua_setfield(state, -2, "__newindex"); lua_pop(state, 1);
    luaL_newmetatable(state, WorldMeta); lua_newtable(state);
    const std::pair<const char*, Operation> operations[] = {
        {"Create", Operation::Create}, {"Destroy", Operation::Destroy}, {"Register", Operation::Register},
        {"Get", Operation::Get}, {"Set", Operation::Set}, {"Add", Operation::Add}, {"Remove", Operation::Remove},
        {"Has", Operation::Has}, {"Enable", Operation::Enable}, {"IsEnabled", Operation::IsEnabled},
        {"IsAlive", Operation::IsAlive}, {"Query", Operation::Query}, {"Count", Operation::Count},
        {"Types", Operation::Types}, {"ChangeToken", Operation::ChangeToken}};
    for (const auto& [name, operation] : operations)
    { lua_pushinteger(state, lua_Integer(operation)); lua_pushcclosure(state, &Guard<WorldOperation>, 1); lua_setfield(state, -2, name); }
    lua_setfield(state, -2, "__index"); lua_pushcfunction(state, &Guard<Immutable>); lua_setfield(state, -2, "__newindex"); lua_pop(state, 1);
    lua_getglobal(state, "Nullus"); if (!lua_istable(state, -1)) { lua_pop(state, 1); lua_newtable(state); }
    lua_newtable(state); lua_pushcfunction(state, &Guard<DefaultWorld>); lua_setfield(state, -2, "World");
    lua_pushcfunction(state, &Guard<Array>); lua_setfield(state, -2, "Array");
    PushEntity(state, {}); lua_setfield(state, -2, "NullEntity");
    (void)lua_newuserdatauv(state, 1, 0); luaL_setmetatable(state, NullMeta); lua_setfield(state, -2, "Null");
    lua_setfield(state, -2, "ECS"); lua_setglobal(state, "Nullus");
#else
    (void)state;
#endif
}
}
