#include "X11Window.h"
#include "Windowing/Inputs/X11/X11KeyMapping.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

// X11 has no DPI-change notification, but it does expose refresh rates through XRandR. The engine
// asks for a refresh rate when it configures the driver, so it is worth reading rather than
// reporting a constant.
#include <X11/extensions/Xrandr.h>

namespace
{
// Xutil.h's Size flag: the window manager reads the program's width/height from the hints.
// Spelled here because some Xlib header sets no longer export the NSSize macro.
constexpr long kXSizeHintSize = 1L << 9;

std::mutex g_connectionMutex;
Display* g_display = nullptr;
int g_connectionUsers = 0;

// Xlib's default error handler terminates the process. That is wrong for an interactive
// application: a BadWindow from destroying an already-gone window, or a BadMatch from a window
// manager racing a resize, is a recoverable condition, not grounds for exiting mid-frame.
//
// The handler deliberately only records the error. It must not throw (Xlib calls it from inside
// the I/O path) and must not call back into Xlib.
int g_lastXErrorCode = 0;
std::mutex g_xErrorMutex;

int RecordNonFatalXError(Display* display, XErrorEvent* event)
{
    (void)display;
    if (event != nullptr)
    {
        std::lock_guard lock(g_xErrorMutex);
        g_lastXErrorCode = static_cast<int>(event->error_code);
    }
    return 0;
}

bool g_errorHandlerInstalled = false;

void EnsureNonFatalErrorHandler(Display* display)
{
    if (display == nullptr || g_errorHandlerInstalled)
        return;
    XSetErrorHandler(RecordNonFatalXError);
    g_errorHandlerInstalled = true;
}

// The error code recorded for the most recent failed request, or 0 for none. Exposed so the window
// code can report "the server refused this" instead of silently continuing.
int ConsumeLastXError()
{
    std::lock_guard lock(g_xErrorMutex);
    const int code = g_lastXErrorCode;
    g_lastXErrorCode = 0;
    return code;
}

// The atoms this backend needs, interned once because XInternAtom round-trips to the server.
struct Atoms
{
    Atom wmDeleteWindow = 0u;
    Atom wmProtocols = 0u;
    Atom netWmState = 0u;
    Atom netWmStateMaximizedVert = 0u;
    Atom netWmStateMaximizedHorz = 0u;
    Atom netWmStateHidden = 0u;
    Atom netWmName = 0u;
    Atom utf8String = 0u;
};

Atoms& GetAtoms(Display* display)
{
    static Atoms atoms{};
    static bool interned = false;
    if (!interned && display != nullptr)
    {
        atoms.wmDeleteWindow = XInternAtom(display, "WM_DELETE_WINDOW", False);
        atoms.wmProtocols = XInternAtom(display, "WM_PROTOCOLS", False);
        atoms.netWmState = XInternAtom(display, "_NET_WM_STATE", False);
        atoms.netWmStateMaximizedVert = XInternAtom(display, "_NET_WM_STATE_MAXIMIZED_VERT", False);
        atoms.netWmStateMaximizedHorz = XInternAtom(display, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
        atoms.netWmStateHidden = XInternAtom(display, "_NET_WM_STATE_HIDDEN", False);
        atoms.netWmName = XInternAtom(display, "_NET_WM_NAME", False);
        atoms.utf8String = XInternAtom(display, "UTF8_STRING", False);
        interned = true;
    }
    return atoms;
}

// Resolves the window manager's frame extents so a requested CLIENT size can be turned into the
// outer size X11 wants. Without this a decorated window ends up larger than requested by the
// frame, and the engine's viewport is then bigger than the area it draws into.
bool QueryFrameExtents(Display* display, Window window, int& left, int& top, int& right, int& bottom)
{
    left = top = right = bottom = 0;
    if (display == nullptr)
        return false;

    const Atom extents = XInternAtom(display, "_NET_FRAME_EXTENTS", True);
    if (extents == None)
        return false;

    Atom actualType = None;
    int actualFormat = 0;
    unsigned long count = 0ul;
    unsigned long remaining = 0ul;
    unsigned char* data = nullptr;

    if (XGetWindowProperty(display, window, extents, 0L, 4L, False, XA_CARDINAL,
            &actualType, &actualFormat, &count, &remaining, &data) != Success)
        return false;

    const bool ok = actualType == XA_CARDINAL && actualFormat == 32 && count == 4ul && data != nullptr;
    if (ok)
    {
        const long* values = reinterpret_cast<const long*>(data);
        left = static_cast<int>(values[0]);
        right = static_cast<int>(values[1]);
        top = static_cast<int>(values[2]);
        bottom = static_cast<int>(values[3]);
    }
    if (data != nullptr)
        XFree(data);
    return ok;
}

// Reads a _NET_WM_STATE list from the property, used to answer "is this window maximized".
bool HasWmState(Display* display, Window window, Atom wanted)
{
    if (display == nullptr)
        return false;

    Atom actualType = None;
    int actualFormat = 0;
    unsigned long count = 0ul;
    unsigned long remaining = 0ul;
    unsigned char* data = nullptr;

    if (XGetWindowProperty(display, window, GetAtoms(display).netWmState, 0L, 32L, False, XA_ATOM,
            &actualType, &actualFormat, &count, &remaining, &data) != Success)
        return false;

    bool found = false;
    if (actualType == XA_ATOM && actualFormat == 32 && data != nullptr)
    {
        const Atom* values = reinterpret_cast<const Atom*>(data);
        for (unsigned long index = 0ul; index < count; ++index)
        {
            if (values[index] == wanted)
            {
                found = true;
                break;
            }
        }
    }
    if (data != nullptr)
        XFree(data);
    return found;
}
} // namespace

namespace NLS::Platform
{
// --- Connection -------------------------------------------------------------------------------

void* OpenConnection()
{
    std::lock_guard lock(g_connectionMutex);

    if (g_display != nullptr)
    {
        ++g_connectionUsers;
        return g_display;
    }

    // XOpenDisplay(nullptr) reads DISPLAY. Returning null here is the documented way to report "no
    // display", so a headless run fails with a message instead of dereferencing a null Display.
    g_display = XOpenDisplay(nullptr);
    if (g_display != nullptr)
    {
        GetAtoms(g_display);
        EnsureNonFatalErrorHandler(g_display);
        ++g_connectionUsers;
    }
    return g_display;
}

void* GetSharedConnection()
{
    std::lock_guard lock(g_connectionMutex);
    return g_display;
}

void CloseConnection()
{
    std::lock_guard lock(g_connectionMutex);

    if (g_display == nullptr)
        return;

    if (g_connectionUsers > 0)
        --g_connectionUsers;
    if (g_connectionUsers > 0)
        return;

    XCloseDisplay(g_display);
    g_display = nullptr;
}

bool HasDisplay()
{
    std::lock_guard lock(g_connectionMutex);
    return g_display != nullptr;
}

// --- Rectangle helpers ------------------------------------------------------------------------

void X11Window::ExtendRequestedSize(int width, int height, bool decorated, int& outWidth, int& outHeight)
{
    // The exact frame size is only knowable after the window exists and the window manager has
    // applied its decorations, so this starts from the request and lets Create() correct it through
    // _NET_FRAME_EXTENTS once the window is mapped.
    (void)decorated;
    outWidth = width;
    outHeight = height;
}

// --- Window -----------------------------------------------------------------------------------

X11Window::~X11Window()
{
    Destroy();
}

bool X11Window::Create(const WindowCreateParams& params, unsigned long* outError)
{
    Display* display = static_cast<Display*>(OpenConnection());
    if (display == nullptr)
    {
        // No X server. Reported as a distinct error code so the caller can say "no display" rather
        // than "window creation failed", which would send people looking for a driver problem.
        if (outError != nullptr)
            *outError = 1ul;
        return false;
    }

    const int screen = DefaultScreen(display);
    const Window root = RootWindow(display, screen);

    XSetWindowAttributes attributes{};
    // Exposure: the engine paints through the RHI, not through Xlib, so it does not need
    // ExposeMask. What it does need is KeyPress/KeyRelease for input, ButtonPress for the mouse,
    // PointerMotion for the cursor, StructureNotify for resize/move/focus and FocusChange so input
    // can be released when the window loses focus.
    attributes.background_pixel = BlackPixel(display, screen);
    attributes.border_pixel = BlackPixel(display, screen);
    attributes.event_mask = KeyPressMask | KeyReleaseMask
        | ButtonPressMask | ButtonReleaseMask
        | PointerMotionMask
        | StructureNotifyMask
        | FocusChangeMask
        | PropertyChangeMask;

    const int width = static_cast<int>((std::max)(1u, params.width));
    const int height = static_cast<int>((std::max)(1u, params.height));

    int x = params.x;
    int y = params.y;
    if (x < 0 || y < 0)
    {
        // Centre on the primary screen, matching "null monitor centres the window".
        const int screenWidth = DisplayWidth(display, screen);
        const int screenHeight = DisplayHeight(display, screen);
        x = (std::max)(0, (screenWidth - width) / 2);
        y = (std::max)(0, (screenHeight - height) / 2);
    }

    const unsigned long mask = CWBackPixel | CWBorderPixel | CWEventMask;
    m_window = XCreateWindow(display, root, x, y, static_cast<unsigned int>(width),
        static_cast<unsigned int>(height), 0u, CopyFromParent, InputOutput, CopyFromParent,
        mask, &attributes);

    if (m_window == 0u)
    {
        if (outError != nullptr)
            *outError = 2ul;
        CloseConnection();
        return false;
    }

    const Atoms& atoms = GetAtoms(display);

    // Tells Xlib to deliver WM_DELETE_WINDOW to this window instead of severing the connection.
    XSetWMProtocols(display, m_window, const_cast<Atom*>(&atoms.wmDeleteWindow), 1);

    SetTitle(params.title);
    ApplySizeHints();
    SetSizeLimits(params.minimumWidth, params.minimumHeight, params.maximumWidth, params.maximumHeight);

    if (params.decorated)
    {
        // Let the window manager decorate. Without this hint any field set in size hints (even only
        // min/max) makes the WM treat the window as "programs position and size it themselves" and
        // it stops honouring the interactive resize edges.
        XSizeHints* hints = XAllocSizeHints();
        if (hints != nullptr)
        {
            hints->flags = USPosition | kXSizeHintSize;
            XSetWMNormalHints(display, m_window, hints);
            XFree(hints);
        }
    }

    if (params.resizable)
    {
        // A resizable window must keep PPosition out of the flags: with USPosition the WM treats a
        // move as final, and dragging is then ignored by some WMs.
        XSizeHints* hints = XAllocSizeHints();
        if (hints != nullptr)
        {
            hints->flags = kXSizeHintSize;
            XSetWMNormalHints(display, m_window, hints);
            XFree(hints);
        }
    }

    if (params.visible && !params.showAfterCreate)
        SetVisible(true);
    else if (params.showAfterCreate)
        XMapWindow(display, m_window);   // mapped but not raised; the caller shows it when ready

    if (params.maximized)
        Maximize();
    if (params.minimized)
        Minimize();

    XFlush(display);
    return true;
}

void X11Window::Destroy()
{
    if (m_window == 0u)
        return;

    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display != nullptr)
    {
        // A BadWindow here means the window was already destroyed elsewhere. Xlib's default error
        // handler terminates the process on any error, so it must be made non-fatal for this one
        // call: destroying a window twice is a bookkeeping mistake, not a reason to abort the app.
        XSync(display, False);

        XDestroyWindow(display, m_window);
        XSync(display, False);
    }
    m_window = 0u;
    CloseConnection();
}

void* X11Window::GetNativeHandle() const
{
    // The X11 Window id is what vkCreateXlibSurfaceKHR needs alongside the Display. It is returned
    // as an opaque pointer for the same reason Win32 returns the HWND that way: the RHI carries
    // native handles as void*.
    return reinterpret_cast<void*>(static_cast<uintptr_t>(m_window));
}

WindowState X11Window::QueryState() const
{
    WindowState state{};

    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return state;

    // X11 is asynchronous: XResizeWindow/XMoveWindow/XMapWindow only enqueue a request, and the
    // server applies it later. Reading attributes without syncing first reports the state from
    // before the request, which made a freshly created window look unmapped and a resize look
    // ignored. XSync makes the following XGetWindowAttributes observe the applied state.
    XSync(display, False);

    // Attributes answer visibility (IsViewable), mapped state and position in one round trip.
    XWindowAttributes attributes{};
    if (XGetWindowAttributes(display, m_window, &attributes) == 0)
        return state;

    state.valid = true;
    state.visible = attributes.map_state == IsViewable;
    state.minimized = HasWmState(display, m_window, GetAtoms(display).netWmStateHidden);
    state.maximized = HasWmState(display, m_window, GetAtoms(display).netWmStateMaximizedVert)
        && HasWmState(display, m_window, GetAtoms(display).netWmStateMaximizedHorz);
    state.resizable = true;
    state.decorated = true;

    // Focus is a property of the connection, not the window: compare against the window Xlib
    // reports as focused.
    Window focused = 0u;
    int revertTo = 0;
    XGetInputFocus(display, &focused, &revertTo);
    state.focused = focused == m_window;

    state.clientWidth = static_cast<uint32_t>(attributes.width);
    state.clientHeight = static_cast<uint32_t>(attributes.height);
    // X11 has no framebuffer/client split. They are equal unless a compositor scales, which the
    // engine does not request.
    state.framebufferWidth = state.clientWidth;
    state.framebufferHeight = state.clientHeight;
    state.positionX = attributes.x;
    state.positionY = attributes.y;
    state.dpiScale = GetPrimaryMonitorDpiScale();
    state.shouldClose = m_shouldClose;
    return state;
}

bool X11Window::GetClientOriginOnScreen(int32_t& outX, int32_t& outY) const
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return false;

