#include <gtest/gtest.h>

#include "Assets/AssetThumbnailService.h"
#include "Assets/AudioWaveform.h"
#include "Assets/AssetThumbnailPack.h"
#include "Guid.h"

#include <fstream>
#include <sstream>

#if defined(_MSC_VER)
    #include <share.h>
#endif

namespace
{
using namespace NLS::Editor;
}

TEST(AssetThumbnailSizingTests, ProjectGridSizesMatchImportedTexturesAndTheirSpriteChildren)
{
    const auto odd = ComputeStaticPreviewTextureSize(301u, 159u, 128u, 128u);
    EXPECT_EQ(odd.width, 128u);
    EXPECT_EQ(odd.height, 68u);
    const auto small = ComputeStaticPreviewTextureSize(13u, 7u, 128u, 128u);
    EXPECT_EQ(small.width, 13u);
    EXPECT_EQ(small.height, 7u);
    const auto sheet = ComputeStaticPreviewTextureSize(41u, 27u, 128u, 128u);
    EXPECT_EQ(sheet.width, 41u);
    EXPECT_EQ(sheet.height, 27u);
    const auto child = ComputeStaticPreviewSpriteSize(41u, 27u, 128u);
    EXPECT_EQ(child.width, 82u);
    EXPECT_EQ(child.height, 54u);
}

TEST(AssetThumbnailSizingTests, HalfPixelDimensionsRoundToEvenOnBothAxes)
{
    const auto wide = ComputeStaticPreviewTextureSize(256u, 129u, 128u, 128u);
    EXPECT_EQ(wide.width, 128u);
    EXPECT_EQ(wide.height, 64u);
    const auto tall = ComputeStaticPreviewTextureSize(133u, 256u, 128u, 128u);
    EXPECT_EQ(tall.width, 66u);
    EXPECT_EQ(tall.height, 128u);
    const auto odd = ComputeStaticPreviewTextureSize(256u, 131u, 128u, 128u);
    EXPECT_EQ(odd.height, 66u);
}

TEST(AssetThumbnailSizingTests, SinglePixelBoundsTakePrecedenceOverMinimumPreviewSize)
{
    const auto vertical = ComputeStaticPreviewTextureSize(32u, 256u, 1u, 16u);
    EXPECT_EQ(vertical.width, 1u);
    EXPECT_EQ(vertical.height, 8u);
    const auto horizontal = ComputeStaticPreviewTextureSize(256u, 32u, 16u, 1u);
    EXPECT_EQ(horizontal.width, 8u);
    EXPECT_EQ(horizontal.height, 1u);
}

TEST(AssetThumbnailSizingTests, TextureSizeFitsBoxAndKeepsSmallSources)
{
    const auto wide = ComputeStaticPreviewTextureSize(512, 128, 128, 128);
    EXPECT_EQ(wide.width, 128u);
    EXPECT_EQ(wide.height, 32u);

    const auto small = ComputeStaticPreviewTextureSize(24, 12, 128, 128);
    EXPECT_EQ(small.width, 24u);
    EXPECT_EQ(small.height, 12u);

    const auto strip = ComputeStaticPreviewTextureSize(1024, 1, 128, 128);
    EXPECT_EQ(strip.width, 128u);
    EXPECT_EQ(strip.height, 2u);

    const auto exact = ComputeStaticPreviewTextureSize(128, 128, 128, 128);
    EXPECT_EQ(exact.width, 128u);
    EXPECT_EQ(exact.height, 128u);

    const auto empty = ComputeStaticPreviewTextureSize(0, 0, 128, 128);
    EXPECT_EQ(empty.width, 0u);
    EXPECT_EQ(empty.height, 0u);
}

// T08: non-polygon sprite integer upscale toward 64px.
TEST(AssetThumbnailSizingTests, SpriteSizeUpscalesSmallSpritesByIntegerRatio)
{
    const auto small = ComputeStaticPreviewSpriteSize(24, 12, 128);
    EXPECT_EQ(small.width, 72u);
    EXPECT_EQ(small.height, 36u);

    const auto large = ComputeStaticPreviewSpriteSize(512, 128, 128);
    EXPECT_EQ(large.width, 128u);
    EXPECT_EQ(large.height, 32u);

    const auto medium = ComputeStaticPreviewSpriteSize(100, 100, 128);
    EXPECT_EQ(medium.width, 100u);
    EXPECT_EQ(medium.height, 100u);
}

