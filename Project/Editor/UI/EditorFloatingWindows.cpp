#include "UI/EditorFloatingWindows.h"
#include "UI/EditorUiScale.h"

#include "UI/EditorFloatingWindowChrome.h"
#include "UI/EditorUiOverlayPresenter.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Panels/DockArea.h"
#include "UI/Panels/DockWindow.h"
#include "UI/Panels/Panel.h"
#include "UI/Panels/PanelView.h"
#include "UI/Events/InputEventQueue.h"
#include "UI/Events/UITextInput.h"
#include "UI/Text/UIImeBridge.h"

#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Windowing/Context/Device.h"
#include "Windowing/Window.h"
#include "Windowing/Inputs/PlatformInputBackend.h"
#include "Windowing/Inputs/WindowKeyToUiKey.h"
#if defined(_WIN32)
#include <Windowing/Backends/Win32/Win32Monitor.h>
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <Windows.h>
#endif
#include "Windowing/Settings/WindowSettings.h"
#include "Input/InputSystem.h"

#include <Debug/Logger.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace NLS::Editor
{
namespace
{
    constexpr auto kPresentInterval = std::chrono::milliseconds(100);
    constexpr auto kRedockHold = std::chrono::milliseconds(250);
    constexpr auto kRedockMoveWindow = std::chrono::milliseconds(2000);

    // An unsaved dock tab is marked with a trailing '*'. The native window title and its dock tab
    // share the same label so a torn-out panel keeps the marker.
    std::string PanelTitle(const NLS::UI::Panel& panel)
    {
        return panel.HasUnsavedChanges() ? panel.GetName() + " *" : panel.GetName();
    }

    // One native window per floating group. A panel that floats alone uses its own identity, which
    // matches the host's default group key.
    std::string FloatingKey(const NLS::UI::Panel& panel)
    {
        const auto& group = panel.GetFloatingGroup();
        return group.empty() ? "float/" + panel.GetIdentity() : group;
    }
}

EditorFloatingWindows::EditorFloatingWindows(NLS::Context::Device& device, NLS::Render::Driver& driver,
    NLS::Input::InputSystem& inputSystem, NLS::Windowing::PlatformInputBackend* inputBackend)
    : m_device(device)
    , m_driver(driver)
    , m_inputSystem(inputSystem)
    , m_inputBackend(inputBackend)
{
}

EditorFloatingWindows::~EditorFloatingWindows()
{
    CloseAll();
}

bool EditorFloatingWindows::Show(NLS::UI::Panel& panel, const NLS::Maths::Vector2 screenPosition,
    const NLS::Maths::Vector2 size)
{
    if (size.x <= 0.0f || size.y <= 0.0f)
        return false;
    if (IsOpen(panel))
        return true;

    NLS::Windowing::WindowSettings settings;
    settings.title = PanelTitle(panel);
    settings.width = static_cast<uint16_t>((std::max)(64.0f, size.x));
    settings.height = static_cast<uint16_t>((std::max)(64.0f, size.y));
    settings.minimumWidth = 160;
    settings.minimumHeight = 120;
    // A floating container window has no OS title bar: the dock strip drawn by the presenter
    // is the title bar, and the chrome's empty part is the native drag handle.
    settings.decorated = false;
    settings.resizable = true;
    settings.visible = true;
    settings.focused = true;
    settings.floating = true;
    settings.clientAPI = NLS::Windowing::WindowClientAPI::NoAPI;

    auto window = std::make_unique<NLS::Windowing::Window>(m_device, settings);
    if (window->GetNativeWindowHandle() == nullptr)
    {
        NLS_LOG_WARNING("Editor floating window could not be created for panel '" + panel.GetName() + "'");
        return false;
    }
    window->SetPosition(static_cast<int16_t>(screenPosition.x), static_cast<int16_t>(screenPosition.y));
    window->SetNativeTitleBarDragRegion(static_cast<uint16_t>(kFloatingChromeHeight));

    // Use the client size rather than the requested outer size: decorations make them differ, and a
    // mismatch would make the render loop think the window resized on its very first frame.
    const auto clientSize = window->GetSize();
    if (clientSize.x <= 0.0f || clientSize.y <= 0.0f)
        return false;

    // Each native window gets its own swapchain from the shared driver, which is what lets the
    // editor present that window's UI independently of the main window.
    if (!m_driver.CreateSecondaryPlatformSwapchain(*window,
            static_cast<uint32_t>(clientSize.x), static_cast<uint32_t>(clientSize.y), false))
    {
        NLS_LOG_WARNING("Editor floating window has no swapchain; falling back for panel '" +
            panel.GetName() + "'");
        return false;
    }

    Entry entry;
    entry.identity = FloatingKey(panel);
    entry.panel = &panel;
    entry.presenter = std::make_unique<EditorUiOverlayPresenter>();
    entry.width = clientSize.x;
    entry.height = clientSize.y;
    entry.focused = window->IsFocused();
    entry.creationPosition = window->GetPosition();
    entry.window = std::move(window);
#ifdef _WIN32
    if (m_inputBackend != nullptr)
        entry.windowId = m_inputBackend->RegisterWin32Window(entry.window->GetNativeWindowHandle());
#endif
    entry.window->CloseEvent.AddListener([this, identity = entry.identity]
    {
        const auto found = std::find_if(m_windows.begin(), m_windows.end(),
            [&identity](const Entry& candidate) { return candidate.identity == identity; });
        if (found != m_windows.end())
            found->closeRequested = true;
    });
    entry.window->DroppedFilesAtEvent.AddListener(
        [this, identity = entry.identity](const std::vector<std::string>& paths,
            const NLS::Maths::Vector2& point)
        {
            HandleFileDrop(identity, paths, point);
        });
    m_windows.push_back(std::move(entry));
    UpdateChromeHitRegions(m_windows.back());
    NLS_LOG_INFO("Editor floating window opened for panel '" + panel.GetName() + "' at " +
        std::to_string(screenPosition.x) + "," + std::to_string(screenPosition.y) + " size " +
        std::to_string(settings.width) + "x" + std::to_string(settings.height));
    return true;
}

void EditorFloatingWindows::Close(const NLS::UI::Panel& panel)
{
    CloseByIdentity(FloatingKey(panel));
}

bool EditorFloatingWindows::ShowDockWindow(NLS::UI::DockWindow& dock, const std::string& title,
    const NLS::Maths::Vector2 screenPosition, const NLS::Maths::Vector2 size)
{
    const std::string identity = dock.GetIdentity();
    auto found = std::find_if(m_windows.begin(), m_windows.end(),
        [&identity](const Entry& entry) { return entry.identity == identity; });
    if (found != m_windows.end())
    {
        found->dock = &dock;
        found->dockTitle = title;
        if (found->window != nullptr && found->window->GetTitle() != title)
            found->window->SetTitle(title);
        return found->window != nullptr;
    }
    if (size.x <= 0.0f || size.y <= 0.0f)
        return false;

    NLS::Windowing::WindowSettings settings;
    settings.title = title;
    settings.minimumWidth = 160;
    settings.minimumHeight = 120;
    // A floating container window has no OS title bar: the dock strip drawn by the presenter
    // is the title bar, and the chrome's empty part is the native drag handle.
    settings.decorated = false;
    settings.resizable = true;
    settings.visible = true;
    settings.focused = true;
    settings.floating = true;
    settings.clientAPI = NLS::Windowing::WindowClientAPI::NoAPI;

    NLS::Maths::Rect placement{screenPosition.x, screenPosition.y, (std::max)(160.0f, size.x), (std::max)(120.0f, size.y)};
#if defined(_WIN32)
    const POINT center{static_cast<LONG>(placement.x + size.x * 0.5f), static_cast<LONG>(placement.y + size.y * 0.5f)};
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (::GetMonitorInfoW(::MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST), &monitor))
    {
        const auto& work = monitor.rcWork;
        placement = FitFloatingDock(placement, {static_cast<float>(work.left), static_cast<float>(work.top), static_cast<float>(work.right - work.left), static_cast<float>(work.bottom - work.top)});
    }
#endif
    settings.width = static_cast<uint16_t>(placement.width);
    settings.height = static_cast<uint16_t>(placement.height);
    auto window = std::make_unique<NLS::Windowing::Window>(m_device, settings);
    if (window->GetNativeWindowHandle() == nullptr)
        return false;
    window->SetPosition(static_cast<int16_t>(placement.x), static_cast<int16_t>(placement.y));
    window->SetNativeTitleBarDragRegion(static_cast<uint16_t>(kFloatingChromeHeight));
    const auto clientSize = window->GetSize();
    if (clientSize.x <= 0.0f || clientSize.y <= 0.0f)
        return false;
    if (!m_driver.CreateSecondaryPlatformSwapchain(*window,
            static_cast<uint32_t>(clientSize.x), static_cast<uint32_t>(clientSize.y), false))
    {
        NLS_LOG_WARNING("Editor floating dock window has no swapchain for '" + identity + "'");
        return false;
    }

    Entry entry;
    entry.identity = identity;
    entry.dock = &dock;
    entry.dockTitle = title;
    entry.presenter = std::make_unique<EditorUiOverlayPresenter>();
    entry.width = clientSize.x;
    entry.height = clientSize.y;
    entry.focused = window->IsFocused();
    entry.creationPosition = window->GetPosition();
    entry.window = std::move(window);
#ifdef _WIN32
    if (m_inputBackend != nullptr)
        entry.windowId = m_inputBackend->RegisterWin32Window(entry.window->GetNativeWindowHandle());
#endif
    entry.window->CloseEvent.AddListener([this, identity = entry.identity]
    {
        const auto found = std::find_if(m_windows.begin(), m_windows.end(),
            [&identity](const Entry& candidate) { return candidate.identity == identity; });
        if (found != m_windows.end())
            found->closeRequested = true;
    });
    entry.window->DroppedFilesAtEvent.AddListener(
        [this, identity = entry.identity](const std::vector<std::string>& paths,
            const NLS::Maths::Vector2& point)
        {
            HandleFileDrop(identity, paths, point);
        });
    m_windows.push_back(std::move(entry));
    UpdateChromeHitRegions(m_windows.back());
    NLS_LOG_INFO("Editor floating dock window opened for '" + identity + "' at " +
        std::to_string(screenPosition.x) + "," + std::to_string(screenPosition.y));
    return true;
}

