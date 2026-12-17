#pragma once

#include <deque>
#include <memory>
#include <mutex>
#include <string>

#include "Rendering/RHI/Core/RHIResource.h"

namespace NLS::Render
{
/**
 * Backend-neutral offscreen render-target wrapper over the formal RHI surface.
 */
class NLS_RENDER_API Framebuffer
{
public:
    struct ExplicitResourceSnapshot
    {
        std::shared_ptr<NLS::Render::RHITexture> colorTexture;
        std::shared_ptr<NLS::Render::RHITexture> depthStencilTexture;
        std::shared_ptr<NLS::Render::RHITextureView> colorView;
        std::shared_ptr<NLS::Render::RHITextureView> depthStencilView;
    };

    /**
     * @brief Creates a color and depth target. Zero dimensions defer allocation until resize.
     * @param p_width Width in physical pixels.
     * @param p_height Height in physical pixels.
     * @param colorSpace Encoding used by the color attachment.
     * @param colorFormat Storage format retained when the framebuffer is resized.
     */
    Framebuffer(
        uint16_t p_width = 0,
        uint16_t p_height = 0,
        TextureColorSpace colorSpace = TextureColorSpace::Linear,
        TextureFormat colorFormat = TextureFormat::RGBA8);

    /**
     * Destructor
     */
    ~Framebuffer();

    /**
     * Defines a new size for the framebuffer
     * @param p_width
     * @param p_height
     * @param p_forceUpdate Force the resizing operation even if the width and height didn't change
     */
    void Resize(uint16_t p_width, uint16_t p_height, bool p_forceUpdate = false);
    void SetOptimizedColorClearValue(float r, float g, float b, float a = 1.0f);

    std::shared_ptr<NLS::Render::RHITexture> GetExplicitTextureHandle() const;
    std::shared_ptr<NLS::Render::RHITextureView> GetOrCreateExplicitColorView(const std::string& debugName = {}) const;

    std::shared_ptr<NLS::Render::RHITexture> GetExplicitDepthStencilTextureHandle() const;
    std::shared_ptr<NLS::Render::RHITextureView> GetOrCreateExplicitDepthStencilView(const std::string& debugName = {}) const;
    ExplicitResourceSnapshot CaptureExplicitResourceSnapshot(
        const std::string& colorViewDebugName = {},
        const std::string& depthStencilViewDebugName = {}) const;

private:
    struct RetiredResourceSet
    {
        std::shared_ptr<NLS::Render::RHITexture> colorTexture;
        std::shared_ptr<NLS::Render::RHITexture> depthStencilTexture;
        std::shared_ptr<NLS::Render::RHITextureView> colorView;
        std::shared_ptr<NLS::Render::RHITextureView> depthStencilView;

        bool HasResources() const;
        void Reset();
    };

    void Release();
    void ResizeLocked(uint16_t p_width, uint16_t p_height, bool p_forceUpdate);
    void ResetCurrentResources();
    void RetireCurrentResources();
    void PruneRetiredResources();
    std::shared_ptr<NLS::Render::RHITextureView> GetOrCreateExplicitColorViewLocked(const std::string& debugName) const;
    std::shared_ptr<NLS::Render::RHITextureView> GetOrCreateExplicitDepthStencilViewLocked(const std::string& debugName) const;

    // Resource snapshots must not race cache replacement during viewport resize.
    mutable std::mutex m_resourceMutex;
    uint16_t m_width = 0;
    uint16_t m_height = 0;
    NLS::Render::TextureColorSpace m_colorSpace =
        NLS::Render::TextureColorSpace::Linear;
    TextureFormat m_colorFormat = TextureFormat::RGBA8;
    NLS::Render::RHITextureDesc::OptimizedClearValue m_colorOptimizedClearValue =
        NLS::Render::RHITextureDesc::OptimizedClearValue::Color();

    std::shared_ptr<NLS::Render::RHITexture> m_explicitRenderTexture;
    std::shared_ptr<NLS::Render::RHITexture> m_explicitDepthStencilTexture;
    mutable std::shared_ptr<NLS::Render::RHITextureView> m_explicitRenderTextureView;
    mutable std::shared_ptr<NLS::Render::RHITextureView> m_explicitDepthStencilTextureView;
    std::deque<RetiredResourceSet> m_retiredResourceSets;
};
} // namespace NLS::Render
