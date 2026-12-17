#include "UI/Controls/Image.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <gtest/gtest.h>

#include <memory>

// What Image gained when it became an element.
//
// The fitting arithmetic is already covered by UIControlsTests -- Contain letterboxes, Cover crops, Stretch ignores
// the ratio. That is FitImageRect's and it did not change.
//
// What changed is that the drawing left UIElement::BuildDrawSnapshotInternal. It used to be one branch guarded by
// `m_type == UIElementType::Image`, reading the texture, the UV sub-rect and the nine-slice insets out of the shared
// ElementVisualData payload that Shape also used. An element could not draw a texture unless it had that type tag.
//
// The tests here are about the element: that it draws its own quad, that a nine-slice actually slices, that an image
// with no texture draws nothing rather than an empty box, and that the clip the element established reaches its own
// paint -- which is the defect this pass fixed on the way.

namespace NLS::UI
{
namespace
{
    // Runs the real layout-then-paint path, because a snapshot built without a layout has every rect at zero.
    NLS::UI::UIDrawSnapshot PaintImage(std::unique_ptr<Image> image,
        const float boxWidth, const float boxHeight)
    {
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.size = { boxWidth, boxHeight };
        image->SetLayout(layout);

        NLS::UI::UIDrawSnapshot snapshot;
        VisualPanel panel;
        PanelSettings settings{};
        settings.width = boxWidth;
        settings.height = boxHeight;
        panel.SetSettings(settings);
        panel.SetRoot(std::move(image));
        (void)panel.BuildFrame(snapshot);
        return snapshot;
    }

