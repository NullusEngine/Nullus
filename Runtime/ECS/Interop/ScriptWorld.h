#pragma once
#include "ECS/Core/World.h"
#include "ECS/Serialization/ComponentCodec.h"

namespace NLS::ECS
{
enum class Operation : uint32_t
{
    DefaultWorld, IsAlive, Create, Destroy, Types, Register, Has, Get, Add, Set,
    Remove, Enable, IsEnabled, Query, Count, ChangeToken
};
enum class Result : int32_t { Ok, InvalidArgument, Unavailable, InvalidHandle, WrongThread, Failed };

// Host-owned binding. The registry retains weak World lifetime tokens and value
// IDs; it never extends World lifetime or retains a VM/managed callback.
class NLS_ECS_API WorldBinding final
{
public:
    using ResourceResolver = ComponentReferenceScope::ResolveResource;
    explicit WorldBinding(World& world, ResourceResolver resources = {});
    ~WorldBinding();
    WorldBinding(const WorldBinding&) = delete;
    WorldBinding& operator=(const WorldBinding&) = delete;
    void RegisterReader(ComponentId type, std::function<ComponentJson(const void*)> reader);
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
NLS_ECS_API std::string EntityId(Entity entity);
NLS_ECS_API Entity ParseEntityId(std::string_view value);
// Output is a value copy. All operations run at an owner-thread structural safe
// point after accepted jobs/queries have joined. Other phases fail explicitly.
NLS_ECS_API ComponentJson Invoke(Operation operation, const ComponentJson& request);

// UTF-8 bytes and fixed-width values only. Output is thread-local and valid until
// the next call on this thread; callers copy it before invoking this API again.
// Failures return a JSON object with an error message. No C++ exception escapes.
extern "C" NLS_ECS_API int32_t NlsEcsInvoke(uint32_t operation, const char* request, uint32_t requestSize,
    const char** response, uint32_t* responseSize) noexcept;
}
