#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Controls/Image.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"

#include <gtest/gtest.h>

// The element's texture sub-rect, tested through the snapshot it produces rather than
// through its accessors alone.
//
// Why it matters: a packed atlas puts many images in one texture, so an element that
// can only draw "the whole texture" forces every image to have its own texture. That is
// exactly what made icon drawing reach past the core into whatever image widget the host
// had, and the fix is a UV sub-rect on the element.
//
// The assertions read the vertices, not the setters: a setter that stores a value the
// draw path ignores would pass a value-only test and change nothing on screen.

namespace NLS::UI
{
namespace
{
    // A textured element with an explicit rect, so the snapshot's vertices can be checked
    // for their UV corners.
    std::unique_ptr<Image> MakeTexturedElement(const float width, const float height)
    {
        auto image = std::make_unique<Image>("image");
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.size = { width, height };
        layout.offsetMin = { 0.0f, 0.0f };
        image->SetLayout(layout);
        ImageOptions options;
        options.textureId = 7u;
        options.textureGeneration = 3u;
        options.textureWidth = 256u;
        options.textureHeight = 256u;
        (void)image->Synchronize(options);
        return image;
    }

    // Builds a snapshot from one element laid out at the given size.
    //
    // Goes through VisualPanel rather than calling the element directly: the panel is
    // what arranges and then paints, so the UV corners are read from the same path a
    // host takes. Calling the element's own paint step would test a route nothing uses.
    UIDrawSnapshot BuildSnapshotFor(std::unique_ptr<UIElement> element, const float width, const float height)
    {
        UIDrawSnapshot snapshot;
        VisualPanel panel;
        PanelSettings settings{};
        settings.width = width;
        settings.height = height;
        panel.SetSettings(settings);
        panel.SetRoot(std::move(element));
        (void)panel.BuildFrame(snapshot);
        return snapshot;
    }

    // The UV corners of the first drawn quad.
    struct QuadUv
    {
        std::array<float, 2> topLeft{};
        std::array<float, 2> bottomRight{};
        bool found = false;
    };

