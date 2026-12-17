#include <ECS/Interop/ScriptWorld.h>
#include <Engine/ECS/TransformHierarchy.h>

#if defined(_WIN32)
#define ECS_FIXTURE_EXPORT extern "C" __declspec(dllexport)
#else
#define ECS_FIXTURE_EXPORT extern "C" __attribute__((visibility("default")))
#endif
namespace
{
std::unique_ptr<NLS::ECS::World> world;
std::unique_ptr<NLS::ECS::WorldBinding> binding;
}
ECS_FIXTURE_EXPORT uint64_t FixtureBegin()
{
    binding.reset(); world = std::make_unique<NLS::ECS::World>();
    NLS::Engine::RegisterTransformSystem(*world);
    binding = std::make_unique<NLS::ECS::WorldBinding>(*world);
    binding->RegisterReader(world->GetComponentType<NLS::Engine::WorldTransform>().id, [](const void* pointer) {
        const auto& value = *static_cast<const NLS::Engine::WorldTransform*>(pointer);
        return NLS::ECS::ComponentJson{{"matrix", value.matrix}, {"revision", value.revision}};
    });
    return world->GetId();
}
ECS_FIXTURE_EXPORT void FixtureEnd() { binding.reset(); world.reset(); }
ECS_FIXTURE_EXPORT void FixtureTransforms() { world->Systems().RunPhase(NLS::ECS::SystemPhase::LateUpdate, {}); }
ECS_FIXTURE_EXPORT int32_t FixtureInvoke(uint32_t operation, const char* request, uint32_t size, const char** output, uint32_t* outputSize) noexcept
{ return NLS::ECS::NlsEcsInvoke(operation, request, size, output, outputSize); }
