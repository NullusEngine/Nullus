#pragma once

#include <UI/Controls/Shape.h>
#include <UI/Core/UIElement.h>
#include <UI/Layout/CanvasInteraction.h>
#include <UI/Layout/CanvasView.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace NLS::UI
{
struct NodeCanvasPort
{
    std::string id;
    std::string label;
};

struct NodeCanvasNode
{
    std::string id;
    std::string title;
    NLS::Maths::Vector2 position{};
    NLS::Maths::Vector2 size{ 190.0f, 96.0f };
    std::vector<NodeCanvasPort> inputs;
    std::vector<NodeCanvasPort> outputs;
    NLS::Maths::Color accent{ 0.35f, 0.55f, 0.85f, 1.0f };
    bool selected = false;
};

struct NodeCanvasLink
{
    std::string fromNode;
    std::string fromPort;
    std::string toNode;
    std::string toPort;
};

struct NodeCanvasStyle
{
    float headerHeight = 26.0f;
    float portRadius = 5.0f;
    float portHitRadius = 9.0f;
    float edgeWidth = 2.0f;
    float gridStep = 40.0f;
    // Node corner radius in canvas units; graph nodes are rounded, not square boxes.
    float cornerRadius = 8.0f;
    // shader-graph canvas: near-black background with a dot grid, neutral node fills,
    // and selection shown by a blue outline rather than a recoloured node.
    NLS::Maths::Color background{ 0.118f, 0.118f, 0.118f, 1.0f };
    NLS::Maths::Color grid{ 0.20f, 0.20f, 0.20f, 0.85f };
    NLS::Maths::Color nodeFill{ 0.165f, 0.165f, 0.165f, 1.0f };
    NLS::Maths::Color nodeSelectedFill{ 0.165f, 0.165f, 0.165f, 1.0f };
    NLS::Maths::Color selectedBorder{ 0.29f, 0.56f, 0.85f, 1.0f };
    NLS::Maths::Color border{ 0.28f, 0.28f, 0.28f, 1.0f };
    NLS::Maths::Color link{ 0.62f, 0.68f, 0.78f, 1.0f };
    NLS::Maths::Color linkSelected{ 0.75f, 0.85f, 1.0f, 1.0f };
    NLS::Maths::Color ghost{ 0.90f, 0.90f, 0.90f, 1.0f };
};

// One port resolved from a canvas-space point. `output` says which side it is on; `index` is the port's position in
// that side's vector, which is what a link needs to address.
struct NodeCanvasPortHit
{
    size_t node = 0u;
    size_t port = 0u;
    bool output = false;
};

struct NodeCanvasCallbacks
{
    std::function<void(const std::string& nodeId, NLS::Maths::Vector2 position)> onNodeMoved;
    std::function<void(const NodeCanvasLink& link)> onLinkCreated;
    std::function<void(size_t linkIndex)> onLinkDeleted;
    std::function<void(const std::string& nodeId)> onNodeSelected;
    std::function<void(NLS::Maths::Vector2 canvasPosition)> onBackgroundSelected;
};

/// @brief Creates retained node graphs and updates their visual children during canvas gestures.
class NLS_UI_API NodeCanvas final
{
public:
    NodeCanvas();
    ~NodeCanvas();

    NodeCanvas(const NodeCanvas&) = delete;
    NodeCanvas& operator=(const NodeCanvas&) = delete;

    void SetGraph(std::vector<NodeCanvasNode> nodes, std::vector<NodeCanvasLink> links);
    [[nodiscard]] const std::vector<NodeCanvasNode>& GetNodes() const { return m_nodes; }
    [[nodiscard]] const std::vector<NodeCanvasLink>& GetLinks() const { return m_links; }
    void SetNodes(std::vector<NodeCanvasNode> nodes) { m_nodes = std::move(nodes); }
    void SetLinks(std::vector<NodeCanvasLink> links) { m_links = std::move(links); }

    void SetStyle(NodeCanvasStyle style) { m_style = style; }
    [[nodiscard]] const NodeCanvasStyle& GetStyle() const { return m_style; }

    [[nodiscard]] CanvasView& View() { return m_view; }
    [[nodiscard]] const CanvasView& View() const { return m_view; }

    // Puts the visible content in the middle of the surface. A graph opened for the first time has no useful
    // remembered view, so a caller fits it once instead of asking the user to hunt for nodes.
    void FitToContent(NLS::Maths::Vector2 surfaceSize, float padding = 48.0f);
    void FrameNodes(const std::vector<std::string>& nodeIds, NLS::Maths::Vector2 surfaceSize, float padding = 48.0f);
    void ResetView();

    // Canvas-space hit testing, exposed because a test can check the mapping without synthesising pointer events.
    [[nodiscard]] std::optional<size_t> HitNode(NLS::Maths::Vector2 canvasPosition) const;
    [[nodiscard]] std::optional<NodeCanvasPortHit> HitPort(NLS::Maths::Vector2 canvasPosition) const;
    [[nodiscard]] std::optional<size_t> HitLink(NLS::Maths::Vector2 canvasPosition, float tolerance) const;
    [[nodiscard]] NLS::Maths::Vector2 PortPosition(size_t nodeIndex, size_t portIndex, bool output) const;

    [[nodiscard]] const std::string& GetSelectedNode() const { return m_selectedNode; }
    [[nodiscard]] std::optional<size_t> GetSelectedLink() const { return m_selectedLink; }
    void SetSelectedNode(std::string nodeId);
    void ClearSelection();

    /**
     * @brief Create an interactive surface backed by this canvas.
     * @param surfaceSize Available size in UI points.
     * @param callbacks Document operations performed when a gesture commits.
     * @return A surface whose pointer capture survives visual updates.
     * @note This canvas must outlive the returned surface.
     */
    [[nodiscard]] std::unique_ptr<UIElement> Build(NLS::Maths::Vector2 surfaceSize, NodeCanvasCallbacks callbacks);

private:
    enum class EDrag : uint8_t
    {
        None,
        Pan,
        Node,
        Link
    };

    void UpdateVisuals(UIElement& root, NLS::Maths::Vector2 surfaceSize) const;
    void EndDrag(NLS::Maths::Vector2 canvasPosition, NodeCanvasCallbacks& callbacks);
    [[nodiscard]] NLS::Maths::Rect NodeRect(size_t nodeIndex) const;

    std::vector<NodeCanvasNode> m_nodes;
    std::vector<NodeCanvasLink> m_links;
    NodeCanvasStyle m_style{};
    CanvasView m_view{};
    CanvasInteraction m_interaction{};

    EDrag m_drag = EDrag::None;
    size_t m_dragNode = 0u;
    NLS::Maths::Vector2 m_dragOffset{};
    NLS::Maths::Vector2 m_dragCurrent{};
    NLS::Maths::Vector2 m_lastScreenPosition{};
    bool m_dragOutput = false;
    size_t m_dragPort = 0u;
    std::string m_selectedNode;
    std::optional<size_t> m_selectedLink;
};
} // namespace NLS::UI
