#include "Rendering/UI/RHIUiTextureRegistry.h"

#include <algorithm>

#include "Rendering/RHI/Core/RHIBinding.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIResource.h"

namespace NLS::Render
{
    using NLS::UI::UiDrawDataSnapshot;
    using NLS::UI::UiTextureId;
    using NLS::UI::UiTextureSynchronizationScope;
    namespace
    {
        bool HasResourceStateFlag(const ResourceState state, const ResourceState flag)
        {
            return (static_cast<uint32_t>(state) & static_cast<uint32_t>(flag)) != 0u;
        }

        bool IsPreviousFrameOrStaticTextureReadable(const std::shared_ptr<RHITextureView>& textureView)
        {
            if (textureView == nullptr || textureView->GetTexture() == nullptr)
                return false;

            return HasResourceStateFlag(textureView->GetTexture()->GetState(), ResourceState::ShaderRead);
        }

        bool IsEntrySampledForFrame(
            const RHIUiTextureRegistryEntry& entry,
            const UiTextureId id,
            const uint64_t frameId)
        {
            if (!id.IsValid() ||
                frameId == 0u ||
                entry.id.generation != id.generation ||
                entry.textureView == nullptr)
            {
                return false;
            }

            return !entry.releaseRequested || frameId <= entry.safeToReleaseFrameId;
        }

        uint64_t ResolveTextureIdentity(const RHIUiTextureRegistryEntry& entry)
        {
            if (entry.textureView == nullptr || entry.textureView->GetTexture() == nullptr)
                return 0u;

            return static_cast<uint64_t>(
                reinterpret_cast<std::uintptr_t>(entry.textureView->GetTexture().get()));
        }
    }

    UiTextureId RHIUiTextureRegistry::RegisterTextureView(
        const std::shared_ptr<RHITextureView>& textureView,
        const UiTextureSynchronizationScope synchronizationScope)
    {
        if (textureView == nullptr ||
            synchronizationScope != UiTextureSynchronizationScope::PreviousFrameOrStatic)
        {
            return {};
        }

        std::lock_guard lock(m_mutex);
        const auto liveViewKey = textureView.get();
        const auto liveEntry = m_liveViewToId.find(liveViewKey);
        if (liveEntry != m_liveViewToId.end())
        {
            const auto found = m_entries.find(liveEntry->second);
            if (found != m_entries.end() &&
                !found->second.releaseRequested &&
                found->second.textureView == textureView)
            {
                return found->second.id;
            }

            m_liveViewToId.erase(liveEntry);
        }

        // A live view was validated when first registered. Re-reading its resource state
        // here races render-thread RTV/SRV transitions for frame-varying view targets.
        if (!IsPreviousFrameOrStaticTextureReadable(textureView))
            return {};

        const UiTextureId id { m_nextId++, 1u };
        RHIUiTextureRegistryEntry entry;
        entry.id = id;
        entry.textureView = textureView;
        entry.synchronizationScope = synchronizationScope;
        m_entries.emplace(id.value, std::move(entry));
        m_liveViewToId.emplace(liveViewKey, id.value);
        return id;
    }

    bool RHIUiTextureRegistry::ContainsLiveTextureView(
        const std::shared_ptr<RHITextureView>& textureView) const
    {
        if (textureView == nullptr)
            return false;

        std::lock_guard lock(m_mutex);
        const auto liveEntry = m_liveViewToId.find(textureView.get());
        if (liveEntry == m_liveViewToId.end())
            return false;

        const auto found = m_entries.find(liveEntry->second);
        return found != m_entries.end() &&
            !found->second.releaseRequested &&
            found->second.textureView == textureView;
    }

    bool RHIUiTextureRegistry::ContainsSampledTextureIdentity(
        const uint64_t textureIdentity,
        const uint64_t frameId) const
    {
        if (textureIdentity == 0u)
            return false;

        std::lock_guard lock(m_mutex);
        return std::any_of(
            m_entries.begin(),
            m_entries.end(),
            [textureIdentity, frameId](const auto& entryPair)
            {
                const auto& entry = entryPair.second;
                if (ResolveTextureIdentity(entry) != textureIdentity)
                    return false;

                if (!entry.releaseRequested)
                    return true;

                return frameId != 0u && frameId <= entry.safeToReleaseFrameId;
            });
    }

    std::vector<uint64_t> RHIUiTextureRegistry::CollectReferencedTextureIdentities(
        const UiDrawDataSnapshot& snapshot) const
    {
        std::vector<uint64_t> identities;
        std::lock_guard lock(m_mutex);
        for (const auto& drawList : snapshot.drawLists)
        {
            for (const auto& command : drawList.commands)
            {
                if (!command.textureId.IsValid())
                    continue;

                const auto found = m_entries.find(command.textureId.value);
                if (found == m_entries.end() ||
                    !IsEntrySampledForFrame(
                        found->second,
                        command.textureId,
                        snapshot.frameId))
                {
                    continue;
                }

                const uint64_t identity = ResolveTextureIdentity(found->second);
                if (identity == 0u)
                    continue;
                if (std::find(identities.begin(), identities.end(), identity) == identities.end())
                    identities.push_back(identity);
            }
        }
        return identities;
    }