    QuadUv FirstQuadUv(const UIDrawSnapshot& snapshot)
    {
        QuadUv result{};
        if (snapshot.vertices.size() < 4u)
            return result;

        // The quad's vertices are in order: top-left, top-right, bottom-right, bottom-left.
        // The vertex stores uv as a float[2], so each component is copied rather than the
        // array assigned wholesale.
        result.topLeft[0] = snapshot.vertices[0].uv[0];
        result.topLeft[1] = snapshot.vertices[0].uv[1];
        result.bottomRight[0] = snapshot.vertices[2].uv[0];
        result.bottomRight[1] = snapshot.vertices[2].uv[1];
        result.found = true;
        return result;
    }
} // namespace

// ---- Defaults --------------------------------------------------------------

TEST(UIElementTextureUvTests, AnUntouchedTextureDrawsTheWholeImage)
{
    auto element = MakeTexturedElement(64.0f, 64.0f);
    const auto snapshot = BuildSnapshotFor(std::move(element), 64.0f, 64.0f);

    ASSERT_EQ(snapshot.vertices.size(), 4u);
    const auto quad = FirstQuadUv(snapshot);
    ASSERT_TRUE(quad.found);

    // The default is the whole texture, which is what every Image element has always drawn.
    EXPECT_FLOAT_EQ(quad.topLeft[0], 0.0f);
    EXPECT_FLOAT_EQ(quad.topLeft[1], 0.0f);
    EXPECT_FLOAT_EQ(quad.bottomRight[0], 1.0f);
    EXPECT_FLOAT_EQ(quad.bottomRight[1], 1.0f);
}

TEST(UIElementTextureUvTests, HasTextureUvIsFalseUntilSet)
{
    auto element = MakeTexturedElement(32.0f, 32.0f);
    EXPECT_FALSE(element->HasTextureUv());
    EXPECT_FLOAT_EQ(element->GetTextureUvMin().x, 0.0f);
    EXPECT_FLOAT_EQ(element->GetTextureUvMax().x, 1.0f);
}

// ---- A sub-rect ------------------------------------------------------------

TEST(UIElementTextureUvTests, ASubRectReachesTheVertices)
{
    auto element = MakeTexturedElement(32.0f, 32.0f);
    // One cell of a 4x4 atlas: the second cell across, the first row down.
    element->SetTextureUv({ 0.25f, 0.0f }, { 0.5f, 0.25f });

    ASSERT_TRUE(element->HasTextureUv());
    const auto snapshot = BuildSnapshotFor(std::move(element), 32.0f, 32.0f);
    ASSERT_EQ(snapshot.vertices.size(), 4u);

    const auto quad = FirstQuadUv(snapshot);
    ASSERT_TRUE(quad.found);
    // The quad is the same as before; only the two UV corners differ. A setter that
    // stored these without the draw path reading them would draw the whole atlas cell
    // instead, which is the failure this catches.
    EXPECT_NEAR(quad.topLeft[0], 0.25f, 1e-5f);
    EXPECT_NEAR(quad.topLeft[1], 0.0f, 1e-5f);
    EXPECT_NEAR(quad.bottomRight[0], 0.5f, 1e-5f);
    EXPECT_NEAR(quad.bottomRight[1], 0.25f, 1e-5f);
}

TEST(UIElementTextureUvTests, ClearingTheSubRectRestoresTheWholeImage)
{
    auto element = MakeTexturedElement(32.0f, 32.0f);
    element->SetTextureUv({ 0.25f, 0.25f }, { 0.5f, 0.5f });
    ASSERT_TRUE(element->HasTextureUv());

    element->ClearTextureUv();
    EXPECT_FALSE(element->HasTextureUv());

    const auto snapshot = BuildSnapshotFor(std::move(element), 32.0f, 32.0f);
    const auto quad = FirstQuadUv(snapshot);
    ASSERT_TRUE(quad.found);
    // Clearing has to reach the draw path too: a flag-only clear would keep drawing the
    // cell it was last set to.
    EXPECT_FLOAT_EQ(quad.topLeft[0], 0.0f);
    EXPECT_FLOAT_EQ(quad.bottomRight[0], 1.0f);
}

TEST(UIElementTextureUvTests, UvOutsideTheUnitRangeIsClampedOnTheWayIn)
{
    auto element = MakeTexturedElement(32.0f, 32.0f);
    // A caller translating atlas pixels into UV can land outside 0..1 by a rounding step.
    // Letting it through samples the neighbouring cell, which is how a packed atlas fails
    // visibly at the seam.
    element->SetTextureUv({ -0.01f, -0.01f }, { 1.01f, 1.01f });

    EXPECT_FLOAT_EQ(element->GetTextureUvMin().x, 0.0f);
    EXPECT_FLOAT_EQ(element->GetTextureUvMin().y, 0.0f);
    EXPECT_FLOAT_EQ(element->GetTextureUvMax().x, 1.0f);
    EXPECT_FLOAT_EQ(element->GetTextureUvMax().y, 1.0f);
}

TEST(UIElementTextureUvTests, AFullyCoveringSubRectIsDistinctFromNoSubRect)
{
    auto element = MakeTexturedElement(32.0f, 32.0f);
    // 0,0-1,1 is a legal region even though it covers everything, so the flag has to
    // survive it; a sentinel-based design would read this as "not set" and treat a later
    // Clear as a no-op.
    element->SetTextureUv({ 0.0f, 0.0f }, { 1.0f, 1.0f });
    EXPECT_TRUE(element->HasTextureUv());

    element->ClearTextureUv();
    EXPECT_FALSE(element->HasTextureUv());
}

TEST(UIElementTextureUvTests, RepeatingTheSameSubRectDoesNotMarkPaintDirtyAgain)
{
    auto element = MakeTexturedElement(32.0f, 32.0f);
    element->SetTextureUv({ 0.25f, 0.0f }, { 0.5f, 0.25f });

    // The panel takes ownership of the tree, so the element cannot be moved twice. Build
    // the snapshot once and assert on its vertices, then check the flag behaviour
    // separately through an element the test still holds.
    const auto snapshot = BuildSnapshotFor(std::move(element), 32.0f, 32.0f);
    const auto quad = FirstQuadUv(snapshot);
    ASSERT_TRUE(quad.found);
    EXPECT_NEAR(quad.topLeft[0], 0.25f, 1e-5f);
    EXPECT_NEAR(quad.bottomRight[0], 0.5f, 1e-5f);

    // A second element, held by the test, proves setting the same rect twice settles the
    // dirty flag instead of re-marking it. A host that rebuilds its tree every frame does
    // this on every frame, so a repeat that re-dirtied would repaint the world constantly.
    auto second = MakeTexturedElement(32.0f, 32.0f);
    second->SetTextureUv({ 0.25f, 0.0f }, { 0.5f, 0.25f });
    second->ClearDirtyFlags();
    second->SetTextureUv({ 0.25f, 0.0f }, { 0.5f, 0.25f });
    EXPECT_FALSE(second->IsPaintDirty());
}

TEST(UIElementTextureUvTests, ClearingWhenNoSubRectIsSetReportsNoChange)
{
    auto element = MakeTexturedElement(32.0f, 32.0f);
    // An element starts paint-dirty because nothing has painted it yet, so the flag has to
    // be settled before the clear can be judged. Otherwise this test would pass on the
    // constructor's dirt rather than on the clear's behaviour.
    element->ClearDirtyFlags();
    ASSERT_FALSE(element->IsPaintDirty());

    // Clearing an element that never had a sub-rect must not mark the paint dirty, or a
    // host that clears defensively would rebuild every frame for nothing.
    element->ClearTextureUv();
    EXPECT_FALSE(element->HasTextureUv());
    EXPECT_FALSE(element->IsPaintDirty());
}
} // namespace NLS::UI