NLS::UI::DockWindow* EditorFloatingWindows::FindFrontmostDock(const std::function<bool(const NLS::UI::DockWindow&)>& accepts) const
{
    const Entry* front = nullptr;
    for (const auto& entry : m_windows)
    {
        if (!entry.dock || !entry.window || entry.closeRequested || !entry.window->IsVisible())
            continue;
        if (!accepts(*entry.dock))
            continue;
#if defined(_WIN32)
        if (entry.window->IsMinimized())
            continue;
        if (front)
        {
            const auto candidate = static_cast<HWND>(entry.window->GetNativeWindowHandle());
            const auto current = static_cast<HWND>(front->window->GetNativeWindowHandle());
            // Ignore the drag proxy and other windows outside the set of candidate docks.
            HWND above = ::GetWindow(current, GW_HWNDPREV);
            while (above && above != candidate)
                above = ::GetWindow(above, GW_HWNDPREV);
            if (!above)
                continue;
        }
#else
        if (front && front->lastActivation > entry.lastActivation)
            continue;
#endif
        front = &entry;
    }
    return front ? front->dock : nullptr;
}

void EditorFloatingWindows::CloseDockWindow(const std::string& identity)
{
    CloseByIdentity(identity);
}

void EditorFloatingWindows::SetDockWindowHandlers(DockInputHandler input, DockRectHandler rect,
    DockCloseHandler close)
{
    m_dockInput = std::move(input);
    m_dockRect = std::move(rect);
    m_dockClose = std::move(close);
}

void EditorFloatingWindows::SetGlobalDragPointerHandler(GlobalDragPointerHandler handler)
{
    m_globalDragPointer = std::move(handler);
}

void EditorFloatingWindows::CloseByIdentity(const std::string& identity)
{    const auto found = std::find_if(m_windows.begin(), m_windows.end(),
        [&identity](const Entry& entry) { return entry.identity == identity; });
    if (found == m_windows.end())
        return;
    if (found->window != nullptr)
    {
        (void)m_driver.ActivateSecondaryPlatformSwapchain(nullptr);
        m_driver.DestroySecondaryPlatformSwapchain(*found->window);
#ifdef _WIN32
        if (m_inputBackend != nullptr && found->windowId)
            (void)m_inputBackend->UnregisterWindow(found->windowId);
#endif
        found->window.reset();
    }
    found->presenter.reset();
    m_windows.erase(found);
    NLS_LOG_INFO("Editor floating window closed for panel '" + identity + "'");
}

void EditorFloatingWindows::CloseAll()
{
    (void)m_driver.ActivateSecondaryPlatformSwapchain(nullptr);
    std::vector<std::string> identities;
    identities.reserve(m_windows.size());
    for (const auto& entry : m_windows)
        identities.push_back(entry.identity);
    for (const auto& identity : identities)
        CloseByIdentity(identity);
    if (m_dragProxy != nullptr)
    {
        (void)m_driver.ActivateSecondaryPlatformSwapchain(nullptr);
        if (m_dragProxy->window != nullptr)
            m_driver.DestroySecondaryPlatformSwapchain(*m_dragProxy->window);
        m_dragProxy->window.reset();
        m_dragProxy->presenter.reset();
        m_dragProxy.reset();
    }
}

