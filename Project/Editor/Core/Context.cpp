#include <Cook/ModelCooker.h>
#include "Engine/Assets/GpuAssetLoaders.h"
#include "Core/Filesystem/FileSystem.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include <filesystem>

#include <UI/Text/UIFontAtlas.h>
#include <Core/Modules/ModuleServices.h>
#include <Jobs/JobSystem.h>
#include <TaskGraph/TaskGraphSystem.h>
#include <Rendering/Context/RenderingThreadSystem.h>
#include <Json/json.hpp>

#include <fstream>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <thread>

#include <Core/ServiceLocator.h>
#include <UI/Documents/UIDocumentResourceResolver.h>
#include <Engine/UI/UIDocumentRuntimeResolver.h>
#include <UI/Documents/UIDocumentSourceResolver.h>
#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactDatabasePatch.h"
#include "Rendering/Assets/DistanceFieldArtifact.h"
#include "Assets/AssetBrowserPresentation.h"
#include "Assets/BuiltInScriptRegistry.h"
#include "Assets/ScriptAssetUtility.h"
#include <Debug/Logger.h>
#include <chrono>
#include "Windowing/Settings/DeviceSettings.h"
#include "Assets/AssetDatabase.h"
#include "Assets/EditorAssetDatabase.h"
#include "Assets/EditorAssetPath.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Core/Context.h"
#include "Core/EditorFrameLatency.h"
#include "Core/EditorLogDirectory.h"
#include "Core/EditorSplashScreen.h"
#include "Core/EditorProgressTargets.h"
#include "Platform/Process/Process.h"
#include "Platform/Utils/PlatformFileSystem.h"
#include "Profiling/Profiler.h"
#include "Rendering/BaseSceneRenderer.h"
#include "Rendering/SceneRenderStoreRegistry.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/Settings/GraphicsBackendUtils.h"
#include "Rendering/Tooling/RenderDocEnvironment.h"
#include "Settings/EditorSettings.h"
#include <Settings/ProjectLaunchOptions.h>
#include "Settings/EditorSettingsPersistence.h"
#include "Settings/TagLayerSettings.h"
#include "Utils/PathParser.h"
#include <Scripting/ScriptComponent.h>
#include <Scripting/CoreClrScriptBackend.h>
#include <Scripting/ScriptRuntimeSetup.h>

#include "Scripting/EditorScriptBridge.h"
#include "Scripting/ManagedScriptDebugSession.h"
#include "Serialization/EditorSerializationManagedBridge.h"
#include "Debug/ExternalCodeEditor.h"
#include "Debug/ProjectDebugWorkspace.h"
#include "Debug/EditorDebugEndpoint.h"

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <commctrl.h>
    #pragma comment(lib, "Comctl32.lib")
#endif

using namespace NLS::Core;
namespace NLS::Editor
{
namespace
{
    void BindScriptComponentToRuntime(
        NLS::Engine::Component* component,
        NLS::Scripting::ScriptRuntime& runtime,
        const std::filesystem::path& projectAssetsFolder)
    {
        if (auto* script = dynamic_cast<NLS::Scripting::ScriptComponent*>(component))
        {
            // Scene files intentionally persist only AssetId/type data.  Fill
            // the transient source fields before Play invokes Awake.
            const auto& serializedAsset = script->GetScriptAsset();
            if (serializedAsset.assetId.IsValid() && serializedAsset.sourceText.empty())
            {
                bool resolved = false;
                for (auto& imported : NLS::Editor::FindProjectScriptAssets(projectAssetsFolder))
                {
                    if (imported.assetId == serializedAsset.assetId)
                    {
                        script->ResolveScriptAsset(std::move(imported));
                        resolved = true;
                        break;
                    }
                }
                if (!resolved)
                {
                    if (const auto* builtIn = NLS::Editor::BuiltInScriptRegistry::FindByAssetId(serializedAsset.assetId))
                        script->ResolveScriptAsset(builtIn->asset);
                }
            }
            script->SetRuntime(&runtime);
        }
    }

    void BindScriptComponentsToRuntime(
        NLS::Engine::Scene* scene,
        NLS::Scripting::ScriptRuntime& runtime,
        const std::filesystem::path& projectAssetsFolder)
    {
        if (!scene)
            return;
        for (auto* gameObject : scene->GetGameObjects())
        {
            if (!gameObject)
                continue;
            for (const auto& component : gameObject->GetComponents())
                BindScriptComponentToRuntime(component.get(), runtime, projectAssetsFolder);
        }
    }

    constexpr const char* kEditorRuntimeAssetTargetPlatform = "editor";

    std::string EnsureTrailingPathSeparator(const std::filesystem::path& path)
    {
        auto text = path.lexically_normal().string();
        if (!text.empty() && text.back() != '\\' && text.back() != '/')
            text += Utils::PathParser::Separator();
        return text;
    }

#ifdef _WIN32
    constexpr wchar_t kNativeProgressWindowClassName[] = L"NullusNativeProgressDialog";
    constexpr UINT_PTR kProgressCancelButtonId = 1001u;
    constexpr UINT kProgressApplyStateMessage = WM_APP + 1;
    constexpr UINT kProgressCloseMessage = WM_APP + 2;

    std::wstring ToWideString(const std::string& value)
    {
        if (value.empty())
            return {};

        const int wideLength = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
        if (wideLength <= 0)
            return std::wstring(value.begin(), value.end());

        std::wstring result(static_cast<size_t>(wideLength), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, result.data(), wideLength);
        if (!result.empty() && result.back() == L'\0')
            result.pop_back();
        return result;
    }

    LRESULT CALLBACK NativeProgressDialogProc(HWND windowHandle, UINT message, WPARAM wParam, LPARAM lParam);

    RECT ResolveProgressDialogMonitorBounds()
    {
        RECT workArea {};
        HMONITOR monitor = nullptr;
        if (const HWND foregroundWindow = GetForegroundWindow(); foregroundWindow != nullptr)
            monitor = MonitorFromWindow(foregroundWindow, MONITOR_DEFAULTTONEAREST);

        if (monitor == nullptr)
        {
            POINT cursorPosition {};
            if (GetCursorPos(&cursorPosition))
                monitor = MonitorFromPoint(cursorPosition, MONITOR_DEFAULTTONEAREST);
        }

        if (monitor == nullptr)
        {
            monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        }

        MONITORINFO monitorInfo {};
        monitorInfo.cbSize = sizeof(monitorInfo);
        if (monitor != nullptr && GetMonitorInfoW(monitor, &monitorInfo))
            return monitorInfo.rcMonitor;

        workArea.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
        workArea.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        workArea.right = workArea.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
        workArea.bottom = workArea.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (workArea.right <= workArea.left || workArea.bottom <= workArea.top)
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);

        return workArea;
    }

    void CenterProgressDialogWindow(HWND windowHandle)
    {
        if (windowHandle == nullptr)
            return;

        RECT windowRect {};
        if (!GetWindowRect(windowHandle, &windowRect))
            return;

        const int windowWidth = windowRect.right - windowRect.left;
        const int windowHeight = windowRect.bottom - windowRect.top;
        if (windowWidth <= 0 || windowHeight <= 0)
            return;

        RECT monitorBounds = ResolveProgressDialogMonitorBounds();
        if (monitorBounds.right - monitorBounds.left < windowWidth)
            monitorBounds.right = monitorBounds.left + windowWidth;
        if (monitorBounds.bottom - monitorBounds.top < windowHeight)
            monitorBounds.bottom = monitorBounds.top + windowHeight;

        const int x = monitorBounds.left + ((monitorBounds.right - monitorBounds.left) - windowWidth) / 2;
        const int y = monitorBounds.top + ((monitorBounds.bottom - monitorBounds.top) - windowHeight) / 2;
        SetWindowPos(
            windowHandle,
            HWND_TOPMOST,
            x,
            y,
            0,
            0,
            SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }

    using SetThreadDpiAwarenessContextFn = DPI_AWARENESS_CONTEXT (WINAPI*)(DPI_AWARENESS_CONTEXT);

    SetThreadDpiAwarenessContextFn ResolveSetThreadDpiAwarenessContext()
    {
        const HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32 == nullptr)
            return nullptr;

        return reinterpret_cast<SetThreadDpiAwarenessContextFn>(
            GetProcAddress(user32, "SetThreadDpiAwarenessContext"));
    }
#endif

    bool ShouldShowNativeTaskProgress(const NLS::Editor::ImportProgressEvent& event)
    {
        return event.targetPlatform != NLS::Editor::kRendererResourceResolutionTargetPlatform &&
            event.targetPlatform != NLS::Editor::kSceneLoadRendererResourceResolutionTargetPlatform;
    }