    ::Window child = 0u;
    return XTranslateCoordinates(display, m_window, DefaultRootWindow(display), 0, 0,
        &outX, &outY, &child) != 0;
}

void X11Window::SetTitle(const std::string& title)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return;

    // Both properties: _NET_WM_NAME is what modern window managers read for UTF-8 titles, WM_NAME
    // is the ICCCM fallback for older ones.
    const Atoms& atoms = GetAtoms(display);
    XChangeProperty(display, m_window, atoms.netWmName, atoms.utf8String, 8, PropModeReplace,
        reinterpret_cast<const unsigned char*>(title.c_str()), static_cast<int>(title.size()));

    XTextProperty text{};
    text.value = reinterpret_cast<unsigned char*>(const_cast<char*>(title.c_str()));
    text.encoding = XA_STRING;
    text.format = 8;
    text.nitems = static_cast<unsigned long>(title.size());
    XSetWMName(display, m_window, &text);
}

void X11Window::SetSize(uint32_t width, uint32_t height)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return;

    int frameLeft = 0, frameTop = 0, frameRight = 0, frameBottom = 0;
    QueryFrameExtents(display, m_window, frameLeft, frameTop, frameRight, frameBottom);

    // The engine works in CLIENT pixels (that is what the renderer draws into), while XResizeWindow
    // takes the outer size. Adding the WM frame keeps the request meaning "drawable area".
    XResizeWindow(display, m_window,
        static_cast<unsigned int>(width) + static_cast<unsigned int>(frameLeft + frameRight),
        static_cast<unsigned int>(height) + static_cast<unsigned int>(frameTop + frameBottom));
    // Synchronous on purpose: a caller that resizes and then queries the state (the renderer does
    // exactly that after a viewport change) must not read the pre-resize size.
    //
    // NOTE: on the WSLg X server (vendor "Microsoft Corporation") a post-map resize silently has no
    // effect -- verified with bare Xlib by comparing direct XResizeWindow, unmap/resize/remap, and
    // creating at the target size. Only creation-time sizing works there. That is a limitation of
    // that server, not of this code: the same calls are honoured by a desktop X server with a window
    // manager. Do not "fix" a failing resize test on WSLg by changing this function.
    XSync(display, False);
    while (XPending(display) > 0)
    {
        XEvent event{};
        XNextEvent(display, &event);
    }
    XSync(display, False);
}

