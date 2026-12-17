#include "Rendering/Assets/TextureFileIcon.h"

#include "Assets/ArtifactReader.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/LocalIdentifier.h"
#include "Rendering/Assets/TextureMipGenerator.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace NLS::Render
{
namespace
{
constexpr char kIconCodec[] = "texture-file-icon";
constexpr uint32_t kIconVersion = 1u;
constexpr uint32_t kSize = TextureFileIcon::Size;
constexpr size_t kBytes = kSize * kSize * 4u;

struct Axis
{
    uint32_t first;
    uint32_t second;
    uint32_t weight;
};

Axis LocateTexel(uint32_t index, uint32_t source, uint32_t target)
{
    // Shrinking samples pixel centres. Enlarging aligns the outside texels.
    constexpr uint64_t unit = 1ull << 16;
    const uint64_t step = source > target ? source * unit / target : (source - 1u) * unit / (std::max)(target - 1u, 1u);
    const auto position = index * step + (source > target ? (step - unit) / 2u : 0u);
    const auto first = static_cast<uint32_t>(position >> 16);
    return {first, (std::min)(source - 1u, first + 1u), static_cast<uint32_t>(position & 65535u)};
}

uint8_t Blend(uint32_t a, uint32_t b, uint32_t weight)
{
    weight >>= 8u;
    return static_cast<uint8_t>((a * (256u - weight) + b * weight) >> 8u);
}

void FilterPixel(const uint8_t* pixels, uint32_t pitch, Axis x, Axis y, uint8_t* out)
{
    const auto* row0 = pixels + size_t(y.first) * pitch;
    const auto* row1 = pixels + size_t(y.second) * pitch;
    for (uint32_t c = 0u; c < 4u; ++c)
    {
        const auto a = Blend(row0[4u * x.first + c], row0[4u * x.second + c], x.weight);
        const auto b = Blend(row1[4u * x.first + c], row1[4u * x.second + c], x.weight);
        out[c] = Blend(a, b, y.weight);
    }
}

using LinearTexel = std::array<float, 4>;

struct FilterRows
{
    uint32_t height;
    std::vector<Axis> columns;
    std::vector<LinearTexel> lower;
    std::vector<LinearTexel> upper;
};

bool ValidIconPixels(const TextureArtifactMip& mip)
{
    return mip.width && mip.height && mip.HasPixels() && uint64_t(mip.width) * 4u == mip.rowPitch && uint64_t(mip.rowPitch) * mip.height <= mip.PixelSize();
}

TextureArtifactMip FilterIconMip(const TextureArtifactMip& base, uint32_t level, bool srgb)
{
    // The platform mip chain already has byte quantization or normal renormalization.
    // Only two source rows per level are needed to retain the linear values for the icon.
    std::vector<FilterRows> filters(level);
    auto width = base.width;
    auto height = base.height;
    for (auto& filter : filters)
    {
        filter.height = height;
        filter.lower.resize(width);
        filter.upper.resize(width);
        const auto nextWidth = NextTextureMipDimension(width);
        filter.columns.reserve(nextWidth);
        for (uint32_t x = 0; x < nextWidth; ++x)
            filter.columns.push_back(LocateTexel(x, width, nextWidth));
        width = nextWidth;
        height = NextTextureMipDimension(height);
    }

    static const auto linear = []()
    {
        std::array<float, 256> lut{};
        for (size_t i = 0; i < lut.size(); ++i)
            lut[i] = SrgbToLinear(static_cast<uint8_t>(i));
        return lut;
    }();
    const auto readRow = [&](auto&& self, uint32_t depth, uint32_t y, LinearTexel* target) -> void
    {
        if (depth == 0u)
        {
            const auto* src = base.PixelData() + size_t(base.height - 1u - y) * base.rowPitch;
            for (uint32_t x = 0; x < base.width; ++x, src += 4)
            {
                target[x] = srgb ?
                                LinearTexel{linear[src[0]], linear[src[1]], linear[src[2]], float(src[3])} :
                                LinearTexel{float(src[0]), float(src[1]), float(src[2]), float(src[3])};
            }
            return;
        }
        auto& rows = filters[depth - 1u];
        const auto row = LocateTexel(y, rows.height, NextTextureMipDimension(rows.height));
        auto* lower = rows.lower.data();
        auto* upper = row.first == row.second ? lower : rows.upper.data();
        self(self, depth - 1u, row.first, lower);
        if (lower != upper)
            self(self, depth - 1u, row.second, upper);
        const float fy = row.weight / 65536.0f;
        for (const auto& column : rows.columns)
        {
            const float fx = column.weight / 65536.0f;
            for (uint32_t c = 0; c < 4u; ++c)
            {
                const auto a = lower[column.first][c] * (1.0f - fx) + lower[column.second][c] * fx;
                const auto b = upper[column.first][c] * (1.0f - fx) + upper[column.second][c] * fx;
                (*target)[c] = a * (1.0f - fy) + b * fy;
            }
            ++target;
        }
    };

    std::vector<LinearTexel> row(width);
    std::vector<uint8_t> pixels(size_t(width) * height * 4u);
    for (uint32_t y = 0; y < height; ++y)
    {
        readRow(readRow, level, y, row.data());
        auto* dst = pixels.data() + size_t(height - 1u - y) * width * 4u;
        for (const auto& texel : row)
        {
            for (uint32_t c = 0; c < 4u; ++c)
                *dst++ = srgb && c < 3u ? LinearToSrgb(texel[c]) : static_cast<uint8_t>(std::lround(texel[c]));
        }
    }
    return MakeTextureMip(TextureFormat::RGBA8, level, width, height, std::move(pixels));
}
} // namespace

void ExtendTransparentPreviewColors(std::vector<uint8_t>& pixels, uint32_t width, uint32_t height)
{
    const size_t count = static_cast<size_t>(width) * height;
    if (count == 0u || count > pixels.size() / 4u)
        return;

    size_t transparent = 0u;
    for (size_t i = 0; i < count; ++i)
        transparent += pixels[i * 4u + 3u] == 0u;
    if (transparent == 0u || transparent == count)
        return;

    // Five jump-flood passes reach at most 31 texels. Each pass reads only the previous one.
    struct Offset
    {
        int8_t x = 0;
        int8_t y = 0;

        int Distance() const
        {
            return std::abs(x) + std::abs(y);
        }
    };
    constexpr int8_t missing = 32;
    std::vector<Offset> previous(count);
    std::vector<Offset> next(count);
    for (size_t i = 0; i < count; ++i)
    {
        if (pixels[i * 4u + 3u] == 0u)
            previous[i].x = missing;
    }

    for (uint32_t step = 16u; step != 0u; step >>= 1u)
    {
        if (step >= width && step >= height)
            continue;
        const auto jump = static_cast<int>(step);
        const size_t stride = static_cast<size_t>(step) * width;
        for (uint32_t y = 0; y < height; ++y)
        {
            const size_t row = static_cast<size_t>(y) * width;
            for (uint32_t x = 0; x < width; ++x)
            {
                const size_t index = row + x;
                if (pixels[index * 4u + 3u] != 0u)
                    continue;

                auto best = previous[index];
                const auto consider = [&](size_t neighbor, int dx, int dy)
                {
                    const auto offset = previous[neighbor];
                    if (offset.x == missing)
                        return;
                    const Offset candidate{static_cast<int8_t>(dx + offset.x), static_cast<int8_t>(dy + offset.y)};
                    if (candidate.Distance() < best.Distance())
                        best = candidate;
                };

                // Ties keep the first candidate in left, right, bottom, top order.
                if (x >= step)
                    consider(index - step, -jump, 0);
                if (x + step < width)
                    consider(index + step, jump, 0);
                if (y + step < height)
                    consider(index + stride, 0, jump);
                if (y >= step)
                    consider(index - stride, 0, -jump);
                next[index] = best;
            }
        }
        previous.swap(next);
    }
    for (size_t i = 0; i < count; ++i)
    {
        const auto offset = previous[i];
        if (offset.x == missing || offset.Distance() == 0)
            continue;
        const auto donor = static_cast<ptrdiff_t>(i) + static_cast<ptrdiff_t>(offset.y) * width + offset.x;
        std::copy_n(pixels.data() + donor * 4, 3u, pixels.data() + i * 4u);
    }
}

std::optional<TextureFileIcon> BuildTextureFileIcon(
    const TextureArtifactData& source,
    bool alphaIsTransparency,
    bool normalMap,
    TextureFormat format,
    TextureFileIconMipSource mipSource)
{
    if (source.dimension != TextureDimension::Texture2D || source.arrayLayers != 1u || !source.width || !source.height || source.format != TextureFormat::RGBA8 || source.mips.empty())
        return std::nullopt;

    const auto longer = (std::max)(source.width, source.height);
    const auto fit = [longer](uint32_t length)
    {
        return static_cast<uint32_t>((uint64_t(length) * kSize + longer - 1u) / longer);
    };
    const auto width = fit(source.width);
    const auto height = fit(source.height);
    const auto exponent = [](uint32_t size)
    { return std::bit_width(size - 1u); };
    const auto level = (std::max)(0, (std::max)(int(exponent(source.width)) - int(exponent(width)), int(exponent(source.height)) - int(exponent(height))));
    const auto selected = static_cast<uint32_t>((std::min)(size_t(level), source.mips.size() - 1u));
    std::optional<TextureArtifactMip> filtered;
    if (selected && mipSource == TextureFileIconMipSource::FilterFromBase)
    {
        const auto& base = source.mips.front();
        if (base.width != source.width || base.height != source.height || !ValidIconPixels(base))
            return std::nullopt;
        filtered = FilterIconMip(base, selected, source.colorSpace == TextureArtifactColorSpace::Srgb);
    }
    const auto& mip = filtered ? *filtered : source.mips[selected];
    if (!ValidIconPixels(mip))
        return std::nullopt;

    auto* pixels = mip.PixelData();
    std::vector<uint8_t> extended;
    TextureFileIcon icon;
    for (uint32_t y = 0u; y < height; ++y)
    {
        auto row = LocateTexel(y, mip.height, height);
        row.first = mip.height - 1u - row.first;
        row.second = mip.height - 1u - row.second;
        const auto outY = kSize - 1u - ((kSize - height) / 2u + y);
        auto* dst = icon.pixels.data() + (outY * kSize + (kSize - width) / 2u) * 4u;
        for (uint32_t x = 0u; x < width; ++x, dst += 4)
        {
            const auto col = LocateTexel(x, mip.width, width);
            if (alphaIsTransparency && extended.empty())
            {
                const auto transparent = [&](uint32_t sx, uint32_t sy)
                {
                    return pixels[size_t(sy) * mip.rowPitch + sx * 4u + 3u] == 0u;
                };
                if (transparent(col.first, row.first) || transparent(col.second, row.first) || transparent(col.first, row.second) || transparent(col.second, row.second))
                {
                    extended.assign(pixels, pixels + mip.PixelSize());
                    ExtendTransparentPreviewColors(extended, mip.width, mip.height);
                    pixels = extended.data();
                }
            }
            FilterPixel(pixels, mip.rowPitch, col, row, dst);
            if (!y)
            {
                dst[3] = 0u;
                continue;
            }
            if (format == TextureFormat::BC5)
            {
                dst[2] = 0u;
                if (normalMap)
                {
                    const float nx = dst[0] * (2.0f / 255.0f) - 1.0f;
                    const float ny = dst[1] * (2.0f / 255.0f) - 1.0f;
                    // Invalid XY pairs use the upper endpoint instead of a grazing normal.
                    const float zSquared = 1.0f - nx * nx - ny * ny;
                    dst[2] = zSquared < 0.0f ? 255u : static_cast<uint8_t>(127.5f * (1.0f + std::sqrt(zSquared)));
                }
            }
            if (!alphaIsTransparency || format == TextureFormat::BC5)
                dst[3] = 255u;
        }
    }
    return icon;
}

bool AppendTextureFileIcon(Core::ArtifactPayload& artifact, int64_t primaryId, const TextureFileIcon& icon)
{
    if (artifact.artifactType != Core::ArtifactType::Texture || primaryId <= 0 || artifact.payload.empty() || !artifact.objectTypes.empty())
        return false;
    const auto offset = artifact.payload.size();
    if (artifact.objects.empty())
        artifact.objects.push_back({primaryId, 0u, 0u, offset});
    artifact.objectTypes.push_back({Core::ArtifactType::Texture, kIconCodec, kIconVersion, kIconCodec, {}});
    artifact.objects.push_back({TextureFileIcon::ObjectId, 1u, offset, kBytes});
    artifact.payload.insert(artifact.payload.end(), icon.pixels.begin(), icon.pixels.end());
    return true;
}

uint64_t TexturePayloadSize(const Core::SerializedFileMetadata& metadata, uint64_t bytes)
{
    const auto* icon = metadata.FindObject(TextureFileIcon::ObjectId);
    if (!icon)
        return bytes;
    if (icon->typeIndex != 1u || metadata.types.size() != 2u || icon->byteSize != kBytes || bytes <= kBytes || icon->byteStart != bytes - kBytes)
        return 0u;
    const auto& type = metadata.types[icon->typeIndex];
    if (type.artifactType != Core::ArtifactType::Texture || type.codecId != kIconCodec || type.schemaVersion != kIconVersion)
        return 0u;
    return icon->byteStart;
}

std::optional<TextureFileIcon> LoadTextureFileIcon(
    const std::filesystem::path& path, const Core::AssetId& sourceId, const std::string& subAssetKey)
{
    const auto portable = Core::TryMakePortableContentArtifactPath(path.generic_string());
    if (!sourceId.IsValid() || (!portable.empty() && !Core::IsRuntimeArtifactPathAuthorized(portable)))
        return std::nullopt;
    Core::SerializedFileFileStream stream(path);
    const auto prefix = stream.ReadPrefix(Core::ArtifactType::Texture, Core::ArtifactSchemaVersion(Core::ArtifactType::Texture), 0u, 1024u * 1024u);
    if (!prefix)
        return std::nullopt;
    const auto& metadata = prefix->metadata;
    if (metadata.sourceAssetId != sourceId || (!subAssetKey.empty() && metadata.subAssetKey != subAssetKey))
        return std::nullopt;
    const auto size = TexturePayloadSize(metadata, prefix->payloadSize);
    if (!size || size == prefix->payloadSize)
        return std::nullopt;
    const auto* primary = metadata.FindObject(Core::MakeLocalIdentifierInFile(sourceId.GetGuid(), metadata.subAssetKey));
    if (!primary || primary->byteStart || primary->typeIndex || !primary->byteSize || primary->byteSize > size)
        return std::nullopt;
    const auto bytes = stream.ReadObject(*prefix, TextureFileIcon::ObjectId, kBytes);
    if (!bytes || bytes->size() != kBytes)
        return std::nullopt;
    TextureFileIcon result;
    std::copy(bytes->begin(), bytes->end(), result.pixels.begin());
    return result;
}
} // namespace NLS::Render