    std::optional<EditorRuntimeManifestSnapshot> LoadEditorRuntimeManifestSnapshot(
        const std::filesystem::path& projectRoot,
        const bool cacheRuntimeDependencies,
        EditorRuntimeAssetDatabaseLoadStats* stats = nullptr)
    {
#if defined(NLS_ENABLE_TEST_HOOKS)
        if (stats != nullptr)
            *stats = {};
#else
        (void)cacheRuntimeDependencies;
        (void)stats;
#endif
        const auto snapshotBegin = std::chrono::steady_clock::now();
        NLS::Core::ImportedAssetDB artifactDatabase;
        const auto databasePath = NLS::Core::ArtifactDatabasePathForProject(projectRoot);
        {
            std::lock_guard databaseLock(NLS::Core::ArtifactDatabasePathMutex(databasePath));
            if (!artifactDatabase.Load(databasePath))
                return std::nullopt;
        }

        const auto databaseLoadedAt = std::chrono::steady_clock::now();

        NLS::Engine::RuntimeAssetManifest manifest;
        manifest.schemaVersion = 1u;
        manifest.targetPlatform = kEditorRuntimeAssetTargetPlatform;
        struct SourceRuntimeAssets
        {
            std::optional<NLS::Core::ArtifactManifest> manifest;
            std::vector<NLS::Engine::RuntimeAssetRef> dependencies;
        };
        std::unordered_map<NLS::Core::AssetId, SourceRuntimeAssets> sourceAssets;
        std::unordered_map<NLS::Core::AssetId, std::string> sourcePlatforms;
        std::vector<NLS::Core::AssetId> sourceOrder;
        std::vector<const NLS::Core::ArtifactDatabaseRecord*> acceptedRecords;

        artifactDatabase.VisitRecords([&](const NLS::Core::ArtifactDatabaseRecord& record)
        {
            if (record.status != NLS::Core::ArtifactRecordStatus::UpToDate ||
                !NLS::Engine::IsRuntimeAssetPlatformCompatible(record.artifactType,record.targetPlatform,kEditorRuntimeAssetTargetPlatform) ||
                record.artifactPath.empty())
            {
                return;
            }

            if (sourceAssets.try_emplace(record.sourceAssetId).second)
            {
                sourceOrder.push_back(record.sourceAssetId);
                sourcePlatforms.emplace(record.sourceAssetId, record.targetPlatform);
            }
            acceptedRecords.push_back(&record);
        });

        // Per-source manifest and dependency builds are independent reads of the
        // loaded database; run them in parallel chunks, then assemble entries
        // serially below so record order (and therefore entry order) is unchanged.
        struct SourceBuildCounts
        {
            size_t manifestBuilds = 0u;
            size_t dependencyBuilds = 0u;
        };
        std::vector<SourceBuildCounts> buildCounts;
        {
            constexpr size_t kParallelBuildThreshold = 32u;
            if (sourceOrder.size() < kParallelBuildThreshold)
            {
                SourceBuildCounts counts;
                for (size_t index = 0u; index < sourceOrder.size(); ++index)
                {
                    const auto sourceId = sourceOrder[index];
                    auto& slot = sourceAssets[sourceId];
                    slot.manifest = artifactDatabase.BuildManifestForSource(
                        sourceId,
                        sourcePlatforms[sourceId]);
                    ++counts.manifestBuilds;
                }
                buildCounts.push_back(counts);
            }
            else
            {
                const size_t workerCount = std::min<size_t>(
                    8u,
                    std::max<size_t>(1u, std::thread::hardware_concurrency() / 2u));
                const size_t chunkSize = (sourceOrder.size() + workerCount - 1u) / workerCount;
                buildCounts.resize(workerCount);
                std::vector<std::future<void>> pending;
                pending.reserve(workerCount);
                for (size_t begin = 0u; begin < sourceOrder.size(); begin += chunkSize)
                {
                    const size_t end = std::min(begin + chunkSize, sourceOrder.size());
                    const size_t slotIndex = pending.size();
                    pending.push_back(std::async(std::launch::async, [&, begin, end, slotIndex]
                    {
                        SourceBuildCounts counts;
                        for (size_t index = begin; index < end; ++index)
                        {
                            const auto sourceId = sourceOrder[index];
                            auto& slot = sourceAssets[sourceId];
                            slot.manifest = artifactDatabase.BuildManifestForSource(
                                sourceId,
                                sourcePlatforms[sourceId]);
                            ++counts.manifestBuilds;
                        }
                        buildCounts[slotIndex] = counts;
                    }));
                }
                for (auto& task : pending)
                    task.get();
            }
        }
#if defined(NLS_ENABLE_TEST_HOOKS)
        if (stats != nullptr)
        {
            for (const auto& counts : buildCounts)
            {
                stats->sourceManifestBuildCount += counts.manifestBuilds;
                stats->runtimeDependencyBuildCount += counts.dependencyBuilds;
            }
        }
#endif

        // Dependency resolution is shared with the runtime manifest builder so
        // editor snapshots and player builds resolve references identically.
        NLS::Engine::RuntimeManifestBuilder dependencyBuilder;
        for (const auto& sourceId : sourceOrder)
        {
            const auto& slot = sourceAssets[sourceId];
            if (slot.manifest.has_value())
                dependencyBuilder.AddArtifactManifest(*slot.manifest);
        }
        if (cacheRuntimeDependencies)
        {
            for (const auto& sourceId : sourceOrder)
            {
                auto& slot = sourceAssets[sourceId];
                if (!slot.manifest.has_value())
                    continue;
                slot.dependencies = dependencyBuilder.ResolveDependencies(
                    *slot.manifest, kEditorRuntimeAssetTargetPlatform);
#if defined(NLS_ENABLE_TEST_HOOKS)
                if (stats != nullptr)
                    ++stats->runtimeDependencyBuildCount;
#endif
            }
        }

        for (const auto* record : acceptedRecords)
        {
            auto& sourceState = sourceAssets[record->sourceAssetId];
            if (!sourceState.manifest.has_value())
                continue;
            const auto& dependencies = cacheRuntimeDependencies
                ? sourceState.dependencies
                : dependencyBuilder.ResolveDependencies(
                      *sourceState.manifest, kEditorRuntimeAssetTargetPlatform);
#if defined(NLS_ENABLE_TEST_HOOKS)
            if (!cacheRuntimeDependencies && stats != nullptr)
                ++stats->runtimeDependencyBuildCount;
#endif

            const auto entryAssetId = record->artifactSourceAssetId.IsValid()
                ? record->artifactSourceAssetId
                : record->sourceAssetId;

            manifest.entries.push_back({
                entryAssetId,
                record->subAssetKey,
                record->artifactType,
                record->loaderId,
                record->artifactPath,
                record->contentHash,
                dependencies,
                record->codecId,
                record->subAssetKey == record->primarySubAssetKey,
                record->sourcePath
            });

            if (record->primarySubAssetKey == record->subAssetKey)
            {
                NLS::Engine::RuntimeAssetRef root {record->sourceAssetId, record->subAssetKey};
                if (std::find(manifest.roots.begin(), manifest.roots.end(), root) == manifest.roots.end())
                    manifest.roots.push_back(std::move(root));
            }
        }

        EditorRuntimeManifestSnapshot result;
        result.manifest = std::move(manifest);
        for (auto& [id, source] : sourceAssets)
            if (source.manifest)
                result.distanceFieldManifests.push_back(std::move(*source.manifest));
        NLS_LOG_INFO("[Startup] RuntimeManifestSnapshot databaseLoadMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(databaseLoadedAt - snapshotBegin).count()) + " snapshotBuildMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - databaseLoadedAt).count()));
        return result;
    }

    std::future<std::optional<EditorRuntimeManifestSnapshot>> StartRuntimeManifestRead(
        const std::filesystem::path& root)
    {
        return std::async(std::launch::async, [root]
                          {
            NLS_PROFILE_REGISTER_THREAD("Editor Runtime Manifest");
            return LoadEditorRuntimeManifestSnapshot(root, true); });
    }

    NLS::Engine::RuntimeAssetDatabase CreateEditorRuntimeAssetDatabase(
        EditorRuntimeManifestSnapshot snapshot, const std::filesystem::path& projectRoot)
    {
        auto database = NLS::Engine::RuntimeAssetDatabase(std::move(snapshot.manifest));
        // Register only after the snapshot has been accepted on the editor thread.
        for (const auto& manifest : snapshot.distanceFieldManifests)
            NLS::Render::RegisterDistanceFieldManifest(manifest, projectRoot / "Library" / "Artifacts");
        return database;
    }

    std::optional<NLS::Engine::RuntimeAssetDatabase> LoadEditorRuntimeAssetDatabase(
        const std::filesystem::path& projectRoot,
        const bool cacheRuntimeDependencies,
        EditorRuntimeAssetDatabaseLoadStats* stats = nullptr)
    {
        auto snapshot = LoadEditorRuntimeManifestSnapshot(projectRoot, cacheRuntimeDependencies, stats);
        if (!snapshot)
            return std::nullopt;
        return CreateEditorRuntimeAssetDatabase(std::move(*snapshot), projectRoot);
    }

	bool ResolveEditorLightGridEnabled(const std::filesystem::path& projectPath)
	{
		NLS::Editor::EditorSettingsRegistry registry;
		NLS::Editor::EditorSettings::RegisterSettingObjects(registry);
		NLS::Editor::EditorSettingsPersistence::Load(
			NLS::Editor::EditorSettingsPersistence::UserSettingsPath(),
			registry);
		return NLS::Editor::EditorSettings::GetRenderingSettingsObject().enableLightGrid;
	}

	Render::EGraphicsBackend ResolveGraphicsBackend(NLS::Filesystem::IniFile&)
	{
		const auto& backend = NLS::Editor::EditorSettings::GetGraphicsSettingsObject().graphicsBackend;
		if (!backend.empty())
		{
			return Render::ParseGraphicsBackendOrDefault(
				backend, Render::GetPhase1RequiredRuntimeBackend());
		}

		return Render::GetPhase1RequiredRuntimeBackend();
	}

	Render::EGraphicsBackend ResolveEditorGraphicsBackend(NLS::Filesystem::IniFile& projectSettings,
        std::optional<Render::EGraphicsBackend> backendOverride = std::nullopt)
	{
		if (backendOverride.has_value())
		{
			NLS_LOG_INFO("Using command-line backend override: " + std::string(Render::ToString(backendOverride.value())));
			return backendOverride.value();
		}
		return ResolveGraphicsBackend(projectSettings);
	}

}

#if defined(NLS_ENABLE_TEST_HOOKS)
std::optional<NLS::Engine::RuntimeAssetDatabase>
LoadEditorRuntimeAssetDatabaseForTesting(
    const std::filesystem::path& projectRoot,
    const bool cacheRuntimeDependencies,
    EditorRuntimeAssetDatabaseLoadStats* stats)
{
    return LoadEditorRuntimeAssetDatabase(projectRoot, cacheRuntimeDependencies, stats);
}
#endif

class NativeProgressDialog final
{
public:
    NativeProgressDialog()
    {
#ifdef _WIN32
        m_thread = std::thread([this]
        {
            NLS_PROFILE_REGISTER_THREAD("Editor Progress Dialog");
            RunDialogThread();
        });

        std::unique_lock lock(m_mutex);
        m_readyCondition.wait(lock, [this]
        {
            return m_ready;
        });
#endif
    }

    ~NativeProgressDialog()
    {
        Close();
    }

    void Update(
        const std::string& label,
        const float normalizedProgress,
        std::function<void()> cancelHandler = {},
        void* ownerWindowHandle = nullptr,
        const bool blockOwnerWindow = false)
    {
#ifdef _WIN32
        {
            std::lock_guard lock(m_mutex);
            m_label = label;
            m_progress = std::clamp(normalizedProgress, 0.0f, 1.0f);
            m_cancelHandler = std::move(cancelHandler);
            if (ownerWindowHandle != nullptr)
                m_ownerWindowHandle = static_cast<HWND>(ownerWindowHandle);
            m_blockOwnerWindow = blockOwnerWindow && m_ownerWindowHandle != nullptr;
            m_dirty = true;
        }

        if (const HWND windowHandle = GetWindowHandle(); windowHandle != nullptr)
            PostMessageW(windowHandle, kProgressApplyStateMessage, 0, 0);
#else
        (void)label;
        (void)normalizedProgress;
        (void)cancelHandler;
        (void)ownerWindowHandle;
        (void)blockOwnerWindow;
#endif
    }

    bool IsAvailable() const
    {
#ifdef _WIN32
        return m_available.load();
#else
        return false;
#endif
    }

    void Close()
    {
#ifdef _WIN32
        RequestClose();
        if (m_thread.joinable())
            m_thread.join();
#endif
    }

