#pragma once

#include <memory>
#include <string>

#include "Windowing/Context/Device.h"
#include "Windowing/Settings/WindowSettings.h"
#include "Windowing/Window.h"

namespace NLS::Tests
{
/**
 * A hidden window for GPU validation tests.
 *
 * Every test that reaches for a Vulkan device needs a surface source, and before this existed each
 * of them built a throwaway window through a windowing library.
 * the engine no longer uses, for nothing but a native handle.
 *
 * This owns the engine's own window instead: a Device plus a Window created with
 * WindowClientAPI::NoAPI and visible=false. Vulkan takes the handle through
 * GetNativeWindowHandle(), the same value the library path used to produce.
 *
 * The window is only created when one is asked for, so a test running on DX12 or Metal pays nothing.
 */
class GpuTestWindow
{
public:
    GpuTestWindow() = default;

    GpuTestWindow(const GpuTestWindow&) = delete;
    GpuTestWindow& operator=(const GpuTestWindow&) = delete;

    ~GpuTestWindow() = default;

    /**
     * Create the window unless it already exists.
     * Returns the native handle, or null when the window could not be created.
     */
    void* Ensure(const std::string& title = "GPU validation", unsigned int width = 32u,
        unsigned int height = 32u)
    {
        if (m_window != nullptr)
            return m_window->GetNativeWindowHandle();

        m_device = std::make_unique<NLS::Context::Device>(NLS::Windowing::DeviceSettings {});

        NLS::Windowing::WindowSettings settings;
        settings.title = title;
        settings.width = width;
        settings.height = height;
        settings.visible = false;
        settings.focused = false;
        settings.clientAPI = NLS::Windowing::WindowClientAPI::NoAPI;

        m_window = std::make_unique<NLS::Windowing::Window>(*m_device, settings);
        return m_window->GetNativeWindowHandle();
    }

    [[nodiscard]] void* GetHandle() const
    {
        return m_window != nullptr ? m_window->GetNativeWindowHandle() : nullptr;
    }

    [[nodiscard]] NLS::Windowing::Window* GetWindow() const { return m_window.get(); }

    [[nodiscard]] bool IsValid() const
    {
        return GetHandle() != nullptr;
    }

private:
    std::unique_ptr<NLS::Context::Device> m_device;
    std::unique_ptr<NLS::Windowing::Window> m_window;
};
} // namespace NLS::Tests
