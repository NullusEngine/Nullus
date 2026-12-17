#include "EditorAutomationModule.h"
#include "EditorAiBridge.h"
#include "EditorReadiness.h"
#include "NativeSceneReadSource.h"
#include <ServiceLocator.h>
#include <Core/Context.h>
#include <Core/EditorActions.h>
#include <Debug/ProjectDebugWorkspace.h>
#include <Debug/Logger.h>
#include <UI/Text/UIFontTextShaper.h>
#include <cstdlib>

namespace NLS::Editor
{
std::unique_ptr<EditorAutomationModule> EditorAutomationModule::CreateIfEnabled(Context&context)
{
    const char* path=std::getenv("NULLUS_EDITOR_BRIDGE_CONFIG");if(!path||!*path)return {};
    try{return std::unique_ptr<EditorAutomationModule>(new EditorAutomationModule(context));}
    catch(const Failure&error){NLS_LOG_WARNING("[AI Bridge] Disabled: "+error.code);}
    catch(...){NLS_LOG_WARNING("[AI Bridge] Disabled: invalid local configuration");}return {};
}
EditorAutomationModule::EditorAutomationModule(Context&context):m_context(context)
{
    auto config=ReadBridgeConfiguration(std::getenv("NULLUS_EDITOR_BRIDGE_CONFIG"));
    auto identity=ProcessIdentity(NLS::Editor::ComputeProjectId(context.projectFilePath.empty()?context.projectPath:context.projectFilePath));
    auto source=std::make_shared<NativeSceneReadSource>([&context]{return context.sceneManager.GetCurrentScene();},[]{
        EditorReadSelection selection;
        if(NLS::Core::ServiceLocator::Contains<EditorActions>()){
            const auto& actions=NLS::Core::ServiceLocator::Get<EditorActions>();
            selection.objects=actions.GetSelectedGameObjects();selection.active=actions.GetActiveGameObject();
        }
        return selection;
    });
    auto reads=std::make_shared<EditorSceneQueries>(std::move(source));
    m_bridge=std::make_unique<EditorAiBridge>(std::move(config),std::move(identity),std::move(reads));NLS_LOG_INFO("[AI Bridge] Enabled; awaiting authenticated Host pairing");
}
EditorAutomationModule::~EditorAutomationModule()=default;
void EditorAutomationModule::Tick()
{
    const auto resources=GetSceneLoadRendererResourceReadinessSnapshot();
    const bool project=!m_context.projectPath.empty(),services=m_context.driver&&m_context.device&&m_context.window;
    const bool scene=m_context.sceneManager.GetCurrentScene()!=nullptr,renderer=m_context.IsSceneRenderingAvailable(),window=m_context.IsEditorWindowShown();
    // EditorUiOverlayPresenter pumps/publishes the atlas binding on this same
    // owner thread after consuming render-thread upload completion messages.
    const bool fonts=NLS::UI::HasUiFontAtlasTextureId();
    m_bridge->Tick(BuildEditorReadiness({m_bridge->Connected(),project,services,scene,renderer,window,resources.HasPendingResources(),resources.HasBlockingResources(),fonts,resources.pendingTaskCount+resources.pendingTextureLoadCount}));
}
}