    void RequestClose()
    {
#ifdef _WIN32
        bool expected = false;
        if (!m_closeRequested.compare_exchange_strong(expected, true))
            return;

        RestoreOwnerWindow();

        NLS_LOG_INFO("Native progress dialog close requested.");
        const HWND windowHandle = GetWindowHandle();
        if (windowHandle != nullptr)
        {
            SendMessageW(windowHandle, kProgressCloseMessage, 0, 0);
        }
        else if (m_threadId != 0)
        {
            PostThreadMessageW(m_threadId, WM_QUIT, 0, 0);
        }
#endif
    }

private:
#ifdef _WIN32
public:
    void RequestCancel()
    {
        std::function<void()> cancelHandler;
        {
            std::lock_guard lock(m_mutex);
            cancelHandler = m_cancelHandler;
        }

        if (cancelHandler)
            cancelHandler();

        {
            std::lock_guard lock(m_mutex);
            m_label = "Cancelling...";
            m_cancelHandler = {};
            m_dirty = true;
        }

        if (const HWND windowHandle = GetWindowHandle(); windowHandle != nullptr)
            PostMessageW(windowHandle, kProgressApplyStateMessage, 0, 0);
    }

private:
    void RunDialogThread()
    {
        m_threadId = GetCurrentThreadId();
        DPI_AWARENESS_CONTEXT previousDpiAwarenessContext = nullptr;
        if (const auto setThreadDpiAwarenessContext = ResolveSetThreadDpiAwarenessContext())
            previousDpiAwarenessContext =
                setThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

        INITCOMMONCONTROLSEX controls {};
        controls.dwSize = sizeof(controls);
        controls.dwICC = ICC_PROGRESS_CLASS;
        InitCommonControlsEx(&controls);

        WNDCLASSEXW windowClass {};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = NativeProgressDialogProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        windowClass.lpszClassName = kNativeProgressWindowClassName;
        RegisterClassExW(&windowClass);

        constexpr int clientWidth = 520;
        constexpr int clientHeight = 156;
        constexpr DWORD windowStyle = WS_CAPTION | WS_POPUP;
        constexpr DWORD windowExStyle = WS_EX_DLGMODALFRAME | WS_EX_TOPMOST;
        RECT windowRect {0, 0, clientWidth, clientHeight};
        AdjustWindowRectEx(&windowRect, windowStyle, FALSE, windowExStyle);
        const int width = windowRect.right - windowRect.left;
        const int height = windowRect.bottom - windowRect.top;

        HWND windowHandle = CreateWindowExW(
            windowExStyle,
            kNativeProgressWindowClassName,
            L"Nullus Editor",
            windowStyle,
            0,
            0,
            width,
            height,
            nullptr,
            nullptr,
            GetModuleHandleW(nullptr),
            this);
        if (windowHandle == nullptr)
        {
            NLS_LOG_WARNING("Native progress dialog failed to create native window.");
            MarkReady();
            return;
        }
        SetWindowHandle(windowHandle);
        m_available.store(true);

        m_progressHandle = CreateWindowExW(
            0,
            PROGRESS_CLASSW,
            nullptr,
            WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
            18,
            42,
            clientWidth - 36,
            18,
            windowHandle,
            nullptr,
            GetModuleHandleW(nullptr),
            nullptr);
        if (m_progressHandle == nullptr)
            NLS_LOG_WARNING("Native progress dialog failed to create progress control.");

        m_labelHandle = CreateWindowExW(
            0,
            L"STATIC",
            L"Starting editor",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            18,
            72,
            clientWidth - 36,
            56,
            windowHandle,
            nullptr,
            GetModuleHandleW(nullptr),
            nullptr);
        if (m_labelHandle == nullptr)
            NLS_LOG_WARNING("Native progress dialog failed to create label control.");

        m_cancelHandle = CreateWindowExW(
            0,
            L"BUTTON",
            L"Cancel",
            WS_CHILD | BS_PUSHBUTTON,
            clientWidth - 104,
            122,
            86,
            26,
            windowHandle,
            reinterpret_cast<HMENU>(kProgressCancelButtonId),
            GetModuleHandleW(nullptr),
            nullptr);
        if (m_cancelHandle == nullptr)
            NLS_LOG_WARNING("Native progress dialog failed to create cancel control.");

        HFONT defaultFont = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        if (defaultFont != nullptr)
        {
            if (m_labelHandle != nullptr)
                SendMessageW(m_labelHandle, WM_SETFONT, reinterpret_cast<WPARAM>(defaultFont), TRUE);
            if (m_progressHandle != nullptr)
                SendMessageW(m_progressHandle, WM_SETFONT, reinterpret_cast<WPARAM>(defaultFont), TRUE);
            if (m_cancelHandle != nullptr)
                SendMessageW(m_cancelHandle, WM_SETFONT, reinterpret_cast<WPARAM>(defaultFont), TRUE);
        }

        if (m_progressHandle != nullptr)
            SendMessageW(m_progressHandle, PBM_SETRANGE, 0, MAKELPARAM(0, 1000));
        MarkReady();

        MSG message {};
        while (GetMessageW(&message, nullptr, 0, 0) > 0)
        {
            if (message.hwnd == m_windowHandle && message.message == kProgressApplyStateMessage)
            {
                ApplyPendingState();
                continue;
            }

            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        if (m_windowHandle != nullptr && IsWindow(m_windowHandle))
            DestroyWindow(m_windowHandle);
        RestoreOwnerWindow();
        m_labelHandle = nullptr;
        m_progressHandle = nullptr;
        m_cancelHandle = nullptr;
        SetWindowHandle(nullptr);

        if (previousDpiAwarenessContext != nullptr)
        {
            if (const auto setThreadDpiAwarenessContext = ResolveSetThreadDpiAwarenessContext())
                setThreadDpiAwarenessContext(previousDpiAwarenessContext);
        }
    }

    void MarkReady()
    {
        std::lock_guard lock(m_mutex);
        m_ready = true;
        m_readyCondition.notify_all();
    }

    HWND GetWindowHandle()
    {
        std::lock_guard lock(m_mutex);
        return m_windowHandle;
    }

    void SetWindowHandle(HWND windowHandle)
    {
        std::lock_guard lock(m_mutex);
        m_windowHandle = windowHandle;
    }

    void ApplyPendingState()
    {
        std::string label;
        float progress = 0.0f;
        bool cancellable = false;
        bool blockOwnerWindow = false;
        HWND ownerWindowHandle = nullptr;
        {
            std::lock_guard lock(m_mutex);
            if (!m_dirty)
                return;

            label = m_label;
            progress = m_progress;
            cancellable = static_cast<bool>(m_cancelHandler);
            blockOwnerWindow = m_blockOwnerWindow;
            ownerWindowHandle = m_ownerWindowHandle;
            m_dirty = false;
        }

        ApplyOwnerBlocking(ownerWindowHandle, blockOwnerWindow);

        const int progressValue = static_cast<int>(std::clamp(progress, 0.0f, 1.0f) * 1000.0f);
        if (m_labelHandle != nullptr)
            SetWindowTextW(m_labelHandle, ToWideString(label).c_str());
        if (m_progressHandle != nullptr)
            SendMessageW(m_progressHandle, PBM_SETPOS, static_cast<WPARAM>(progressValue), 0);
        if (m_cancelHandle != nullptr)
        {
            ShowWindow(m_cancelHandle, cancellable ? SW_SHOW : SW_HIDE);
            EnableWindow(m_cancelHandle, cancellable ? TRUE : FALSE);
        }
        if (m_windowHandle != nullptr && !m_visible)
        {
            CenterProgressDialogWindow(m_windowHandle);
            ShowWindow(m_windowHandle, SW_SHOWNORMAL);
            CenterProgressDialogWindow(m_windowHandle);
            m_visible = true;
        }
        if (m_windowHandle != nullptr)
            UpdateWindow(m_windowHandle);
    }

    void ApplyOwnerBlocking(HWND ownerWindowHandle, const bool blockOwnerWindow)
    {
        if (ownerWindowHandle == nullptr)
            return;

        const bool alreadyBlocked = m_ownerWindowBlocked.exchange(blockOwnerWindow);
        if (alreadyBlocked == blockOwnerWindow)
            return;

        EnableWindow(ownerWindowHandle, blockOwnerWindow ? FALSE : TRUE);
    }

    void RestoreOwnerWindow()
    {
        HWND ownerWindowHandle = nullptr;
        {
            std::lock_guard lock(m_mutex);
            ownerWindowHandle = m_ownerWindowHandle;
            m_blockOwnerWindow = false;
        }

        if (ownerWindowHandle != nullptr && m_ownerWindowBlocked.exchange(false))
            EnableWindow(ownerWindowHandle, TRUE);
    }

    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_readyCondition;
    std::atomic_bool m_closeRequested = false;
    std::atomic<DWORD> m_threadId = 0;
    std::atomic_bool m_available = false;
    std::atomic_bool m_ownerWindowBlocked = false;
    bool m_ready = false;
    bool m_dirty = false;
    bool m_visible = false;
    bool m_blockOwnerWindow = false;
    std::string m_label = "Starting editor";
    float m_progress = 0.0f;
    std::function<void()> m_cancelHandler;
    HWND m_ownerWindowHandle = nullptr;
    HWND m_windowHandle = nullptr;
    HWND m_progressHandle = nullptr;
    HWND m_labelHandle = nullptr;
    HWND m_cancelHandle = nullptr;
#endif
};

#ifdef _WIN32
namespace
{
    NLS::Editor::NativeProgressDialog* GetDialogFromWindow(HWND windowHandle)
    {
        return reinterpret_cast<NLS::Editor::NativeProgressDialog*>(
            GetWindowLongPtrW(windowHandle, GWLP_USERDATA));
    }

    LRESULT CALLBACK NativeProgressDialogProc(HWND windowHandle, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_NCCREATE)
        {
            const auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(windowHandle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(createStruct->lpCreateParams));
        }
        else if (message == WM_COMMAND && LOWORD(wParam) == kProgressCancelButtonId)
        {
            if (auto* dialog = GetDialogFromWindow(windowHandle))
                dialog->RequestCancel();
            return 0;
        }
        else if (message == kProgressCloseMessage)
        {
            DestroyWindow(windowHandle);
            return 0;
        }
        else if (message == WM_DESTROY)
        {
            PostQuitMessage(0);
            return 0;
        }
        else if (message == WM_CLOSE)
        {
            return 0;
        }
        return DefWindowProcW(windowHandle, message, wParam, lParam);
    }
}
#endif

