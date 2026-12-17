#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "RenderDef.h"

namespace NLS::Render
{
    class RHIBuffer;
    class RHIBindingLayout;
    class RHIBindingSet;
    class RHICommandBuffer;
    class RHIDevice;
    class RHISampler;
    class RHITexture;
    class RHITextureView;
}

namespace NLS::Render
{
    struct NLS_RENDER_API RHIUiFontAtlasRetiredResources
    {
        uint64_t retireFrameId = 0u;
        std::shared_ptr<RHITexture> texture;
        std::shared_ptr<RHITextureView> textureView;
        std::shared_ptr<RHISampler> sampler;
        std::shared_ptr<RHIBindingSet> bindingSet;
        std::shared_ptr<RHIBuffer> uploadStagingBuffer;
    };

    /**
     * @brief Renderer-owned font-atlas textures, one per shared UIFontAtlas page.
     *
     * @note A glyph names its page in its texture id, so glyphs on an existing
     *       page stay visible while a new page creates and uploads its own
     *       texture in the same frame's command buffer; no page growth
     *       invalidates the others (unlike one stacked texture).
     */
    class NLS_RENDER_API RHIUiFontAtlas
    {
    public:
        RHIUiFontAtlas();
        ~RHIUiFontAtlas();

        /**
         * @brief Creates or refreshes the texture of every shared-atlas page.
         * @param device Device owning the textures.
         * @param commandBuffer Command buffer that records the page uploads.
         * @param bindingLayout Shared texture+sampler binding layout.
         * @param retireFrameId Frame id used when a page disappears.
         * @param errorMessage Filled with the failure reason.
         * @return False only when a texture could not be created.
         */
        bool EnsureUploaded(
            RHIDevice& device,
            RHICommandBuffer& commandBuffer,
            const std::shared_ptr<RHIBindingLayout>& bindingLayout,
            uint64_t retireFrameId,
            std::string& errorMessage);
        void Invalidate(uint64_t retireFrameId);
        void ReleaseRetiredResourcesUpTo(uint64_t completedFrameId);
        [[nodiscard]] uint64_t GetGeneration() const { return m_generation; }
        /** @brief Page textures created or refreshed since construction. */
        [[nodiscard]] uint64_t GetPageUploadCount() const { return m_pageUploadCount; }
        /** @brief Pixel bytes copied into page textures since construction. */
        [[nodiscard]] uint64_t GetUploadedByteCount() const { return m_uploadedByteCount; }
        /** @brief Dirty-region copies performed since construction. */
        [[nodiscard]] uint64_t GetRegionUploadCount() const { return m_regionUploadCount; }
        /** @brief Whether at least one page texture is ready to sample. */
        [[nodiscard]] bool IsUploaded() const { return !m_pageResources.empty(); }
        /** @brief Whether this call created or refreshed any page texture. */
        [[nodiscard]] bool UploadedAnyPage() const { return m_uploadedAnyPage; }
        [[nodiscard]] std::shared_ptr<RHISampler> Sampler() const { return m_sampler; }
        [[nodiscard]] std::shared_ptr<RHIBindingSet> BindingSetForPage(uint32_t pageIndex) const;
        [[nodiscard]] std::shared_ptr<RHITextureView> TextureViewForPage(uint32_t pageIndex) const;
        /** @brief Views of all uploaded pages, for frame-graph sampled-access declarations. */
        [[nodiscard]] std::vector<std::shared_ptr<RHITextureView>> PageTextureViews() const;
        /** @brief Views uploaded by the last EnsureUploaded, which need CopyDst→ShaderRead. */
        [[nodiscard]] const std::vector<std::shared_ptr<RHITextureView>>& UploadedPageTextureViews() const
        {
            return m_uploadedPageViews;
        }

#if defined(NLS_ENABLE_TEST_HOOKS)
        void SetUploadedResourcesForTesting(
            std::shared_ptr<RHITexture> texture,
            std::shared_ptr<RHITextureView> textureView,
            std::shared_ptr<RHISampler> sampler,
            std::shared_ptr<RHIBindingSet> bindingSet);
        [[nodiscard]] size_t GetRetiredResourceCountForTesting() const { return m_retiredResources.size(); }
#endif

    private:
        struct PageResources
        {
            uint64_t uploadedGeneration = 0u;
            std::shared_ptr<RHITexture> texture;
            std::shared_ptr<RHITextureView> textureView;
            std::shared_ptr<RHIBindingSet> bindingSet;
            std::shared_ptr<RHIBuffer> uploadStagingBuffer;
        };

        void RetireAllPages(uint64_t retireFrameId);
        void ClearPageResources();

        std::unordered_map<uint32_t, PageResources> m_pageResources;
        std::vector<std::shared_ptr<RHITextureView>> m_uploadedPageViews;
        std::shared_ptr<RHISampler> m_sampler;
        uint64_t m_generation = 1u;
        uint64_t m_deviceCacheIdentity = 0u;
        bool m_uploadedAnyPage = false;
        uint64_t m_pageUploadCount = 0u;
        uint64_t m_regionUploadCount = 0u;
        uint64_t m_uploadedByteCount = 0u;
        std::vector<RHIUiFontAtlasRetiredResources> m_retiredResources;
    };
}
