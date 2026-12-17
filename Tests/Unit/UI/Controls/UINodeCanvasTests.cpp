#include <gtest/gtest.h>

#include "UI/Controls/NodeCanvas.h"

#include <algorithm>
#include <cmath>

using namespace NLS;
using namespace NLS::UI;

namespace
{
NodeCanvasNode MakeNode(std::string id, float x, float y, size_t inputs = 1u, size_t outputs = 1u)
{
    NodeCanvasNode node;
    node.id = std::move(id);
    node.title = node.id;
    node.position = { x, y };
    for (size_t index = 0u; index < inputs; ++index)
        node.inputs.push_back({ "in" + std::to_string(index), "in" });
    for (size_t index = 0u; index < outputs; ++index)
        node.outputs.push_back({ "out" + std::to_string(index), "out" });
    return node;
}
}

TEST(NodeCanvasTests, HitNodeUsesCanvasCoordinatesAndLastNodeWins)
{
    NodeCanvas canvas;
    canvas.SetGraph({ MakeNode("a", 10.0f, 20.0f), MakeNode("b", 40.0f, 20.0f) }, {});
    EXPECT_EQ(canvas.HitNode({ 12.0f, 25.0f }).value(), 0u);
    EXPECT_EQ(canvas.HitNode({ 45.0f, 25.0f }).value(), 1u);
    EXPECT_FALSE(canvas.HitNode({ 400.0f, 400.0f }).has_value());
}

TEST(NodeCanvasTests, HitNodeFollowsTheViewMapping)
{
    NodeCanvas canvas;
    canvas.SetGraph({ MakeNode("a", 10.0f, 20.0f) }, {});
    canvas.View().zoom = 2.0f;
    canvas.View().origin = { 10.0f, 20.0f };
    // The node starts at the surface origin once the view is panned onto it, so a canvas hit at its own position
    // still lands on the node; the screen point is what changed.
    EXPECT_TRUE(canvas.HitNode({ 11.0f, 21.0f }).has_value());
    EXPECT_EQ(canvas.View().CanvasToScreen({ 10.0f, 20.0f }).x, 0.0f);
}

TEST(NodeCanvasTests, PortHitDistinguishesInputsFromOutputs)
{
    NodeCanvas canvas;
    canvas.SetGraph({ MakeNode("a", 0.0f, 0.0f) }, {});
    const auto input = canvas.PortPosition(0u, 0u, false);
    const auto output = canvas.PortPosition(0u, 0u, true);
    const auto hitInput = canvas.HitPort(input);
    ASSERT_TRUE(hitInput.has_value());
    EXPECT_FALSE(hitInput->output);
    EXPECT_EQ(hitInput->port, 0u);
    const auto hitOutput = canvas.HitPort(output);
    ASSERT_TRUE(hitOutput.has_value());
    EXPECT_TRUE(hitOutput->output);
}