Context::Context(const std::string& p_projectPath, const std::string& p_projectName,
    std::optional<Render::EGraphicsBackend> p_backendOverride,
    std::optional<Render::RenderDocSettings> p_renderDocOverride,
    std::optional<Render::EngineDiagnosticsSettings> p_diagnosticsOverride,
    const bool p_dx12DebugLayer)
    : projectPath(p_projectPath),
    projectName(p_projectName),
    projectFilePath(p_projectPath + Utils::PathParser::Separator() + p_projectName + ".nullus"), 
    engineAssetsPath(EnsureTrailingPathSeparator(NLS::Platform::ResolveInstallResourceRoots().engineAssetsRoot)),
    projectAssetsPath(p_projectPath + Utils::PathParser::Separator() + "Assets" + Utils::PathParser::Separator()), 
    editorAssetsPath(EnsureTrailingPathSeparator(NLS::Platform::ResolveInstallResourceRoots().editorAssetsRoot)),
    sceneManager(projectAssetsPath), projectSettings(projectFilePath),
    m_backendOverride(p_backendOverride),
    m_renderDocOverride(std::move(p_renderDocOverride)),
    m_diagnosticsOverride(std::move(p_diagnosticsOverride)),
    m_nativeProgressDialog(std::make_unique<NativeProgressDialog>())
{
    residentPrefabPreviewRegistry =
        NLS::Editor::ResidentPrefabPreviewRegistry::Create();
    NLS::Editor::BuiltInScriptRegistry::Refresh(
        NLS::Platform::ResolveInstallResourceRoots().installRoot);

    // Acquire the project instance lock before asset watching, scene loading,
    // or the debug endpoint registration.  Broker F5 can therefore distinguish
    // an Editor that is still starting from a project with no Editor at all.
    {
        const auto projectRoot = NLS::Editor::ResolveProjectRoot(std::filesystem::path(projectPath));
        const auto lockRoot = projectRoot.empty() ? std::filesystem::path(projectPath) : projectRoot;
        editorDebugEndpoint = std::make_unique<NLS::Editor::EditorDebugEndpoint>(
            lockRoot,
            NLS::Editor::ComputeProjectId(lockRoot),
            NLS::Platform::GetCurrentExecutablePath());
        if (!editorDebugEndpoint->HasInstanceLock())
        {
            throw std::runtime_error(
                "This project is already open in another Nullus Editor: " +
                editorDebugEndpoint->GetInstanceLockError());
        }
    }
    const auto mounts = NLS::Editor::MakeProjectEditorAssetRoots(std::filesystem::path(projectPath));
    NLS::Editor::AssetDatabase::SetResidentPrefabPreviewRegistry(residentPrefabPreviewRegistry, mounts);
    PresentStartupProgressFrame("Scanning project asset sources", 0.02f, "Enumerating source files");
    NLS_LOG_INFO("[Startup] SourceAssetScan begin");
    const auto lastLoggedSourceScanBucket = std::make_shared<std::atomic<size_t>>(0u);
    const NLS::Core::SourceAssetScanProgressCallback sourceScanProgress =
        [this, lastLoggedSourceScanBucket](const size_t completedEntries, const size_t totalEntries)
    {
        const float fraction = totalEntries == 0u ? 1.0f : std::clamp(static_cast<float>(completedEntries) / static_cast<float>(totalEntries), 0.0f, 1.0f);
        const auto progressBucket = static_cast<size_t>(fraction * 20.0f);
        PresentStartupProgressFrame(
            "Scanning project asset sources",
            0.02f + fraction * 0.02f,
            std::to_string(completedEntries) + " / " + std::to_string(totalEntries) + " sources checked");

        const auto previousBucket = lastLoggedSourceScanBucket->exchange(progressBucket, std::memory_order_relaxed);
        if (progressBucket > previousBucket)
        {
            NLS_LOG_INFO(
                "[Startup] SourceAssetScan progress=" + std::to_string(progressBucket * 5u) + "% completed=" + std::to_string(completedEntries) + " total=" + std::to_string(totalEntries));
        }
    };
    const auto sourceScanBegin = std::chrono::steady_clock::now();
    const bool assetDatabaseReady = NLS::Editor::AssetDatabase::Initialize(mounts, sourceScanProgress);
    NLS_LOG_INFO(
        "[Startup] SourceAssetScan complete elapsedMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - sourceScanBegin).count()) + " assetDatabaseReady=" + std::string(assetDatabaseReady ? "true" : "false"));
    PresentStartupProgressFrame("Reading project settings", 0.02f);

    std::string directoryDiagnostics;
    if (!NLS::Core::GetFileSystem().CreatePath(projectAssetsPath, &directoryDiagnostics))
    {
        throw std::runtime_error(
            "Failed to create project Assets folder before startup asset watching: " +
            directoryDiagnostics);
    }

    PresentStartupProgressFrame("Watching project assets", 0.04f);
    const auto engineWatcherStarted = m_startupEngineAssetsWatcher.Start(engineAssetsPath);
    const auto projectWatcherStarted = m_startupProjectAssetsWatcher.Start(projectAssetsPath);
    NLS_LOG_INFO("[Editor] Context: watchers started");
    const auto watcherStartupReport = NLS::Editor::BuildAssetWatcherStartupReport(
        engineAssetsPath,
        engineWatcherStarted,
        projectAssetsPath,
        projectWatcherStarted);
    for (const auto& diagnostic : watcherStartupReport.diagnostics)
        NLS_LOG_WARNING(diagnostic.message);
    if (!watcherStartupReport.succeeded)
    {
        throw std::runtime_error(
            "Startup asset watcher failed; editor UI will not open because post-open asset changes could be missed.");
    }

    std::string builtinError;
    if (!NLS::Cook::PrepareBuiltinMeshes(engineAssetsPath, projectPath, &builtinError))
        NLS_LOG_WARNING(builtinError);
    MeshManager::ProvideAssetPaths(projectAssetsPath, engineAssetsPath);
    TextureManager::ProvideAssetPaths(projectAssetsPath, engineAssetsPath);
    ShaderManager::ProvideAssetPaths(projectAssetsPath, engineAssetsPath);
    MaterialManager::ProvideAssetPaths(projectAssetsPath, engineAssetsPath);

    // UI document references are authored as "Assets/..." project paths. The
    // canvas resolves them through this hook so assigning a document in the
    // Inspector loads a live instance instead of opening the path verbatim.
    NLS::UI::SetUIDocumentSourcePathResolver(
        [assetsPath = std::string(projectAssetsPath)](const NLS::UI::UIDocumentReference& reference)
        {
            return NLS::UI::ResolveProjectUIDocumentPath(
                assetsPath,
                reference.GetResourcePath());
        });

	if (!IsProjectSettingsIntegrityVerified())
	{
		NLS_LOG_WARNING("Project settings file is missing keys or empty. Restoring editor defaults in " + projectFilePath);
		ResetProjectSettings();
		projectSettings.Rewrite();
	}
	else if (!projectSettings.IsKeyExisting("last_opened_scene"))
	{
		projectSettings.Add<std::string>("last_opened_scene", "");
		projectSettings.Rewrite();
	}

    EditorSettingsRegistry editorSettingsRegistry;
    EditorSettings::RegisterSettingObjects(editorSettingsRegistry);
    const auto editorSettingsPath = EditorSettingsPersistence::UserSettingsPath();
    EditorSettingsPersistence::Load(editorSettingsPath, editorSettingsRegistry);
    {
        // Project-scope settings live only in ProjectSettings/ as serialized
        // settings objects. Legacy project-file keys are migrated once and
        // then stripped from the project file.
        const auto projectSettingsPath = EditorSettingsPersistence::ResolveProjectSettingsPath(p_projectPath);
        std::error_code projectSettingsEc;
        if (std::filesystem::exists(projectSettingsPath, projectSettingsEc))
        {
            EditorSettingsPersistence::Load(projectSettingsPath, editorSettingsRegistry);
        }
        else
        {
            EditorSettings::SyncProjectSettingsFromIni(projectSettings);
            (void)EditorSettingsPersistence::SaveProjectSettings(projectSettingsPath, editorSettingsRegistry);
        }
        if (EditorSettings::RemoveProjectSettingsKeysFromIni(projectSettings))
            projectSettings.Rewrite();
        (void)TagLayerSettings::LoadFromProject(p_projectPath);
    }
    // Launch options are owned by the launcher startup panel and stored in the
    // project file, because they are consumed before the driver exists.
    std::string launchOptionsError;
    auto launchOptions = Engine::ReadProjectLaunchOptions(projectFilePath, &launchOptionsError);
    if (!launchOptionsError.empty())
        throw std::runtime_error("Editor: " + launchOptionsError);
    if (const auto legacy = EditorSettingsPersistence::ReadLegacyLaunchOptionValues(editorSettingsPath);
        legacy.verticalSynchronization.has_value() ||
        legacy.renderDocStartupCaptureFrames.has_value())
    {
        // One-time migration: keep the values a previous editor build persisted
        // in the editor settings file when the project file does not own them yet.
        bool needsWrite = false;
        if (!launchOptions.hasVerticalSynchronization && legacy.verticalSynchronization.has_value())
        {
            launchOptions.verticalSynchronization = *legacy.verticalSynchronization;
            needsWrite = true;
        }
        if (!launchOptions.hasRenderDocStartupCaptureFrames && legacy.renderDocStartupCaptureFrames.has_value())
        {
            launchOptions.renderDocStartupCaptureFrames = *legacy.renderDocStartupCaptureFrames;
            needsWrite = true;
        }
        if (needsWrite)
        {
            std::string migrationError;
            if (Engine::WriteProjectLaunchOptions(projectFilePath, launchOptions, &migrationError))
                NLS_LOG_INFO("Migrated editor launch options into the project file.");
            else
                NLS_LOG_WARNING("Failed to migrate editor launch options into the project file: " + migrationError);
        }
    }
    auto renderDocSettings = EditorSettings::BuildRenderDocSettings();
    if (launchOptions.renderDocStartupCaptureFrames > 0)
    {
        renderDocSettings.startupCaptureAfterFrames = static_cast<uint32_t>(launchOptions.renderDocStartupCaptureFrames);
        renderDocSettings.enabled = true;
    }
    if (m_renderDocOverride.has_value())
        renderDocSettings = m_renderDocOverride.value();
    m_diagnosticsSettings = EditorSettings::BuildDiagnosticsSettings();
    ApplyDiagnosticsOverride(m_diagnosticsSettings);
    std::string logDirectoryDiagnostics;
    if (!InitializeProjectLogDirectory(p_projectPath, &logDirectoryDiagnostics))
        throw std::runtime_error(logDirectoryDiagnostics);
    // Cache analysis must wait until the editor's reflection and importer registries are initialized.
    // Starting it here races GetCurrentImporterVersion on the startup worker.
    m_startupAssetPreimportCacheAnalysisTask = {};

    const auto startupDatabasePath = NLS::Core::ArtifactDatabasePathForProject(projectPath);
    m_artifactCommitRevision = NLS::Core::ObserveArtifactDatabaseCommits(startupDatabasePath);
    const auto startupStamp = NLS::Core::ArtifactDatabaseDataFileStamp(startupDatabasePath);
    const auto manifestReadBegin = std::chrono::steady_clock::now();
    if (assetDatabaseReady && !startupStamp.empty())
    {
        m_inFlightRuntimeAssetRevision = {m_artifactCommitRevision->load(std::memory_order_acquire), m_manualRuntimeAssetRefreshRevision};
        try
        {
            m_runtimeAssetRefreshTask = StartRuntimeManifestRead(projectPath);
        }
        catch (const std::system_error& error)
        {
            NLS_LOG_WARNING("Could not schedule startup manifest read: " + std::string(error.what()));
        }
    }

    /* Settings */
    NLS::Windowing::DeviceSettings deviceSettings;
    deviceSettings.contextMajorVersion = 4;
    deviceSettings.contextMinorVersion = 3;
    windowSettings.title = "Nullus Editor";
    windowSettings.width = 1600;
    windowSettings.height = 900;
    windowSettings.maximized = std::getenv("NLS_EDITOR_WINDOWED") == nullptr;
    windowSettings.visible = false;
    windowSettings.focused = false;
    const auto graphicsBackend = ResolveEditorGraphicsBackend(projectSettings, m_backendOverride);
    if (const auto restriction =
        Render::GetPhase1BackendSelectionRestrictionMessage(graphicsBackend, "Editor runtime");
        restriction.has_value())
    {
        throw std::runtime_error(*restriction);
    }
    windowSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;

    /* Graphics context creation */
    NLS::Render::DriverSettings driverSettings;
    driverSettings.graphicsBackend = graphicsBackend;
    if (graphicsBackend == Render::EGraphicsBackend::DX12)
    {
        driverSettings.debugMode = p_dx12DebugLayer ||
            Render::IsEnvironmentFlagEnabled("NLS_DX12_GPU_VALIDATION");
        NLS_LOG_INFO(std::string("[Startup] DX12 debug layer=") +
            (driverSettings.debugMode ? "enabled" : "disabled"));
    }
    driverSettings.rhiThreadMode = launchOptions.rhiThreadMode;
    driverSettings.enableLightGrid = EditorSettings::GetRenderingSettingsObject().enableLightGrid;
    driverSettings.cpuFrameLatencyLimit = driverSettings.framesInFlight + 1u;
    driverSettings.framesInFlight = ResolveEditorFrameResourceCount(driverSettings.framesInFlight);
    driverSettings.diagnostics = m_diagnosticsSettings;

    if (renderDocSettings.enabled || renderDocSettings.startupCaptureAfterFrames > 0)
    {
        driverSettings.renderDoc = renderDocSettings;
        NLS_LOG_INFO(
            std::string("RenderDoc: applied ") +
            (m_renderDocOverride.has_value() ? "command-line override" : "editor settings") +
            " (enabled=" + std::string(renderDocSettings.enabled ? "true" : "false") +
            ", captureAfterFrames=" + std::to_string(renderDocSettings.startupCaptureAfterFrames) + ")");
    }

	Render::ApplyRenderDocEnvironmentOverrides(
		driverSettings.renderDoc,
		Render::ResolveRenderDocDefaultCaptureDirectory(p_projectPath, "Editor"),
		"Editor");
    Render::PreloadRenderDocIfAvailable(driverSettings.renderDoc);

    /* Window creation */
    PresentStartupProgressFrame("Creating editor window", 0.10f);
    device = std::make_unique<NLS::Context::Device>(deviceSettings);
    window = std::make_unique<NLS::Windowing::Window>(*device, windowSettings);
    window->SetIcon(engineAssetsPath + "Brand" + Utils::PathParser::Separator() + "NullusLogoMark.svg");
    uiClipboard = std::make_unique<NLS::UI::UIFunctionalClipboard>(
        [this] { return window != nullptr ? window->GetClipboardText() : std::string(); },
        [this](std::string_view text) { if (window != nullptr) window->SetClipboardText(text); });
    NLS::UI::UIClipboardSystem::Set(uiClipboard.get());

    imeCandidateWindow = std::make_unique<NLS::Platform::ImeCandidateWindow>();
    imeCandidateWindow->SetWindow(window->GetNativeWindowHandle());
    uiImeBridge = std::make_unique<NLS::UI::UIFunctionalImeBridge>(
        [this](const NLS::Maths::Rect& rect) { imeCandidateWindow->SetCandidateRect(rect); },
        [this] { imeCandidateWindow->Hide(); });
    NLS::UI::UIImeBridgeSystem::Set(uiImeBridge.get());
    inputManager = std::make_unique<NLS::Windowing::InputManager>(*window);
	driverSettings.window = window.get();

    PresentStartupProgressFrame("Initializing graphics device", 0.18f);
    driver = std::make_unique<NLS::Render::Driver>(driverSettings);

    const auto runtimeReadiness = driver->EvaluateEditorMainRuntimeReadiness(graphicsBackend);
    if (runtimeReadiness.primaryWarning.has_value())
        NLS_LOG_WARNING(runtimeReadiness.primaryWarning.value());
    if (runtimeReadiness.detailWarning.has_value())
        NLS_LOG_WARNING(runtimeReadiness.detailWarning.value());

    const auto explicitDevice = Render::DriverRendererAccess::GetExplicitDevice(*driver);
    if (explicitDevice != nullptr)
    {
        const auto capabilities = explicitDevice->GetCapabilities();
        m_sceneRenderingAvailable = capabilities.GetFeature(
            Render::RHIDeviceFeature::CurrentSceneRenderer).supported;
    }

    const bool metalNativeViewportRuntime =
        graphicsBackend == Render::EGraphicsBackend::METAL &&
        !m_sceneRenderingAvailable;
    if (runtimeReadiness.primaryWarning.has_value() && !metalNativeViewportRuntime)
    {
        throw std::runtime_error(runtimeReadiness.primaryWarning.value());
    }
    if (metalNativeViewportRuntime)
    {
        NLS_LOG_WARNING(
            "Editor is starting with Metal native viewport preview rendering. Scene and Game View use the "
            "native Metal viewport path while the generic deferred scene renderer remains unavailable.");
    }

    if (driver == nullptr || driver->GetActiveGraphicsBackend() == Render::EGraphicsBackend::NONE)
    {
        const std::string message =
            "Editor startup failed: could not create a usable RHI device for backend " +
            std::string(Render::ToString(graphicsBackend)) + ".";
        NLS_LOG_ERROR(message);
        throw std::runtime_error(message);
    }

    PresentStartupProgressFrame("Creating editor swapchain", 0.24f);
    const auto initialFramebufferSize = window->GetFramebufferSize();
    if (!driver->CreatePlatformSwapchain(
        *window,
        static_cast<uint32_t>(initialFramebufferSize.x),
        static_cast<uint32_t>(initialFramebufferSize.y),
        launchOptions.verticalSynchronization))
    {
        const std::string message = "Editor startup failed: CreatePlatformSwapchain returned false.";
        NLS_LOG_ERROR(message);
        throw std::runtime_error(message);
    }
    NLS_LOG_INFO(std::string("Editor swapchain vsync: ") + (launchOptions.verticalSynchronization ? "enabled" : "disabled") + " (project launch options)");
    NLS::Core::ServiceLocator::Provide<NLS::Render::Driver>(*driver);
    NLS::Core::ServiceLocator::Provide<NLS::Windowing::Window>(*window);

    if (const auto pickingReadbackWarning = driver->GetEditorPickingReadbackWarning();
        pickingReadbackWarning.has_value())
    {
        NLS_LOG_WARNING(pickingReadbackWarning.value());
    }

    NLS::UI::SetSharedUIFontAtlasFontPath(std::filesystem::path(editorAssetsPath) / "Fonts" / "inter" / "inter-regular.ttf");
    // CJK text falls back to an OS face, the same chain the standalone Game uses.
    NLS::UI::SetUIFallbackFontFinder([]
    {
        std::vector<std::filesystem::path> faces;
        if (const auto cjk = NLS::Platform::FindSystemCjkFont(); cjk.has_value())
            faces.push_back(*cjk);
        return faces;
    });
    (void)NLS::UI::EnsureSharedUIFallbackFont();
    // One 90pt SDF glyph serves every editor text size, so opening a window at a
    // new size no longer rasterizes and uploads a fresh glyph cohort.
    NLS::UI::GetSharedUIFontAtlas().SetSdfSamplingPixelSize(90u);
    NLS::UI::GetSharedUIFontAtlas().SetSdfEnabled(true);
    // Phase 6 decision: prewarm only the chrome charset the first frames paint.
    // With 90pt SDF these glyphs serve every editor size, so this is one
    // generation step instead of a per-window upload burst. Logged with the
    // Phase 0 counters so the decision stays measurable.
    {
        const auto prewarmStarted = std::chrono::steady_clock::now();
        const auto prewarmed = NLS::UI::PrewarmSharedUIFontAtlas(
            " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ"
            "[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~",
            90u);
        const auto prewarmMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - prewarmStarted).count();
        const auto& atlas = NLS::UI::GetSharedUIFontAtlas();
        NLS_LOG_INFO("[Startup] Font atlas prewarm: glyphs=" + std::to_string(prewarmed) +
            " pages=" + std::to_string(atlas.GetPages().size()) +
            " contentGeneration=" + std::to_string(atlas.GetContentGeneration()) +
            " sdf=" + std::to_string(atlas.IsSdfEnabled() ? 1 : 0) +
            " samplingSize=" + std::to_string(atlas.GetSdfSamplingPixelSize()) +
            " ms=" + std::to_string(prewarmMs));
    }
    driver->SetSwapchainWillResizeCallback([renderDriver = driver.get()] {
        Render::DriverUIAccess::NotifyUiOverlaySwapchainWillResize(*renderDriver);
    });

    PresentStartupProgressFrame("Registering resource services", 0.30f);

    NLS::Core::ServiceLocator::Provide<MeshManager>(meshManager);
    NLS::Core::ServiceLocator::Provide<TextureManager>(textureManager);
    NLS::Core::ServiceLocator::Provide<ShaderManager>(shaderManager);
    NLS::Core::ServiceLocator::Provide<MaterialManager>(materialManager);
    NLS::Core::ServiceLocator::Provide<ResourceLifetimeRegistry>(resourceLifetimeRegistry);
    NLS::UI::SetUIDocumentResourceResolver(NLS::Engine::CreateRuntimeUIDocumentResourceResolver());
    const auto manifestWaitBegin = std::chrono::steady_clock::now();
    if (m_runtimeAssetRefreshTask.valid())
    {
        m_runtimeAssetRefreshTask.wait();
        // The file stamp also catches publication by an external process.
        if (startupStamp == NLS::Core::ArtifactDatabaseDataFileStamp(startupDatabasePath))
            PumpRuntimeAssetDatabaseRefresh();
        else
            m_runtimeAssetRefreshTask = {};
    }
    const auto manifestWaitEnd = std::chrono::steady_clock::now();
    const bool usedStartupSnapshot = runtimeAssetDatabase != nullptr;
    if (usedStartupSnapshot)
        WarmSessionPrefabArtifactDatabase(std::filesystem::path(projectPath));
    else
        RefreshRuntimeAssetDatabaseFromArtifactDB();
    NLS_LOG_INFO("[Startup] Runtime manifest preparation windowMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(manifestWaitBegin - manifestReadBegin).count()) + " joinAndPublishMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(manifestWaitEnd - manifestWaitBegin).count()) + " reused=" + (usedStartupSnapshot ? "true" : "false"));
    if (m_sceneRenderingAvailable)
        NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager, false);

    PresentStartupProgressFrame("Preparing editor resources", 0.34f);

    /* Editor resources */
    editorResources = std::make_unique<EditorResources>(editorAssetsPath, projectAssetsPath);
    PresentStartupProgressFrame("Loading editor helper shaders and models", 0.38f);
    if (m_sceneRenderingAvailable)
        editorResources->PreloadStartupResources();
    else
        NLS_LOG_INFO("Editor: skipping generic scene-only helper resources; native Metal viewport previews remain available.");

    PresentStartupProgressFrame("Registering runtime services", 0.50f);

    /* Service Locator providing */
    NLS::Core::ServiceLocator::Provide(taskProgress);


    NLS::Core::ServiceLocator::Provide<NLS::Windowing::InputManager>(*inputManager);
    NLS::Core::ServiceLocator::Provide<NLS::Engine::SceneManager>(sceneManager);

    importTaskProgress = std::make_unique<EditorImportTaskProgress>(taskProgress, importProgressTracker);
    importProgressTracker.Subscribe([this](const NLS::Editor::ImportProgressEvent& event)
    {
        if (!ShouldShowNativeTaskProgress(event))
            return;

        const auto status = NLS::Editor::AssetDatabase::GetImportProgressStatus(event.terminalStatus == ImportJobTerminalStatus::None ? std::optional<NLS::Editor::ImportProgressEvent>(event) : std::nullopt);
        if (event.terminalStatus == ImportJobTerminalStatus::None)
        {
            auto task = importTaskProgress->FindTask(event.jobId);
            const auto current = importProgressTracker.GetCurrentEvent(event.jobId);
            if (!task || !current || current->terminalStatus != ImportJobTerminalStatus::None)
                return;
            std::function<void()> cancelHandler;
            if (status.cancellable && !event.cancellationRequested)
            {
                cancelHandler = [this, jobId = event.jobId]
                {
                    if (const auto task = importTaskProgress->FindTask(jobId))
                        taskProgress.RequestCancel(task.Id());
                };
            }
            PresentTaskProgress(
                event.jobId.value,
                status.visible ? status.label : event.message,
                status.normalizedProgress,
                std::move(cancelHandler), std::move(task));
        }
        else
        {
            if (const auto activeEvent = importProgressTracker.GetActiveEvent();
                activeEvent && ShouldShowNativeTaskProgress(*activeEvent))
            {
                const auto activeStatus = NLS::Editor::AssetDatabase::GetImportProgressStatus(activeEvent);
                std::function<void()> cancelHandler;
                if (activeStatus.cancellable && !activeEvent->cancellationRequested)
                {
                    cancelHandler = [this, jobId = activeEvent->jobId]
                    {
                        if (const auto task = importTaskProgress->FindTask(jobId))
                            taskProgress.RequestCancel(task.Id());
                    };
                }
                if (auto task = importTaskProgress->FindTask(activeEvent->jobId))
                    PresentTaskProgress(
                        activeEvent->jobId.value,
                        activeStatus.visible ? activeStatus.label : activeEvent->message,
                        activeStatus.normalizedProgress,
                        std::move(cancelHandler), std::move(task));
            }
            const auto terminal = event.terminalStatus == ImportJobTerminalStatus::Succeeded
                ? EditorTaskState::Succeeded : event.terminalStatus == ImportJobTerminalStatus::Cancelled
                ? EditorTaskState::Cancelled : EditorTaskState::Failed;
            CompleteTaskProgress(event.jobId.value, event.message, terminal);
        }
    });

    NLS::Scripting::ScriptRuntimeSetupOptions scriptingOptions;
    scriptingOptions.projectRoot = std::filesystem::path(projectPath);
    // Compile against this Editor's contract before loading any managed code.
    // CoreCLR keeps its first Nullus.Managed assembly for the process lifetime.
    scriptingOptions.enableCSharp = false;
    const auto deployedScriptApi = NLS::Platform::ResolveInstallResourceRoots().installRoot / "Scripts" / "Api";
    if (NLS::Core::FilesystemQuery::IsRegularFile(deployedScriptApi / "ScriptApi.bin").value)
        scriptingOptions.scriptApiDirectory = deployedScriptApi;
    // Debugger protocols are context-scoped and driven by the project
    // settings.  Keep the defaults off for existing projects, while allowing
    // an explicitly enabled Play session to start both debugger backends
    // before the first script lifecycle callback.
    scriptingOptions.enableLuaPanda = EditorSettings::GetDebuggingSettingsObject().luaPandaDebugging;
    scriptingOptions.luaPandaHost = "127.0.0.1";
    const auto configuredLuaPort = EditorSettings::GetDebuggingSettingsObject().luaPandaPort;
    scriptingOptions.luaPandaPort = configuredLuaPort > 0 && configuredLuaPort <= 65535
        ? static_cast<uint16_t>(configuredLuaPort)
        : 8818;
    const auto scriptingSetup = NLS::Scripting::InitializeScriptRuntime(scriptRuntime, scriptingOptions);
    if (!scriptingSetup.status.Succeeded())
    {
        NLS_LOG_WARNING(
            "Editor scripting runtime was not initialized: " + scriptingSetup.status.message +
            " (managedAssembly='" + scriptingSetup.managedAssembly.string() +
            "', runtimeConfig='" + scriptingSetup.managedRuntimeConfig.string() + "').");
    }
    else
    {
        const auto diagnosticsDisabled = [](const char* name)
        {
            const auto* value = std::getenv(name);
            return value != nullptr && std::string(value) == "0";
        };
        if (scriptingSetup.csharpRegistered &&
            (diagnosticsDisabled("DOTNET_EnableDiagnostics") ||
             diagnosticsDisabled("COMPlus_EnableDiagnostics")))
        {
            NLS_LOG_ERROR(
                "CoreCLR diagnostics are disabled by the process environment; "
                "C# debugger attach will not work. The Editor did not modify the environment.");
        }
        NLS::Scripting::ScriptDebugSettings debugSettings;
        debugSettings.enableCSharpDebugging = EditorSettings::GetDebuggingSettingsObject().csharpDebugging;
        // The setup helper may have disabled LuaPanda when this Editor was
        // built without the optional debugger (Release/Player).  Reflect the
        // effective capability instead of replaying the persisted request and
        // reporting a second BackendUnavailable diagnostic.
        debugSettings.enableLuaPanda = scriptingSetup.luaPandaEnabled;
        debugSettings.luaPandaHost = scriptingOptions.luaPandaHost;
        debugSettings.luaPandaPort = scriptingOptions.luaPandaPort;
        debugSettings.stopOnEntry = EditorSettings::GetDebuggingSettingsObject().stopOnEntry;
        scriptDebugService = std::make_unique<NLS::Scripting::ScriptDebugService>(scriptRuntime, debugSettings);
        scriptDebugService->SetDiagnosticOpener([this](const NLS::Scripting::ScriptError& error)
        {
            const auto configuredPath = EditorSettings::GetDebuggingSettingsObject().vscodePath;
            const std::filesystem::path vscodePath = configuredPath.empty()
                ? std::filesystem::path{}
                : std::filesystem::path(configuredPath);
            const auto result = NLS::Editor::ExternalCodeEditor::Open(
                error.sourcePath,
                error.line,
                error.column,
                vscodePath.is_absolute() ? vscodePath : std::filesystem::path{});
            if (!result.success && !result.errorMessage.empty())
                NLS_LOG_WARNING("Unable to open script diagnostic: " + result.errorMessage);
            return result.success;
        });
        managedScriptDebugSession = std::make_unique<NLS::Editor::ManagedScriptDebugSession>(
            scriptRuntime,
            std::filesystem::path(projectPath),
            scriptingSetup.scriptApiDirectory / "ScriptApi.json");
#if NLS_ENABLE_CSHARP_SCRIPTING
        // Editor C# compilation follows source imports, like the external editor's script
        // compilation. Debugger attachment remains opt-in, but PDB-producing
        // Debug builds are prepared automatically so saving a .cs file never
        // requires opening a debug menu first.
        const bool autoBuildCSharp = true;
#else
        const bool autoBuildCSharp = false;
#endif
        managedScriptDebugSession->SetEnabled(autoBuildCSharp || debugSettings.enableCSharpDebugging);
        // The build starts in the startup scene restore step and is awaited there before the
        // scene becomes usable (the startup import is forced synchronous, including scripts). It
        // is not started here because the graphics/scene context does not exist yet.
        NLS_LOG_INFO(
            "Editor scripting runtime initialized (Lua=" +
            std::string(scriptingSetup.luaRegistered ? "on" : "off") +
            ", C#=" + std::string(autoBuildCSharp ? "deferred" : "off") +
            ", schema=" + scriptRuntime.GetApi().GetSchemaHashHex() + ").");

        // The managed editor assembly hosts SerializedObject/SerializedProperty.
        // Publish the native ABI table now that CoreCLR is up so editor scripts
        // share the same canonical snapshot/apply boundary as the native
        // Inspector. A build without the managed editor assembly keeps running
        // with the native-only surface.
        if (const auto* csharpBackend = dynamic_cast<const NLS::Scripting::CoreClrScriptBackend*>(
                scriptRuntime.GetBackend(NLS::Scripting::ScriptLanguage::CSharp)))
        {
            const auto managedEditorAssembly =
                NLS::Editor::ResolveManagedEditorAssembly(scriptingSetup.managedAssembly);
            if (!managedEditorAssembly.empty())
            {
                const auto bridge = NLS::Editor::InstallManagedSerializationBridge(
                    csharpBackend->GetHost(),
                    managedEditorAssembly);
                if (bridge.installed)
                {
                    NLS_LOG_INFO(
                        "Managed editor serialization bridge installed (" +
                        managedEditorAssembly.filename().string() + ").");
                }
                else
                {
                    NLS_LOG_WARNING(
                        "Managed editor serialization bridge was not installed: " + bridge.message);
                }

                // Project editor scripts (Assets/**/Editor/**/*.cs) are a
                // separate assembly.  Publish the scripted-editor ABI so a
                // CustomEditor/EditorWindow registered there can drive the
                // Inspector and create tool windows.  A project without an
                // Editor directory simply keeps the native-only surface.
                const auto editorScriptsAssembly = NLS::Editor::ResolveEditorScriptsAssembly(
                    managedEditorAssembly.parent_path());
                if (!editorScriptsAssembly.empty())
                {
                    // Scripted editor plumbing must never take the editor down:
                    // a failure here degrades to the native-only surface.
                    try
                    {
                        const auto scriptBridge = NLS::Editor::InstallEditorScriptBridge(
                            csharpBackend->GetHost(),
                            managedEditorAssembly,
                            editorScriptsAssembly);
                        if (scriptBridge.installed)
                        {
                            NLS_LOG_INFO(
                                "Managed editor script bridge installed (" +
                                editorScriptsAssembly.filename().string() + ").");
                        }
                        else
                        {
                            NLS_LOG_WARNING(
                                "Managed editor script bridge was not installed: " + scriptBridge.message);
                        }
                    }
                    catch (const std::exception& exception)
                    {
                        NLS_LOG_ERROR(
                            "Managed editor script bridge threw: " + std::string(exception.what()));
                    }
                    catch (...)
                    {
                        NLS_LOG_ERROR("Managed editor script bridge threw an unknown exception.");
                    }
                }
            }
        }
    }

    const auto editorExecutable = NLS::Platform::GetCurrentExecutablePath();
    const auto brokerExecutable = editorExecutable.parent_path() /
