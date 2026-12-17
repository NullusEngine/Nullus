#include <gtest/gtest.h>

#include <UI/Controls/Shape.h>
#include <UI/Core/VisualPanel.h>
#include <UI/Rendering/UIDrawSnapshot.h>

using namespace NLS;

namespace
{
// A visual whose pick area is narrower than its rectangle: this is the mechanism the
// Orientation overlay uses so clicks beside its markers fall through to the Scene View.
std::unique_ptr<UI::UIElement> BuildRoot()
{
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "overlay-root");
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = {200.0f, 200.0f};
    root->SetLayout(layout);
    auto gizmo = std::make_unique<UI::Shape>("orientation-gizmo");
    UI::UILayoutParams gizmoLayout;
    gizmoLayout.mode = UI::UILayoutMode::Absolute;
    gizmoLayout.offsetMin = {0.0f, 0.0f};
    gizmoLayout.size = {100.0f, 100.0f};
    gizmo->SetLayout(gizmoLayout);
    gizmo->SetInteractive(true);
    root->AddChild(std::move(gizmo));
    return root;
}

void LayOut(UI::VisualPanel& panel)
{
    UI::UIDrawSnapshot snapshot;
    (void)panel.BuildFrame(snapshot);
}

void SetMarkerArea(UI::Shape& gizmo, int& hits, const Maths::Vector2 center)
{
    gizmo.SetLocalPickTest([&hits, center](const Maths::Vector2 point)
    {
        const Maths::Vector2 delta = point - center;
        const bool onMarker = delta.x * delta.x + delta.y * delta.y <= 81.0f;
        if (onMarker) ++hits;
        return onMarker;
    });
}
}

TEST(OverlayCanvasPickTests, MarkerHitReturnsTheGizmo)
{
    int hits = 0;
    auto root = BuildRoot();
    SetMarkerArea(*static_cast<UI::Shape*>(root->FindByName("orientation-gizmo")), hits, {50.0f, 50.0f});
    UI::VisualPanel panel;
    panel.SetSettings({200.0f, 200.0f, 1.0f, 0u});
    panel.SetRoot(std::move(root), true);
    LayOut(panel);
    auto* built = panel.GetRoot();
    ASSERT_NE(built, nullptr);
    const auto* hit = built->HitTest({50.0f, 50.0f});
    ASSERT_NE(hit, nullptr);
    EXPECT_EQ(hit->GetName(), "orientation-gizmo");
    EXPECT_EQ(hits, 1);
}

TEST(OverlayCanvasPickTests, SpaceBetweenMarkersFallsThroughToTheScene)
{
    int hits = 0;
    auto root = BuildRoot();
    SetMarkerArea(*static_cast<UI::Shape*>(root->FindByName("orientation-gizmo")), hits, {50.0f, 50.0f});
    UI::VisualPanel panel;
    panel.SetSettings({200.0f, 200.0f, 1.0f, 0u});
    panel.SetRoot(std::move(root), true);
    LayOut(panel);
    auto* built = panel.GetRoot();
    ASSERT_NE(built, nullptr);
    EXPECT_EQ(built->HitTest({20.0f, 20.0f}), nullptr);
    EXPECT_EQ(built->HitTest({95.0f, 95.0f}), nullptr);
    EXPECT_EQ(built->HitTest({150.0f, 150.0f}), nullptr);
    EXPECT_EQ(hits, 0);
}

TEST(OverlayCanvasPickTests, RebuiltGeometryKeepsTheLatestPickArea)
{
    int firstHits = 0;
    int secondHits = 0;
    auto root = BuildRoot();
    SetMarkerArea(*static_cast<UI::Shape*>(root->FindByName("orientation-gizmo")), firstHits, {50.0f, 50.0f});
    UI::VisualPanel panel;
    panel.SetSettings({200.0f, 200.0f, 1.0f, 0u});
    panel.SetRoot(std::move(root), true);
    LayOut(panel);
    auto* built = panel.GetRoot();
    ASSERT_NE(built, nullptr);
    EXPECT_NE(built->HitTest({50.0f, 50.0f}), nullptr);

    auto next = BuildRoot();
    SetMarkerArea(*static_cast<UI::Shape*>(next->FindByName("orientation-gizmo")), secondHits, {25.0f, 25.0f});
    panel.SetRoot(std::move(next), true);
    LayOut(panel);
    auto* rebuilt = panel.GetRoot();
    ASSERT_NE(rebuilt, nullptr);
    EXPECT_EQ(rebuilt->HitTest({50.0f, 50.0f}), nullptr);
    EXPECT_NE(rebuilt->HitTest({25.0f, 25.0f}), nullptr);
    EXPECT_EQ(secondHits, 1);
}
