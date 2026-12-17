#include "UI/Core/VisualPanel.h"
#include "UI/Core/UIElement.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <gtest/gtest.h>


using namespace NLS::UI;
// Shared UI core tests.
//
// The framework's first hard requirement is that the native path neither creates nor consults an
// ImGui context: if it did, the runtime would inherit the editor's dependency and the whole point
// of a shared core would be lost. These tests run without ever calling ImGui::CreateContext, so a
// hidden dependency would show up as an access violation or an ImGui assert rather than a silent
// pass.

namespace NLS::Tests
{
namespace
{
    // A minimal element with a background colour, so the snapshot has something to draw.
    std::unique_ptr<NLS::UI::UIElement> MakeColouredElement(
        const float width, const float height)
    {
        using NLS::UI::UIElement;
        using NLS::UI::UIElementType;
        auto element = std::make_unique<UIElement>(UIElementType::Panel, "panel");
        NLS::UI::UILayoutParams layout;
        layout.size = {width, height};
        element->SetLayout(layout);
        NLS::UI::UIStyle style;
        style.backgroundColor = {1.0f, 0.0f, 0.0f, 1.0f};
        element->SetStyle(style);
        return element;
    }
}

TEST(VisualPanel, BuildingAFrameDoesNotNeedAnImGuiContext)
{
    // The whole shared-core premise: a UI frame is produced with no ImGui context at all. If this
    // test ever needs ImGui::CreateContext to pass, the native path has taken a dependency on the
    // legacy layer.
    VisualPanel panel;
    PanelSettings settings;
    settings.width = 320.0f;
    settings.height = 200.0f;
    settings.dpiScale = 1.0f;
    settings.frameId = 7u;
    panel.SetSettings(settings);

    NLS::UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));
    EXPECT_EQ(snapshot.frameId, 7u);
    EXPECT_EQ(snapshot.viewportWidth, 320u);
    EXPECT_EQ(snapshot.viewportHeight, 200u);
    EXPECT_FLOAT_EQ(snapshot.dpiScale, 1.0f);
    EXPECT_TRUE(snapshot.vertices.empty())
        << "an empty panel must not emit geometry";
}

TEST(VisualPanel, AnAttachedTreeProducesGeometry)
{
    // A root with a colour and a size must reach the snapshot as vertices. A panel that reports
    // success but emits nothing would look like a working surface showing a blank screen.
    VisualPanel panel;
    PanelSettings settings;
    settings.width = 320.0f;
    settings.height = 200.0f;
    panel.SetSettings(settings);

    auto root = MakeColouredElement(320.0f, 200.0f);
    ASSERT_NE(root, nullptr);
    panel.SetRoot(std::move(root));
    ASSERT_NE(panel.GetRoot(), nullptr);

    NLS::UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    EXPECT_GT(snapshot.diagnostics.nodeCount, 0u);
    EXPECT_GT(snapshot.diagnostics.visibleNodeCount, 0u);
    // A visible coloured panel must have produced quads, not only be counted as a node.
    EXPECT_GT(snapshot.vertices.size(), 0u);
    EXPECT_GT(snapshot.batches.size(), 0u);
    EXPECT_EQ(panel.GetLastFrameStats().nodeCount, snapshot.diagnostics.nodeCount);
}

TEST(VisualPanel, TheRootIsArrangedToTheSurface)
{
    // The panel owns the surface, so the tree must be arranged against it. If the root were left
    // at its authored position, a host would have to arrange the tree itself and the two hosts
    // would drift apart -- which is exactly the duplication this core exists to prevent.
    VisualPanel panel;
    PanelSettings settings;
    settings.width = 320.0f;
    settings.height = 200.0f;
    panel.SetSettings(settings);

    auto root = MakeColouredElement(100.0f, 50.0f);
    ASSERT_NE(root, nullptr);
    panel.SetRoot(std::move(root));

    NLS::UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    const auto* rootElement = panel.GetRoot();
    ASSERT_NE(rootElement, nullptr);
    const auto& rect = rootElement->GetLayoutRect();
    EXPECT_FLOAT_EQ(rect.x, 0.0f);
    EXPECT_FLOAT_EQ(rect.y, 0.0f);
    EXPECT_FLOAT_EQ(rect.width, 320.0f);
    EXPECT_FLOAT_EQ(rect.height, 200.0f);
}

TEST(VisualPanel, AThanZeroExtentReportsWhyInsteadOfDrawingNothing)
{
    // A zero-sized surface cannot be laid out, and returning success would make a misconfigured
    // host indistinguishable from a host whose UI genuinely draws nothing.
    VisualPanel panel;
    PanelSettings settings;
    settings.width = 0.0f;
    settings.height = 0.0f;
    panel.SetSettings(settings);

    NLS::UI::UIDrawSnapshot snapshot;
    EXPECT_FALSE(panel.BuildFrame(snapshot));
    EXPECT_FALSE(panel.GetLastDiagnostic().empty());
}

} // namespace NLS::Tests