#ifdef _WIN32
        "NullusDebugBroker.exe";
#else
        "NullusDebugBroker";
#endif
    const auto debugWorkspace = NLS::Editor::GenerateProjectDebugWorkspace(
        std::filesystem::path(projectPath),
        editorExecutable,
        brokerExecutable,
        scriptingOptions.luaPandaPort,
        EditorSettings::GetDebuggingSettingsObject().stopOnEntry);
    if (!debugWorkspace.success)
    {
        NLS_LOG_WARNING("Project debug workspace could not be generated: " + debugWorkspace.errorMessage);
    }
    else
    {
        if (!editorDebugEndpoint)
        {
            editorDebugEndpoint = std::make_unique<NLS::Editor::EditorDebugEndpoint>(
                debugWorkspace.manifest.projectRoot,
                debugWorkspace.manifest.projectId,
                editorExecutable);
        }
        std::string endpointError;
        if (!editorDebugEndpoint->Start(
                [this](const nlohmann::json& request)
                {
                    const auto command = request.value("command", "");
                    nlohmann::json response = {{"ok", true}};
                    if (request.contains("protocolVersion") && request.at("protocolVersion").is_object() &&
                        request.at("protocolVersion").value("major", 0u) != 2u)
                    {
                        response["ok"] = false;
                        response["error"] = "Unsupported Editor debug protocol major version.";
                    }
                    const auto stateName = [this]()
                    {
                        // Preparation and Play are independent state
                        // machines. While an IDE attach is waiting, expose
                        // the managed state instead of hiding it behind the
                        // ordinary Edit/Play state; once CoreCLR is ready,
                        // return the actual Editor state again.
                        if (managedScriptDebugSession)
                        {
                            switch (managedScriptDebugSession->GetPreparation().state)
                            {
                            case NLS::Editor::ManagedDebugPreparationState::Building: return std::string("Building");
                            case NLS::Editor::ManagedDebugPreparationState::LoadingRuntime: return std::string("LoadingRuntime");
                            case NLS::Editor::ManagedDebugPreparationState::Failed: return std::string("Failed");
                            default: break;
                            }
                        }
                        if (debugStateProvider)
                            return debugStateProvider();
                        return managedScriptDebugSession ? std::string("Edit") : std::string("Unavailable");
                    };
                    if (!response.value("ok", false))
                    {
                        // The protocol gate above intentionally runs before
                        // touching Editor state. A newer IDE must negotiate
                        // explicitly instead of issuing unsafe commands.
                    }
                    else if (command == "Focus")
                    {
                        if (window != nullptr)
                            window->Focus();
                    }
                    else if (command == "PrepareManagedDebug")
                    {
                        if (!managedScriptDebugSession || !managedScriptDebugSession->RequestPrepareForAttach())
                        {
                            response["ok"] = false;
                            response["error"] = managedScriptDebugSession
                                ? managedScriptDebugSession->GetPreparation().status.message
                                : "Managed C# debug session is unavailable.";
                        }
                    }
                    else if (command == "BuildManagedScripts")
                    {
                        if (!managedScriptDebugSession || !managedScriptDebugSession->RequestBuild())
                        {
                            response["ok"] = false;
                            response["error"] = "Managed C# build could not be queued.";
                        }
                    }
                    else if (command == "EnterPlay")
                    {
                        if (debugEnterPlay)
                        {
                            const bool alreadyPlaying = debugStateProvider &&
                                debugStateProvider() == "Playing";
                            response["playQueued"] = !alreadyPlaying;
                            response["alreadyPlaying"] = alreadyPlaying;
                        }
                        else
                        {
                            response["ok"] = false;
                            response["error"] = "Editor Play control is not ready.";
                        }
                    }
                    else if (command == "PausePlay")
                    {
                        if (debugPausePlay)
                            debugPausePlay();
                        else
                        {
                            response["ok"] = false;
                            response["error"] = "Editor Play control is not ready.";
                        }
                    }
                    else if (command == "ResumePlay")
                    {
                        if (debugResumePlay)
                            debugResumePlay();
                        else
                        {
                            response["ok"] = false;
                            response["error"] = "Editor Play control is not ready.";
                        }
                    }
                    else if (command == "StepPlay")
                    {
                        if (debugStepPlay)
                            debugStepPlay();
                        else
                        {
                            response["ok"] = false;
                            response["error"] = "Editor Play control is not ready.";
                        }
                    }
                    else if (command == "StopPlay")
                    {
                        if (debugStopPlay)
                            debugStopPlay();
                        else
                        {
                            response["ok"] = false;
                            response["error"] = "Editor Play control is not ready.";
                        }
                    }
                    else if (command != "Ping" && command != "GetDebugState" && command != "ReadEvents")
                    {
                        response["ok"] = false;
                        response["error"] = "Unknown Editor debug command: " + command;
                    }
                    response["state"] = stateName();
                    if (managedScriptDebugSession)
                    {
                        const auto& preparation = managedScriptDebugSession->GetPreparation();
                        response["managedReady"] = preparation.state == NLS::Editor::ManagedDebugPreparationState::Ready;
                        response["assembly"] = preparation.assembly.string();
                        response["symbols"] = preparation.symbols.string();
                        response["message"] = preparation.status.message;
                    }
                    else
                    {
                        response["managedReady"] = false;
                        response["message"] = "Managed C# debug session is unavailable.";
                    }
                    if (editorDebugEndpoint && command != "Ping" && command != "GetDebugState")
                    {
                        editorDebugEndpoint->PublishEvent({
                            {"type", "DebugCommand"},
                            {"command", command},
                            {"ok", response.value("ok", false)},
                            {"state", response.value("state", "Unavailable")}});
                    }
                    return response;
                },
                endpointError,
                [this](const nlohmann::json& request, const nlohmann::json& response)
                {
                    if (!response.value("ok", false) || request.value("command", "") != "EnterPlay")
                        return;
                    if (!response.value("playQueued", false) || !debugEnterPlay)
                        return;
                    if (debugStateProvider && debugStateProvider() == "Playing")
                        return;

                    NLS_LOG_INFO("Attach and Play response delivered; entering Play mode.");
                    debugEnterPlay();
                }))
        {
            NLS_LOG_WARNING("Project Editor debug endpoint could not start: " + endpointError);
            editorDebugEndpoint.reset();
        }
    }
    const auto bindSceneScripts = [this](NLS::Engine::Scene* scene)
    {
        if (!scene)
            return;
        BindScriptComponentsToRuntime(scene, scriptRuntime, std::filesystem::path(projectAssetsPath));
        if (m_sceneComponentAddedListeners.contains(scene))
            return;
        m_sceneComponentAddedListeners.emplace(scene, scene->ComponentAddedEvent.AddListener([this](auto* component)
        {
            BindScriptComponentToRuntime(component, scriptRuntime, std::filesystem::path(projectAssetsPath));
        }));
    };
    m_sceneLoadListener = sceneManager.SceneLoadEvent.AddListener([this, bindSceneScripts]
    {
        bindSceneScripts(sceneManager.GetCurrentScene());
    });
    m_sceneAddedListener = sceneManager.SceneAddedEvent.AddListener([bindSceneScripts](NLS::Engine::Scene& scene)
    {
        bindSceneScripts(&scene);
    });
    m_sceneRemovingListener = sceneManager.SceneRemovingEvent.AddListener([this](NLS::Engine::Scene& scene)
    {
        const auto found = m_sceneComponentAddedListeners.find(&scene);
        if (found == m_sceneComponentAddedListeners.end())
            return;
        scene.ComponentAddedEvent.RemoveListener(found->second);
        m_sceneComponentAddedListeners.erase(found);
    });
    for (const auto& scene : sceneManager.GetLoadedScenes())
        bindSceneScripts(scene.scene);

    ApplyProjectSettings();
}

