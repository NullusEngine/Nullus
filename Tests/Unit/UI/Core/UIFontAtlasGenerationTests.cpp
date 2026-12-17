#include <UI/Text/UIFontAtlas.h>
#include <UI/Rendering/UIDrawSnapshot.h>
#include <UI/Text/UIFontTextShaper.h>
#include <Rendering/UI/UIFontAtlasUploader.h>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <gtest/gtest.h>

namespace
{
    NLS::UI::UIFontGlyph EnsureGlyphOrFail(
        NLS::UI::UIFontAtlas& atlas,
        const uint32_t codepoint,
        const uint64_t frameId = 1u)
    {
        NLS::UI::UIFontGlyph glyph;
        EXPECT_TRUE(atlas.EnsureGlyph({ 1u, codepoint, 16u }, frameId, glyph, false));
        return glyph;
    }
} // namespace

TEST(UIFontAtlasGenerationTests, EnsureTextBumpsGenerationOnceForTheWholeString)
{
    NLS::UI::UIFontAtlas atlas;
    const uint64_t generationBefore = atlas.GetContentGeneration();

    EXPECT_EQ(atlas.EnsureText(1u, "ABCDEFGH", 16u, 1u, false), 8u);
    EXPECT_EQ(atlas.GetContentGeneration(), generationBefore + 1u);

    // Every glyph is cached now: re-ensuring the same text changes no pixels
    // and must not advance the generation (or uploaders would re-upload).
    EXPECT_EQ(atlas.EnsureText(1u, "ABCDEFGH", 16u, 2u, false), 8u);
    EXPECT_EQ(atlas.GetContentGeneration(), generationBefore + 1u);
}

TEST(UIFontAtlasGenerationTests, DirectEnsureGlyphBumpsPerNewGlyphOnly)
{
    NLS::UI::UIFontAtlas atlas;
    const uint64_t generationBefore = atlas.GetContentGeneration();

    (void)EnsureGlyphOrFail(atlas, 'A');
    (void)EnsureGlyphOrFail(atlas, 'B');
    EXPECT_EQ(atlas.GetContentGeneration(), generationBefore + 2u);

    (void)EnsureGlyphOrFail(atlas, 'A', 2u);
    EXPECT_EQ(atlas.GetContentGeneration(), generationBefore + 2u);
}

TEST(UIFontAtlasGenerationTests, GenerationBatchFoldsGlyphsIntoOneStep)
{
    NLS::UI::UIFontAtlas atlas;
    const uint64_t generationBefore = atlas.GetContentGeneration();

    {
        const NLS::UI::UIFontAtlasGenerationBatch batch(atlas);
        (void)EnsureGlyphOrFail(atlas, 'A');
        (void)EnsureGlyphOrFail(atlas, 'B');
        (void)EnsureGlyphOrFail(atlas, 'C');
        EXPECT_EQ(atlas.GetContentGeneration(), generationBefore)
            << "the bump is published when the outermost batch ends";
    }
    EXPECT_EQ(atlas.GetContentGeneration(), generationBefore + 1u);
}

TEST(UIFontAtlasGenerationTests, NestedGenerationBatchesBumpAtOutermostEnd)
{
    NLS::UI::UIFontAtlas atlas;
    const uint64_t generationBefore = atlas.GetContentGeneration();

    {
        const NLS::UI::UIFontAtlasGenerationBatch outer(atlas);
        (void)EnsureGlyphOrFail(atlas, 'A');
        {
            const NLS::UI::UIFontAtlasGenerationBatch inner(atlas);
            (void)EnsureGlyphOrFail(atlas, 'B');
        }
        EXPECT_EQ(atlas.GetContentGeneration(), generationBefore);
        (void)EnsureGlyphOrFail(atlas, 'C');
    }
    EXPECT_EQ(atlas.GetContentGeneration(), generationBefore + 1u);
}

