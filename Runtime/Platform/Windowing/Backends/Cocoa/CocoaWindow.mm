#include "CocoaWindow.h"
// AppKit virtual keycode -> engine key code, the macOS counterpart of Win32KeyMapping.
#include "Windowing/Inputs/Cocoa/CocoaKeyMapping.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
// CGWarpMouseCursorPosition / CGDisplayCopyDisplayMode are CoreGraphics, which AppKit does not pull
// in transitively through this path.
#import <CoreGraphics/CoreGraphics.h>

#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------------------------------------
// Delegate
//
// AppKit talks to the window through a delegate and to the content view through a view subclass.
// Both are defined here rather than in the header so the C++ interface stays AppKit-free.
// ---------------------------------------------------------------------------------------------

namespace
{
// The event context is a single pointer so the delegate does not know about the backend's class.
struct EventBridge
{
    NLS::Platform::CocoaWindow::EventSink sink = nullptr;
    void* context = nullptr;
    bool closeRequested = false;
};

bool IsWindowZoomed(NSWindow* window) {
    // AppKit allocates temporary arrays even when queried outside the event pump.
    @autoreleasepool {
        return [window isZoomed];
    }
}

// Engine modifier bits, matching Input::InputEventFlags' modifier values.
uint32_t ModifiersFromFlags(NSEventModifierFlags flags)
{
    uint32_t modifiers = 0u;
    if ((flags & NSEventModifierFlagShift) != 0)
        modifiers |= 1u << 0u;
    if ((flags & NSEventModifierFlagControl) != 0)
        modifiers |= 1u << 1u;
    if ((flags & NSEventModifierFlagOption) != 0)
        modifiers |= 1u << 2u;
    if ((flags & NSEventModifierFlagCommand) != 0)
        modifiers |= 1u << 3u;
    return modifiers;
}

} // namespace

// The content view turns AppKit events into the engine's POD events. It is a plain NSView
// subclass: creating an NSOpenGLView or MTKView here would tie the window backend to a renderer.
@interface NullusCocoaView : NSView
@property (nonatomic, assign) EventBridge* bridge;
@end

@implementation NullusCocoaView
// Accepting first-responder status is what lets this view receive keyDown:/keyUp: at all.
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isFlipped { return YES; } // top-left origin, matching the engine's convention

- (void)dispatchEvent:(const NLS::Platform::WindowEvent&)event
{
    EventBridge* bridge = self.bridge;
    if (bridge == nullptr || bridge->sink == nullptr)
        return;
    bridge->sink(bridge->context, event);
}

// --- Keyboard ---------------------------------------------------------------------------------

- (void)keyDown:(NSEvent*)event
{
    NLS::Platform::WindowEvent translated{};
    // AppKit reports auto-repeat as repeated keyDown: with isARepeat set, so it maps onto the
    // engine's KeyDown. The distinction is kept explicit rather than collapsed, because a future
    // KeyRepeat event type would need exactly this flag.
    translated.type = NLS::Platform::WindowEventType::KeyDown;
    translated.scanCode = static_cast<int>(event.keyCode);
    translated.key = NLS::Platform::KeyFromCocoaKeycode(static_cast<int>(event.keyCode));
    translated.modifiers = ModifiersFromFlags(event.modifierFlags);
    [self dispatchEvent:translated];

    // Committed text: charactersIgnoringModifiers carries the glyph the key produces, and it is what
    // the engine's text-input path consumes. Control characters are filtered out -- a Ctrl+A is a
    // key chord, not a text input.
    NSString* characters = event.characters;
    if (characters != nil && characters.length > 0)
    {
        const unichar first = [characters characterAtIndex:0];
        if (first >= 0x20 && first != 0x7f)
        {
            NLS::Platform::WindowEvent character{};
            character.type = NLS::Platform::WindowEventType::Character;
            character.character = static_cast<uint32_t>(first);
            [self dispatchEvent:character];
        }
    }
}