TEST(AssetThumbnailSizingTests, ShortWaveformInterpolatesChannelsAndRetainsQuietEdges)
{
    const float pcm[]{0.0f, 0.5f, 1.0f, -0.5f};
    const auto wave = NLS::Core::BuildAudioWaveform(pcm, 2u);
    ASSERT_TRUE(wave);
    ASSERT_EQ(wave->peaks.size(), 4096u);
    EXPECT_FLOAT_EQ(wave->peaks[0].maximum, 0.005f);
    EXPECT_FLOAT_EQ(wave->peaks[1].minimum, 0.495f);
    EXPECT_FLOAT_EQ(wave->peaks[2048].maximum, 0.505f);
    EXPECT_FLOAT_EQ(wave->peaks[2049].minimum, -0.005f);
    EXPECT_LT(wave->peaks.back().maximum, -0.49f);
}

TEST(AssetThumbnailSizingTests, LongWaveformUsesFixedWindowsAtFractionalPositions)
{
    std::vector<float> pcm(4096, 0.0f);
    pcm[1] = 0.75f;
    pcm[2] = -0.75f;
    pcm.back() = 1.0f;
    const auto wave = NLS::Core::BuildAudioWaveform(pcm, 1u);
    ASSERT_TRUE(wave);
    EXPECT_FLOAT_EQ(wave->peaks[0].maximum, 0.75f);
    EXPECT_FLOAT_EQ(wave->peaks[1].maximum, 0.75f);
    EXPECT_FLOAT_EQ(wave->peaks[1].minimum, -0.75f);
    EXPECT_FLOAT_EQ(wave->peaks.back().maximum, 0.005f);
    std::atomic_bool cancelled{true};
    EXPECT_FALSE(NLS::Core::BuildAudioWaveform(pcm, 1u, &cancelled));
    EXPECT_FALSE(NLS::Core::BuildAudioWaveform(std::span<const float>(pcm).first(3), 2u));
}

// T09: layered array preview layout (1/12 offsets, max six layers).
TEST(AssetThumbnailSizingTests, LayeredPreviewStacksUpToSixLayers)
{
    const auto makeLayer = [](uint8_t red, uint8_t green, uint8_t blue) {
        AssetThumbnailLayerImage layer;
        layer.width = 8u;
        layer.height = 8u;
        layer.rowPitch = 8u * 4u;
        return layer;
    };
    std::vector<std::vector<uint8_t>> storage(8);
    std::vector<AssetThumbnailLayerImage> layers;
    for (uint32_t i = 0; i < 8u; ++i)
    {
        storage[i].assign(8u * 8u * 4u, 0u);
        for (size_t pixel = 0; pixel < 64u; ++pixel)
        {
            storage[i][pixel * 4u + 0u] = static_cast<uint8_t>(i * 30u);
            storage[i][pixel * 4u + 3u] = 255u;
        }
    }
    for (uint32_t i = 0; i < 8u; ++i)
    {
        auto layer = makeLayer(0, 0, 0);
        layer.pixels = storage[i].data();
        layers.push_back(layer);
    }

    const auto composed = ComposeLayeredTexturePreview(layers, 128);
    ASSERT_EQ(composed.width, 128u);
    ASSERT_EQ(composed.height, 128u);
    const auto pixelAt = [&composed](uint32_t x, uint32_t y) {
        return composed.pixels.data() +
            (static_cast<size_t>(y) * composed.width + x) * 4u;
    };
    // Layer 0 (red channel 0) covers the bottom-left and is drawn on top.
    EXPECT_EQ(pixelAt(5, 120)[0], 0u);
    EXPECT_EQ(pixelAt(5, 120)[3], 255u);
    // Only the sixth layer (index 5, red 150) reaches the top-right corner.
    EXPECT_EQ(pixelAt(120, 5)[0], 150u);
    EXPECT_EQ(pixelAt(120, 5)[3], 255u);
    // Outside every layer stays transparent.
    EXPECT_EQ(pixelAt(5, 5)[3], 0u);
}