TEST(UIFontAtlasGenerationTests, EmptyGenerationBatchDoesNotBump)
{
    NLS::UI::UIFontAtlas atlas;
    const uint64_t generationBefore = atlas.GetContentGeneration();

    {
        const NLS::UI::UIFontAtlasGenerationBatch batch(atlas);
        (void)EnsureGlyphOrFail(atlas, 'A');
    }
    ASSERT_EQ(atlas.GetContentGeneration(), generationBefore + 1u);

    {
        const NLS::UI::UIFontAtlasGenerationBatch batch(atlas);
        (void)EnsureGlyphOrFail(atlas, 'A', 2u);
    }
    EXPECT_EQ(atlas.GetContentGeneration(), generationBefore + 1u);
}

TEST(UIFontAtlasGenerationTests, MeasureGlyphReportsMetricsWithoutRasterizing)
{
    NLS::UI::UIFontAtlas measuring;
    NLS::UI::UIFontAtlas rasterizing;
    const uint64_t generationBefore = measuring.GetContentGeneration();
    const NLS::UI::UIFontGlyphKey key { 1u, static_cast<uint32_t>('A'), 16u };

    NLS::UI::UIFontGlyph measured;
    ASSERT_TRUE(measuring.MeasureGlyph(key, false, measured));
    EXPECT_EQ(measuring.GetContentGeneration(), generationBefore);
    EXPECT_FALSE(measuring.Find(key).has_value())
        << "measuring must not allocate the glyph it measured";

    NLS::UI::UIFontGlyph ensured;
    ASSERT_TRUE(rasterizing.EnsureGlyph(key, 1u, ensured, false));
    EXPECT_FLOAT_EQ(measured.advance, ensured.advance);
    EXPECT_FLOAT_EQ(measured.bearingX, ensured.bearingX);
    EXPECT_FLOAT_EQ(measured.bearingY, ensured.bearingY);
    EXPECT_FLOAT_EQ(measured.width, ensured.width);
    EXPECT_FLOAT_EQ(measured.height, ensured.height);
    EXPECT_EQ(measured.fallback, ensured.fallback);
}

TEST(UIFontAtlasGenerationTests, MeasureGlyphMatchesRasterizedMetricsFromARealFace)
{
    const auto fontPath =
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf";
    NLS::UI::UIFontAtlas measuring;
    NLS::UI::UIFontAtlas rasterizing;
    ASSERT_TRUE(measuring.LoadFontFromFile(fontPath));
    ASSERT_TRUE(rasterizing.LoadFontFromFile(fontPath));

    for (const uint32_t codepoint : { 'A', 'g', 'W', 'i' })
    {
        const NLS::UI::UIFontGlyphKey key { 1u, codepoint, 16u };
        NLS::UI::UIFontGlyph measured;
        NLS::UI::UIFontGlyph ensured;
        ASSERT_TRUE(measuring.MeasureGlyph(key, true, measured));
        ASSERT_TRUE(rasterizing.EnsureGlyph(key, 1u, ensured, true));
        EXPECT_FLOAT_EQ(measured.advance, ensured.advance);
        EXPECT_FLOAT_EQ(measured.bearingX, ensured.bearingX);
        EXPECT_FLOAT_EQ(measured.bearingY, ensured.bearingY);
        EXPECT_FLOAT_EQ(measured.width, ensured.width);
        EXPECT_FLOAT_EQ(measured.height, ensured.height);
    }
}

TEST(UIFontAtlasGenerationTests, MeasureGlyphReturnsCachedGlyphWithoutBumping)
{
    NLS::UI::UIFontAtlas atlas;
    const auto ensured = EnsureGlyphOrFail(atlas, 'B');
    const uint64_t generationAfterEnsure = atlas.GetContentGeneration();

    NLS::UI::UIFontGlyph measured;
    ASSERT_TRUE(atlas.MeasureGlyph({ 1u, static_cast<uint32_t>('B'), 16u }, false, measured));
    EXPECT_FLOAT_EQ(measured.advance, ensured.advance);
    EXPECT_EQ(atlas.GetContentGeneration(), generationAfterEnsure);
}