- (void)keyUp:(NSEvent*)event
{
    NLS::Platform::WindowEvent translated{};
    translated.type = NLS::Platform::WindowEventType::KeyUp;
    translated.scanCode = static_cast<int>(event.keyCode);
    translated.key = NLS::Platform::KeyFromCocoaKeycode(static_cast<int>(event.keyCode));
    translated.modifiers = ModifiersFromFlags(event.modifierFlags);
    [self dispatchEvent:translated];
}

- (void)flagsChanged:(NSEvent*)event
{
    // Modifier keys never produce keyDown:/keyUp: on macOS; they arrive here instead, and AppKit
    // gives no direction. The direction is derived per key: a modifier that is now set is a press,
    // one that is no longer set is a release. Reading it from the aggregate flag would be wrong --
    // pressing Shift while Command is held would look like "modifiers still non-zero" and never
    // report the Shift release.
    const NSEventModifierFlags flags = event.modifierFlags;
    const int keycode = static_cast<int>(event.keyCode);

    bool down = false;
    switch (keycode)
    {
    case 0x38: down = (flags & NSEventModifierFlagShift) != 0; break;       // kVK_Shift
    case 0x3C: down = (flags & NSEventModifierFlagShift) != 0; break;       // kVK_RightShift
    case 0x3B: down = (flags & NSEventModifierFlagControl) != 0; break;     // kVK_Control
    case 0x3E: down = (flags & NSEventModifierFlagControl) != 0; break;     // kVK_RightControl
    case 0x3A: down = (flags & NSEventModifierFlagOption) != 0; break;      // kVK_Option
    case 0x3D: down = (flags & NSEventModifierFlagOption) != 0; break;      // kVK_RightOption
    case 0x37: down = (flags & NSEventModifierFlagCommand) != 0; break;     // kVK_Command
    case 0x36: down = (flags & NSEventModifierFlagCommand) != 0; break;     // kVK_RightCommand
    default: return;
    }

    NLS::Platform::WindowEvent translated{};
    translated.type = down
        ? NLS::Platform::WindowEventType::KeyDown
        : NLS::Platform::WindowEventType::KeyUp;
    translated.scanCode = keycode;
    translated.key = NLS::Platform::KeyFromCocoaKeycode(keycode);
    translated.modifiers = ModifiersFromFlags(flags);
    [self dispatchEvent:translated];
}

// --- Mouse ------------------------------------------------------------------------------------

- (void)mouseDown:(NSEvent*)event
{
    NLS::Platform::WindowEvent translated{};
    translated.type = NLS::Platform::WindowEventType::MouseDown;
    translated.button = 0u;
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    translated.x = point.x;
    translated.y = point.y;
    translated.modifiers = ModifiersFromFlags(event.modifierFlags);
    [self dispatchEvent:translated];
}

- (void)mouseUp:(NSEvent*)event
{
    NLS::Platform::WindowEvent translated{};
    translated.type = NLS::Platform::WindowEventType::MouseUp;
    translated.button = 0u;
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    translated.x = point.x;
    translated.y = point.y;
    translated.modifiers = ModifiersFromFlags(event.modifierFlags);
    [self dispatchEvent:translated];
}

- (void)rightMouseDown:(NSEvent*)event
{
    NLS::Platform::WindowEvent translated{};
    translated.type = NLS::Platform::WindowEventType::MouseDown;
    translated.button = 1u;
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    translated.x = point.x;
    translated.y = point.y;
    [self dispatchEvent:translated];
}

- (void)rightMouseUp:(NSEvent*)event
{
    NLS::Platform::WindowEvent translated{};
    translated.type = NLS::Platform::WindowEventType::MouseUp;
    translated.button = 1u;
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    translated.x = point.x;
    translated.y = point.y;
    [self dispatchEvent:translated];
}