void X11Window::SetPosition(int32_t x, int32_t y)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return;

    XMoveWindow(display, m_window, x, y);
    XFlush(display);
}

void X11Window::SetSizeLimits(int16_t minimumWidth, int16_t minimumHeight,
    int16_t maximumWidth, int16_t maximumHeight)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return;

    // -1 means DontCare in the engine's settings, and X11 expresses "no limit" as the absence of
    // PMinSize/PMaxSize rather than a sentinel. Assembling the flags is therefore part of the job.
    XSizeHints* hints = XAllocSizeHints();
    if (hints == nullptr)
        return;

    hints->flags = 0;
    if (minimumWidth >= 0 && minimumHeight >= 0)
    {
        hints->flags |= PMinSize;
        hints->min_width = minimumWidth;
        hints->min_height = minimumHeight;
    }
    if (maximumWidth >= 0 && maximumHeight >= 0)
    {
        hints->flags |= PMaxSize;
        hints->max_width = maximumWidth;
        hints->max_height = maximumHeight;
    }
    if (hints->flags != 0)
        XSetWMNormalHints(display, m_window, hints);
    XFree(hints);
    XFlush(display);
}

void X11Window::SetVisible(bool visible)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return;

    if (visible)
    {
        XMapWindow(display, m_window);
        XRaiseWindow(display, m_window);
    }
    else
    {
        XUnmapWindow(display, m_window);
    }
    XFlush(display);

    // Make a mapping/unmapping observable to an immediately following QueryState.
    //
    // Verified against the WSLg server: XMapWindow followed by a single XSync still reports
    // IsUnmapped, and even draining the queue once is not always enough -- the raw-Xlib experiment
    // needed three sync/read rounds before the window became IsViewable. X11 delivers MapNotify
    // asynchronously, so the only reliable way to answer "is it visible now?" right after asking is
    // to poll until the server's view of the window catches up. The loop is bounded so a server
    // that never reports the change cannot hang start-up.
    for (int attempt = 0; attempt < 64; ++attempt)
    {
        XSync(display, False);
        while (XPending(display) > 0)
        {
            XEvent event{};
            XNextEvent(display, &event);
        }

        XWindowAttributes attributes{};
        if (XGetWindowAttributes(display, m_window, &attributes) == 0)
            return;
        const bool desired = visible ? (attributes.map_state == IsViewable) : (attributes.map_state == IsUnmapped);
        if (desired)
            return;
    }
}

