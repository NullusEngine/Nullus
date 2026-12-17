#pragma once

#include "UI/UIDef.h"

#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace NLS::UI
{
    class UIElement;

    struct UIOverlayLayer
    {
        UIElement* content = nullptr;
        NLS::Maths::Rect rect{};
        uint64_t sortKey = 0u;
        bool modal = false;
        bool visible = true;
    };

    // Ordered overlay stack above the panel content. The canvas owns ordering and hit order only; content and input
    // semantics stay with the host that created the layer.
    class NLS_UI_API UIOverlayCanvas final
    {
    public:
        std::size_t AddLayer(UIElement& content, NLS::Maths::Rect rect, uint64_t sortKey = 0u, bool modal = false);
        bool RemoveLayer(std::size_t index);
        void Clear();

        void SetLayerVisible(std::size_t index, bool visible);
        void SetLayerRect(std::size_t index, NLS::Maths::Rect rect);

        [[nodiscard]] std::size_t GetLayerCount() const { return m_layers.size(); }
        [[nodiscard]] const UIOverlayLayer* GetLayer(std::size_t index) const;
        [[nodiscard]] UIOverlayLayer* GetLayer(std::size_t index);

        // Highest sort key first. A visible modal layer blocks every layer below it.
        [[nodiscard]] UIElement* HitTest(NLS::Maths::Vector2 point) const;
        [[nodiscard]] std::size_t GetTopmostIndex() const;

    private:
        std::vector<UIOverlayLayer> m_layers;
    };
}