// Texture3D preview uses the median depth slice, sized like a plain texture.
TEST(AssetThumbnailSizingTests, Texture3DSlicePreviewUsesMedianSlice)
{
    std::vector<std::vector<uint8_t>> storage(5);
    std::vector<AssetThumbnailLayerImage> slices;
    for (uint32_t i = 0; i < 5u; ++i)
    {
        storage[i].assign(8u * 8u * 4u, 0u);
        for (size_t pixel = 0; pixel < 64u; ++pixel)
        {
            storage[i][pixel * 4u + 0u] = static_cast<uint8_t>(i * 40u);
            storage[i][pixel * 4u + 3u] = 255u;
        }
        AssetThumbnailLayerImage slice;
        slice.pixels = storage[i].data();
        slice.width = 8u;
        slice.height = 8u;
        slice.rowPitch = 8u * 4u;
        slices.push_back(slice);
    }

    const auto composed = ComposeTexture3DSlicePreview(slices, 128);
    ASSERT_EQ(composed.width, 8u);
    ASSERT_EQ(composed.height, 8u);
    ASSERT_EQ(composed.pixels.size(), 8u * 8u * 4u);
    // Median slice index 2 has red channel 80 on every pixel.
    EXPECT_EQ(composed.pixels[0], 80u);
    EXPECT_EQ(composed.pixels[4], 80u);
    EXPECT_EQ(composed.pixels[3], 255u);

    const auto empty = ComposeTexture3DSlicePreview({}, 128);
    EXPECT_TRUE(empty.pixels.empty());
    EXPECT_EQ(empty.width, 0u);
}

// Packed thumbnail store: blobs and footer metadata round-trip through one file.
TEST(AssetThumbnailSizingTests, PackRoundTripsEntriesBlobsAndPresentations)
{
    const auto packPath = std::filesystem::path(::testing::TempDir()) /
        "nullus-thumb-pack-roundtrip" / "ab" / "0123456789abcdef.info";
    std::filesystem::remove_all(packPath.parent_path().parent_path());

    AssetThumbnailPackEntry fresh;
    fresh.cacheKey = "cache-key-1";
    fresh.presentationKey = "presentation-key-1";
    fresh.statusToken = "fresh";
    fresh.assetId = "12345678123456781234567812345678";
    fresh.sourceAssetPath = "Assets/hero.png";
    fresh.thumbnailKind = 1u;
    fresh.requestedSize = 128u;
    fresh.dependencyStamp = "stamp-1";
    fresh.imagePath = "Library/AssetThumbnails/ab/cache-key-1.png";
    fresh.imageSize = 4u;
    fresh.imageHash = "hash-1";
    fresh.freshnessInputs = {{"asset", "a1"}, {"artifact", "b2"}};
    fresh.blob = {0x89, 'P', 'N', 'G'};

    AssetThumbnailPackEntry failed;
    failed.cacheKey = "cache-key-2";
    failed.presentationKey = "presentation-key-1";
    failed.statusToken = "failed";
    failed.diagnostic = "thumbnail-generation-failed";

    AssetThumbnailPackPresentation presentation;
    presentation.presentationKey = "presentation-key-1";
    presentation.currentCacheKey = "cache-key-1";
    presentation.previousCacheKey = "cache-key-2";
    presentation.committedRevision = 7u;
    presentation.committedSessionId = 3u;

    ASSERT_TRUE(WriteAssetThumbnailPack(packPath, {fresh, failed}, {presentation}));

    std::vector<AssetThumbnailPackEntry> entries;
    std::vector<AssetThumbnailPackPresentation> presentations;
    ASSERT_TRUE(ReadAssetThumbnailPack(packPath, entries, presentations));
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0].cacheKey, "cache-key-1");
    EXPECT_EQ(entries[0].statusToken, "fresh");
    EXPECT_EQ(entries[0].dependencyStamp, "stamp-1");
    EXPECT_EQ(entries[0].imageHash, "hash-1");
    EXPECT_EQ(entries[0].imagePath, "Library/AssetThumbnails/ab/cache-key-1.png");
    ASSERT_EQ(entries[0].freshnessInputs.size(), 2u);
    EXPECT_EQ(entries[0].freshnessInputs[1].first, "artifact");
    EXPECT_EQ(entries[0].freshnessInputs[1].second, "b2");
    EXPECT_TRUE(entries[0].blob.empty());
    EXPECT_EQ(entries[1].statusToken, "failed");
    EXPECT_EQ(entries[1].diagnostic, "thumbnail-generation-failed");
    ASSERT_EQ(presentations.size(), 1u);
    EXPECT_EQ(presentations[0].currentCacheKey, "cache-key-1");
    EXPECT_EQ(presentations[0].previousCacheKey, "cache-key-2");
    EXPECT_EQ(presentations[0].committedRevision, 7u);

    ASSERT_TRUE(ReadAssetThumbnailPack(packPath, entries, presentations, true));
    ASSERT_EQ(entries[0].blob.size(), 4u);
    EXPECT_EQ(entries[0].blob[0], 0x89u);
    EXPECT_EQ(entries[0].blob[1], static_cast<uint8_t>('P'));

    // Rewriting replaces the whole pack; dropped entries are gone.
    ASSERT_TRUE(WriteAssetThumbnailPack(packPath, {failed}, {}));
    ASSERT_TRUE(ReadAssetThumbnailPack(packPath, entries, presentations, true));
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].cacheKey, "cache-key-2");
    EXPECT_TRUE(presentations.empty());

    // A truncated file is rejected instead of returning partial records.
    {
        std::ofstream corrupt(packPath, std::ios::binary | std::ios::trunc);
        corrupt << "NLUS";
    }
    EXPECT_FALSE(ReadAssetThumbnailPack(packPath, entries, presentations));

    std::filesystem::remove_all(packPath.parent_path().parent_path());
}