void Context::SetDebugControlCallbacks(
    std::function<void()> enterPlay,
    std::function<void()> pausePlay,
    std::function<void()> resumePlay,
    std::function<void()> stepPlay,
    std::function<void()> stopPlay,
    std::function<std::string()> stateProvider)
{
    debugEnterPlay = std::move(enterPlay);
    debugPausePlay = std::move(pausePlay);
    debugResumePlay = std::move(resumePlay);
    debugStepPlay = std::move(stepPlay);
    debugStopPlay = std::move(stopPlay);
    debugStateProvider = std::move(stateProvider);
}

Context::~Context()
{
    NLS::Editor::AssetDatabase::Shutdown();
    // Application construction can fail after PostEngine. Close remains
    // idempotent and must precede destruction of scripting/resources/devices.
    NLS::Core::CloseHostModules();
    if (m_sceneLoadListener != NLS::InvalidListenerID)
    {
        sceneManager.SceneLoadEvent.RemoveListener(m_sceneLoadListener);
        m_sceneLoadListener = NLS::InvalidListenerID;
    }
    if (m_sceneAddedListener != NLS::InvalidListenerID)
    {
        sceneManager.SceneAddedEvent.RemoveListener(m_sceneAddedListener);
        m_sceneAddedListener = NLS::InvalidListenerID;
    }
    if (m_sceneRemovingListener != NLS::InvalidListenerID)
    {
        sceneManager.SceneRemovingEvent.RemoveListener(m_sceneRemovingListener);
        m_sceneRemovingListener = NLS::InvalidListenerID;
    }
    for (const auto& [scene, listener] : m_sceneComponentAddedListeners)
        if (scene && listener != NLS::InvalidListenerID)
            scene->ComponentAddedEvent.RemoveListener(listener);
    m_sceneComponentAddedListeners.clear();
    if (driver != nullptr)
        driver->SetSwapchainWillResizeCallback(nullptr);
    DrainJobSystem();
    if (m_runtimeAssetRefreshTask.valid())
        m_runtimeAssetRefreshTask.wait();
    ShutdownThreadedRendering();
    // A second live application/driver may still use the process-wide graph.
    if (!NLS::Render::RenderingThreadSystem::HasRenderingThreadOwners())
        NLS::Base::ShutdownGlobalTaskGraph();
    m_jobSystemLifetime.Shutdown();

    // Resident preview packages contain ResourceHandles whose destructors
    // release leases through resourceLifetimeRegistry. Drop every Context
    // owner while the registry and resource managers are still alive.
    ClearSceneResidentPrefabPreviewLeases();
    if (residentPrefabPreviewRegistry != nullptr)
    {
        residentPrefabPreviewRegistry->SetInactiveBudgetBytes(0u);
        residentPrefabPreviewRegistry.reset();
    }

    // Drop UI texture registrations while the driver and texture manager are
    // still alive; the resolver caches RHI texture views.
    NLS::UI::ClearUIDocumentResourceResolver();

    meshManager.UnloadResources();
    textureManager.UnloadResources();
    shaderManager.UnloadResources();
    materialManager.UnloadResources();

    NLS::Core::ServiceLocator::Remove<NLS::Engine::AssetLoadService>();
    NLS::Core::ServiceLocator::Remove<NLS::Engine::RuntimeAssetDatabase>();
    if (runtimeAssetDatabase)
        runtimeAssetDatabase->Deactivate();
    NLS::Core::ServiceLocator::Remove<MaterialManager>();
    NLS::Core::ServiceLocator::Remove<ShaderManager>();
    NLS::Core::ServiceLocator::Remove<TextureManager>();
    NLS::Core::ServiceLocator::Remove<MeshManager>();
    NLS::Core::ServiceLocator::Remove<ResourceLifetimeRegistry>();
    // The process plugin host survives a project switch. Project services must
    // disappear before PreEngine runs again, rather than expose dead pointers
    // until the next Context happens to overwrite them.
    const auto removeOwnedService=[]<typename T>(T* service) {
        if (service && NLS::Core::ServiceLocator::Contains<T>() &&
            &NLS::Core::ServiceLocator::Get<T>()==service)
            NLS::Core::ServiceLocator::Remove<T>();
    };
    removeOwnedService(this);
    removeOwnedService(driver.get());
    removeOwnedService(window.get());
    removeOwnedService(inputManager.get());
    removeOwnedService(&sceneManager);
    removeOwnedService(&taskProgress);
}

