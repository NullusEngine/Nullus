#pragma once
#include "PlatformDef.h"
#include "WindowInputEvent.h"
#include "TextInputService.h"
#include "ControllerInput.h"
#include "PhysicalInputDevices.h"
#include <Eventing/Event.h>
#include <Input/InputSystem.h>
#include <array>
#include <memory>
#include <unordered_map>

namespace NLS::Windowing { class Window; }
#if defined(__linux__)
// Forward declarations keep <X11/Xlib.h> and the backend's event type out of this header, which the
// engine includes widely. The definitions live in Backends/X11/X11Window.h.
namespace NLS::Platform
{
class X11Window;
struct X11WindowEvent;
}
// The joystick poller is held by value, so its definition is needed here rather than a forward
// declaration; its header is small and does not pull in X11 or <linux/joystick.h>.
#include "Windowing/Inputs/Linux/LinuxJoystick.h"
#endif
#if defined(__APPLE__)
// Same treatment as X11: forward declarations keep <AppKit/AppKit.h> out of a header the engine
// includes widely. The definitions live in Backends/Cocoa/CocoaWindow.h.
namespace NLS::Platform
{
class CocoaWindow;
struct WindowEvent;
}
#endif
namespace NLS::Windowing
{
// Supplied by the UI adapter; Platform does not include or link ImGui.
struct InputForwardingContext
{
    void* context = nullptr;
    void* (*activate)(void*) = nullptr;
    void (*restore)(void*) = nullptr;
};

class NLS_PLATFORM_API PlatformInputBackend final
{
public:
    PlatformInputBackend(Input::InputSystem& input, Window& mainWindow);
    ~PlatformInputBackend();
    PlatformInputBackend(const PlatformInputBackend&) = delete;
    PlatformInputBackend& operator=(const PlatformInputBackend&) = delete;

    Input::WindowId GetMainWindowId() const { return m_mainWindow; }
#ifdef _WIN32
    Input::WindowId RegisterWin32Window(void* hwnd, InputForwardingContext forwarding = {});
    void HandleNativeTextMessage(void* hwnd, unsigned int message, long long parameter);
#endif
#if defined(__linux__)
    // Registers an X11 window as an input source. The backend polls that window's queue through the
    // shared X connection and translates events, so this is the Linux equivalent of
    // RegisterWin32Window -- except that X11 is queue-driven, so the caller also drives
    // PumpX11Events once per frame.
    Input::WindowId RegisterX11Window(NLS::Platform::X11Window* window, InputForwardingContext forwarding = {});
    // Drains all registered X11 windows' events and feeds them into the input system. Called from
    // Device::PollEvents.
    void PumpX11Events();
    [[nodiscard]] bool ConsumeX11CloseRequested();
#endif
    // Screen-pixel position of the caret TOP; lineHeight describes its exclusion
    // area. The backend converts to client coordinates for the native IME forms.
    bool SetTextInputRect(Input::WindowId window, Maths::Vector2 screenPosition, float lineHeight);
    bool SetTextInputRect(Input::WindowId window, Maths::Vector2 screenPosition, float lineHeight, const void* owner);
    bool SetTextInputRect(Input::WindowId window, Maths::Vector2 screenPosition, float lineHeight, const void* owner, uint64_t ownerToken);
    bool ClearTextInputRect(Input::WindowId window, const void* owner = nullptr);
    // Committed text only: this engine does not surface IME composition state or
    // candidate positioning, because the platform exposes no hooks for them and
    // Nullus does not patch third-party libraries.
    TextInputCapabilities GetTextInputCapabilities(Input::WindowId window) const;

    // Whether a pointer capture also enables infinite cursor wrapping.
    //
    // Historically SetPointerCapture(true, owner) did both, because the only
    // consumer was the fly camera. Retained UI widgets need OS-level pointer
    // capture (release is still delivered when the pointer leaves the client
    // area) without hijacking the cursor, so the policy is now explicit while
    // the original overload keeps its old behaviour.
    enum class CursorWrapPolicy : uint8_t
    {
        // Legacy behaviour: capture enables infinite cursor wrapping.
        EnabledWithCapture,
        // Capture only; the cursor is never wrapped by this capture.
        Never
    };

