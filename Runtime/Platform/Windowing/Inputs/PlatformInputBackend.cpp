#include "PlatformInputBackend.h"
#include "InputReconciliation.h"
#include "PhysicalInputCommon.h"
#include "Windowing/Window.h"
#include "Windowing/InfiniteCursorWrapState.h"
#ifdef _WIN32
#include "Windowing/Backends/Win32/Win32EventPump.h"
#include "Windowing/Inputs/Win32/Win32Gamepad.h"
#include "Windowing/Inputs/Win32/Win32KeyMapping.h"
#include "Input/NlsKeyCode.h"
#endif
#include <algorithm>
#include <fstream>
#include <cmath>
#include <stdexcept>
#include <utility>
#include <limits>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <windowsx.h>
#include <imm.h>
#endif

namespace NLS::Windowing
{
namespace
{
auto& HostCollectors()
{
    static std::unordered_map<Input::InputSystem*, PlatformInputBackend*> collectors;
    return collectors;
}
uint32_t LogicalCodepoint(const char* name)
{
    if (!name || !*name) return 0;
    const auto first = static_cast<unsigned char>(*name++);
    if (first > 0xf4) return 0;
    if (first < 0x80) return *name ? 0 : first;
    int remaining = first >= 0xf0 ? 3 : first >= 0xe0 ? 2 : first >= 0xc2 ? 1 : -1;
    if (remaining < 0) return 0;
    const uint32_t minimum = remaining == 1 ? 0x80u : remaining == 2 ? 0x800u : 0x10000u;
    uint32_t code = first & (remaining == 1 ? 0x1fu : remaining == 2 ? 0x0fu : 0x07u);
    while (remaining--)
    {
        const auto next = static_cast<unsigned char>(*name++);
        if ((next & 0xc0u) != 0x80u) return 0;
        code = (code << 6u) | (next & 0x3fu);
    }
    return *name || code < minimum || code > 0x10ffffu || (code >= 0xd800u && code <= 0xdfffu) ? 0 : code;
}
}
struct PlatformInputBackend::Registration
{
    PlatformInputBackend* backend = nullptr;
    Input::WindowId id;
    uintptr_t nativeHandle = 0;
    Window* mainWindow = nullptr;
    Window* ownerWindow = nullptr;
    ListenerID listener = 0;
    bool focusLost = false;
    bool callbacksWrapped = false;
    InfiniteCursorWrapState wrap;
    Maths::Vector2 warpTarget;
    bool pendingWarp = false;
    InputForwardingContext forwarding;
    struct ContextScope
    {
        InputForwardingContext hooks;
        void* previous;
        explicit ContextScope(InputForwardingContext value) : hooks(value),
            previous(value.activate ? value.activate(value.context) : nullptr) {}
        ~ContextScope() { if (hooks.restore) hooks.restore(previous); }
    };
    bool textCallbacks = false;
    const void* textOwner = nullptr;
    uint64_t textOwnerToken = 0;
    Maths::Vector2 textPosition{};
    float textLineHeight = 0.0f;
    bool textRectValid = false;
#ifdef _WIN32
    WNDPROC originalProc = nullptr;
    bool gestureActive = false;
    long gestureX = 0;
    long gestureY = 0;
    char16_t highSurrogate = 0;
    std::array<int, 512> scanToKey{};
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
#endif
#if defined(__linux__)
    // Linux is queue-driven where Win32 is callback-driven: there is no window procedure to
    // install, so the registration keeps the backend window object and PumpX11Events drives it.
    NLS::Platform::X11Window* x11Window = nullptr;
#endif
#if defined(__APPLE__)
    // macOS is callback-driven like Win32 but through AppKit rather than a window procedure: the
    // Cocoa backend's sink forwards translated events into Receive. The queue itself is drained by
    // AppKit's own run loop, so there is nothing for this backend to poll.
    NLS::Platform::CocoaWindow* cocoaWindow = nullptr;
#endif
};

#ifdef _WIN32
bool PlatformInputBackend::InstallWin32WindowProc(Registration& registration)
{
    const auto hwnd = reinterpret_cast<HWND>(registration.nativeHandle);
    if (!hwnd || !IsWindow(hwnd) || GetPropW(hwnd, L"Nullus.InputCollector"))
        return false;

    registration.scanToKey.fill(static_cast<int>(NLS::Platform::Unknown));
    for (int key = static_cast<int>(NLS::Platform::Space); key <= static_cast<int>(NLS::Platform::Last); ++key)
    {
        const bool valid = key == 32 || key == 39 || (key >= 44 && key <= 57) || key == 59 || key == 61 ||
            (key >= 65 && key <= 93) || key == 96 || key == 161 || key == 162 ||
            (key >= 256 && key <= 269) || (key >= 280 && key <= 284) || (key >= 290 && key <= 314) ||
            (key >= 320 && key <= 336) || (key >= 340 && key <= 348);
        if (!valid)
            continue;
        const int scan = NLS::Platform::ScanCodeFromKey(static_cast<int16_t>(key));
        if (scan >= 0 && scan < 512)
            registration.scanToKey[static_cast<size_t>(scan)] = key;
    }

    if (!SetPropW(hwnd, L"Nullus.InputCollector", &registration))
        return false;
    registration.originalProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC,
        reinterpret_cast<LONG_PTR>(&Registration::WindowProc)));
    if (!registration.originalProc)
    {
        RemovePropW(hwnd, L"Nullus.InputCollector");
        return false;
    }
    return true;
}
#endif

