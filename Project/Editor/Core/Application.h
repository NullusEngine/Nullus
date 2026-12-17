#pragma once

#include "Context.h"
#include "Editor.h"
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <thread>
#include <exception>
#include <string>
#include <optional>
#include <vector>
#include "Math/Vector2.h"
#include "Rendering/Settings/EGraphicsBackend.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Core/EditorCameraPerformanceBenchmark.h"
#include "Core/EditorLaunchArgs.h"

namespace NLS
{
	namespace Editor
	{
		/**
		* Entry point of Editor
		*/
		class Application
		{
		public:
			/**
			* Constructor
			* @param p_projectPath
			* @param p_projectName
			* @param p_backendOverride optional backend override from command line
			* @param p_renderDocOverride optional one-shot RenderDoc override from command line
			*/
            Application(const std::string& p_projectPath, const std::string& p_projectName,
                std::optional<Render::EGraphicsBackend> p_backendOverride = std::nullopt,
                std::optional<Render::RenderDocSettings> p_renderDocOverride = std::nullopt,
                std::optional<Render::EngineDiagnosticsSettings> p_diagnosticsOverride = std::nullopt,
                StartupResourcePipeline p_startupResourcePipeline = DefaultStartupResourcePipeline(),
                bool p_dx12DebugLayer = false,
                std::chrono::steady_clock::time_point p_launchBegin = {});

			/**
			* Destructor
			*/
			~Application();

			/**
			* Run the app
			*/
			void Run();

			void TickFrame(float p_deltaTime, bool p_pollEvents);
			void TickResizeFrame();
			void QueueResizeTick();
			void FlushDeferredResizeTick();

			/**
			* Returns true if the app is running
			*/
			bool IsRunning() const;
			/** Returns true only after startup progress has shown the main editor window. */
			bool DidShowEditorWindow() const;
			bool DidRunSuccessfully() const;

		private:
			void RunEditorFrame(float deltaTime);
			void RethrowResizeCallbackException();
			bool WaitForStartupSceneRendererResources();
			void SyncPlatformSwapchainToFramebufferSize();
			void PaceIdleFrameIfNeeded();
			EditorCameraPerformanceTelemetry CaptureCameraPerformanceTelemetry() const;
			bool FinalizeCameraPerformanceBenchmark();
			void StartBackgroundStartupImport(const NLS::Editor::StartupAssetPreimportOptions& options);
			void PollStartupImportCompletion();
			void HandleStartupImportFinished(const NLS::Editor::StartupAssetPreimportResult& result);
			void WaitForStartupImport();
			bool IsStartupImportRunning() const
			{
				return m_startupImportRunning.load(std::memory_order_acquire);
			}
			bool m_isPollingEvents = false;
			// Validation runs wait for all renderer-resolution states spawned by startup, not
			// only scene-load-budget owners, so the trace observes settled resources.
			bool m_validationRun = false;
			// Process launch origin passed from Main; startup milestones share this basis.
			std::chrono::steady_clock::time_point m_launchBegin{};
			bool m_isResizeTicking = false;
			bool m_isTicking = false;
				mutable bool m_isPreparingClose = false;
			bool m_pendingResizeTick = false;
			std::exception_ptr m_resizeCallbackException;
			bool m_lastFrameHadTransientInput = false;
			bool m_hasLastIdlePacingMousePosition = false;
			Maths::Vector2 m_lastIdlePacingMousePosition;
			bool m_hasLastNativeResizeTickSize = false;
			Maths::Vector2 m_lastNativeResizeTickSize;
			std::chrono::steady_clock::time_point m_lastEditorFrameCompletedTime;
			std::optional<Maths::Vector2> m_lastRequestedSwapchainSize;
			bool m_logNextEditorFrameStages = false;
			bool m_editorWindowShown = false;
			bool m_runSucceeded = true;
			bool m_cameraPerformanceTelemetryBeforeCaptured = false;
			uint64_t m_cameraPerformancePublishedCameraStepCount = 0u;
			std::vector<double> m_cameraPerformanceFrameMs;
			std::vector<double> m_cameraPerformanceSettleFrameMs;
			EditorCameraPerformanceTelemetry m_cameraPerformanceTelemetryBefore;
			Context m_context;
			std::unique_ptr<Editor> m_editor;
			std::thread m_startupImportThread;
			std::atomic_bool m_startupImportCancel {false};
			std::atomic_bool m_startupImportRunning {false};
			std::atomic<double> m_startupImportProgress {0.0};
			std::mutex m_startupImportResultMutex;
			std::mutex m_startupImportLabelMutex;
			std::string m_startupImportLabel;
			std::optional<NLS::Editor::StartupAssetPreimportResult> m_startupImportResult;
			bool m_startupImportHandled = true;
		};
	}

}
