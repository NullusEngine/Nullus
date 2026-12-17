#pragma once

#include <cstdint>

namespace NLS::Render
{
	constexpr uint32_t ResolveDX12PresentSyncInterval(bool vsync)
	{
		return vsync ? 1u : 0u;
	}

    /**
     * @brief Resolves the DXGI flags for a presentation.
     * @param vsync Whether to synchronize with the display.
     * @param allowTearing Whether the swapchain was created with tearing support.
     * @param exclusiveFullscreen Whether the swapchain is currently exclusive.
     * @return Flags valid for the current window mode.
     */
    constexpr uint32_t ResolveDX12PresentFlags(bool vsync, bool allowTearing, bool exclusiveFullscreen = false)
    {
		constexpr uint32_t kDxgiPresentAllowTearing = 0x00000200u;
        return !vsync && allowTearing && !exclusiveFullscreen ? kDxgiPresentAllowTearing : 0u;
    }

    constexpr uint32_t kDxgiSwapChainFlagAllowModeSwitch = 0x00000001u;
    constexpr uint32_t kDxgiSwapChainFlagAllowTearing = 0x00000800u;

    /**
     * @brief Selects the independent DXGI creation flags supported by a window.
     * @param allowTearing Whether the swapchain may present without synchronization.
     * @param allowModeSwitch Whether exclusive fullscreen mode changes are requested.
     * @return Flags for DXGI swapchain creation.
     */
    constexpr uint32_t ResolveDX12SwapchainFlags(bool allowTearing, bool allowModeSwitch = true)
    {
        return (allowModeSwitch ? kDxgiSwapChainFlagAllowModeSwitch : 0u) | (allowTearing ? kDxgiSwapChainFlagAllowTearing : 0u);
    }
}
