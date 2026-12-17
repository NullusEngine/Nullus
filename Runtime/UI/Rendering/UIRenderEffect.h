#pragma once

#include <cstdint>

namespace NLS::UI
{
    enum class UIRenderEffectType : uint8_t
    {
        None,
        Blur,
        DropShadow,
        Backdrop
    };

    // A post-composite effect requested by an element subtree. The renderer resolves
    // it into the offscreen overlay pass; parameters travel with the draw batches so
    // the command stream does not need a second side table.
    struct UIRenderEffect
    {
        UIRenderEffectType type = UIRenderEffectType::None;
        float radius = 0.0f;
        float offsetX = 0.0f;
        float offsetY = 0.0f;
        float color[4] { 0.0f, 0.0f, 0.0f, 1.0f };
    };
}