- (void)otherMouseDown:(NSEvent*)event
{
    NLS::Platform::WindowEvent translated{};
    translated.type = NLS::Platform::WindowEventType::MouseDown;
    translated.button = 2u;
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    translated.x = point.x;
    translated.y = point.y;
    [self dispatchEvent:translated];
}

- (void)otherMouseUp:(NSEvent*)event
{
    NLS::Platform::WindowEvent translated{};
    translated.type = NLS::Platform::WindowEventType::MouseUp;
    translated.button = 2u;
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    translated.x = point.x;
    translated.y = point.y;
    [self dispatchEvent:translated];
}

- (void)mouseMoved:(NSEvent*)event
{
    NLS::Platform::WindowEvent translated{};
    translated.type = NLS::Platform::WindowEventType::PointerMove;
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    translated.x = point.x;
    translated.y = point.y;
    translated.modifiers = ModifiersFromFlags(event.modifierFlags);
    [self dispatchEvent:translated];
}

- (void)mouseDragged:(NSEvent*)event { [self mouseMoved:event]; }
- (void)rightMouseDragged:(NSEvent*)event { [self mouseMoved:event]; }
- (void)otherMouseDragged:(NSEvent*)event { [self mouseMoved:event]; }

- (void)swipeWithEvent:(NSEvent*)event
{
    NLS::Platform::WindowEvent translated{};
    translated.type = NLS::Platform::WindowEventType::Swipe;
    translated.x = event.deltaX;
    translated.y = event.deltaY;
    translated.modifiers = ModifiersFromFlags(event.modifierFlags);
    [self dispatchEvent:translated];
}

- (void)scrollWheel:(NSEvent*)event
{
    // macOS reports wheel deltas in "lines" and, for a trackpad, with both axes at once. The engine
    // wants a normalized delta, which is what scrollingDeltaY already is when hasPreciseScrollingDeltas
    // is set; otherwise it is a line count, so it is passed through (both are additive per poll).
    NLS::Platform::WindowEvent translated{};
    translated.type = NLS::Platform::WindowEventType::Wheel;
    translated.wheelX = event.scrollingDeltaX;
    translated.wheelY = event.scrollingDeltaY;
    translated.modifiers = ModifiersFromFlags(event.modifierFlags);
    [self dispatchEvent:translated];
}
@end

// ---------------------------------------------------------------------------------------------
// Backend
// ---------------------------------------------------------------------------------------------

// The window delegate turns AppKit's window-level notifications into engine events. Without it the
// close button and window-manager resizes never reach the backend: AppKit only sends them to a
// delegate, not to the content view.
@interface NullusCocoaWindowDelegate : NSObject <NSWindowDelegate>
@property (nonatomic, assign) EventBridge* bridge;
@end

@implementation NullusCocoaWindowDelegate

- (BOOL)windowShouldClose:(NSWindow*)sender
{
    (void)sender;
    EventBridge* bridge = self.bridge;
    if (bridge != nullptr)
        bridge->closeRequested = true;

    NLS::Platform::WindowEvent event{};
    event.type = NLS::Platform::WindowEventType::CloseRequested;
    if (bridge != nullptr && bridge->sink != nullptr)
        bridge->sink(bridge->context, event);

    // Returning NO keeps the window alive so the engine can shut down in order (flush the frame, save
    // the project). The engine destroys it through CocoaWindow::Destroy.
    return NO;
}

- (void)windowDidResize:(NSNotification*)notification
{
    (void)notification;
    EventBridge* bridge = self.bridge;
    if (bridge == nullptr)
        return;

    NLS::Platform::WindowEvent event{};
    event.type = NLS::Platform::WindowEventType::Resized;
    if (bridge->sink != nullptr)
        bridge->sink(bridge->context, event);
}

- (void)windowDidMove:(NSNotification*)notification
{
    (void)notification;
    EventBridge* bridge = self.bridge;
    if (bridge == nullptr)
        return;

    NLS::Platform::WindowEvent event{};
    event.type = NLS::Platform::WindowEventType::Moved;
    if (bridge->sink != nullptr)
        bridge->sink(bridge->context, event);
}

