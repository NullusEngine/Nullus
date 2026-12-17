#pragma once

#include "UI/Controls/NodeCanvas.h"
#include "UI/Core/UIElement.h"

#include "Controls/NodeCanvasElement.generated.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace NLS::UI
{
    // Retained element wrapper around the NodeCanvas controller, the same shape as
    // ListViewElement wraps ListView. The controller owns graph state, the view transform and
    // the drag/link gestures; it builds the frame tree (which owns the pointer listeners) for
    // the element's current size, and this wrapper adopts it and forwards edits back through
    // the callbacks the host installed. Rebuilding on geometry change keeps the frame matched
    // to the size the layout engine gave the element.
    CLASS(NLS_UI_API NodeCanvasElement final, ElementType("NodeCanvas")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new NodeCanvasElement(std::move(name), nodeGuid);
        }

        explicit NodeCanvasElement(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~NodeCanvasElement() override;

        NodeCanvasElement(const NodeCanvasElement&) = delete;
        NodeCanvasElement& operator=(const NodeCanvasElement&) = delete;

        // Reconciler/host sync from a declaration element.
        void Synchronize(const NodeCanvasElement& source);

        void SetGraph(std::vector<NodeCanvasNode> nodes, std::vector<NodeCanvasLink> links);
        [[nodiscard]] const std::vector<NodeCanvasNode>& GetNodes() const;
        [[nodiscard]] const std::vector<NodeCanvasLink>& GetLinks() const;
        void SetStyle(NodeCanvasStyle style);
        [[nodiscard]] const NodeCanvasStyle& GetStyle() const;
        void SetCallbacks(NodeCanvasCallbacks callbacks);

        void FitToContent(float padding = 48.0f);
        void FrameNodes(const std::vector<std::string>& nodeIds, float padding = 48.0f);
        void ResetView();

        [[nodiscard]] const std::string& GetSelectedNode() const;
        [[nodiscard]] std::optional<size_t> GetSelectedLink() const;
        void SetSelectedNode(std::string nodeId);
        void ClearSelection();

        void Rebuild();

    private:
        std::unique_ptr<NodeCanvas> m_canvas;
        NodeCanvasCallbacks m_callbacks{};
    };
}
