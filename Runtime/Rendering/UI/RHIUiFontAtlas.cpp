#include "Rendering/UI/RHIUiFontAtlas.h"

#include "UI/Text/UIFontAtlas.h"

#include "Rendering/RHI/Core/RHIBinding.h"
#include "Rendering/RHI/Core/RHICommand.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIResource.h"

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

namespace NLS::Render
{
    namespace
    {
        constexpr uint32_t kDx12TextureRowPitchAlignment = 256u;
        constexpr uint32_t kDx12TexturePlacementAlignment = 512u;

        uint32_t AlignUp(const uint32_t value, const uint32_t alignment)
        {
            if (alignment == 0u)
                return value;

            return ((value + alignment - 1u) / alignment) * alignment;
        }
    }

    RHIUiFontAtlas::RHIUiFontAtlas() = default;
    RHIUiFontAtlas::~RHIUiFontAtlas() = default;

    std::shared_ptr<RHIBindingSet> RHIUiFontAtlas::BindingSetForPage(
        const uint32_t pageIndex) const
    {
        const auto found = m_pageResources.find(pageIndex);
        return found == m_pageResources.end() ? nullptr : found->second.bindingSet;
    }

    std::shared_ptr<RHITextureView> RHIUiFontAtlas::TextureViewForPage(
        const uint32_t pageIndex) const
    {
        const auto found = m_pageResources.find(pageIndex);
        return found == m_pageResources.end() ? nullptr : found->second.textureView;
    }

    std::vector<std::shared_ptr<RHITextureView>> RHIUiFontAtlas::PageTextureViews() const
    {
        std::vector<std::shared_ptr<RHITextureView>> views;
        views.reserve(m_pageResources.size());
        for (const auto& [pageIndex, resources] : m_pageResources)
            if (resources.textureView != nullptr)
                views.push_back(resources.textureView);
        return views;
    }

