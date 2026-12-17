#include <ECS/Interop/ScriptWorld.h>
#include <ECS/Serialization/WorldArchive.h>
#include <Engine/ECS/TransformHierarchy.h>
#include <gtest/gtest.h>
#include <future>

namespace
{
using namespace NLS::ECS;
namespace Api = NLS::ECS;
using namespace NLS::Engine;
struct Fixture
{
    World world;
    Api::WorldBinding binding{world};
    Fixture() { RegisterTransformComponents(world); }
    ComponentJson Call(Api::Operation operation, ComponentJson request = ComponentJson::object())
    { request["world"] = std::to_string(world.GetId()); return Api::Invoke(operation, request); }
    std::string Create() { return Call(Api::Operation::Create).at("entity").get<std::string>(); }
    void Register(const char* name = "Game.Health", const char* kind = "Data")
    { Call(Api::Operation::Register, {{"name", name}, {"version", 1}, {"kind", kind}, {"default", {{"hp", 100}}}}); }
};
TEST(ECSScript, NamedSchemasHaveIndependentColumnsAndCannotAliasNativeTypes)
{
    Fixture f; f.Register("Game.Health"); f.Register("Game.Damage");
    const auto entity = f.Create();
    f.Call(Api::Operation::Add, {{"entity", entity}, {"type", "Game.Health"}});
    f.Call(Api::Operation::Add, {{"entity", entity}, {"type", "Game.Damage"}, {"data", {{"hp", 7}}}});
    EXPECT_EQ(f.Call(Api::Operation::Get, {{"entity", entity}, {"type", "Game.Health"}})["data"]["hp"], 100);
    EXPECT_EQ(f.Call(Api::Operation::Get, {{"entity", entity}, {"type", "Game.Damage"}})["data"]["hp"], 7);
    EXPECT_NE(StableComponentId("Game.Health"), StableComponentId("Game.Damage"));
    f.Register("Game.Health");
    EXPECT_THROW(f.Call(Api::Operation::Register, {{"name", "Game.Health"}, {"version", 2}, {"default", {{"hp", 100}}}}), std::invalid_argument);
    EXPECT_THROW(f.Call(Api::Operation::Register, {{"name", "Nullus.ECS.LocalTransform"}, {"version", 1}}), std::exception);
}
TEST(ECSScript, ValuesAreCopiedAndInvalidWritesRetainTheExistingComponent)
{
    Fixture f; f.Register(); const auto entity = f.Create();
    f.Call(Api::Operation::Add, {{"entity", entity}, {"type", "Game.Health"}});
    auto result = f.Call(Api::Operation::Get, {{"entity", entity}, {"type", "Game.Health"}});
    result["data"]["hp"] = 4;
    EXPECT_EQ(f.Call(Api::Operation::Get, {{"entity", entity}, {"type", "Game.Health"}})["data"]["hp"], 100);
    EXPECT_THROW(f.Call(Api::Operation::Set, {{"entity", entity}, {"type", "Game.Health"}, {"data", {{"hp", "wrong"}}}}), std::exception);
    EXPECT_EQ(f.Call(Api::Operation::Get, {{"entity", entity}, {"type", "Game.Health"}})["data"]["hp"], 100);
    f.Call(Api::Operation::Set, {{"entity", entity}, {"type", "Game.Health"}, {"data", result["data"]}});
    EXPECT_EQ(f.Call(Api::Operation::Get, {{"entity", entity}, {"type", "Game.Health"}})["data"]["hp"], 4);
}
TEST(ECSScript, ExistingNativeCodecsAcceptCopiesAndDerivedReadersRemainReadOnly)
{
    Fixture f; const auto text = f.Create(); const auto entity = Api::ParseEntityId(text);
    const LocalTransform transform{{3, 4, 5}}; AddTransform(f.world, entity, transform);
    auto result = f.Call(Api::Operation::Get, {{"entity", text}, {"type", "Nullus.ECS.LocalTransform"}});
    EXPECT_EQ(result["data"]["position"][0], 3);
    result["data"]["position"][0] = 9;
    f.Call(Api::Operation::Set, {{"entity", text}, {"type", "Nullus.ECS.LocalTransform"}, {"data", result["data"]}});
    EXPECT_FLOAT_EQ(f.world.ReadComponent<LocalTransform>(entity).position[0], 9);
    RegisterTransformSystem(f.world);
    f.world.Systems().RunPhase(SystemPhase::LateUpdate, {});
    f.binding.RegisterReader(f.world.GetComponentType<WorldTransform>().id, [](const void* pointer) {
        return ComponentJson{{"matrix", static_cast<const WorldTransform*>(pointer)->matrix}};
    });
    EXPECT_EQ(f.Call(Api::Operation::Get, {{"entity", text}, {"type", "Nullus.ECS.WorldTransform"}})["data"]["matrix"][3], 9);
    EXPECT_THROW(f.Call(Api::Operation::Set, {{"entity", text}, {"type", "Nullus.ECS.WorldTransform"}, {"data", {{"matrix", std::array<float, 16>{}}}}}), std::exception);
}
TEST(ECSScript, QuerySnapshotsSupportEnablementTagsExclusionPaginationAndChangedVersions)
{
    Fixture f; f.Register("Game.Health", "Enableable");
    f.Call(Api::Operation::Register, {{"name", "Game.Selected"}, {"version", 1}, {"kind", "Tag"}});
    std::vector<std::string> entities;
    for (int i = 0; i < 8; ++i)
    {
        const auto entity = f.Create(); entities.push_back(entity);
        f.Call(Api::Operation::Add, {{"entity", entity}, {"type", "Game.Health"}});
        if (i % 2) f.Call(Api::Operation::Add, {{"entity", entity}, {"type", "Game.Selected"}});
    }
    f.Call(Api::Operation::Enable, {{"entity", entities[0]}, {"type", "Game.Health"}, {"enabled", false}});
    auto all = ComponentJson::array({"Game.Health"});
    EXPECT_EQ(f.Call(Api::Operation::Count, {{"all", all}})["count"], "7");
    EXPECT_EQ(f.Call(Api::Operation::Count, {{"all", all}, {"none", ComponentJson::array({"Game.Selected"})}})["count"], "3");
    EXPECT_EQ(f.Call(Api::Operation::Count, {{"disabled", all}})["count"], "1");
    const auto page = f.Call(Api::Operation::Query, {{"all", all}, {"offset", 2}, {"limit", 3}});
    EXPECT_EQ(page["entities"].size(), 3u); EXPECT_EQ(page["count"], "7");
    const auto version = f.Call(Api::Operation::ChangeToken)["version"];
    EXPECT_EQ(f.Call(Api::Operation::Count, {{"all", all}, {"changed", ComponentJson::array({{{"type", "Game.Health"}, {"version", version}}})}})["count"], "0");
    f.Call(Api::Operation::Set, {{"entity", entities[2]}, {"type", "Game.Health"}, {"data", {{"hp", 5}}}});
    EXPECT_NE(f.Call(Api::Operation::Count, {{"all", all}, {"changed", ComponentJson::array({{{"type", "Game.Health"}, {"version", version}}})}})["count"], "0");
}
TEST(ECSScript, EntityReferencesRoundTripArchivesAndNeverPersistRuntimeIdentifiers)
{
    Fixture f;
    f.Call(Api::Operation::Register, {{"name", "Game.Target"}, {"version", 1}, {"default", {{"target", {{"$entity", ""}}}}}});
    const auto a = f.Create(), b = f.Create();
    f.Call(Api::Operation::Add, {{"entity", a}, {"type", "Game.Target"}, {"data", {{"target", {{"$entity", b}}}}}});
    EXPECT_EQ(f.Call(Api::Operation::Get, {{"entity", a}, {"type", "Game.Target"}})["data"]["target"]["$entity"], b);
    const auto document = WorldArchive::CaptureAll(f.world);
    const auto encoded = WorldArchive::Encode(document);
    EXPECT_EQ(encoded.find(b), std::string::npos);
    World target({}, f.world.GetRegistryLifetime());
    const auto loaded = WorldArchive::Instantiate(target, WorldArchive::Parse(encoded));
    Api::WorldBinding targetBinding(target);
    std::string copied;
    for (const auto entity : loaded.entities)
        if (target.HasComponent(entity, StableComponentId("Game.Target"))) copied = Api::EntityId(entity);
    const auto result = Api::Invoke(Api::Operation::Get, {{"world", std::to_string(target.GetId())}, {"entity", copied}, {"type", "Game.Target"}});
    const auto referenced = Api::ParseEntityId(result["data"]["target"]["$entity"].get<std::string>());
    EXPECT_EQ(referenced.world, target.GetId()); EXPECT_TRUE(target.IsAlive(referenced));
}
TEST(ECSScript, NativeParentReferencesUseCheckedValuesWithoutScanningTheWorld)
{
    Fixture f; const auto a = f.Create(), b = f.Create();
    AddTransform(f.world, Api::ParseEntityId(a)); AddTransform(f.world, Api::ParseEntityId(b));
    f.Call(Api::Operation::Add, {{"entity", b}, {"type", "Nullus.ECS.Parent"}, {"data", {{"entity", a}}}});
    EXPECT_EQ(f.Call(Api::Operation::Get, {{"entity", b}, {"type", "Nullus.ECS.Parent"}})["data"]["entity"], a);
    World foreign; const auto other = foreign.CreateEntity();
    EXPECT_THROW(f.Call(Api::Operation::Set, {{"entity", b}, {"type", "Nullus.ECS.Parent"}, {"data", {{"entity", Api::EntityId(other)}}}}), std::exception);
}
TEST(ECSScript, RuntimeReferenceOverridesCannotChangeAnArchiveContextAndRestoreOnScopeExit)
{
    const Entity entity{9, 3, 1};
    std::unordered_map<Entity, std::string, EntityHash> ids;
    std::vector<ResourceDependency> resources;
    EntityWriteContext runtime(ids, resources), archive(ids, resources);
    {
        ComponentReferenceScope scope(runtime, [](Entity value) { return Api::EntityId(value); });
        EXPECT_EQ(runtime.EntityId(entity), "9:3:1");
        EXPECT_THROW(archive.EntityId(entity), std::invalid_argument);
    }
    EXPECT_THROW(runtime.EntityId(entity), std::invalid_argument);
}
TEST(ECSScript, StaleForeignAndClosedWorldValuesFailWithoutAliasingReusedEntities)
{
    Fixture f; const auto old = f.Create(); f.Call(Api::Operation::Destroy, {{"entity", old}});
    const auto fresh = f.Create(); EXPECT_NE(old, fresh);
    EXPECT_FALSE(f.Call(Api::Operation::IsAlive, {{"entity", old}})["alive"].get<bool>());
    EXPECT_THROW(f.Call(Api::Operation::Destroy, {{"entity", old}}), std::exception);
    World foreign; EXPECT_FALSE(f.Call(Api::Operation::IsAlive, {{"entity", Api::EntityId(foreign.CreateEntity())}})["alive"].get<bool>());
    f.world.Close(); EXPECT_FALSE(f.Call(Api::Operation::IsAlive, {{"entity", fresh}})["alive"].get<bool>());
    EXPECT_THROW(f.Call(Api::Operation::Create), std::exception);
}
TEST(ECSScript, DestroyedWorldAndDetachedBindingsInvalidateAllCalls)
{
    uint64_t id; std::unique_ptr<Api::WorldBinding> binding;
    {
        auto world = std::make_unique<World>(); id = world->GetId(); binding = std::make_unique<Api::WorldBinding>(*world);
        world.reset();
    }
    EXPECT_THROW(Api::Invoke(Api::Operation::Create, {{"world", std::to_string(id)}}), std::exception);
    EXPECT_NO_THROW(binding.reset());
}
TEST(ECSScript, ForeignThreadsAndActiveBorrowScopesAreRejected)
{
    Fixture f; const auto entity = f.Create();
    auto worker = std::async(std::launch::async, [&] { EXPECT_THROW(f.Call(Api::Operation::Create), std::exception); }); worker.get();
    f.world.Query<>().Each([&](Entity) { EXPECT_THROW(f.Call(Api::Operation::Destroy, {{"entity", entity}}), std::logic_error); });
    EXPECT_TRUE(f.world.IsAlive(Api::ParseEntityId(entity)));
}
struct ProtectedValue { int value = 0; };
TEST(ECSScript, FieldCodecsCannotMutateCapturedWorldStorageDuringValueCopies)
{
    Fixture f; const auto text = f.Create(); const auto entity = Api::ParseEntityId(text);
    f.world.RegisterComponent<ProtectedValue>("Game.Protected");
    RegisterComponentCodec<ProtectedValue>(f.world.GetRegistry(),
        [&](const auto&, const auto&) -> ComponentJson { f.world.CreateEntity(); return {{"value", 0}}; },
        [&](auto&, const auto&, const auto&) { f.world.DestroyEntity(entity); });
    f.world.AddComponent<ProtectedValue>(entity);
    EXPECT_THROW(f.Call(Api::Operation::Get, {{"entity", text}, {"type", "Game.Protected"}}), std::logic_error);
    EXPECT_THROW(f.Call(Api::Operation::Set, {{"entity", text}, {"type", "Game.Protected"}, {"data", {{"value", 1}}}}), std::logic_error);
    EXPECT_EQ(f.world.GetEntityCount(), 1u); EXPECT_TRUE(f.world.IsAlive(entity));
}
TEST(ECSScript, CAbiUsesCopiedUtf8AndReturnsErrorsInsteadOfThrowing)
{
    Fixture f; const char* output = nullptr; uint32_t size = 0;
    const std::string request = "{}";
    EXPECT_EQ(Api::NlsEcsInvoke(uint32_t(Api::Operation::Create), request.data(), uint32_t(request.size()), &output, &size), 0);
    const auto copied = std::string(output, size);
    EXPECT_TRUE(ComponentJson::parse(copied).contains("entity"));
    EXPECT_NE(Api::NlsEcsInvoke(999, request.data(), uint32_t(request.size()), &output, &size), 0);
    EXPECT_TRUE(ComponentJson::parse(output, output + size).contains("error"));
    EXPECT_TRUE(ComponentJson::parse(copied).contains("entity"));
    EXPECT_NE(Api::NlsEcsInvoke(0, nullptr, 0, &output, &size), 0);
    const std::string duplicate = "{\"world\":\"0\",\"world\":\"1\"}";
    EXPECT_NE(Api::NlsEcsInvoke(0, duplicate.data(), uint32_t(duplicate.size()), &output, &size), 0);
    const std::string deep = std::string(64, '[') + "0" + std::string(64, ']');
    EXPECT_NE(Api::NlsEcsInvoke(0, deep.data(), uint32_t(deep.size()), &output, &size), 0);
}
}