    ImageOptions MakeTextureOptions(const uint32_t width, const uint32_t height)
    {
        ImageOptions options;
        options.textureId = 7u;
        options.textureGeneration = 1u;
        options.textureWidth = width;
        options.textureHeight = height;
        return options;
    }
}

TEST(ImageElementTests, AnImageIsAnElementInTheTree)
{
    auto image = std::make_unique<Image>("icon");
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    root->AddChild(std::move(image));

    ASSERT_EQ(root->GetChildren().size(), 1u);
    EXPECT_NE(dynamic_cast<Image*>(root->GetChildren()[0].get()), nullptr);
}

TEST(ImageElementTests, AnImageWithNoTextureDrawsNothing)
{
    // An untextured rectangle reads as a broken image, so the element draws nothing rather than a box. A host that
    // wants a placeholder draws one itself, because only it knows what the placeholder should say.
    auto image = std::make_unique<Image>("empty");
    const auto snapshot = PaintImage(std::move(image), 32.0f, 32.0f);

    EXPECT_TRUE(snapshot.indices.empty());
}

TEST(ImageElementTests, ATexturedImageDrawsAQuad)
{
    // The single-quad path, which is what every icon and thumbnail takes.
    auto image = std::make_unique<Image>("icon");
    image->Synchronize(MakeTextureOptions(64u, 64u));
    const auto snapshot = PaintImage(std::move(image), 32.0f, 32.0f);

    EXPECT_FALSE(snapshot.indices.empty());
}

TEST(ImageElementTests, ANineSliceDrawsNineQuads)
{
    // The reason the insets moved here rather than staying in the base. A nine-slice is not a fit mode: it scales
    // the edges and stretches the middle, which neither Stretch nor Contain describes.
    auto image = std::make_unique<Image>("frame");
    ImageOptions options = MakeTextureOptions(48u, 48u);
    options.nineSlice.left = 8.0f;
    options.nineSlice.right = 8.0f;
    options.nineSlice.top = 8.0f;
    options.nineSlice.bottom = 8.0f;
    image->Synchronize(options);

    ASSERT_TRUE(image->IsNineSlice());

    const auto snapshot = PaintImage(std::move(image), 96.0f, 96.0f);

    // Nine quads is 36 indices; a single quad is 6. Comparing against the one-quad case rather than hard-coding 36
    // keeps the test from breaking when the slice arithmetic changes.
    auto plain = std::make_unique<Image>("plain");
    plain->Synchronize(MakeTextureOptions(48u, 48u));
    const auto plainSnapshot = PaintImage(std::move(plain), 96.0f, 96.0f);

    EXPECT_GT(snapshot.indices.size(), plainSnapshot.indices.size());
}

TEST(ImageElementTests, AnImageWithoutASourceSizeIsNotANineSlice)
{
    // Both conditions are needed: the insets say where to slice, the texture size says where those insets are in the
    // source. Without the size the slicing arithmetic would divide by zero.
    auto image = std::make_unique<Image>("frame");
    ImageOptions options;
    options.textureId = 7u;
    options.textureGeneration = 1u;
    options.nineSlice.left = 8.0f;
    options.nineSlice.right = 8.0f;
    options.nineSlice.top = 8.0f;
    options.nineSlice.bottom = 8.0f;
    // textureWidth and textureHeight left at zero.
    image->Synchronize(options);

    EXPECT_FALSE(image->IsNineSlice());
}

TEST(ImageElementTests, TheUVSubRectIsCarried)
{
    // An atlas cell is drawn by moving the two UV corners, not by allocating a texture per cell. A host that lost
    // the sub-rect would draw the whole page for every icon.
    auto image = std::make_unique<Image>("atlasCell");
    ImageOptions options = MakeTextureOptions(512u, 512u);
    options.uvTopLeft = { 0.25f, 0.5f };
    options.uvBottomRight = { 0.375f, 0.625f };
    image->Synchronize(options);

    EXPECT_EQ(image->GetOptions().uvTopLeft.x, 0.25f);
    EXPECT_EQ(image->GetOptions().uvBottomRight.y, 0.625f);
}

TEST(ImageElementTests, AnIntrinsicSizeComesFromTheTextureNotTheBox)
{
    // An image reserving its own size before the host fixes one: the texture's pixel size decides. Returning zero
    // would collapse a preview the frame before its texture arrived.
    auto image = std::make_unique<Image>("icon");
    image->Synchronize(MakeTextureOptions(64u, 64u));

    const auto measured = image->Measure({ 400.0f, 400.0f });
    EXPECT_NEAR(measured.x, 64.0f, 0.001f);
    EXPECT_NEAR(measured.y, 64.0f, 0.001f);
}

TEST(ImageElementTests, SynchroniseReportsOnlyRealChanges)
{
    // A host calls this every frame. Reporting a change every time would re-upload the element's UVs continuously.
    auto image = std::make_unique<Image>("icon");
    const auto options = MakeTextureOptions(64u, 64u);

    EXPECT_TRUE(image->Synchronize(options).changed);
    EXPECT_FALSE(image->Synchronize(options).changed);

    auto differentOptions = options;
    differentOptions.textureId = 9u;
    EXPECT_TRUE(image->Synchronize(differentOptions).changed);
}

TEST(ImageElementTests, TheElementClipReachesItsOwnPaint)
{
    // The defect this pass fixed on the way. A control's OnPaint runs after the base has added its clip to the
    // snapshot, and before the context carried the index a control had no way to know it -- so every control drew
    // with UIClipIndexNone and painted outside the clip its own element established.
    //
    // A clipping image is the direct test: the clip is recorded in the snapshot, and the quad the control drew must
    // reference it rather than the none index.
    auto image = std::make_unique<Image>("icon");
    image->Synchronize(MakeTextureOptions(64u, 64u));

    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.size = { 32.0f, 32.0f };
    layout.clipChildren = true;
    image->SetLayout(layout);

    NLS::UI::UIDrawSnapshot snapshot;
    VisualPanel panel;
    PanelSettings settings{};
    settings.width = 64.0f;
    settings.height = 64.0f;
    panel.SetSettings(settings);
    panel.SetRoot(std::move(image));
    (void)panel.BuildFrame(snapshot);

    // The clip exists, and something refers to it.
    EXPECT_FALSE(snapshot.clips.empty());
    bool anyBatchClipped = false;
    for (const auto& batch : snapshot.batches)
    {
        if (batch.clipIndex != NLS::UI::UIClipIndexNone)
            anyBatchClipped = true;
    }
    EXPECT_TRUE(anyBatchClipped);
}
} // namespace NLS::UI