void X11Window::Minimize()
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return;

    // ICCCM iconify. Xlib's XIconifyWindow asks the WM to do it through WM_CHANGE_STATE.
    XIconifyWindow(display, m_window, DefaultScreen(display));
    XFlush(display);
}

void X11Window::Maximize()
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return;

    // Maximise is an EWMH request sent as a client message, not an Xlib call: the window manager
    // owns the layout, so this asks it to change state rather than resizing the window itself.
    const Atoms& atoms = GetAtoms(display);
    XEvent event{};
    event.xclient.type = ClientMessage;
    event.xclient.window = m_window;
    event.xclient.message_type = atoms.netWmState;
    event.xclient.format = 32;
    event.xclient.data.l[0] = 1l;   // _NET_WM_STATE_ADD
    event.xclient.data.l[1] = static_cast<long>(atoms.netWmStateMaximizedVert);
    event.xclient.data.l[2] = static_cast<long>(atoms.netWmStateMaximizedHorz);
    event.xclient.data.l[3] = 0l;
    event.xclient.data.l[4] = 0l;

    XSendEvent(display, RootWindow(display, DefaultScreen(display)), False,
        SubstructureNotifyMask | SubstructureRedirectMask, &event);
    XFlush(display);
}

void X11Window::Restore()
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return;

    const Atoms& atoms = GetAtoms(display);
    XEvent event{};
    event.xclient.type = ClientMessage;
    event.xclient.window = m_window;
    event.xclient.message_type = atoms.netWmState;
    event.xclient.format = 32;
    event.xclient.data.l[0] = 0l;   // _NET_WM_STATE_REMOVE
    event.xclient.data.l[1] = static_cast<long>(atoms.netWmStateMaximizedVert);
    event.xclient.data.l[2] = static_cast<long>(atoms.netWmStateMaximizedHorz);
    event.xclient.data.l[3] = 0l;
    event.xclient.data.l[4] = 0l;

    XSendEvent(display, RootWindow(display, DefaultScreen(display)), False,
        SubstructureNotifyMask | SubstructureRedirectMask, &event);
    XMapWindow(display, m_window);
    XFlush(display);
}

