#include "Rendering/FrameGraph/TransientResourcePool.h"

#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHISync.h"

#include <algorithm>

namespace NLS::Render
{
    namespace
    {
        uint64_t MixKey(uint64_t key, uint64_t value)
        {
            key ^= value + 0x9e3779b97f4a7c15ull + (key << 6u) + (key >> 2u);
            return key;
        }

        uint64_t HashTextureDesc(const NLS::Render::RHITextureDesc& desc)
        {
            uint64_t key = 0xcbf29ce484222325ull;
            key = MixKey(key, desc.extent.width);
            key = MixKey(key, desc.extent.height);
            key = MixKey(key, desc.extent.depth);
            key = MixKey(key, static_cast<uint64_t>(desc.format));
            key = MixKey(key, static_cast<uint64_t>(desc.dimension));
            key = MixKey(key, static_cast<uint64_t>(desc.colorSpace));
            key = MixKey(key, desc.mipLevels);
            key = MixKey(key, desc.arrayLayers);
            key = MixKey(key, desc.sampleCount);
            key = MixKey(key, static_cast<uint64_t>(desc.usage));
            key = MixKey(key, static_cast<uint64_t>(desc.memoryUsage));
            // The optimized clear value and debug name are per-use metadata,
            // not allocation shape, so they never participate in the key.
            return key;
        }

        uint64_t HashBufferDesc(const NLS::Render::RHIBufferDesc& desc)
        {
            uint64_t key = 0x84222325cbf29ce4ull;
            key = MixKey(key, desc.size);
            key = MixKey(key, static_cast<uint64_t>(desc.usage));
            key = MixKey(key, static_cast<uint64_t>(desc.memoryUsage));
            return key;
        }
    }

    uint64_t MakeTransientTextureKey(const TransientTextureDesc& desc)
    {
        return MixKey(desc.deviceIdentity, HashTextureDesc(desc.desc));
    }

    uint64_t MakeTransientBufferKey(const TransientBufferDesc& desc)
    {
        return MixKey(desc.deviceIdentity, HashBufferDesc(desc.desc));
    }

    bool TransientTextureDesc::operator==(const TransientTextureDesc& other) const
    {
        // Strict shape match. A texture must never be reused merely because the
        // extents agree: format, mips, layers, samples, usage and memory
        // properties all change the allocation and the legal bindings.
        return deviceIdentity == other.deviceIdentity &&
            deviceIdentity != 0u &&
            desc.extent.width == other.desc.extent.width &&
            desc.extent.height == other.desc.extent.height &&
            desc.extent.depth == other.desc.extent.depth &&
            desc.format == other.desc.format &&
            desc.dimension == other.desc.dimension &&
            desc.colorSpace == other.desc.colorSpace &&
            desc.mipLevels == other.desc.mipLevels &&
            desc.arrayLayers == other.desc.arrayLayers &&
            desc.sampleCount == other.desc.sampleCount &&
            desc.usage == other.desc.usage &&
            desc.memoryUsage == other.desc.memoryUsage;
    }

    bool TransientBufferDesc::operator==(const TransientBufferDesc& other) const
    {
        return deviceIdentity == other.deviceIdentity &&
            deviceIdentity != 0u &&
            desc.size == other.desc.size &&
            desc.usage == other.desc.usage &&
            desc.memoryUsage == other.desc.memoryUsage;
    }

    double TransientResourcePoolStats::TextureReuseRatio() const
    {
        const double total = static_cast<double>(createdTextureCount + reuseTextureCount);
        return total == 0.0 ? 0.0 : static_cast<double>(reuseTextureCount) / total;
    }

    double TransientResourcePoolStats::BufferReuseRatio() const
    {
        const double total = static_cast<double>(createdBufferCount + reuseBufferCount);
        return total == 0.0 ? 0.0 : static_cast<double>(reuseBufferCount) / total;
    }

    TransientResourcePool::TransientResourcePool(Config config)
        : m_config(config)
    {
    }

    TransientResourcePool::~TransientResourcePool() = default;

