#include "UI/Controls/NodeCanvasElement.h"

namespace NLS::UI
{
NodeCanvasElement::NodeCanvasElement(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::NodeCanvas, std::move(name), nodeGuid)
    , m_canvas(std::make_unique<NodeCanvas>())
{
    AddClass("node-canvas");
    SetInteractive(true);
    SetFocusable(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);

    AddEventCallback(UIEventClass::GeometryChanged, [this](EventBase&)
    {
        Rebuild();
    });
}

NodeCanvasElement::~NodeCanvasElement() = default;

void NodeCanvasElement::Synchronize(const NodeCanvasElement& source)
{
    if (this == &source)
        return;
    m_canvas->SetGraph(source.m_canvas->GetNodes(), source.m_canvas->GetLinks());
    m_canvas->SetStyle(source.m_canvas->GetStyle());
    m_canvas->View() = source.m_canvas->View();
    ClearSelection();
    if (!source.m_canvas->GetSelectedNode().empty())
        m_canvas->SetSelectedNode(source.m_canvas->GetSelectedNode());
    m_callbacks = source.m_callbacks;
    Rebuild();
}

void NodeCanvasElement::SetGraph(std::vector<NodeCanvasNode> nodes, std::vector<NodeCanvasLink> links)
{
    m_canvas->SetGraph(std::move(nodes), std::move(links));
    Rebuild();
}

const std::vector<NodeCanvasNode>& NodeCanvasElement::GetNodes() const
{
    return m_canvas->GetNodes();
}

const std::vector<NodeCanvasLink>& NodeCanvasElement::GetLinks() const
{
    return m_canvas->GetLinks();
}

void NodeCanvasElement::SetStyle(NodeCanvasStyle style)
{
    m_canvas->SetStyle(std::move(style));
    Rebuild();
}

const NodeCanvasStyle& NodeCanvasElement::GetStyle() const
{
    return m_canvas->GetStyle();
}

void NodeCanvasElement::SetCallbacks(NodeCanvasCallbacks callbacks)
{
    m_callbacks = std::move(callbacks);
    Rebuild();
}

void NodeCanvasElement::FitToContent(const float padding)
{
    { const auto r = GetLayoutRect(); m_canvas->FitToContent({ r.width, r.height }, padding); }
    Rebuild();
}

void NodeCanvasElement::FrameNodes(const std::vector<std::string>& nodeIds, const float padding)
{
    { const auto r = GetLayoutRect(); m_canvas->FrameNodes(nodeIds, { r.width, r.height }, padding); }
    Rebuild();
}

void NodeCanvasElement::ResetView()
{
    m_canvas->ResetView();
    Rebuild();
}

const std::string& NodeCanvasElement::GetSelectedNode() const
{
    return m_canvas->GetSelectedNode();
}

std::optional<size_t> NodeCanvasElement::GetSelectedLink() const
{
    return m_canvas->GetSelectedLink();
}

void NodeCanvasElement::SetSelectedNode(std::string nodeId)
{
    m_canvas->SetSelectedNode(std::move(nodeId));
    Rebuild();
}

void NodeCanvasElement::ClearSelection()
{
    m_canvas->ClearSelection();
    Rebuild();
}

void NodeCanvasElement::Rebuild()
{
    ClearChildren();
    const auto rect = GetLayoutRect();
    const Maths::Vector2 size{ rect.width, rect.height };
    if (size.x <= 0.0f || size.y <= 0.0f)
        return;
    if (auto root = m_canvas->Build(size, m_callbacks))
    {
        AddChild(std::move(root));
        MarkLayoutDirty();
        MarkPaintDirty();
    }
}
}
