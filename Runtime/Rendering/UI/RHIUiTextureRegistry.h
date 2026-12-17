#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

#include "RenderDef.h"
#include "UI/Rendering/UiDrawDataSnapshot.h"

namespace NLS::Render
{
    class RHIBindingLayout;
    class RHIBindingSet;
    class RHITextureView;
    class RHIDevice;
    class RHISampler;
}

namespace NLS::Render
{
    // The draw-data snapshot, its texture id and the synchronization scope moved
    // to the shared UI core. The registry stays in Render because it owns GPU
    // bindings, so it names the core types explicitly.
    using NLS::UI::UiDrawDataSnapshot;
    using NLS::UI::UiDrawDataCopyDiagnostics;
    using NLS::UI::UiTextureId;
    using NLS::UI::UiTextureSynchronizationScope;
    struct NLS_RENDER_API RHIUiTextureRegistryEntry
    {
        UiTextureId id {};
        std::shared_ptr<RHITextureView> textureView;
        std::shared_ptr<RHIBindingSet> bindingSet;
        uint64_t bindingSetDeviceCacheIdentity = 0u;
        uint64_t lastUsedFrameId = 0u;
        UiTextureSynchronizationScope synchronizationScope =
            UiTextureSynchronizationScope::PreviousFrameOrStatic;
        bool releaseRequested = false;
        uint64_t safeToReleaseFrameId = 0u;
    };

    class NLS_RENDER_API RHIUiTextureRegistry
    {
    public:
        UiTextureId RegisterTextureView(
            const std::shared_ptr<RHITextureView>& textureView,
            UiTextureSynchronizationScope synchronizationScope);
        // Tests exact shared ownership identity and excludes entries pending retirement.
        [[nodiscard]] bool ContainsLiveTextureView(
            const std::shared_ptr<RHITextureView>& textureView) const;
        [[nodiscard]] bool ContainsSampledTextureIdentity(
            uint64_t textureIdentity,
            uint64_t frameId) const;
        [[nodiscard]] std::vector<uint64_t> CollectReferencedTextureIdentities(
            const UiDrawDataSnapshot& snapshot) const;
        // Pending snapshots may prepare bindings after the view was retired.
        // Use the snapshot's frame id, as with ResolveForFrame.
        [[nodiscard]] bool EnsureBindingSet(
            RHIDevice& device,
            const std::shared_ptr<RHIBindingLayout>& bindingLayout,
            const std::shared_ptr<RHISampler>& sampler,
            UiTextureId id,
            uint64_t frameId,
            std::string& errorMessage);
        void ReleaseTextureView(const std::shared_ptr<RHITextureView>& textureView, uint64_t frameId);
        void ReleaseRetiredTextureViewsUpTo(uint64_t completedFrameId);
        [[nodiscard]] std::optional<RHIUiTextureRegistryEntry> Resolve(UiTextureId id) const;
        [[nodiscard]] std::optional<RHIUiTextureRegistryEntry> ResolveForFrame(
            UiTextureId id,
            uint64_t frameId) const;

#if defined(NLS_ENABLE_TEST_HOOKS)
        [[nodiscard]] size_t GetEntryCountForTesting() const
        {
            std::lock_guard lock(m_mutex);
            return m_entries.size();
        }

        [[nodiscard]] size_t GetPendingRetiredEntryCountForTesting() const
        {
            std::lock_guard lock(m_mutex);
            return m_retiredEntryIdsByFrameId.size();
        }
#endif

    private:
        mutable std::mutex m_mutex;
        uint64_t m_nextId = 1u;
        std::unordered_map<uint64_t, RHIUiTextureRegistryEntry> m_entries;
        std::unordered_map<const RHITextureView*, uint64_t> m_liveViewToId;
        std::multimap<uint64_t, uint64_t> m_retiredEntryIdsByFrameId;
    };
}