    uint64_t TransientResourcePool::TextureEstimateBytes(const NLS::Render::RHITextureDesc& desc)
    {
        // Budget accounting only; never used to allocate. Backend tiling may add
        // padding on top of this.
        const uint64_t layers = static_cast<uint64_t>((std::max)(desc.arrayLayers, 1u));
        const uint64_t depth = static_cast<uint64_t>((std::max)(desc.extent.depth, 1u));
        const uint64_t mips = static_cast<uint64_t>((std::max)(desc.mipLevels, 1u));
        const uint64_t pixels = static_cast<uint64_t>(desc.extent.width) *
            static_cast<uint64_t>(desc.extent.height) * layers * depth;
        return pixels * 4u * mips;
    }

    uint64_t TransientResourcePool::BufferEstimateBytes(const NLS::Render::RHIBufferDesc& desc)
    {
        return desc.size;
    }

    std::shared_ptr<NLS::Render::RHITexture> TransientResourcePool::AcquireTexture(
        NLS::Render::RHIDevice& device,
        const NLS::Render::RHITextureDesc& desc)
    {
        const auto key = MakeTransientTextureKey({ desc, device.GetCacheIdentity() });
        {
            std::lock_guard lock(m_mutex);
            if (!m_quarantined)
            {
                const auto found = m_availableTextures.find(key);
                if (found != m_availableTextures.end() && !found->second.empty())
                {
                    TextureEntry entry = std::move(found->second.back());
                    found->second.pop_back();
                    if (found->second.empty())
                        m_availableTextures.erase(found);
                    if (entry.texture != nullptr && entry.key == TransientTextureDesc{ desc, device.GetCacheIdentity() })
                    {
                        m_cachedTextureBytes -= TextureEstimateBytes(entry.key.desc);
                        ++m_reuseTextureCount;
                        return entry.texture;
                    }
                }
            }
        }

        // Nothing compatible is idle: create outside the lock so a slow backend
        // allocation never blocks another pooled acquire.
        auto texture = device.CreateTexture(desc);
        if (texture == nullptr)
            return {};

        std::lock_guard lock(m_mutex);
        ++m_createdTextureCount;
        return texture;
    }

    std::shared_ptr<NLS::Render::RHIBuffer> TransientResourcePool::AcquireBuffer(
        NLS::Render::RHIDevice& device,
        const NLS::Render::RHIBufferDesc& desc)
    {
        const auto key = MakeTransientBufferKey({ desc, device.GetCacheIdentity() });
        {
            std::lock_guard lock(m_mutex);
            if (!m_quarantined)
            {
                const auto found = m_availableBuffers.find(key);
                if (found != m_availableBuffers.end() && !found->second.empty())
                {
                    BufferEntry entry = std::move(found->second.back());
                    found->second.pop_back();
                    if (found->second.empty())
                        m_availableBuffers.erase(found);
                    if (entry.buffer != nullptr && entry.key == TransientBufferDesc{ desc, device.GetCacheIdentity() })
                    {
                        m_cachedBufferBytes -= BufferEstimateBytes(entry.key.desc);
                        ++m_reuseBufferCount;
                        return entry.buffer;
                    }
                }
            }
        }

        auto buffer = device.CreateBuffer(desc);
        if (buffer == nullptr)
            return {};

        std::lock_guard lock(m_mutex);
        ++m_createdBufferCount;
        return buffer;
    }

    void TransientResourcePool::ReleaseTexture(
        NLS::Render::RHIDevice& device,
        const std::shared_ptr<NLS::Render::RHITexture>& texture,
        std::shared_ptr<NLS::Render::RHIFence> gpuFence)
    {
        if (texture == nullptr)
            return;

        TextureEntry entry;
        entry.texture = texture;
        entry.key = { texture->GetDesc(), device.GetCacheIdentity() };
        entry.gpuFence = std::move(gpuFence);

        std::lock_guard lock(m_mutex);
        if (m_quarantined)
        {
            m_quarantinedTextures.push_back(std::move(entry));
            return;
        }
        if (entry.gpuFence == nullptr)
        {
            // The caller proved no GPU work references this object, so it is
            // immediately available; never a timeout-based guess.
            m_cachedTextureBytes += TextureEstimateBytes(entry.key.desc);
            m_availableTextures[MakeTransientTextureKey(entry.key)].push_back(std::move(entry));
            return;
        }
        m_pendingTextures.push_back(std::move(entry));
    }