bool EditorFloatingWindows::IsOpen(const NLS::UI::Panel& panel) const
{
    return FindNativeWindow(panel) != nullptr;
}

NLS::Windowing::Window* EditorFloatingWindows::FindNativeWindow(const NLS::UI::Panel& panel) const
{
    const std::string key = FloatingKey(panel);
    const auto found = std::find_if(m_windows.begin(), m_windows.end(),
        [&key](const Entry& entry) { return entry.identity == key; });
    return found == m_windows.end() ? nullptr : found->window.get();
}

void EditorFloatingWindows::ProcessCloseRequests()
{
    std::vector<std::string> toClose;
    for (auto& entry : m_windows)
    {
        if (!entry.closeRequested)
            continue;
        bool accepted = true;
        if (entry.dock != nullptr && m_dockClose)
            accepted = m_dockClose(entry.identity);
        else if (entry.panel != nullptr && m_closePanel)
            accepted = m_closePanel(*entry.panel);
        if (accepted)
            toClose.push_back(entry.identity);
        else
            entry.closeRequested = false;
    }
    for (const auto& identity : toClose)
        CloseByIdentity(identity);
}

void EditorFloatingWindows::RenderFrames(NLS::Render::Driver& driver, const uint64_t frameId)
{
    ProcessCloseRequests();
    const auto now = std::chrono::steady_clock::now();
    for (auto& entry : m_windows)
    {
        if (entry.window == nullptr || entry.presenter == nullptr ||
            (entry.panel == nullptr && entry.dock == nullptr))
            continue;
        // A dock panel does not need a present every main tick. Presenting every tick put a second
        // swapchain acquire/present on the UI thread each frame, which starved the main window and
        // made the editor look frozen.
        if (now < entry.nextPresent)
            continue;
        entry.nextPresent = now + kPresentInterval;

        const auto size = entry.window->GetSize();
        const auto framebuffer = entry.window->GetFramebufferSize();
        if (size.x <= 0.0f || size.y <= 0.0f || framebuffer.x <= 0.0f || framebuffer.y <= 0.0f)
            continue;

        // A resize replaces the window's swapchain. The old one has to go first: DXGI refuses a
        // second swapchain for an HWND that still owns one, which surfaced as E_ACCESSDENIED.
        if (std::abs(size.x - entry.width) > 0.5f || std::abs(size.y - entry.height) > 0.5f)
        {
            if (now < entry.nextSwapchainRetry)
                continue;
            (void)driver.ActivateSecondaryPlatformSwapchain(nullptr);
            driver.DestroySecondaryPlatformSwapchain(*entry.window);
            if (driver.CreateSecondaryPlatformSwapchain(*entry.window,
                    static_cast<uint32_t>(size.x), static_cast<uint32_t>(size.y), false))
            {
                entry.width = size.x;
                entry.height = size.y;
            }
            else
            {
                entry.nextSwapchainRetry = now + std::chrono::milliseconds(500);
                continue;
            }
        }
        if (!driver.ActivateSecondaryPlatformSwapchain(entry.window.get()))
            continue;
        const Maths::Vector2 logicalSize{size.x / m_clientPerPoint, size.y / m_clientPerPoint};
        if (entry.dock != nullptr)
        {
            const auto rect = entry.dock->GetRect();
            UI::UIDrawSnapshot frame;
            frame.frameId = frameId;
            // Unclipped quads (the tab strip chrome) resolve against the snapshot viewport;
            // without it they clip to an empty rect and the strip renders as a black band.
            frame.viewportWidth = static_cast<uint32_t>(logicalSize.x);
            frame.viewportHeight = static_cast<uint32_t>(logicalSize.y);
            const bool built = entry.dock->BuildFrame(frame, frameId);
            if (m_inputBackend)
                UI::UIImeBridge(*m_inputBackend, *entry.window, m_clientPerPoint).Sync(*entry.dock);
            // The dock tree builds in host-window coordinates so its drop previews and pane rects
            // stay consistent; the native swapchain starts at the window's own client origin.
            for (auto& vertex : frame.vertices)
            {
                vertex.position[0] -= rect.x;
                vertex.position[1] -= rect.y;
            }
            for (auto& clip : frame.clips)
            {
                clip.left -= rect.x;
                clip.right -= rect.x;
                clip.top -= rect.y;
                clip.bottom -= rect.y;
            }
            for (auto& run : frame.textRuns)
            {
                run.x -= rect.x;
                run.y -= rect.y;
            }
            for (auto& layer : frame.maskLayers)
            {
                layer.rect.left -= rect.x;
                layer.rect.right -= rect.x;
                layer.rect.top -= rect.y;
                layer.rect.bottom -= rect.y;
            }
            if (!built)
            {
                frame.AddQuad(0.0f, 0.0f, logicalSize.x, logicalSize.y, {0.145f, 0.15f, 0.17f, 1.0f}, UI::UIClipIndexNone, 0u, 0u);
            }
            entry.presenter->RenderSnapshot(driver, std::move(frame), logicalSize, framebuffer, frameId);
            Render::DriverUIAccess::PresentSwapchain(driver);
            (void)driver.ActivateSecondaryPlatformSwapchain(nullptr);
            entry.nextPresent = std::chrono::steady_clock::now() + kPresentInterval;
            continue;
        }
        const auto title = PanelTitle(*entry.panel);
        if (entry.window->GetTitle() != title)
            entry.window->SetTitle(title);
        entry.presenter->RenderPanelWithChrome(driver, *entry.panel, title, logicalSize, framebuffer, frameId, kFloatingChromeHeight, entry.menuOpen, entry.menuPosition, entry.menuHover, entry.maximized);
        if (m_inputBackend)
            UI::UIImeBridge(*m_inputBackend, *entry.window, m_clientPerPoint).Sync(*entry.panel, {0.0f, kFloatingChromeHeight});
        Render::DriverUIAccess::PresentSwapchain(driver);
        (void)driver.ActivateSecondaryPlatformSwapchain(nullptr);
        entry.nextPresent = std::chrono::steady_clock::now() + kPresentInterval;
    }


    if (m_dragProxy != nullptr && m_dragProxy->window != nullptr)
        RenderTabDragProxy(driver, frameId);
}