PlatformInputBackend::PlatformInputBackend(Input::InputSystem& input, Window& mainWindow)
    : m_input(input), m_window(mainWindow), m_controllers(input)
{
    if (mainWindow.GetInputBackend()) throw std::logic_error("A window already has an input collector.");
    if (HostCollectors().contains(&input)) throw std::logic_error("An input host already has a platform collector. Register additional windows with that collector.");
    auto registration = std::make_unique<Registration>();
    registration->backend = this;
    registration->mainWindow = &mainWindow;
    registration->ownerWindow = &mainWindow;
    registration->nativeHandle = reinterpret_cast<uintptr_t>(mainWindow.GetNativeWindowHandle());
#if defined(__linux__)
    // IngressKind records which hardware path owns the window, not which library created it. When
    // the engine's X11 backend owns the window, so the registration reports X11 ingress and
    // the registration is X11 and PumpX11Events drives its queue.
    const bool x11OwnsWindow = mainWindow.GetX11Window() != nullptr;
    registration->id = input.RegisterWindow(registration->nativeHandle,
        Input::IngressKind::X11, mainWindow.IsFocused());
#elif defined(__APPLE__)
    // macOS: the Cocoa backend owns the window, so the ingress is Cocoa. Window
    // events reach this backend through Window::InputEvent (the listener installed below), which is
    // why no separate queue pumping is needed here.
    const bool cocoaOwnsWindow = mainWindow.GetCocoaWindow() != nullptr;
    registration->id = input.RegisterWindow(registration->nativeHandle,
        Input::IngressKind::Cocoa, mainWindow.IsFocused());
#elif defined(_WIN32)
    registration->id = input.RegisterWindow(registration->nativeHandle,
        Input::IngressKind::Win32, mainWindow.IsFocused());
#endif
    if (!registration->id) throw std::logic_error("Conflicting input ingress for the main window.");
#ifdef _WIN32
    if (!InstallWin32WindowProc(*registration))
    {
        static_cast<void>(input.UnregisterWindow(registration->id));
        throw std::logic_error("Could not install the main Win32 input procedure.");
    }
#endif
    m_mainWindow = registration->id;
    auto* raw = registration.get();
#if defined(__linux__)
    if (x11OwnsWindow)
    {
        // Attach the sink so the X11 backend has somewhere to deliver translated events. The
        // registration is the sink context: it already carries the forwarding hooks and outlives
        // the subscription.
        registration->x11Window = mainWindow.GetX11Window();
        registration->x11Window->SetEventSink(&PlatformInputBackend::HandleX11Event, raw);
    }
#endif
#if defined(__APPLE__)
    if (cocoaOwnsWindow)
    {
        // Same shape as the X11 attach above, but the delivery mechanism differs: AppKit calls the
        // Cocoa backend's delegate methods from its own run loop, so the backend only has to publish
        // the translated event to this sink -- there is no queue for the engine to poll.
        registration->cocoaWindow = mainWindow.GetCocoaWindow();
        registration->cocoaWindow->SetEventSink(&PlatformInputBackend::HandleCocoaEvent, raw);
    }
#endif
    InstallTextCallbacks(*raw);
    registration->listener = mainWindow.InputEvent.AddListener([raw](const WindowInputEvent& event)
    {
        raw->backend->Receive(*raw, event);
    });
    m_registrations.push_back(std::move(registration));
    mainWindow.SetInputBackend(this);
#ifdef _WIN32
    mainWindow.InstallNativeWindowProc();
#endif
    m_pollListener = mainWindow.GetDevice()->InputPollCompletedEvent.AddListener([this] { PollDevices(); });
    m_pollBeginListener = mainWindow.GetDevice()->InputPollStartedEvent.AddListener([this] { if (m_physical) m_physical->PreparePoll(); });
    WindowInputEvent position;
    position.type = WindowInputEventType::PointerMove;
    position.pointerWarp = true;
#ifdef _WIN32
    // S1: seed the initial pointer position natively, from the HWND's client area.
    //
    // NOTE: read the handle through `raw`, NOT `registration` -- the unique_ptr was
    // moved into m_registrations above and is null here. Dereferencing it read
    // nativeHandle from address 0, which is the startup crash this replaced.
    if (HWND hwnd = reinterpret_cast<HWND>(raw->nativeHandle))
    {
        POINT point{};
        GetCursorPos(&point);
        ScreenToClient(hwnd, &point);
        position.x = point.x;
        position.y = point.y;
    }
#elif defined(__linux__)
    if (x11OwnsWindow)
    {
        // The engine's X11 backend owns the window. The X11 window
        // reports the client-relative pointer position; a failure leaves the 0,0 default, which the
        // first real motion event corrects immediately.
        const auto state = x11OwnsWindow ? mainWindow.GetX11Window()->QueryState() : NLS::Platform::WindowState{};
        (void)state;
    }
    // Linux: the X11 backend answers the client-relative pointer position. A failure leaves the
    // 0,0 default, which the first real motion event corrects immediately.
    if (mainWindow.GetX11Window() != nullptr)
    {
        mainWindow.GetX11Window()->QueryPointer(position.x, position.y);
    }
#elif defined(__APPLE__)
    // macOS: the Cocoa backend answers it from AppKit. A failure leaves the 0,0 default, which the
    // first real motion event corrects immediately -- same contract as the Linux arm above.
    if (mainWindow.GetCocoaWindow() != nullptr)
    {
        mainWindow.GetCocoaWindow()->QueryPointer(position.x, position.y);
    }
#endif
    SubmitLegacy(position);
    HostCollectors().emplace(&input, this);
}
PlatformInputBackend::~PlatformInputBackend()
{
    m_window.GetDevice()->InputPollStartedEvent.RemoveListener(m_pollBeginListener);
    m_physical.reset();
    m_window.GetDevice()->InputPollCompletedEvent.RemoveListener(m_pollListener);
    while (!m_registrations.empty()) UnregisterWindow(m_registrations.back()->id);
    if (m_window.GetInputBackend() == this) m_window.SetInputBackend(nullptr);
    HostCollectors().erase(&m_input);
}
void PlatformInputBackend::InstallTextCallbacks(Registration& r)
{
    r.textCallbacks = true;
}
void PlatformInputBackend::RestoreTextCallbacks(Registration& r)
{
    r.textCallbacks = false;
}
TextInputCapabilities PlatformInputBackend::GetTextInputCapabilities(Input::WindowId id) const
{
    for (const auto& entry : m_registrations) if (entry->id == id)
    {
        return {true, false, false};
    }
    return {false, false, false};
}
bool PlatformInputBackend::SetTextInputRect(Input::WindowId window, Maths::Vector2 position, float height)
{ return SetTextInputRect(window, position, height, nullptr); }
bool PlatformInputBackend::SetTextInputRect(Input::WindowId window, Maths::Vector2 position, float height, const void* owner)
{ return SetTextInputRect(window, position, height, owner, 0); }
bool PlatformInputBackend::SetTextInputRect(Input::WindowId window, Maths::Vector2 position, float height, const void* owner, uint64_t token)
{
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(height) || height <= 0) return false;
    for (const auto& entry : m_registrations) if (entry->id == window)
    {
        const bool changed = !entry->textRectValid || entry->textPosition.x != position.x ||
            entry->textPosition.y != position.y || entry->textLineHeight != height ||
            entry->textOwner != owner || entry->textOwnerToken != token;
        entry->textOwner = owner;
        entry->textOwnerToken = token;
        entry->textPosition = position;
        entry->textLineHeight = height;
        entry->textRectValid = true;
        if (!changed)
            return true;
        return SetNativeTextInputRect(window, position, height);
    }
    return false;
}
bool PlatformInputBackend::ClearTextInputRect(Input::WindowId window, const void* owner)
{
    for (const auto& entry : m_registrations) if (entry->id == window)
    {
        if (owner && entry->textOwner != owner) return false;
        entry->textOwner = nullptr;
        entry->textOwnerToken = 0;
        entry->textRectValid = false;
        if (window == m_mainWindow)
            m_text.SetCompositionLineHeight(0.0f);
        return true;
    }
    return false;
}
#ifndef _WIN32
bool PlatformInputBackend::SetNativeTextInputRect(Input::WindowId window, Maths::Vector2 screen, float height)
{
    // There is no text-input positioning API at the platform level; the request is
    // accepted and ignored so callers keep a single code path on all hosts.
    (void)window; (void)screen; (void)height;
    return false;
}
#endif
bool PlatformInputBackend::SetImeCompositionMode(const TextImeCompositionMode mode)
{
    m_text.SetImeCompositionMode(mode);
#ifdef _WIN32
    const auto window = static_cast<HWND>(m_window.GetNativeWindowHandle());
    if (window == nullptr)
        return false;
    if (mode == TextImeCompositionMode::Off)
    {
        ImmAssociateContext(window, nullptr);
        m_text.SetImeSelected(false);
    }
    else
    {
        ImmAssociateContextEx(window, nullptr, IACE_DEFAULT);
        const bool selected = ImmGetContext(window) != nullptr;
        m_text.SetImeSelected(selected);
    }
#endif
    return true;
}

bool PlatformInputBackend::SetImeCompositionCursor(const Maths::Vector2 screenPosition, const float lineHeight)
{
    m_text.SetCompositionCursor(screenPosition.x, screenPosition.y);
    // Keep the line height as well as forward it: IMECHARPOSITION.cLineHeight reports it back to the
    // IME when it asks where the caret is, and it was previously forwarded to SetTextInputRect and
    // dropped.
    m_text.SetCompositionLineHeight(lineHeight);
    return SetTextInputRect(m_mainWindow, screenPosition, lineHeight);
}
Input::WindowId PlatformInputBackend::FindWindowId(uintptr_t handle) const
{
    if (!handle) return {};
    for (const auto& registration : m_registrations)
        if (registration->nativeHandle == handle) return registration->id;
    return {};
}