    bool SetPointerCapture(bool capture, const void* owner);
    // Capture with an explicit wrapping policy. Unlike the overload above,
    // `Never` cannot be released by an unrelated per-frame cursor request: the
    // capture lifetime is independent of any cursor-effect renewal.
    bool SetPointerCapture(bool capture, const void* owner, CursorWrapPolicy wrap);
    Maths::Vector2 PollPointerWrap();
    Input::WindowId GetPointerCaptureWindow() const { return m_captureWindow; }
    bool OwnsPointerCapture(const void* owner) const { return m_captureWindow && m_captureOwner == owner; }
    bool UnregisterWindow(Input::WindowId window);
    Input::WindowId FindWindowId(uintptr_t nativeHandle) const;
    void AttachWindowContext(Input::WindowId window, InputForwardingContext forwarding);
    void DetachWindowContext(Input::WindowId window, void* context);
    InputForwardingContext GetWindowContext(uintptr_t nativeHandle) const;
    void SubmitLegacy(const WindowInputEvent& event);
    void PollDevices();
    bool EnablePhysicalDevices(bool enabled);
    bool ArePhysicalDevicesEnabled() const { return bool(m_physical); }
    const PhysicalInputStatus& GetPhysicalInputStatus() const;
    Input::WindowId GetFocusedWindow() const;
#ifdef _WIN32
    // Returns true when the backend consumed the message and the window should report it handled.
    //
    // This used to return void, so the backend could observe a message but never suppress one. The
    // IME needs suppression: while a window covers its monitor the candidate list must not paint over
    // it (returning handled is exactly that), and a void hook can describe
    // that condition without being able to act on it.
    bool HandleNativeInputMessage(unsigned int message, uintptr_t wparam, intptr_t lparam);
    // Per-window variant used by secondary/child windows. The first overload always addresses the
    // main window; this one commits text and positions the IME for the window that received it.
    bool HandleNativeInputMessage(void* hwnd, Input::WindowId window, unsigned int message,
        uintptr_t wparam, intptr_t lparam);
#endif
    Input::DeviceId GetGamepad(size_t slot) const;
    TextInputService& GetTextInput() { return m_text; }
    bool SetImeCompositionMode(TextImeCompositionMode mode);
    bool SetImeCompositionCursor(Maths::Vector2 screenPosition, float lineHeight);
    [[nodiscard]] bool IsImeSelected() const { return m_text.IsImeSelected(); }
    const TextInputService& GetTextInput() const { return m_text; }
    Input::InputSystem& GetInputSystem() const { return m_input; }
    std::weak_ptr<const void> GetLifetime() const { return m_lifetime; }

private:
    struct Registration;
    void Receive(Registration& registration, WindowInputEvent event);
    void InstallTextCallbacks(Registration& registration);
    void RestoreTextCallbacks(Registration& registration);
    bool SetNativeTextInputRect(Input::WindowId, Maths::Vector2, float);
    Input::WindowId PhysicalWindow(Input::DeviceKind) const;
    void SubmitPhysical(Input::InputEvent event);
#ifdef _WIN32
    bool InstallWin32WindowProc(Registration& registration);
    void ReconcileReleasedControls();
#endif
#if defined(__linux__)
    // The X11 backend dispatches through a plain function pointer + context (it must not know about
    // this class). A static member is what lets that trampoline reach the private Receive without
    // widening the class's public surface.
    static void HandleX11Event(void* context, const NLS::Platform::X11WindowEvent& event);
#endif
#if defined(__APPLE__)
    // The Cocoa backend publishes translated events through a plain function pointer; a static
    // member is what lets that trampoline reach the private Receive without widening the class's
    // public surface. Same shape as HandleX11Event.
    static void HandleCocoaEvent(void* context, const NLS::Platform::WindowEvent& event);
#endif
    Input::InputSystem& m_input;
    Window& m_window;
    Input::WindowId m_mainWindow;
    Input::WindowId m_captureWindow;
    const void* m_captureOwner = nullptr;
    // Which policy opened the current capture. Release only clears cursor
    // wrapping when this capture was the one that enabled it.
    CursorWrapPolicy m_captureWrapPolicy = CursorWrapPolicy::EnabledWithCapture;
    ListenerID m_pollListener = 0;
    ListenerID m_pollBeginListener = 0;
    std::vector<std::unique_ptr<Registration>> m_registrations;
    ControllerInput m_controllers;
#if defined(__linux__)
    // Reads pads from /dev/input/js*. Linux reaches gamepads through the kernel's joystick
    // interface rather than a third-party one, so this replaces the joystick loop on this platform.
    NLS::Platform::Poller m_joysticks;
#endif
    std::unique_ptr<PhysicalInputDevices> m_physical;
    Input::WindowId m_physicalPointerWindow;
    TextInputService m_text;
    std::shared_ptr<const void> m_lifetime = std::make_shared<int>(0);
};
}