TEST(UIFontAtlasGenerationTests, BitmapSizedPackingGrowsAPageOnlyWhenTheGlyphDoesNotFit)
{
    const auto fontPath =
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf";
    NLS::UI::UIFontAtlas atlas;
    atlas.Configure(64u, 64u, 2u);
    ASSERT_TRUE(atlas.LoadFontFromFile(fontPath));

    NLS::UI::UIFontGlyph first;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, static_cast<uint32_t>('A'), 80u }, 1u, first, true));
    EXPECT_EQ(first.pageIndex, 0u);
    ASSERT_EQ(atlas.GetPages().size(), 1u);

    // The sampled rect is the bitmap, not a point-size-derived square, so the
    // UV span matches the reported glyph size.
    const auto& page = atlas.GetPages().front();
    const auto sampledWidth =
        (first.uv[2] - first.uv[0]) * static_cast<float>(page.width);
    const auto sampledHeight =
        (first.uv[3] - first.uv[1]) * static_cast<float>(page.height);
    EXPECT_NEAR(sampledWidth, first.width, 0.5f);
    EXPECT_NEAR(sampledHeight, first.height, 0.5f);
    EXPECT_LE(first.uv[2], 1.0f);
    EXPECT_LE(first.uv[3], 1.0f);

    NLS::UI::UIFontGlyph second;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, static_cast<uint32_t>('B'), 80u }, 1u, second, true));
    ASSERT_EQ(atlas.GetPages().size(), 2u);
    EXPECT_EQ(second.pageIndex, 1u);
}

TEST(UIFontAtlasGenerationTests, AppendPopulatesMissingGlyphsInOneBatch)
{
    NLS::UI::SetUiFontAtlasTextureId(7u, 1u);
    NLS::UI::UIFontAtlas atlas;
    const uint64_t generationBefore = atlas.GetContentGeneration();

    NLS::UI::UIDrawSnapshot snapshot;
    NLS::UI::UIDrawTextRun run;
    run.text = "XY";
    run.width = 80.0f;
    run.height = 16.0f;
    run.fontSize = 16.0f;
    run.fontPixelSize = 16u;
    run.batchAnchor = 0u;
    snapshot.textRuns.push_back(run);

    ASSERT_GT(NLS::UI::AppendTextQuadGeometry(snapshot, atlas, 1u, false), 0u);
    EXPECT_TRUE(atlas.Find({ 1u, static_cast<uint32_t>('X'), 16u }).has_value());
    EXPECT_TRUE(atlas.Find({ 1u, static_cast<uint32_t>('Y'), 16u }).has_value());
    EXPECT_EQ(atlas.GetContentGeneration(), generationBefore + 1u)
        << "the whole snapshot's glyphs land in one generation step";

    NLS::UI::ClearUiFontAtlasTextureId();
}

TEST(UIFontAtlasGenerationTests, SdfRasterizesOneEntryPerCodepointAcrossSizes)
{
    const auto fontPath =
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf";
    NLS::UI::UIFontAtlas atlas;
    ASSERT_TRUE(atlas.LoadFontFromFile(fontPath));
    atlas.Configure(256u, 256u, 4u);
    atlas.SetSdfSamplingPixelSize(64u);
    atlas.SetSdfEnabled(true);

    const auto generationBefore = atlas.GetContentGeneration();
    NLS::UI::UIFontGlyph at12;
    NLS::UI::UIFontGlyph at48;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'A', 12u }, 1u, at12, true));
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'A', 48u }, 1u, at48, true));

    // One sampling-size entry serves both sizes, so the second request is a
    // cache hit and must not advance the generation.
    EXPECT_EQ(atlas.GetContentGeneration(), generationBefore + 1u);
    EXPECT_EQ(atlas.GetPages().size(), 1u);
    EXPECT_FLOAT_EQ(at12.advance, at48.advance);
    EXPECT_EQ(atlas.GetSdfSamplingPixelSize(), 64u);

    // The entry is keyed by the sampling size, not by either request.
    EXPECT_TRUE(atlas.Find({ 1u, 'A', 64u }).has_value());
    EXPECT_FALSE(atlas.Find({ 1u, 'A', 12u }).has_value());
}