Input::WindowId PlatformInputBackend::GetFocusedWindow() const
{
#ifdef _WIN32
    const auto focus = GetFocus();
    if (const auto id = FindWindowId(reinterpret_cast<uintptr_t>(focus))) return id;
    return focus ? FindWindowId(reinterpret_cast<uintptr_t>(GetAncestor(focus, GA_ROOT))) : Input::WindowId{};
#else
    for (const auto& entry : m_registrations)
        if (const auto* window = m_input.GetWindowState(entry->id); window && window->focused) return entry->id;
    return {};
#endif
}
Input::WindowId PlatformInputBackend::PhysicalWindow(Input::DeviceKind kind) const
{
    if (kind != Input::DeviceKind::Mouse) return GetFocusedWindow();
    if (m_captureWindow) return m_captureWindow;
#ifdef _WIN32
    if (!GetFocusedWindow()) return {};
    POINT point{}; if (!GetCursorPos(&point)) return {};
    const auto hover = WindowFromPoint(point);
    if (const auto id = FindWindowId(reinterpret_cast<uintptr_t>(hover))) return id;
    return hover ? FindWindowId(reinterpret_cast<uintptr_t>(GetAncestor(hover, GA_ROOT))) : Input::WindowId{};
#else
    return m_physicalPointerWindow;
#endif
}
void PlatformInputBackend::SubmitPhysical(Input::InputEvent event)
{
    const auto* device = m_input.FindDevice(event.device);
    if (device && device->descriptor.kind == Input::DeviceKind::Mouse && event.window &&
        (event.type == Input::InputEventType::ButtonDown || event.type == Input::InputEventType::ButtonUp || event.type == Input::InputEventType::Wheel))
        for (const auto& entry : m_registrations) if (entry->id == event.window)
        {
            double x = 0, y = 0, screenX = 0, screenY = 0;
#ifdef _WIN32
            POINT point{}; GetCursorPos(&point); screenX = point.x; screenY = point.y;
            ScreenToClient(reinterpret_cast<HWND>(entry->nativeHandle), &point); x = point.x; y = point.y;
#elif defined(__linux__)
            // Linux: the X11 backend reports both the client-relative pointer and the window
            // origin, so the screen position is their sum -- the same composition the Win32
            // branch performs with ScreenToClient in reverse.
            {
                const NLS::Platform::X11Window* x11Window =
                    entry->x11Window;
                if (x11Window == nullptr) break;
                x11Window->QueryPointer(x, y);
                const NLS::Platform::WindowState state = x11Window->QueryState();
                screenX = x + state.positionX; screenY = y + state.positionY;
            }
#elif defined(__APPLE__)
            // macOS: same composition as the Linux arm -- the Cocoa backend reports the
            // client-relative pointer and the window origin, so the screen position is their sum.
            {
                if (entry->cocoaWindow == nullptr) break;
                entry->cocoaWindow->QueryPointer(x, y);
                const NLS::Platform::WindowState state = entry->cocoaWindow->QueryState();
                screenX = x + state.positionX; screenY = y + state.positionY;
            }
#endif
            if (event.type != Input::InputEventType::Wheel) { event.x = x; event.y = y; }
            event.screenX = screenX; event.screenY = screenY;
            event.flags = static_cast<Input::InputEventFlags>(static_cast<uint8_t>(event.flags) | static_cast<uint8_t>(Input::InputEventFlags::ScreenPosition));
            break;
        }
    m_input.SubmitEvent(event);
}
bool PlatformInputBackend::EnablePhysicalDevices(bool enabled)
{
    if (!enabled) { m_physical.reset(); return true; }
    if (!m_physical) m_physical = std::make_unique<PhysicalInputDevices>(m_input,
        [this](Input::DeviceKind kind) { return PhysicalWindow(kind); }, [this](Input::InputEvent event) { SubmitPhysical(event); });
    return m_physical->Start(reinterpret_cast<uintptr_t>(m_window.GetNativeWindowHandle()));
}
const PhysicalInputStatus& PlatformInputBackend::GetPhysicalInputStatus() const
{
    static const PhysicalInputStatus disabled;
    return m_physical ? m_physical->GetStatus() : disabled;
}
#ifdef _WIN32
bool PlatformInputBackend::HandleNativeInputMessage(unsigned int message, uintptr_t wparam, intptr_t lparam)
{
    return HandleNativeInputMessage(m_window.GetNativeWindowHandle(), m_mainWindow, message, wparam, lparam);
}

