#include "Core/EditorSplashScreen.h"

#include "Debug/Logger.h"
#include "Profiling/Profiler.h"

#include <algorithm>
#include <cstdint>

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #pragma comment(lib, "Msimg32.lib")
#endif

namespace NLS::Editor
{
namespace
{
    std::atomic<EditorSplashScreen*> g_splashInstance = nullptr;

#ifdef _WIN32
    constexpr UINT kSplashApplyMessage = WM_APP + 41;
    constexpr UINT kSplashHideMessage = WM_APP + 42;
    constexpr wchar_t kSplashWindowClassName[] = L"NullusEditorSplashScreen";
    constexpr int kSplashClientWidth = 640;
    constexpr int kSplashClientHeight = 400;

    std::wstring ToWide(const std::string& text)
    {
        if (text.empty())
            return {};
        const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (count <= 0)
            return std::wstring(text.begin(), text.end());
        std::wstring wide(static_cast<size_t>(count), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), count);
        return wide;
    }

    std::string ToNarrow(const std::wstring& text)
    {
        if (text.empty())
            return {};
        const int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
        if (count <= 0)
            return {};
        std::string narrow(static_cast<size_t>(count), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), narrow.data(), count, nullptr, nullptr);
        return narrow;
    }

    // Single-line labels never wrap: overflow is truncated with an ellipsis
    // measured against the given font and pixel width.
    std::string EllipsizeText(HDC deviceContext, HFONT font, const int maxWidth, const std::string& text)
    {
        if (deviceContext == nullptr || text.empty() || maxWidth <= 0)
            return text;

        const std::wstring wide = ToWide(text);
        HGDIOBJ previousFont = font != nullptr ? SelectObject(deviceContext, font) : nullptr;

        SIZE fullSize {};
        GetTextExtentPoint32W(deviceContext, wide.data(), static_cast<int>(wide.size()), &fullSize);

        std::string result = text;
        if (fullSize.cx > maxWidth)
        {
            // Middle truncation: keep the head (task/object prefix) and the
            // tail (counters/suffix) so both stay readable on one line.
            const std::wstring ellipsis = L"\u2026";
            SIZE ellipsisSize {};
            GetTextExtentPoint32W(deviceContext, ellipsis.data(), static_cast<int>(ellipsis.size()), &ellipsisSize);
            const int budget = maxWidth - ellipsisSize.cx;
            if (budget > 0)
            {
                const auto measurePrefix = [&](const int charCount)
                {
                    SIZE size {};
                    GetTextExtentPoint32W(deviceContext, wide.data(), charCount, &size);
                    return size.cx;
                };
                const auto measureSuffix = [&](const int charCount)
                {
                    SIZE size {};
                    const int begin = static_cast<int>(wide.size()) - charCount;
                    GetTextExtentPoint32W(
                        deviceContext, wide.data() + begin, charCount, &size);
                    return size.cx;
                };

                int headLow = 0;
                int headHigh = static_cast<int>(wide.size());
                const int headBudget = budget * 3 / 5;
                while (headLow < headHigh)
                {
                    const int mid = (headLow + headHigh + 1) / 2;
                    if (measurePrefix(mid) <= headBudget)
                        headLow = mid;
                    else
                        headHigh = mid - 1;
                }

                const int tailBudget = budget - measurePrefix(headLow);
                int tailLow = 0;
                int tailHigh = static_cast<int>(wide.size()) - headLow;
                while (tailLow < tailHigh)
                {
                    const int mid = (tailLow + tailHigh + 1) / 2;
                    if (measureSuffix(mid) <= tailBudget)
                        tailLow = mid;
                    else
                        tailHigh = mid - 1;
                }

                result = ToNarrow(
                    wide.substr(0, static_cast<size_t>(headLow)) + ellipsis +
                    wide.substr(wide.size() - static_cast<size_t>(tailLow)));
            }
        }

        if (previousFont != nullptr)
            SelectObject(deviceContext, previousFont);
        return result;
    }

    EditorSplashScreen* SplashFromWindow(HWND windowHandle)
    {
        return reinterpret_cast<EditorSplashScreen*>(
            GetWindowLongPtrW(windowHandle, GWLP_USERDATA));
    }

    LRESULT CALLBACK SplashWindowProc(HWND windowHandle, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_NCCREATE)
        {
            const auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(windowHandle, GWLP_USERDATA,
                reinterpret_cast<LONG_PTR>(createStruct->lpCreateParams));
        }
        else if (message == WM_CLOSE)
        {
            return 0;
        }
        else if (message == kSplashHideMessage)
        {
            DestroyWindow(windowHandle);
            return 0;
        }
        else if (message == WM_TIMER)
        {
            if (auto* splash = SplashFromWindow(windowHandle))
                splash->TickHeartbeat();
            return 0;
        }
        else if (message == WM_ERASEBKGND)
        {
            return 1;
        }
        else if (message == WM_PAINT)
        {
            if (auto* splash = SplashFromWindow(windowHandle))
            {
                PAINTSTRUCT paint {};
                HDC screenDC = BeginPaint(windowHandle, &paint);
                // Flicker-free layered paint: compose the whole frame
                // (background, text, progress bar) into an off-screen DIB
                // section and present it atomically with UpdateLayeredWindow.
                // A plain BitBlt into a layered window would copy the source
                // bitmap's zero alpha and make the window fully transparent.
                RECT clientRect {};
                GetClientRect(windowHandle, &clientRect);
                const int width = clientRect.right - clientRect.left;
                const int height = clientRect.bottom - clientRect.top;
                HDC memoryDC = width > 0 && height > 0 ? CreateCompatibleDC(screenDC) : nullptr;
                void* dibBits = nullptr;
                HBITMAP dibSection = nullptr;
                if (memoryDC != nullptr)
                {
                    BITMAPINFO bitmapInfo {};
                    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bitmapInfo.bmiHeader.biWidth = width;
                    bitmapInfo.bmiHeader.biHeight = -height;
                    bitmapInfo.bmiHeader.biPlanes = 1;
                    bitmapInfo.bmiHeader.biBitCount = 32;
                    bitmapInfo.bmiHeader.biCompression = BI_RGB;
                    dibSection = CreateDIBSection(screenDC, &bitmapInfo, DIB_RGB_COLORS, &dibBits, nullptr, 0);
                }
                if (memoryDC != nullptr && dibSection != nullptr && dibBits != nullptr)
                {
                    HGDIOBJ previousBitmap = SelectObject(memoryDC, dibSection);
                    splash->PaintBackground(memoryDC);
                    auto* pixels = static_cast<std::uint32_t*>(dibBits);
                    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
                    for (std::size_t i = 0; i < pixelCount; ++i)
                        pixels[i] |= 0xFF000000u;
                    RECT windowRect {};
                    GetWindowRect(windowHandle, &windowRect);
                    POINT destination {windowRect.left, windowRect.top};
                    SIZE layeredSize {width, height};
                    POINT source {0, 0};
                    BLENDFUNCTION blend {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                    if (!UpdateLayeredWindow(windowHandle, nullptr, &destination, &layeredSize, memoryDC, &source, 0, &blend, ULW_ALPHA))
                        splash->PaintBackground(screenDC);
                    SelectObject(memoryDC, previousBitmap);
                    DeleteObject(dibSection);
                    DeleteDC(memoryDC);
                }
                else
                {
                    if (dibSection != nullptr)
                        DeleteObject(dibSection);
                    if (memoryDC != nullptr)
                        DeleteDC(memoryDC);
                    splash->PaintBackground(screenDC);
                }
                EndPaint(windowHandle, &paint);
                return 0;
            }
        }
        else if (message == WM_DESTROY)
        {
            PostQuitMessage(0);
        }
        return DefWindowProcW(windowHandle, message, wParam, lParam);
    }