    void TransientResourcePool::ReleaseBuffer(
        NLS::Render::RHIDevice& device,
        const std::shared_ptr<NLS::Render::RHIBuffer>& buffer,
        std::shared_ptr<NLS::Render::RHIFence> gpuFence)
    {
        if (buffer == nullptr)
            return;

        BufferEntry entry;
        entry.buffer = buffer;
        entry.key = { buffer->GetDesc(), device.GetCacheIdentity() };
        entry.gpuFence = std::move(gpuFence);

        std::lock_guard lock(m_mutex);
        if (m_quarantined)
        {
            m_quarantinedBuffers.push_back(std::move(entry));
            return;
        }
        if (entry.gpuFence == nullptr)
        {
            m_cachedBufferBytes += BufferEstimateBytes(entry.key.desc);
            m_availableBuffers[MakeTransientBufferKey(entry.key)].push_back(std::move(entry));
            return;
        }
        m_pendingBuffers.push_back(std::move(entry));
    }

    void TransientResourcePool::CollectCompletedLocked()
    {
        for (auto it = m_pendingTextures.begin(); it != m_pendingTextures.end();)
        {
            // Only a signalled fence proves the GPU finished with this object.
            if (it->gpuFence == nullptr || !it->gpuFence->IsSignaled())
            {
                ++it;
                continue;
            }
            TextureEntry entry = std::move(*it);
            it = m_pendingTextures.erase(it);
            entry.gpuFence.reset();
            m_cachedTextureBytes += TextureEstimateBytes(entry.key.desc);
            m_availableTextures[MakeTransientTextureKey(entry.key)].push_back(std::move(entry));
        }

        for (auto it = m_pendingBuffers.begin(); it != m_pendingBuffers.end();)
        {
            if (it->gpuFence == nullptr || !it->gpuFence->IsSignaled())
            {
                ++it;
                continue;
            }
            BufferEntry entry = std::move(*it);
            it = m_pendingBuffers.erase(it);
            entry.gpuFence.reset();
            m_cachedBufferBytes += BufferEstimateBytes(entry.key.desc);
            m_availableBuffers[MakeTransientBufferKey(entry.key)].push_back(std::move(entry));
        }
    }

    void TransientResourcePool::CollectCompleted()
    {
        std::lock_guard lock(m_mutex);
        CollectCompletedLocked();
    }

    void TransientResourcePool::TrimLocked()
    {
        auto countTextures = [this]()
        {
            size_t total = 0u;
            for (const auto& [_, bucket] : m_availableTextures)
                total += bucket.size();
            return total;
        };
        auto countBuffers = [this]()
        {
            size_t total = 0u;
            for (const auto& [_, bucket] : m_availableBuffers)
                total += bucket.size();
            return total;
        };

        // Evict oldest buckets until both the object count and byte budgets fit.
        while (!m_availableTextures.empty() &&
            (countTextures() > m_config.maxIdleTextures ||
             m_cachedTextureBytes > m_config.maxCachedBytes))
        {
            auto victim = m_availableTextures.begin();
            TextureEntry entry = std::move(victim->second.back());
            victim->second.pop_back();
            if (victim->second.empty())
                m_availableTextures.erase(victim);
            m_cachedTextureBytes -= TextureEstimateBytes(entry.key.desc);
            if (entry.texture != nullptr)
                ++m_retiredTextureCount;
        }

        while (!m_availableBuffers.empty() &&
            (countBuffers() > m_config.maxIdleBuffers ||
             m_cachedBufferBytes > m_config.maxCachedBytes))
        {
            auto victim = m_availableBuffers.begin();
            BufferEntry entry = std::move(victim->second.back());
            victim->second.pop_back();
            if (victim->second.empty())
                m_availableBuffers.erase(victim);
            m_cachedBufferBytes -= BufferEstimateBytes(entry.key.desc);
            if (entry.buffer != nullptr)
                ++m_retiredBufferCount;
        }
    }

