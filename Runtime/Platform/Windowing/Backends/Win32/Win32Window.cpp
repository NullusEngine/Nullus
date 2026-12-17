#include "Win32Window.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <dwmapi.h>
#include <windowsx.h> // GET_X_LPARAM / GET_Y_LPARAM for WM_NCHITTEST
#include <shellapi.h> // DragQueryFileW / DragFinish / DragAcceptFiles for WM_DROPFILES
#include <Dbt.h> // DBT_DEVICEARRIVAL / DBT_DEVICEREMOVECOMPLETE for WM_DEVICECHANGE

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace NLS::Platform
{
namespace
{
constexpr wchar_t kWindowClassName[] = L"Nullus.Platform.Win32Window";
constexpr wchar_t kApplicationIconResourceName[] = L"NULLUS_APP_ICON";
// The class name is this backend's own, so no other window can be mistaken for ours.
// The refresh timer fires inside the modal sizing loop so a host can keep drawing; 16 ms is the
// interval the existing editor resize policy uses (ResizeRefreshPolicy's 16 ms coalescing).
constexpr UINT_PTR kResizeRefreshTimerId = 1u;
constexpr UINT kResizeRefreshIntervalMs = 16u;

void AdjustWindowRectForDpi(RECT& rect, const DWORD style, const DWORD exStyle, const HWND hwnd = nullptr)
{
    UINT dpi = hwnd != nullptr ? GetDpiForWindow(hwnd) : GetDpiForSystem();
    if (dpi == 0u)
        dpi = 96u;
    using AdjustWindowRectExForDpiFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
    static const auto adjustForDpi = reinterpret_cast<AdjustWindowRectExForDpiFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
    if (adjustForDpi == nullptr || !adjustForDpi(&rect, style, FALSE, exStyle, dpi))
        AdjustWindowRectEx(&rect, style, FALSE, exStyle);
}

int GetWindowMetricForDpi(const HWND hwnd, const int metric)
{
    UINT dpi = hwnd != nullptr ? GetDpiForWindow(hwnd) : GetDpiForSystem();
    if (dpi == 0u)
        dpi = 96u;
    using GetSystemMetricsForDpiFn = int(WINAPI*)(int, UINT);
    static const auto getForDpi = reinterpret_cast<GetSystemMetricsForDpiFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi"));
    return getForDpi != nullptr ? getForDpi(metric, dpi) : GetSystemMetrics(metric);
}

// Windows styles for a bordered, resizeable top-level window.
constexpr uint32_t kWsOverlappedWindow = WS_OVERLAPPEDWINDOW;
constexpr uint32_t kWsPopup = WS_POPUP;
constexpr uint32_t kWsCaption = WS_CAPTION;
constexpr uint32_t kWsSysMenu = WS_SYSMENU;
constexpr uint32_t kWsMinimizeBox = WS_MINIMIZEBOX;
constexpr uint32_t kWsMaximizeBox = WS_MAXIMIZEBOX;
constexpr uint32_t kWsThickFrame = WS_THICKFRAME;
constexpr uint32_t kWsVisible = WS_VISIBLE;


// Refcounted class registration: several windows may exist and RegisterClassExW fails with
// ERROR_CLASS_ALREADY_EXISTS on the second attempt.
std::mutex g_classMutex;
uint32_t g_classRefCount = 0u;
uint32_t g_liveWindows = 0u;

// The window procedure lives at namespace scope and is declared in the header (see the note
// there about why it cannot be TU-local: it needs the class's nested types).
std::mutex g_windowMutex;
std::unordered_map<HWND, Win32Window*>& WindowInstances()
{
    static std::unordered_map<HWND, Win32Window*> instances;
    return instances;
}

bool EnsureWindowClassRegistered(unsigned long* outError)
{
    std::lock_guard lock(g_classMutex);
    if (g_classRefCount > 0u)
    {
        ++g_classRefCount;
        return true;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_OWNDC;
    // Signature-compatible with WNDPROC on Win64 (HANDLE=void*, WPARAM=u64, LPARAM=i64, LRESULT=i64).
    wc.lpfnWndProc = reinterpret_cast<WNDPROC>(&NullusWin32WindowProc);
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kWindowClassName;
    // Give the native class a real icon before any window is shown. The shell can query this
    // class icon while creating the taskbar button, before a caller applies a per-window icon.
    wc.hIcon = static_cast<HICON>(LoadImageW(wc.hInstance, kApplicationIconResourceName, IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
    wc.hIconSm = static_cast<HICON>(LoadImageW(wc.hInstance, kApplicationIconResourceName, IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    if (wc.hIconSm == nullptr)
        wc.hIconSm = wc.hIcon;
    // A blank cursor: the engine installs its own, and a default arrow would flicker on
    // show/hide transitions.
    wc.hCursor = nullptr;

    if (RegisterClassExW(&wc) == 0u)
    {
        // Already registered by another module is not an error for us.
        if (GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
        {
            ++g_classRefCount;
            return true;
        }
        if (outError != nullptr)
            *outError = GetLastError();
        return false;
    }

    ++g_classRefCount;
    return true;
}

void ReleaseWindowClass()
{
    std::lock_guard lock(g_classMutex);
    if (g_classRefCount == 0u)
        return;
    --g_classRefCount;
    if (g_classRefCount == 0u)
        UnregisterClassW(kWindowClassName, GetModuleHandleW(nullptr));
}

// Centre the window on the primary monitor's work area, honouring the requested client size.
void ApplyInitialPosition(const WindowCreateParams& params, RECT& rect)
{
    if (params.x >= 0 && params.y >= 0)
    {
        const int32_t width = rect.right - rect.left;
        const int32_t height = rect.bottom - rect.top;
        rect.left = params.x;
        rect.top = params.y;
        rect.right = params.x + width;
        rect.bottom = params.y + height;
        return;
    }

    RECT workArea{};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0) != 0)
    {
        const int32_t width = rect.right - rect.left;
        const int32_t height = rect.bottom - rect.top;
        const int32_t x = workArea.left + ((workArea.right - workArea.left) - width) / 2;
        const int32_t y = workArea.top + ((workArea.bottom - workArea.top) - height) / 2;
        rect.left = x;
        rect.top = y;
        rect.right = x + width;
        rect.bottom = y + height;
    }
}

// UTF-8 -> UTF-16 for SetWindowTextW. Kept local so the module needs no string utilities.
std::wstring ToWide(const std::string& text)
{
    if (text.empty())
        return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
        static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0)
        return {};
    std::wstring wide(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
        wide.data(), length);
    return wide;
}
}

WindowStyleSet ComputeWindowStyles(const WindowCreateParams& params)
{
    WindowStyleSet styles;
    if (params.child)
    {
        // A child view surface: no frame, no taskbar entry, clipped by the parent and by its
        // siblings. WS_CLIPCHILDREN keeps the parent's own painting out of the swapchain area.
        styles.style = WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
        if (params.visible)
            styles.style |= kWsVisible;
        return styles;
    }

    styles.style = kWsCaption | kWsSysMenu;
    // Child GUIView surfaces are separate swapchains. Clipping the parent and its siblings keeps
    // GDI/non-client painting from covering those child areas.
    styles.style |= WS_CLIPCHILDREN | WS_CLIPSIBLINGS;

    if (params.resizable)
    {
        styles.style |= kWsThickFrame;
        styles.style |= kWsMinimizeBox | kWsMaximizeBox;
    }
    if (!params.decorated)
    {
        // Borderless: drop the caption and the resize frame. WS_POPUP is what makes it work.
        styles.style = kWsPopup | kWsSysMenu;
        if (params.resizable)
            styles.style |= kWsThickFrame;
    }
    // WS_VISIBLE can activate a popup before ShowWindow gets to apply its focus policy.
    if (params.visible && !params.showAfterCreate && params.focusOnCreate)
        styles.style |= kWsVisible;

    // WS_EX_APPWINDOW keeps a borderless window in the taskbar; without it a popup window can
    // disappear behind the desktop. An owned popup is the exception: it stays above its owner and
    // must not get a taskbar button or appear in Alt-Tab.
    if (!params.decorated)
    {
        if (params.ownerHandle == nullptr)
            styles.exStyle |= WS_EX_APPWINDOW;
        else
            styles.exStyle |= WS_EX_TOOLWINDOW;
    }

    return styles;
}

const wchar_t* GetWindowClassName()
{
    return kWindowClassName;
}

uint32_t GetLiveWindowCount()
{
    std::lock_guard lock(g_classMutex);
    return g_liveWindows;
}

Win32Window::~Win32Window()
{
    Destroy();
}

Win32Window::Win32Window(Win32Window&& other) noexcept
    : m_hwnd(other.m_hwnd)
    , m_shouldClose(other.m_shouldClose)
    , m_nativeResizeInProgress(other.m_nativeResizeInProgress)
    , m_isChild(other.m_isChild)
{
    // The moved-from object must not destroy the handle we now own.
    other.m_hwnd = nullptr;
    other.m_shouldClose = false;
    other.m_nativeResizeInProgress = false;
    other.m_isChild = false;
}

Win32Window& Win32Window::operator=(Win32Window&& other) noexcept
{
    if (this != &other)
    {
        Destroy();
        m_hwnd = other.m_hwnd;
        m_shouldClose = other.m_shouldClose;
        m_nativeResizeInProgress = other.m_nativeResizeInProgress;
        m_isChild = other.m_isChild;
        other.m_hwnd = nullptr;
        other.m_shouldClose = false;
        other.m_nativeResizeInProgress = false;
        other.m_isChild = false;
    }
    return *this;
}

bool Win32Window::Create(const WindowCreateParams& params, unsigned long* outError)
{
    if (m_hwnd != nullptr)
        return false;

    if (!EnsureWindowClassRegistered(outError))
        return false;

    const WindowStyleSet styles = ComputeWindowStyles(params);

    RECT rect{ 0, 0, static_cast<LONG>(params.width), static_cast<LONG>(params.height) };
    if (!params.child)
    {
        // AdjustWindowRectEx converts a desired CLIENT rect into the outer window rect, which is what
        // makes the requested width/height mean the drawable area rather than the decorated frame.
        AdjustWindowRectForDpi(rect, static_cast<DWORD>(styles.style), static_cast<DWORD>(styles.exStyle));
        ApplyInitialPosition(params, rect);
    }
    else
    {
        // Child coordinates are parent-client; the client area is the window rect because the child
        // has no non-client frame.
        rect.left = params.x >= 0 ? params.x : 0;
        rect.top = params.y >= 0 ? params.y : 0;
        rect.right = rect.left + static_cast<LONG>(params.width);
        rect.bottom = rect.top + static_cast<LONG>(params.height);
    }

    const std::wstring title = ToWide(params.title);

    HWND hwnd = CreateWindowExW(
        static_cast<DWORD>(styles.exStyle),
        kWindowClassName,
        title.c_str(),
        static_cast<DWORD>(styles.style),
        rect.left,
        rect.top,
        rect.right - rect.left,
        rect.bottom - rect.top,
        params.child ? static_cast<HWND>(params.parentHandle)
                     : static_cast<HWND>(params.ownerHandle),
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);

    if (hwnd == nullptr)
    {
        if (outError != nullptr)
            *outError = GetLastError();
        ReleaseWindowClass();
        return false;
    }

    m_hwnd = hwnd;
    m_isChild = params.child;

    // Recompute once the window knows its monitor DPI; the pre-create rect used the system DPI.
    SetSize(params.width, params.height);

    // The window procedure needs to find this instance. GWLP_USERDATA is deliberately NOT used:
    // the engine's own proc installation writes that slot, so overwriting it would break message
    // routing. A side table keyed by HWND is what keeps both procedures coexisting.
    {
        std::lock_guard lock(g_windowMutex);
        WindowInstances()[hwnd] = this;
    }

    // Size limits must be applied after creation: WM_GETMINMAXINFO is sent when the user starts
    // resizing, and the values are read back from this object. Only apply them when the caller
    // actually asked for a constraint; DontCare everywhere means "no limits".
    if (!params.child &&
        (params.minimumWidth >= 0 || params.minimumHeight >= 0 || params.maximumWidth >= 0
            || params.maximumHeight >= 0))
    {
        SetSizeLimits(params.minimumWidth, params.minimumHeight, params.maximumWidth,
            params.maximumHeight);
    }

    if (params.visible && (params.showAfterCreate || (!params.child && !params.focusOnCreate)))
        ShowWindow(hwnd, params.focusOnCreate ? SW_SHOW : SW_SHOWNOACTIVATE);

    if (!params.child && params.visible && params.maximized)
        ShowWindow(hwnd, SW_MAXIMIZE);
    else if (!params.child && params.visible && params.minimized)
        ShowWindow(hwnd, SW_MINIMIZE);

    {
        std::lock_guard lock(g_classMutex);
        ++g_liveWindows;
    }

    return true;
}

void Win32Window::Destroy()
{
    if (m_hwnd == nullptr)
        return;

    HWND hwnd = static_cast<HWND>(m_hwnd);
    m_hwnd = nullptr;
    m_shouldClose = false;
    m_nativeResizeInProgress = false;
    m_isChild = false;

    // Remove the side-table entry before destroying, so a WM_DESTROY arriving during teardown
    // cannot look up a half-destroyed instance.
    {
        std::lock_guard lock(g_windowMutex);
        WindowInstances().erase(hwnd);
    }

    // Timers must be killed before the window goes away or Windows delivers WM_TIMER to a
    // destroyed handle.
    KillTimer(hwnd, kResizeRefreshTimerId);
    DestroyWindow(hwnd);
    ReleaseWindowClass();

    std::lock_guard lock(g_classMutex);
    if (g_liveWindows > 0u)
        --g_liveWindows;
}

WindowState Win32Window::QueryState() const
{
    WindowState state;
    HWND hwnd = static_cast<HWND>(m_hwnd);
    if (hwnd == nullptr || !IsWindow(hwnd))
        return state;

    state.valid = true;
    state.visible = IsWindowVisible(hwnd) != 0;
    state.minimized = IsIconic(hwnd) != 0;
    state.maximized = IsZoomed(hwnd) != 0;
    state.focused = GetFocus() == hwnd;

    // Read the style bits rather than recomputing from params: a user can change them at runtime.
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    state.resizable = (style & WS_THICKFRAME) != 0;
    state.decorated = (style & WS_CAPTION) != 0;

    RECT client{};
    if (GetClientRect(hwnd, &client) != 0)
    {
        state.clientWidth = static_cast<uint32_t>(client.right - client.left);
        state.clientHeight = static_cast<uint32_t>(client.bottom - client.top);
    }

    // On a per-monitor-DPI-aware process the client rect IS the framebuffer rect. Keeping
    // them separate is retained because callers depend on both; this backend reports the same value
    // for both so callers keep working.
    state.framebufferWidth = state.clientWidth;
    state.framebufferHeight = state.clientHeight;

    RECT window{};
    if (GetWindowRect(hwnd, &window) != 0)
    {
        if (m_isChild)
        {
            POINT origin{ window.left, window.top };
            if (HWND parent = GetParent(hwnd); parent != nullptr)
                ScreenToClient(parent, &origin);
            state.positionX = origin.x;
            state.positionY = origin.y;
        }
        else
        {
            state.positionX = window.left;
            state.positionY = window.top;
        }
    }

    state.dpiScale = GetMonitorDpiScale();
    state.nativeResizeInProgress = m_nativeResizeInProgress;
    state.shouldClose = m_shouldClose;
    return state;
}

void Win32Window::SetTitle(const std::string& title)
{
    if (m_hwnd == nullptr)
        return;
    SetWindowTextW(static_cast<HWND>(m_hwnd), ToWide(title).c_str());
}

bool Win32Window::SetBorderColor(const uint8_t red, const uint8_t green, const uint8_t blue)
{
    if (m_hwnd == nullptr)
        return false;

    const COLORREF color = RGB(red, green, blue);
    return SUCCEEDED(DwmSetWindowAttribute(static_cast<HWND>(m_hwnd), DWMWA_BORDER_COLOR,
        &color, sizeof(color)));
}

bool Win32Window::SetTitleBarColors(const uint8_t red, const uint8_t green, const uint8_t blue,
    const uint8_t textRed, const uint8_t textGreen, const uint8_t textBlue)
{
    if (m_hwnd == nullptr)
        return false;

    const COLORREF background = RGB(red, green, blue);
    const COLORREF foreground = RGB(textRed, textGreen, textBlue);
    const HRESULT backgroundResult = DwmSetWindowAttribute(static_cast<HWND>(m_hwnd),
        DWMWA_CAPTION_COLOR, &background, sizeof(background));
    const HRESULT foregroundResult = DwmSetWindowAttribute(static_cast<HWND>(m_hwnd),
        DWMWA_TEXT_COLOR, &foreground, sizeof(foreground));
    return SUCCEEDED(backgroundResult) && SUCCEEDED(foregroundResult);
}

uint32_t Win32Window::GetTitleBarClientAreaHeight() const
{
    if (m_hwnd == nullptr)
        return 0u;
    const HWND hwnd = static_cast<HWND>(m_hwnd);
    const int border = GetWindowMetricForDpi(hwnd, SM_CYSIZEFRAME) +
        GetWindowMetricForDpi(hwnd, SM_CXPADDEDBORDER);
    return static_cast<uint32_t>((std::max)(0, border + GetWindowMetricForDpi(hwnd, SM_CYCAPTION)));
}

bool Win32Window::SetTitleBarClientAreaEnabled(const bool enabled)
{
    if (m_hwnd == nullptr || (enabled && !m_decorated))
        return false;
    const HWND hwnd = static_cast<HWND>(m_hwnd);
    const bool previous = m_titleBarClientAreaEnabled;
    m_titleBarClientAreaEnabled = enabled;

    MARGINS margins{};
    if (enabled)
        margins.cyTopHeight = static_cast<int>(GetTitleBarClientAreaHeight());
    if (FAILED(DwmExtendFrameIntoClientArea(hwnd, &margins)))
    {
        m_titleBarClientAreaEnabled = previous;
        return false;
    }

    if (SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED) == FALSE)
    {
        m_titleBarClientAreaEnabled = previous;
        MARGINS restoreMargins{};
        if (previous)
            restoreMargins.cyTopHeight = static_cast<int>(GetTitleBarClientAreaHeight());
        DwmExtendFrameIntoClientArea(hwnd, &restoreMargins);
        return false;
    }
    return true;
}

void Win32Window::SetTitleBarInteractiveRegions(
    std::vector<Windowing::TitleBarInteractiveRegion> regions)
{
    m_titleBarInteractiveRegions = std::move(regions);
}

void Win32Window::SetSize(const uint32_t width, const uint32_t height)
{
    if (m_hwnd == nullptr)
        return;
    HWND hwnd = static_cast<HWND>(m_hwnd);
    if (m_isChild)
    {
        // A child has no frame, so the requested size is already the client/window size. Use
        // SWP_NOMOVE so the parent-client origin is untouched.
        SetWindowPos(hwnd, nullptr, 0, 0, static_cast<int>(width), static_cast<int>(height),
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    // SetWindowPos with the window rect currently in place would move it; recompute the outer
    // rect from the desired client size so the top-left stays put.
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    RECT rect{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
    if (!m_titleBarClientAreaEnabled)
        AdjustWindowRectForDpi(rect, static_cast<DWORD>(style), static_cast<DWORD>(exStyle), hwnd);

    RECT current{};
    GetWindowRect(hwnd, &current);
    SetWindowPos(hwnd, nullptr, current.left, current.top, rect.right - rect.left,
        rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

void Win32Window::SetPosition(const int32_t x, const int32_t y)
{
    if (m_hwnd == nullptr)
        return;
    HWND hwnd = static_cast<HWND>(m_hwnd);
    if (m_isChild)
    {
        // Child coordinates are relative to the parent's client area.
        SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    RECT current{};
    GetWindowRect(hwnd, &current);
    SetWindowPos(hwnd, nullptr, x, y, current.right - current.left, current.bottom - current.top,
        SWP_NOZORDER | SWP_NOACTIVATE);
}

void Win32Window::SetSizeLimits(const int16_t minimumWidth, const int16_t minimumHeight,
    const int16_t maximumWidth, const int16_t maximumHeight)
{
    if (m_hwnd == nullptr || m_isChild)
        return;

    // All four are DontCare: the caller asked for no limits at all, so leave WM_GETMINMAXINFO
    // untouched and report "no limits" back. Reporting limits here would let a caller think a
    // constraint exists when none does.
    if (minimumWidth < 0 && minimumHeight < 0 && maximumWidth < 0 && maximumHeight < 0)
    {
        m_hasSizeLimits = false;
        return;
    }

    // DontCare (-1) means "no limit" in the engine's contract. Win32's WM_GETMINMAXINFO has no
    // sentinel for "unlimited maximum", so an unset maximum must be clamped to a value larger than
    // any real monitor rather than to 0 (0 would prevent resizing entirely).
    constexpr int32_t kUnlimited = 100000;
    const int32_t minWidth = minimumWidth < 0 ? 0 : minimumWidth;
    const int32_t minHeight = minimumHeight < 0 ? 0 : minimumHeight;
    const int32_t maxWidth = maximumWidth < 0 ? kUnlimited : maximumWidth;
    const int32_t maxHeight = maximumHeight < 0 ? kUnlimited : maximumHeight;

    // The limits are tracked in the client area's outer rect, matching what WM_GETMINMAXINFO
    // reports. AdjustWindowRectEx converts the desired CLIENT limits into frame limits so the
    // numbers mean what the engine asked for rather than what the frame happens to add.
    HWND hwnd = static_cast<HWND>(m_hwnd);
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);

    RECT minRect{ 0, 0, static_cast<LONG>(minWidth), static_cast<LONG>(minHeight) };
    AdjustWindowRectForDpi(minRect, static_cast<DWORD>(style), static_cast<DWORD>(exStyle), hwnd);
    RECT maxRect{ 0, 0, static_cast<LONG>(maxWidth), static_cast<LONG>(maxHeight) };
    AdjustWindowRectForDpi(maxRect, static_cast<DWORD>(style), static_cast<DWORD>(exStyle), hwnd);

    m_minTrackWidth = minRect.right - minRect.left;
    m_minTrackHeight = minRect.bottom - minRect.top;
    m_maxTrackWidth = maxRect.right - maxRect.left;
    m_maxTrackHeight = maxRect.bottom - maxRect.top;
    m_hasSizeLimits = true;

    // WM_GETMINMAXINFO is sent when the user starts resizing, so the values only need to be stored
    // (read back in the window procedure). No Win32 call applies them eagerly.
}

// Rewrite the frame style and keep the CLIENT area where it is.
//
// Two Win32 details make this more than a SetWindowLongPtr:
//   1. GWL_STYLE alone does not change the frame: Windows only recomputes the non-client area when
//      SetWindowPos runs with SWP_FRAMECHANGED. Skipping it leaves the old frame metrics in force.
//   2. Changing the frame changes the difference between the client rect and the window rect, so
//      the window has to be resized by that delta or the drawable area moves. Measuring the client
//      size first, then recomputing the outer rect with the new style, keeps the picture still.
void Win32Window::ApplyFrameStyle(const uint32_t style, const uint32_t exStyle)
{
    HWND hwnd = static_cast<HWND>(m_hwnd);
    if (hwnd == nullptr || !IsWindow(hwnd))
        return;

    // Remember the drawable size: it is the quantity the caller expects to stay constant.
    RECT client{};
    GetClientRect(hwnd, &client);
    const LONG clientWidth = client.right - client.left;
    const LONG clientHeight = client.bottom - client.top;

    // Read the origin separately; GetClientRect always reports 0,0.
    RECT window{};
    GetWindowRect(hwnd, &window);

    SetWindowLongPtrW(hwnd, GWL_STYLE, static_cast<LONG_PTR>(style));
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, static_cast<LONG_PTR>(exStyle));

    // Outer rect for the same client size under the new style.
    RECT target{ 0, 0, clientWidth, clientHeight };
    AdjustWindowRectForDpi(target, static_cast<DWORD>(style), static_cast<DWORD>(exStyle), hwnd);

    SetWindowPos(hwnd, nullptr, window.left, window.top,
        target.right - target.left, target.bottom - target.top,
        SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void Win32Window::SetDecorated(const bool decorated)
{
    if (m_hwnd == nullptr || m_isChild)
        return;

    WindowCreateParams params;
    params.decorated = decorated;
    params.resizable = m_resizable;
    // Only the style bits matter here; the rest of params is unused by ComputeWindowStyles except
    // for `visible && !showAfterCreate`, so keep the visible bit out of it and let ApplyFrameStyle
    // leave the window's visibility alone.
    const WindowStyleSet styles = ComputeWindowStyles(params);

    HWND hwnd = static_cast<HWND>(m_hwnd);
    const LONG_PTR currentStyle = GetWindowLongPtrW(hwnd, GWL_STYLE);
    // Preserve WS_VISIBLE: ComputeWindowStyles derives it from params, which this call does not
    // know about. Visibility is not decoration.
    const uint32_t style = (styles.style | static_cast<uint32_t>(currentStyle & WS_VISIBLE));
    ApplyFrameStyle(style, styles.exStyle);

    m_decorated = decorated;
    // The old frame metrics are now wrong; the cached limits (if any) were computed against them.
    m_hasSizeLimits = false;
}

void Win32Window::SetResizable(const bool resizable)
{
    if (m_hwnd == nullptr || m_isChild)
        return;

    WindowCreateParams params;
    params.decorated = m_decorated;
    params.resizable = resizable;
    const WindowStyleSet styles = ComputeWindowStyles(params);

    HWND hwnd = static_cast<HWND>(m_hwnd);
    const LONG_PTR currentStyle = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const uint32_t style = (styles.style | static_cast<uint32_t>(currentStyle & WS_VISIBLE));
    ApplyFrameStyle(style, styles.exStyle);

    m_resizable = resizable;
    m_hasSizeLimits = false;
}

bool Win32Window::GetSizeLimits(SizeLimits& out) const
{
    if (!m_hasSizeLimits)
        return false;
    out.minTrackWidth = m_minTrackWidth;
    out.minTrackHeight = m_minTrackHeight;
    out.maxTrackWidth = m_maxTrackWidth;
    out.maxTrackHeight = m_maxTrackHeight;
    return true;
}

void Win32Window::SetVisible(const bool visible)
{
    if (m_hwnd == nullptr)
        return;
    ShowWindow(static_cast<HWND>(m_hwnd), visible ? SW_SHOW : SW_HIDE);
}

void Win32Window::Minimize()
{
    if (m_hwnd == nullptr)
        return;
    ShowWindow(static_cast<HWND>(m_hwnd), SW_MINIMIZE);
}

void Win32Window::Maximize()
{
    if (m_hwnd == nullptr)
        return;
    ShowWindow(static_cast<HWND>(m_hwnd), SW_MAXIMIZE);
}

void Win32Window::Restore()
{
    if (m_hwnd == nullptr)
        return;
    ShowWindow(static_cast<HWND>(m_hwnd), SW_RESTORE);
}

void Win32Window::Focus()
{
    if (m_hwnd == nullptr)
        return;
    SetForegroundWindow(static_cast<HWND>(m_hwnd));
}

void Win32Window::SetShouldClose(const bool value)
{
    m_shouldClose = value;
}

float Win32Window::GetMonitorDpiScale() const
{
    HWND hwnd = static_cast<HWND>(m_hwnd);
    if (hwnd == nullptr)
        return 1.0f;

    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (monitor == nullptr)
        return 1.0f;

    // GetDpiForMonitor lives in shcore and is only available from Windows 8.1; the window's own
    // DPI is the cheaper and more reliable source on any supported Windows version.
    const UINT dpi = GetDpiForWindow(hwnd);
    if (dpi == 0u)
        return 1.0f;
    return static_cast<float>(dpi) / 96.0f;
}

void Win32Window::SetTitleBarDragRegion(const uint32_t height, const uint32_t rightInset)
{
    // Only meaningful for an undecorated window: a decorated one already has a real title bar, and
    // reporting HTCAPTION inside the client area would make UI controls undraggable.
    m_titleBarDragHeight = height;
    m_titleBarDragRightInset = rightInset;
}

void Win32Window::SetAcceptFileDrops(const bool accept)
{
    if (m_hwnd == nullptr)
        return;
    m_acceptsFileDrops = accept;
    // Without this call Windows never delivers WM_DROPFILES, however complete the handler is.
    DragAcceptFiles(static_cast<HWND>(m_hwnd), accept ? TRUE : FALSE);
}




// --- instance lookup and window procedure (namespace scope) ---------------------------------
//
// These are defined HERE, inside `NLS::Platform::Win32` but outside the anonymous namespace, so
// the class's nested types (LoopEvent, WindowEventPayload) are nameable. The first attempt put
// them in the anonymous namespace and MSVC could not resolve `Win32Window::LoopEvent`.

Win32Window* FindWin32WindowForHandle(void* handle)
{
    if (handle == nullptr)
        return nullptr;
    const HWND hwnd = static_cast<HWND>(handle);
    std::lock_guard lock(g_windowMutex);
    const auto found = WindowInstances().find(hwnd);
    return found == WindowInstances().end() ? nullptr : found->second;
}

namespace
{
// Dispatch to the per-window callback, if any. Kept TU-local because it touches no class internals
// beyond what the public API exposes.
void InvokeLoopCallback(Win32Window* window, Win32Window::LoopEvent event,
    const Win32Window::WindowEventPayload& payload)
{
    if (window == nullptr)
        return;
    // There is no public getter for the callback pair, so the window procedure reaches it through
    // this friend-free path: the class exposes the two accessors used here.
    const auto callback = window->GetLoopCallback();
    if (callback == nullptr)
        return;
    callback(window->GetLoopCallbackUserData(), event, payload);
}

// UTF-16 -> UTF-8 for WM_DROPFILES.
std::string WideToUtf8(const wchar_t* text, size_t length)
{
    if (text == nullptr || length == 0u)
        return {};
    const int utf8Length = WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(length),
        nullptr, 0, nullptr, nullptr);
    if (utf8Length <= 0)
        return {};
    std::string result(static_cast<size_t>(utf8Length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(length), result.data(), utf8Length,
        nullptr, nullptr);
    return result;
}
} // namespace

long long NullusWin32WindowProc(void* hwndRaw, const unsigned int message,
    const unsigned long long wParam, const long long lParam)
{
    const HWND hwnd = static_cast<HWND>(hwndRaw);
    Win32Window* window = FindWin32WindowForHandle(hwndRaw);

    switch (message)
    {
    case WM_GETMINMAXINFO:
    {
        // The ONLY place Win32 lets the engine constrain interactive resizing, which is why
        // SetSizeLimits stores the values instead of calling an API.
        // lParam is a pointer to MINMAXINFO. It arrives as __int64, so the cast goes through
        // an integer of matching width rather than straight from a const reference.
        auto* info = reinterpret_cast<MINMAXINFO*>(static_cast<INT_PTR>(lParam));
        Win32Window::SizeLimits limits;
        if (window != nullptr && window->GetSizeLimits(limits))
        {
            info->ptMinTrackSize.x = limits.minTrackWidth;
            info->ptMinTrackSize.y = limits.minTrackHeight;
            info->ptMaxTrackSize.x = limits.maxTrackWidth;
            info->ptMaxTrackSize.y = limits.maxTrackHeight;
            return 0;
        }
        break;
    }

    case WM_ENTERSIZEMOVE:
        // Windows runs a modal sizing loop that re-enters this procedure synchronously and blocks
        // the normal frame loop. Start the refresh timer so a host can keep drawing; the host must
        // NOT present nested frames.
        if (window != nullptr)
        {
            window->NoteModalSizingLoop(true);
            InvokeLoopCallback(window, Win32Window::LoopEvent::ModalSizingEntered, {});
        }
        SetTimer(hwnd, kResizeRefreshTimerId, kResizeRefreshIntervalMs, nullptr);
        return 0;

    case WM_EXITSIZEMOVE:
        if (window != nullptr)
        {
            window->NoteModalSizingLoop(false);
            InvokeLoopCallback(window, Win32Window::LoopEvent::ModalSizingExited, {});
        }
        KillTimer(hwnd, kResizeRefreshTimerId);
        return 0;

    case WM_TIMER:
        if (wParam == kResizeRefreshTimerId && window != nullptr
            && window->IsNativeResizeInProgress())
        {
            InvokeLoopCallback(window, Win32Window::LoopEvent::ModalRefreshTick, {});
            return 0;
        }
        break;

    case WM_DPICHANGED:
    {
        // Windows sends the new scale in the HIWORD of wParam and, in lParam, a RECT the OS sized
        // for that scale. Honouring the rect is what keeps the window looking right after a drag
        // between two monitors: ignoring it leaves the frame sized for the old DPI, so the client
        // area ends up either cramped (moving to a denser panel) or oversized (moving to a looser
        // one). The rect is in physical pixels.
        const uint32_t dpi = HIWORD(wParam);
        const RECT* suggested = reinterpret_cast<const RECT*>(static_cast<INT_PTR>(lParam));
        if (suggested != nullptr)
        {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                suggested->right - suggested->left, suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }

        if (window != nullptr)
        {
            Win32Window::WindowEventPayload payload;
            payload.dpiScale = dpi == 0u ? 1.0f : static_cast<float>(dpi) / 96.0f;
            if (suggested != nullptr)
            {
                payload.x = suggested->left;
                payload.y = suggested->top;
                payload.width = static_cast<uint32_t>(suggested->right - suggested->left);
                payload.height = static_cast<uint32_t>(suggested->bottom - suggested->top);
            }
            InvokeLoopCallback(window, Win32Window::LoopEvent::DpiChanged, payload);
        }
        return 0;
    }

    case WM_DISPLAYCHANGE:
        // A monitor appeared, disappeared, or changed mode. Nothing here can fix the cached lists --
        // they live in the display manager -- so this only reports that the assumption "the display
        // configuration has not changed" is no longer valid.
        if (window != nullptr)
            InvokeLoopCallback(window, Win32Window::LoopEvent::DisplayChanged, {});
        break;

    case WM_DEVICECHANGE:
        // Only arrival and removal matter; other DBT_ events are configuration chatter. The host
        // re-enumerates HID devices on either.
        if ((wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) && window != nullptr)
            InvokeLoopCallback(window, Win32Window::LoopEvent::DeviceChange, {});
        break;

    case WM_MOUSEACTIVATE:
    {
        // Clicking the minimize/close/maximize buttons must NOT activate the window. When the
        // cursor is captured, activation immediately re-captures it, which makes the window jump
        // under the pointer mid-click and turns a "close" click into a "grab the cursor" one. The
        // client area is a different matter: activating there is exactly what the user asked for.
        const WORD hitZone = LOWORD(lParam);
        switch (hitZone)
        {
        case HTSYSMENU:
        case HTMINBUTTON:
        case HTMAXBUTTON:
        case HTCLOSE:
        case HTHELP:
            return MA_NOACTIVATE;
        case HTCAPTION:
        case HTCLIENT:
            // An inactive window must activate and keep the first press on its custom caption so
            // Windows can begin the native move immediately. Eating this press makes the user
            // click the client first, then try dragging the title bar again.
            return MA_ACTIVATE;
        default:
            // Other non-client areas (borders, scroll bars): defer, so the mouse-down that follows
            // decides. Returning MA_NOACTIVATE here would make a resize drag never activate, which
            // breaks click-through to the window.
            return MA_NOACTIVATEANDEAT;
        }
    }

    case WM_WINDOWPOSCHANGING:
    {
        // While a window covers a monitor as a "fullscreen" window, Win32 still lets the user (or a
        // program) move and resize it, which would leave a strip of desktop showing. Pinning it to
        // the monitor it is on is what makes borderless fullscreen stay fullscreen.
        //
        // This is a Win32 decision rather than a host one: the host has no way to veto a move once
        // it has happened, and the position is already wrong by then.
        WINDOWPOS* position = reinterpret_cast<WINDOWPOS*>(static_cast<INT_PTR>(lParam));
        if (window == nullptr || position == nullptr)
            break;
        if (!window->IsNativeFullscreenWindow())
            break;

        // Only intervene when the request actually changes geometry. A bare WM_WINDOWPOSCHANGING
        // with both flags set is the runtime moving nothing, and rewriting it would be a no-op with
        // the cost of an extra monitor query.
        const bool moving = (position->flags & SWP_NOMOVE) == 0;
        const bool resizing = (position->flags & SWP_NOSIZE) == 0;
        if (!moving && !resizing)
            break;

        HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (monitor == nullptr || GetMonitorInfoW(monitor, &info) == FALSE)
            break;

        position->flags &= ~SWP_NOMOVE;
        position->flags &= ~SWP_NOSIZE;
        position->x = info.rcMonitor.left;
        position->y = info.rcMonitor.top;
        position->cx = info.rcMonitor.right - info.rcMonitor.left;
        position->cy = info.rcMonitor.bottom - info.rcMonitor.top;
        break;
    }

    case WM_WINDOWPOSCHANGED:
        // Geometry or frame has settled. Deliberately silent: WM_MOVE reports position changes and
        // WM_SIZE reports size changes, and those two are the events a host reacts to. Adding a
        // third report here would fire Moved twice for every drag.
        break;

    case WM_ERASEBKGND:
        if (window != nullptr && window->IsNativeResizeInProgress())
            // Suppress the default background paint during interactive resize: Windows would
            // otherwise flash a stale background between presents, since the runtime draws the
            // whole client area itself.
            return 1;
        break;

    case WM_SETCURSOR:
    {
        // Windows sends this whenever the pointer enters the window, moves over it, or the window
        // is activated, and the DEFAULT handler answers by resetting the cursor to the class cursor.
        // That is what silently undid a custom cursor: ApplyCursor ran once at set time, then the
        // next mouse move put the arrow back.
        //
        // The fix is to intercept the message and re-apply the current cursor. Only when the hit
        // area is the client area: over the frame or the resize borders the system cursor (arrow or
        // sizing arrows) is the correct one, and overriding it would make the window impossible to
        // resize by dragging its edge.
        if (window != nullptr && LOWORD(lParam) == HTCLIENT)
        {
            HCURSOR handle = static_cast<HCURSOR>(window->GetActiveCursor());
            if (handle != nullptr)
            {
                if (GetCursor() != handle)
                    SetCursor(handle);
                return TRUE;  // handled: stop Windows from resetting it
            }
        }
        break;
    }

    case WM_NCHITTEST:
    {
        // A borderless window has no title bar to drag, so a strip at the top of the CLIENT area is
        // reported as HTCAPTION: Windows then moves the window instead of sending the UI a
        // client-area mouse message. Only for undecorated windows -- on a decorated one this would
        // swallow clicks meant for UI controls under that strip.
        if (window != nullptr && window->GetTitleBarDragHeight() > 0u
            && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) == 0)
        {
            // Let the default procedure decide the non-client areas (borders, system menu first).
            const LRESULT hit = DefWindowProcW(hwnd, message, wParam, lParam);
            if (hit == HTCLIENT)
            {
                POINT cursor{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                ScreenToClient(hwnd, &cursor);

                RECT client{};
                GetClientRect(hwnd, &client);
                const int draggableRightEdge =
                    client.right - static_cast<int>(window->GetTitleBarDragRightInset());

                // Interactive rects (tabs, caption buttons) registered for this strip must
                // keep receiving client input; only the remaining strip area drags the window.
                bool interactive = false;
                for (const auto& region : window->GetTitleBarInteractiveRegions())
                {
                    if (cursor.x >= region.left && cursor.x < region.right && cursor.y >= region.top && cursor.y < region.bottom)
                    {
                        interactive = true;
                        break;
                    }
                }
                if (!interactive && cursor.y >= 0
                    && cursor.y < static_cast<int>(window->GetTitleBarDragHeight())
                    && cursor.x >= 0
                    && cursor.x < draggableRightEdge)
                {
                    return HTCAPTION;
                }
            }
            return hit;
        }
        break;
    }

    case WM_CLOSE:
        if (window != nullptr)
        {
            window->SetShouldClose(true);
            InvokeLoopCallback(window, Win32Window::LoopEvent::CloseRequested, {});
            // Do not destroy here: the host decides when to tear down.
            // windowShouldClose contract.
            return 0;
        }
        break;

    case WM_SIZE:
        if (window != nullptr)
        {
            Win32Window::WindowEventPayload payload;
            payload.width = static_cast<uint32_t>(LOWORD(lParam));
            payload.height = static_cast<uint32_t>(HIWORD(lParam));
            InvokeLoopCallback(window, Win32Window::LoopEvent::Resized, payload);
        }
        break;

    case WM_MOVE:
        if (window != nullptr)
        {
            Win32Window::WindowEventPayload payload;
            payload.x = static_cast<int32_t>(LOWORD(lParam));
            payload.y = static_cast<int32_t>(HIWORD(lParam));
            InvokeLoopCallback(window, Win32Window::LoopEvent::Moved, payload);
        }
        break;

    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        if (window != nullptr)
        {
            InvokeLoopCallback(window,
                message == WM_SETFOCUS ? Win32Window::LoopEvent::FocusGained
                                       : Win32Window::LoopEvent::FocusLost, {});
        }
        break;

    case WM_DROPFILES:
    {
        HDROP drop = reinterpret_cast<HDROP>(static_cast<UINT_PTR>(wParam));
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0u);
        std::vector<std::string> paths;
        std::vector<const char*> rawPaths;
        paths.reserve(count);
        for (UINT index = 0u; index < count; ++index)
        {
            const UINT length = DragQueryFileW(drop, index, nullptr, 0u);
            if (length == 0u)
                continue;
            std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1u, L'\0');
            DragQueryFileW(drop, index, buffer.data(), static_cast<UINT>(buffer.size()));
            paths.push_back(WideToUtf8(buffer.data(), length));
        }
        DragFinish(drop);

        rawPaths.reserve(paths.size());
        for (const auto& path : paths)
            rawPaths.push_back(path.c_str());

        if (window != nullptr)
        {
            Win32Window::WindowEventPayload payload;
            payload.droppedPaths = rawPaths.data();
            payload.droppedPathCount = static_cast<uint32_t>(rawPaths.size());
            InvokeLoopCallback(window, Win32Window::LoopEvent::FilesDropped, payload);
        }
        return 0;
    }

    default:
        break;
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}
// --- DPI awareness ---------------------------------------------------------------------------

DpiAwareness GetCurrentDpiAwareness()
{
    // Preferred source: the DPI_AWARENESS_CONTEXT API (Windows 10 1607+). It distinguishes
    // per-monitor v2 from v1, which the older ProcessDpiAwareness API cannot. Resolved dynamically
    // because linking it directly would make the DLL fail to load on older Windows versions.
    using GetThreadContextFn = HANDLE(WINAPI*)();
    using GetAwarenessFn = int(WINAPI*)(HANDLE);

    static GetThreadContextFn getThreadContext = []() -> GetThreadContextFn
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32 == nullptr)
            return nullptr;
        return reinterpret_cast<GetThreadContextFn>(GetProcAddress(user32, "GetThreadDpiAwarenessContext"));
    }();
    static GetAwarenessFn getAwareness = []() -> GetAwarenessFn
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32 == nullptr)
            return nullptr;
        return reinterpret_cast<GetAwarenessFn>(GetProcAddress(user32, "GetAwarenessFromDpiAwarenessContext"));
    }();

    if (getThreadContext != nullptr && getAwareness != nullptr)
    {
        const HANDLE context = getThreadContext();
        if (context != nullptr)
        {
            const int awareness = getAwareness(context);
            if (awareness == 2) // DPI_AWARENESS_PER_MONITOR_AWARE
                return DpiAwareness::PerMonitorAware;
            if (awareness == 1) // DPI_AWARENESS_SYSTEM_AWARE
                return DpiAwareness::SystemAware;
            return DpiAwareness::Unaware;
        }
    }

    // Fallback for pre-1607: the shcore API reports PROCESS_DPI_AWARENESS
    // (0 = unaware, 1 = system aware, 2 = per-monitor aware).
    using GetProcessAwarenessFn = long(WINAPI*)(HANDLE, int*);
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore != nullptr)
    {
        GetProcessAwarenessFn getProcessAwareness = reinterpret_cast<GetProcessAwarenessFn>(
            GetProcAddress(shcore, "GetProcessDpiAwareness"));
        if (getProcessAwareness != nullptr)
        {
            int awareness = 0;
            // A null process handle means "the current process".
            if (getProcessAwareness(nullptr, &awareness) == 0) // S_OK
            {
                FreeLibrary(shcore);
                if (awareness == 2)
                    return DpiAwareness::PerMonitorAware;
                if (awareness == 1)
                    return DpiAwareness::SystemAware;
                return DpiAwareness::Unaware;
            }
        }
        FreeLibrary(shcore);
    }

    return DpiAwareness::Unaware;
}

DpiAwareness DeclareDpiAwareness(DpiAwareness requested)
{
    // Turning awareness OFF is impossible once it has been raised, and Windows ignores attempts to
    // lower it, so Unaware is only meaningful as "do nothing and report what we really have".
    if (requested != DpiAwareness::Unaware)
    {
        bool applied = false;

        // Best option first: per-monitor v2 (Windows 10 1703+) also handles non-client-area scaling
        // and dialog DPI. Below v2, fall back to v1, then to system-aware.
        using SetContextFn = int(WINAPI*)(HANDLE);
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        SetContextFn setContext = user32 == nullptr ? nullptr : reinterpret_cast<SetContextFn>(
            GetProcAddress(user32, "SetProcessDpiAwarenessContext"));

        if (setContext != nullptr)
        {
            // These context values are documented constants; -4 is PER_MONITOR_AWARE_V2, -3 is
            // PER_MONITOR_AWARE (v1) and -2 is SYSTEM_AWARE.
            const INT_PTR wanted = requested == DpiAwareness::PerMonitorAware ? -4 : -2;
            if (setContext(reinterpret_cast<HANDLE>(wanted)) != 0)
            {
                applied = true;
            }
            else if (requested == DpiAwareness::PerMonitorAware
                && setContext(reinterpret_cast<HANDLE>(-3)) != 0)
            {
                applied = true; // v2 unavailable, v1 accepted
            }
        }

        if (!applied)
        {
            // Pre-1703 path. PROCESS_PER_MONITOR_DPI_AWARE == 2, PROCESS_SYSTEM_DPI_AWARE == 1.
            using SetProcessAwarenessFn = long(WINAPI*)(int);
            HMODULE shcore = LoadLibraryW(L"shcore.dll");
            if (shcore != nullptr)
            {
                SetProcessAwarenessFn setProcessAwareness = reinterpret_cast<SetProcessAwarenessFn>(
                    GetProcAddress(shcore, "SetProcessDpiAwareness"));
                if (setProcessAwareness != nullptr)
                {
                    const int value = requested == DpiAwareness::PerMonitorAware ? 2 : 1;
                    // S_OK means applied; E_ACCESSDENIED means the manifest already set it, in which
                    // case the manifest wins and the reported value below reflects that.
                    applied = setProcessAwareness(value) == 0;
                }
                FreeLibrary(shcore);
            }
        }

        if (!applied)
        {
            // Last resort: SetProcessDPIAware is the Vista-era boolean call that only reaches
            // system-aware. It is worth trying because a very old or stripped-down host may expose
            // neither of the two APIs above, and system-aware beats DPI-unaware (which bitmap
            // stretches everything). This path was previously only in the Editor's own start-up
            // code; it belongs here so every entry point gets the same chain.
            using SetLegacyAwareFn = BOOL(WINAPI*)();
            HMODULE user32ForLegacy = GetModuleHandleW(L"user32.dll");
            if (user32ForLegacy != nullptr)
            {
                SetLegacyAwareFn setLegacyAware = reinterpret_cast<SetLegacyAwareFn>(
                    GetProcAddress(user32ForLegacy, "SetProcessDPIAware"));
                if (setLegacyAware != nullptr)
                    applied = setLegacyAware() != FALSE;
            }
        }
    }

    // Always report the EFFECTIVE value: the caller must be able to see that a request was
    // overridden by the manifest or by an earlier, higher declaration.
    return GetCurrentDpiAwareness();
}

uint32_t GetWindowDpi(void* nativeWindowHandle)
{
    HWND hwnd = static_cast<HWND>(nativeWindowHandle);
    if (hwnd == nullptr)
        return 96u;

    const UINT dpi = GetDpiForWindow(hwnd);
    // 0 means "no DPI for this window" (not created, or the API is unavailable).
    if (dpi == 0u)
        return 96u;
    return dpi;
}

const char* DescribeDpiAwareness(DpiAwareness awareness)
{
    // The words say what the process actually is, not what was requested. Reading
    // "per-monitor" in a log when the manifest pinned the process to system-aware would send
    // whoever is chasing a blurry UI in the wrong direction.
    switch (awareness)
    {
    case DpiAwareness::PerMonitorAware: return "per-monitor (succeeded)";
    case DpiAwareness::SystemAware:     return "system-aware (per-monitor unavailable or overridden)";
    case DpiAwareness::Unaware:         return "FAILED (still DPI unaware; the OS will bitmap-stretch the window)";
    default:                            return "unknown";
    }
}

} // namespace NLS::Platform

