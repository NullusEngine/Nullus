#include "Inspector/EditorExtensionRegistration.h"

#include "Inspector/AssetTargetAdapter.h"
#include "Inspector/InspectorRegistry.h"
#include "Inspector/NativeReflectionAdapter.h"
#include "Inspector/ProjectSettingsTargetAdapter.h"

#include <memory>
#include <mutex>

namespace NLS::Editor
{
void EnsureEditorExtensionsRegistered()
{
    static std::once_flag flag;
    std::call_once(flag, []
    {
        auto& registry = InspectorRegistry::Get();
        // Target adapters are the built-in Inspector providers for object,
        // project-settings and asset targets. Custom editor/drawer descriptors
        // still come from generated extension metadata.
        registry.RegisterTargetAdapter(std::make_shared<NativeReflectionAdapter>());
        registry.RegisterTargetAdapter(std::make_shared<ProjectSettingsTargetAdapter>());
        registry.RegisterTargetAdapter(std::make_shared<AssetTargetAdapter>());
        meta_generated::RegisterEditorExtensions_EditorProject(registry);
    });
}
} // namespace NLS::Editor