- (void)windowDidBecomeKey:(NSNotification*)notification
{
    (void)notification;
    EventBridge* bridge = self.bridge;
    if (bridge == nullptr)
        return;

    NLS::Platform::WindowEvent event{};
    event.type = NLS::Platform::WindowEventType::FocusGained;
    if (bridge->sink != nullptr)
        bridge->sink(bridge->context, event);
}

- (void)windowDidResignKey:(NSNotification*)notification
{
    (void)notification;
    EventBridge* bridge = self.bridge;
    if (bridge == nullptr)
        return;

    NLS::Platform::WindowEvent event{};
    event.type = NLS::Platform::WindowEventType::FocusLost;
    if (bridge->sink != nullptr)
        bridge->sink(bridge->context, event);
}
@end

// ---------------------------------------------------------------------------------------------
// Backend
// ---------------------------------------------------------------------------------------------

namespace NLS::Platform
{
struct CocoaWindow::Impl
{
    NSWindow* window = nil;
    NullusCocoaView* view = nil;
    NullusCocoaWindowDelegate* windowDelegate = nil;
    EventBridge bridge{};
    WindowCreateParams params{};
};

CocoaWindow::CocoaWindow()
    : m_impl(new Impl())
{
}

CocoaWindow::~CocoaWindow()
{
    Destroy();
    // Impl holds ObjC references; it is deleted here rather than left to the member pointer so the
    // deletion happens while this translation unit's ARC setting is in scope.
    delete m_impl;
    m_impl = nullptr;
}

bool CocoaWindow::Create(const WindowCreateParams& params, unsigned long* outError)
{
    if (m_impl == nullptr)
        return false;

    if (![NSThread isMainThread] || ![NSApplication sharedApplication]) {
        if (outError != nullptr)
            *outError = 1ul;
        return false;
    }

    // Nullus owns the main loop, so AppKit never enters NSApplication.run.
    static dispatch_once_t launchOnce;
    dispatch_once(&launchOnce, ^{
      if (![NSApp isRunning]) {
          [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
          [NSApp finishLaunching];
      }
    });
    m_impl->params = params;

    const CGFloat width = static_cast<CGFloat>((std::max)(1u, params.width));
    const CGFloat height = static_cast<CGFloat>((std::max)(1u, params.height));

    NSWindowStyleMask style = 0;
    if (params.decorated)
    {
        style |= NSWindowStyleMaskTitled;
        if (params.resizable)
            style |= NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable;
        style |= NSWindowStyleMaskClosable;
    }
    else
    {
        // A borderless window is also how full screen is expressed on macOS.
        style |= NSWindowStyleMaskBorderless;
        if (params.resizable)
            style |= NSWindowStyleMaskResizable;
    }

    // The content rect is CLIENT space, which is what the engine means by width/height. AppKit
    // converts that into the outer frame using the window's chrome.
    NSRect contentRect = NSMakeRect(0, 0, width, height);

    // AppKit's origin is bottom-left and a window with y=0 sits at the bottom of the screen, so a
    // requested top-left position has to be converted against the screen's height.
    if (params.x >= 0 && params.y >= 0)
    {
        NSScreen* screen = [NSScreen mainScreen];
        if (screen != nil)
        {
            NSRect screenFrame = [screen frame];
            contentRect.origin.x = static_cast<CGFloat>(params.x);
            contentRect.origin.y = screenFrame.size.height - static_cast<CGFloat>(params.y) - height;
        }
    }

    m_impl->window = [[NSWindow alloc] initWithContentRect:contentRect
                                                 styleMask:style
                                                   backing:NSBackingStoreBuffered
                                                     defer:NO];
    if (m_impl->window == nil)
    {
        if (outError != nullptr)
            *outError = 2ul;
        return false;
    }

    // Not released automatically: this object owns the window and destroys it in Destroy().
    [m_impl->window setReleasedWhenClosed:NO];

    m_impl->view = [[NullusCocoaView alloc] initWithFrame:NSMakeRect(0, 0, width, height)];
    m_impl->view.bridge = &m_impl->bridge;
    [m_impl->window setContentView:m_impl->view];
    [m_impl->window makeFirstResponder:m_impl->view];

    // Window-level events (close, resize, move, focus) only reach a delegate, not the content view.
    m_impl->windowDelegate = [[NullusCocoaWindowDelegate alloc] init];
    m_impl->windowDelegate.bridge = &m_impl->bridge;
    [m_impl->window setDelegate:m_impl->windowDelegate];

    // layer-backed with a CALayer is required for Metal: CAMetalLayer has to be attached to a view
    // whose layer exists. Only the layer is created here -- the renderer replaces the layer class
    // with CAMetalLayer and owns its drawables.
    [m_impl->window setAcceptsMouseMovedEvents:YES];
    m_impl->view.wantsLayer = YES;

    if (!params.title.empty())
        SetTitle(params.title);

    SetSizeLimits(params.minimumWidth, params.minimumHeight, params.maximumWidth, params.maximumHeight);

    if (params.minimized)
        Minimize();
    else if (params.maximized)
        Maximize();

    if (params.visible && !params.showAfterCreate)
        SetVisible(true);

    return true;
}

void CocoaWindow::Destroy()
{
    if (m_impl == nullptr)
        return;

    // ARC is not enabled for this target (the Metal backend also manages its ObjC objects by
    // hand), so each alloc'd object created in Create is balanced here.
    if (m_impl->window != nil)
    {
        [m_impl->window setDelegate:nil];
        [m_impl->window close];
        [m_impl->window release];
        m_impl->window = nil;
    }
    if (m_impl->windowDelegate != nil)
    {
        [m_impl->windowDelegate release];
        m_impl->windowDelegate = nil;
    }
    if (m_impl->view != nil)
    {
        [m_impl->view release];
        m_impl->view = nil;
    }
}

bool CocoaWindow::IsValid() const
{
    return m_impl != nullptr && m_impl->window != nil;
}

void* CocoaWindow::GetNativeHandle() const
{
    // The NSView, not the NSWindow: the renderer attaches a CAMetalLayer to a view.
    return m_impl != nullptr ? (__bridge void*)m_impl->view : nullptr;
}

WindowState CocoaWindow::QueryState() const
{
    WindowState state{};
    if (m_impl == nullptr || m_impl->window == nil)
        return state;

    NSWindow* window = m_impl->window;
    state.valid = true;
    state.visible = [window isVisible];
    state.minimized = [window isMiniaturized];
    state.maximized = IsWindowZoomed(window);
    state.focused = [window isKeyWindow];
    state.resizable = (window.styleMask & NSWindowStyleMaskResizable) != 0;
    state.decorated = (window.styleMask & NSWindowStyleMaskTitled) != 0;
    state.shouldClose = ShouldClose();

    // points -> the engine's client size. The engine treats these as the drawable size in the same
    // space the renderer uses, and Metal sizes its drawable by multiplying by the backing scale.
    const NSRect contentRect = [[window contentView] frame];
    state.clientWidth = static_cast<uint32_t>((std::max)(0.0, contentRect.size.width));
    state.clientHeight = static_cast<uint32_t>((std::max)(0.0, contentRect.size.height));

    const CGFloat scale = [window backingScaleFactor];
    state.framebufferWidth = static_cast<uint32_t>(static_cast<CGFloat>(state.clientWidth) * scale);
    state.framebufferHeight = static_cast<uint32_t>(static_cast<CGFloat>(state.clientHeight) * scale);
    state.dpiScale = static_cast<float>(scale);

    // Engine convention is a top-left origin; AppKit's frame origin is bottom-left.
    const NSRect frame = [window frame];
    NSScreen* screen = [window screen];
    if (screen != nil)
    {
        const NSRect screenFrame = [screen frame];
        state.positionX = static_cast<int32_t>(frame.origin.x);
        state.positionY = static_cast<int32_t>(screenFrame.size.height - frame.origin.y - frame.size.height);
    }

    return state;
}

bool CocoaWindow::GetClientOriginOnScreen(int32_t& outX, int32_t& outY) const
{
    if (m_impl == nullptr || m_impl->window == nil || m_impl->view == nil)
        return false;

    NSWindow* window = m_impl->window;
    const NSPoint originInWindow = [m_impl->view convertPoint:NSZeroPoint toView:nil];
    const NSPoint originOnScreen = [window convertPointToScreen:originInWindow];
    CGFloat desktopTop = 0.0;
    for (NSScreen* screen in [NSScreen screens])
        desktopTop = (std::max)(desktopTop, NSMaxY([screen frame]));
    outX = static_cast<int32_t>(std::lround(originOnScreen.x));
    outY = static_cast<int32_t>(std::lround(desktopTop - originOnScreen.y));
    return true;
}

void CocoaWindow::SetTitle(const std::string& title)
{
    if (m_impl == nullptr || m_impl->window == nil)
        return;
    // stringWithUTF8String returns an autoreleased object, which the target's pool owns -- no
    // release needed here, unlike the alloc'd objects in Create.
    NSString* value = [NSString stringWithUTF8String:title.c_str()];
    if (value != nil)
        [m_impl->window setTitle:value];
}

bool CocoaWindow::SetClipboardText(std::string_view text) const
{
    @autoreleasepool
    {
        NSString* value = [[[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding] autorelease];
        if (!value) return false;
        NSPasteboard* clipboard = [NSPasteboard generalPasteboard];
        [clipboard clearContents];
        return [clipboard setString:value forType:NSPasteboardTypeString];
    }
}

void CocoaWindow::SetSize(uint32_t width, uint32_t height)
{
    if (m_impl == nullptr || m_impl->window == nil)
        return;

    // setContentSize takes CLIENT size, which is exactly what the engine asks for.
    NSSize size = NSMakeSize(static_cast<CGFloat>(width), static_cast<CGFloat>(height));
    [m_impl->window setContentSize:size];
}

void CocoaWindow::SetPosition(int32_t x, int32_t y)
{
    if (m_impl == nullptr || m_impl->window == nil)
        return;

    const NSRect frame = [m_impl->window frame];
    NSScreen* screen = [m_impl->window screen];
    if (screen == nil)
        return;

    const NSRect screenFrame = [screen frame];
    // setFrameOrigin takes the bottom-left of the window in screen space.
    NSPoint origin = NSMakePoint(static_cast<CGFloat>(x),
        screenFrame.size.height - static_cast<CGFloat>(y) - frame.size.height);
    [m_impl->window setFrameOrigin:origin];
}

void CocoaWindow::SetSizeLimits(int16_t minimumWidth, int16_t minimumHeight,
    int16_t maximumWidth, int16_t maximumHeight)
{
    if (m_impl == nullptr || m_impl->window == nil)
        return;

    // Cocoa expresses "no limit" as zero, which is the same meaning the engine's -1 sentinel carries.
    const bool hasMinimum = minimumWidth >= 0 && minimumHeight >= 0;
    const bool hasMaximum = maximumWidth >= 0 && maximumHeight >= 0;

    NSSize minSize = hasMinimum
        ? NSMakeSize(static_cast<CGFloat>(minimumWidth), static_cast<CGFloat>(minimumHeight))
        : NSMakeSize(0, 0);
    NSSize maxSize = hasMaximum
        ? NSMakeSize(static_cast<CGFloat>(maximumWidth), static_cast<CGFloat>(maximumHeight))
        : NSMakeSize(CGFLOAT_MAX, CGFLOAT_MAX);

    [m_impl->window setContentMinSize:minSize];
    [m_impl->window setContentMaxSize:maxSize];
}

void CocoaWindow::SetVisible(bool visible)
{
    if (m_impl == nullptr || m_impl->window == nil)
        return;

    if (visible)
    {
        [m_impl->window makeKeyAndOrderFront:nil];
        [m_impl->window makeFirstResponder:m_impl->view];
    }
    else
    {
        [m_impl->window orderOut:nil];
    }
}

void CocoaWindow::Minimize()
{
    if (m_impl != nullptr && m_impl->window != nil)
        [m_impl->window miniaturize:nil];
}

void CocoaWindow::Maximize()
{
    if (m_impl != nullptr && m_impl->window != nil && !IsWindowZoomed(m_impl->window))
        [m_impl->window zoom:nil];
}

void CocoaWindow::Restore()
{
    if (m_impl == nullptr || m_impl->window == nil)
        return;
    if ([m_impl->window isMiniaturized])
        [m_impl->window deminiaturize:nil];
    else if (IsWindowZoomed(m_impl->window))
        [m_impl->window zoom:nil];
}

void CocoaWindow::Focus()
{
    if (m_impl == nullptr || m_impl->window == nil)
        return;
    if (@available(macOS 14.0, *))
        [NSApp activate];
    else
        [NSApp activateIgnoringOtherApps:YES];
    [m_impl->window makeKeyAndOrderFront:nil];
    [m_impl->window makeFirstResponder:m_impl->view];
}

void CocoaWindow::SetShouldClose(bool value)
{
    if (m_impl != nullptr)
        m_impl->bridge.closeRequested = value;
}

bool CocoaWindow::ShouldClose() const
{
    return m_impl != nullptr && m_impl->bridge.closeRequested;
}

void CocoaWindow::WarpPointer(double x, double y)
{
    if (m_impl == nullptr || m_impl->window == nil)
        return;

    // CGWarpMouseCursorPosition works in global display coordinates with a top-left origin, which
    // is why the view's client position has to be converted through the window's frame first.
    const NSRect frame = [m_impl->window frame];
    NSScreen* screen = [m_impl->window screen];
    if (screen == nil)
        return;

    const NSRect screenFrame = [screen frame];
    const CGFloat screenHeight = screenFrame.size.height;
    CGPoint point;
    point.x = frame.origin.x + static_cast<CGFloat>(x);
    // AppKit bottom-left -> CG top-left.
    point.y = screenHeight - (frame.origin.y + frame.size.height) + static_cast<CGFloat>(y);
    CGWarpMouseCursorPosition(point);
}

bool CocoaWindow::QueryPointer(double& outX, double& outY) const
{
    if (m_impl == nullptr || m_impl->window == nil || m_impl->view == nil)
        return false;

    // NSEvent.mouseLocation is in SCREEN coordinates with a bottom-left origin. Converting through
    // the window gives the view-local position, and because the view is flipped that local position
    // already has the top-left origin the engine expects.
    NSPoint screenPoint = [NSEvent mouseLocation];
    NSPoint windowPoint = [m_impl->window convertPointFromScreen:screenPoint];
    NSPoint viewPoint = [m_impl->view convertPoint:windowPoint fromView:nil];

    outX = static_cast<double>(viewPoint.x);
    outY = static_cast<double>(viewPoint.y);
    return true;
}

bool CocoaWindow::SelectEngineEventMask()
{
    return m_impl != nullptr && m_impl->window != nil;
}

bool CocoaWindow::ConsumeCloseRequested()
{
    const bool requested = ShouldClose();
    SetShouldClose(false);
    return requested;
}

void CocoaWindow::SetEventSink(EventSink sink, void* context)
{
    if (m_impl == nullptr)
        return;
    m_impl->bridge.sink = sink;
    m_impl->bridge.context = context;
}

bool CocoaWindow::PumpAndDispatch(uint32_t timeoutMilliseconds) {
    if (NSApp == nil || ![NSThread isMainThread])
        return false;
    @autoreleasepool {
        NSDate* deadline = timeoutMilliseconds == 0u ? [NSDate distantPast] : [NSDate dateWithTimeIntervalSinceNow:timeoutMilliseconds / 1000.0];
        while (NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:deadline inMode:NSDefaultRunLoopMode dequeue:YES]) {
            [NSApp sendEvent:event];
            deadline = [NSDate distantPast];
        }
        [NSApp updateWindows];
        [CATransaction flush];
    }
    return true;
}

// --- Icons ------------------------------------------------------------------------------------

void ApplyWindowIconFromRgba(void* nativeWindowHandle, const uint8_t* rgbaPixels, uint32_t width,
    uint32_t height)
{
    // macOS windows do not carry per-window icons: the Dock and window switcher show the application
    // icon from the bundle. Deliberately a no-op rather than a silent failure, so the Engine calls
    // sites stay uniform across platforms.
    (void)nativeWindowHandle;
    (void)rgbaPixels;
    (void)width;
    (void)height;
}

void ReleaseWindowIcons(void* nativeWindowHandle)
{
    (void)nativeWindowHandle;
}

// --- Monitor ----------------------------------------------------------------------------------

MonitorRect GetPrimaryMonitorBounds(bool* outUsedFallback)
{
    MonitorRect rect{};
    NSScreen* screen = [NSScreen mainScreen];
    if (screen == nil)
    {
        if (outUsedFallback != nullptr)
            *outUsedFallback = true;
        return rect;
    }

    const NSRect frame = [screen frame];
    rect.left = 0;
    rect.top = 0;
    rect.right = static_cast<int32_t>(frame.size.width);
    rect.bottom = static_cast<int32_t>(frame.size.height);

    if (outUsedFallback != nullptr)
        *outUsedFallback = false;
    return rect;
}

MonitorRect GetPrimaryMonitorWorkArea(bool* outUsedFallback)
{
    MonitorRect rect{};
    NSScreen* screen = [NSScreen mainScreen];
    if (screen == nil)
    {
        if (outUsedFallback != nullptr)
            *outUsedFallback = true;
        return rect;
    }

    // visibleFrame excludes the menu bar and the Dock, which is what a work area means elsewhere.
    const NSRect visible = [screen visibleFrame];
    const NSRect frame = [screen frame];

    rect.left = static_cast<int32_t>(visible.origin.x);
    // AppKit bottom-left -> engine top-left.
    rect.top = static_cast<int32_t>(frame.size.height - visible.origin.y - visible.size.height);
    rect.right = rect.left + static_cast<int32_t>(visible.size.width);
    rect.bottom = rect.top + static_cast<int32_t>(visible.size.height);

    if (outUsedFallback != nullptr)
        *outUsedFallback = false;
    return rect;
}

int32_t GetPrimaryMonitorRefreshRate()
{
    // Reading a display's refresh rate on macOS needs CGDisplayCopyDisplayMode, which returns 0 when
    // the value is unknown -- the same "unknown" the engine already treats 0 as.
    const CGDirectDisplayID display = CGMainDisplayID();
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(display);
    if (mode == nullptr)
        return 0;
    const int32_t refreshRate = static_cast<int32_t>(CGDisplayModeGetRefreshRate(mode));
    CGDisplayModeRelease(mode);
    return refreshRate;
}

float GetPrimaryMonitorDpiScale()
{
    NSScreen* screen = [NSScreen mainScreen];
    if (screen == nil)
        return 1.0f;
    // backingScaleFactor is exactly the points-to-pixels ratio the engine calls dpiScale.
    return static_cast<float>([screen backingScaleFactor]);
}

} // namespace NLS::Platform