TEST(UIFontAtlasGenerationTests, PrewarmFillsTheSharedAtlasInOneGenerationStep)
{
    auto& shared = NLS::UI::GetSharedUIFontAtlas();
    shared.Clear();
    const auto before = shared.GetContentGeneration();
    const auto ensured = NLS::UI::PrewarmSharedUIFontAtlas("ABC 123", 16u);
    EXPECT_EQ(ensured, 7u);
    EXPECT_EQ(shared.GetContentGeneration(), before + 1u)
        << "startup prewarm must not cost one generation step per glyph";
}

TEST(UIFontAtlasGenerationTests, BakedAtlasRoundTripsWithoutAFontFile)
{
    const auto fontPath =
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf";
    NLS::UI::UIFontAtlas source;
    ASSERT_TRUE(source.LoadFontFromFile(fontPath));
    source.Configure(128u, 128u, 2u);
    NLS::UI::UIFontGlyph ensured;
    ASSERT_TRUE(source.EnsureGlyph({ 1u, 'A', 16u }, 1u, ensured, true));
    const auto glyph = source.Find({ 1u, 'A', 16u });
    ASSERT_TRUE(glyph.has_value());
    const auto baked = NLS::UI::SerializeBakedUIFontAtlas(source);
    ASSERT_FALSE(baked.empty());

    // A fresh atlas with no face data must serve the baked glyph, which is what
    // lets a shipped game render text without the source TTF.
    NLS::UI::UIFontAtlas loaded;
    ASSERT_TRUE(NLS::UI::LoadBakedUIFontAtlas(loaded, baked.data(), baked.size()));
    EXPECT_FALSE(loaded.HasFontData());
    const auto restored = loaded.Find({ 1u, 'A', 16u });
    ASSERT_TRUE(restored.has_value());
    EXPECT_FLOAT_EQ(restored->advance, glyph->advance);
    EXPECT_FLOAT_EQ(restored->uv[2], glyph->uv[2]);
    ASSERT_EQ(loaded.GetPages().size(), source.GetPages().size());
    EXPECT_EQ(loaded.GetPages().front().pixels, source.GetPages().front().pixels);

    // Truncation must be rejected rather than partially adopted.
    NLS::UI::UIFontAtlas rejected;
    EXPECT_FALSE(NLS::UI::LoadBakedUIFontAtlas(rejected, baked.data(), baked.size() / 2u));
}

TEST(UIFontAtlasGenerationTests, StartupPrewarmServesEveryEditorSizeFromOneSamplingFace)
{
    const auto fontPath =
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf";
    NLS::UI::UIFontAtlas atlas;
    ASSERT_TRUE(atlas.LoadFontFromFile(fontPath));
    atlas.Configure(1024u, 1024u, 8u);
    atlas.SetSdfSamplingPixelSize(90u);
    atlas.SetSdfEnabled(true);

    const auto generationBefore = atlas.GetContentGeneration();
    const auto prewarmed = atlas.EnsureText(
        1u,
        " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~",
        90u,
        1u,
        true);
    EXPECT_GE(prewarmed, 90u);
    EXPECT_EQ(atlas.GetContentGeneration(), generationBefore + 1u)
        << "the whole chrome charset is one generation step, not one per glyph";
    EXPECT_EQ(atlas.GetPages().size(), 1u)
        << "90pt SDF chrome text fits one page, so startup costs one page upload";

    // Every editor size resolves to the same sampling-size entry afterwards.
    NLS::UI::UIFontGlyph at12;
    NLS::UI::UIFontGlyph at24;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'A', 12u }, 2u, at12, true));
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'A', 24u }, 2u, at24, true));
    EXPECT_EQ(atlas.GetContentGeneration(), generationBefore + 1u);
    EXPECT_FLOAT_EQ(at12.advance, at24.advance);
}