    bool RHIUiTextureRegistry::EnsureBindingSet(
        RHIDevice& device,
        const std::shared_ptr<RHIBindingLayout>& bindingLayout,
        const std::shared_ptr<RHISampler>& sampler,
        const UiTextureId id,
        const uint64_t frameId,
        std::string& errorMessage)
    {
        if (!id.IsValid())
            return true;

        if (bindingLayout == nullptr)
        {
            errorMessage = "UI texture binding layout is not prepared";
            return false;
        }

        if (sampler == nullptr)
        {
            errorMessage = "UI texture sampler is not prepared";
            return false;
        }

        std::lock_guard lock(m_mutex);
        const auto found = m_entries.find(id.value);
        if (found == m_entries.end() ||
            !IsEntrySampledForFrame(found->second, id, frameId))
        {
            return true;
        }

        // Transient preview images can be retired before the render thread
        // first prepares their UI snapshot. They still need a binding for
        // every pending frame allowed by ResolveForFrame's retirement boundary.
        auto& entry = found->second;
        const uint64_t deviceCacheIdentity = device.GetCacheIdentity();
        if (entry.bindingSet != nullptr &&
            entry.bindingSetDeviceCacheIdentity == deviceCacheIdentity)
            return true;

        entry.bindingSet.reset();
        entry.bindingSetDeviceCacheIdentity = 0u;

        RHIBindingSetDesc bindingSetDesc;
        bindingSetDesc.layout = bindingLayout;
        bindingSetDesc.debugName = "RHIUiTextureBindingSet";
        bindingSetDesc.entries.push_back({
            0u,
            BindingType::Texture,
            nullptr,
            0u,
            0u,
            0u,
            entry.textureView,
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
            sampler
        });

        entry.bindingSet = device.CreateBindingSet(bindingSetDesc);
        if (entry.bindingSet == nullptr)
        {
            errorMessage = "failed to create UI texture binding set";
            return false;
        }

        entry.bindingSetDeviceCacheIdentity = deviceCacheIdentity;
        return true;
    }

    void RHIUiTextureRegistry::ReleaseTextureView(
        const std::shared_ptr<RHITextureView>& textureView,
        const uint64_t frameId)
    {
        if (textureView == nullptr)
            return;

        std::lock_guard lock(m_mutex);
        const auto liveViewKey = textureView.get();
        const auto liveEntry = m_liveViewToId.find(liveViewKey);
        if (liveEntry == m_liveViewToId.end())
            return;

        const auto found = m_entries.find(liveEntry->second);
        m_liveViewToId.erase(liveEntry);
        if (found == m_entries.end())
            return;

        auto& entry = found->second;
        if (entry.textureView != textureView)
            return;

        entry.releaseRequested = true;
        entry.safeToReleaseFrameId = frameId;
        m_retiredEntryIdsByFrameId.emplace(frameId, entry.id.value);
    }

    void RHIUiTextureRegistry::ReleaseRetiredTextureViewsUpTo(const uint64_t completedFrameId)
    {
        std::lock_guard lock(m_mutex);
        for (auto retiredIt = m_retiredEntryIdsByFrameId.begin();
            retiredIt != m_retiredEntryIdsByFrameId.end() && retiredIt->first <= completedFrameId;)
        {
            const auto entryId = retiredIt->second;
            retiredIt = m_retiredEntryIdsByFrameId.erase(retiredIt);

            const auto found = m_entries.find(entryId);
            if (found == m_entries.end())
                continue;

            const auto& entry = found->second;
            if (entry.releaseRequested && entry.safeToReleaseFrameId <= completedFrameId)
            {
                m_entries.erase(found);
            }
        }
    }

    std::optional<RHIUiTextureRegistryEntry> RHIUiTextureRegistry::Resolve(const UiTextureId id) const
    {
        if (!id.IsValid())
            return std::nullopt;

        std::lock_guard lock(m_mutex);
        const auto found = m_entries.find(id.value);
        if (found == m_entries.end() ||
            found->second.id.generation != id.generation ||
            found->second.textureView == nullptr ||
            found->second.releaseRequested)
        {
            return std::nullopt;
        }
        return found->second;
    }

    std::optional<RHIUiTextureRegistryEntry> RHIUiTextureRegistry::ResolveForFrame(
        const UiTextureId id,
        const uint64_t frameId) const
    {
        if (!id.IsValid() || frameId == 0u)
            return std::nullopt;

        std::lock_guard lock(m_mutex);
        const auto found = m_entries.find(id.value);
        if (found == m_entries.end() || !IsEntrySampledForFrame(found->second, id, frameId))
            return std::nullopt;
        return found->second;
    }
}
