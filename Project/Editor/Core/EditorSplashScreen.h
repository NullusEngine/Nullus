#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace NLS::Editor
{
    /**
     * @brief Startup splash window shown from process launch until the editor window appears.
     * @note Runs on its own UI thread so startup work on the main thread never blocks painting.
     * The progress bar is a Nullus enhancement over a static splash bitmap.
     */
    class EditorSplashScreen
    {
    public:
        /**
         * @brief Lifecycle state of the splash window within one launch.
         * @note Starting/Visible mean the splash owns startup progress display;
         * Disabled/Failed mean callers must fall back to the native dialog.
         */
        enum class State
        {
            Disabled,
            Starting,
            Visible,
            Failed,
            Hidden,
        };
        /**
         * @brief Constructs the splash screen and starts its UI thread when enabled.
         * @param enabled False keeps every operation a no-op (validation and batch runs).
         */
        explicit EditorSplashScreen(bool enabled = true);

        EditorSplashScreen(const EditorSplashScreen&) = delete;
        EditorSplashScreen& operator=(const EditorSplashScreen&) = delete;

        /**
         * @brief Hides the splash window and stops its UI thread.
         */
        ~EditorSplashScreen();

        /**
         * @brief Returns the splash screen of the current launch, if any.
         * @return Active instance, or nullptr before construction and after destruction.
         */
        [[nodiscard]] static EditorSplashScreen* Instance();

        /**
         * @brief Shows the splash window, restarting its UI thread after a Hide.
         */
        void Show();

        /**
         * @brief Hides the splash window and joins its UI thread. Safe to call repeatedly.
         */
        void Hide();

        /**
         * @brief Posts a startup progress update to the splash window.
         * @param label Big-task status line shown under the splash title.
         * @param normalizedProgress Progress in [0, 1]; values outside are clamped.
         * @param detail Specific current item shown under the label. Empty keeps the
         * previous detail while the label is unchanged; a label change clears it.
         */
        void Update(const std::string& label, float normalizedProgress, const std::string& detail = {});

        /**
         * @brief Returns whether this instance was constructed enabled.
         * @return True when the splash may be shown.
         */
        [[nodiscard]] bool IsEnabled() const { return m_enabled; }

        /**
         * @brief Returns whether the native splash window is currently available.
         * @return True on platforms with a splash implementation once its thread is ready.
         */
        [[nodiscard]] bool IsAvailable() const;

        /**
         * @brief Returns whether the splash window is currently visible.
         * @return True while the splash window is shown.
         */
        [[nodiscard]] bool IsVisible() const { return m_visible.load(); }

        /**
         * @brief Returns the current lifecycle state of the splash window.
         * @return Current state; Starting means the UI thread has not shown the
         * window yet, Failed means it can no longer appear in this launch.
         */
        [[nodiscard]] State GetState() const { return m_state.load(); }

        /**
         * @brief Returns whether startup progress must go to the splash instead
         * of the native progress dialog.
         * @return True while Starting or Visible; false when Disabled, Failed,
         * Hidden, or when no splash instance exists.
         * @note Progress reported while Starting is buffered by Update() and
         * painted once the window appears, so no native dialog is created.
         */
        [[nodiscard]] bool SuppressesNativeProgressDialog() const
        {
            const State state = m_state.load();
            return state == State::Starting || state == State::Visible;
        }

        /**
         * @brief Returns when the splash was most recently shown.
         * @return Show time, or the default epoch when never shown.
         */
        [[nodiscard]] std::chrono::steady_clock::time_point ShownAt() const { return m_shownAt; }

        /**
         * @brief Animates the status label while no progress update has arrived recently.
         * @note Called from the splash window timer; a no-op while updates are flowing.
         */
        void TickHeartbeat();

        /**
         * @brief Paints the splash background artwork into a device context.
         * @param deviceContext HDC of the splash window client area.
         */
        void PaintBackground(void* deviceContext);

        /**
         * @brief Returns the native title font handle used by background painting.
         * @return Platform font handle as void*, or nullptr when not created.
         */
        [[nodiscard]] void* TitleFontHandle() const { return m_titleFont; }

    private:
        void RunThread();
        void MarkReady();
        bool ApplyPendingState();

        bool m_enabled = true;
        std::thread m_thread;
        std::mutex m_mutex;
        std::condition_variable m_readyCondition;
        bool m_ready = false;
        bool m_dirty = true;
        std::string m_label = "Starting editor";
        std::string m_detailLabel;
        std::string m_displayLabelOverride;
        std::chrono::steady_clock::time_point m_lastUpdateAt {};
        float m_progress = 0.0f;
        std::atomic<State> m_state {State::Disabled};
        std::atomic_bool m_visible = false;
        std::atomic_bool m_hidden = false;
        std::chrono::steady_clock::time_point m_shownAt {};
        void* m_windowHandle = nullptr;
        void* m_titleFont = nullptr;
    };
}
