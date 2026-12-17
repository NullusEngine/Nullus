#pragma once

#include "UI/UIDef.h"
#include "UI/Rendering/UIRenderCommandList.h"
#include "UI/Rendering/UiDrawDataSnapshot.h"

#include <array>
#include <memory>
#include <vector>

namespace NLS::UI
{
    struct UIRenderCommandAdaptOptions
    {
        std::array<float, 2> whitePixelUv { 0.5f / 1024.0f, 0.5f / 1024.0f };
        uint64_t untexturedTextureId = 0u;
        uint32_t untexturedTextureGeneration = 0u;
    };

    // Builds presentation metadata without flattening the retained geometry. The content
    // signature covers the owned vertex/index data, so caret-only moves repaint too.
    NLS_UI_API std::shared_ptr<UiDrawDataSnapshot> BuildUIRenderCommandMetadata(
        const UIRenderCommandList& commands,
        NLS::Maths::Vector2 windowSize,
        NLS::Maths::Vector2 framebufferSize,
        uint64_t frameId,
        UiTextureId fontTexture = {});

    // Adapts an owned command list to the existing GPU snapshot type. The command list is the retained representation;
    // this adapter is the boundary to the current renderer, so a render backend can be replaced without changing the
    // tree/command producer.
    NLS_UI_API std::shared_ptr<UiDrawDataSnapshot> AdaptUIRenderCommands(
        const UIRenderCommandList& commands,
        const std::vector<UIDrawTextRun>& textRuns,
        uint64_t frameId,
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        float dpiScale,
        const UIRenderCommandAdaptOptions& options = {});
}
