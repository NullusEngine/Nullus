#include "UI/Controls/Image.h"

#include <gtest/gtest.h>

#include <algorithm>

// Fitting an image into a box.
//
// This is the arithmetic hosts get subtly wrong, and each mistake has a visible symptom: a preview box that
// stretches a portrait, a thumbnail that crops the top of a logo, a background that leaves a gap on one axis. The
// three fit modes exist because a caller cannot express all three by handing over a rectangle -- the box is what
// the layout gave it, and the image decides how to use it.
//
// The controller does not own the texture and does not paint. It answers what to paint and where, which is what
// makes it testable without a window.

namespace NLS::UI
{
namespace
{
    ImageOptions MakeOptions(const uint32_t width, const uint32_t height, const EImageFit fit)
    {
        ImageOptions options;
        options.textureId = 1u;
        options.textureGeneration = 1u;
        options.textureWidth = width;
        options.textureHeight = height;
        options.fit = fit;
        return options;
    }
}

TEST(ImageFitTests, StretchTakesTheWholeBox)
{
    // What an icon or a nine-slice panel wants: the caller already sized the box to the thing it shows.
    const auto rect = FitImageRect({ 200.0f, 100.0f }, { 64.0f, 32.0f }, EImageFit::Stretch);
    EXPECT_FLOAT_EQ(rect.x, 0.0f);
    EXPECT_FLOAT_EQ(rect.y, 0.0f);
    EXPECT_FLOAT_EQ(rect.width, 200.0f);
    EXPECT_FLOAT_EQ(rect.height, 100.0f);
}

TEST(ImageFitTests, ContainLetterboxesAWideImageInASquareBox)
{
    // A 2:1 image in a square box: width fills, the height is half the box, and the margin is split evenly above
    // and below. A fitting that pinned it to one edge would look off-centre.
    const auto rect = FitImageRect({ 100.0f, 100.0f }, { 200.0f, 100.0f }, EImageFit::Contain);
    EXPECT_FLOAT_EQ(rect.x, 0.0f);
    EXPECT_FLOAT_EQ(rect.width, 100.0f);
    EXPECT_FLOAT_EQ(rect.height, 50.0f);
    EXPECT_FLOAT_EQ(rect.y, 25.0f);
}

TEST(ImageFitTests, ContainPillarboxesATallImageInASquareBox)
{
    // The other axis. A fitting that only ever letterboxed vertically would leave a portrait cropped rather than
    // narrowed.
    const auto rect = FitImageRect({ 100.0f, 100.0f }, { 100.0f, 200.0f }, EImageFit::Contain);
    EXPECT_FLOAT_EQ(rect.y, 0.0f);
    EXPECT_FLOAT_EQ(rect.height, 100.0f);
    EXPECT_FLOAT_EQ(rect.width, 50.0f);
    EXPECT_FLOAT_EQ(rect.x, 25.0f);
}

TEST(ImageFitTests, ContainNeverExceedsTheBox)
{
    // The property that matters, checked over a spread of aspect ratios rather than for one case: an image that
    // overflows its box paints over whatever is beside it.
    for (const float textureWidth : { 1.0f, 16.0f, 64.0f, 100.0f, 320.0f, 1000.0f })
    {
        for (const float textureHeight : { 1.0f, 16.0f, 64.0f, 100.0f, 320.0f, 1000.0f })
        {
            const auto rect = FitImageRect({ 120.0f, 80.0f }, { textureWidth, textureHeight }, EImageFit::Contain);
            EXPECT_LE(rect.width, 120.0f + 1e-3f) << textureWidth << "x" << textureHeight;
            EXPECT_LE(rect.height, 80.0f + 1e-3f) << textureWidth << "x" << textureHeight;
            EXPECT_GE(rect.x, -1e-3f);
            EXPECT_GE(rect.y, -1e-3f);
        }
    }
}

TEST(ImageFitTests, CoverFillsTheBoxAndCropsTheOverflow)
{
    // A 2:1 image in a square box: width fills, height overflows and is centred, so the visible part is the box
    // and the crop is symmetric. A background that left a gap would be the visible bug here.
    const auto rect = FitImageRect({ 100.0f, 100.0f }, { 200.0f, 100.0f }, EImageFit::Cover);
    EXPECT_FLOAT_EQ(rect.width, 200.0f);
    EXPECT_FLOAT_EQ(rect.height, 100.0f);
    EXPECT_FLOAT_EQ(rect.x, -50.0f);
    EXPECT_FLOAT_EQ(rect.y, 0.0f);
}

TEST(ImageFitTests, CoverNeverLeavesAGap)
{
    // The mirror of the Contain property: one axis is exact and the other overflows. A gap on either axis would
    // show the panel behind through the image.
    for (const float textureWidth : { 1.0f, 16.0f, 64.0f, 100.0f, 320.0f })
    {
        for (const float textureHeight : { 1.0f, 16.0f, 64.0f, 100.0f, 320.0f })
        {
            const auto rect = FitImageRect({ 120.0f, 80.0f }, { textureWidth, textureHeight }, EImageFit::Cover);
            EXPECT_GE(rect.width, 120.0f - 1e-3f) << textureWidth << "x" << textureHeight;
            EXPECT_GE(rect.height, 80.0f - 1e-3f) << textureWidth << "x" << textureHeight;
        }
    }
}

TEST(ImageFitTests, ABoosterWithNoExtentLaysOutNothing)
{
    // Not a special case worth crashing on: the frame before a panel is arranged has no extent, and a rect there
    // would be geometry nobody could see.
    const auto rect = FitImageRect({ 0.0f, 100.0f }, { 64.0f, 64.0f }, EImageFit::Contain);
    EXPECT_FLOAT_EQ(rect.width, 0.0f);
    EXPECT_FLOAT_EQ(rect.height, 0.0f);
}

TEST(ImageFitTests, ATextureWithNoExtentFallsBackToTheBox)
{
    // A texture that has not been registered yet has no ratio to preserve. Falling back to the box keeps a
    // preview laid out; returning an empty rect would collapse it the frame before the image arrived, and the
    // panel would visibly jump when it loaded.
    const auto rect = FitImageRect({ 200.0f, 100.0f }, { 0.0f, 0.0f }, EImageFit::Contain);
    EXPECT_FLOAT_EQ(rect.width, 200.0f);
    EXPECT_FLOAT_EQ(rect.height, 100.0f);
}

TEST(ImageControllerTests, ATextureIsRequiredBeforeTheElementIsWorthDrawing)
{
    // An untextured rectangle reads as a broken image. A host that gets false here skips the element.
    Image controller;
    EXPECT_FALSE(controller.HasTexture());

    const auto result = controller.Synchronize(MakeOptions(64u, 64u, EImageFit::Contain));
    EXPECT_TRUE(result.changed);
    EXPECT_TRUE(controller.HasTexture());
}

TEST(ImageControllerTests, SynchronisingTheSameOptionsReportsNoChange)
{
    // A host calls this every frame. Reporting a change on every frame would make the element re-upload its UVs
    // continuously.
    Image controller;
    const auto options = MakeOptions(64u, 64u, EImageFit::Contain);

    ASSERT_TRUE(controller.Synchronize(options).changed);
    EXPECT_FALSE(controller.Synchronize(options).changed);
}

TEST(ImageControllerTests, AChangedRegionReportsAChange)
{
    // The atlas cell changed: the element has to be told, or it keeps drawing the previous icon.
    Image controller;
    auto options = MakeOptions(64u, 64u, EImageFit::Stretch);
    controller.Synchronize(options);

    options.uvBottomRight = { 0.5f, 0.5f };
    EXPECT_TRUE(controller.Synchronize(options).changed);
}

TEST(ImageControllerTests, AChangedGenerationReportsAChangeWithoutAnyOtherDifference)
{
    // A texture id can be reused after a reload, so the same id at a new generation is a different image. An
    // element that compared only the id would keep drawing the previous one with no way to tell.
    Image controller;
    auto options = MakeOptions(64u, 64u, EImageFit::Stretch);
    controller.Synchronize(options);

    options.textureGeneration = 2u;
    EXPECT_TRUE(controller.Synchronize(options).changed);
}

TEST(ImageControllerTests, AFailedTintChangeIsNotReportedAsAChange)
{
    // The tint is deliberately outside the change test: a theme fade that nudged its alpha every frame would
    // otherwise rebuild the texture region along with it, and the two have nothing to do with each other.
    Image controller;
    auto options = MakeOptions(64u, 64u, EImageFit::Stretch);
    controller.Synchronize(options);

    options.tint = { 1.0f, 1.0f, 1.0f, 0.5f };
    EXPECT_FALSE(controller.Synchronize(options).changed);
}

TEST(ImageControllerTests, AnUnknownTextureSizeReportsNoAspectRatio)
{
    // Zero rather than one: a caller reserving a box can tell "I do not know yet" from "this is square", and a
    // square guess is wrong for every icon atlas.
    Image controller;
    controller.Synchronize(MakeOptions(0u, 0u, EImageFit::Contain));
    EXPECT_FLOAT_EQ(controller.GetAspectRatio(), 0.0f);

    controller.Synchronize(MakeOptions(200u, 100u, EImageFit::Contain));
    EXPECT_FLOAT_EQ(controller.GetAspectRatio(), 2.0f);
}

TEST(ImageControllerTests, TheLetterboxOffsetIsOnlyNonZeroForContain)
{
    // Only Contain leaves part of the box unused. A caller drawing a background behind the image needs to know
    // where the image actually starts.
    Image controller;
    controller.Synchronize(MakeOptions(200u, 100u, EImageFit::Contain));
    const auto offset = controller.GetLetterboxOffset({ 100.0f, 100.0f });
    EXPECT_FLOAT_EQ(offset.y, 25.0f);

    controller.Synchronize(MakeOptions(200u, 100u, EImageFit::Stretch));
    const auto stretched = controller.GetLetterboxOffset({ 100.0f, 100.0f });
    EXPECT_FLOAT_EQ(stretched.x, 0.0f);
    EXPECT_FLOAT_EQ(stretched.y, 0.0f);
}

TEST(ImagePaintTests, ContainPaintsTheLetterboxedQuadCoverCropsTheUVs)
{
    // FitImageRect was only ever consulted for layout offsets: the paint always stretched the
    // quad to the box, so a Contain preview distorted and a Cover background stretched instead
    // of cropping. Contain must paint the fitted sub-rect; Cover must paint the box with the
    // overflow cropped away in UV space.
    const auto paintQuad = [](const EImageFit fit)
    {
        Image image;
        image.Synchronize(MakeOptions(200u, 100u, fit));
        UILayoutParams layout;
        layout.size = { 100.0f, 100.0f };
        image.SetLayout(layout);
        image.LayoutWith({ 100.0f, 100.0f });
        UIDrawSnapshot snapshot;
        image.BuildDrawSnapshot(snapshot);
        return snapshot;
    };

    const auto contained = paintQuad(EImageFit::Contain);
    ASSERT_EQ(contained.vertices.size(), 4u);
    float minY = contained.vertices[0].position[1];
    float maxY = minY;
    for (const auto& vertex : contained.vertices)
    {
        minY = (std::min)(minY, vertex.position[1]);
        maxY = (std::max)(maxY, vertex.position[1]);
    }
    EXPECT_NEAR(minY, 25.0f, 0.01f);
    EXPECT_NEAR(maxY, 75.0f, 0.01f);

    const auto covered = paintQuad(EImageFit::Cover);
    ASSERT_EQ(covered.vertices.size(), 4u);
    float minU = covered.vertices[0].uv[0];
    float maxU = minU;
    float minV = covered.vertices[0].uv[1];
    float maxV = minV;
    for (const auto& vertex : covered.vertices)
    {
        minU = (std::min)(minU, vertex.uv[0]);
        maxU = (std::max)(maxU, vertex.uv[0]);
        minV = (std::min)(minV, vertex.uv[1]);
        maxV = (std::max)(maxV, vertex.uv[1]);
    }
    EXPECT_NEAR(minU, 0.25f, 0.01f);
    EXPECT_NEAR(maxU, 0.75f, 0.01f);
    EXPECT_NEAR(minV, 0.0f, 0.01f);
    EXPECT_NEAR(maxV, 1.0f, 0.01f);
}
} // namespace NLS::UI