bool PlatformInputBackend::HandleNativeInputMessage(void* hwnd, Input::WindowId windowId,
    unsigned int message, uintptr_t wparam, intptr_t lparam)
{
    bool handled = false;
    const auto window = static_cast<HWND>(hwnd);
    const auto appendUtf8 = [](std::string& output, const std::wstring& wide)
    {
        output.resize(wide.size() * 4u, '\0');
        const int count = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
            output.data(), static_cast<int>(output.size()), nullptr, nullptr);
        if (count > 0)
            output.resize(static_cast<size_t>(count));
    };
    // A mouse button press while a composition is pending commits it first.
    // Without this, clicking away from a half-typed CJK composition DISCARDS the text -- which a user
    // experiences as "my input disappeared".
    if (window != nullptr && m_text.HasComposition() &&
        (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN))
    {
        HIMC context = ImmGetContext(window);
        if (context != nullptr)
        {
            const LONG bytes = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
            if (bytes > 0)
            {
                std::wstring wide(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                ImmGetCompositionStringW(context, GCS_COMPSTR, wide.data(), bytes);
                std::string utf8;
                appendUtf8(utf8, wide);
                // Commit through the same path GCS_RESULTSTR uses, so a click produces exactly the text
                // an IME commit would have produced rather than a second, subtly different route.
                m_text.CommitText(utf8, windowId, m_input.AllocateActivitySequence(),
                    m_input.Now());

                // The IME is closed and the composition string cleared. The open
                // status reset is not optional: without it the IME keeps composing after the commit.
                ImmSetOpenStatus(context, FALSE);
                char empty = '\0';
                ImmSetCompositionStringW(context, SCS_SETSTR, &empty, 0, &empty, 0);
            }
            m_text.ClearComposition();
            ImmReleaseContext(window, context);
        }
    }

    if (window != nullptr && message == WM_CHAR && windowId == m_mainWindow)
    {
        // Backspace/Delete are key operations, never text. WM_CHAR still carries those
        // control units, and committing them painted replacement boxes.
        const auto unit = static_cast<char16_t>(wparam);
        if (unit >= 0x20u && unit != 0x7fu)
            m_text.Commit(static_cast<char32_t>(unit), windowId,
                m_input.AllocateActivitySequence(), m_input.Now());
    }
    else if (window != nullptr && message == WM_IME_STARTCOMPOSITION)
    {
        m_text.SetComposition(std::string(), 0u);
        // Reapply after the IME starts its session, even when the caret has not
        // moved since focus. Geometry is already registered before pre-edit.
        for (const auto& entry : m_registrations)
            if (entry->id == windowId && entry->textRectValid)
                SetNativeTextInputRect(entry->id, entry->textPosition, entry->textLineHeight);
        // The engine owns this composition; letting DefWindowProc translate it would
        // also generate WM_IME_CHAR/WM_CHAR and duplicate the committed text.
        handled = true;
    }
    else if (window != nullptr && message == WM_IME_ENDCOMPOSITION)
    {
        m_text.ClearComposition();
        handled = true;
    }
    else if (window != nullptr && message == WM_IME_CHAR)
    {
        // IME characters are committed through GCS_RESULTSTR; committing WM_IME_CHAR as well duplicates them.
        m_text.ClearComposition();
        handled = true;
    }
    else if (window != nullptr && message == WM_IME_COMPOSITION)
    {
        HIMC context = ImmGetContext(window);
        if (context != nullptr)
        {
            if ((lparam & GCS_COMPSTR) != 0)
            {
                const LONG bytes = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
                if (bytes > 0)
                {
                    std::wstring wide(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                    ImmGetCompositionStringW(context, GCS_COMPSTR, wide.data(), bytes);
                    std::string utf8;
                    appendUtf8(utf8, wide);
                    m_text.SetComposition(utf8, static_cast<uint32_t>(utf8.size()));
                }
                else
                {
                    m_text.ClearComposition();
                }
            }
            if ((lparam & GCS_RESULTSTR) != 0)
            {
                const LONG bytes = ImmGetCompositionStringW(context, GCS_RESULTSTR, nullptr, 0);
                if (bytes > 0)
                {
                    std::wstring wide(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                    ImmGetCompositionStringW(context, GCS_RESULTSTR, wide.data(), bytes);
                    std::string utf8;
                    appendUtf8(utf8, wide);
                    m_text.CommitText(utf8, windowId, m_input.AllocateActivitySequence(), m_input.Now());
                }
                m_text.ClearComposition();
            }
            ImmReleaseContext(window, context);
        }
        // Both composition and result were extracted above. Consume the message so
        // DefWindowProc does not turn the result into a second WM_CHAR commit.
        handled = true;
    }
    else if (window != nullptr && message == WM_IME_NOTIFY)
    {
        // IMN_SETCONVERSIONMODE reports whether the IME is in NATIVE (CJK)
        // input, and The reference records it so UI can show the current mode. Nullus already had
        // TextInputService::SetImeSelected as the destination but NOTHING called it -- a setter with no
        // producer. This message is the missing producer.
        if (wparam == IMN_SETCONVERSIONMODE)
        {
            HIMC context = ImmGetContext(window);
            if (context != nullptr)
            {
                DWORD conversion = 0u;
                DWORD sentence = 0u;
                if (ImmGetConversionStatus(context, &conversion, &sentence) != 0)
                {
                    // IME_CMODE_NATIVE is the bit separating native input (Kana/Hangul) from
                    // alphanumeric, which is exactly what the checks (WinIME.cpp:158-161).
                    m_text.SetImeSelected((conversion & IME_CMODE_NATIVE) != 0u);
                }
                ImmReleaseContext(window, context);
            }
        }
        // While the window covers its monitor the candidate list is
        // suppressed, because a candidate window painted over a fullscreen game is worse than none.
        //
        // The condition is IsFullscreen() and NOT IsModeFullscreen(m_displayMode): the question is
        // whether the window actually covers the monitor, and FullscreenMode::Invalid counts as
        // fullscreen in that helper -- which would suppress candidates on ordinary windows. That is
        // the trap the SetupDisplay guard fell into three times.
        if (windowId == m_mainWindow && m_window.IsFullscreen() &&
            (wparam == IMN_OPENCANDIDATE || wparam == IMN_CHANGECANDIDATE ||
                wparam == IMN_CLOSECANDIDATE))
        {
            handled = true;
        }
    }
    else if (window != nullptr && message == WM_IME_REQUEST)
    {
        if (wparam == IMR_QUERYCHARPOSITION && lparam != 0)
        {
            auto* position = reinterpret_cast<IMECHARPOSITION*>(lparam);
            const auto entry = std::find_if(m_registrations.begin(), m_registrations.end(),
                [windowId](const auto& value) { return value->id == windowId; });
            // Only offset zero is available from the caret-rectangle contract.
            // Unsupported offsets must not be reported as a successful query.
            if (position->dwSize >= sizeof(IMECHARPOSITION) && position->dwCharPos == 0u &&
                entry != m_registrations.end() && (*entry)->textRectValid)
            {
                position->pt = { static_cast<LONG>(std::lround((*entry)->textPosition.x)),
                    static_cast<LONG>(std::lround((*entry)->textPosition.y)) };
                position->cLineHeight = static_cast<UINT>(std::ceil((*entry)->textLineHeight));
                RECT document{};
                GetClientRect(window, &document);
                POINT origin{ document.left, document.top };
                ClientToScreen(window, &origin);
                OffsetRect(&document, origin.x, origin.y);
                position->rcDocument = document;
                handled = true;
            }
        }
    }
    if (m_physical) m_physical->HandleMessage(message, wparam, lparam);
    return handled;
}
#endif

void PlatformInputBackend::Receive(Registration& registration, WindowInputEvent event)
{
    if (event.type == WindowInputEventType::FocusLost) ClearTextInputRect(registration.id);
    if (event.type == WindowInputEventType::FocusLost && registration.id == m_captureWindow) SetPointerCapture(false, nullptr);
    if (event.type == WindowInputEventType::PointerMove && !event.pointerWarp && registration.pendingWarp &&
        std::abs(event.x - registration.warpTarget.x) < .5 && std::abs(event.y - registration.warpTarget.y) < .5)
    { event.pointerWarp = true; registration.pendingWarp = false; }
    using Kind = WindowInputEventType;
    using Type = Input::InputEventType;
    if (event.type == Kind::Character)
    {
        m_text.Commit(static_cast<char32_t>(event.character), registration.id, m_input.AllocateActivitySequence(), m_input.Now());
        return;
    }
    if (m_physical)
    {
        const auto& status = m_physical->GetStatus();
        if (status.keyboard && (event.type == Kind::KeyDown || event.type == Kind::KeyUp || event.type == Kind::KeyRepeat)) return;
        if (status.mouse && (event.type == Kind::MouseDown || event.type == Kind::MouseUp || event.type == Kind::Wheel)) return;
        if (status.mouse && event.type == Kind::PointerMove) event.pointerWarp = true;
    }
    Input::InputEvent raw;
    raw.window = registration.id;
    const auto* window = m_input.GetWindowState(registration.id);
    if (!window) return;
    raw.ingress = window->ingress;
    // Which producer delivered this. The registration distinguishes them by which handle it holds:
    // the native window handle the backends expose, and it is what the reconciler compares.
    // native handle) on Windows.
#if defined(__linux__)
    raw.source = Input::InputEventSource::X11;
#else
    raw.source = Input::InputEventSource::Win32;
#endif
    raw.scanCode = event.scanCode;
    raw.modifiers = event.modifiers;

    // Client coordinates in, image coordinates out.
    //
    // A borderless fullscreen window covers a monitor whose aspect rarely matches the resolution the
    // renderer was asked for, so the image sits inside the client area with bars around it (see
    // Letterbox). Backends report pointer position in CLIENT pixels, because that is what the OS
    // gives them; the engine's input contract is in image pixels, because that is what the UI and the
    // camera math are laid out in. Skipping this mapping makes every click land offset by the bar
    // size, growing worse the further the click is from the origin.
    //
    // The window owns the letterbox, not this backend: the backend does not know the render resolution.
    // Reading it here, at the single point where events become InputEvents, means every event type
    // goes through the same mapping instead of each one remembering to.
    int32_t imageX = event.x;
    int32_t imageY = event.y;
    if (registration.ownerWindow != nullptr)
    {
        registration.ownerWindow->GetLetterbox().MapClientPointToResolution(event.x, event.y,
            imageX, imageY);
    }
    raw.x = imageX;
    raw.y = imageY;
    bool hasPointerPosition = event.type == Kind::PointerMove;
#ifdef _WIN32
    hasPointerPosition = hasPointerPosition || event.type == Kind::MouseDown || event.type == Kind::MouseUp;
#endif
    if (hasPointerPosition)
    {
        int32_t hostX = imageX;
        int32_t hostY = imageY;
#ifdef _WIN32
        if (registration.ownerWindow == nullptr)
        {
            POINT point{static_cast<LONG>(event.x), static_cast<LONG>(event.y)};
            ClientToScreen(reinterpret_cast<HWND>(registration.nativeHandle), &point);
            ScreenToClient(reinterpret_cast<HWND>(m_window.GetNativeWindowHandle()), &point);
            m_window.GetLetterbox().MapClientPointToResolution(point.x, point.y, hostX, hostY);
        }
#endif
        raw.hostX = hostX;
        raw.hostY = hostY;
        raw.hasHostPosition = true;
    }
    switch (event.type)
    {
    case Kind::KeyDown: raw.type = Type::ButtonDown; break;
    case Kind::KeyUp: raw.type = Type::ButtonUp; break;
    case Kind::KeyRepeat: raw.type = Type::ButtonRepeat; break;
    case Kind::MouseDown: raw.type = Type::ButtonDown; break;
    case Kind::MouseUp: raw.type = Type::ButtonUp; break;
    case Kind::PointerMove: raw.type = Type::PointerMove; break;
    case Kind::Wheel: raw.type = Type::Wheel; break;
    case Kind::Swipe: raw.type = Type::Swipe; break;
    case Kind::FocusGained: raw.type = Type::FocusGained; registration.focusLost = false; break;
    case Kind::FocusLost: raw.type = Type::FocusLost; registration.focusLost = true; break;
    case Kind::CaptureLost: raw.type = Type::CaptureLost; break;
    default: return;
    }
    if (event.type == Kind::KeyDown || event.type == Kind::KeyUp || event.type == Kind::KeyRepeat)
    {
        if (event.key < 0 || event.key >= 512) return;
        raw.device = m_input.GetKeyboard();
        raw.control = static_cast<uint16_t>(event.key);
#ifdef _WIN32
        // Retain physical state during an internal focus transfer. The native
        // release reconciler covers the per-window key-up suppression a losing window causes.
        if (event.type == Kind::KeyUp && registration.focusLost) raw.flags = Input::InputEventFlags::FocusReset;
#endif
#ifdef _WIN32
        // S1: Win32 answers this directly; see LogicalKey's native branch.
        raw.logicalKey = LogicalKey(event.key, event.scanCode);
#elif defined(__linux__)
        // X11: the logical key is derived from the hardware keycode through the same keyboard
        // mapping the X11 backend uses. The logical key comes from the same table on
        // this platform, because its mere presence in the expression would keep the import alive.
        raw.logicalKey = LogicalKey(event.key, event.scanCode);
#elif defined(__APPLE__)
        // macOS: LogicalKey answers 0 here (AppKit has no virtual-keycode -> character
        // query, and the produced character arrives as its own Character event), so this is the
        // same shape as the Linux arm.
        raw.logicalKey = LogicalKey(event.key, event.scanCode);
#endif
    }
    else if (event.type == Kind::MouseDown || event.type == Kind::MouseUp)
    {
        if (event.key < 0 || event.key >= 8) return;
        raw.device = m_input.GetMouse();
        raw.control = static_cast<uint16_t>(event.key);
    }
    else if (event.type == Kind::PointerMove || event.type == Kind::Wheel || event.type == Kind::CaptureLost)
        raw.device = m_input.GetMouse();
    if (hasPointerPosition)
    {
        raw.flags = static_cast<Input::InputEventFlags>(
            static_cast<uint8_t>(Input::InputEventFlags::ScreenPosition) | (event.pointerWarp ? static_cast<uint8_t>(Input::InputEventFlags::PointerWarp) : 0u));
        int x = 0, y = 0;
#ifdef _WIN32
        // S1: the window origin in screen space, read from the native backend rather than
        // through a third-party call that would keep an import alive for a value it can compute.
        {
            POINT origin{};
            ClientToScreen(reinterpret_cast<HWND>(registration.nativeHandle), &origin);
            x = origin.x; y = origin.y;
        }
#elif defined(__linux__)
        // Linux: the X11 backend reports the window origin, which is the same quantity Win32 gets
        // from ClientToScreen in reverse.
        if (registration.x11Window != nullptr)
        {
            const NLS::Platform::WindowState state = registration.x11Window->QueryState();
            x = state.positionX; y = state.positionY;
        }
#elif defined(__APPLE__)
        // macOS: the Cocoa backend reports the window origin, the same quantity Win32 gets from
        // ClientToScreen in reverse.
        if (registration.cocoaWindow != nullptr)
        {
            const NLS::Platform::WindowState state = registration.cocoaWindow->QueryState();
            x = state.positionX; y = state.positionY;
        }
#endif
        raw.screenX = event.x + x;
        raw.screenY = event.y + y;
    }
    m_input.SubmitEvent(raw);
}

void PlatformInputBackend::SubmitLegacy(const WindowInputEvent& event)
{
    for (const auto& registration : m_registrations)
        if (registration->id == m_mainWindow) { Receive(*registration, event); return; }
}

#if !defined(_WIN32) && !defined(__linux__) && !defined(__APPLE__)
// S1: unreachable on Windows -- RegisterWin32Window is the ingress there, so this would
#endif
#if !defined(_WIN32) && !defined(__linux__) && !defined(__APPLE__)
// S1: unreachable on Windows -- RegisterWin32Window is the ingress there, so this would
#endif
void PlatformInputBackend::AttachWindowContext(Input::WindowId window, InputForwardingContext forwarding)
{
    for (const auto& r : m_registrations) if (r->id == window)
    {
        if (r->forwarding.context && r->forwarding.context != forwarding.context) throw std::logic_error("A native window already belongs to an ImGui context");
        r->forwarding = forwarding;
#if !defined(_WIN32) && !defined(__linux__) && !defined(__APPLE__)
        // S1: Windows installs its own window procedure, so there is nothing to attach here.
        (void)r;
#endif
        return;
    }
    throw std::invalid_argument("Input window is not registered");
}
void PlatformInputBackend::DetachWindowContext(Input::WindowId window, void* context)
{
    for (const auto& r : m_registrations) if (r->id == window && r->forwarding.context == context)
    {
#if !defined(_WIN32) && !defined(__linux__) && !defined(__APPLE__)
        // S1: nothing to restore on Windows.
    
#endif
        r->forwarding = {};
        return;
    }
}
InputForwardingContext PlatformInputBackend::GetWindowContext(uintptr_t nativeHandle) const
{
    if (!nativeHandle) return {};
    for (const auto& r : m_registrations) if (r->nativeHandle == nativeHandle) return r->forwarding;
    return {};
}

bool PlatformInputBackend::UnregisterWindow(Input::WindowId id)
{
    if (m_captureWindow == id) SetPointerCapture(false, nullptr);
    const auto found = std::find_if(m_registrations.begin(), m_registrations.end(),
        [id](const auto& value) { return value->id == id; });
    if (found == m_registrations.end()) return false;
    auto& r = **found;
    ClearTextInputRect(id);
    RestoreTextCallbacks(r);
    if (r.ownerWindow && r.listener) r.ownerWindow->InputEvent.RemoveListener(r.listener);
#if !defined(_WIN32) && !defined(__linux__) && !defined(__APPLE__)
    // S1: Windows installs its own window procedure, so there is nothing to restore here.
#endif
#ifdef _WIN32
    if (r.originalProc)
    {
        const auto hwnd = reinterpret_cast<HWND>(r.nativeHandle);
        if (IsWindow(hwnd))
        {
            if (reinterpret_cast<WNDPROC>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC)) == Registration::WindowProc)
                SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(r.originalProc));
            RemovePropW(hwnd, L"Nullus.InputCollector");
        }
    }
