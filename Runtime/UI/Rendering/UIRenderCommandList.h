#pragma once

#include "UI/UIDef.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Rendering/UIRenderEffect.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace NLS::UI
{
    struct UIRenderAllocation
    {
        uint32_t page = 0u;
        uint32_t firstVertex = 0u;
        uint32_t vertexCount = 0u;
        uint32_t firstIndex = 0u;
        uint32_t indexCount = 0u;
    };

    struct UIRenderCommand
    {
        std::vector<UIDrawVertex> vertices;
        std::vector<uint32_t> indices;
        UIClipRect clip{};
        uint64_t textureId = 0u;
        uint32_t textureGeneration = 0u;
        uint64_t sortKey = 0u;
        uint32_t shaderInfoIndex = 0u;
        uint32_t clipTextureIndex = 0u;
        UIRenderEffect effect;
        UIRenderAllocation allocation{};
        // Stable key + content hash of the source batch. The retained manager uses both to decide whether the
        // command and its page allocation can survive into the next frame.
        uint64_t renderKey = 0u;
        uint64_t contentSignature = 0u;
        // Active mask stack for this command, or UIMaskStackNone. The layer/stack definitions live in the retained
        // snapshot (UIRenderTreeManager::GetMaskLayers/GetMaskStacks).
        uint32_t maskStackIndex = UIMaskStackNone;
        // Mask-write/clear markers. Non-zero stencilWriteRef draws the mask shape into stencil; stencilClear zeroes
        // the stencil over the command geometry. Both suppress colour writes in the overlay pipeline.
        uint32_t stencilWriteRef = 0u;
        bool stencilClear = false;
    };

    // CPU-side command stream. The renderer consumes commands in submission order; a command owns its geometry so a
    // producer can release the source snapshot immediately after Build.
    class NLS_UI_API UIRenderCommandList final
    {
    public:
        void Clear();
        void Add(UIRenderCommand command);
        [[nodiscard]] std::size_t GetCount() const { return m_commands.size(); }
        [[nodiscard]] const std::vector<UIRenderCommand>& GetCommands() const { return m_commands; }
        // Used by the retained manager to keep the previous frame's commands alive while it reassembles the list.
        [[nodiscard]] std::vector<UIRenderCommand> TakeCommands();
        void SetCommands(std::vector<UIRenderCommand> commands);
        [[nodiscard]] std::vector<UIRenderCommand>& MutableCommands() { return m_commands; }
        void Replay(const std::function<void(const UIRenderCommand&)>& visitor) const;

    private:
        std::vector<UIRenderCommand> m_commands;
    };
}