void EditorFloatingWindows::DispatchInput(const NLS::Input::InputSystem& inputSystem,
    const NLS::Windowing::Window& mainWindow)
{
    const auto through = inputSystem.GetEventPumpSequence();
    const auto now = std::chrono::steady_clock::now();
    for (auto& entry : m_windows)
    {
        if (entry.windowId == NLS::Input::WindowId{} ||
            (entry.panel == nullptr && entry.dock == nullptr))
            continue;
        const auto operations = m_inputBackend ? m_inputBackend->GetTextInput().GetOperations() : std::span<const Windowing::TextInputOperation>{};
        UI::UITextInput textInput(operations, entry.windowId, entry.lastInputSequence);
        const auto dispatch = [&](const UI::UIInputEvent& event)
        {
            if (entry.dock != nullptr)
            {
                if (m_dockInput)
                    (void)m_dockInput(*entry.dock, event);
                entry.nextPresent = now;
            }
            else if (entry.panel->DispatchAt(event))
                entry.nextPresent = now;
        };
        for (const auto& raw : inputSystem.GetEvents())
        {
            if (raw.sequence <= entry.lastInputSequence)
                continue;
            if (raw.sequence > through)
                break;
            if (!(raw.window == entry.windowId))
                continue;
            textInput.DispatchThrough(raw.sequence, entry.focused, dispatch);
            switch (raw.type)
            {
            case NLS::Input::InputEventType::FocusGained:
                entry.focused = true;
                entry.lastActivation = raw.sequence;
                continue;
            case NLS::Input::InputEventType::FocusLost:
            case NLS::Input::InputEventType::CaptureLost:
            case NLS::Input::InputEventType::DeviceReset:
            case NLS::Input::InputEventType::DeviceRemoved:
                if (raw.type == NLS::Input::InputEventType::FocusLost)
                    entry.focused = false;
                entry.primaryDown = false;
                if (entry.dock != nullptr)
                {
                    // As in the main window: focus loss resets pane input but must not kill a
                    // tab/splitter drag that still holds the button (the frame watchdog owns
                    // that decision), matching the hot-control behavior of the native host.
                    if (auto* area = entry.dock->FindPointerInteractionArea(0u))
                        if (auto* selected = area->GetSelected())
                            selected->CancelInput();
                }
                else
                    entry.panel->CancelInputAt();
                continue;
            default:
                break;
            }
            const auto* device = inputSystem.FindDevice(raw.device);
            if (device == nullptr || device->descriptor.kind == NLS::Input::DeviceKind::Gamepad)
                continue;
            if ((static_cast<uint8_t>(raw.flags) & static_cast<uint8_t>(NLS::Input::InputEventFlags::FocusReset)) != 0u)
                continue;

            const bool pointer = device->descriptor.kind == NLS::Input::DeviceKind::Mouse;
            if (!entry.focused && !pointer)
                continue;
            NLS::UI::UIInputEvent event;
            event.device = pointer ? NLS::UI::UIInputDevice::Mouse : NLS::UI::UIInputDevice::Keyboard;
            event.timestamp = raw.sequence;
            event.deviceId = raw.device.value;
            event.modifiers = raw.modifiers;
            if (pointer)
            {
                const bool positioned = (static_cast<uint8_t>(raw.flags) & static_cast<uint8_t>(NLS::Input::InputEventFlags::ScreenPosition)) != 0u;
                if (raw.type == NLS::Input::InputEventType::PointerMove || (positioned && raw.type != NLS::Input::InputEventType::Wheel))
                {
                    entry.pointer = {static_cast<float>(raw.x) / m_clientPerPoint, static_cast<float>(raw.y) / m_clientPerPoint};
                    entry.hasPointer = true;
                }
                event.position = entry.pointer;
                if (raw.control == 0 && raw.type == NLS::Input::InputEventType::ButtonDown)
                    entry.primaryDown = true;
                else if (raw.control == 0 && raw.type == NLS::Input::InputEventType::ButtonUp)
                    entry.primaryDown = false;
                if (m_globalDragPointer && entry.window != nullptr)
                {
                    const auto mainOrigin = mainWindow.GetClientOriginOnScreen();
                    const auto floatingOrigin = entry.window->GetClientOriginOnScreen();
                    m_globalDragPointer(
                        {(floatingOrigin.x - mainOrigin.x) / m_clientPerPoint + event.position.x,
                         (floatingOrigin.y - mainOrigin.y) / m_clientPerPoint + event.position.y},
                        entry.primaryDown,
                        event.modifiers,
                        false);
                }
                if (raw.type == NLS::Input::InputEventType::PointerMove)
                    event.type = NLS::UI::UIEventType::PointerMove;
                else if (raw.type == NLS::Input::InputEventType::Wheel)
                {
                    event.type = NLS::UI::UIEventType::Scroll;
                    event.wheel = -static_cast<float>(raw.y);
                }
                else if (raw.control == 0 && raw.type == NLS::Input::InputEventType::ButtonDown)
                {
                    event.type = NLS::UI::UIEventType::PointerDown;
                    event.mouseButton = 0u;
                }
                else if (raw.control == 0 && raw.type == NLS::Input::InputEventType::ButtonUp)
                {
                    event.type = NLS::UI::UIEventType::PointerUp;
                    event.mouseButton = 0u;
                }
                else if (raw.control == 1 && raw.type == NLS::Input::InputEventType::ButtonDown)
                    event.type = NLS::UI::UIEventType::ContextMenu;
                else if (raw.control == 2 && raw.type == NLS::Input::InputEventType::ButtonDown)
                {
                    event.type = NLS::UI::UIEventType::PointerDown;
                    event.mouseButton = 2u;
                }
                else if (raw.control == 2 && raw.type == NLS::Input::InputEventType::ButtonUp)
                {
                    event.type = NLS::UI::UIEventType::PointerUp;
                    event.mouseButton = 2u;
                }
                else
                    continue;
            }
            else
            {
                if (raw.type == NLS::Input::InputEventType::ButtonUp)
                    event.type = NLS::UI::UIEventType::KeyUp;
                else if (raw.type == NLS::Input::InputEventType::ButtonDown || raw.type == NLS::Input::InputEventType::ButtonRepeat)
                {
                    event.type = NLS::UI::UIEventType::KeyDown;
                    event.isRepeat = raw.type == NLS::Input::InputEventType::ButtonRepeat;
                }
                else
                    continue;
                event.keyCode = NLS::Windowing::WindowKeyToUiKey(raw.control);
                if (m_globalDragPointer && entry.window != nullptr && event.type == NLS::UI::UIEventType::KeyDown && !event.isRepeat && event.keyCode == 27)
                {
                    const auto mainOrigin = mainWindow.GetClientOriginOnScreen();
                    const auto floatingOrigin = entry.window->GetClientOriginOnScreen();
                    m_globalDragPointer(
                        {(floatingOrigin.x - mainOrigin.x) / m_clientPerPoint + entry.pointer.x,
                         (floatingOrigin.y - mainOrigin.y) / m_clientPerPoint + entry.pointer.y},
                        entry.primaryDown,
                        event.modifiers,
                        true);
                }
            }
            if (entry.dock != nullptr)
            {
                dispatch(event);
                continue;
            }
            const auto menuItemAt = [this, &entry](const NLS::Maths::Vector2 point) -> int
            {
                if (entry.window == nullptr)
                    return -1;
                const auto client = entry.window->GetSize();
                const Maths::Vector2 size{client.x / m_clientPerPoint, client.y / m_clientPerPoint};
                const float menuWidth = (std::min)(160.0f, (std::max)(1.0f, size.x - 8.0f));
                const float menuHeight = 52.0f;
                const float menuX = (std::clamp)(entry.menuPosition.x, 4.0f,
                    (std::max)(4.0f, size.x - menuWidth - 4.0f));
                const float menuY = (std::clamp)(entry.menuPosition.y,
                    kFloatingChromeHeight + 2.0f,
                    (std::max)(kFloatingChromeHeight + 2.0f, size.y - menuHeight - 2.0f));
                if (point.x < menuX || point.x > menuX + menuWidth)
                    return -1;
                const float relative = point.y - (menuY + 2.0f);
                if (relative < 0.0f || relative >= 48.0f)
                    return -1;
                return static_cast<int>(relative / 24.0f);
            };
            if (event.device == NLS::UI::UIInputDevice::Mouse)
            {
                if (entry.menuOpen)
                {
                    if (event.type == NLS::UI::UIEventType::PointerMove)
                    {
                        entry.menuHover = menuItemAt(event.position);
                        entry.nextPresent = now;
                        continue;
                    }
                    if (event.type == NLS::UI::UIEventType::PointerDown ||
                        event.type == NLS::UI::UIEventType::ContextMenu)
                    {
                        const int item = menuItemAt(event.position);
                        if (item == 0)
                            ToggleMaximize(entry);
                        else if (item == 1)
                        {
                            // The native close pass asks the panel's CanClose and removes the
                            // window only when it agrees, so the menu just queues the request.
                            entry.closeRequested = true;
                        }
                        entry.menuOpen = false;
                        entry.menuHover = -1;
                        entry.nextPresent = now;
                        continue;
                    }
                    continue;
                }
                if (HandleFloatingWindowButton(entry, event))
                    continue;
                if (event.type == NLS::UI::UIEventType::ContextMenu &&
                    event.position.y < kFloatingChromeHeight)
                {
                    entry.menuOpen = true;
                    entry.menuPosition = event.position;
                    entry.menuHover = -1;
                    entry.nextPresent = now;
                    continue;
                }
                if (event.position.y < kFloatingChromeHeight)
                {
                    if (event.type == NLS::UI::UIEventType::PointerDown)
                    {
                        const auto delta = now - entry.lastTabClick;
                        const float dx = event.position.x - entry.lastTabClickPosition.x;
                        const float dy = event.position.y - entry.lastTabClickPosition.y;
                        const bool doubleClick = entry.lastTabClick.time_since_epoch().count() != 0 &&
                            delta < std::chrono::milliseconds(400) && dx * dx + dy * dy < 64.0f;
                        if (doubleClick)
                        {
                            ToggleMaximize(entry);
                            entry.lastTabClick = {};
                        }
                        else
                        {
                            entry.lastTabClick = now;
                            entry.lastTabClickPosition = event.position;
                        }
                    }
                    entry.nextPresent = now;
                    continue;
                }
                // The panel content starts below the dock chrome, so its input space is shifted.
                event.position.y -= kFloatingChromeHeight;
            }
            dispatch(event);
        }
        textInput.DispatchThrough(through, entry.focused, dispatch);
        entry.lastInputSequence = through;
    }
}