#endif
    if (r.ownerWindow && r.ownerWindow->GetInputBackend() == this) r.ownerWindow->SetInputBackend(nullptr);
    m_input.UnregisterWindow(id);
    m_registrations.erase(found);
    return true;
}
bool PlatformInputBackend::SetPointerCapture(bool capture, const void* owner)
{
    // Legacy overload: the only historical consumer is the fly camera, which
    // relies on capture also enabling infinite cursor wrapping.
    return SetPointerCapture(capture, owner, CursorWrapPolicy::EnabledWithCapture);
}

bool PlatformInputBackend::SetPointerCapture(bool capture, const void* owner, const CursorWrapPolicy wrap)
{
    if (!capture)
    {
        if (!m_captureWindow || (owner && owner != m_captureOwner)) return false;
        const auto previous = m_captureWindow; m_captureWindow = {}; m_captureOwner = nullptr;
        for (const auto& record : m_registrations) if (record->id == previous)
        {
            record->wrap.SetEnabled(false);
            // Only disable wrapping that this capture enabled. A capture with
            // CursorWrapPolicy::Never must not clear a lease another feature
            // (the infinite-drag cursor lease) is currently holding.
            if (record->ownerWindow && m_captureWrapPolicy == CursorWrapPolicy::EnabledWithCapture)
                record->ownerWindow->SetInfiniteCursorWrapEnabled(false);
#ifdef _WIN32
            if (GetCapture() == reinterpret_cast<HWND>(record->nativeHandle)) ReleaseCapture();
#endif
        }
        m_captureWrapPolicy = CursorWrapPolicy::EnabledWithCapture;
        return true;
    }
    if (m_captureWindow) return owner == m_captureOwner;
    auto window = m_input.GetPointerWindow();
    if (!m_input.GetWindowState(window)) window = m_mainWindow;
    for (const auto& record : m_registrations) if (record->id == window)
    {
        m_captureWindow = window; m_captureOwner = owner; m_captureWrapPolicy = wrap;
        record->wrap.SetEnabled(true);
        if (record->ownerWindow && wrap == CursorWrapPolicy::EnabledWithCapture)
            record->ownerWindow->SetInfiniteCursorWrapEnabled(true);
#ifdef _WIN32
        SetCapture(reinterpret_cast<HWND>(record->nativeHandle));
#endif
        return true;
    }
    return false;
}
Maths::Vector2 PlatformInputBackend::PollPointerWrap()
{
    if (!m_captureWindow) return m_window.PollInfiniteCursorWrap();
    for (const auto& record : m_registrations) if (record->id == m_captureWindow)
    {
        const auto* state = m_input.GetWindowState(record->id);
        // Only a wrapping capture is revoked by losing focus. A plain UI capture
        // (CursorWrapPolicy::Never) has nothing to poll and must keep its
        // lifetime; ending it here would cancel a widget drag on Alt-Tab.
        if (m_captureWrapPolicy == CursorWrapPolicy::Never) return {};
        if (!state || !state->focused) { SetPointerCapture(false, nullptr); return {}; }
        if (record->ownerWindow) return record->ownerWindow->PollInfiniteCursorWrap();
        double x=0, y=0; int width=0, height=0;
#ifdef _WIN32
        // S1: the native branch is the only branch, and
        // a runtime guard cannot eliminate a call from the import table.
        {
            const auto hwnd = reinterpret_cast<HWND>(record->nativeHandle); POINT point{}; RECT rect{};
            GetCursorPos(&point); ScreenToClient(hwnd,&point); GetClientRect(hwnd,&rect);
            x=point.x; y=point.y; width=rect.right; height=rect.bottom;
        }
#elif defined(__linux__)
        // Linux: the X11 backend answers both pieces; X11 has no separate framebuffer size.
        if (record->x11Window != nullptr)
        {
            const NLS::Platform::WindowState x11State = record->x11Window->QueryState();
            record->x11Window->QueryPointer(x, y);
            width = static_cast<int>(x11State.clientWidth);
            height = static_cast<int>(x11State.clientHeight);
        }
#elif defined(__APPLE__)
        // macOS: the Cocoa backend answers both pieces, and multiplies the client size by the
        // backing scale for the drawable size.
        if (record->cocoaWindow != nullptr)
        {
            const NLS::Platform::WindowState cocoaState = record->cocoaWindow->QueryState();
            record->cocoaWindow->QueryPointer(x, y);
            width = static_cast<int>(cocoaState.clientWidth);
            height = static_cast<int>(cocoaState.clientHeight);
        }
#endif
        record->wrap.BeginFrame(); record->wrap.SeedCursorPosition(x,y);
        const auto request=record->wrap.Evaluate({static_cast<float>(width),static_cast<float>(height)},true);
        if (!request) return {};
        record->pendingWarp=true;record->warpTarget=request->targetPosition;
#ifdef _WIN32
        // S1: the native branch is the only branch on Windows.
        { POINT point{static_cast<LONG>(record->warpTarget.x),static_cast<LONG>(record->warpTarget.y)}; ClientToScreen(reinterpret_cast<HWND>(record->nativeHandle),&point); SetCursorPos(point.x,point.y); }
#elif defined(__linux__)
    // Linux: the X11 backend warps the pointer.
    if (auto* x11Window = record->x11Window)
        x11Window->WarpPointer(record->warpTarget.x, record->warpTarget.y);
    #elif defined(__APPLE__)
    // macOS: the Cocoa backend warps the pointer.
    if (auto* cocoaWindow = record->cocoaWindow)
        cocoaWindow->WarpPointer(record->warpTarget.x, record->warpTarget.y);
#endif
        WindowInputEvent event;event.type=WindowInputEventType::PointerMove;event.pointerWarp=true;event.x=record->warpTarget.x;event.y=record->warpTarget.y;
        Receive(*record,event);
        return request->compensation;
    }
    return {};
}

