#include <ECS/Interop/ScriptWorld.h>
#include <Engine/ECS/TransformHierarchy.h>
#include <Scripting/RuntimePlaySession.h>
#include <Scripting/LuaScriptBackend.h>
#include <Scripting/ScriptComponent.h>
#include <gtest/gtest.h>

namespace
{
using namespace NLS;
namespace Api = NLS::ECS;  // Script is a directory: Invoke and Operation are declared in NLS::ECS
TEST(ECSScriptHost, OptionalPlaySessionExposesAndWithdrawsItsWorldWithoutLegacySideEffects)
{
    Scripting::ScriptRuntime scripts; ASSERT_TRUE(scripts.Initialize({}).Succeeded());
    Engine::SceneManager scenes; Scripting::RuntimePlaySession session;
    ASSERT_TRUE(session.Begin(scripts, scenes, 8401).Succeeded());
    EXPECT_EQ(Api::Invoke(Api::Operation::DefaultWorld, ECS::ComponentJson::object())["world"], "0");
    ASSERT_TRUE(session.End().Succeeded());
    session.EnableECS([](Engine::RuntimeWorld& runtime, auto&) {
        Engine::RegisterTransformSystem(runtime.GetWorld());
    });
    ASSERT_TRUE(session.Begin(scripts, scenes, 8402).Succeeded());
    const auto id = session.GetECS()->GetWorld().GetId();
    EXPECT_EQ(Api::Invoke(Api::Operation::DefaultWorld, ECS::ComponentJson::object())["world"], std::to_string(id));
    const auto created = Api::Invoke(Api::Operation::Create, {{"world", std::to_string(id)}})["entity"];
    EXPECT_EQ(session.GetECS()->GetWorld().GetEntityCount(), 1u);
    ASSERT_TRUE(session.End().Succeeded());
    EXPECT_FALSE(Api::Invoke(Api::Operation::IsAlive, {{"world", std::to_string(id)}, {"entity", created}})["alive"].get<bool>());
    EXPECT_EQ(Api::Invoke(Api::Operation::DefaultWorld, ECS::ComponentJson::object())["world"], "0");
}
TEST(ECSScriptHost, RealLuaBehaviourUpdatesNativeEcsOnceAndRetainsLegacyLifecycle)
{
#if NLS_HAS_LUA_VM
    using namespace Scripting;
    ScriptApiDatabase api; ScriptTypeDescriptor type;
    type.name = "EcsValueConsumer"; type.id = MakeStableScriptId(type.name);
    type.fields.push_back({1, "updates", {0, ScriptValueKind::Int32, "int", 4, 4, true}});
    ASSERT_TRUE(api.RegisterType(type));
    ScriptRuntime scripts; ASSERT_TRUE(scripts.RegisterBackend(std::make_unique<LuaScriptBackend>()).Succeeded());
    ASSERT_TRUE(scripts.Initialize(api).Succeeded()); Engine::SceneManager scenes;
    auto* component = scenes.GetCurrentScene()->CreateGameObject("legacy behaviour").AddComponent<ScriptComponent>();
    ScriptAsset asset; asset.assetId = Core::AssetId::New(); asset.language = ScriptLanguage::Lua;
    asset.scriptType = type.id; asset.sourcePath = "EcsValueConsumer.lua";
    asset.sourceText = R"lua(
        return { updates=0,
          Start=function(self)
            self.world=assert(Nullus.ECS.World())
            self.world:Register('Game.LuaCounter',{count=0})
            self.entity=self.world:Create();self.world:Add(self.entity,'Game.LuaCounter')
          end,
          Update=function(self)
            self.updates=self.updates+1
            local value=self.world:Get(self.entity,'Game.LuaCounter')
            value.count=value.count+1;self.world:Set(self.entity,'Game.LuaCounter',value)
          end }
    )lua";
    component->SetScriptAsset(asset); RuntimePlaySession session; session.EnableECS();
    ASSERT_TRUE(session.Begin(scripts, scenes, 8403).Succeeded()); scenes.GetCurrentScene()->Play();
    for (int frame = 0; frame < 3; ++frame) session.Tick(0.02f);
    ScriptValue updates; ASSERT_TRUE(component->GetRuntimeSerializedField(1, updates));
    EXPECT_EQ(std::get<int32_t>(updates), 3);
    const auto found = Api::Invoke(Api::Operation::Query, {{"all", ECS::ComponentJson::array({"Game.LuaCounter"})}});
    ASSERT_EQ(found["entities"].size(), 1u);
    EXPECT_EQ(Api::Invoke(Api::Operation::Get, {{"entity", found["entities"][0]}, {"type", "Game.LuaCounter"}})["data"]["count"], 3);
    const auto before = found["entities"][0];
    const auto position = asset.sourceText.find("value.count=value.count+1");
    ASSERT_NE(position, std::string::npos);
    asset.sourceText.replace(position, std::string("value.count=value.count+1").size(), "value.count=value.count+2");
    const auto reloaded = scripts.ReloadAtFrameBoundary(asset, api, session.GetFrame());
    ASSERT_TRUE(reloaded.Succeeded()) << reloaded.message;
    session.Tick(0.02f);
    ASSERT_TRUE(component->GetRuntimeSerializedField(1, updates)); EXPECT_EQ(std::get<int32_t>(updates), 4);
    EXPECT_EQ(Api::Invoke(Api::Operation::Get, {{"entity", before}, {"type", "Game.LuaCounter"}})["data"]["count"], 5);
    EXPECT_EQ(session.GetECS()->GetWorld().GetEntityCount(), 1u);
    EXPECT_EQ(scenes.GetCurrentScene()->GetGameObjects().size(), 1u);
    EXPECT_TRUE(session.End().Succeeded());
#else
    GTEST_SKIP() << "Lua VM is not enabled";
#endif
}
}