void EditorFloatingWindows::SetRedockHandlers(RedockHandler redock, PanelCloseHandler close)
{
    m_redock = std::move(redock);
    m_closePanel = std::move(close);
}

void EditorFloatingWindows::ToggleMaximize(Entry& entry)
{
    if (entry.window == nullptr)
        return;
    if (!entry.maximized)
    {
        entry.restorePosition = entry.window->GetPosition();
        entry.restoreSize = entry.window->GetSize();
#if defined(_WIN32)
        const auto area = NLS::Platform::GetPrimaryMonitorWorkArea();
        if (area.IsValid())
        {
            entry.window->SetPosition(static_cast<int16_t>(area.left), static_cast<int16_t>(area.top));
            entry.window->SetSize(static_cast<uint16_t>(area.Width()),
                static_cast<uint16_t>(area.Height()));
            entry.maximized = true;
        }
#endif
    }
    else
    {
        entry.window->SetPosition(static_cast<int16_t>(entry.restorePosition.x),
            static_cast<int16_t>(entry.restorePosition.y));
        entry.window->SetSize(static_cast<uint16_t>(entry.restoreSize.x),
            static_cast<uint16_t>(entry.restoreSize.y));
        entry.maximized = false;
    }
    entry.nextPresent = std::chrono::steady_clock::now();
}

bool EditorFloatingWindows::HandleFloatingWindowButton(Entry& entry, const NLS::UI::UIInputEvent& event)
{
    if (event.type != NLS::UI::UIEventType::PointerDown ||
        event.position.y >= kFloatingChromeHeight || entry.window == nullptr)
        return false;
    const float width = entry.window->GetSize().x / m_clientPerPoint;
    for (int index = 0; index < 3; ++index)
    {
        const auto rect = FloatingWindowButtonRect(width,
                                                   static_cast<FloatingWindowButton>(index));
        if (event.position.x < rect.x || event.position.x >= rect.x + rect.width ||
            event.position.y < rect.y || event.position.y >= rect.y + rect.height)
            continue;
        switch (static_cast<FloatingWindowButton>(index))
        {
        case FloatingWindowButton::Minimize: entry.window->Minimize(); break;
        case FloatingWindowButton::Maximize: ToggleMaximize(entry); break;
        case FloatingWindowButton::Close: entry.closeRequested = true; break;
        }
        entry.nextPresent = std::chrono::steady_clock::now();
        return true;
    }
    return false;
}