Input::DeviceId PlatformInputBackend::GetGamepad(size_t slot) const
{
    return m_controllers.GetDevice(slot);
}
void PlatformInputBackend::PollDevices()
{
#if defined(__linux__)
    // Drain the X11 queue before anything else. X11 is the source of keyboard, pointer and focus
    // events on this platform, and PollDevices runs on InputPollCompletedEvent -- after the frame's
    // poll -- which is exactly when the queued callbacks would otherwise be replayed.
    PumpX11Events();
#endif
    // The backend may attach after the native window has already received WM_SETFOCUS.
    // RegisterWindow seeds the cached state once, but if that focus message predates the
    // input collector the cached bit remains false and EditorCanvasInput rejects every
    // later pointer event. Reconcile against the platform window state once per pump.
    const auto* windowState = m_input.GetWindowState(m_mainWindow);
    if (windowState)
    {
#ifdef _WIN32
        // The top-level window remains foreground while a registered child owns keyboard focus.
        const bool nativeFocused = GetFocusedWindow() == m_mainWindow;
#else
        const bool nativeFocused = m_window.IsFocused();
#endif
#if defined(__linux__)
        constexpr auto focusSource = Input::InputEventSource::X11;
#elif defined(__APPLE__)
        constexpr auto focusSource = Input::InputEventSource::Cocoa;
#else
        constexpr auto focusSource = Input::InputEventSource::Win32;
#endif
        static_cast<void>(m_input.SynchronizeWindowFocus(m_mainWindow, nativeFocused, focusSource));
    }
    if (m_physical)
    {
        m_physicalPointerWindow = {};
        if (GetFocusedWindow())
            for (const auto& entry : m_registrations)
            {
#ifdef _WIN32
                // S1: "hovered" means "the pointer is over this window"; WindowFromPoint answers
                // exactly that, with no third-party query kept alive for it.
                POINT cursor{}; GetCursorPos(&cursor);
                if (WindowFromPoint(cursor) == reinterpret_cast<HWND>(entry->nativeHandle))
                { m_physicalPointerWindow = entry->id; break; }
#elif defined(__linux__)
                // Linux: "hovered" means the pointer is inside this window's client area, which
                // the X11 backend answers through its state query.
                if (auto* x11Window = entry->x11Window)
                {
                    double pointerX = 0.0, pointerY = 0.0;
                    const bool inside = x11Window->QueryPointer(pointerX, pointerY);
                    const NLS::Platform::WindowState state = x11Window->QueryState();
                    if (inside && pointerX >= 0.0 && pointerY >= 0.0
                        && pointerX < static_cast<double>(state.clientWidth)
                        && pointerY < static_cast<double>(state.clientHeight))
                    { m_physicalPointerWindow = entry->id; break; }
                }
#elif defined(__APPLE__)
                // macOS: "hovered" means the pointer is inside this window's client area, which the
                // Cocoa backend answers through its state query.
                if (auto* cocoaWindow = entry->cocoaWindow)
                {
                    double pointerX = 0.0, pointerY = 0.0;
                    const bool inside = cocoaWindow->QueryPointer(pointerX, pointerY);
                    const NLS::Platform::WindowState state = cocoaWindow->QueryState();
                    if (inside && pointerX >= 0.0 && pointerY >= 0.0
                        && pointerX < static_cast<double>(state.clientWidth)
                        && pointerY < static_cast<double>(state.clientHeight))
                    { m_physicalPointerWindow = entry->id; break; }
                }
#endif
            }
        m_physical->Poll();
    }
#ifdef _WIN32
    // S1: poll gamepads through XInput. The XInput layout IS the
    // layout ControllerInput expects for a "mapped" pad (15 buttons / 6 axes).
    {
        const auto pads = NLS::Platform::PollGamepads();
        for (size_t slot = 0u; slot < pads.size(); ++slot)
        {
            const auto& pad = pads[slot];
            if (!pad.connected)
            {
                m_controllers.Disconnect(slot);
                continue;
            }
            m_controllers.Update(slot, pad.name, pad.hardwareGuid, true, pad.buttons, pad.axes);
        }
    }
#elif defined(__linux__)
    // Linux reads pads through /dev/input/js* (see LinuxJoystick): the
    // engine already owns the window and the input queue here, and the joystick interface describes
    // which axis and button is which, so the fixed gamepad layout comes from the kernel's element
    // map instead of being guessed from a raw index.
    {
        std::vector<NLS::Platform::State> pads;
        m_joysticks.Poll(pads);
        for (size_t slot = 0u; slot < pads.size(); ++slot)
        {
            const auto& pad = pads[slot];
            if (!pad.connected)
            {
                m_controllers.Disconnect(slot);
                continue;
            }
            // `mapped` is only true when the poller confirmed the device exposes the full 15/6
            // layout, which is what ControllerInput requires when mapped is set.
            m_controllers.Update(slot, pad.name.c_str(), pad.hardwareGuid.c_str(), pad.mapped,
                pad.buttons, pad.axes);
        }
    }
#elif defined(__APPLE__)
    // macOS has no gamepad polling yet. PhysicalInputMac reads keyboards and mice through IOHID but
    // does not enumerate gamepads, and there is no third-party joystick API to fall back on
    // any more. Reporting disconnects is the honest answer: a pad plugged in on macOS is
    // simply not seen, rather than seen through a library the platform no longer links.
    for (size_t slot = 0u; slot < 16u; ++slot)
        m_controllers.Disconnect(slot);
#endif
#ifdef _WIN32
    ReconcileReleasedControls();
#endif
    m_input.FinishEventPump();
}

#ifdef _WIN32
void PlatformInputBackend::HandleNativeTextMessage(void* handle, unsigned int message, long long parameter)
{
    const auto window = FindWindowId(reinterpret_cast<uintptr_t>(handle));
    if (!window) return;
    if (message == WM_CAPTURECHANGED && window == m_captureWindow && GetCapture() != static_cast<HWND>(handle)) SetPointerCapture(false, nullptr);
    // Committed text arrives through the ordinary Win32 character ingress.
    // IME composition state is not surfaced: nothing observes WM_IME_*.
    (void)parameter;
}
bool PlatformInputBackend::SetNativeTextInputRect(Input::WindowId window, Maths::Vector2 screenPosition, float lineHeight)
{
    HWND hwnd = nullptr;
    for (const auto& entry : m_registrations)
        if (entry->id == window)
            hwnd = reinterpret_cast<HWND>(entry->nativeHandle);
    if (hwnd == nullptr)
        return false;

    // The public contract is the caret TOP in screen pixels. Both IMM window
    // forms take client coordinates; only IMECHARPOSITION returns screen pixels.
    POINT client{ static_cast<LONG>(std::lround(screenPosition.x)),
        static_cast<LONG>(std::lround(screenPosition.y)) };
    if (!ScreenToClient(hwnd, &client))
        return false;
    if (window == m_mainWindow)
    {
        m_text.SetCompositionCursor(screenPosition.x, screenPosition.y);
        m_text.SetCompositionLineHeight(lineHeight);
    }
    HIMC context = ImmGetContext(hwnd);
    if (context == nullptr)
        return false;
    COMPOSITIONFORM composition{};
    composition.dwStyle = CFS_POINT;
    composition.ptCurrentPos = client;
    const bool compositionSet = ImmSetCompositionWindow(context, &composition) != FALSE;
    CANDIDATEFORM candidate{};
    candidate.dwIndex = 0u;
    candidate.dwStyle = CFS_EXCLUDE;
    candidate.ptCurrentPos = client;
    candidate.rcArea = { client.x, client.y, client.x + 1,
        client.y + static_cast<LONG>(std::ceil(lineHeight)) };
    const bool candidateSet = ImmSetCandidateWindow(context, &candidate) != FALSE;
    ImmReleaseContext(hwnd, context);
    return compositionSet && candidateSet;
}