TEST(NodeCanvasTests, HitLinkMeasuresDistanceToTheDrawnSegment)
{
    NodeCanvas canvas;
    NodeCanvasLink link{ "a", "out0", "b", "in0" };
    canvas.SetGraph({ MakeNode("a", 0.0f, 0.0f), MakeNode("b", 300.0f, 0.0f) }, { link });
    const auto a = canvas.PortPosition(0u, 0u, true);
    const auto b = canvas.PortPosition(1u, 0u, false);
    const Maths::Vector2 middle{ (a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f };
    EXPECT_TRUE(canvas.HitLink(middle, 3.0f).has_value());
    EXPECT_FALSE(canvas.HitLink({ middle.x, middle.y + 40.0f }, 3.0f).has_value());
}

TEST(NodeCanvasTests, FitToContentCentresAndZoomsTheGraph)
{
    NodeCanvas canvas;
    canvas.SetGraph({ MakeNode("a", 0.0f, 0.0f), MakeNode("b", 400.0f, 200.0f) }, {});
    canvas.FitToContent({ 800.0f, 600.0f }, 40.0f);
    EXPECT_GT(canvas.View().zoom, 0.0f);
    EXPECT_LT(canvas.View().zoom, 2.0f);
    const auto centreCanvas = canvas.View().ScreenToCanvas({ 400.0f, 300.0f });
    EXPECT_NEAR(centreCanvas.x, 200.0f + 95.0f, 1.0f);
    EXPECT_NEAR(centreCanvas.y, 100.0f + 48.0f, 1.0f);
}

TEST(NodeCanvasTests, FrameNodesOnlyConsidersTheNamedNodes)
{
    NodeCanvas canvas;
    canvas.SetGraph({ MakeNode("a", 0.0f, 0.0f), MakeNode("b", 2000.0f, 2000.0f) }, {});
    canvas.FrameNodes({ "b" }, { 400.0f, 300.0f }, 20.0f);
    const auto centre = canvas.View().ScreenToCanvas({ 200.0f, 150.0f });
    EXPECT_NEAR(centre.x, 2000.0f + 95.0f, 2.0f);
    EXPECT_NEAR(centre.y, 2000.0f + 48.0f, 2.0f);
}

TEST(NodeCanvasTests, SelectionIsDroppedWhenTheGraphNoLongerHasIt)
{
    NodeCanvas canvas;
    canvas.SetGraph({ MakeNode("a", 0.0f, 0.0f) }, {});
    canvas.SetSelectedNode("a");
    canvas.SetGraph({ MakeNode("b", 0.0f, 0.0f) }, {});
    EXPECT_TRUE(canvas.GetSelectedNode().empty());
}

TEST(NodeCanvasTests, BuildProducesASurfaceWithAnOverlayAndNodeTitles)
{
    NodeCanvas canvas;
    canvas.SetGraph({ MakeNode("a", 0.0f, 0.0f), MakeNode("b", 300.0f, 0.0f) }, {});
    NodeCanvasCallbacks callbacks;
    auto root = canvas.Build({ 640.0f, 480.0f }, callbacks);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(root->GetName(), "graph-surface");
    // The overlay, one title and two port captions per node: two nodes means seven children.
    EXPECT_EQ(root->GetChildren().size(), 7u);
}

TEST(NodeCanvasTests, DragUpdatesRetainedGeometryAndCommitsOnlyOnRelease)
{
    NodeCanvas canvas;
    canvas.SetGraph({MakeNode("a", 10.0f, 20.0f)}, {});
    NodeCanvasCallbacks callbacks;
    int commits = 0;
    callbacks.onNodeMoved = [&](const std::string& id, Maths::Vector2 point)
    {
        ++commits;
        EXPECT_EQ(id, "a");
        EXPECT_FLOAT_EQ(point.x, 45.0f);
        EXPECT_FLOAT_EQ(point.y, 40.0f);
    };
    auto surface = canvas.Build({400.0f, 220.0f}, callbacks);
    auto send = [&](UIEventType type, Maths::Vector2 position)
    {
        UIEvent event;
        event.type = type;
        event.position = position;
        event.target = surface.get();
        surface->InvokeEventListeners(event, false);
        return event;
    };

    ASSERT_TRUE(send(UIEventType::PointerDown, {40, 40}).requestPointerCapture);
    send(UIEventType::PointerMove, {75, 60});
    const auto* title = surface->FindByName("title/a");
    ASSERT_NE(title, nullptr);
    EXPECT_FLOAT_EQ(title->GetAuthoredLayout().offsetMin.x, 51.0f);
    EXPECT_FLOAT_EQ(title->GetAuthoredLayout().offsetMin.y, 43.0f);
    EXPECT_EQ(commits, 0);
    canvas.SetGraph({MakeNode("a", 10.0f, 20.0f)}, {});
    send(UIEventType::PointerUp, {75, 60});
    EXPECT_EQ(commits, 1);
}

TEST(NodeCanvasTests, ZoomMovesExistingTitlesAndKeepsTheSurfaceInteractive)
{
    NodeCanvas canvas;
    canvas.SetGraph({MakeNode("a", 100.0f, 40.0f)}, {});
    auto surface = canvas.Build({400.0f, 220.0f}, {});
    surface->LayoutWith({400.0f, 220.0f});
    EXPECT_EQ(surface->HitTest({115.0f, 52.0f}), surface.get());

    UIEvent event;
    event.type = UIEventType::Scroll;
    event.wheel = -1.0f;
    event.target = surface.get();
    surface->InvokeEventListeners(event, false);
    surface->LayoutWith({400.0f, 220.0f});
    auto* title = surface->FindByName("title/a");
    ASSERT_NE(title, nullptr);
    EXPECT_NEAR(title->GetAuthoredLayout().offsetMin.x, 121.0f, 0.001f);
    EXPECT_EQ(surface->HitTest({130.0f, 56.0f}), surface.get());
}

TEST(NodeCanvasTests, HitLinkFollowsTheDrawnBezierNotTheChord)
{
    // Edges paint as curves bowed by horizontal control offsets. Hit testing must measure
    // against that curve: the quarter point of the curve hits, the quarter point of the
    // straight chord (off the curve by ~20px here) does not.
    NodeCanvas canvas;
    NodeCanvasLink link{ "a", "out0", "b", "in0" };
    canvas.SetGraph({ MakeNode("a", 0.0f, 0.0f), MakeNode("b", 300.0f, 200.0f) }, { link });
    const auto a = canvas.PortPosition(0u, 0u, true);
    const auto b = canvas.PortPosition(1u, 0u, false);
    const float offset = (std::clamp)(std::abs(b.x - a.x) * 0.5f, 32.0f, 96.0f);
    const auto onCurve = [&a, &b, offset](const float t)
    {
        const float u = 1.0f - t;
        return Maths::Vector2{
            u * u * u * a.x + 3.0f * u * u * t * (a.x + offset) + 3.0f * u * t * t * (b.x - offset) + t * t * t * b.x,
            u * u * u * a.y + 3.0f * u * u * t * a.y + 3.0f * u * t * t * b.y + t * t * t * b.y,
        };
    };
    EXPECT_TRUE(canvas.HitLink(onCurve(0.25f), 3.0f).has_value());
    EXPECT_FALSE(canvas.HitLink({ a.x + (b.x - a.x) * 0.25f, a.y + (b.y - a.y) * 0.25f }, 3.0f).has_value());
}