void EditorFloatingWindows::HandleWindowControl(const std::string& identity,
    const NLS::UI::DockArea::WindowControl control)
{
    auto found = std::find_if(m_windows.begin(), m_windows.end(),
        [&identity](const Entry& entry) { return entry.identity == identity; });
    if (found == m_windows.end() || found->window == nullptr)
        return;
    switch (control)
    {
    case NLS::UI::DockArea::WindowControl::Minimize:
        found->window->Minimize();
        break;
    case NLS::UI::DockArea::WindowControl::Maximize:
        ToggleMaximize(*found);
        break;
    case NLS::UI::DockArea::WindowControl::Close:
        found->closeRequested = true;
        break;
    }
}

void EditorFloatingWindows::HandleFileDrop(const std::string& identity,
    const std::vector<std::string>& paths, const NLS::Maths::Vector2 point)
{
    if (paths.empty())
        return;
    const auto found = std::find_if(m_windows.begin(), m_windows.end(),
        [&identity](const Entry& entry) { return entry.identity == identity; });
    if (found == m_windows.end())
        return;
    if (found->dock != nullptr)
    {
        const auto dockRect = found->dock->GetRect();
        // The native drop point is relative to the window's client origin; the dock tree builds in
        // host-window coordinates, so shift the point by the dock rect's origin.
        const NLS::Maths::Vector2 dockPoint{dockRect.x + point.x / m_clientPerPoint, dockRect.y + point.y / m_clientPerPoint};
        std::vector<NLS::UI::DockArea*> areas;
        found->dock->CollectAreas(areas);
        for (auto* area : areas)
        {
            if (area == nullptr || !area->IsTabStripVisible())
                continue;
            const auto& rect = area->GetRect();
            if (dockPoint.x < rect.x || dockPoint.x >= rect.x + rect.width ||
                dockPoint.y < rect.y || dockPoint.y >= rect.y + rect.height)
                continue;
            if (area->HitTestTab(dockPoint) != static_cast<std::size_t>(-1))
            {
                (void)area->SelectAt(dockPoint);
                break;
            }
        }
    }
    if (m_fileDrop)
        m_fileDrop(paths);
}

void EditorFloatingWindows::UpdateChromeHitRegions(Entry& entry)
{
    if (entry.window == nullptr)
        return;
    std::vector<NLS::Windowing::TitleBarInteractiveRegion> regions;
    entry.window->SetNativeTitleBarDragRegion(static_cast<uint16_t>(std::round(kFloatingChromeHeight * m_clientPerPoint)));
    auto add = [this, &regions](const NLS::Maths::Rect rect)
    {
        NLS::Windowing::TitleBarInteractiveRegion region;
        // Floor/ceil so fractional layout rects still cover every pixel they are drawn over.
        region.left = static_cast<int32_t>(std::floor(rect.x * m_clientPerPoint));
        region.top = static_cast<int32_t>(std::floor(rect.y * m_clientPerPoint));
        region.right = static_cast<int32_t>(std::ceil((rect.x + rect.width) * m_clientPerPoint));
        region.bottom = static_cast<int32_t>(std::ceil((rect.y + rect.height) * m_clientPerPoint));
        regions.push_back(region);
    };

    if (entry.dock != nullptr)
    {
        const auto dockRect = entry.dock->GetRect();
        std::vector<UI::DockArea*> areas;
        entry.dock->CollectAreas(areas);
        std::vector<NLS::Maths::Rect> stripRects;
        for (auto* area : areas)
        {
            if (area != nullptr)
                area->CollectTitleBarInteractiveRects(stripRects);
        }
        for (const auto& rect : stripRects)
        {
            // The dock builds in host-window coordinates; the renderer subtracts the dock's own
            // origin, which is exactly the offset back into the native client space.
            add({ rect.x - dockRect.x, rect.y - dockRect.y, rect.width, rect.height });
        }
    }
    else if (entry.panel != nullptr)
    {
        const auto client = entry.window->GetSize();
        const Maths::Vector2 size{client.x / m_clientPerPoint, client.y / m_clientPerPoint};
        const std::string title = PanelTitle(*entry.panel);
        // Same width rule as EditorUiOverlayPresenter::RenderPanelWithChrome, so the region covers
        // the tab exactly rather than approximately. The caption buttons take the trailing space.
        const float tabWidth = (std::min)((std::max)(90.0f, 10.0f + static_cast<float>(title.size()) * 7.0f),
            (std::max)(90.0f, size.x - 8.0f - kFloatingWindowButtonsWidth));
        add({ 2.0f, 1.0f, tabWidth, kFloatingChromeHeight - 1.0f });
        for (int index = 0; index < 3; ++index)
            add(FloatingWindowButtonRect(size.x, static_cast<FloatingWindowButton>(index)));
    }

    entry.window->SetTitleBarInteractiveRegions(std::move(regions));
}