    void TransientResourcePool::Trim()
    {
        std::lock_guard lock(m_mutex);
        CollectCompletedLocked();
        TrimLocked();
    }

    void TransientResourcePool::Quarantine(std::string diagnostic)
    {
        std::lock_guard lock(m_mutex);
        m_quarantined = true;
        m_quarantineDiagnostic = std::move(diagnostic);

        for (auto& [_, bucket] : m_availableTextures)
            for (auto& entry : bucket)
                m_quarantinedTextures.push_back(std::move(entry));
        m_availableTextures.clear();
        for (auto& [_, bucket] : m_availableBuffers)
            for (auto& entry : bucket)
                m_quarantinedBuffers.push_back(std::move(entry));
        m_availableBuffers.clear();

        for (auto& entry : m_pendingTextures)
            m_quarantinedTextures.push_back(std::move(entry));
        m_pendingTextures.clear();
        for (auto& entry : m_pendingBuffers)
            m_quarantinedBuffers.push_back(std::move(entry));
        m_pendingBuffers.clear();

        m_cachedTextureBytes = 0u;
        m_cachedBufferBytes = 0u;
    }

    void TransientResourcePool::ClearQuarantine()
    {
        std::lock_guard lock(m_mutex);
        m_quarantined = false;
        m_quarantineDiagnostic.clear();
        // Quarantined objects are never re-admitted automatically; only Reset
        // drops them, and only once the device is known idle.
    }

    bool TransientResourcePool::IsQuarantined() const
    {
        std::lock_guard lock(m_mutex);
        return m_quarantined;
    }

    std::string TransientResourcePool::GetQuarantineDiagnostic() const
    {
        std::lock_guard lock(m_mutex);
        return m_quarantineDiagnostic;
    }

    void TransientResourcePool::Reset()
    {
        std::lock_guard lock(m_mutex);
        m_availableTextures.clear();
        m_availableBuffers.clear();
        m_pendingTextures.clear();
        m_pendingBuffers.clear();
        m_quarantinedTextures.clear();
        m_quarantinedBuffers.clear();
        m_cachedTextureBytes = 0u;
        m_cachedBufferBytes = 0u;
    }

    TransientResourcePoolStats TransientResourcePool::GetStats() const
    {
        std::lock_guard lock(m_mutex);
        TransientResourcePoolStats stats;
        for (const auto& [_, bucket] : m_availableTextures)
            stats.availableTextureCount += bucket.size();
        for (const auto& [_, bucket] : m_availableBuffers)
            stats.availableBufferCount += bucket.size();
        stats.pendingRetirementTextureCount = m_pendingTextures.size();
        stats.pendingRetirementBufferCount = m_pendingBuffers.size();
        stats.quarantinedCount = m_quarantinedTextures.size() + m_quarantinedBuffers.size();
        stats.cachedTextureBytes = m_cachedTextureBytes;
        stats.cachedBufferBytes = m_cachedBufferBytes;
        stats.createdTextureCount = m_createdTextureCount;
        stats.createdBufferCount = m_createdBufferCount;
        stats.reuseTextureCount = m_reuseTextureCount;
        stats.reuseBufferCount = m_reuseBufferCount;
        stats.retiredTextureCount = m_retiredTextureCount;
        stats.retiredBufferCount = m_retiredBufferCount;
        return stats;
    }

    size_t TransientResourcePool::GetLiveObjectCount() const
    {
        std::lock_guard lock(m_mutex);
        size_t count = m_pendingTextures.size() + m_pendingBuffers.size() +
            m_quarantinedTextures.size() + m_quarantinedBuffers.size();
        for (const auto& [_, bucket] : m_availableTextures)
            count += bucket.size();
        for (const auto& [_, bucket] : m_availableBuffers)
            count += bucket.size();
        return count;
    }
}
