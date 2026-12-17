#pragma once

#include "UI/UIDef.h"
#include "UI/Layout/UICommon.h"

#include <Math/Rect.h>

#include <cstddef>
#include <string>
#include <vector>

namespace NLS::UI
{
    class UIElement;

    struct UIAccessibilityNode
    {
        UIElement* element = nullptr;
        UIAccessibilityRole role = UIAccessibilityRole::None;
        std::string label;
        std::string hint;
        NLS::Maths::Rect rect{};
        std::vector<std::size_t> children;
        std::size_t parent = static_cast<std::size_t>(-1);
    };

    // Flat, parent-linked snapshot of the accessible subtree. The bridge consumes this rather than walking live
    // elements, so a platform accessibility thread never dereferences the UI tree.
    class NLS_UI_API UIAccessibilityTree final
    {
    public:
        void Build(UIElement& root);
        void Clear();

        [[nodiscard]] std::size_t GetNodeCount() const { return m_nodes.size(); }
        [[nodiscard]] const std::vector<UIAccessibilityNode>& GetNodes() const { return m_nodes; }
        [[nodiscard]] const UIAccessibilityNode* GetNode(std::size_t index) const;

    private:
        std::size_t BuildElement(UIElement& element, std::size_t parent);

        std::vector<UIAccessibilityNode> m_nodes;
    };
}