void Context::ShutdownThreadedRendering()
{
    if (driver != nullptr)
    {
        driver->SetSwapchainWillResizeCallback(nullptr);
        NLS::Engine::SceneRenderStoreRegistry::ReleaseAll();
        driver->ShutdownThreadedRendering();
    }
}

void Context::DrainJobSystem()
{
    if (m_jobSystemLifetime.ownsJobSystem)
        NLS::Base::DrainAcceptedJobs([]
        {
            (void)NLS::Render::RenderingThreadSystem::PumpGameThreadTasks(64u);
        });
}

void Context::ResetProjectSettings()
{
    projectSettings.RemoveAll();
    // The display mode, by name (PlayerSettings d3d11FullscreenMode). Kept beside the boolean
    // rather than replacing it so an existing project file keeps loading: the boolean still
    // means what it always did (borderless), and this key is the form Game
    // reads first. See Project/Game/Core/Context.cpp ResolveDisplayMode.
    projectSettings.Add<std::string>("fullscreen_mode", "Windowed");
    projectSettings.Add<std::string>("executable_name", "Game");
    projectSettings.Add<std::string>("start_scene", "");
    projectSettings.Add<std::string>("last_opened_scene", "");
    projectSettings.Add<int>("opengl_major", 4);
    projectSettings.Add<int>("opengl_minor", 3);
}

bool Context::IsProjectSettingsIntegrityVerified()
{
    return projectSettings.IsKeyExisting("executable_name") && projectSettings.IsKeyExisting("start_scene") && projectSettings.IsKeyExisting("opengl_major") && projectSettings.IsKeyExisting("opengl_minor");
}

void Context::ApplyProjectSettings()
{
}

bool Context::RefreshRuntimeAssetDatabaseFromArtifactDB()
{
    const auto revision = std::pair{
        m_artifactCommitRevision ? m_artifactCommitRevision->load(std::memory_order_acquire) : 0u,
        m_manualRuntimeAssetRefreshRevision};
    auto snapshot = LoadEditorRuntimeManifestSnapshot(std::filesystem::path(projectPath), true);
    // Keep the last valid snapshot when a concurrent import has not published one yet.
    if (!snapshot)
        return false;
    PublishRuntimeAssetDatabase(CreateEditorRuntimeAssetDatabase(std::move(*snapshot), projectPath));
    WarmSessionPrefabArtifactDatabase(std::filesystem::path(projectPath));
    m_seenRuntimeAssetRevision = revision;
    m_appliedRuntimeAssetRevision = revision;
    return true;
}

void Context::PublishRuntimeAssetDatabase(NLS::Engine::RuntimeAssetDatabase database)
{
    m_pendingRuntimeAssetDatabase = std::make_shared<NLS::Engine::RuntimeAssetDatabase>(std::move(database));
    if (assetLoadService)
        assetLoadService->SetManifestSnapshot(m_pendingRuntimeAssetDatabase);
    else
    {
        assetLoadService = std::make_shared<NLS::Engine::AssetLoadService>(
            m_pendingRuntimeAssetDatabase, projectPath, &resourceLifetimeRegistry);
        NLS::Engine::BindPublishedGpuAssets(assetLoadService, meshManager, materialManager, textureManager, shaderManager,
            NLS::Engine::PublishedArtifactMissPolicy::AllowSourceFallback);
        NLS::Core::ServiceLocator::Provide(*assetLoadService);
    }
    AdoptPendingRuntimeAssetDatabase();
}

