#pragma once

#include "UI/UIDef.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Rendering/UIRenderCommandList.h"
#include "UI/Rendering/UIRenderDevice.h"
#include "UI/Rendering/UIShaderInfoAllocator.h"
#include "UI/Rendering/UIRenderClipTexture.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace NLS::UI
{
    // Turns a producer snapshot into an owned command stream and keeps the result until the source changes. The
    // render stage is a separate call, mirroring the repaint/render split: ProcessChanges updates the stream, Render
    // replays it.
    class NLS_UI_API UIRenderTreeManager final
    {
    public:
        bool SetSnapshot(const UIDrawSnapshot& snapshot);
        bool ProcessChanges();
        void Render(const std::function<void(const UIRenderCommand&)>& visitor) const;
        void Invalidate();

        [[nodiscard]] uint64_t GetFrameId() const { return m_frameId; }
        [[nodiscard]] uint32_t GetVersion() const { return m_version; }
        [[nodiscard]] std::size_t GetCommandCount() const { return m_commands.GetCount(); }
        // How many commands kept their previous geometry/page allocation and how many were rebuilt in the last
        // ProcessChanges. A static panel is all reuse; an animating one moves between the two.
        [[nodiscard]] uint32_t GetReusedCommandCount() const { return m_lastReusedCommands; }
        [[nodiscard]] uint32_t GetRebuiltCommandCount() const { return m_lastRebuiltCommands; }
        [[nodiscard]] const std::vector<UIDrawTextRun>& GetTextRuns() const { return m_textRuns; }
        // The mask layers/stacks of the source snapshot. Batches and text runs index these; the GPU stencil pass is the
        // consumer of the pair.
        [[nodiscard]] const std::vector<UIDrawMaskLayer>& GetMaskLayers() const { return m_source.maskLayers; }
        [[nodiscard]] const std::vector<UIDrawMaskStack>& GetMaskStacks() const { return m_source.maskStacks; }
        [[nodiscard]] const UIRenderCommandList& GetCommands() const { return m_commands; }
        [[nodiscard]] UIRenderDevice& GetDevice() { return m_device; }
        [[nodiscard]] const UIRenderDevice& GetDevice() const { return m_device; }
        [[nodiscard]] const UIShaderInfoAllocator& GetShaderInfos() const { return m_shaderInfos; }
        [[nodiscard]] const UIRenderClipTexture& GetClipTexture() const { return m_clipTexture; }

    private:
        void Rebuild();
        // Rebuilds the device pages from the live commands when the append-only allocator has accumulated too much
        // garbage. The command objects keep their geometry; only the page layout and shader/clip indices are reset.
        void Compact();
        [[nodiscard]] bool ShouldCompact() const;

        UIDrawSnapshot m_source;
        UIRenderCommandList m_commands;
        std::vector<UIDrawTextRun> m_textRuns;
        UIRenderDevice m_device;
        UIShaderInfoAllocator m_shaderInfos;
        UIRenderClipTexture m_clipTexture;
        uint64_t m_frameId = 0u;
        // Signature of the source snapshot, excluding its frame id. A panel that re-emits the same tree every frame
        // has a different frame id but the same content; matching this lets the owned command stream survive instead
        // of being copied and rebuilt for nothing.
        uint64_t m_contentSignature = 0u;
        uint32_t m_version = 0u;
        bool m_dirty = false;
        bool m_built = false;
        // Set by Invalidate so the next rebuild discards the command cache and page contents instead of reusing
        // geometry that may point at a resource which has changed.
        bool m_forceFullRebuild = false;
        // Append-only pages accumulate the old ranges of changed commands; these counters decide when to compact.
        uint64_t m_liveVertices = 0u;
        uint64_t m_liveIndices = 0u;
        uint64_t m_garbageVertices = 0u;
        uint64_t m_garbageIndices = 0u;
        uint32_t m_lastReusedCommands = 0u;
        uint32_t m_lastRebuiltCommands = 0u;
    };
}