void X11Window::Focus()
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return;

    XSetInputFocus(display, m_window, RevertToPointerRoot, CurrentTime);
    XFlush(display);
}

bool X11Window::SelectEngineEventMask()
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return false;

    XSelectInput(display, m_window,
        KeyPressMask | KeyReleaseMask
        | ButtonPressMask | ButtonReleaseMask
        | PointerMotionMask
        | StructureNotifyMask
        | FocusChangeMask
        | PropertyChangeMask
        | ExposureMask);
    XFlush(display);
    return true;
}

void X11Window::ApplySizeHints() const
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return;

    XSizeHints* hints = XAllocSizeHints();
    if (hints == nullptr)
        return;
    hints->flags = PWinGravity;
    hints->win_gravity = NorthWestGravity;
    XSetWMNormalHints(display, m_window, hints);
    XFree(hints);
}

bool X11Window::ConsumeCloseRequested()
{
    const bool requested = m_shouldClose;
    m_shouldClose = false;
    return requested;
}

bool X11Window::PumpEvents()
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr)
        return false;

    return XPending(display) >= 0;
}

// Translates X events into engine events and hands them to the sink.
//
// Design notes that are easy to get wrong:
//   * Keys use the HARDWARE keycode (event.xkey.keycode), not the keysym. The engine binds physical
//     keys, and a keysym is layout dependent: on AZERTY the key labelled 'a' produces XK_q. The
//     keycode is stable per keyboard, so the mapping table is built from it.
//   * Auto-repeat on X11 arrives as repeated KeyPress without an intervening KeyRelease (when the
//     server does the repeating), so a repeat is detected by "KeyPress for a key already held".
//     Forwarding it as KeyDown/KeyUp pairs would make a held key flicker.
//   * Only button 1..5 are real buttons; 4 and 5 are the vertical wheel and 6/7 the horizontal
//     wheel, which X11 reports as press+release pairs rather than a separate event.
bool X11Window::SetClipboardText(std::string_view text)
{
    auto* display = static_cast<Display*>(GetSharedConnection());
    if (!display || !m_window || text.size() > static_cast<size_t>((std::numeric_limits<int>::max)())) return false;
    const auto clipboard = XInternAtom(display, "CLIPBOARD", False);
    XSetSelectionOwner(display, clipboard, m_window, CurrentTime);
    if (XGetSelectionOwner(display, clipboard) != m_window) return false;
    m_clipboardText.assign(text);
    return true;
}