TEST(UIFontAtlasGenerationTests, SdfEdgeProfileStaysSharpAcrossDisplayScales)
{
    const auto fontPath =
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf";
    NLS::UI::UIFontAtlas atlas;
    ASSERT_TRUE(atlas.LoadFontFromFile(fontPath));
    atlas.Configure(256u, 256u, 4u);
    atlas.SetSdfSamplingPixelSize(64u);
    atlas.SetSdfEnabled(true);

    // One sampling-size entry serves both display scales.
    NLS::UI::UIFontGlyph at64;
    NLS::UI::UIFontGlyph at128;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'H', 64u }, 1u, at64, true));
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'H', 128u }, 1u, at128, true));
    EXPECT_TRUE(at64.sdf);
    EXPECT_TRUE(at128.sdf);

    // The stored field is normalized around 0.5, so a scanline across the glyph
    // must cross the edge steeply rather than fade over many texels. That is
    // what keeps 1x and 2x text equally crisp when the shader thresholds it.
    const auto& page = atlas.GetPages().front();
    const auto columnX = static_cast<uint32_t>(
        (at64.uv[0] + at64.uv[2]) * 0.5f * static_cast<float>(page.width));
    int previous = -1;
    int sharpestTransition = 0;
    int transitions = 0;
    for (uint32_t y = 0u; y < page.height; ++y)
    {
        const auto alpha = static_cast<int>(
            page.pixels[(static_cast<size_t>(y) * page.width + columnX) * 4u + 3u]);
        if (previous >= 0)
        {
            const int delta = std::abs(alpha - previous);
            if (delta > sharpestTransition)
                sharpestTransition = delta;
            if (delta >= 64)
                ++transitions;
        }
        previous = alpha;
    }
    EXPECT_GT(sharpestTransition, 64)
        << "an SDF edge must span few texels; a wide ramp means the spread is too large";
    EXPECT_GE(transitions, 2)
        << "a scanline through the glyph crosses its top and bottom edges";

    // Both display sizes resolve to the same sampling entry, so the atlas did
    // not rasterize a second cohort for the 2x request.
    EXPECT_EQ(atlas.GetPages().size(), 1u);
    EXPECT_FLOAT_EQ(at64.advance, at128.advance);
}

TEST(UIFontAtlasGenerationTests, SdfSpreadScalesWithSamplingSizeWithoutSlowingRasterization)
{
    const auto fontPath =
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf";

    // A 90pt SDF glyph uses a padding-proportional band, so rasterizing the whole
    // chrome set must stay well under a frame even with the wider spread.
    NLS::UI::UIFontAtlas atlas;
    ASSERT_TRUE(atlas.LoadFontFromFile(fontPath));
    atlas.Configure(1024u, 1024u, 8u);
    atlas.SetSdfSamplingPixelSize(90u);
    atlas.SetSdfEnabled(true);

    constexpr std::string_view chrome =
        " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~";
    const auto started = std::chrono::steady_clock::now();
    const auto ensured = atlas.EnsureText(1u, chrome, 90u, 1u, true);
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();

    EXPECT_GE(ensured, 90u);
    // The two-pass EDT replaced a per-pixel radius search; the whole set is one
    // generation step and finishes in the low hundreds of milliseconds at 90pt.
    EXPECT_EQ(atlas.GetPages().size(), 1u);
    std::cout << "[Baseline][SdfEdt] glyphs=" << ensured
              << " sampling=" << atlas.GetSdfSamplingPixelSize()
              << " pages=" << atlas.GetPages().size()
              << " generation=" << atlas.GetContentGeneration()
              << " ms=" << elapsedMs << std::endl;
    EXPECT_LT(elapsedMs, 2000)
        << "EDT rasterization of the chrome set must not stall startup";
}