TEST(AssetThumbnailSizingTests, PackUpdatePreservesSiblingsAndRebuildsOnlyMissingOrMalformedFiles)
{
    const auto path = std::filesystem::path(::testing::TempDir()) / ("thumbnail-" + NLS::Guid::New().ToString() + ".info");
    std::vector<AssetThumbnailPackEntry> entries(1);
    std::vector<AssetThumbnailPackPresentation> presentations(1);
    ASSERT_TRUE(ReadAssetThumbnailPackForUpdate(path, entries, presentations));
    EXPECT_TRUE(entries.empty());
    EXPECT_TRUE(presentations.empty());

    AssetThumbnailPackEntry first;
    first.cacheKey = "mesh-a";
    first.statusToken = "fresh";
    first.blob = {1, 2, 3};
    ASSERT_TRUE(WriteAssetThumbnailPack(path, {first}, {}));
    ASSERT_TRUE(ReadAssetThumbnailPackForUpdate(path, entries, presentations));
    ASSERT_EQ(entries.size(), 1u);
    auto second = first;
    second.cacheKey = "mesh-b";
    second.blob = {4, 5};
    entries.push_back(second);
    ASSERT_TRUE(WriteAssetThumbnailPack(path, entries, presentations));
    std::vector<uint8_t> output;
    ASSERT_TRUE(ReadAssetThumbnailPackImage(path, first.cacheKey, "fresh", output));
    EXPECT_EQ(output, first.blob);
    ASSERT_TRUE(ReadAssetThumbnailPackImage(path, second.cacheKey, "fresh", output));
    EXPECT_EQ(output, second.blob);

    std::ofstream(path, std::ios::binary | std::ios::trunc) << "broken footer";
    EXPECT_FALSE(ReadAssetThumbnailPackImage(path, first.cacheKey, "fresh", output));
    EXPECT_TRUE(output.empty());
    ASSERT_TRUE(ReadAssetThumbnailPackForUpdate(path, entries, presentations));
    EXPECT_TRUE(entries.empty());
    EXPECT_TRUE(presentations.empty());
    std::filesystem::remove(path);
}

