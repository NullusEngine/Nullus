#include "UI/NativeDockAreaHost.h"

#include "UI/EditorUiOverlayPresenter.h"
#include "UI/EditorViewHost.h"
#include "UI/Panels/DockArea.h"
#include "UI/Panels/DockWindow.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Text/UIImeBridge.h"

#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Context/SwapchainResizePolicy.h"
#include "Rendering/Settings/EGraphicsBackend.h"
#include "Windowing/Inputs/PlatformInputBackend.h"
#include "Windowing/Inputs/TextInputService.h"
#include "Windowing/Settings/WindowSettings.h"
#include "Windowing/Window.h"
#include "Input/InputSystem.h"

#include <Debug/Logger.h>
#include <Profiling/Profiler.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>

namespace NLS::Editor
{
namespace
{
constexpr uint32_t kMinChildExtent = 1u;

#ifdef _WIN32
constexpr auto kDockResizeDebounce = std::chrono::milliseconds(120);
constexpr auto kDockResizeInterval = std::chrono::milliseconds(500);

struct DockWindowBounds
{
    HWND window;
    int x;
    int y;
    int width;
    int height;
    UINT flags;
};

void ApplyDockWindowBounds(const std::vector<DockWindowBounds>& changes)
{
    if (changes.empty())
        return;

    NLS_PROFILE_NAMED_SCOPE("Editor::ApplyDockWindowBounds");
    if (changes.size() > 1u)
    {
        HDWP batch = BeginDeferWindowPos(static_cast<int>(changes.size()));
        for (const auto& item : changes)
        {
            if (batch == nullptr)
                break;
            batch = DeferWindowPos(batch, item.window, nullptr, item.x, item.y, item.width, item.height, item.flags);
        }
        if (batch != nullptr && EndDeferWindowPos(batch))
            return;
    }

    // DeferWindowPos discards the entire batch on failure. Keep hit testing aligned with this frame's layout.
    for (const auto& item : changes)
        SetWindowPos(item.window, nullptr, item.x, item.y, item.width, item.height, item.flags);
}
#endif

uint32_t PhysicalExtent(const float logical, const float dpiScale)
{
    const float scale = dpiScale > 0.0f ? dpiScale : 1.0f;
    const float physical = std::round((std::max)(1.0f, logical) * scale);
    return static_cast<uint32_t>((std::clamp)(physical, 1.0f, 65535.0f));
}

// A native child surface must never paint outside the dock view that owns it. The workspace split is
// the chrome-free region (the fixed menu/status bars live beside it in the root split), so clipping
// each leaf to its parent keeps a stale or oversized area rect from covering the menu bar.
NLS::Maths::Rect Intersect(const NLS::Maths::Rect& left, const NLS::Maths::Rect& right)
{
    const float x = (std::max)(left.x, right.x);
    const float y = (std::max)(left.y, right.y);
    const float rightEdge = (std::min)(left.x + left.width, right.x + right.width);
    const float bottomEdge = (std::min)(left.y + left.height, right.y + right.height);
    return { x, y, (std::max)(0.0f, rightEdge - x), (std::max)(0.0f, bottomEdge - y) };
}
}

NativeDockAreaHost::NativeDockAreaHost(NLS::Context::Device& device, NLS::Render::Driver& driver,
    NLS::Input::InputSystem& inputSystem, NLS::Windowing::PlatformInputBackend* inputBackend,
    NLS::Windowing::Window& mainWindow)
    : m_device(device)
    , m_driver(driver)
    , m_inputSystem(inputSystem)
    , m_inputBackend(inputBackend)
    , m_mainWindow(mainWindow)
{
}

NativeDockAreaHost::~NativeDockAreaHost()
{
    DestroyAll();
}

bool NativeDockAreaHost::IsSupported()
{
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

NativeDockAreaHost::Entry* NativeDockAreaHost::Find(NLS::UI::DockArea* area)
{
    const auto found = m_entries.find(area);
    return found == m_entries.end() ? nullptr : found->second.get();
}

std::unique_ptr<NLS::Windowing::Window> NativeDockAreaHost::CreateChildWindow(
    NLS::UI::DockArea* area, const uint32_t width, const uint32_t height, const int32_t x, const int32_t y)
{
#ifdef _WIN32
    NLS::Windowing::WindowSettings settings;
    settings.title = "DockArea " + area->GetIdentity();
    settings.width = static_cast<uint16_t>((std::max)(kMinChildExtent, width));
    settings.height = static_cast<uint16_t>((std::max)(kMinChildExtent, height));
    settings.decorated = false;
    settings.resizable = false;
    settings.visible = false;
    settings.focused = false;
    settings.clientAPI = NLS::Windowing::WindowClientAPI::NoAPI;
    settings.child = true;
    settings.parentNativeHandle = m_mainWindow.GetNativeWindowHandle();

    auto window = std::make_unique<NLS::Windowing::Window>(m_device, settings);
    if (window->GetNativeWindowHandle() == nullptr)
        return nullptr;
    window->SetPosition(static_cast<int16_t>(x), static_cast<int16_t>(y));
    return window;
#else
    (void)area;
    (void)width;
    (void)height;
    (void)x;
    (void)y;
    return nullptr;
#endif
}

NativeDockAreaHost::Entry* NativeDockAreaHost::Ensure(NLS::UI::DockArea* area,
                                                      const uint32_t width, const uint32_t height, const int32_t x, const int32_t y,
                                                      const float logicalWidth, const float logicalHeight)
{
    if (auto* existing = Find(area))
    {
        if (existing->window != nullptr)
            return existing;
        if (std::chrono::steady_clock::now() < existing->nextSwapchainRetry)
            return nullptr;
        m_entries.erase(area);
    }
#ifdef _WIN32
    auto window = CreateChildWindow(area, width, height, x, y);
    if (window == nullptr)
    {
        NLS_LOG_WARNING("NativeDockAreaHost: could not create child window for '" + area->GetIdentity() + "'");
        return nullptr;
    }
    if (!m_driver.CreateSecondaryPlatformSwapchain(*window, width, height, false))
    {
        NLS_LOG_WARNING("NativeDockAreaHost: could not create swapchain for '" + area->GetIdentity() + "'");
        return nullptr;
    }

    auto entry = std::make_unique<Entry>();
    entry->area = area;
    entry->window = std::move(window);
    entry->presenter = std::make_unique<EditorUiOverlayPresenter>();
    entry->width = width;
    entry->height = height;
    entry->logicalWidth = logicalWidth;
    entry->logicalHeight = logicalHeight;
    if (m_inputBackend != nullptr)
        entry->windowId = m_inputBackend->RegisterWin32Window(entry->window->GetNativeWindowHandle());
    Entry* raw = entry.get();
    m_entries.emplace(area, std::move(entry));
    return raw;
#else
    (void)area;
    (void)width;
    (void)height;
    (void)x;
    (void)y;
    (void)logicalWidth;
    (void)logicalHeight;
    return nullptr;
#endif
}

void NativeDockAreaHost::DestroyEntry(Entry& entry)
{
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

void NativeDockAreaHost::RecreateSwapchain(Entry& entry, const uint32_t width, const uint32_t height)
{
    if (entry.window == nullptr)
        return;
    (void)m_driver.ActivateSecondaryPlatformSwapchain(nullptr);
    m_driver.DestroySecondaryPlatformSwapchain(*entry.window);
    if (m_driver.CreateSecondaryPlatformSwapchain(*entry.window, width, height, false))
    {
        entry.width = width;
        entry.height = height;
        return;
    }

    // DXGI keeps the HWND associated with the destroyed swapchain while any of its
    // backbuffers remain referenced -- including by command buffers recorded for
    // already-retired frames -- so recreating on the same HWND can be refused
    // indefinitely. A fresh child HWND carries no association; the old buffers
    // retire on their own once their last frame releases them.
#ifdef _WIN32
    if (m_inputBackend != nullptr && entry.windowId)
        (void)m_inputBackend->UnregisterWindow(entry.windowId);
    entry.windowId = {};
    entry.window.reset();
    const int32_t x = static_cast<int32_t>(std::round(entry.hostRect.x * m_dpiScale));
    const int32_t y = static_cast<int32_t>(std::round(entry.hostRect.y * m_dpiScale));
    entry.window = CreateChildWindow(entry.area, width, height, x, y);
    if (entry.window != nullptr)
    {
        if (m_inputBackend != nullptr)
            entry.windowId = m_inputBackend->RegisterWin32Window(entry.window->GetNativeWindowHandle());
        if (m_driver.CreateSecondaryPlatformSwapchain(*entry.window, width, height, false))
        {
            entry.width = width;
            entry.height = height;
            entry.nextSwapchainRetry = {};
            return;
        }
    }
#endif

    NLS_LOG_WARNING("NativeDockAreaHost: swapchain recreation failed for '" + entry.area->GetIdentity() + "'");
    DestroyEntry(entry);
    entry.area->SetNativeSurface(false);
    entry.visible = false;
    entry.focused = false;
    entry.width = 0u;
    entry.height = 0u;
    entry.nextSwapchainRetry = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
}

void NativeDockAreaHost::Sync(NLS::UI::DockWindow& window, const std::vector<NLS::UI::DockArea*>& areas,
                              const float dpiScale, const bool hideAll)
{
    (void)window;
#ifdef _WIN32
    NLS_PROFILE_NAMED_SCOPE("Editor::SyncNativeDockAreas");
    m_dpiScale = dpiScale > 0.0f ? dpiScale : 1.0f;
    const auto now = std::chrono::steady_clock::now();
    const bool stretchChildBuffers = m_driver.GetActiveGraphicsBackend() == NLS::Render::EGraphicsBackend::DX12;
    std::unordered_set<NLS::UI::DockArea*> desired;
    desired.reserve(areas.size());
    std::vector<DockWindowBounds> changes;
    for (auto* area : areas)
    {
        if (area == nullptr || area->GetPaneCount() == 0u)
            continue;

        const auto& areaRect = area->GetRect();
        if (areaRect.width <= 0.0f || areaRect.height <= 0.0f)
            continue;
        const auto* parent = area->GetParent();
        const auto visibleRect = parent != nullptr ? Intersect(areaRect, parent->GetRect()) : areaRect;
        if (visibleRect.width <= 0.0f || visibleRect.height <= 0.0f)
            continue;
        desired.insert(area);
        const float logicalWidth = (std::max)(1.0f, visibleRect.width);
        const float logicalHeight = (std::max)(1.0f, visibleRect.height);
        const uint32_t width = PhysicalExtent(logicalWidth, dpiScale);
        const uint32_t height = PhysicalExtent(logicalHeight, dpiScale);
        const float scale = dpiScale > 0.0f ? dpiScale : 1.0f;
        const int32_t x = static_cast<int32_t>(std::round(visibleRect.x * scale));
        const int32_t y = static_cast<int32_t>(std::round(visibleRect.y * scale));

        Entry* entry = Ensure(area, width, height, x, y, logicalWidth, logicalHeight);
        if (entry == nullptr || entry->window == nullptr)
        {
            // The parent must keep painting this area when its native surface could not be created.
            area->SetNativeSurface(false);
            continue;
        }
        area->SetNativeSurface(true);

        entry->hostRect = visibleRect;
        entry->logicalWidth = logicalWidth;
        entry->logicalHeight = logicalHeight;
        if (visibleRect.x != areaRect.x || visibleRect.y != areaRect.y ||
            visibleRect.width != areaRect.width || visibleRect.height != areaRect.height)
        {
            if (!entry->clipWarningLogged)
            {
                entry->clipWarningLogged = true;
                NLS_LOG_WARNING("NativeDockAreaHost: area '" + area->GetIdentity() + "' extends outside its parent and was clipped to keep the fixed chrome visible");
            }
        }
        const auto clientSize = entry->window->GetFramebufferSize();
        const auto position = entry->window->GetPosition();
        const bool resize = clientSize.x != width || clientSize.y != height;
        const bool move = position.x != x || position.y != y;
        if (!resize && !move)
            continue;
        if (resize)
            entry->lastResizeChange = now;

        const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | (resize ? 0u : SWP_NOSIZE) | (move ? 0u : SWP_NOMOVE);
        changes.push_back({static_cast<HWND>(entry->window->GetNativeWindowHandle()), x, y, static_cast<int>(width), static_cast<int>(height), flags});
    }
    ApplyDockWindowBounds(changes);

    std::vector<NLS::UI::DockArea*> remove;
    for (auto& [area, entry] : m_entries)
    {
        if (area == nullptr || entry == nullptr || desired.find(area) == desired.end())
        {
            remove.push_back(area);
            continue;
        }
        if (entry->window == nullptr)
            continue;

        // Keep input and layout in the live client rectangle. A DXGI child can present
        // the new layout into the existing buffers until the drag settles.
        const uint32_t width = PhysicalExtent(entry->logicalWidth, dpiScale);
        const uint32_t height = PhysicalExtent(entry->logicalHeight, dpiScale);
        if (entry->width == width && entry->height == height)
            entry->resizeStarted = {};
        else
        {
            if (entry->resizeStarted == std::chrono::steady_clock::time_point{})
                entry->resizeStarted = now;
            const auto quietTime = now - entry->lastResizeChange;
            const auto pendingTime = now - entry->resizeStarted;
            if (!stretchChildBuffers || NLS::Render::ShouldApplyPendingSwapchainResizeWithThrottle(quietTime, pendingTime, kDockResizeDebounce, kDockResizeInterval))
            {
                NLS_PROFILE_NAMED_SCOPE("Editor::ResizeDockSwapchain");
                entry->resizeStarted = {};
                if (!m_driver.ResizeSecondaryPlatformSwapchain(*entry->window, width, height))
                {
                    RecreateSwapchain(*entry, width, height);
                    if (entry->window == nullptr)
                        continue;
                }
                else
                {
                    entry->width = width;
                    entry->height = height;
                }
            }
        }
        const bool wasVisible = !entry->window->IsHidden();
        entry->visible = !hideAll && area->IsVisible();
        if (wasVisible == entry->visible)
            continue;
        if (entry->visible)
            entry->window->Show();
        else
            entry->window->Hide();
    }

    for (auto* area : remove)
    {
        const auto found = m_entries.find(area);
        if (found == m_entries.end())
            continue;
        DestroyEntry(*found->second);
        m_entries.erase(found);
    }
#else
    (void)areas;
    (void)dpiScale;
    (void)hideAll;
#endif
}

void NativeDockAreaHost::RenderFrames(NLS::Render::Driver& driver, const uint64_t frameId)
{
#ifdef _WIN32
    for (auto& [area, entry] : m_entries)
    {
        if (area == nullptr || entry == nullptr || entry->window == nullptr ||
            entry->presenter == nullptr || !entry->visible)
            continue;

        const auto* selected = area->GetSelected();
        NLS_PROFILE_NAMED_SCOPE(selected ? selected->GetIdentity() : area->GetIdentity());
        const auto size = entry->window->GetSize();
        const auto framebuffer = entry->window->GetFramebufferSize();
        if (size.x <= 0.0f || size.y <= 0.0f || framebuffer.x <= 0.0f || framebuffer.y <= 0.0f)
            continue;

        const auto& rect = entry->hostRect;
        NLS::UI::UIDrawSnapshot frame;
        frame.frameId = frameId;
        frame.viewportWidth = static_cast<uint32_t>((std::max)(1.0f, entry->logicalWidth));
        frame.viewportHeight = static_cast<uint32_t>((std::max)(1.0f, entry->logicalHeight));
        const auto buildArea = [&]
        {
            NLS_PROFILE_NAMED_SCOPE("EditorUI::BuildDockArea");
            return area->BuildFrame(frame, frameId);
        };
        const bool painted = buildArea();
        if (m_inputBackend)
            UI::UIImeBridge(*m_inputBackend, *entry->window, m_dpiScale).Sync(*area, {rect.x, rect.y});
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
        if (!painted)
        {
            frame.AddQuad(0.0f, 0.0f, entry->logicalWidth, entry->logicalHeight,
                { 0.145f, 0.15f, 0.17f, 1.0f }, NLS::UI::UIClipIndexNone, 0u, 0u);
        }

        if (!driver.ActivateSecondaryPlatformSwapchain(entry->window.get()))
            continue;
        entry->presenter->RenderSnapshot(driver, std::move(frame), {entry->logicalWidth, entry->logicalHeight}, {static_cast<float>(entry->width), static_cast<float>(entry->height)}, frameId);
        // The next dock area replaces the pending snapshot. Publish a changed surface while its swapchain is active.
        (void)NLS::Render::DriverUIAccess::PublishUiOnlyFrame(driver, entry->width, entry->height);
        (void)driver.ActivateSecondaryPlatformSwapchain(nullptr);
    }
#else
    (void)driver;
    (void)frameId;
#endif
}

void NativeDockAreaHost::DispatchInput(NLS::Input::InputSystem& inputSystem,
    std::span<const NLS::Windowing::TextInputOperation> text, EditorViewHost& host)
{
#ifdef _WIN32
    const float dpiScale = m_dpiScale > 0.0f ? m_dpiScale : 1.0f;
    const auto hostPointer = GetHostPointer();
    m_consumedPointer = false;
    m_consumedKeyboard = false;
    for (auto& [area, entry] : m_entries)
    {
        if (area == nullptr || entry == nullptr || entry->window == nullptr || !entry->windowId)
            continue;
        if (entry->window->IsHidden())
            continue;

        const auto* state = inputSystem.GetWindowState(entry->windowId);
        const bool isFocused = state != nullptr && state->focused;
        if (isFocused && !entry->focused)
            host.FocusNativeDockArea(*area);
        entry->focused = isFocused;

        entry->input.SetPointerPosition(hostPointer);
        entry->input.Dispatch(host, inputSystem, text, entry->windowId,
            { entry->hostRect.x, entry->hostRect.y }, 1.0f / dpiScale, area, false);
        m_consumedPointer = m_consumedPointer || entry->input.ConsumedPointerInput();
        m_consumedKeyboard = m_consumedKeyboard || entry->input.ConsumedKeyboardInput();
    }
#else
    (void)inputSystem;
    (void)text;
    (void)host;
#endif
}

void NativeDockAreaHost::DestroyAll()
{
    for (auto& [area, entry] : m_entries)
    {
        (void)area;
        if (entry != nullptr)
            DestroyEntry(*entry);
    }
    m_entries.clear();
}

NLS::Maths::Vector2 NativeDockAreaHost::GetHostPointer() const
{
#ifdef _WIN32
    if (HWND hwnd = static_cast<HWND>(m_mainWindow.GetNativeWindowHandle()); hwnd != nullptr)
    {
        POINT point{};
        if (GetCursorPos(&point) != 0 && ScreenToClient(hwnd, &point) != 0)
        {
            const float dpiScale = m_dpiScale > 0.0f ? m_dpiScale : 1.0f;
            return { static_cast<float>(point.x) / dpiScale, static_cast<float>(point.y) / dpiScale };
        }
    }
#endif
    return m_inputSystem.GetMousePosition();
}

void NativeDockAreaHost::ApplyCursor(const NLS::Cursor::ECursorShape shape)
{
#ifdef _WIN32
    POINT point{};
    const HWND hit = GetCursorPos(&point) ? WindowFromPoint(point) : nullptr;
    NLS::Windowing::Window* hovered = nullptr;
    for (auto& [area, entry] : m_entries)
    {
        (void)area;
        if (entry == nullptr || entry->window == nullptr)
            continue;
        if (hit && hit == static_cast<HWND>(entry->window->GetNativeWindowHandle()))
            hovered = entry->window.get();
        else if (entry->window->GetCursorShape() != NLS::Cursor::ECursorShape::ARROW)
            entry->window->SetCursorShape(NLS::Cursor::ECursorShape::ARROW);
    }
    if (hovered)
        hovered->SetCursorShape(shape);
#else
    (void)shape;
#endif
}
} // namespace NLS::Editor
