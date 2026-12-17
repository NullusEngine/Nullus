#include <ECS/Interop/ScriptWorld.h>
#include <Engine/ECS/TransformHierarchy.h>
#include <Scripting/EcsLuaBindings.h>
#include <gtest/gtest.h>
extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

namespace
{
using namespace NLS;
struct LuaWorld
{
    ECS::World world;
    ECS::WorldBinding binding{world};
    lua_State* lua = luaL_newstate();
    LuaWorld()
    {
        Engine::RegisterTransformComponents(world);
        luaL_openlibs(lua); Scripting::InstallEcsLuaBindings(lua);
    }
    ~LuaWorld() { lua_close(lua); }
    void Run(const char* code)
    {
        const auto result = luaL_dostring(lua, code);
        ASSERT_EQ(result, LUA_OK) << (lua_isstring(lua, -1) ? lua_tostring(lua, -1) : "Lua failure");
    }
};
TEST(ECSScriptLua, RealVmCopiesNativeAndScriptComponentsAndQueriesExistingArchetypes)
{
    LuaWorld f;
    f.Run(R"lua(
        w=assert(Nullus.ECS.World())
        w:Register('Game.Position',{x=0.0,y=0.0,label='初始'},{kind='Enableable'})
        e=w:Create()
        w:Add(e,'Game.Position',{x=2.5,y=3.0,label='玩家'})
        local p=w:Get(e,'Game.Position'); assert(p.x==2.5 and p.label=='玩家')
        p.x=90; assert(w:Get(e,'Game.Position').x==2.5)
        w:Set(e,'Game.Position',p); assert(w:Get(e,'Game.Position').x==90)
        w:Add(e,'Nullus.ECS.LocalTransform',{position={2.0,3.0,4.0},rotation={0.0,0.0,0.0,1.0},scale={1.0,1.0,1.0}})
        local transform=w:Get(e,'Nullus.ECS.LocalTransform'); assert(transform.position[1]==2)
        local entities,total=w:Query({all={'Game.Position'}})
        assert(total==1 and #entities==1 and entities[1]==e)
        w:Enable(e,'Game.Position',false); assert(w:Count({all={'Game.Position'}})==0)
        assert(w:Count({disabled={'Game.Position'}})==1)
        assert(not pcall(function() e.index=99 end))
        assert(e.alive and w:IsAlive(e))
    )lua");
    EXPECT_EQ(f.world.GetEntityCount(), 1u);
}
TEST(ECSScriptLua, InvalidCyclesFunctionsAndFieldTypesDoNotModifyExistingValues)
{
    LuaWorld f;
    f.Run(R"lua(
        local w=Nullus.ECS.World(); w:Register('Game.Health',{hp=100})
        local e=w:Create(); w:Add(e,'Game.Health')
        local cycle={}; cycle.hp=cycle
        assert(not pcall(function() w:Set(e,'Game.Health',cycle) end))
        assert(not pcall(function() w:Set(e,'Game.Health',{hp=function() end}) end))
        assert(not pcall(function() w:Set(e,'Game.Health',{hp='invalid'}) end))
        assert(w:Get(e,'Game.Health').hp==100)
        w:Destroy(e); assert(not e.alive)
        local fresh=w:Create(); assert(fresh~=e)
        assert(not pcall(function() w:Get(e,'Game.Health') end))
    )lua");
}
TEST(ECSScriptLua, EntityReferencesNullAndEmptyArraysPreserveTheirValueKinds)
{
    LuaWorld f;
    f.Run(R"lua(
        w=Nullus.ECS.World()
        w:Register('Game.Link',{target=Nullus.ECS.NullEntity,values={0.0},optional=Nullus.ECS.Null})
        a=w:Create(); b=w:Create()
        w:Add(a,'Game.Link',{target=b,values=Nullus.ECS.Array(),optional=Nullus.ECS.Null})
        local link=w:Get(a,'Game.Link'); assert(link.target==b and #link.values==0)
        w:Set(a,'Game.Link',link)
        link.target=Nullus.ECS.NullEntity; w:Set(a,'Game.Link',link)
        assert(not w:Get(a,'Game.Link').target.alive)
        link.target=b; w:Destroy(b)
        assert(not pcall(function() w:Set(a,'Game.Link',link) end))
    )lua");
}
TEST(ECSScriptLua, ReplacingTheVmRetainsNativeDataAndAllowsIdenticalSchemaRegistration)
{
    LuaWorld f;
    f.Run(R"lua(w=Nullus.ECS.World();w:Register('Game.Health',{hp=100});e=w:Create();w:Add(e,'Game.Health',{hp=37}))lua");
    lua_close(f.lua); f.lua = luaL_newstate(); luaL_openlibs(f.lua); Scripting::InstallEcsLuaBindings(f.lua);
    f.Run(R"lua(
        local w=Nullus.ECS.World(); w:Register('Game.Health',{hp=100})
        local entities=w:Query({all={'Game.Health'}})
        assert(#entities==1 and w:Get(entities[1],'Game.Health').hp==37)
        assert(not pcall(function() w:Register('Game.Health',{hp=100},{version=2}) end))
    )lua");
    f.world.Close();
    f.Run(R"lua(assert(not pcall(function() return Nullus.ECS.World() end)))lua");
}
}
