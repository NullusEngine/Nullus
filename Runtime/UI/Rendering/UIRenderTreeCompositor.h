#pragma once

#include "UI/UIDef.h"
#include "UI/Rendering/UIRenderCommandList.h"

#include <cstdint>
#include <vector>

namespace NLS::UI
{
    struct UICompositorLayer
    {
        const UIRenderCommandList* commands = nullptr;
        float opacity = 1.0f;
        uint64_t sortKey = 0u;
        UIRenderEffect effect;
    };

    // Orders retained layers and folds layer opacity into the vertices. The effect pass (filters/shadows/backdrop)
    // is a later stage; this first slice fixes ordering and the exact input/output contract.
    class NLS_UI_API UIRenderTreeCompositor final
    {
    public:
        void Clear();
        void AddLayer(const UIRenderCommandList& commands, float opacity = 1.0f, uint64_t sortKey = 0u,
            UIRenderEffect effect = {});
        [[nodiscard]] std::size_t GetLayerCount() const { return m_layers.size(); }

        // Output is cleared first, then filled in stable sort-key order.
        void Compose(UIRenderCommandList& output) const;

    private:
        std::vector<UICompositorLayer> m_layers;
    };
}