void EditorFloatingWindows::Update(NLS::Windowing::Window& mainWindow)
{
    const auto origin = mainWindow.GetClientOriginOnScreen();
    const auto mainSize = mainWindow.GetSize();
    const auto now = std::chrono::steady_clock::now();
    bool mouseDown = false;
    for (const bool down : m_inputSystem.GetDirectButtons(NLS::Input::DeviceKind::Mouse))
        mouseDown = mouseDown || down;
    std::vector<std::string> toClose;
    for (auto& entry : m_windows)
    {
        if (entry.closeRequested)
        {
            bool accepted = true;
            if (entry.dock != nullptr && m_dockClose)
                accepted = m_dockClose(entry.identity);
            else if (entry.panel != nullptr && m_closePanel)
                accepted = m_closePanel(*entry.panel);
            if (accepted)
                toClose.push_back(entry.identity);
            else
                entry.closeRequested = false;
            continue;
        }
        // Refresh the borderless title-bar hit regions before any redock/geometry logic reads the
        // window: a tab added or closed since the last frame must be clickable/draggable at once.
        UpdateChromeHitRegions(entry);
        if (entry.window == nullptr)
            continue;
        const auto position = entry.window->GetPosition();
        const auto windowSize = entry.window->GetSize();
        if (entry.dock != nullptr)
        {
            // A floating dock follows the OS window: dragging and resizing it is native, and its
            // client rect is what the host needs for drag targets and saved placement. The client
            // origin is used rather than the outer position so panel-local input and the global
            // drag share one coordinate space.
            if (m_dockRect)
            {
                const auto clientOrigin = entry.window->GetClientOriginOnScreen();
                m_dockRect(entry.identity, {(clientOrigin.x - origin.x) / m_clientPerPoint, (clientOrigin.y - origin.y) / m_clientPerPoint, windowSize.x / m_clientPerPoint, windowSize.y / m_clientPerPoint});
            }

            // Keep the pre-M6 drag-back behaviour for a single-tab floating window; the dock tab
            // drag handles multi-tab windows without adopting the whole window.
            if (entry.dock->GetPaneCount() == 1u)
            {
                const NLS::Maths::Vector2 titlePoint{ position.x + windowSize.x * 0.5f,
                    position.y + 12.0f };
                const bool insideMain = titlePoint.x >= origin.x && titlePoint.x <= origin.x + mainSize.x &&
                    titlePoint.y >= origin.y && titlePoint.y <= origin.y + mainSize.y;
                if (!insideMain)
                {
                    entry.hasStablePosition = false;
                    continue;
                }
                if (!entry.hasStablePosition ||
                    std::abs(position.x - entry.stablePosition.x) > 1.0f ||
                    std::abs(position.y - entry.stablePosition.y) > 1.0f)
                {
                    if (mouseDown && (std::abs(position.x - entry.creationPosition.x) > 2.0f ||
                        std::abs(position.y - entry.creationPosition.y) > 2.0f))
                        entry.hasUserMove = true;
                    entry.stablePosition = position;
                    entry.stableSince = now;
                    entry.lastMoveTime = now;
                    entry.hasStablePosition = true;
                    continue;
                }
                if (now - entry.stableSince >= kRedockHold && entry.hasUserMove &&
                    now - entry.lastMoveTime <= kRedockMoveWindow)
                {
                    std::vector<NLS::UI::DockArea*> areas;
                    entry.dock->CollectAreas(areas);
                    NLS::UI::Panel* panel = nullptr;
                    for (auto* area : areas)
                    {
                        if (area == nullptr || area->GetSelected() == nullptr)
                            continue;
                        if (auto* view = dynamic_cast<NLS::UI::PanelView*>(area->GetSelected()))
                            panel = &view->GetSourcePanel();
                        break;
                    }
                    if (panel != nullptr && m_redock)
                    {
                        const NLS::Maths::Vector2 localPoint{(titlePoint.x - origin.x) / m_clientPerPoint, (titlePoint.y - origin.y) / m_clientPerPoint};
                        if (m_redock(*panel, localPoint))
                        {
                            toClose.push_back(entry.identity);
                            continue;
                        }
                    }
                }
            }
            else
                entry.hasStablePosition = false;
            continue;
        }
        const NLS::Maths::Vector2 titlePoint{ position.x + windowSize.x * 0.5f, position.y + 12.0f };
        const bool insideMain = titlePoint.x >= origin.x && titlePoint.x <= origin.x + mainSize.x &&
            titlePoint.y >= origin.y && titlePoint.y <= origin.y + mainSize.y;
        if (!insideMain)
        {
            entry.hasStablePosition = false;
            continue;
        }
        if (!entry.hasStablePosition ||
            std::abs(position.x - entry.stablePosition.x) > 1.0f ||
            std::abs(position.y - entry.stablePosition.y) > 1.0f)
        {
            // Only a move performed with the mouse held down is the user dragging the window. A
            // window the OS merely clamped onto the monitor at creation is not a drag-back request.
            if (mouseDown && (std::abs(position.x - entry.creationPosition.x) > 2.0f ||
                std::abs(position.y - entry.creationPosition.y) > 2.0f))
                entry.hasUserMove = true;
            entry.stablePosition = position;
            entry.stableSince = now;
            entry.lastMoveTime = now;
            entry.hasStablePosition = true;
            continue;
        }
        if (now - entry.stableSince < kRedockHold)
            continue;
        // Only a window the user moved counts as a drag back. A window that merely overlaps the
        // editor because the OS clamped it onto the monitor must not dock by itself.
        if (!entry.hasUserMove || now - entry.lastMoveTime > kRedockMoveWindow)
            continue;
        if (m_redock && entry.panel != nullptr)
        {
            const NLS::Maths::Vector2 localPoint{(titlePoint.x - origin.x) / m_clientPerPoint, (titlePoint.y - origin.y) / m_clientPerPoint};
            if (m_redock(*entry.panel, localPoint))
                toClose.push_back(entry.identity);
        }
    }
    for (const auto& identity : toClose)
        CloseByIdentity(identity);
}

bool EditorFloatingWindows::MoveWindowForValidation(const std::string& panelIdentity,
    const NLS::Maths::Vector2 screenPosition)
{
    const auto found = std::find_if(m_windows.begin(), m_windows.end(),
        [&panelIdentity](const Entry& entry)
        {
            return entry.identity == panelIdentity ||
                (entry.panel != nullptr && entry.panel->GetIdentity() == panelIdentity);
        });
    if (found == m_windows.end() || found->window == nullptr)
        return false;
    found->window->SetPosition(static_cast<int16_t>(screenPosition.x), static_cast<int16_t>(screenPosition.y));
    // Start the hold timer again: the window is at a new position, and it may now be over the
    // workspace exactly like a user release would leave it.
    found->hasStablePosition = false;
    found->hasUserMove = true;
    found->lastMoveTime = std::chrono::steady_clock::now();
    found->nextPresent = std::chrono::steady_clock::now();
    return true;
}

void EditorFloatingWindows::CreateTabDragProxy(const NLS::Maths::Rect& screenRect)
{
    if (m_dragProxy != nullptr)
        return;
    const float width = (std::max)(1.0f, screenRect.width);
    const float height = (std::max)(1.0f, screenRect.height);
    NLS::Windowing::WindowSettings settings;
    settings.title = "Drag";
    settings.width = static_cast<uint16_t>(width);
    settings.height = static_cast<uint16_t>(height);
    settings.decorated = false;
    settings.resizable = false;
    settings.visible = true;
    settings.focused = false;
    settings.floating = true;
    // Owned tool window: the pane drag tab never appears in the taskbar or Alt+Tab either.
    settings.ownerNativeHandle = m_dragProxyOwner;
    settings.clientAPI = NLS::Windowing::WindowClientAPI::NoAPI;

    auto window = std::make_unique<NLS::Windowing::Window>(m_device, settings);
    if (window->GetNativeWindowHandle() == nullptr)
        return;
    // Place the window before creating the swapchain so it never flashes at the default position.
    window->SetPosition(static_cast<int16_t>(screenRect.x), static_cast<int16_t>(screenRect.y));
    const auto clientSize = window->GetSize();
    if (clientSize.x <= 0.0f || clientSize.y <= 0.0f)
        return;
    if (!m_driver.CreateSecondaryPlatformSwapchain(*window,
            static_cast<uint32_t>(clientSize.x), static_cast<uint32_t>(clientSize.y), false))
    {
        NLS_LOG_WARNING("Editor drag window has no swapchain; tab drag will use the in-canvas ghost");
        return;
    }
    auto proxy = std::make_unique<DragProxy>();
    proxy->width = clientSize.x;
    proxy->height = clientSize.y;
    proxy->presenter = std::make_unique<EditorUiOverlayPresenter>();
    proxy->window = std::move(window);
    m_dragProxy = std::move(proxy);
}