    bool RHIUiFontAtlas::EnsureUploaded(
        RHIDevice& device,
        RHICommandBuffer& commandBuffer,
        const std::shared_ptr<RHIBindingLayout>& bindingLayout,
        const uint64_t retireFrameId,
        std::string& errorMessage)
    {
        m_uploadedAnyPage = false;
        m_uploadedPageViews.clear();
        const uint64_t deviceCacheIdentity = device.GetCacheIdentity();
        if (m_deviceCacheIdentity != 0u && m_deviceCacheIdentity != deviceCacheIdentity)
            ClearPageResources();

        if (bindingLayout == nullptr)
        {
            errorMessage = "UI font atlas binding layout is not prepared";
            return false;
        }

        if (m_sampler == nullptr)
        {
            SamplerDesc samplerDesc;
            samplerDesc.minFilter = TextureFilter::Linear;
            samplerDesc.magFilter = TextureFilter::Linear;
            samplerDesc.mipFilter = TextureMipFilter::Linear;
            samplerDesc.wrapU = TextureWrap::ClampToEdge;
            samplerDesc.wrapV = TextureWrap::ClampToEdge;
            samplerDesc.wrapW = TextureWrap::ClampToEdge;
            samplerDesc.maxAnisotropy = 1u;
            m_sampler = device.CreateSampler(samplerDesc, "RHIUiFontAtlasSampler");
            if (m_sampler == nullptr)
            {
                errorMessage = "failed to create UI font atlas sampler";
                return false;
            }
        }

        auto& atlas = NLS::UI::GetSharedUIFontAtlas();
        // A host may upload the atlas before its first text run; bring up page 0
        // so there is always a sampleable page (it carries the white texel).
        (void)atlas.EnsurePage(0u);
        // Snapshot under the atlas lock: the game thread rasterizes glyphs into
        // these pages while this runs on the render thread.
        const auto pages = atlas.CopyPageSnapshots();
        if (pages.empty())
        {
            errorMessage = "shared UI font atlas has no pages";
            return false;
        }

        // Pages that disappeared (retired) keep their textures alive for the
        // frames that may still sample them.
        for (auto iterator = m_pageResources.begin(); iterator != m_pageResources.end();)
        {
            const bool present = std::any_of(pages.begin(), pages.end(),
                [&iterator](const NLS::UI::UIFontAtlas::PageSnapshot& page)
                {
                    return page.index == iterator->first;
                });
            if (!present)
            {
                auto& resources = iterator->second;
                if (resources.texture != nullptr || resources.textureView != nullptr ||
                    resources.bindingSet != nullptr)
                {
                    m_retiredResources.push_back({
                        retireFrameId,
                        std::move(resources.texture),
                        std::move(resources.textureView),
                        m_sampler,
                        std::move(resources.bindingSet),
                        std::move(resources.uploadStagingBuffer)
                    });
                }
                iterator = m_pageResources.erase(iterator);
                continue;
            }
            ++iterator;
        }

        // Dirty regions captured once per frame: a glyph write only re-uploads
        // the rect it touched, while a fresh page or a layout change still needs
        // the whole page.
        std::vector<NLS::UI::UIFontAtlas::PageUpdate> pageUpdates;
        (void)atlas.CopyPendingPageUpdates(pageUpdates);

        for (const auto& page : pages)
        {
            PageResources& resources = m_pageResources[page.index];
            const bool needsCreate = resources.texture == nullptr ||
                resources.textureView == nullptr ||
                resources.bindingSet == nullptr;
            if (!needsCreate && resources.uploadedGeneration == page.generation)
                continue;

            const NLS::UI::UIFontAtlas::PageUpdate* update = nullptr;
            for (const auto& candidate : pageUpdates)
            {
                if (candidate.page.index == page.index)
                {
                    update = &candidate;
                    break;
                }
            }

            NLS::UI::UIFontAtlas::PageSnapshot copiedPage;
            std::vector<uint8_t> pagePixels;
            if (!needsCreate && update != nullptr &&
                !update->rects.empty() && update->regionRgba.size() == update->rects.size() &&
                update->page.width == page.width && update->page.height == page.height)
            {
                // Region refresh: copy each dirty rect into the existing texture.
                for (size_t regionIndex = 0u; regionIndex < update->rects.size(); ++regionIndex)
                {
                    const auto& rect = update->rects[regionIndex];
                    const auto& region = update->regionRgba[regionIndex];
                    const uint32_t regionRowPitch = rect.width * 4u;
                    const uint32_t uploadRowPitch =
                        AlignUp(regionRowPitch, kDx12TextureRowPitchAlignment);
                    const size_t uploadSize =
                        static_cast<size_t>(uploadRowPitch) * static_cast<size_t>(rect.height);
                    RHIBufferDesc stagingDesc;
                    stagingDesc.size = AlignUp(static_cast<uint32_t>(uploadSize),
                        kDx12TexturePlacementAlignment);
                    stagingDesc.usage = BufferUsageFlags::CopySrc;
                    stagingDesc.memoryUsage = MemoryUsage::CPUToGPU;
                    stagingDesc.debugName = "RHIUiFontAtlasRegionStaging";

                    std::vector<uint8_t> uploadPixels(stagingDesc.size, 0u);
                    for (uint32_t row = 0u; row < rect.height; ++row)
                    {
                        std::memcpy(
                            uploadPixels.data() + static_cast<size_t>(row) * uploadRowPitch,
                            region.data() + static_cast<size_t>(row) * regionRowPitch,
                            regionRowPitch);
                    }

                    RHIBufferUploadDesc stagingUploadDesc;
                    stagingUploadDesc.data = uploadPixels.data();
                    stagingUploadDesc.dataSize = uploadSize;
                    stagingUploadDesc.destinationOffset = 0u;
                    stagingUploadDesc.debugName = "RHIUiFontAtlasRegionUpload";
                    auto staging = device.CreateBuffer(stagingDesc, stagingUploadDesc);
                    if (staging == nullptr)
                    {
                        errorMessage = "failed to create UI font atlas region staging buffer";
                        return false;
                    }

                    RHIBarrierDesc uploadBarrier;
                    uploadBarrier.textureBarriers.push_back({
                        resources.texture,
                        resources.texture->GetState(),
                        ResourceState::CopyDst,
                        { 0u, 1u, 0u, 1u },
                        PipelineStageMask::AllCommands,
                        PipelineStageMask::Copy,
                        AccessMask::MemoryRead | AccessMask::MemoryWrite,
                        AccessMask::CopyWrite
                    });
                    commandBuffer.Barrier(uploadBarrier);

                    RHIBufferToTextureCopyDesc copyDesc;
                    copyDesc.source = staging;
                    copyDesc.destination = resources.texture;
                    copyDesc.bufferOffset = 0u;
                    copyDesc.mipLevel = 0u;
                    copyDesc.arrayLayer = 0u;
                    copyDesc.textureOffset = {
                        static_cast<int32_t>(rect.x),
                        static_cast<int32_t>(rect.y),
                        0 };
                    copyDesc.extent = { rect.width, rect.height, 1u };
                    copyDesc.rowPitch = uploadRowPitch;
                    copyDesc.slicePitch = uploadRowPitch * rect.height;
                    commandBuffer.CopyBufferToTexture(copyDesc);

                    // Keep the last staging buffer alive until the page retires.
                    resources.uploadStagingBuffer = std::move(staging);
                    ++m_regionUploadCount;
                    m_uploadedByteCount += static_cast<uint64_t>(rect.width) * rect.height * 4u;
                }

                resources.uploadedGeneration = page.generation;
                m_uploadedPageViews.push_back(resources.textureView);
                m_uploadedAnyPage = true;
                ++m_pageUploadCount;
                continue;
            }

            if (!atlas.CopyPagePixels(page.index, copiedPage, pagePixels))
            {
                errorMessage = "shared UI font atlas page has no pixels";
                return false;
            }

            if (needsCreate)
            {
                RHITextureDesc textureDesc;
                textureDesc.extent.width = copiedPage.width;
                textureDesc.extent.height = copiedPage.height;
                textureDesc.extent.depth = 1u;
                textureDesc.dimension = TextureDimension::Texture2D;
                textureDesc.format = TextureFormat::RGBA8;
                textureDesc.usage = TextureUsageFlags::Sampled | TextureUsageFlags::CopyDst;
                textureDesc.memoryUsage = MemoryUsage::GPUOnly;
                textureDesc.debugName = "RHIUiFontAtlasPage" + std::to_string(page.index);
                resources.texture = device.CreateTexture(textureDesc);
                if (resources.texture == nullptr)
                {
                    errorMessage = "failed to create UI font atlas page texture";
                    return false;
                }

                RHITextureViewDesc viewDesc;
                viewDesc.viewType = TextureViewType::Texture2D;
                viewDesc.format = TextureFormat::RGBA8;
                viewDesc.colorSpace = TextureColorSpace::Linear;
                viewDesc.subresourceRange = { 0u, 1u, 0u, 1u };
                viewDesc.debugName = "RHIUiFontAtlasPageView";
                resources.textureView = device.CreateTextureView(resources.texture, viewDesc);
                if (resources.textureView == nullptr)
                {
                    errorMessage = "failed to create UI font atlas page texture view";
                    return false;
                }

                RHIBindingSetDesc bindingSetDesc;
                bindingSetDesc.layout = bindingLayout;
                bindingSetDesc.debugName = "RHIUiFontAtlasPageBindingSet";
                bindingSetDesc.entries.push_back({
                    0u,
                    BindingType::Texture,
                    nullptr,
                    0u,
                    0u,
                    0u,
                    resources.textureView,
                    nullptr
                });
                bindingSetDesc.entries.push_back({
                    1u,
                    BindingType::Sampler,
                    nullptr,
                    0u,
                    0u,
                    0u,
                    nullptr,
                    m_sampler
                });
                resources.bindingSet = device.CreateBindingSet(bindingSetDesc);
                if (resources.bindingSet == nullptr)
                {
                    errorMessage = "failed to create UI font atlas page binding set";
                    return false;
                }
            }

            const uint32_t sourceRowPitch = copiedPage.width * 4u;
            const uint32_t uploadRowPitch = AlignUp(sourceRowPitch, kDx12TextureRowPitchAlignment);
            const size_t uploadSize =
                static_cast<size_t>(uploadRowPitch) * static_cast<size_t>(copiedPage.height);
            RHIBufferDesc stagingDesc;
            stagingDesc.size = AlignUp(static_cast<uint32_t>(uploadSize), kDx12TexturePlacementAlignment);
            stagingDesc.usage = BufferUsageFlags::CopySrc;
            stagingDesc.memoryUsage = MemoryUsage::CPUToGPU;
            stagingDesc.debugName = "RHIUiFontAtlasPageUploadStaging";

            std::vector<uint8_t> uploadPixels(stagingDesc.size, 0u);
            for (uint32_t row = 0u; row < copiedPage.height; ++row)
            {
                std::memcpy(
                    uploadPixels.data() + static_cast<size_t>(row) * uploadRowPitch,
                    pagePixels.data() + static_cast<size_t>(row) * sourceRowPitch,
                    sourceRowPitch);
            }

            RHIBufferUploadDesc stagingUploadDesc;
            stagingUploadDesc.data = uploadPixels.data();
            stagingUploadDesc.dataSize = uploadSize;
            stagingUploadDesc.destinationOffset = 0u;
            stagingUploadDesc.debugName = "RHIUiFontAtlasPageUpload";
            resources.uploadStagingBuffer = device.CreateBuffer(stagingDesc, stagingUploadDesc);
            if (resources.uploadStagingBuffer == nullptr)
            {
                errorMessage = "failed to create UI font atlas page upload staging buffer";
                return false;
            }

            RHIBarrierDesc uploadBarrier;
            uploadBarrier.textureBarriers.push_back({
                resources.texture,
                resources.texture->GetState(),
                ResourceState::CopyDst,
                { 0u, 1u, 0u, 1u },
                PipelineStageMask::AllCommands,
                PipelineStageMask::Copy,
                AccessMask::MemoryRead | AccessMask::MemoryWrite,
                AccessMask::CopyWrite
            });
            commandBuffer.Barrier(uploadBarrier);

            RHIBufferToTextureCopyDesc copyDesc;
            copyDesc.source = resources.uploadStagingBuffer;
            copyDesc.destination = resources.texture;
            copyDesc.bufferOffset = 0u;
            copyDesc.mipLevel = 0u;
            copyDesc.arrayLayer = 0u;
            copyDesc.textureOffset = {};
            copyDesc.extent = { copiedPage.width, copiedPage.height, 1u };
            copyDesc.rowPitch = uploadRowPitch;
            copyDesc.slicePitch = uploadRowPitch * copiedPage.height;
            commandBuffer.CopyBufferToTexture(copyDesc);

            resources.uploadedGeneration = copiedPage.generation;
            m_uploadedPageViews.push_back(resources.textureView);
            m_uploadedAnyPage = true;
            ++m_pageUploadCount;
            m_uploadedByteCount += static_cast<uint64_t>(copiedPage.width) * copiedPage.height * 4u;
        }

        m_deviceCacheIdentity = deviceCacheIdentity;
        return true;
    }