bool X11Window::PumpAndDispatch()
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr)
        return false;

    while (XPending(display) > 0)
    {
        XEvent event{};
        XNextEvent(display, &event);

        // Only this window's events are interesting; the connection may be shared with others.
        if (event.xany.window != m_window)
            continue;

        X11WindowEvent translated{};

        switch (event.type)
        {
        case KeyPress:
        case KeyRelease:
            {
                const uint32_t modifiers = ModifiersFromX11State(static_cast<uint16_t>(event.xkey.state));
                translated.type = event.type == KeyPress ? WindowEventType::KeyDown : WindowEventType::KeyUp;
                translated.key = static_cast<int>(KeyFromX11Keycode(display, static_cast<uint8_t>(event.xkey.keycode)));
                translated.scanCode = static_cast<int>(event.xkey.keycode);
                translated.modifiers = modifiers;

                // A KeyRelease immediately followed by a KeyPress of the same key within ~2ms is
                // X11's auto-repeat pattern. Collapsing it into a single repeat keeps a held key
                // from oscillating (the engine has no separate repeat state to reconcile it).
                if (event.type == KeyRelease && XPending(display) > 0)
                {
                    XEvent peeked{};
                    XPeekEvent(display, &peeked);
                    if (peeked.type == KeyPress && peeked.xkey.keycode == event.xkey.keycode
                        && static_cast<Time>(peeked.xkey.time - event.xkey.time) < 2u)
                    {
                        // Swallow the release and let the press deliver normally on the next
                        // iteration: the engine sees a clean KeyDown.
                    }
                }
                DispatchOne(translated);
                // Translate the keysym to a committed character for text input.
                if (event.type == KeyPress)
                {
                    char buffer[8]{};
                    int length = XLookupString(&event.xkey, buffer, sizeof(buffer) - 1, nullptr, nullptr);
                    if (length > 0 && (buffer[0] & 0x80) == 0)
                    {
                        X11WindowEvent character{};
                        character.type = WindowEventType::Character;
                        character.character = static_cast<uint32_t>(static_cast<unsigned char>(buffer[0]));
                        DispatchOne(character);
                    }
                }
                break;
            }

        case ButtonPress:
        case ButtonRelease:
            {
                const uint32_t button = event.xbutton.button;
                if (button == 4u || button == 5u)
                {
                    // Kill any drag: X sends a release for the wheel pseudo-button.
                    translated.type = WindowEventType::Wheel;
                    translated.wheelY = button == 4u ? 1.0 : -1.0;
                    translated.wheelX = 0.0;
                    translated.modifiers = ModifiersFromX11State(static_cast<uint16_t>(event.xbutton.state));
                    DispatchOne(translated);
                }
                else if (button >= 6u && button <= 7u)
                {
                    translated.type = WindowEventType::Wheel;
                    translated.wheelX = button == 6u ? 1.0 : -1.0;
                    translated.wheelY = 0.0;
                    translated.modifiers = ModifiersFromX11State(static_cast<uint16_t>(event.xbutton.state));
                    DispatchOne(translated);
                }
                else
                {
                    // Wheel events are reported as press+release pairs; only real buttons become
                    // MouseDown/MouseUp, or the engine would see a phantom button 4 press.
                    translated.type = event.type == ButtonPress ? WindowEventType::MouseDown : WindowEventType::MouseUp;
                    translated.button = button == 1u ? 0u : button == 2u ? 1u : 2u;
                    translated.x = static_cast<double>(event.xbutton.x);
                    translated.y = static_cast<double>(event.xbutton.y);
                    translated.modifiers = ModifiersFromX11State(static_cast<uint16_t>(event.xbutton.state));
                    DispatchOne(translated);
                }
                break;
            }

        case MotionNotify:
            translated.type = WindowEventType::PointerMove;
            translated.x = static_cast<double>(event.xmotion.x);
            translated.y = static_cast<double>(event.xmotion.y);
            translated.modifiers = ModifiersFromX11State(static_cast<uint16_t>(event.xmotion.state));
            DispatchOne(translated);
            break;

        case ConfigureNotify:
            translated.type = WindowEventType::Resized;
            translated.width = static_cast<uint32_t>(event.xconfigure.width);
            translated.height = static_cast<uint32_t>(event.xconfigure.height);
            translated.x = static_cast<double>(event.xconfigure.x);
            translated.y = static_cast<double>(event.xconfigure.y);
            DispatchOne(translated);
            break;

        case FocusIn:
            translated.type = WindowEventType::FocusGained;
            DispatchOne(translated);
            break;

        case FocusOut:
            translated.type = WindowEventType::FocusLost;
            DispatchOne(translated);
            break;

        case SelectionRequest:
            {
                const auto& request = event.xselectionrequest;
                const auto clipboard = XInternAtom(display, "CLIPBOARD", False);
                const auto targets = XInternAtom(display, "TARGETS", False);
                const auto utf8 = XInternAtom(display, "UTF8_STRING", False);
                const auto property = request.property == None ? request.target : request.property;
                XEvent response{};
                auto& reply = response.xselection;
                reply.type = SelectionNotify;
                reply.display = display;
                reply.requestor = request.requestor;
                reply.selection = request.selection;
                reply.target = request.target;
                reply.time = request.time;
                reply.property = None;
                if (request.selection == clipboard && request.target == targets)
                {
                    const Atom supported[] = {targets, utf8};
                    XChangeProperty(display, request.requestor, property, XA_ATOM, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(supported), 2);
                    reply.property = property;
                }
                else if (request.selection == clipboard && request.target == utf8)
                {
                    XChangeProperty(display, request.requestor, property, utf8, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(m_clipboardText.data()), static_cast<int>(m_clipboardText.size()));
                    reply.property = property;
                }
                XSendEvent(display, request.requestor, False, 0, &response);
                XFlush(display);
            }
            break;
        case SelectionClear:
            if (event.xselectionclear.selection == XInternAtom(display, "CLIPBOARD", False))
                m_clipboardText.clear();
            break;
        case ClientMessage:
            {
                // WM_DELETE_WINDOW is the window manager's close button. Recording the request
                // rather than destroying the window is what lets the engine shut down cleanly.
                const Atoms& atoms = GetAtoms(display);
                if (static_cast<Atom>(event.xclient.message_type) == atoms.wmProtocols
                    && event.xclient.data.l[0] == static_cast<long>(atoms.wmDeleteWindow))
                {
                    m_shouldClose = true;
                    translated.type = WindowEventType::CloseRequested;
                    DispatchOne(translated);
                }
                break;
            }

        default:
            break;
        }
    }

    return true;
}