void EditorFloatingWindows::BeginTabDragProxy(const std::string& title,
                                              const NLS::Maths::Rect screenRect, const DragProxyForm form)
{
    CreateTabDragProxy(DockPreviewPixels(screenRect));
    if (m_dragProxy == nullptr || m_dragProxy->window == nullptr)
        return;
    m_dragProxy->title = title;
    m_dragProxy->rendered = false;
    UpdateTabDragProxy(screenRect, form);
}

void EditorFloatingWindows::UpdateTabDragProxy(const NLS::Maths::Rect screenRect,
    const DragProxyForm form)
{
    if (m_dragProxy == nullptr || m_dragProxy->window == nullptr)
        return;
    const auto pixels = DockPreviewPixels(screenRect);
    const float width = pixels.width;
    const float height = pixels.height;
    const bool sizeChanged = std::abs(width - m_dragProxy->width) > 0.5f ||
        std::abs(height - m_dragProxy->height) > 0.5f;
    const bool formChanged = form != m_dragProxy->form;
    m_dragProxy->form = form;
    m_dragProxy->window->SetPosition(static_cast<int16_t>(pixels.x), static_cast<int16_t>(pixels.y));
    if (!sizeChanged)
    {
        if (formChanged)
            m_dragProxy->rendered = false;
        return;
    }
    m_dragProxy->window->SetSize(static_cast<uint16_t>(width), static_cast<uint16_t>(height));
    // ResizeBuffers (not a second CreateSwapChainForHwnd) is what lets the drag window change from a
    // tab slot to an edge preview while the drag is running.
    if (m_driver.ResizeSecondaryPlatformSwapchain(*m_dragProxy->window,
            static_cast<uint32_t>(width), static_cast<uint32_t>(height)))
    {
        m_dragProxy->width = width;
        m_dragProxy->height = height;
        m_dragProxy->rendered = false;
    }
    else
    {
        NLS_LOG_WARNING("Editor drag window: could not resize its swapchain to " +
            std::to_string(static_cast<uint32_t>(width)) + "x" +
            std::to_string(static_cast<uint32_t>(height)));
    }
}

void EditorFloatingWindows::RenderTabDragProxy(NLS::Render::Driver& driver, const uint64_t frameId)
{
    if (m_dragProxy == nullptr || m_dragProxy->window == nullptr || m_dragProxy->presenter == nullptr)
        return;
    if (m_dragProxy->rendered || m_dragProxy->title.empty())
        return;
    const auto client = m_dragProxy->window->GetSize();
    const Maths::Vector2 size{client.x / m_clientPerPoint, client.y / m_clientPerPoint};
    const auto framebuffer = m_dragProxy->window->GetFramebufferSize();
    if (size.x <= 0.0f || size.y <= 0.0f || framebuffer.x <= 0.0f || framebuffer.y <= 0.0f)
        return;
    // A thumbnail-sized repaint would overwrite the live pane's layout and hit regions.
    NLS::UI::UIDrawSnapshot frame;
    frame.frameId = frameId;
    frame.viewportWidth = static_cast<uint32_t>(size.x);
    frame.viewportHeight = static_cast<uint32_t>(size.y);
    if (m_dragProxy->form == DragProxyForm::Tab)
    {
        // PaneDragTab's tab-only form: a single tab face with a title, nothing below it.
        frame.AddQuad(0.0f, 0.0f, size.x, size.y, { 0.19f, 0.20f, 0.23f, 1.0f },
            NLS::UI::UIClipIndexNone, 0u, 0u);
        frame.AddQuad(0.0f, size.y - 1.0f, size.x, size.y, { 0.36f, 0.62f, 0.96f, 1.0f },
            NLS::UI::UIClipIndexNone, 0u, 1u);
    }
    else
    {
        // Pane and Window forms keep a tab strip at the top with the pane body below it.
        frame.AddQuad(0.0f, 0.0f, size.x, size.y, { 0.16f, 0.165f, 0.19f, 1.0f },
            NLS::UI::UIClipIndexNone, 0u, 0u);
        const float strip = (std::min)(24.0f, size.y);
        frame.AddQuad(0.0f, 0.0f, size.x, strip, { 0.20f, 0.205f, 0.235f, 1.0f },
            NLS::UI::UIClipIndexNone, 0u, 1u);
        frame.AddQuad(0.0f, strip - 1.0f, size.x, strip, { 0.06f, 0.06f, 0.07f, 1.0f },
            NLS::UI::UIClipIndexNone, 0u, 2u);
        frame.AddQuad(0.0f, size.y - 1.0f, size.x, size.y, { 0.32f, 0.33f, 0.37f, 1.0f },
            NLS::UI::UIClipIndexNone, 0u, 3u);
    }
    NLS::UI::UIDrawTextRun run;
    run.text = m_dragProxy->title;
    run.x = 8.0f;
    run.y = 3.0f;
    run.width = (std::max)(1.0f, size.x - 16.0f);
    run.height = (std::min)(18.0f, size.y);
    run.fontSize = 12.0f;
    run.fontPixelSize = 12u;
    run.color = { 0.93f, 0.93f, 0.95f, 1.0f };
    run.clipIndex = NLS::UI::UIClipIndexNone;
    run.sortKey = 4u;
    // The title paints with the chrome that was just emitted, not at the start of the stream: zero would put it
    // behind the window background once the shaper weaves runs back into their anchor.
    run.batchAnchor = static_cast<uint32_t>(frame.batches.size());
    frame.AddTextRun(std::move(run));
    if (!driver.ActivateSecondaryPlatformSwapchain(m_dragProxy->window.get()))
        return;
    m_dragProxy->presenter->RenderSnapshot(driver, std::move(frame), size, framebuffer, frameId);
    // PresentSwapchain takes the same UI-only fallback the floating panels use.
    Render::DriverUIAccess::PresentSwapchain(driver);
    (void)driver.ActivateSecondaryPlatformSwapchain(nullptr);
    m_dragProxy->rendered = true;
}

void EditorFloatingWindows::EndTabDragProxy()
{
    if (m_dragProxy == nullptr)
        return;
    // PaneDragTab.Close(): the window lives exactly as long as the drag.
    (void)m_driver.ActivateSecondaryPlatformSwapchain(nullptr);
    if (m_dragProxy->window != nullptr)
        m_driver.DestroySecondaryPlatformSwapchain(*m_dragProxy->window);
    m_dragProxy->window.reset();
    m_dragProxy->presenter.reset();
    m_dragProxy.reset();
}
} // namespace NLS::Editor