    void RHIUiFontAtlas::Invalidate(const uint64_t retireFrameId)
    {
        ++m_generation;
        RetireAllPages(retireFrameId);
    }

    void RHIUiFontAtlas::ReleaseRetiredResourcesUpTo(const uint64_t completedFrameId)
    {
        m_retiredResources.erase(
            std::remove_if(
                m_retiredResources.begin(),
                m_retiredResources.end(),
                [completedFrameId](const RHIUiFontAtlasRetiredResources& resources)
                {
                    return resources.retireFrameId <= completedFrameId;
                }),
            m_retiredResources.end());
    }

    void RHIUiFontAtlas::RetireAllPages(const uint64_t retireFrameId)
    {
        for (auto& [pageIndex, resources] : m_pageResources)
        {
            if (resources.texture == nullptr && resources.textureView == nullptr &&
                resources.bindingSet == nullptr)
                continue;
            m_retiredResources.push_back({
                retireFrameId,
                std::move(resources.texture),
                std::move(resources.textureView),
                m_sampler,
                std::move(resources.bindingSet),
                std::move(resources.uploadStagingBuffer)
            });
        }
        m_pageResources.clear();
        m_uploadedPageViews.clear();
        m_uploadedAnyPage = false;
    }

    void RHIUiFontAtlas::ClearPageResources()
    {
        m_pageResources.clear();
        m_uploadedPageViews.clear();
        m_sampler.reset();
        m_deviceCacheIdentity = 0u;
        m_uploadedAnyPage = false;
    }

#if defined(NLS_ENABLE_TEST_HOOKS)
    void RHIUiFontAtlas::SetUploadedResourcesForTesting(
        std::shared_ptr<RHITexture> texture,
        std::shared_ptr<RHITextureView> textureView,
        std::shared_ptr<RHISampler> sampler,
        std::shared_ptr<RHIBindingSet> bindingSet)
    {
        PageResources resources;
        resources.uploadedGeneration = 1u;
        resources.texture = std::move(texture);
        resources.textureView = std::move(textureView);
        resources.bindingSet = std::move(bindingSet);
        m_pageResources[0u] = std::move(resources);
        m_sampler = std::move(sampler);
        m_deviceCacheIdentity = 0u;
        m_uploadedAnyPage = false;
    }
#endif
}
