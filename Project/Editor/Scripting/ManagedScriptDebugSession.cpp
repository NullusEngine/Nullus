#include "ManagedScriptDebugSession.h"

#include <Scripting/CoreClrScriptBackend.h>

#include <Debug/Logger.h>

#include "Serialization/EditorSerializationManagedBridge.h"
#include "Scripting/EditorScriptBridge.h"

#include <cstdlib>
#include <sstream>
#include <utility>

namespace NLS::Editor
{
namespace
{
std::filesystem::path EnvironmentPath(const char* name)
{
    const auto* value = std::getenv(name);
    return value && *value ? std::filesystem::path(value) : std::filesystem::path{};
}

std::filesystem::path ResolveDotnetRoot(const std::filesystem::path& projectRoot)
{
    const auto dotnet = ManagedScriptBuildService::ResolveRepositoryDotnet(projectRoot);
    if (dotnet != std::filesystem::path("dotnet") && !dotnet.parent_path().empty())
        return dotnet.parent_path();

    for (const char* name : {
        "NLS_DOTNET_ROOT",
        "DOTNET_ROOT_X64",
        "DOTNET_ROOT",
        "DOTNET_ROOT(x86)"})
    {
        if (const auto environment = EnvironmentPath(name); !environment.empty())
            return environment;
    }
    return {};
}

bool DiagnosticsDisabled()
{
    const auto disabled = [](const char* name)
    {
        const auto* value = std::getenv(name);
        return value != nullptr && std::string(value) == "0";
    };
    return disabled("DOTNET_EnableDiagnostics") || disabled("COMPlus_EnableDiagnostics");
}
}

ManagedScriptDebugSession::ManagedScriptDebugSession(
    NLS::Scripting::ScriptRuntime& runtime,
    std::filesystem::path projectRoot,
    std::filesystem::path scriptApiManifest)
    : m_runtime(&runtime)
    , m_projectRoot(std::move(projectRoot))
    , m_scriptApiManifest(std::move(scriptApiManifest))
{
}

void ManagedScriptDebugSession::SetBuildCallbacks(std::function<void()> started,
    std::function<void(const ManagedScriptBuildResult&)> completed)
{
    m_buildStarted = std::move(started);
    m_buildCompleted = std::move(completed);
    if (m_buildFuture.valid() && !m_buildStartNotified && m_buildStarted)
    {
        m_buildStartNotified = true;
        m_buildStarted();
    }
}

bool ManagedScriptDebugSession::StartBuild()
{
    if (!m_runtime || m_projectRoot.empty())
        return false;

    if (m_buildBoundary && !m_buildBoundary())
    {
        m_rebuildRequested = true;
        return true;
    }

    // A file watcher can observe a second save after the worker has finished
    // but before the next Editor tick consumes its future. Apply that result
    // before replacing the future, otherwise the completed build is lost.
    if (m_buildFuture.valid())
    {
        if (IsBuildInProgress())
            return false;
        Poll();
        if (IsBuildInProgress())
            return true;
    }

    m_buildStartNotified = false;
    m_buildFuture = m_buildService.Start({m_projectRoot, {}, {}, "Debug",
        m_scriptApiManifest, m_runtime->GetApi().GetSchemaHashHex()});
    if (m_buildFuture.valid() && m_buildStarted)
    {
        m_buildStartNotified = true;
        m_buildStarted();
    }
    if (m_buildFuture.valid())
        m_buildTask = TryBeginEditorTask("Compile C# scripts", "Building " + m_projectRoot.filename().string());
    m_preparation.state = ManagedDebugPreparationState::Building;
    return m_buildFuture.valid();
}

bool ManagedScriptDebugSession::RequestPrepareForAttach()
{
    if (!m_runtime || m_projectRoot.empty())
    {
        m_preparation.state = ManagedDebugPreparationState::Failed;
        m_preparation.status = NLS::Scripting::ScriptStatus::Error(
            NLS::Scripting::ScriptStatusCode::InvalidArgument,
            "C# debug preparation has no project runtime.");
        return false;
    }
    m_prepareRequested = true;
    m_enabled = true;
    if (DiagnosticsDisabled())
    {
        m_preparation.state = ManagedDebugPreparationState::Failed;
        m_preparation.status = NLS::Scripting::ScriptStatus::Error(
            NLS::Scripting::ScriptStatusCode::BackendUnavailable,
            "CoreCLR diagnostics are disabled by DOTNET_EnableDiagnostics or COMPlus_EnableDiagnostics.");
        return false;
    }
    if (IsBuildInProgress())
    {
        m_preparation.state = ManagedDebugPreparationState::Building;
        return true;
    }
    if (const auto* backend = dynamic_cast<const NLS::Scripting::CoreClrScriptBackend*>(
            m_runtime->GetBackend(NLS::Scripting::ScriptLanguage::CSharp));
        backend != nullptr && backend->GetHost().IsLoaded() && !m_lastBuild.assembly.empty())
    {
        m_preparation.state = ManagedDebugPreparationState::Ready;
        m_preparation.status = NLS::Scripting::ScriptStatus::Ok();
        return true;
    }
    if (!StartBuild())
    {
        m_preparation.state = ManagedDebugPreparationState::Failed;
        m_preparation.status = NLS::Scripting::ScriptStatus::Error(
            NLS::Scripting::ScriptStatusCode::CompilationFailed,
            "Unable to queue the repository-local C# Debug build.");
        return false;
    }
    return true;
}

bool ManagedScriptDebugSession::RequestBuild()
{
    if (!m_enabled || !m_runtime || m_projectRoot.empty())
        return false;
    if (IsBuildInProgress())
    {
        m_rebuildRequested = true;
        return true;
    }
    return StartBuild();
}

bool ManagedScriptDebugSession::IsBuildInProgress() const
{
    if (!m_buildFuture.valid())
        return false;
    return m_buildFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
}

void ManagedScriptDebugSession::Poll()
{
    if ((m_buildFuture.valid() || m_rebuildRequested) && m_buildBoundary && !m_buildBoundary()) return;
    if (!m_buildFuture.valid() && m_rebuildRequested && m_enabled)
    {
        m_rebuildRequested = false;
        (void)StartBuild();
    }
    if (!m_buildFuture.valid() || IsBuildInProgress())
        return;
    auto task = std::exchange(m_buildTask, {});

    // The build runs on a worker; a throw inside it would otherwise escape
    // through the frame loop, which sits outside the editor's startup guard.
    try
    {
        m_lastBuild = m_buildFuture.get();
    }
    catch (const std::exception& exception)
    {
        m_lastBuild = {};
        m_lastBuild.output = std::string("Managed script build threw: ") + exception.what();
        if (m_buildCompleted) m_buildCompleted(m_lastBuild);
        NLS_LOG_ERROR(m_lastBuild.output);
        m_lastStatus = NLS::Scripting::ScriptStatus::Error(
            NLS::Scripting::ScriptStatusCode::Exception,
            m_lastBuild.output);
        task.Finish(EditorTaskState::Failed, m_lastBuild.output);
        return;
    }
    catch (...)
    {
        m_lastBuild = {};
        m_lastBuild.output = "Managed script build threw an unknown exception.";
        if (m_buildCompleted) m_buildCompleted(m_lastBuild);
        NLS_LOG_ERROR(m_lastBuild.output);
        m_lastStatus = NLS::Scripting::ScriptStatus::Error(
            NLS::Scripting::ScriptStatusCode::Exception,
            m_lastBuild.output);
        task.Finish(EditorTaskState::Failed, m_lastBuild.output);
        return;
    }
    if (m_buildCompleted) m_buildCompleted(m_lastBuild);
    if (m_lastBuild.succeeded && m_lastBuild.skippedUpToDate)
    {
        NLS_LOG_INFO("Managed C# build skipped: inputs unchanged since the last successful build.");
    }
    if (!m_lastBuild.succeeded)
    {
        NLS_LOG_ERROR("Managed C# Debug build failed: " + m_lastBuild.output);
        m_lastStatus = NLS::Scripting::ScriptStatus::Error(
            NLS::Scripting::ScriptStatusCode::CompilationFailed,
            "Managed C# Debug build failed. The previous assembly remains active.");
        if (m_prepareRequested)
        {
            m_preparation.state = ManagedDebugPreparationState::Failed;
            m_preparation.status = m_lastStatus;
        }
    }
    else
    {
        if (m_prepareRequested)
            m_preparation.state = ManagedDebugPreparationState::LoadingRuntime;
        // An up-to-date skip reuses the already loaded revision. Reloading the
        // collectible ALC for identical bytes would drop live script state and
        // pay the load cost on every startup.
        const bool alreadyActive = m_lastBuild.skippedUpToDate &&
            !m_lastBuild.assembly.empty() &&
            m_preparation.assembly == m_lastBuild.assembly &&
            m_lastStatus.Succeeded();
        if (alreadyActive)
        {
            NLS_LOG_INFO("Managed C# build skipped; reusing active scripts: " +
                m_lastBuild.assembly.string());
            task.Update("C# scripts already current");
            m_preparation.symbols = m_lastBuild.symbols;
            m_preparation.status = m_lastStatus;
            m_preparation.state = m_prepareRequested
                ? ManagedDebugPreparationState::Ready
                : ManagedDebugPreparationState::Idle;
        }
        else
        {
            task.Update("Loading compiled C# scripts");
            m_lastStatus = ApplyBuild(m_lastBuild);
            if (m_lastStatus.Succeeded())
            {
                NLS_LOG_INFO("Managed C# Debug build activated: " + m_lastBuild.assembly.string());
                m_preparation.assembly = m_lastBuild.assembly;
                m_preparation.symbols = m_lastBuild.symbols;
                m_preparation.status = m_lastStatus;
                m_preparation.state = m_prepareRequested
                    ? ManagedDebugPreparationState::Ready
                    : ManagedDebugPreparationState::Idle;
            }
            else
            {
                NLS_LOG_ERROR("Managed C# Debug build could not activate: " + m_lastStatus.message);
                if (m_prepareRequested)
                {
                    m_preparation.state = ManagedDebugPreparationState::Failed;
                    m_preparation.status = m_lastStatus;
                }
            }
        }
    }

    task.Finish(m_lastStatus.Succeeded() ? EditorTaskState::Succeeded : EditorTaskState::Failed,
        m_lastStatus.Succeeded() ? "C# scripts activated" : m_lastStatus.message);

    // A save that arrived while dotnet was compiling must not be dropped. The
    // next build starts only after the current result has been committed (or
    // rejected), preserving the old assembly on a failed transaction.
    if (m_rebuildRequested && m_enabled)
    {
        m_rebuildRequested = false;
        if (!StartBuild())
            NLS_LOG_WARNING("Managed C# rebuild requested after a source change but could not be queued.");
    }
}

NLS::Scripting::ScriptStatus ManagedScriptDebugSession::ApplyBuild(
    const ManagedScriptBuildResult& result)
{
    if (!m_runtime)
        return NLS::Scripting::ScriptStatus::Error(
            NLS::Scripting::ScriptStatusCode::InvalidArgument,
            "C# debug session has no ScriptRuntime.");
    if (result.assembly.empty() || result.runtimeConfig.empty() || result.symbols.empty())
        return NLS::Scripting::ScriptStatus::Error(
            NLS::Scripting::ScriptStatusCode::AssetNotLoaded,
            "Managed C# Debug build did not produce the DLL, PDB, or runtimeconfig artifacts.");

    const auto dotnetRoot = ResolveDotnetRoot(m_projectRoot);
    auto* backend = dynamic_cast<NLS::Scripting::CoreClrScriptBackend*>(
        m_runtime->GetBackend(NLS::Scripting::ScriptLanguage::CSharp));
    if (!backend)
    {
        auto replacement = std::make_unique<NLS::Scripting::CoreClrScriptBackend>();
        replacement->SetDotnetRoot(dotnetRoot);
        replacement->SetHostArtifacts(result.runtimeConfig, result.assembly);
        const auto status = m_runtime->RegisterBackend(std::move(replacement));
        if (!status.Succeeded() || !m_runtime->IsInitialized())
            return status;
        backend = dynamic_cast<NLS::Scripting::CoreClrScriptBackend*>(
            m_runtime->GetBackend(NLS::Scripting::ScriptLanguage::CSharp));
        if (backend)
        {
            try
            {
                ReloadEditorScripts(*backend, result.assembly);
            }
            catch (const std::exception& exception)
            {
                NLS_LOG_ERROR(std::string("Managed editor script setup threw: ") + exception.what());
            }
        }
        return status;
    }

    backend->SetDotnetRoot(dotnetRoot);
    if (!m_runtime->IsInitialized())
    {
        backend->SetHostArtifacts(result.runtimeConfig, result.assembly);
        return NLS::Scripting::ScriptStatus::Ok();
    }

    const auto reloadStatus = backend->ReloadProjectAssembly(result.assembly, m_runtime->GetApi());
    if (reloadStatus.Succeeded())
    {
        // Editor-script reload is best effort: the runtime assembly is already
        // active, so a failure here must not fail the whole transaction.
        try
        {
            ReloadEditorScripts(*backend, result.assembly);
        }
        catch (const std::exception& exception)
        {
            NLS_LOG_ERROR(std::string("Managed editor script reload threw: ") + exception.what());
        }
        catch (...)
        {
            NLS_LOG_ERROR("Managed editor script reload threw an unknown exception.");
        }
    }
    return reloadStatus;
}

void ManagedScriptDebugSession::ReloadEditorScripts(
    NLS::Scripting::CoreClrScriptBackend& backend,
    const std::filesystem::path& scriptingAssembly)
{
    // Project editor scripts are rebuilt into GameScriptsEditor.dll beside the
    // scripting artifact. Reinstalling the bridge asks the managed editor host
    // to unload the previous collectible context, load the freshly built
    // assembly, and re-register its editors. Without this step an edited,
    // added, or deleted script would keep contributing its old Inspector and
    // windows for the rest of the session.
    const auto managedEditorAssembly = NLS::Editor::ResolveManagedEditorAssembly(scriptingAssembly);
    if (managedEditorAssembly.empty())
        return;

    const auto serialization = NLS::Editor::InstallManagedSerializationBridge(
        backend.GetHost(), managedEditorAssembly);
    if (!serialization.installed)
        NLS_LOG_WARNING("Managed editor serialization bridge was not installed: " + serialization.message);

    const auto editorScriptsAssembly =
        NLS::Editor::ResolveEditorScriptsAssembly(managedEditorAssembly.parent_path());
    const auto result = NLS::Editor::InstallEditorScriptBridge(
        backend.GetHost(),
        managedEditorAssembly,
        editorScriptsAssembly);
    if (result.installed)
        NLS_LOG_INFO("Managed editor scripts reloaded after a script build.");
    else
        NLS_LOG_WARNING("Managed editor scripts were not reloaded: " + result.message);
}
}