void PlatformInputBackend::ReconcileReleasedControls()
{
    // A losing window has its keys reset by the platform and may suppress the actual up in a
    // newly focused window that never saw the down. Only reconcile controls
    // still held after callbacks, so an ordinary release is never injected twice.
    const auto focused = GetFocus();
    const auto focusedWindow = focused ? FindWindowId(reinterpret_cast<uintptr_t>(focused)) : Input::WindowId{};
    if (!focusedWindow) return;
    const auto ingress = m_input.GetWindowState(focusedWindow)->ingress;
    const auto* keyboard = m_input.FindDevice(m_input.GetKeyboard());
    for (uint16_t key = 32u; key <= NLS::Platform::Last; ++key)
    {
        if (!keyboard->buttons[key]) continue;
        const int scan = NLS::Platform::ScanCodeFromKey(static_cast<int16_t>(key));
        if (scan < 0) continue;
        const UINT nativeScan = (scan & 0x100) ? 0xe000u | (scan & 0xffu) : static_cast<UINT>(scan);
        const UINT virtualKey = MapVirtualKeyExW(nativeScan, MAPVK_VSC_TO_VK_EX, GetKeyboardLayout(0));
        if (!virtualKey || (GetAsyncKeyState(static_cast<int>(virtualKey)) & 0x8000)) continue;
        m_input.SubmitEvent(MakeReconciledButtonRelease(m_input.GetKeyboard(), focusedWindow, key, scan, ingress));
    }
    const auto* mouse = m_input.FindDevice(m_input.GetMouse());
    const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    const int virtualKeys[] = {swapped ? VK_RBUTTON : VK_LBUTTON, swapped ? VK_LBUTTON : VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2};
    for (uint16_t button = 0; button < 5; ++button)
        if (mouse->buttons[button] && !(GetAsyncKeyState(virtualKeys[button]) & 0x8000))
        {
            m_input.SubmitEvent(MakeReconciledButtonRelease(m_input.GetMouse(), focusedWindow, button, 0, ingress));
        }
}
#endif

#ifdef _WIN32
Input::WindowId PlatformInputBackend::RegisterWin32Window(void* handle, InputForwardingContext forwarding)
{
    const auto hwnd = static_cast<HWND>(handle);
    if (!hwnd || !IsWindow(hwnd)) return {};
    if (const auto existing = FindWindowId(reinterpret_cast<uintptr_t>(hwnd))) return existing;
    if (GetPropW(hwnd, L"Nullus.InputCollector")) throw std::logic_error("A native window already has an input collector.");
    auto record = std::make_unique<Registration>();
    record->backend = this;
    record->nativeHandle = reinterpret_cast<uintptr_t>(hwnd);
    record->forwarding = forwarding;
    record->id = m_input.RegisterWindow(record->nativeHandle, Input::IngressKind::Win32, GetFocus() == hwnd);
    if (!record->id) return {};
    if (!InstallWin32WindowProc(*record))
    {
        static_cast<void>(m_input.UnregisterWindow(record->id));
        return {};
    }
    const auto id = record->id;
    m_registrations.push_back(std::move(record));
    return id;
}
#endif

#if defined(__linux__)
Input::WindowId PlatformInputBackend::RegisterX11Window(NLS::Platform::X11Window* window,
    InputForwardingContext forwarding)
{
    if (window == nullptr || !window->IsValid())
        return {};
    const auto handle = reinterpret_cast<uintptr_t>(window->GetNativeHandle());
    if (const auto existing = FindWindowId(handle))
        return existing;

    auto record = std::make_unique<Registration>();
    record->backend = this;
    record->x11Window = window;
    record->nativeHandle = handle;
    record->forwarding = forwarding;
    record->id = m_input.RegisterWindow(handle, Input::IngressKind::X11, false);
    if (!record->id)
        return {};

    // The registration itself is the sink context: it already carries the forwarding hooks and the
    // window, and it outlives the registration (it IS the registration).
    auto* rawRecord = record.get();
    window->SetEventSink(&PlatformInputBackend::HandleX11Event, rawRecord);

    const auto id = record->id;
    m_registrations.push_back(std::move(record));
    return id;
}

void PlatformInputBackend::PumpX11Events()
{
    // A layout switch reaches a running client as MappingNotify on the connection (not on a window),
    // so it is drained before the per-window dispatch. The X11 backend rebuilds its own key table on
    // the next query; nothing to do here beyond keeping the event from blocking the queue.
    void* displayHandle = NLS::Platform::GetSharedConnection();
    if (displayHandle == nullptr)
        return;
    Display* display = static_cast<Display*>(displayHandle);
    bool mappingChanged = false;
    while (XPending(display) > 0)
    {
        XEvent event{};
        XPeekEvent(display, &event);
        if (event.type != MappingNotify)
            break;
        XNextEvent(display, &event);
        XRefreshKeyboardMapping(&event.xmapping);
        mappingChanged = true;
    }
    (void)mappingChanged;

    for (const auto& registration : m_registrations)
    {
        if (registration->x11Window == nullptr)
            continue;
        registration->x11Window->PumpAndDispatch();
    }
}

