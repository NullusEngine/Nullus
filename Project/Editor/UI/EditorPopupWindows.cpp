#include "UI/EditorPopupWindows.h"
#include "Panels/MenuBar.h"
#include "UI/EditorUiScale.h"

#include "UI/EditorUiOverlayPresenter.h"
#include "UI/Events/InputEventQueue.h"
#include "UI/Layout/UICommon.h"
#include "UI/Panels/Panel.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Text/UIImeBridge.h"

#include "Input/InputSystem.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Windowing/Inputs/PlatformInputBackend.h"
#include "Windowing/Inputs/TextInputService.h"
#include "Windowing/Settings/WindowSettings.h"
#include "Windowing/Window.h"

#include <Debug/Logger.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <utility>

namespace NLS::Editor
{
namespace
{
uint32_t PhysicalExtent(const float logical, const float dpiScale)
{
    const float scale = dpiScale > 0.0f ? dpiScale : 1.0f;
    return static_cast<uint32_t>((std::clamp)(std::round((std::max)(1.0f, logical) * scale), 1.0f, 65535.0f));
}

#ifdef _WIN32
bool ApplyMenuRegion(HWND window, const std::vector<std::array<int, 4>>& rects)
{
    if (rects.empty())
        return SetWindowRgn(window, nullptr, TRUE) != 0;

    HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (region == nullptr)
        return false;
    for (const auto& rect : rects)
    {
        HRGN part = CreateRectRgn(rect[0], rect[1], rect[2], rect[3]);
        const bool combined = part != nullptr && CombineRgn(region, region, part, RGN_OR) != ERROR;
        if (part != nullptr)
            DeleteObject(part);
        if (!combined)
        {
            DeleteObject(region);
            return false;
        }
    }
    // On success Windows takes ownership of the region.
    if (SetWindowRgn(window, region, TRUE) != 0)
        return true;
    DeleteObject(region);
    return false;
}
#endif
} // namespace

EditorPopupWindows::EditorPopupWindows(NLS::Context::Device& device, NLS::Render::Driver& driver,
    NLS::Input::InputSystem& inputSystem, NLS::Windowing::PlatformInputBackend* inputBackend,
    NLS::Windowing::Window& mainWindow)
    : m_device(device)
    , m_driver(driver)
    , m_inputSystem(inputSystem)
    , m_inputBackend(inputBackend)
    , m_mainWindow(mainWindow)
{
}

EditorPopupWindows::~EditorPopupWindows()
{
    HideAll();
}

EditorPopupWindows::Entry* EditorPopupWindows::Find(const NLS::UI::Panel& panel)
{
    for (const auto& entry : m_entries)
        if (entry != nullptr && entry->panel == &panel)
            return entry.get();
    return nullptr;
}

const EditorPopupWindows::Entry* EditorPopupWindows::Find(const NLS::UI::Panel& panel) const
{
    for (const auto& entry : m_entries)
        if (entry != nullptr && entry->panel == &panel)
            return entry.get();
    return nullptr;
}

EditorPopupWindows::Entry* EditorPopupWindows::Ensure(NLS::UI::Panel& panel, const NLS::Maths::Rect hostRect)
{
    if (auto* existing = Find(panel))
    {
        existing->hostRect = hostRect;
        return existing;
    }
#ifdef _WIN32
    const float dpiScale = EditorUiScale::FromWindow(m_mainWindow).clientPerPoint;
    const uint32_t width = PhysicalExtent(hostRect.width, dpiScale);
    const uint32_t height = PhysicalExtent(hostRect.height, dpiScale);

    NLS::Windowing::WindowSettings settings;
    settings.title = panel.GetName();
    settings.width = static_cast<uint16_t>(width);
    settings.height = static_cast<uint16_t>(height);
    settings.decorated = false;
    settings.resizable = false;
    settings.visible = false;
    settings.focused = false;
    settings.floating = false;
    settings.clientAPI = NLS::Windowing::WindowClientAPI::NoAPI;
    settings.ownerNativeHandle = m_mainWindow.GetNativeWindowHandle();

    auto window = std::make_unique<NLS::Windowing::Window>(m_device, settings);
    if (window->GetNativeWindowHandle() == nullptr)
    {
        NLS_LOG_WARNING("EditorPopupWindows: could not create popup window for '" + panel.GetName() + "'");
        return nullptr;
    }
    if (!m_driver.CreateSecondaryPlatformSwapchain(*window, width, height, false))
    {
        NLS_LOG_WARNING("EditorPopupWindows: could not create popup swapchain for '" + panel.GetName() + "'");
        return nullptr;
    }

    auto entry = std::make_unique<Entry>();
    entry->panel = &panel;
    entry->window = std::move(window);
    entry->presenter = std::make_unique<EditorUiOverlayPresenter>();
    entry->hostRect = hostRect;
    entry->width = width;
    entry->height = height;
    entry->logicalWidth = (std::max)(1.0f, hostRect.width);
    entry->logicalHeight = (std::max)(1.0f, hostRect.height);
    if (m_inputBackend != nullptr)
        entry->windowId = m_inputBackend->RegisterWin32Window(entry->window->GetNativeWindowHandle());
    Entry* raw = entry.get();
    m_entries.push_back(std::move(entry));
    return raw;
#else
    (void)panel;
    (void)hostRect;
    return nullptr;
#endif
}

void EditorPopupWindows::ReleaseCaptureFor(const Entry& entry) const
{
#ifdef _WIN32
    if (entry.window == nullptr)
        return;
    const HWND hwnd = static_cast<HWND>(entry.window->GetNativeWindowHandle());
    if (hwnd != nullptr && GetCapture() == hwnd)
        ReleaseCapture();
#else
    (void)entry;
#endif
}

void EditorPopupWindows::UpdateWindow(Entry& entry)
{
#ifdef _WIN32
    if (entry.window == nullptr)
        return;
    const float dpiScale = EditorUiScale::FromWindow(m_mainWindow).clientPerPoint;
    const auto previousRect = entry.hostRect;
    entry.hostRect = entry.panel != nullptr ? entry.panel->GetRect() : entry.hostRect;
    if (const auto& pointer = entry.input.Pointer())
        entry.input.SetPointer(*pointer + NLS::Maths::Vector2{previousRect.x - entry.hostRect.x, previousRect.y - entry.hostRect.y});
    entry.logicalWidth = (std::max)(1.0f, entry.hostRect.width);
    entry.logicalHeight = (std::max)(1.0f, entry.hostRect.height);
    const uint32_t width = PhysicalExtent(entry.logicalWidth, dpiScale);
    const uint32_t height = PhysicalExtent(entry.logicalHeight, dpiScale);
    if (entry.width != width || entry.height != height)
    {
        entry.window->SetSize(static_cast<uint16_t>(width), static_cast<uint16_t>(height));
        if (m_driver.ResizeSecondaryPlatformSwapchain(*entry.window, width, height))
        {
            entry.width = width;
            entry.height = height;
        }
        else
        {
            (void)m_driver.ActivateSecondaryPlatformSwapchain(nullptr);
            m_driver.DestroySecondaryPlatformSwapchain(*entry.window);
            if (m_driver.CreateSecondaryPlatformSwapchain(*entry.window, width, height, false))
            {
                entry.width = width;
                entry.height = height;
            }
        }
    }

    const auto origin = m_mainWindow.GetClientOriginOnScreen();
    const int32_t x = static_cast<int32_t>(std::round(origin.x + entry.hostRect.x * dpiScale));
    const int32_t y = static_cast<int32_t>(std::round(origin.y + entry.hostRect.y * dpiScale));
    entry.window->SetPosition(static_cast<int16_t>(x), static_cast<int16_t>(y));
    if (const auto* menu = dynamic_cast<const MenuBar*>(entry.panel))
    {
        const auto& levels = menu->GetPopupRects();
        std::vector<std::array<int, 4>> region;
        if (!levels.empty())
        {
            region.reserve(levels.size());
            const auto pixel = [dpiScale](float value)
            { return static_cast<int>(std::round(value * dpiScale)); };
            for (const auto& level : levels)
            {
                const float left = level.x - entry.hostRect.x;
                const float top = level.y - entry.hostRect.y;
                region.push_back({pixel(left), pixel(top), pixel(left + level.width), pixel(top + level.height)});
            }
        }
        if (region != entry.menuRegion
            && ApplyMenuRegion(static_cast<HWND>(entry.window->GetNativeWindowHandle()), region))
            entry.menuRegion = std::move(region);
    }
    if (entry.window->IsHidden())
        entry.awaitingFirstPresent = true;
#else
    (void)entry;
#endif
}

bool EditorPopupWindows::Show(NLS::UI::Panel& panel, const NLS::Maths::Rect hostRect,
    std::function<void()> onDismiss)
{
    ++m_syncSerial;
    // A refused window is not retried every frame: the editor would recreate a doomed HWND and
    // DXGI swapchain on each sync. The docked panel keeps painting the menu meanwhile.
    for (auto& refused : m_refusedPanels)
    {
        if (refused.panel == &panel && m_syncSerial < refused.retryAfterSync)
            return false;
    }
    Entry* entry = Find(panel);
    if (entry == nullptr)
        entry = Ensure(panel, hostRect);
    if (entry == nullptr)
    {
        RecordRefusedPanel(panel);
        return false;
    }
    entry->hostRect = hostRect;
    entry->onDismiss = std::move(onDismiss);
    entry->open = true;
    // A reused window starts the new opening with no pointer history: the position the last
    // opening ended on would otherwise be dispatched as this menu's first hover.
    entry->input.Reset(m_inputSystem.GetEventPumpSequence());
    UpdateWindow(*entry);
    return true;
}

void EditorPopupWindows::RecordRefusedPanel(NLS::UI::Panel& panel)
{
    const auto retryAfter = m_syncSerial + kRefusedPanelRetrySyncs;
    for (auto& refused : m_refusedPanels)
    {
        if (refused.panel == &panel)
        {
            refused.retryAfterSync = retryAfter;
            return;
        }
    }
    m_refusedPanels.push_back({&panel, retryAfter});
}

void EditorPopupWindows::Destroy(Entry& entry)
{
    ReleaseCaptureFor(entry);
    entry.open = false;
    if (entry.window != nullptr)
    {
        (void)m_driver.ActivateSecondaryPlatformSwapchain(nullptr);
        m_driver.DestroySecondaryPlatformSwapchain(*entry.window);
#ifdef _WIN32
        if (m_inputBackend != nullptr && entry.windowId)
            (void)m_inputBackend->UnregisterWindow(entry.windowId);
#endif
        entry.window.reset();
    }
    entry.presenter.reset();
    entry.windowId = {};
}

void EditorPopupWindows::Dismiss(Entry& entry)
{
    auto onDismiss = std::exchange(entry.onDismiss, {});
    // Hide rather than destroy: the next opening reuses this window and swapchain. The
    // ContainerWindow keeps a popup menu window alive across openings for the same reason, and
    // recreating an HWND plus its DXGI swapchain costs far more than one ShowWindow.
    entry.open = false;
    ReleaseCaptureFor(entry);
    if (entry.window != nullptr)
        entry.window->Hide();
    m_mainWindow.Focus();
    if (onDismiss)
        onDismiss();
}

void EditorPopupWindows::Hide(NLS::UI::Panel& panel)
{
    for (auto iterator = m_entries.begin(); iterator != m_entries.end(); ++iterator)
    {
        if (*iterator != nullptr && (*iterator)->panel == &panel)
        {
            Destroy(**iterator);
            m_entries.erase(iterator);
            return;
        }
    }
}

void EditorPopupWindows::HideAll()
{
    for (auto& entry : m_entries)
        if (entry != nullptr)
            Destroy(*entry);
    m_entries.clear();
}

void EditorPopupWindows::Sync()
{
    // Closed popups keep their window and swapchain so reopening one is a ShowWindow rather than
    // a new HWND and DXGI swapchain. Only the most recently used idle windows are kept, so a
    // session cannot accumulate one OS window per popup that ever opened.
    std::size_t idleWindows = 0u;
    for (const auto& entry : m_entries)
    {
        if (entry != nullptr && entry->window != nullptr && !entry->open)
            ++idleWindows;
    }

    for (auto iterator = m_entries.begin(); iterator != m_entries.end();)
    {
        Entry* entry = iterator->get();
        if (entry == nullptr)
        {
            iterator = m_entries.erase(iterator);
            continue;
        }
        const bool closed = entry->panel == nullptr || !entry->panel->IsOpened();
        if (!closed && entry->open)
        {
            UpdateWindow(*entry);
            ++iterator;
            continue;
        }
        if (closed && entry->open)
            Dismiss(*entry);
        if (entry->window != nullptr && idleWindows > m_idleWindowBudget)
        {
            // The list keeps insertion order, so the earliest idle entry is the one that has gone
            // unused longest.
            --idleWindows;
            Destroy(*entry);
            iterator = m_entries.erase(iterator);
            continue;
        }
        ++iterator;
    }
}

void EditorPopupWindows::RenderFrames(NLS::Render::Driver& driver, const uint64_t frameId)
{
#ifdef _WIN32
    for (auto& entry : m_entries)
    {
        if (entry == nullptr || entry->window == nullptr || entry->presenter == nullptr ||
            entry->panel == nullptr || !entry->panel->IsOpened() || !entry->open)
            continue;
        const auto size = entry->window->GetSize();
        const auto framebuffer = entry->window->GetFramebufferSize();
        if (size.x <= 0.0f || size.y <= 0.0f || framebuffer.x <= 0.0f || framebuffer.y <= 0.0f)
            continue;

        NLS::UI::UIDrawSnapshot frame;
        frame.frameId = frameId;
        frame.viewportWidth = static_cast<uint32_t>(entry->logicalWidth);
        frame.viewportHeight = static_cast<uint32_t>(entry->logicalHeight);
        const bool painted = entry->panel->RepaintAt(entry->logicalWidth, entry->logicalHeight,
            frameId, frame);
        if (m_inputBackend)
            UI::UIImeBridge(*m_inputBackend, *entry->window, EditorUiScale::FromWindow(m_mainWindow).clientPerPoint).Sync(*entry->panel);
        if (!painted)
        {
            frame.AddQuad(0.0f, 0.0f, entry->logicalWidth, entry->logicalHeight,
                { 0.145f, 0.15f, 0.17f, 1.0f }, NLS::UI::UIClipIndexNone, 0u, 0u);
        }
        if (!driver.ActivateSecondaryPlatformSwapchain(entry->window.get()))
            continue;
        entry->presenter->RenderSnapshot(driver, std::move(frame),
            { entry->logicalWidth, entry->logicalHeight },
            { static_cast<float>(framebuffer.x), static_cast<float>(framebuffer.y) }, frameId);
        // A changed popup must reach its own swapchain even when dock views took the
        // immediately available slots. Unchanged UI is skipped by PublishUiOnlyFrame, and the
        // publish never waits for a slot: a menu that has to wait is a menu that hangs the editor.
        (void)NLS::Render::DriverUIAccess::PublishUiOnlyFrame(driver, entry->width, entry->height,
            nullptr, nullptr, false);
        (void)driver.ActivateSecondaryPlatformSwapchain(nullptr);
        // Reveal the reused window only after this frame reached its swapchain. Showing it earlier
        // displayed whatever the previous opening left in the back buffers, which read as the old
        // menu flashing before the new one. Focus and pointer capture belong to the visible window,
        // so they move here with the reveal.
        if (entry->awaitingFirstPresent)
        {
            entry->awaitingFirstPresent = false;
            if (entry->window != nullptr)
            {
                if (entry->window->IsHidden())
                    entry->window->Show();
                entry->window->Focus();
                SetCapture(static_cast<HWND>(entry->window->GetNativeWindowHandle()));
            }
        }
    }
#else
    (void)driver;
    (void)frameId;
#endif
}

void EditorPopupWindows::DispatchInput(const NLS::Input::InputSystem& inputSystem,
    std::span<const NLS::Windowing::TextInputOperation> text)
{
#ifdef _WIN32
    const float dpiScale = EditorUiScale::FromWindow(m_mainWindow).clientPerPoint;
    for (size_t index = 0u; index < m_entries.size();)
    {
        Entry* entry = m_entries[index].get();
        if (entry == nullptr || entry->window == nullptr || !entry->windowId ||
            entry->panel == nullptr || !entry->open)
        {
            ++index;
            continue;
        }
        bool dismissed = false;
        const auto deliver = [&](const UI::UIInputEvent& event)
        {
            if (event.device == UI::UIInputDevice::Mouse)
            {
                const bool pressed = event.type == NLS::UI::UIEventType::PointerDown
                                     || event.type == NLS::UI::UIEventType::ContextMenu;
                const bool outside = event.position.x < 0.0f || event.position.y < 0.0f
                                     || event.position.x >= entry->logicalWidth || event.position.y >= entry->logicalHeight;
                const auto* menu = pressed ? dynamic_cast<const MenuBar*>(entry->panel) : nullptr;
                const auto point = event.position + NLS::Maths::Vector2{entry->hostRect.x, entry->hostRect.y};
                const bool outsideMenu = menu && std::none_of(menu->GetPopupRects().begin(), menu->GetPopupRects().end(), [point](const auto& rect)
                                                              { return NLS::UI::ContainsPoint(rect, point); });
                dismissed = pressed && (outside || outsideMenu);
            }
            else if (event.type == NLS::UI::UIEventType::KeyDown && event.keyCode == 27u)
            {
                const auto* menu = dynamic_cast<const MenuBar*>(entry->panel);
                dismissed = !menu || menu->GetPopupRects().size() <= 1u;
            }
            if (!dismissed)
                entry->panel->DispatchAt(event);
            return !dismissed && entry->open;
        };
        const auto stateChange = [&](Input::InputEventType type, uint64_t)
        {
            dismissed = type == Input::InputEventType::FocusLost;
            if (!dismissed && type != Input::InputEventType::FocusGained)
                entry->panel->CancelInputAt();
            return !dismissed;
        };
        const float scale = 1.0f / dpiScale;
        entry->input.Dispatch(inputSystem, text, entry->windowId, {{scale, scale}}, deliver, stateChange);
        if (dismissed)
        {
            // The press that closed the menu is still a menu click. Swallow the matching release
            // so the panel under the pointer does not see a completed click of its own.
            m_swallowClickUntilRelease = true;
            m_swallowClickReleaseSeen = false;
            Dismiss(*entry);
            continue;
        }
        ++index;
    }
    // Clear the guard once the button that dismissed the menu has been released, but only on the
    // frame after the release: the scene reads raw mouse state while it paints, which happens
    // later in this same frame, so clearing immediately would re-arm the click for the panel
    // underneath.
    if (m_swallowClickUntilRelease)
    {
        const auto buttons = inputSystem.GetDirectButtons(NLS::Input::DeviceKind::Mouse);
        const bool held = !buttons.empty() && buttons[0];
        if (!held)
        {
            if (m_swallowClickReleaseSeen)
                m_swallowClickUntilRelease = false;
            else
                m_swallowClickReleaseSeen = true;
        }
    }
#else
    (void)inputSystem;
    (void)text;
#endif
}

bool EditorPopupWindows::IsPopupPanel(const NLS::UI::Panel& panel) const
{
    // Only a panel with a live native window is excluded from docked drawing. An entry whose
    // window or swapchain creation failed has nothing on screen, so the panel must keep painting
    // itself or the menu appears frozen.
    const auto* entry = Find(panel);
    return entry != nullptr && entry->window != nullptr;
}

bool EditorPopupWindows::IsShowing() const
{
    return std::any_of(m_entries.begin(), m_entries.end(),
        [](const std::unique_ptr<Entry>& entry)
        {
            return entry != nullptr && entry->window != nullptr && entry->panel != nullptr &&
                entry->panel->IsOpened() && entry->open;
        });
}

bool EditorPopupWindows::HasWindowFor(const NLS::UI::Panel& panel) const
{
    const auto* entry = Find(panel);
    return entry != nullptr && entry->window != nullptr;
}
} // namespace NLS::Editor
