#include "UI/Controls/NodeCanvas.h"

#include "UI/Controls/Label.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace NLS::UI
{
namespace
{
void Place(UIElement& element, NLS::Maths::Vector2 position, NLS::Maths::Vector2 size)
{
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.offsetMin = position;
    layout.size = size;
    layout.clipChildren = true;
    element.SetLayout(layout);
}

bool RectContains(const NLS::Maths::Rect& rect, const NLS::Maths::Vector2 point)
{
    return point.x >= rect.x && point.y >= rect.y &&
        point.x <= rect.x + rect.width && point.y <= rect.y + rect.height;
}

// The control-point distance a graph edge bends by, in screen pixels: half the horizontal span,
// clamped so short edges still curve and long ones do not balloon. Paint and hit testing sample
// the same curve, so they share this and BezierPointAt.
float EdgeControlOffset(const float spanX)
{
    return (std::clamp)(std::abs(spanX) * 0.5f, 32.0f, 96.0f);
}

NLS::Maths::Vector2 BezierPointAt(
    const NLS::Maths::Vector2& a, const NLS::Maths::Vector2& controlA,
    const NLS::Maths::Vector2& controlB, const NLS::Maths::Vector2& b, const float t)
{
    const float u = 1.0f - t;
    return {
        u * u * u * a.x + 3.0f * u * u * t * controlA.x + 3.0f * u * t * t * controlB.x + t * t * t * b.x,
        u * u * u * a.y + 3.0f * u * u * t * controlA.y + 3.0f * u * t * t * controlB.y + t * t * t * b.y,
    };
}

// The corners of a rounded rectangle as a convex point list, clockwise from the top-left arc.
std::vector<NLS::Maths::Vector2> RoundedRectPoints(
    const NLS::Maths::Vector2& topLeft, const NLS::Maths::Vector2& bottomRight, const float radius)
{
    const float r = (std::clamp)(radius, 0.0f,
        (std::min)(bottomRight.x - topLeft.x, bottomRight.y - topLeft.y) * 0.5f);
    std::vector<NLS::Maths::Vector2> points;
    if (r <= 0.0f)
    {
        points = { topLeft, { bottomRight.x, topLeft.y }, bottomRight, { topLeft.x, bottomRight.y } };
        return points;
    }
    constexpr int kCornerSegments = 4;
    constexpr float kPi = 3.14159265358979323846f;
    const auto arc = [&points, r, kCornerSegments, kPi](
        const float centreX, const float centreY, const float startAngle, const float endAngle)
    {
        for (int step = 0; step <= kCornerSegments; ++step)
        {
            const float angle = startAngle + (endAngle - startAngle) * static_cast<float>(step) / static_cast<float>(kCornerSegments);
            points.push_back({ centreX + r * std::cos(angle), centreY + r * std::sin(angle) });
        }
    };
    arc(topLeft.x + r, topLeft.y + r, kPi, kPi * 1.5f);
    arc(bottomRight.x - r, topLeft.y + r, kPi * 1.5f, kPi * 2.0f);
    arc(bottomRight.x - r, bottomRight.y - r, 0.0f, kPi * 0.5f);
    arc(topLeft.x + r, bottomRight.y - r, kPi * 0.5f, kPi);
    return points;
}

// A header band: the top corners follow the node's rounding, the bottom corners are square
// where the band meets the body.
std::vector<NLS::Maths::Vector2> RoundedTopRectPoints(
    const NLS::Maths::Vector2& topLeft, const NLS::Maths::Vector2& bottomRight, const float radius)
{
    const float r = (std::clamp)(radius, 0.0f,
        (std::min)(bottomRight.x - topLeft.x, bottomRight.y - topLeft.y) * 0.5f);
    std::vector<NLS::Maths::Vector2> points;
    if (r <= 0.0f)
    {
        points = { topLeft, { bottomRight.x, topLeft.y }, bottomRight, { topLeft.x, bottomRight.y } };
        return points;
    }
    constexpr int kCornerSegments = 4;
    constexpr float kPi = 3.14159265358979323846f;
    const auto arc = [&points, r, kCornerSegments, kPi](
        const float centreX, const float centreY, const float startAngle, const float endAngle)
    {
        for (int step = 0; step <= kCornerSegments; ++step)
        {
            const float angle = startAngle + (endAngle - startAngle) * static_cast<float>(step) / static_cast<float>(kCornerSegments);
            points.push_back({ centreX + r * std::cos(angle), centreY + r * std::sin(angle) });
        }
    };
    arc(topLeft.x + r, topLeft.y + r, kPi, kPi * 1.5f);
    arc(bottomRight.x - r, topLeft.y + r, kPi * 1.5f, kPi * 2.0f);
    points.push_back({ bottomRight.x, bottomRight.y });
    points.push_back({ topLeft.x, bottomRight.y });
    return points;
}

float DistanceToSegment(const NLS::Maths::Vector2 point, const NLS::Maths::Vector2 a, const NLS::Maths::Vector2 b)
{
    const NLS::Maths::Vector2 ab{ b.x - a.x, b.y - a.y };
    const NLS::Maths::Vector2 ap{ point.x - a.x, point.y - a.y };
    const float lengthSquared = ab.x * ab.x + ab.y * ab.y;
    if (lengthSquared <= 1e-6f)
        return std::sqrt(ap.x * ap.x + ap.y * ap.y);
    const float t = std::clamp((ap.x * ab.x + ap.y * ab.y) / lengthSquared, 0.0f, 1.0f);
    const NLS::Maths::Vector2 closest{ a.x + ab.x * t, a.y + ab.y * t };
    return std::sqrt((point.x - closest.x) * (point.x - closest.x) + (point.y - closest.y) * (point.y - closest.y));
}
}

NodeCanvas::NodeCanvas() = default;
NodeCanvas::~NodeCanvas() = default;

void NodeCanvas::SetGraph(std::vector<NodeCanvasNode> nodes, std::vector<NodeCanvasLink> links)
{
    if (m_drag == EDrag::Node || m_drag == EDrag::Link)
    {
        if (m_dragNode >= m_nodes.size() || m_dragNode >= nodes.size() || m_nodes[m_dragNode].id != nodes[m_dragNode].id)
            m_drag = EDrag::None;
        else if (m_drag == EDrag::Node)
            nodes[m_dragNode].position = m_nodes[m_dragNode].position;
        else
        {
            const auto& ports = m_dragOutput ? nodes[m_dragNode].outputs : nodes[m_dragNode].inputs;
            if (m_dragPort >= ports.size())
                m_drag = EDrag::None;
        }
    }
    m_nodes = std::move(nodes);
    m_links = std::move(links);

    // A selection that names a node the new graph does not have is dropped rather than kept as a dangling id a
    // caller would then search for on every rebuild.
    if (!m_selectedNode.empty())
    {
        const auto found = std::find_if(m_nodes.begin(), m_nodes.end(), [&](const NodeCanvasNode& node)
        {
            return node.id == m_selectedNode;
        });
        if (found == m_nodes.end())
            m_selectedNode.clear();
    }
    if (m_selectedLink && *m_selectedLink >= m_links.size())
        m_selectedLink.reset();
}

NLS::Maths::Rect NodeCanvas::NodeRect(const size_t nodeIndex) const
{
    const auto& node = m_nodes[nodeIndex];
    return { node.position.x, node.position.y, node.size.x, node.size.y };
}

std::optional<size_t> NodeCanvas::HitNode(const NLS::Maths::Vector2 canvasPosition) const
{
    // Last-first because a later node is painted over an earlier one, and a click must select the one it can see.
    for (size_t index = m_nodes.size(); index-- > 0u;)
        if (RectContains(NodeRect(index), canvasPosition))
            return index;
    return std::nullopt;
}

NLS::Maths::Vector2 NodeCanvas::PortPosition(const size_t nodeIndex, const size_t portIndex, const bool output) const
{
    const auto& node = m_nodes[nodeIndex];
    const auto& ports = output ? node.outputs : node.inputs;
    const float count = static_cast<float>((std::max)(ports.size(), size_t{ 1u }));
    const float y = node.position.y + m_style.headerHeight +
        (node.size.y - m_style.headerHeight) * (static_cast<float>(portIndex) + 1.0f) / (count + 1.0f);
    const float x = output ? node.position.x + node.size.x : node.position.x;
    return { x, y };
}

std::optional<NodeCanvasPortHit> NodeCanvas::HitPort(const NLS::Maths::Vector2 canvasPosition) const
{
    for (size_t nodeIndex = m_nodes.size(); nodeIndex-- > 0u;)
    {
        const auto& node = m_nodes[nodeIndex];
        for (size_t portIndex = 0u; portIndex < node.inputs.size(); ++portIndex)
        {
            const NLS::Maths::Vector2 point = PortPosition(nodeIndex, portIndex, false);
            const float dx = point.x - canvasPosition.x;
            const float dy = point.y - canvasPosition.y;
            if (dx * dx + dy * dy <= m_style.portHitRadius * m_style.portHitRadius)
                return NodeCanvasPortHit{ nodeIndex, portIndex, false };
        }
        for (size_t portIndex = 0u; portIndex < node.outputs.size(); ++portIndex)
        {
            const NLS::Maths::Vector2 point = PortPosition(nodeIndex, portIndex, true);
            const float dx = point.x - canvasPosition.x;
            const float dy = point.y - canvasPosition.y;
            if (dx * dx + dy * dy <= m_style.portHitRadius * m_style.portHitRadius)
                return NodeCanvasPortHit{ nodeIndex, portIndex, true };
        }
    }
    return std::nullopt;
}

std::optional<size_t> NodeCanvas::HitLink(const NLS::Maths::Vector2 canvasPosition, const float tolerance) const
{
    for (size_t index = 0u; index < m_links.size(); ++index)
    {
        const auto& link = m_links[index];
        const auto from = std::find_if(m_nodes.begin(), m_nodes.end(), [&](const NodeCanvasNode& node)
        {
            return node.id == link.fromNode;
        });
        const auto to = std::find_if(m_nodes.begin(), m_nodes.end(), [&](const NodeCanvasNode& node)
        {
            return node.id == link.toNode;
        });
        if (from == m_nodes.end() || to == m_nodes.end())
            continue;
        const auto fromPort = std::find_if(from->outputs.begin(), from->outputs.end(), [&](const NodeCanvasPort& port)
        {
            return port.id == link.fromPort;
        });
        const auto toPort = std::find_if(to->inputs.begin(), to->inputs.end(), [&](const NodeCanvasPort& port)
        {
            return port.id == link.toPort;
        });
        if (fromPort == from->outputs.end() || toPort == to->inputs.end())
            continue;
        const auto a = PortPosition(
            static_cast<size_t>(std::distance(m_nodes.begin(), from)),
            static_cast<size_t>(std::distance(from->outputs.begin(), fromPort)), true);
        const auto b = PortPosition(
            static_cast<size_t>(std::distance(m_nodes.begin(), to)),
            static_cast<size_t>(std::distance(to->inputs.begin(), toPort)), false);
        // Edges paint as curves, so hit testing measures against the curve the user sees --
        // sampled in screen space with the same control offset the paint uses, against a
        // tolerance converted from canvas units to screen pixels.
        const auto screenA = m_view.CanvasToScreen(a);
        const auto screenB = m_view.CanvasToScreen(b);
        const auto screenPoint = m_view.CanvasToScreen(canvasPosition);
        const float offset = EdgeControlOffset(screenB.x - screenA.x);
        const NLS::Maths::Vector2 controlA{ screenA.x + offset, screenA.y };
        const NLS::Maths::Vector2 controlB{ screenB.x - offset, screenB.y };
        float closest = std::numeric_limits<float>::max();
        NLS::Maths::Vector2 previous = screenA;
        for (int step = 1; step <= 16; ++step)
        {
            const auto point = BezierPointAt(screenA, controlA, controlB, screenB, static_cast<float>(step) / 16.0f);
            closest = (std::min)(closest, DistanceToSegment(screenPoint, previous, point));
            previous = point;
        }
        if (closest <= tolerance * m_view.zoom)
            return index;
    }
    return std::nullopt;
}

void NodeCanvas::SetSelectedNode(std::string nodeId)
{
    m_selectedNode = std::move(nodeId);
    m_selectedLink.reset();
}

void NodeCanvas::ClearSelection()
{
    m_selectedNode.clear();
    m_selectedLink.reset();
}

void NodeCanvas::ResetView()
{
    m_view.Reset();
}

void NodeCanvas::FrameNodes(const std::vector<std::string>& nodeIds, const NLS::Maths::Vector2 surfaceSize, const float padding)
{
    if (m_nodes.empty() || surfaceSize.x <= 0.0f || surfaceSize.y <= 0.0f)
        return;

    float left = std::numeric_limits<float>::max();
    float top = std::numeric_limits<float>::max();
    float right = -std::numeric_limits<float>::max();
    float bottom = -std::numeric_limits<float>::max();
    bool any = false;
    for (size_t index = 0u; index < m_nodes.size(); ++index)
    {
        const auto& node = m_nodes[index];
        if (!nodeIds.empty() && std::find(nodeIds.begin(), nodeIds.end(), node.id) == nodeIds.end())
            continue;
        const auto rect = NodeRect(index);
        left = (std::min)(left, rect.x);
        top = (std::min)(top, rect.y);
        right = (std::max)(right, rect.x + rect.width);
        bottom = (std::max)(bottom, rect.y + rect.height);
        any = true;
    }
    if (!any)
        return;

    const float contentWidth = (std::max)(right - left, 1.0f);
    const float contentHeight = (std::max)(bottom - top, 1.0f);
    const float availableWidth = (std::max)(surfaceSize.x - padding * 2.0f, 1.0f);
    const float availableHeight = (std::max)(surfaceSize.y - padding * 2.0f, 1.0f);
    const float zoom = (std::min)(availableWidth / contentWidth, availableHeight / contentHeight);
    m_view.zoom = std::clamp(zoom, CanvasView::kMinZoom, CanvasView::kMaxZoom);
    const float centreX = (left + right) * 0.5f;
    const float centreY = (top + bottom) * 0.5f;
    m_view.origin.x = centreX - surfaceSize.x * 0.5f / m_view.zoom;
    m_view.origin.y = centreY - surfaceSize.y * 0.5f / m_view.zoom;
}

void NodeCanvas::FitToContent(const NLS::Maths::Vector2 surfaceSize, const float padding)
{
    FrameNodes({}, surfaceSize, padding);
}

void NodeCanvas::EndDrag(const NLS::Maths::Vector2 canvasPosition, NodeCanvasCallbacks& callbacks)
{
    if (m_drag == EDrag::Node && m_dragNode < m_nodes.size())
    {
        if (callbacks.onNodeMoved)
            callbacks.onNodeMoved(m_nodes[m_dragNode].id, m_nodes[m_dragNode].position);
    }
    else if (m_drag == EDrag::Link)
    {
        const auto hit = HitPort(canvasPosition);
        if (hit && hit->output != m_dragOutput && hit->node != m_dragNode)
        {
            const auto& sourceNode = m_nodes[m_dragNode];
            const auto& targetNode = m_nodes[hit->node];
            NodeCanvasLink link;
            link.fromNode = m_dragOutput ? sourceNode.id : targetNode.id;
            link.fromPort = m_dragOutput ? sourceNode.outputs[m_dragPort].id : targetNode.outputs[hit->port].id;
            link.toNode = m_dragOutput ? targetNode.id : sourceNode.id;
            link.toPort = m_dragOutput ? targetNode.inputs[hit->port].id : sourceNode.inputs[m_dragPort].id;
            if (callbacks.onLinkCreated)
                callbacks.onLinkCreated(link);
        }
    }
    m_drag = EDrag::None;
    m_dragCurrent = canvasPosition;
}

void NodeCanvas::UpdateVisuals(UIElement& root, const NLS::Maths::Vector2 surfaceSize) const
{
    auto overlay = std::make_unique<Shape>("graph-overlay");
    Place(*overlay, { 0.0f, 0.0f }, surfaceSize);
    overlay->SetInteractive(false);

    // Grid: dots every `gridStep` canvas units, culled to the surface, as graph canvas
    // draws them. Dots rather than full lines keep the background quiet behind the nodes, and
    // the step guard stops a zoomed-out view spending its batches on a dot per point.
    const float step = m_style.gridStep * m_view.zoom;
    if (step >= 6.0f)
    {
        const float startX = std::fmod(-m_view.origin.x * m_view.zoom, step);
        const float startY = std::fmod(-m_view.origin.y * m_view.zoom, step);
        for (float x = startX; x <= surfaceSize.x; x += step)
            for (float y = startY; y <= surfaceSize.y; y += step)
                overlay->AddShapeCircle({ x, y }, 1.0f, m_style.grid, 6u);
    }

    const auto portScreen = [&](const NLS::Maths::Vector2 canvas) { return m_view.CanvasToScreen(canvas); };
    std::vector<std::unique_ptr<UIElement>> visuals(1u);

    for (size_t index = 0u; index < m_nodes.size(); ++index)
    {
        const auto& node = m_nodes[index];
        const auto rect = NodeRect(index);
        if (!m_view.IsVisible(rect, surfaceSize) && !(m_drag == EDrag::Node && m_dragNode == index))
            continue;

        const auto topLeft = m_view.CanvasToScreen(node.position);
        const auto bottomRight = m_view.CanvasToScreen({ node.position.x + node.size.x, node.position.y + node.size.y });
        const float width = bottomRight.x - topLeft.x;
        const float height = bottomRight.y - topLeft.y;
        const bool selected = !m_selectedNode.empty() && m_selectedNode == node.id;
        const float cornerRadius = m_style.cornerRadius * m_view.zoom;
        const auto nodePoints = RoundedRectPoints(topLeft, bottomRight, cornerRadius);
        overlay->AddShapePolygon(
            nodePoints,
            selected ? m_style.nodeSelectedFill : m_style.nodeFill);
        auto borderPoints = nodePoints;
        borderPoints.push_back(nodePoints.front());
        overlay->AddShapePolyline(
            borderPoints,
            selected ? 2.0f : 1.0f, selected ? m_style.selectedBorder : m_style.border);
        const float headerBottom = topLeft.y + m_style.headerHeight * m_view.zoom;
        // The header is a tinted band across the node's top, as graph nodes carry it,
        // not a rule line under the title.
        overlay->AddShapePolygon(
            RoundedTopRectPoints(topLeft, { bottomRight.x, headerBottom }, cornerRadius),
            NLS::Maths::Color{ node.accent.r, node.accent.g, node.accent.b, node.accent.a * 0.35f });

        const float portScreenRadius = m_style.portRadius * m_view.zoom;
        for (size_t port = 0u; port < node.inputs.size(); ++port)
        {
            const auto centre = portScreen(PortPosition(index, port, false));
            overlay->AddShapeCircle(centre, portScreenRadius, node.accent);
            if (portScreenRadius > 1.5f)
                overlay->AddShapeCircle(centre, portScreenRadius - 1.5f, m_style.background);
        }
        for (size_t port = 0u; port < node.outputs.size(); ++port)
        {
            const auto centre = portScreen(PortPosition(index, port, true));
            overlay->AddShapeCircle(centre, portScreenRadius, node.accent);
            if (portScreenRadius > 1.5f)
                overlay->AddShapeCircle(centre, portScreenRadius - 1.5f, m_style.background);
        }

        if (width < 24.0f || height < 16.0f)
            continue;

        auto title = std::make_unique<Label>("title/" + node.id);
        title->SetText(node.title.empty() ? node.id : node.title);
        Place(*title, { topLeft.x + 6.0f, topLeft.y + 3.0f },
            { (std::max)(width - 12.0f, 1.0f), (std::max)(m_style.headerHeight * m_view.zoom, 1.0f) });
        visuals.push_back(std::move(title));

        // Port labels sit beside their ports, as a graph node's pins are captioned:
        // inputs read left-to-right from the port, outputs right-align toward theirs.
        const float portLabelHeight = (std::max)(14.0f * m_view.zoom, 1.0f);
        for (size_t port = 0u; port < node.inputs.size(); ++port)
        {
            if (node.inputs[port].label.empty())
                continue;
            const auto centre = portScreen(PortPosition(index, port, false));
            auto caption = std::make_unique<Label>("port-in/" + node.id + "/" + node.inputs[port].id);
            caption->SetText(node.inputs[port].label);
            const float captionX = centre.x + portScreenRadius + 4.0f;
            Place(*caption,
                { captionX, centre.y - portLabelHeight * 0.5f },
                { (std::max)(bottomRight.x - captionX - 4.0f, 1.0f), portLabelHeight });
            visuals.push_back(std::move(caption));
        }
        for (size_t port = 0u; port < node.outputs.size(); ++port)
        {
            if (node.outputs[port].label.empty())
                continue;
            const auto centre = portScreen(PortPosition(index, port, true));
            auto caption = std::make_unique<Label>("port-out/" + node.id + "/" + node.outputs[port].id);
            caption->SetText(node.outputs[port].label);
            auto captionStyle = caption->GetStyle();
            captionStyle.textAlign = UITextAlign::Right;
            caption->SetStyle(captionStyle);
            const float captionRight = centre.x - portScreenRadius - 4.0f;
            Place(*caption,
                { topLeft.x + 4.0f, centre.y - portLabelHeight * 0.5f },
                { (std::max)(captionRight - topLeft.x - 4.0f, 1.0f), portLabelHeight });
            visuals.push_back(std::move(caption));
        }
    }

    for (size_t index = 0u; index < m_links.size(); ++index)
    {
        const auto& link = m_links[index];
        const auto from = std::find_if(m_nodes.begin(), m_nodes.end(), [&](const NodeCanvasNode& node)
        {
            return node.id == link.fromNode;
        });
        const auto to = std::find_if(m_nodes.begin(), m_nodes.end(), [&](const NodeCanvasNode& node)
        {
            return node.id == link.toNode;
        });
        if (from == m_nodes.end() || to == m_nodes.end())
            continue;
        const auto fromPort = std::find_if(from->outputs.begin(), from->outputs.end(), [&](const NodeCanvasPort& port)
        {
            return port.id == link.fromPort;
        });
        const auto toPort = std::find_if(to->inputs.begin(), to->inputs.end(), [&](const NodeCanvasPort& port)
        {
            return port.id == link.toPort;
        });
        if (fromPort == from->outputs.end() || toPort == to->inputs.end())
            continue;
        const auto a = portScreen(PortPosition(
            static_cast<size_t>(std::distance(m_nodes.begin(), from)),
            static_cast<size_t>(std::distance(from->outputs.begin(), fromPort)), true));
        const auto b = portScreen(PortPosition(
            static_cast<size_t>(std::distance(m_nodes.begin(), to)),
            static_cast<size_t>(std::distance(to->inputs.begin(), toPort)), false));
        const bool selected = m_selectedLink && *m_selectedLink == index;
        // Edges curve between ports with horizontal control offsets, the GraphView routing:
        // a straight chord between offset ports cuts across the nodes it should bow around.
        const float controlOffset = EdgeControlOffset(b.x - a.x);
        overlay->AddShapeBezier(
            a, { a.x + controlOffset, a.y }, { b.x - controlOffset, b.y }, b,
            selected ? 3.0f : m_style.edgeWidth,
            selected ? m_style.linkSelected : m_style.link);
    }

    if (m_drag == EDrag::Link && m_dragNode < m_nodes.size())
    {
        const auto from = portScreen(PortPosition(m_dragNode, m_dragPort, m_dragOutput));
        const auto to = m_view.CanvasToScreen(m_dragCurrent);
        const float controlOffset = EdgeControlOffset(to.x - from.x);
        // A drag started from an input port draws back toward the pointer; the bend follows the
        // port's own side so the provisional edge leaves the node the way a finished one will.
        const float fromOffset = m_dragOutput ? controlOffset : -controlOffset;
        const float toOffset = m_dragOutput ? -controlOffset : controlOffset;
        overlay->AddShapeBezier(
            from, { from.x + fromOffset, from.y }, { to.x + toOffset, to.y }, to,
            m_style.edgeWidth, m_style.ghost);
    }

    visuals.front() = std::move(overlay);
    for (auto& visual : visuals)
        visual->SetPickingMode(UIPickingMode::Ignore);
    root.SetChildren(std::move(visuals));
}

std::unique_ptr<UIElement> NodeCanvas::Build(const NLS::Maths::Vector2 surfaceSize, NodeCanvasCallbacks callbacks)
{
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "graph-surface");
    Place(*root, {0.0f, 0.0f}, surfaceSize);
    root->SetBackgroundColor(m_style.background);
    root->SetInteractive(true);

    UpdateVisuals(*root, surfaceSize);

    const auto refresh = [this, surfaceSize](UIEvent& event)
    {
        event.StopPropagation();
        if (event.currentTarget)
            UpdateVisuals(*event.currentTarget, surfaceSize);
    };
    root->AddEventListener(UIEventType::PointerDown, [this, callbacks, refresh](UIEvent& event) mutable
                           {
        event.requestPointerCapture = true;
        const auto canvas = m_view.ScreenToCanvas(event.position);
        if (const auto port = HitPort(canvas))
        {
            m_drag = EDrag::Link;
            m_dragNode = port->node;
            m_dragPort = port->port;
            m_dragOutput = port->output;
            m_dragCurrent = canvas;
            refresh(event);
            return;
        }
        if (const auto node = HitNode(canvas))
        {
            m_drag = EDrag::Node;
            m_dragNode = *node;
            m_dragOffset = { m_nodes[*node].position.x - canvas.x, m_nodes[*node].position.y - canvas.y };
            m_dragCurrent = canvas;
            SetSelectedNode(m_nodes[*node].id);
            if (callbacks.onNodeSelected)
                callbacks.onNodeSelected(m_nodes[*node].id);
            refresh(event);
            return;
        }
        if (const auto link = HitLink(canvas, 6.0f / (std::max)(m_view.zoom, 1e-3f)))
        {
            m_selectedLink = *link;
            m_selectedNode.clear();
            refresh(event);
            return;
        }
        m_drag = EDrag::Pan;
        m_lastScreenPosition = event.position;
        m_dragCurrent = canvas;
        ClearSelection();
        if (callbacks.onBackgroundSelected)
            callbacks.onBackgroundSelected(canvas);
        refresh(event);
    });

    root->AddEventListener(UIEventType::PointerMove, [this, refresh](UIEvent& event)
                           {
        if (m_drag == EDrag::None)
            return;
        if (m_drag == EDrag::Pan)
        {
            m_view.Pan({ event.position.x - m_lastScreenPosition.x, event.position.y - m_lastScreenPosition.y });
            m_lastScreenPosition = event.position;
            m_dragCurrent = m_view.ScreenToCanvas(event.position);
            refresh(event);
            return;
        }
        const auto canvas = m_view.ScreenToCanvas(event.position);
        m_dragCurrent = canvas;
        if (m_drag == EDrag::Node && m_dragNode < m_nodes.size())
            m_nodes[m_dragNode].position = { canvas.x + m_dragOffset.x, canvas.y + m_dragOffset.y };
        refresh(event);
    });

    root->AddEventListener(UIEventType::PointerUp, [this, callbacks, refresh](UIEvent& event) mutable
                           {
        if (m_drag == EDrag::None)
            return;
        const auto canvas = m_view.ScreenToCanvas(event.position);
        m_dragCurrent = canvas;
        NodeCanvasCallbacks local = callbacks;
        EndDrag(canvas, local);
        refresh(event);
    });

    root->AddEventListener(UIEventType::PointerCancel, [this, refresh](UIEvent& event)
                           {
        m_drag = EDrag::None;
        refresh(event);
    });

    root->AddEventListener(UIEventType::Scroll, [this, refresh](UIEvent& event)
                           {
        m_view.ZoomAt(event.position, std::pow(1.15f, -event.wheel));
        refresh(event);
    });

    root->AddEventListener(UIEventType::ContextMenu, [this, refresh](UIEvent& event)
                           {
        const auto canvas = m_view.ScreenToCanvas(event.position);
        if (const auto link = HitLink(canvas, 6.0f / (std::max)(m_view.zoom, 1e-3f)))
        {
            m_selectedLink = *link;
            m_selectedNode.clear();
        }
        else
        {
            ClearSelection();
        }
        refresh(event);
    });

    root->AddEventListener(UIEventType::KeyDown, [this, callbacks, refresh](UIEvent& event) mutable
                           {
        if ((event.keyCode == 46u || event.keyCode == 8u) && m_selectedLink)
        {
            NodeCanvasCallbacks local = callbacks;
            if (local.onLinkDeleted)
                local.onLinkDeleted(*m_selectedLink);
            m_selectedLink.reset();
            refresh(event);
        }
    });

    return root;
}
} // namespace NLS::UI