TEST(UIFontAtlasGenerationTests, SdfGlyphPlacementScalesAdvanceWithTheQuad)
{
    const auto fontPath =
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf";
    NLS::UI::SetUiFontAtlasTextureId(7u, 1u);
    NLS::UI::UIFontAtlas atlas;
    ASSERT_TRUE(atlas.LoadFontFromFile(fontPath));
    atlas.Configure(1024u, 1024u, 8u);
    atlas.SetSdfSamplingPixelSize(90u);
    atlas.SetSdfEnabled(true);

    NLS::UI::UIDrawSnapshot snapshot;
    NLS::UI::UIDrawTextRun run;
    run.text = "HH";
    run.width = 400.0f;
    run.height = 64.0f;
    run.fontSize = 16.0f;
    run.fontPixelSize = 16u;
    run.batchAnchor = 0u;
    snapshot.textRuns.push_back(run);

    ASSERT_GT(NLS::UI::AppendTextQuadGeometry(snapshot, atlas, 1u, true), 0u);
    ASSERT_GE(snapshot.vertices.size(), 8u);

    // Two identical glyphs: the second quad must start exactly one scaled
    // advance after the first. Sampling-size metrics left unscaled produced a
    // gap larger than the glyph itself (visible as spread-out letters).
    const float firstLeft = snapshot.vertices[0].position[0];
    const float secondLeft = snapshot.vertices[4].position[0];
    const float firstWidth =
        snapshot.vertices[2].position[0] - snapshot.vertices[0].position[0];

    NLS::UI::UIFontGlyph glyph;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 'H', 16u }, 1u, glyph, true));
    const float scale = 16.0f / 90.0f;
    const float expectedAdvance = glyph.advance * scale;
    const float expectedBearing = glyph.bearingX * scale;

    EXPECT_NEAR(secondLeft - firstLeft, expectedAdvance, 0.01f)
        << "the pen advance must use the same scale as the quad";
    // The gap between the two glyph rects is the advance minus the glyph width
    // and the bearings; a large gap is exactly the spread-out text symptom.
    EXPECT_LT(secondLeft - (firstLeft + firstWidth), expectedAdvance)
        << "consecutive glyphs must not leave a gap wider than the advance";
    EXPECT_GT(firstWidth, 0.0f);

    NLS::UI::ClearUiFontAtlasTextureId();
}

TEST(UIFontAtlasUploadCoalescerTests, DefersFirstChangeThenUploadsWhenStable)
{
    NLS::Render::UIFontAtlasUploadCoalescer coalescer;

    EXPECT_TRUE(coalescer.ShouldDeferUpload(10u));
    EXPECT_FALSE(coalescer.ShouldDeferUpload(10u));
    EXPECT_FALSE(coalescer.ShouldDeferUpload(10u));
}

TEST(UIFontAtlasUploadCoalescerTests, MovingGenerationIsForcedAfterTheDeferralCap)
{
    NLS::Render::UIFontAtlasUploadCoalescer coalescer;

    EXPECT_TRUE(coalescer.ShouldDeferUpload(1u));
    EXPECT_TRUE(coalescer.ShouldDeferUpload(2u));
    EXPECT_FALSE(coalescer.ShouldDeferUpload(3u))
        << "a generation that never settles must still upload eventually";
    // The forced upload resets the streak: the next burst defers again.
    EXPECT_TRUE(coalescer.ShouldDeferUpload(4u));
    EXPECT_FALSE(coalescer.ShouldDeferUpload(4u));
}

TEST(UIFontAtlasUploadCoalescerTests, ResetAnchorsTheObservedGeneration)
{
    NLS::Render::UIFontAtlasUploadCoalescer coalescer;

    EXPECT_TRUE(coalescer.ShouldDeferUpload(5u));
    coalescer.Reset(9u);
    EXPECT_FALSE(coalescer.ShouldDeferUpload(9u));
    EXPECT_TRUE(coalescer.ShouldDeferUpload(10u));
}