#if defined(_MSC_VER)
TEST(AssetThumbnailSizingTests, UnreadablePackIsNotTreatedAsAnEmptyUpdate)
{
    const auto path = std::filesystem::path(::testing::TempDir()) / ("thumbnail-" + NLS::Guid::New().ToString() + ".info");
    AssetThumbnailPackEntry entry;
    entry.cacheKey = "mesh";
    entry.statusToken = "fresh";
    entry.blob = {1, 2, 3};
    ASSERT_TRUE(WriteAssetThumbnailPack(path, {entry}, {}));

    std::vector<AssetThumbnailPackEntry> entries;
    std::vector<AssetThumbnailPackPresentation> presentations;
    {
        const std::ofstream busy(path, std::ios::binary | std::ios::app, _SH_DENYRD);
        ASSERT_TRUE(busy.is_open());
        EXPECT_FALSE(ReadAssetThumbnailPackForUpdate(path, entries, presentations));
    }
    ASSERT_TRUE(ReadAssetThumbnailPackForUpdate(path, entries, presentations));
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries.front().blob, entry.blob);
    std::filesystem::remove(path);
}
#endif

namespace
{
class SelectedImageStream final : public std::stringbuf
{
public:
    SelectedImageStream(const std::string& bytes, const size_t imageStart, const size_t imageEnd, const size_t metadataStart)
        : std::stringbuf(bytes, std::ios::in), m_imageStart(imageStart), m_imageEnd(imageEnd), m_metadataStart(metadataStart)
    {
    }

    bool readOtherImage = false;

protected:
    std::streamsize xsgetn(char* destination, std::streamsize count) override
    {
        const auto start = static_cast<size_t>(gptr() - eback());
        if (start < m_metadataStart && (start < m_imageStart || start + count > m_imageEnd))
        {
            readOtherImage = true;
            return 0;
        }
        return std::stringbuf::xsgetn(destination, count);
    }

private:
    size_t m_imageStart;
    size_t m_imageEnd;
    size_t m_metadataStart;
};

std::string MakeSiblingPack()
{
    const auto path = std::filesystem::path(::testing::TempDir()) / ("thumbnail-" + NLS::Guid::New().ToString() + ".info");
    AssetThumbnailPackEntry first;
    first.statusToken = "fresh";
    first.cacheKey = "first";
    first.blob = {1, 2, 3};
    auto middle = first;
    middle.cacheKey = "middle";
    middle.blob = {4, 5};
    auto last = first;
    last.cacheKey = "last";
    last.blob = {6, 7, 8, 9};
    std::string bytes;
    if (WriteAssetThumbnailPack(path, {first, middle, last}, {}))
    {
        std::ifstream input(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    std::filesystem::remove(path);
    return bytes;
}
} // namespace

TEST(AssetThumbnailSizingTests, SingleImageReadLeavesSiblingPayloadsUntouched)
{
    const auto bytes = MakeSiblingPack();
    ASSERT_GT(bytes.size(), 9u);
    SelectedImageStream buffer(bytes, 3, 5, 9);
    std::istream input(&buffer);
    std::vector<uint8_t> output;
    ASSERT_TRUE(ReadAssetThumbnailPackImage(input, "middle", "fresh", output));
    EXPECT_EQ(output, (std::vector<uint8_t>{4, 5}));
    EXPECT_FALSE(buffer.readOtherImage);
}

TEST(AssetThumbnailSizingTests, MissingOrWrongStatusDoesNotReadPayloads)
{
    const auto bytes = MakeSiblingPack();
    ASSERT_GT(bytes.size(), 9u);
    SelectedImageStream buffer(bytes, 0, 0, 9);
    std::istream input(&buffer);
    std::vector<uint8_t> output{8};
    EXPECT_FALSE(ReadAssetThumbnailPackImage(input, "missing", "fresh", output));
    EXPECT_TRUE(output.empty());
    EXPECT_FALSE(ReadAssetThumbnailPackImage(input, "first", "failed", output));
    EXPECT_FALSE(buffer.readOtherImage);
}

TEST(AssetThumbnailSizingTests, RejectsImageOffsetInsideDirectoryBeforeReadingPixels)
{
    auto bytes = MakeSiblingPack();
    ASSERT_GT(bytes.size(), 9u + 24u);
    bytes[9u + 20u] = 9;
    SelectedImageStream buffer(bytes, 0, 0, 9);
    std::istream input(&buffer);
    std::vector<uint8_t> output{1, 2};
    EXPECT_FALSE(ReadAssetThumbnailPackImage(input, "first", "fresh", output));
    EXPECT_TRUE(output.empty());
    EXPECT_FALSE(buffer.readOtherImage);
}