void PlatformInputBackend::HandleX11Event(void* context, const NLS::Platform::X11WindowEvent& event)
{
    auto* registration = static_cast<Registration*>(context);
    if (registration == nullptr || registration->backend == nullptr)
        return;

    // ContextScope activates the target ImGui context for multi-viewport windows, exactly as the
    // Win32 window procedure does before delivering a message.
    Registration::ContextScope scope(registration->forwarding);

    using XEventType = NLS::Platform::WindowEventType;
    using Kind = WindowInputEventType;
    WindowInputEvent translated{};
    translated.key = event.key;
    translated.scanCode = event.scanCode;
    translated.modifiers = event.modifiers;
    translated.x = event.x;
    translated.y = event.y;
    translated.pointerWarp = event.pointerWarp;

    switch (event.type)
    {
    case XEventType::KeyDown: translated.type = Kind::KeyDown; break;
    case XEventType::KeyUp: translated.type = Kind::KeyUp; break;
    case XEventType::MouseDown:
        // The engine's mouse control index uses the button number, not the key code, so a synthetic
        // key carries the button while scanCode stays the hardware keycode.
        translated.key = static_cast<int>(event.button);
        translated.type = Kind::MouseDown;
        break;
    case XEventType::MouseUp:
        translated.key = static_cast<int>(event.button);
        translated.type = Kind::MouseUp;
        break;
    case XEventType::PointerMove: translated.type = Kind::PointerMove; break;
    case XEventType::Wheel: translated.type = Kind::Wheel; break;
    case XEventType::Character:
        translated.type = Kind::Character;
        translated.character = event.character;
        break;
    case XEventType::FocusGained: translated.type = Kind::FocusGained; break;
    case XEventType::FocusLost: translated.type = Kind::FocusLost; break;
    default:
        return;   // Resized/Moved/CloseRequested are window-state events, not input.
    }

    registration->backend->Receive(*registration, translated);
}
#endif
#if defined(__APPLE__)
void PlatformInputBackend::HandleCocoaEvent(void* context, const NLS::Platform::WindowEvent& event)
{
    auto* registration = static_cast<Registration*>(context);
    if (registration == nullptr || registration->backend == nullptr)
        return;

    // ContextScope activates the target ImGui context for multi-viewport windows, exactly as the
    // Win32 window procedure does before delivering a message.
    Registration::ContextScope scope(registration->forwarding);

    using CocoaEventType = NLS::Platform::WindowEventType;
    using Kind = WindowInputEventType;
    WindowInputEvent translated{};
    translated.key = event.key;
    translated.scanCode = event.scanCode;
    translated.modifiers = event.modifiers;
    translated.x = event.x;
    translated.y = event.y;
    translated.pointerWarp = event.pointerWarp;

    switch (event.type)
    {
    case CocoaEventType::KeyDown: translated.type = Kind::KeyDown; break;
    case CocoaEventType::KeyUp: translated.type = Kind::KeyUp; break;
    case CocoaEventType::MouseDown:
        // The engine's mouse control index uses the button number, not the key code, so a synthetic
        // key carries the button while scanCode stays the platform's own value.
        translated.key = static_cast<int>(event.button);
        translated.type = Kind::MouseDown;
        break;
    case CocoaEventType::MouseUp:
        translated.key = static_cast<int>(event.button);
        translated.type = Kind::MouseUp;
        break;
    case CocoaEventType::PointerMove: translated.type = Kind::PointerMove; break;
    case CocoaEventType::Wheel: translated.type = Kind::Wheel; break;
    case CocoaEventType::Swipe: translated.type = Kind::Swipe; break;
    case CocoaEventType::Character:
        translated.type = Kind::Character;
        translated.character = event.character;
        break;
    case CocoaEventType::FocusGained: translated.type = Kind::FocusGained; break;
    case CocoaEventType::FocusLost: translated.type = Kind::FocusLost; break;
    default:
        return;   // Resized/Moved/CloseRequested are window-state events, not input.
    }

    registration->backend->Receive(*registration, translated);
}
#endif
#ifdef _WIN32
// The Win32 window procedure. It sits inside the Windows block because it is that platform's event
// entry point: Linux has no window procedure at all (its queue is drained by PumpX11Events).
LRESULT CALLBACK PlatformInputBackend::Registration::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    auto* r = static_cast<Registration*>(GetPropW(hwnd, L"Nullus.InputCollector"));
    if (!r) return DefWindowProcW(hwnd, message, wparam, lparam);
    Registration::ContextScope context(r->forwarding);
    if (r->mainWindow == nullptr)
    {
        r->backend->HandleNativeInputMessage(hwnd, r->id, message, wparam, lparam);
        r->backend->HandleNativeTextMessage(hwnd, message, static_cast<long long>(lparam));
    }
    WindowInputEvent event;
    bool submit = true;
    Registration* targetRegistration = r;
    switch (message)
    {
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP:
    {
        const bool up = message == WM_KEYUP || message == WM_SYSKEYUP;
        event.type = up ? WindowInputEventType::KeyUp :
            (lparam & (LPARAM{1} << 30)) ? WindowInputEventType::KeyRepeat : WindowInputEventType::KeyDown;
        const auto scan = static_cast<uint16_t>(((lparam >> 16) & 0xff) | ((lparam & (LPARAM{1} << 24)) ? 0x100 : 0));
        event.key = r->scanToKey[scan]; event.scanCode = scan;
        if (GetKeyState(VK_SHIFT) & 0x8000) event.modifiers |= NLS::Platform::ModifierShift;
        if (GetKeyState(VK_CONTROL) & 0x8000) event.modifiers |= NLS::Platform::ModifierControl;
        if (GetKeyState(VK_MENU) & 0x8000) event.modifiers |= NLS::Platform::ModifierAlt;
        if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) event.modifiers |= NLS::Platform::ModifierSuper;
        break;
    }
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
    case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: case WM_XBUTTONUP:
        event.type = message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN ?
            WindowInputEventType::MouseDown : WindowInputEventType::MouseUp;
        event.key = message == WM_LBUTTONDOWN || message == WM_LBUTTONUP ? 0 :
            message == WM_RBUTTONDOWN || message == WM_RBUTTONUP ? 1 :
            message == WM_MBUTTONDOWN || message == WM_MBUTTONUP ? 2 : (GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? 3 : 4);
        event.x = GET_X_LPARAM(lparam);
        event.y = GET_Y_LPARAM(lparam);
        if (event.type == WindowInputEventType::MouseDown)
        {
            // Win32 does not automatically transfer keyboard focus between child client areas.
            // Queue WM_SETFOCUS before the press so both belong to the same sealed input pump.
            const HWND focused = GetFocus();
            if (focused != hwnd && ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) != 0 || IsChild(hwnd, focused)))
                SetFocus(hwnd);
        }
        break;
    case WM_GESTURE:
    {
        GESTUREINFO gesture{};
        gesture.cbSize = sizeof(gesture);
        if (!GetGestureInfo(reinterpret_cast<HGESTUREINFO>(lparam), &gesture) || gesture.dwID != GID_PAN)
        {
            CloseGestureInfoHandle(reinterpret_cast<HGESTUREINFO>(lparam));
            submit = false;
            break;
        }
        POINT point{static_cast<LONG>(gesture.ptsLocation.x), static_cast<LONG>(gesture.ptsLocation.y)};
        ScreenToClient(hwnd, &point);
        if ((gesture.dwFlags & GF_BEGIN) != 0u || !r->gestureActive)
        {
            r->gestureActive = true;
            r->gestureX = point.x;
            r->gestureY = point.y;
            CloseGestureInfoHandle(reinterpret_cast<HGESTUREINFO>(lparam));
            submit = false;
            break;
        }
        event.type = WindowInputEventType::Swipe;
        event.x = static_cast<double>(point.x - r->gestureX);
        event.y = static_cast<double>(point.y - r->gestureY);
        r->gestureX = point.x;
        r->gestureY = point.y;
        if ((gesture.dwFlags & GF_END) != 0u) r->gestureActive = false;
        CloseGestureInfoHandle(reinterpret_cast<HGESTUREINFO>(lparam));
        break;
    }
    case WM_MOUSEMOVE:
        event.type = WindowInputEventType::PointerMove; event.x = GET_X_LPARAM(lparam); event.y = GET_Y_LPARAM(lparam); break;
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
    {
        event.type = WindowInputEventType::Wheel;
        if (message == WM_MOUSEWHEEL) event.y = static_cast<double>(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA;
        else event.x = -static_cast<double>(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA;
        const POINT screen{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        const auto registered = [&](HWND target) -> Registration*
        {
            for (const auto& entry : r->backend->m_registrations)
                if (entry && entry->nativeHandle == reinterpret_cast<uintptr_t>(target))
                    return entry.get();
            return nullptr;
        };
        if (const auto capture = r->backend->m_captureWindow)
        {
            for (const auto& entry : r->backend->m_registrations)
                if (entry && entry->id == capture)
                    targetRegistration = entry.get();
            break;
        }
        // A wheel message targets focus. Desktop hit testing can see an unrelated
        // overlay, so retain the receiving hierarchy when no registered window is hit.
        HWND root = GetAncestor(hwnd, GA_ROOT);
        if (const auto hovered = WindowFromPoint(screen))
        {
            for (auto current = hovered; current; current = GetAncestor(current, GA_PARENT))
            {
                if (auto* hit = registered(current))
                {
                    targetRegistration = hit;
                    root = current;
                    break;
                }
            }
        }
        for (auto current = root; current;)
        {
            auto client = screen;
            if (!ScreenToClient(current, &client))
                break;
            const auto child = ChildWindowFromPointEx(current, client, CWP_SKIPDISABLED | CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
            if (!child || child == current)
                break;
            if (auto* hit = registered(child))
                targetRegistration = hit;
            current = child;
        }
        break;
    }
    case WM_SETFOCUS: event.type = WindowInputEventType::FocusGained; break;
    case WM_KILLFOCUS: event.type = WindowInputEventType::FocusLost; break;
    case WM_CAPTURECHANGED: event.type = WindowInputEventType::CaptureLost; break;
    case WM_CHAR:
    {
        if (r->mainWindow != nullptr)
        {
            // The main Window wrapper commits WM_CHAR through HandleNativeTextMessage.
            submit = false;
            break;
        }
        event.type = WindowInputEventType::Character;
        const auto unit = static_cast<char16_t>(wparam);
        if (unit >= 0xd800 && unit <= 0xdbff) { r->highSurrogate = unit; submit = false; }
        else if (unit >= 0xdc00 && unit <= 0xdfff)
        {
            event.character = r->highSurrogate ? 0x10000u + ((r->highSurrogate - 0xd800u) << 10u) + (unit - 0xdc00u) : 0xfffdu;
            r->highSurrogate = 0;
        }
        else { event.character = unit; r->highSurrogate = 0; }
        break;
    }
    default: submit = false; break;
    }
    if (submit) r->backend->Receive(*targetRegistration, event);
    // The saved ImGui platform WndProc already forwards to ImGui. Call it once.
    return CallWindowProcW(r->originalProc, hwnd, message, wparam, lparam);
}
#endif // _WIN32: the Win32 window procedure

#if defined(__linux__)
// The X11 window has no window procedure; its events are translated by the backend and delivered
// through HandleX11Event, which is defined with RegisterX11Window above.
#endif

}
