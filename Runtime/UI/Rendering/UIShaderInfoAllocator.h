#pragma once

#include "UI/UIDef.h"
#include "UI/Layout/UICommon.h"

#include <cstdint>
#include <vector>
#include <unordered_map>

namespace NLS::UI
{
    struct UIShaderInfo
    {
        // Row-major 2x3 affine transform: [xx xy tx; yx yy ty].
        float transform[6] { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
        float clip[4] {};
        float opacity = 1.0f;
    };

    // CPU-side store for transform/clip constants that a renderer uploads per draw instance. The allocator hands out
    // stable indices so an unchanged subtree can keep its slot across frames.
    class NLS_UI_API UIShaderInfoAllocator final
    {
    public:
        uint32_t Add(const UITransform2D& transform, const NLS::Maths::Rect& clip, float opacity);
        bool Update(uint32_t index, const UITransform2D& transform, const NLS::Maths::Rect& clip, float opacity);
        void Reset();

        [[nodiscard]] const UIShaderInfo* Get(uint32_t index) const;
        [[nodiscard]] std::size_t GetCount() const { return m_infos.size(); }
        [[nodiscard]] const std::vector<UIShaderInfo>& GetInfos() const { return m_infos; }

    private:
        static uint64_t Hash(const UIShaderInfo& info);
        static void Write(UIShaderInfo& target, const UITransform2D& transform,
            const NLS::Maths::Rect& clip, float opacity);

        std::vector<UIShaderInfo> m_infos;
        std::unordered_map<uint64_t, std::vector<uint32_t>> m_indexByHash;
    };
}