#endif
}

    EditorSplashScreen* EditorSplashScreen::Instance()
    {
        return g_splashInstance.load();
    }

    EditorSplashScreen::EditorSplashScreen(const bool enabled)
        : m_enabled(enabled)
    {
        g_splashInstance.store(this);
        m_state.store(m_enabled ? State::Starting : State::Disabled);
        if (m_enabled)
            Show();
    }

    EditorSplashScreen::~EditorSplashScreen()
    {
        Hide();
        EditorSplashScreen* expected = this;
        g_splashInstance.compare_exchange_strong(expected, nullptr);
    }

    void EditorSplashScreen::Show()
    {
        if (!m_enabled)
        {
            m_state.store(State::Disabled);
            return;
        }
        if (m_thread.joinable())
        {
            // A failed thread has already exited; join it so a later Show()
            // (project-switch restart) can retry instead of being stuck.
            if (m_state.load() != State::Failed)
                return;
            m_thread.join();
        }

        {
            std::lock_guard lock(m_mutex);
            m_ready = false;
        }
        m_hidden.store(false);
        m_state.store(State::Starting);
        m_shownAt = std::chrono::steady_clock::now();
        m_lastUpdateAt = m_shownAt;
        try
        {
            m_thread = std::thread([this]
            {
                NLS_PROFILE_REGISTER_THREAD("Editor Splash Screen");
                try
                {
                    RunThread();
                }
                catch (...)
                {
                    if (!m_visible.load())
                        m_state.store(State::Failed);
                    MarkReady();
                }
            });
        }
        catch (...)
        {
            // Thread creation can fail under heavy system load; startup must
            // not die (or hang) because the cosmetic splash could not start.
            NLS_LOG_WARNING("Editor splash screen thread could not be started; continuing without it.");
            m_state.store(State::Failed);
            m_hidden.store(true);
            return;
        }

        std::unique_lock lock(m_mutex);
        if (!m_readyCondition.wait_for(lock, std::chrono::seconds(5), [this]
        {
            return m_ready;
        }))
        {
            // Do not block startup indefinitely on a starved splash thread;
            // if it does come up later, progress forwarding picks it up via
            // IsVisible() checks.
            NLS_LOG_WARNING("Editor splash screen did not become ready within 5s; continuing startup.");
        }
    }

    void EditorSplashScreen::Hide()
    {
        if (!m_enabled)
            return;

        m_hidden.store(true);
        m_visible.store(false);

#ifdef _WIN32
        HWND windowHandle = nullptr;
        {
            std::lock_guard lock(m_mutex);
            windowHandle = static_cast<HWND>(m_windowHandle);
        }
        if (windowHandle != nullptr)
            PostMessageW(windowHandle, kSplashHideMessage, 0, 0);
#endif

        if (m_thread.joinable())
            m_thread.join();
        if (m_state.load() != State::Failed)
            m_state.store(State::Hidden);
    }

    void EditorSplashScreen::Update(
        const std::string& label,
        const float normalizedProgress,
        const std::string& detail)
    {
        if (!m_enabled || m_hidden.load())
            return;

        {
            std::lock_guard lock(m_mutex);
            if (label != m_label)
                m_detailLabel = detail;
            else if (!detail.empty())
                m_detailLabel = detail;
            m_label = label;
            m_displayLabelOverride.clear();
            m_lastUpdateAt = std::chrono::steady_clock::now();
            m_progress = std::clamp(normalizedProgress, 0.0f, 1.0f);
            m_dirty = true;
        }

#ifdef _WIN32
        HWND windowHandle = nullptr;
        {
            std::lock_guard lock(m_mutex);
            windowHandle = static_cast<HWND>(m_windowHandle);
        }
        if (windowHandle != nullptr)
            PostMessageW(windowHandle, kSplashApplyMessage, 0, 0);
#endif
    }

    bool EditorSplashScreen::IsAvailable() const
    {
#ifdef _WIN32
        return m_enabled && m_visible.load();
#else
        return false;
#endif
    }

    void EditorSplashScreen::MarkReady()
    {
        std::lock_guard lock(m_mutex);
        m_ready = true;
        m_readyCondition.notify_all();
    }

    void EditorSplashScreen::RunThread()
    {
#ifdef _WIN32
        WNDCLASSEXW windowClass {};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = SplashWindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        windowClass.lpszClassName = kSplashWindowClassName;
        if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        {
            NLS_LOG_WARNING("Editor splash screen failed to register its window class.");
            m_state.store(State::Failed);
            MarkReady();
            return;
        }

        constexpr DWORD windowStyle = WS_POPUP | WS_VISIBLE;
        constexpr DWORD windowExStyle = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
        RECT windowRect {0, 0, kSplashClientWidth, kSplashClientHeight};
        AdjustWindowRectEx(&windowRect, windowStyle, FALSE, windowExStyle);
        const int width = windowRect.right - windowRect.left;
        const int height = windowRect.bottom - windowRect.top;

        RECT workArea {0, 0, 1920, 1080};
        if (const HMONITOR monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
            monitor != nullptr)
        {
            MONITORINFO monitorInfo {};
            monitorInfo.cbSize = sizeof(monitorInfo);
            if (GetMonitorInfoW(monitor, &monitorInfo))
                workArea = monitorInfo.rcWork;
        }
        const int windowLeft = workArea.left + std::max<LONG>(0, (workArea.right - workArea.left - width) / 2);
        const int windowTop = workArea.top + std::max<LONG>(0, (workArea.bottom - workArea.top - height) / 2);

        HWND windowHandle = CreateWindowExW(
            windowExStyle,
            kSplashWindowClassName,
            L"Nullus Editor",
            windowStyle,
            windowLeft,
            windowTop,
            width,
            height,
            nullptr,
            nullptr,
            GetModuleHandleW(nullptr),
            this);
        if (windowHandle == nullptr)
        {
            NLS_LOG_WARNING("Editor splash screen failed to create its window.");
            m_state.store(State::Failed);
            MarkReady();
            return;
        }
        {
            std::lock_guard lock(m_mutex);
            m_windowHandle = windowHandle;
        }
        // No SetLayeredWindowAttributes: opacity comes from the per-pixel
        // alpha presented via UpdateLayeredWindow (mixing LWA_ALPHA with
        // ULW_ALPHA makes UpdateLayeredWindow fail with ERROR_INVALID_PARAMETER).

        HFONT titleFont = CreateFontW(
            -36, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        {
            std::lock_guard lock(m_mutex);
            m_titleFont = titleFont;
        }

        m_visible.store(true);
        m_state.store(State::Visible);
        SetTimer(windowHandle, 1u, 500u, nullptr);
        ShowWindow(windowHandle, SW_SHOWNOACTIVATE);
        SetWindowPos(windowHandle, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        MarkReady();
        (void)ApplyPendingState();
        UpdateWindow(windowHandle);
        // Hide() may have run (with no window handle to post to) while this
        // thread was still starting; honour it instead of blocking in the
        // message loop forever with nobody left to post the hide message.
        if (m_hidden.load())
            PostMessageW(windowHandle, kSplashHideMessage, 0, 0);

        MSG message {};
        while (GetMessageW(&message, nullptr, 0, 0) > 0)
        {
            if (message.hwnd == windowHandle && message.message == kSplashApplyMessage)
            {
                (void)ApplyPendingState();
                continue;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        if (windowHandle != nullptr && IsWindow(windowHandle))
            DestroyWindow(windowHandle);
        {
            std::lock_guard lock(m_mutex);
            m_windowHandle = nullptr;
            m_titleFont = nullptr;
            m_ready = false;
        }
        if (titleFont != nullptr)
            DeleteObject(titleFont);
        m_visible.store(false);
        if (m_state.load() == State::Visible)
            m_state.store(State::Hidden);
#else
        m_state.store(State::Failed);
        MarkReady();
#endif
    }

    void EditorSplashScreen::PaintBackground(void* deviceContext)
    {
#ifdef _WIN32
        HDC dc = static_cast<HDC>(deviceContext);
        HWND windowHandle = static_cast<HWND>(m_windowHandle);
        if (dc == nullptr || windowHandle == nullptr)
            return;

        RECT clientRect {};
        GetClientRect(windowHandle, &clientRect);
        const int width = clientRect.right - clientRect.left;
        const int height = clientRect.bottom - clientRect.top;
        if (width <= 0 || height <= 0)
            return;

        // Solid background for now; custom PNG artwork replaces this later.
        {
            HBRUSH backgroundBrush = CreateSolidBrush(RGB(10, 15, 26));
            FillRect(dc, &clientRect, backgroundBrush);
            DeleteObject(backgroundBrush);
        }

        // All text is painted here (no child static controls) into the
        // double-buffered device context supplied by WM_PAINT: labels can
        // never ghost or show opaque control backgrounds.
        {
            std::string labelText;
            std::string detailText;
            float progressValue = 0.0f;
            {
                std::lock_guard lock(m_mutex);
                labelText = m_label;
                detailText = m_detailLabel;
                progressValue = m_progress;
                if (!m_displayLabelOverride.empty())
                {
                    if (detailText.empty())
                        labelText = m_displayLabelOverride;
                    else
                        detailText = m_displayLabelOverride;
                }
            }

            const int textWidth = width - 96;
            HFONT titleFont = static_cast<HFONT>(m_titleFont);
            HFONT defaultFont = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
            const int previousBkMode = SetBkMode(dc, TRANSPARENT);

            if (titleFont != nullptr)
            {
                HGDIOBJ previousTitleFont = SelectObject(dc, titleFont);
                SetTextColor(dc, RGB(255, 255, 255));
                const std::wstring titleWide = ToWide(
                    EllipsizeText(dc, titleFont, textWidth, "Nullus Editor"));
                TextOutW(dc, 48, 152, titleWide.data(), static_cast<int>(titleWide.size()));
                SelectObject(dc, previousTitleFont);
            }

            if (defaultFont != nullptr)
            {
                HGDIOBJ previousBodyFont = SelectObject(dc, defaultFont);
                SetTextColor(dc, RGB(191, 219, 254));
                const std::wstring labelWide = ToWide(
                    EllipsizeText(dc, defaultFont, textWidth, labelText));
                TextOutW(dc, 48, 290, labelWide.data(), static_cast<int>(labelWide.size()));

                SetTextColor(dc, RGB(148, 163, 184));
                const std::wstring detailWide = ToWide(
                    EllipsizeText(dc, defaultFont, textWidth, detailText));
                TextOutW(dc, 48, 316, detailWide.data(), static_cast<int>(detailWide.size()));
                SelectObject(dc, previousBodyFont);
            }

            // Owner-drawn progress track/fill: repainting a themed progress
            // control on every state change flickered visibly.
            {
                const int barX = 48;
                const int barY = 344;
                const int barWidth = textWidth;
                const int barHeight = 18;

                HBRUSH trackBrush = CreateSolidBrush(RGB(30, 41, 59));
                HGDIOBJ previousTrackBrush = SelectObject(dc, trackBrush);
                HPEN trackPen = CreatePen(PS_SOLID, 1, RGB(51, 65, 85));
                HGDIOBJ previousTrackPen = SelectObject(dc, trackPen);
                RoundRect(dc, barX, barY, barX + barWidth, barY + barHeight, 8, 8);
                SelectObject(dc, previousTrackPen);
                DeleteObject(trackPen);
                SelectObject(dc, previousTrackBrush);
                DeleteObject(trackBrush);

                const float clampedProgress = std::clamp(progressValue, 0.0f, 1.0f);
                const int fillWidth = static_cast<int>(barWidth * clampedProgress);
                if (fillWidth > 0)
                {
                    HBRUSH fillBrush = CreateSolidBrush(RGB(59, 130, 246));
                    HGDIOBJ previousFillBrush = SelectObject(dc, fillBrush);
                    HPEN fillPen = CreatePen(PS_SOLID, 1, RGB(59, 130, 246));
                    HGDIOBJ previousFillPen = SelectObject(dc, fillPen);
                    const int innerRight = std::min(barX + barWidth - 2, barX + 2 + fillWidth);
                    if (innerRight > barX + 2)
                    {
                        RoundRect(dc, barX + 2, barY + 2, innerRight, barY + barHeight - 2, 6, 6);
                    }
                    SelectObject(dc, previousFillPen);
                    DeleteObject(fillPen);
                    SelectObject(dc, previousFillBrush);
                    DeleteObject(fillBrush);
                }
            }

            SetBkMode(dc, previousBkMode);
        }

#endif
    }

    void EditorSplashScreen::TickHeartbeat()
    {
#ifdef _WIN32
        if (!m_visible.load() || m_hidden.load())
            return;

        HWND windowHandle = nullptr;
        {
            std::lock_guard lock(m_mutex);
            const auto now = std::chrono::steady_clock::now();
            if (now - m_lastUpdateAt < std::chrono::seconds(1))
                return;
            const auto staleSeconds =
                std::chrono::duration_cast<std::chrono::seconds>(now - m_lastUpdateAt).count();
            const std::string& animationTarget = m_detailLabel.empty() ? m_label : m_detailLabel;
            m_displayLabelOverride =
                animationTarget + std::string(static_cast<size_t>(staleSeconds % 4), '.');
            m_dirty = true;
            windowHandle = static_cast<HWND>(m_windowHandle);
        }
        if (windowHandle != nullptr)
            PostMessageW(windowHandle, kSplashApplyMessage, 0, 0);
#endif
    }

    bool EditorSplashScreen::ApplyPendingState()
    {
#ifdef _WIN32
        HWND windowHandle = nullptr;
        {
            std::lock_guard lock(m_mutex);
            if (!m_dirty)
                return true;
            windowHandle = static_cast<HWND>(m_windowHandle);
            m_dirty = false;
        }
        if (windowHandle == nullptr)
            return false;

        // Everything (background, text, progress bar) is owner-drawn in
        // PaintBackground; one full repaint per state change keeps exactly
        // one copy of every line and never flickers a child control.
        InvalidateRect(windowHandle, nullptr, FALSE);
        return true;
#else
        (void)this;
        return false;
#endif
    }
}
