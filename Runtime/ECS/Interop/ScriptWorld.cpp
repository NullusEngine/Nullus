#include "ScriptWorld.h"
#include "Containers/Map.h"
#include <algorithm>
#include <charconv>
#include <mutex>
#include <thread>
#include <unordered_set>

namespace NLS::ECS
{
namespace
{
constexpr size_t MaxBytes = 1024 * 1024;
constexpr size_t MaxRows = 65536;
constexpr std::string_view ScriptSchemaPrefix = "Nullus.ECS.ScriptJson/1:";
struct Error final : std::runtime_error
{
    Result code;
    Error(Result value, const char* text) : std::runtime_error(text), code(value) {}
};
struct State
{
    World* world = nullptr;
    std::weak_ptr<const void> lifetime;
    std::thread::id owner;
    WorldBinding::ResourceResolver resources;
    std::unordered_map<ComponentId, std::function<ComponentJson(const void*)>> readers;
};
std::mutex& RegistryMutex() { static std::mutex value; return value; }
auto& Registry() { static NLS::Map<uint64_t, std::weak_ptr<State>, NLS::Base::AllocationCategory::Scripting> value; return value; }
uint64_t& Default() { static thread_local uint64_t value = 0; return value; }
template<class T> T Number(std::string_view value)
{
    T result{};
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
        throw Error(Result::InvalidArgument, "Invalid ECS value identifier");
    return result;
}
uint64_t UInt(const ComponentJson& value)
{
    if (value.is_string()) return Number<uint64_t>(value.get_ref<const std::string&>());
    if (!value.is_number_integer() || (!value.is_number_unsigned() && value.get<int64_t>() < 0))
        throw Error(Result::InvalidArgument, "Expected an unsigned ECS integer");
    return value.get<uint64_t>();
}
std::shared_ptr<State> Resolve(uint64_t id)
{
    std::shared_ptr<State> state;
    { std::lock_guard lock(RegistryMutex()); const auto found = Registry().find(id);
      if (found != Registry().end()) state = found->second.lock(); }
    if (!state) throw Error(Result::Unavailable, "ECS World is no longer bound to this script host");
    if (state->owner != std::this_thread::get_id()) throw Error(Result::WrongThread, "ECS scripts require the World owner thread");
    if (state->lifetime.expired() || state->world->IsClosed()) throw Error(Result::Unavailable, "ECS World is closed");
    (void)state->world->GetChangeToken();
    return state;
}
Entity Target(State& state, const ComponentJson& request, bool requireAlive = true)
{
    const auto entity = ParseEntityId(request.at("entity").get<std::string>());
    if (requireAlive && (!state.world->IsAlive(entity) || entity.world != state.world->GetId()))
        throw Error(Result::InvalidHandle, "Stale or foreign ECS Entity");
    return entity;
}
const ComponentTypeInfo& Type(State& state, const ComponentJson& request)
{
    const auto& name = request.at("type").get_ref<const std::string&>();
    const auto* info = state.world->GetRegistry().Find(StableComponentId(name));
    if (!info || info->name != name) throw Error(Result::InvalidArgument, "Unregistered ECS component name");
    return *info;
}
void CheckSchema(const ComponentJson& schema, const ComponentJson& value, size_t depth = 0)
{
    if (depth > 32) throw Error(Result::InvalidArgument, "Script component nesting exceeds 32 levels");
    if (schema.is_object())
    {
        if (!value.is_object() || value.size() != schema.size()) throw Error(Result::InvalidArgument, "Script component fields do not match its registered schema");
        for (const auto& [key, item] : schema.items())
        {
            if (!value.contains(key)) throw Error(Result::InvalidArgument, "Missing script component field");
            CheckSchema(item, value.at(key), depth + 1);
        }
    }
    else if (schema.is_array())
    {
        if (!value.is_array() || value.size() > MaxRows) throw Error(Result::InvalidArgument, "Invalid script component array");
        if (schema.empty() && !value.empty()) throw Error(Result::InvalidArgument, "An array schema needs a prototype element");
        if (!schema.empty()) for (const auto& item : value) CheckSchema(schema.front(), item, depth + 1);
    }
    else if (schema.is_number_float())
    { if (!value.is_number()) throw Error(Result::InvalidArgument, "Expected a script component number"); }
    else if (schema.is_number_integer())
    { if (!value.is_number_integer()) throw Error(Result::InvalidArgument, "Expected a script component integer"); }
    else if (schema.type() != value.type()) throw Error(Result::InvalidArgument, "Script component field type mismatch");
}
struct ScriptValue
{
    ComponentJson data = ComponentJson::object();
    bool operator==(const ScriptValue&) const = default;
};
struct ScriptTag {};
ComponentJson EncodeReferences(const ComponentJson& value, const EntityWriteContext& context)
{
    if (value.is_object() && value.contains("$entity"))
    {
        if (value.size() != 1 || !value.at("$entity").is_string()) throw Error(Result::InvalidArgument, "Invalid script Entity reference");
        return {{"$entity", context.EntityId(ParseEntityId(value.at("$entity").get_ref<const std::string&>()))}};
    }
    auto result = value;
    if (result.is_structured()) for (auto& child : result) child = EncodeReferences(child, context);
    return result;
}
ComponentJson DecodeReferences(const ComponentJson& value, const EntityReadContext& context)
{
    if (value.is_object() && value.contains("$entity"))
    {
        if (value.size() != 1 || !value.at("$entity").is_string()) throw Error(Result::InvalidArgument, "Invalid script Entity reference");
        return {{"$entity", EntityId(context.Resolve(value.at("$entity").get_ref<const std::string&>()))}};
    }
    auto result = value;
    if (result.is_structured()) for (auto& child : result) child = DecodeReferences(child, context);
    return result;
}
ComponentJson Register(State& state, const ComponentJson& request)
{
    const auto name = request.at("name").get<std::string>();
    const auto version = UInt(request.at("version"));
    const auto kind = request.value("kind", "Data");
    if (name.empty() || name.size() > 1024 || name.starts_with("Nullus.") || !version || version > UINT32_MAX)
        throw Error(Result::InvalidArgument, "Script components need a stable game name and nonzero version");
    if (kind != "Data" && kind != "Enableable" && kind != "Tag")
        throw Error(Result::InvalidArgument, "Script component kind must be Data, Enableable or Tag");
    auto defaults = request.value("default", ComponentJson::object());
    if (!defaults.is_object()) throw Error(Result::InvalidArgument, "Script component defaults must be an object");
    ValidateComponentJson(defaults, 32); CheckSchema(defaults, defaults);
    const auto verifyReferences = [&](const auto& self, const ComponentJson& value) -> void {
        if (value.is_object() && value.contains("$entity"))
        {
            if (value.size() != 1 || value.at("$entity") != "") throw Error(Result::InvalidArgument, "Persistent script defaults require empty Entity references");
        }
        else if (value.is_structured()) for (const auto& child : value) self(self, child);
    };
    verifyReferences(verifyReferences, defaults);
    ComponentRegistration registration{name, kind == "Data" ? ComponentKind::Data : kind == "Tag" ? ComponentKind::Tag : ComponentKind::Enableable, uint32_t(version)};
    registration.editorDescription = std::string(ScriptSchemaPrefix) + defaults.dump();
    auto& registry = state.world->GetRegistry();
    if (kind == "Tag")
    {
        if (!defaults.empty()) throw Error(Result::InvalidArgument, "Script tags cannot contain fields");
        const auto& info = registry.RegisterNamed<ScriptTag>(std::move(registration));
        return {{"name", info.name}, {"id", std::to_string(info.id)}};
    }
    const auto& info = registry.RegisterNamed<ScriptValue>(std::move(registration));
    if (!registry.GetCodec(info.id))
    {
        auto codec = std::make_shared<ComponentCodec>();
        codec->encode = [defaults](const void* pointer, const EntityWriteContext& context) {
            const auto& data = static_cast<const ScriptValue*>(pointer)->data;
            const auto& value = data.empty() ? defaults : data;
            CheckSchema(defaults, value); return EncodeReferences(value, context);
        };
        codec->decode = [defaults](void* pointer, const ComponentJson& value, const EntityReadContext& context) {
            ValidateComponentJson(value, 32); CheckSchema(defaults, value);
            static_cast<ScriptValue*>(pointer)->data = DecodeReferences(value, context);
        };
        registry.RegisterCodec(info.id, std::move(codec));
    }
    return {{"name", info.name}, {"id", std::to_string(info.id)}};
}
template<class Function> void Freeze(World& world, Entity entity, Function function)
{
    auto query = world.Query<>();
    query.WithEntities(std::span(&entity, 1));
    query.Each([&](Entity) { function(); });
}
ComponentJson Get(State& state, Entity entity, const ComponentTypeInfo& info)
{
    auto& world = *state.world;
    if (!world.HasComponent(entity, info.id)) throw Error(Result::InvalidArgument, "ECS Entity does not have that component");
    if (info.kind == ComponentKind::Tag) return {{"data", ComponentJson::object()}};
    const auto codec = world.GetRegistry().GetCodec(info.id);
    const auto reader = state.readers.find(info.id);
    if (!codec && reader == state.readers.end()) throw Error(Result::InvalidArgument, "ECS component has no script value codec");
    std::unordered_map<Entity, std::string, EntityHash> entities;
    std::vector<ResourceDependency> dependencies;
    const EntityWriteContext context(entities, dependencies);
    const ComponentReferenceScope references(context, [&](Entity value) {
        if (!world.IsAlive(value)) throw Error(Result::InvalidHandle, "Component contains a stale or foreign Entity reference");
        return EntityId(value);
    });
    QueryDescription description; description.includeDisabled = true; description.entities = {entity};
    description.access.push_back({info.id, false, false}); description.all.push_back(info.id);
    QueryPlan query(world, std::move(description)); ComponentJson data;
    query.ForEachChunk([&](ChunkView& chunk) {
        const auto ids = chunk.Entities();
        for (size_t row = 0; row < ids.size(); ++row) if (chunk.Matches(row))
        {
            const auto* pointer = static_cast<const std::byte*>(chunk.ReadColumn(info.id));
            if (info.kind != ComponentKind::Shared) pointer += row * info.size;
            data = codec ? codec->encode(pointer, context) : reader->second(pointer);
        }
    });
    ValidateComponentJson(data, 32);
    auto resources = ComponentJson::array();
    for (const auto& resource : dependencies) resources.push_back({{"guid", resource.guid}, {"key", resource.subAssetKey}, {"version", resource.hashOrVersion}});
    return {{"data", std::move(data)}, {"resources", std::move(resources)}};
}
void ApplyWrite(State& state, Entity entity, const ComponentTypeInfo& info, const ComponentJson& request, bool add)
{
    auto& world = *state.world;
    const bool exists = world.HasComponent(entity, info.id);
    if (add && exists) throw Error(Result::InvalidArgument, "ECS component already exists");
    if (!add && !exists) throw Error(Result::InvalidArgument, "ECS component does not exist");
    if (info.kind == ComponentKind::Tag)
    { if (add) world.AddComponent(entity, info.id); return; }
    const auto codec = world.GetRegistry().GetCodec(info.id);
    if (!codec || info.transient) throw Error(Result::InvalidArgument, "ECS component is not writable through field codecs");
    auto data = request.value("data", ComponentJson::object());
    if (!request.contains("data") && info.editorDescription.starts_with(ScriptSchemaPrefix))
        data = ComponentJson::parse(info.editorDescription.substr(ScriptSchemaPrefix.size()));
    ValidateComponentJson(data, 32);
    std::unordered_map<std::string, Entity> entities;
    const EntityReadContext context(entities, {});
    const ComponentReferenceScope references(context, [&](std::string_view id) {
        const auto result = ParseEntityId(id);
        if (!world.IsAlive(result) || result.world != world.GetId()) throw Error(Result::InvalidHandle, "Stale or foreign script Entity reference");
        return result;
    }, [&](std::string_view guid, std::string_view key) { return state.resources && state.resources(guid, key); });
    ComponentValue candidate(info);
    Freeze(world, entity, [&] { codec->decode(candidate.Data(), data, context); });
    if (add) world.AddComponent(entity, info.id, candidate.Data());
    else world.SetComponent(entity, info.id, candidate.Data());
}
ComponentJson Query(State& state, const ComponentJson& request, bool countOnly)
{
    QueryDescription description; description.includeDisabled = request.value("includeDisabled", false);
    const auto types = [&](const char* name, auto& output) {
        if (!request.contains(name)) return;
        const auto& array = request.at(name);
        if (!array.is_array() || array.size() > 64) throw Error(Result::InvalidArgument, "Invalid ECS query filter");
        for (const auto& type : array) output.push_back(Type(state, {{"type", type}}).id);
    };
    types("all", description.all); types("any", description.any); types("none", description.none);
    types("enabled", description.enabled); types("disabled", description.disabled);
    if (request.contains("changed"))
    {
        const auto& changed = request.at("changed");
        if (!changed.is_array() || changed.size() > 64) throw Error(Result::InvalidArgument, "Invalid ECS changed filter");
        for (const auto& entry : changed)
        {
            const auto id = Type(state, entry).id;
            description.changed.push_back({id, {state.world->GetId(), UInt(entry.at("version"))}});
            description.access.push_back({id, false, false});
        }
    }
    QueryPlan query(*state.world, std::move(description));
    if (countOnly) return {{"count", std::to_string(query.Count())}};
    const auto limit = request.contains("limit") ? UInt(request.at("limit")) : 4096;
    const auto offset = request.contains("offset") ? UInt(request.at("offset")) : 0;
    if (!limit || limit > MaxRows) throw Error(Result::InvalidArgument, "ECS query limit must be 1..65536");
    auto entities = ComponentJson::array(); size_t index = 0;
    query.ForEachChunk([&](ChunkView& chunk) {
        const auto values = chunk.Entities();
        for (size_t row = 0; row < values.size(); ++row) if (chunk.Matches(row))
        { if (index++ >= offset && entities.size() < limit) entities.push_back(EntityId(values[row])); }
    });
    return {{"entities", std::move(entities)}, {"count", std::to_string(index)}};
}
}
struct WorldBinding::Impl { std::shared_ptr<State> state; uint64_t previous = 0; };
WorldBinding::WorldBinding(World& world, ResourceResolver resources) : m_impl(std::make_unique<Impl>())
{
    (void)world.GetChangeToken();
    auto state = std::make_shared<State>(); state->world = &world; state->lifetime = world.GetLifetime();
    state->owner = std::this_thread::get_id(); state->resources = std::move(resources);
    std::lock_guard lock(RegistryMutex());
    std::erase_if(Registry(), [](const auto& entry) { return entry.second.expired(); });
    if (const auto existing = Registry().find(world.GetId()); existing != Registry().end() && !existing->second.expired())
        throw Error(Result::InvalidArgument, "ECS World already has a script binding");
    Registry()[world.GetId()] = state; m_impl->state = std::move(state);
    m_impl->previous = Default(); Default() = world.GetId();
}
WorldBinding::~WorldBinding()
{
    const auto& state = m_impl->state;
    if (state->owner != std::this_thread::get_id()) std::terminate();
    std::lock_guard lock(RegistryMutex());
    // World may already be destroyed. Numeric identity and the weak token suffice.
    for (auto found = Registry().begin(); found != Registry().end(); ++found)
        if (found->second.lock() == state) { if (Default() == found->first) Default() = m_impl->previous; Registry().erase(found); break; }
}
void WorldBinding::RegisterReader(ComponentId type, std::function<ComponentJson(const void*)> reader)
{
    const auto& state = m_impl->state;
    if (state->owner != std::this_thread::get_id() || state->lifetime.expired()) throw Error(Result::Unavailable, "Invalid script World binding");
    (void)state->world->GetChangeToken(); (void)state->world->GetRegistry().Get(type);
    if (!reader || state->readers.contains(type)) throw Error(Result::InvalidArgument, "Duplicate or empty ECS value reader");
    state->readers.emplace(type, std::move(reader));
}
std::string EntityId(Entity entity)
{ return entity == Entity{} ? std::string{} : std::to_string(entity.world) + ":" + std::to_string(entity.index) + ":" + std::to_string(entity.generation); }
Entity ParseEntityId(std::string_view value)
{
    if (value.empty()) return {};
    const auto first = value.find(':'), second = value.find(':', first == value.npos ? first : first + 1);
    if (first == value.npos || second == value.npos) throw Error(Result::InvalidArgument, "Invalid ECS Entity identifier");
    const Entity result{Number<uint64_t>(value.substr(0, first)), Number<uint32_t>(value.substr(first + 1, second - first - 1)), Number<uint32_t>(value.substr(second + 1))};
    if (!result.IsValid()) throw Error(Result::InvalidArgument, "Invalid ECS Entity fields");
    return result;
}
ComponentJson Invoke(Operation operation, const ComponentJson& request)
{
    if (!request.is_object()) throw Error(Result::InvalidArgument, "ECS script request must be an object");
    ValidateComponentJson(request, 32);
    if (operation > Operation::ChangeToken) throw Error(Result::InvalidArgument, "Unknown ECS script operation");
    const auto id = request.contains("world") ? UInt(request.at("world")) : Default();
    if (operation == Operation::DefaultWorld)
    { if (!id) return {{"world", "0"}}; (void)Resolve(id); return {{"world", std::to_string(id)}}; }
    std::shared_ptr<State> state;
    try { state = Resolve(id); }
    catch (const Error& error) { if (operation == Operation::IsAlive && error.code == Result::Unavailable) return {{"alive", false}}; throw; }
    auto& world = *state->world;
    switch (operation)
    {
    case Operation::IsAlive: return {{"alive", world.IsAlive(Target(*state, request, false))}};
    case Operation::Create: return {{"entity", EntityId(world.CreateEntity())}};
    case Operation::Destroy: world.DestroyEntity(Target(*state, request)); return ComponentJson::object();
    case Operation::Register: return Register(*state, request);
    case Operation::Types: {
        auto result = ComponentJson::array();
        for (const auto* info : world.GetRegistry().GetTypes()) result.push_back({{"name", info->name}, {"id", std::to_string(info->id)},
            {"version", info->version}, {"kind", uint32_t(info->kind)}, {"readable", info->kind == ComponentKind::Tag || bool(world.GetRegistry().GetCodec(info->id)) || state->readers.contains(info->id)},
            {"writable", !info->transient && info->copy && (info->kind == ComponentKind::Tag || bool(world.GetRegistry().GetCodec(info->id)))}});
        return {{"types", std::move(result)}};
    }
    case Operation::Query: return Query(*state, request, false);
    case Operation::Count: return Query(*state, request, true);
    case Operation::ChangeToken: return {{"version", std::to_string(world.GetChangeToken().version)}};
    default: break;
    }
    const auto entity = Target(*state, request); const auto& info = Type(*state, request);
    switch (operation)
    {
    case Operation::Has: return {{"has", world.HasComponent(entity, info.id)}};
    case Operation::Get: return Get(*state, entity, info);
    case Operation::Add: ApplyWrite(*state, entity, info, request, true); return ComponentJson::object();
    case Operation::Set: ApplyWrite(*state, entity, info, request, false); return ComponentJson::object();
    case Operation::Remove: return {{"removed", world.RemoveComponent(entity, info.id)}};
    case Operation::Enable: world.SetEnabled(entity, info.id, request.at("enabled").get<bool>()); return ComponentJson::object();
    case Operation::IsEnabled: return {{"enabled", world.IsEnabled(entity, info.id)}};
    default: throw Error(Result::InvalidArgument, "Invalid ECS operation");
    }
}
extern "C" int32_t NlsEcsInvoke(uint32_t operation, const char* input, uint32_t size, const char** output, uint32_t* outputSize) noexcept
{
    struct Buffer { bool active = false; std::string value; };
    static thread_local Buffer buffer;
    if (!output || !outputSize) return int32_t(Result::InvalidArgument);
    *output = nullptr; *outputSize = 0;
    if (buffer.active) return int32_t(Result::Failed);
    buffer.active = true;
    struct Reset { bool& active; ~Reset() { active = false; } } reset{buffer.active};
    Result result = Result::Ok;
    try
    {
        if (!input || !size || size > MaxBytes) throw Error(Result::InvalidArgument, "ECS request byte limit exceeded");
        std::vector<std::unordered_set<std::string>> keys;
        const auto request = ComponentJson::parse(input, input + size, [&](int depth, ComponentJson::parse_event_t event, ComponentJson& value) {
            if (depth > 32) throw Error(Result::InvalidArgument, "ECS request nesting exceeds 32 levels");
            if (event == ComponentJson::parse_event_t::object_start) keys.emplace_back();
            else if (event == ComponentJson::parse_event_t::object_end) keys.pop_back();
            else if (event == ComponentJson::parse_event_t::key && !keys.back().insert(value.get<std::string>()).second)
                throw Error(Result::InvalidArgument, "Duplicate ECS request field");
            return true;
        });
        buffer.value = Invoke(Operation(operation), request).dump();
        if (buffer.value.size() > MaxBytes) throw Error(Result::InvalidArgument, "ECS response byte limit exceeded; use pagination");
    }
    catch (const Error& error) { result = error.code; try { buffer.value = ComponentJson{{"error", error.what()}}.dump(); } catch (...) { buffer.value.clear(); } }
    catch (const std::exception& error) { result = Result::InvalidArgument; try { buffer.value = ComponentJson{{"error", error.what()}}.dump(); } catch (...) { buffer.value.clear(); } }
    catch (...) { result = Result::Failed; buffer.value.clear(); }
    *output = buffer.value.data(); *outputSize = uint32_t(buffer.value.size());
    return int32_t(result);
}
}