void Context::AdoptPendingRuntimeAssetDatabase()
{
    if (!m_pendingRuntimeAssetDatabase || !assetLoadService ||
        assetLoadService->CurrentManifestSnapshot().get() != m_pendingRuntimeAssetDatabase.get())
        return;
    // Keep the previous locator target alive until the new pointer is installed.
    auto previous = std::move(runtimeAssetDatabase);
    runtimeAssetDatabase = std::move(m_pendingRuntimeAssetDatabase);
    runtimeAssetDatabase->Activate();
    NLS::Editor::AssetDatabase::SetResidentPrefabPreviewRegistry(
        residentPrefabPreviewRegistry, NLS::Editor::MakeProjectEditorAssetRoots(std::filesystem::path(projectPath)));
    NLS::Core::ServiceLocator::Provide<NLS::Engine::RuntimeAssetDatabase>(*runtimeAssetDatabase);
    (void)previous;
    NLS_LOG_INFO(
        "Editor runtime asset database refreshed from ArtifactDB: entries=" +
        std::to_string(runtimeAssetDatabase->GetManifest().entries.size()));
}

void Context::RequestRuntimeAssetDatabaseRefresh()
{
    ++m_manualRuntimeAssetRefreshRevision;
}

void Context::PumpRuntimeAssetDatabaseRefresh()
{
    AdoptPendingRuntimeAssetDatabase();
    if (!m_artifactCommitRevision)
        return;
    const auto revision = [this]
    {
        return std::pair{m_artifactCommitRevision->load(std::memory_order_acquire),
            m_manualRuntimeAssetRefreshRevision};
    };
    auto current = revision();
    const auto now = std::chrono::steady_clock::now();
    if (current != m_seenRuntimeAssetRevision)
    {
        m_seenRuntimeAssetRevision = current;
        m_runtimeAssetRefreshDue = now + std::chrono::milliseconds(200);
    }
    if (m_runtimeAssetRefreshTask.valid() &&
        m_runtimeAssetRefreshTask.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            auto snapshot = m_runtimeAssetRefreshTask.get();
            current = revision();
            if (snapshot && m_inFlightRuntimeAssetRevision == current)
            {
                auto database = CreateEditorRuntimeAssetDatabase(std::move(*snapshot), projectPath);
                const auto databasePath = NLS::Core::ArtifactDatabasePathForProject(projectPath);
                std::unique_lock databaseLock(
                    NLS::Core::ArtifactDatabasePathMutex(databasePath), std::try_to_lock);
                current = revision();
                if (databaseLock.owns_lock() && m_inFlightRuntimeAssetRevision == current)
                {
                    PublishRuntimeAssetDatabase(std::move(database));
                    m_appliedRuntimeAssetRevision = current;
                }
                else if (!databaseLock.owns_lock())
                    m_runtimeAssetRefreshDue = now + std::chrono::milliseconds(200);
            }
            else if (!snapshot)
                m_runtimeAssetRefreshDue = now + std::chrono::seconds(1);
        }
        catch (const std::exception& exception)
        {
            NLS_LOG_WARNING("Runtime asset database refresh failed: " + std::string(exception.what()));
            m_runtimeAssetRefreshDue = now + std::chrono::seconds(1);
        }
    }
    if (m_runtimeAssetRefreshTask.valid() || current == m_appliedRuntimeAssetRevision ||
        now < m_runtimeAssetRefreshDue)
        return;
    m_inFlightRuntimeAssetRevision = current;
    const auto root = std::filesystem::path(projectPath);
    try
    {
        m_runtimeAssetRefreshTask = StartRuntimeManifestRead(root);
    }
    catch (const std::exception& exception)
    {
        NLS_LOG_WARNING("Could not schedule runtime asset database refresh: " + std::string(exception.what()));
        m_runtimeAssetRefreshDue = now + std::chrono::seconds(1);
    }
}

NLS::Editor::StartupAssetPreimportCacheAnalysisTask&
Context::GetStartupAssetPreimportCacheAnalysisTask()
{
    return m_startupAssetPreimportCacheAnalysisTask;
}

std::pair<NLS::Editor::AssetFileWatcher, NLS::Editor::AssetFileWatcher>
Context::TakeStartupAssetWatchers()
{
    return {
        std::move(m_startupEngineAssetsWatcher),
        std::move(m_startupProjectAssetsWatcher)
    };
}

void Context::SetWaitForStartupAssets(std::function<void()> waiter)
{
    waitForStartupAssets = std::move(waiter);
}

void Context::WaitForStartupAssets()
{
    if (waitForStartupAssets)
        waitForStartupAssets();
}

void Context::PresentStartupProgressFrame(
    const std::string& label,
    const float normalizedProgress,
    const std::string& detail)
{
    std::lock_guard lock(m_progressDialogMutex);
    m_lastStartupProgress = std::max(m_lastStartupProgress, std::clamp(normalizedProgress, 0.0f, 1.0f));
    if (auto* splash = EditorSplashScreen::Instance();
        splash != nullptr && splash->SuppressesNativeProgressDialog())
    {
        // The splash (still starting, or already visible) is the startup
        // progress surface; showing the native dialog alongside it duplicates
        // the same label and progress. Updates while starting are buffered
        // by the splash and painted once its window appears. The native
        // dialog is only the fallback for a disabled or failed splash.
        splash->Update(label, m_lastStartupProgress, detail);
        return;
    }
    if (m_startupShellReady)
        return;
    if (m_nativeProgressDialog == nullptr)
        m_nativeProgressDialog = std::make_unique<NativeProgressDialog>();

    m_nativeProgressDialog->Update(label, m_lastStartupProgress);
}

void Context::CompleteStartupProgress()
{
    std::unique_ptr<NativeProgressDialog> dialog;
    {
        std::lock_guard lock(m_progressDialogMutex);
        m_startupShellReady = true;
        if (m_nativeProgressDialog != nullptr)
        {
            m_lastStartupProgress = 1.0f;
            const auto* splash = EditorSplashScreen::Instance();
            if (splash == nullptr || !splash->SuppressesNativeProgressDialog())
                m_nativeProgressDialog->Update("Opening editor", 1.0f);
            dialog = std::move(m_nativeProgressDialog);
        }
    }

    if (dialog != nullptr)
    {
        dialog->Close();
    }

    if (window != nullptr)
    {
        if (windowSettings.maximized)
            window->Maximize();
        else
            window->Show();
        window->Focus();
    }

    if (auto* splash = EditorSplashScreen::Instance();
        splash != nullptr && splash->SuppressesNativeProgressDialog())
    {
        if (splash->IsVisible())
            splash->Update("Opening editor", 1.0f);
        // Also hides a still-starting splash so it cannot pop up after the
        // editor window; Hide() joins the thread, which honours the hide
        // request as soon as its window exists.
        splash->Hide();
    }
}

bool Context::IsNativeStartupProgressAvailable() const
{
    std::lock_guard lock(m_progressDialogMutex);
    return m_nativeProgressDialog != nullptr && m_nativeProgressDialog->IsAvailable();
}

void Context::PresentTaskProgress(
    const uint64_t taskKey,
    const std::string& label,
    const float normalizedProgress,
    std::function<void()> cancelHandler,
    EditorTaskHandle task)
{
    const bool sharedTask = static_cast<bool>(task);
    std::lock_guard lock(m_progressDialogMutex);
    if (sharedTask && !task.IsRunning()) return;
    if (m_nativeProgressDialog == nullptr)
        m_nativeProgressDialog = std::make_unique<NativeProgressDialog>();

    auto& trackedTask = m_taskProgressByKey[taskKey];
    if (!trackedTask)
        trackedTask = task ? task : taskProgress.BeginTask("Editor operation", label, normalizedProgress, cancelHandler);

    if (!m_taskProgressVisible || m_activeTaskProgressKey != taskKey)
    {
        m_lastTaskProgress = 0.0f;
        m_activeTaskProgressKey = taskKey;
        m_taskProgressVisible = true;
        m_nativeTaskProgress = trackedTask;
    }

    m_lastTaskProgress = std::max(m_lastTaskProgress, std::clamp(normalizedProgress, 0.0f, 1.0f));
    // Import tasks already report local progress through their bridge. Reusing
    // the handle here avoids counting the native dialog as a second operation.
    if (!sharedTask) m_nativeTaskProgress.Update(label, m_lastTaskProgress);
    m_nativeProgressDialog->Update(
        label,
        m_lastTaskProgress,
        std::move(cancelHandler),
        window != nullptr ? window->GetNativeWindowHandle() : nullptr,
        false);
}

void Context::CompleteTaskProgress(
    const uint64_t taskKey,
    const std::string& label,
    const EditorTaskState terminal)
{
    std::unique_ptr<NativeProgressDialog> dialog;
    {
        std::lock_guard lock(m_progressDialogMutex);
        if (const auto tracked = m_taskProgressByKey.find(taskKey); tracked != m_taskProgressByKey.end())
        {
            tracked->second.Finish(terminal, label);
            m_taskProgressByKey.erase(tracked);
        }
        if (!m_taskProgressVisible || m_activeTaskProgressKey != taskKey)
            return;

        if (m_nativeProgressDialog != nullptr)
        {
            m_nativeProgressDialog->Update(label, 1.0f);
            dialog = std::move(m_nativeProgressDialog);
        }

        m_lastTaskProgress = 0.0f;
        m_activeTaskProgressKey = 0u;
        m_taskProgressVisible = false;
        m_nativeTaskProgress.Finish(terminal, label);
        m_nativeTaskProgress = {};
    }

    if (dialog != nullptr)
    {
        dialog->Close();
    }
}

void Context::CompleteTaskProgress(const std::string& label)
{
    uint64_t key = 0;
    {
        std::lock_guard lock(m_progressDialogMutex);
        if (!m_taskProgressVisible)
            return;
        key = m_activeTaskProgressKey;
    }
    CompleteTaskProgress(key, label);
}

void Context::ClearSceneResidentPrefabPreviewLeases()
{
    sceneResidentPrefabPreviewLeases.clear();
}

const Render::EngineDiagnosticsSettings& Context::GetDiagnosticsSettings() const
{
    return m_diagnosticsSettings;
}

NLS::Editor::AssetThumbnailFeatureConfig
Context::GetAssetThumbnailFeatureConfig() const
{
    const auto& settings = m_diagnosticsSettings;
    NLS::Editor::AssetThumbnailFeatureConfig config;
    config.residentPrefabPreview = settings.editorThumbnailResidentPrefabPreview;
    config.previewProxyPool = settings.editorThumbnailPreviewProxyPool;
    config.atlas = settings.editorThumbnailAtlas;
    config.readbackRing = settings.editorThumbnailReadbackRing;
    config.adaptiveBudget = settings.editorThumbnailAdaptiveBudget;
    config.explicitLanes = settings.editorThumbnailExplicitLanes;
    if (!settings.editorThumbnailCacheRoot.empty())
    {
        config.cacheRoot = std::filesystem::path(settings.editorThumbnailCacheRoot);
        if (config.cacheRoot.is_relative())
            config.cacheRoot = std::filesystem::path(projectPath) / config.cacheRoot;
    }
    return config;
}
} // namespace NLS