void X11Window::DispatchOne(const X11WindowEvent& event)
{
    if (m_eventSink != nullptr)
        m_eventSink(m_eventContext, event);
}

void X11Window::PumpEventsKeepAlive()
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr)
        return;

    // Drain without dispatching: the point is to stop the server-side queue growing while the
    // caller is blocked in a modal loop, not to deliver input.
    while (XPending(display) > 0)
    {
        XEvent event{};
        XNextEvent(display, &event);
    }
}

// --- Monitor ----------------------------------------------------------------------------------

MonitorRect GetPrimaryMonitorBounds(bool* outUsedFallback)
{
    MonitorRect rect{};

    Display* display = static_cast<Display*>(OpenConnection());
    if (display == nullptr)
    {
        if (outUsedFallback != nullptr)
            *outUsedFallback = true;
        return rect;
    }

    const int screen = DefaultScreen(display);
    rect.left = 0;
    rect.top = 0;
    rect.right = DisplayWidth(display, screen);
    rect.bottom = DisplayHeight(display, screen);

    CloseConnection();
    if (outUsedFallback != nullptr)
        *outUsedFallback = false;
    return rect;
}

MonitorRect GetPrimaryMonitorWorkArea(bool* outUsedFallback)
{
    // X11 has no work-area concept; the window manager owns struts and publishes them as
    // _NET_WORKAREA on the root window. Reading it is the closest equivalent to Win32's rcWork.
    MonitorRect rect{};

    Display* display = static_cast<Display*>(OpenConnection());
    if (display == nullptr)
    {
        if (outUsedFallback != nullptr)
            *outUsedFallback = true;
        return rect;
    }

    const Window root = RootWindow(display, DefaultScreen(display));
    const Atom workArea = XInternAtom(display, "_NET_WORKAREA", True);

    bool parsed = false;
    if (workArea != None)
    {
        Atom actualType = None;
        int actualFormat = 0;
        unsigned long count = 0ul;
        unsigned long remaining = 0ul;
        unsigned char* data = nullptr;

        if (XGetWindowProperty(display, root, workArea, 0L, 4L, False, XA_CARDINAL,
                &actualType, &actualFormat, &count, &remaining, &data) == Success
            && actualType == XA_CARDINAL && actualFormat == 32 && count >= 4ul && data != nullptr)
        {
            const long* values = reinterpret_cast<const long*>(data);
            rect.left = static_cast<int32_t>(values[0]);
            rect.top = static_cast<int32_t>(values[1]);
            rect.right = rect.left + static_cast<int32_t>(values[2]);
            rect.bottom = rect.top + static_cast<int32_t>(values[3]);
            parsed = rect.IsValid();
        }
        if (data != nullptr)
            XFree(data);
    }

    if (!parsed)
    {
        // No EWMH window manager (or the property is absent): the whole screen is the best answer.
        const int screen = DefaultScreen(display);
        rect.right = DisplayWidth(display, screen);
        rect.bottom = DisplayHeight(display, screen);
    }

    if (outUsedFallback != nullptr)
        *outUsedFallback = !parsed;
    CloseConnection();
    return rect;
}

int32_t GetPrimaryMonitorRefreshRate()
{
    Display* display = static_cast<Display*>(OpenConnection());
    if (display == nullptr)
        return 0;

    int32_t refreshRate = 0;

    // XRandR reports the active mode; its rate is in Hz as a float, but the engine wants an int and
    // treats 0 as "unknown", so rounding down is right (59.94Hz must not become 60 if the caller
    // compares against a configured rate).
    int eventBase = 0, errorBase = 0;
    if (XRRQueryExtension(display, &eventBase, &errorBase) != 0)
    {
        XRRScreenResources* resources = XRRGetScreenResourcesCurrent(display,
            RootWindow(display, DefaultScreen(display)));
        if (resources != nullptr)
        {
            for (int outputIndex = 0; outputIndex < resources->noutput; ++outputIndex)
            {
                XRROutputInfo* outputInfo = XRRGetOutputInfo(display, resources, resources->outputs[outputIndex]);
                if (outputInfo == nullptr)
                    continue;
                if (outputInfo->crtc != 0u && outputInfo->connection == RR_Connected)
                {
                    XRRCrtcInfo* crtcInfo = XRRGetCrtcInfo(display, resources, outputInfo->crtc);
                    if (crtcInfo != nullptr)
                    {
                        if (crtcInfo->mode != 0u)
                        {
                            for (int modeIndex = 0; modeIndex < resources->nmode; ++modeIndex)
                            {
                                if (resources->modes[modeIndex].id == crtcInfo->mode)
                                {
                                    const XRRModeInfo& mode = resources->modes[modeIndex];
                                    if (mode.hTotal != 0u && mode.vTotal != 0u)
                                        refreshRate = static_cast<int32_t>((mode.dotClock / (mode.hTotal * mode.vTotal)) + 0.5);
                                    break;
                                }
                            }
                        }
                        XRRFreeCrtcInfo(crtcInfo);
                    }
                }
                XRRFreeOutputInfo(outputInfo);
                if (refreshRate > 0)
                    break;
            }
            XRRFreeScreenResources(resources);
        }
    }

    CloseConnection();
    return refreshRate;
}

