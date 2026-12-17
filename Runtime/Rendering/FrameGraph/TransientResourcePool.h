#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Containers/Vector.h"
#include "RenderDef.h"
#include "Rendering/RHI/Core/RHIEnums.h"
#include "Rendering/RHI/Core/RHIResource.h"

namespace NLS::Render
{
    class RHIDevice;
    class RHITexture;
    class RHIBuffer;
    class RHIFence;
}

namespace NLS::Render
{
    struct NLS_RENDER_API TransientTextureDesc
    {
        NLS::Render::RHITextureDesc desc;
        // Pooled memory belongs to exactly one device. Zero means "unknown" and
        // disables reuse for that entry.
        uint64_t deviceIdentity = 0u;

        [[nodiscard]] bool operator==(const TransientTextureDesc& other) const;
    };

    struct NLS_RENDER_API TransientBufferDesc
    {
        NLS::Render::RHIBufferDesc desc;
        uint64_t deviceIdentity = 0u;

        [[nodiscard]] bool operator==(const TransientBufferDesc& other) const;
    };

    struct NLS_RENDER_API TransientResourcePoolStats
    {
        size_t availableTextureCount = 0u;
        size_t pendingRetirementTextureCount = 0u;
        size_t availableBufferCount = 0u;
        size_t pendingRetirementBufferCount = 0u;
        size_t quarantinedCount = 0u;
        uint64_t cachedTextureBytes = 0u;
        uint64_t cachedBufferBytes = 0u;
        uint64_t createdTextureCount = 0u;
        uint64_t createdBufferCount = 0u;
        uint64_t reuseTextureCount = 0u;
        uint64_t reuseBufferCount = 0u;
        uint64_t retiredTextureCount = 0u;
        uint64_t retiredBufferCount = 0u;

        [[nodiscard]] double TextureReuseRatio() const;
        [[nodiscard]] double BufferReuseRatio() const;
    };

    /**
     * Transient GPU resource pool for FrameGraph intermediates.
     *
     * It recycles whole RHITexture / RHIBuffer objects and never sub-allocates
     * memory: the backends already own their allocators (VMA on Vulkan,
     * committed/placed resources on DX12). An object may only return to
     * Available after the GPU fence that covered its last use has signalled,
     * so it can never be handed out while the GPU is still reading it.
     *
     * Persistent assets must not use this pool; only FrameGraph transients.
     */
    class NLS_RENDER_API TransientResourcePool final
    {
    public:
        struct Config
        {
            size_t maxIdleTextures = 64u;
            size_t maxIdleBuffers = 128u;
            uint64_t maxCachedBytes = 512ull * 1024ull * 1024ull;
        };

        TransientResourcePool() = default;
        explicit TransientResourcePool(Config config);
        ~TransientResourcePool();

        TransientResourcePool(const TransientResourcePool&) = delete;
        TransientResourcePool& operator=(const TransientResourcePool&) = delete;

        /** Returns a strictly matching idle texture, or creates a new one. */
        std::shared_ptr<NLS::Render::RHITexture> AcquireTexture(
            NLS::Render::RHIDevice& device,
            const NLS::Render::RHITextureDesc& desc);

        std::shared_ptr<NLS::Render::RHIBuffer> AcquireBuffer(
            NLS::Render::RHIDevice& device,
            const NLS::Render::RHIBufferDesc& desc);

        /**
         * Returns an object to the pool.
         *
         * Without a fence the caller has proven nothing references it and it
         * becomes immediately Available. With a fence it stays PendingRetirement
         * until CollectCompleted observes the fence signalled.
         */
        void ReleaseTexture(
            NLS::Render::RHIDevice& device,
            const std::shared_ptr<NLS::Render::RHITexture>& texture,
            std::shared_ptr<NLS::Render::RHIFence> gpuFence = {});

        void ReleaseBuffer(
            NLS::Render::RHIDevice& device,
            const std::shared_ptr<NLS::Render::RHIBuffer>& buffer,
            std::shared_ptr<NLS::Render::RHIFence> gpuFence = {});

        /** Promotes entries whose fence signalled. Call once per frame. */
        void CollectCompleted();

        /** Drops idle entries beyond the configured count/byte budget. */
        void Trim();

        /** Quarantines everything; nothing is handed out while quarantined. */
        void Quarantine(std::string diagnostic);
        void ClearQuarantine();
        [[nodiscard]] bool IsQuarantined() const;
        [[nodiscard]] std::string GetQuarantineDiagnostic() const;

        /** Releases every retained object. The device must already be idle. */
        void Reset();

        [[nodiscard]] TransientResourcePoolStats GetStats() const;
        /** Test hook: retained objects across every state. */
        [[nodiscard]] size_t GetLiveObjectCount() const;

    private:
        struct TextureEntry
        {
            std::shared_ptr<NLS::Render::RHITexture> texture;
            TransientTextureDesc key;
            std::shared_ptr<NLS::Render::RHIFence> gpuFence;
        };

        struct BufferEntry
        {
            std::shared_ptr<NLS::Render::RHIBuffer> buffer;
            TransientBufferDesc key;
            std::shared_ptr<NLS::Render::RHIFence> gpuFence;
        };

        void CollectCompletedLocked();
        void TrimLocked();
        static uint64_t TextureEstimateBytes(const NLS::Render::RHITextureDesc& desc);
        static uint64_t BufferEstimateBytes(const NLS::Render::RHIBufferDesc& desc);

        mutable std::mutex m_mutex;
        Config m_config{};
        bool m_quarantined = false;
        std::string m_quarantineDiagnostic;

        std::unordered_map<uint64_t, NLS::Vector<TextureEntry, NLS::Base::AllocationCategory::Rendering>> m_availableTextures;
        std::unordered_map<uint64_t, NLS::Vector<BufferEntry, NLS::Base::AllocationCategory::Rendering>> m_availableBuffers;
        NLS::Vector<TextureEntry, NLS::Base::AllocationCategory::Rendering> m_pendingTextures;
        NLS::Vector<BufferEntry, NLS::Base::AllocationCategory::Rendering> m_pendingBuffers;
        NLS::Vector<TextureEntry, NLS::Base::AllocationCategory::Rendering> m_quarantinedTextures;
        NLS::Vector<BufferEntry, NLS::Base::AllocationCategory::Rendering> m_quarantinedBuffers;

        uint64_t m_cachedTextureBytes = 0u;
        uint64_t m_cachedBufferBytes = 0u;
        uint64_t m_createdTextureCount = 0u;
        uint64_t m_createdBufferCount = 0u;
        uint64_t m_reuseTextureCount = 0u;
        uint64_t m_reuseBufferCount = 0u;
        uint64_t m_retiredTextureCount = 0u;
        uint64_t m_retiredBufferCount = 0u;
    };

    NLS_RENDER_API uint64_t MakeTransientTextureKey(const TransientTextureDesc& desc);
    NLS_RENDER_API uint64_t MakeTransientBufferKey(const TransientBufferDesc& desc);
}