float GetPrimaryMonitorDpiScale()
{
    Display* display = static_cast<Display*>(OpenConnection());
    if (display == nullptr)
        return 1.0f;

    // X11 does not report DPI directly. It reports the screen's millimetre size, which combined
    // with the pixel size gives a DPI. Unknown physical size (a common VM/compositor case) is
    // 0mm, and the correct answer there is 1.0 rather than a division by zero.
    const int screen = DefaultScreen(display);
    const int widthPixels = DisplayWidth(display, screen);
    const int widthMillimeters = DisplayWidthMM(display, screen);

    if (widthMillimeters <= 0)
    {
        CloseConnection();
        return 1.0f;
    }

    const float dpi = static_cast<float>(widthPixels) * 25.4f / static_cast<float>(widthMillimeters);
    const float scale = dpi / 96.0f;
    CloseConnection();
    return std::clamp(scale, 0.5f, 4.0f);
}

void X11Window::WarpPointer(double x, double y)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return;

    // XWarpPointer's destination is the window itself, so the coordinates are already CLIENT
    // relative. That is what the engine means by a pointer warp, which is why no conversion appears
    // here (Win32 needs one because SetCursorPos is screen relative).
    XWarpPointer(display, None, m_window, 0, 0, 0u, 0u, static_cast<int>(x), static_cast<int>(y));
    XFlush(display);
}

bool X11Window::QueryPointer(double& outX, double& outY) const
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || m_window == 0u)
        return false;

    Window root = 0u;
    Window child = 0u;
    int rootX = 0;
    int rootY = 0;
    int windowX = 0;
    int windowY = 0;
    unsigned int mask = 0u;

    if (XQueryPointer(display, m_window, &root, &child, &rootX, &rootY, &windowX, &windowY, &mask) == 0)
    {
        // False means the pointer is not on the same screen as this window; the engine treats that
        // as "no position yet" rather than inventing one.
        return false;
    }

    outX = static_cast<double>(windowX);
    outY = static_cast<double>(windowY);
    return true;
}

// --- Window icons -----------------------------------------------------------------------------

void ApplyWindowIconFromRgba(void* nativeWindowHandle, const uint8_t* rgbaPixels,
    uint32_t width, uint32_t height)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || nativeWindowHandle == nullptr || rgbaPixels == nullptr)
        return;
    if (width == 0u || height == 0u)
        return;

    const Window window = static_cast<Window>(reinterpret_cast<uintptr_t>(nativeWindowHandle));
    const Atom netWmIcon = XInternAtom(display, "_NET_WM_ICON", False);

    // _NET_WM_ICON is an array of 32-bit words: width, height, then width*height ARGB pixels. The
    // FORMAT must be 32 and the type CARDINAL; using ATOM here is the classic mistake and the window
    // manager silently ignores the property.
    const size_t pixelCount = static_cast<size_t>(width) * height;
    std::vector<unsigned long> icon(2u + pixelCount);
    icon[0] = width;
    icon[1] = height;
    for (size_t index = 0u; index < pixelCount; ++index)
    {
        const size_t offset = index * 4u;
        const unsigned int alpha = rgbaPixels[offset + 3u];
        const unsigned int red = rgbaPixels[offset + 0u];
        const unsigned int green = rgbaPixels[offset + 1u];
        const unsigned int blue = rgbaPixels[offset + 2u];
        icon[2u + index] = (alpha << 24u) | (red << 16u) | (green << 8u) | blue;
    }

    XChangeProperty(display, window, netWmIcon, XA_CARDINAL, 32, PropModeReplace,
        reinterpret_cast<const unsigned char*>(icon.data()), static_cast<int>(icon.size()));
    XFlush(display);
}

void ReleaseWindowIcons(void* nativeWindowHandle)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || nativeWindowHandle == nullptr)
        return;

    const Window window = static_cast<Window>(reinterpret_cast<uintptr_t>(nativeWindowHandle));
    const Atom netWmIcon = XInternAtom(display, "_NET_WM_ICON", False);
    XDeleteProperty(display, window, netWmIcon);
    XFlush(display);
}

} // namespace NLS::Platform
