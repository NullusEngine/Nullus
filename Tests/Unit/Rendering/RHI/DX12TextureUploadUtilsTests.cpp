#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "Rendering/RHI/Backends/DX12/DX12TextureUploadUtils.h"

TEST(DX12TextureUploadUtilsTests, StagingFootprintsCoverWholeBlocksAtMipEdges)
{
    using namespace NLS::Render;
    const auto tiny = GetDX12TextureCopyFootprintExtent(TextureFormat::BC1, {1u, 2u, 1u});
    EXPECT_EQ(tiny.width, 4u);
    EXPECT_EQ(tiny.height, 4u);

    const auto edge = GetDX12TextureCopyFootprintExtent(TextureFormat::BC7, {7u, 5u, 1u});
    EXPECT_EQ(edge.width, 8u);
    EXPECT_EQ(edge.height, 8u);
    EXPECT_EQ(CalculateTextureSlicePitch(TextureFormat::BC7, edge.width, edge.height), 64u);

    const auto aligned = GetDX12TextureCopyFootprintExtent(TextureFormat::BC5, {8u, 4u, 1u});
    EXPECT_EQ(aligned.width, 8u);
    EXPECT_EQ(aligned.height, 4u);

    const auto raw = GetDX12TextureCopyFootprintExtent(TextureFormat::RGBA8, {7u, 5u, 3u});
    EXPECT_EQ(raw.width, 7u);
    EXPECT_EQ(raw.height, 5u);
    EXPECT_EQ(raw.depth, 3u);
}

TEST(DX12TextureUploadUtilsTests, BuildsSingleSubresourcePlanFor2DTexture)
{
    NLS::Render::RHITextureDesc desc;
    desc.extent.width = 4;
    desc.extent.height = 2;
    desc.extent.depth = 1;
    desc.dimension = NLS::Render::TextureDimension::Texture2D;
    desc.format = NLS::Render::TextureFormat::RGBA8;
    desc.mipLevels = 1;

    const auto plan = NLS::Render::BuildDX12TextureUploadPlan(desc);

    ASSERT_EQ(plan.subresources.size(), 1u);
    EXPECT_EQ(plan.totalBytes, 32u);

    const auto& subresource = plan.subresources[0];
    EXPECT_EQ(subresource.mipLevel, 0u);
    EXPECT_EQ(subresource.arrayLayer, 0u);
    EXPECT_EQ(subresource.width, 4u);
    EXPECT_EQ(subresource.height, 2u);
    EXPECT_EQ(subresource.depth, 1u);
    EXPECT_EQ(subresource.dataOffset, 0u);
    EXPECT_EQ(subresource.rowPitch, 16u);
    EXPECT_EQ(subresource.slicePitch, 32u);
}

TEST(DX12TextureUploadUtilsTests, BuildsPerFacePlanForCubeTexture)
{
    NLS::Render::RHITextureDesc desc;
    desc.extent.width = 2;
    desc.extent.height = 2;
    desc.extent.depth = 1;
    desc.dimension = NLS::Render::TextureDimension::TextureCube;
    desc.format = NLS::Render::TextureFormat::RGBA8;
    desc.mipLevels = 1;

    const auto plan = NLS::Render::BuildDX12TextureUploadPlan(desc);

    ASSERT_EQ(plan.subresources.size(), 6u);
    EXPECT_EQ(plan.totalBytes, 96u);

    for (size_t face = 0; face < plan.subresources.size(); ++face)
    {
        const auto& subresource = plan.subresources[face];
        EXPECT_EQ(subresource.mipLevel, 0u);
        EXPECT_EQ(subresource.arrayLayer, face);
        EXPECT_EQ(subresource.width, 2u);
        EXPECT_EQ(subresource.height, 2u);
        EXPECT_EQ(subresource.depth, 1u);
        EXPECT_EQ(subresource.dataOffset, face * 16u);
        EXPECT_EQ(subresource.rowPitch, 8u);
        EXPECT_EQ(subresource.slicePitch, 16u);
    }
}

TEST(DX12TextureUploadUtilsTests, PacksMipChainInDx12SubresourceOrder)
{
    NLS::Render::RHITextureDesc desc;
    desc.extent.width = 4;
    desc.extent.height = 4;
    desc.extent.depth = 1;
    desc.dimension = NLS::Render::TextureDimension::Texture2D;
    desc.format = NLS::Render::TextureFormat::RGBA8;
    desc.mipLevels = 3;

    const auto plan = NLS::Render::BuildDX12TextureUploadPlan(desc);

    ASSERT_EQ(plan.subresources.size(), 3u);
    EXPECT_EQ(plan.totalBytes, 84u);

    EXPECT_EQ(plan.subresources[0].mipLevel, 0u);
    EXPECT_EQ(plan.subresources[0].dataOffset, 0u);
    EXPECT_EQ(plan.subresources[0].rowPitch, 16u);
    EXPECT_EQ(plan.subresources[0].slicePitch, 64u);

    EXPECT_EQ(plan.subresources[1].mipLevel, 1u);
    EXPECT_EQ(plan.subresources[1].dataOffset, 64u);
    EXPECT_EQ(plan.subresources[1].rowPitch, 8u);
    EXPECT_EQ(plan.subresources[1].slicePitch, 16u);

    EXPECT_EQ(plan.subresources[2].mipLevel, 2u);
    EXPECT_EQ(plan.subresources[2].dataOffset, 80u);
    EXPECT_EQ(plan.subresources[2].rowPitch, 4u);
    EXPECT_EQ(plan.subresources[2].slicePitch, 4u);
}

TEST(DX12TextureUploadUtilsTests, BuildsCompressedBlockTexturePlanWithCeilBlockPitches)
{
    struct FormatCase
    {
        NLS::Render::TextureFormat format;
        size_t expectedTopRowPitch;
        size_t expectedTopSlicePitch;
        size_t expectedTotalBytes;
    };

    const std::array<FormatCase, 4u> cases{{
        {NLS::Render::TextureFormat::BC1, 16u, 32u, 48u},
        {NLS::Render::TextureFormat::BC3, 32u, 64u, 96u},
        {NLS::Render::TextureFormat::BC5, 32u, 64u, 96u},
        {NLS::Render::TextureFormat::BC7, 32u, 64u, 96u}
    }};

    for (const auto& formatCase : cases)
    {
        SCOPED_TRACE(static_cast<int>(formatCase.format));
        NLS::Render::RHITextureDesc desc;
        desc.extent.width = 8;
        desc.extent.height = 8;
        desc.extent.depth = 1;
        desc.dimension = NLS::Render::TextureDimension::Texture2D;
        desc.format = formatCase.format;
        desc.mipLevels = 3;

        const auto plan = NLS::Render::BuildDX12TextureUploadPlan(desc);

        ASSERT_EQ(plan.subresources.size(), 3u);
        EXPECT_EQ(plan.totalBytes, formatCase.expectedTotalBytes);
        EXPECT_EQ(plan.nativeTotalBytes, formatCase.expectedTotalBytes);

        EXPECT_EQ(plan.subresources[0].width, 8u);
        EXPECT_EQ(plan.subresources[0].height, 8u);
        EXPECT_EQ(plan.subresources[0].rowPitch, formatCase.expectedTopRowPitch);
        EXPECT_EQ(plan.subresources[0].slicePitch, formatCase.expectedTopSlicePitch);
        EXPECT_EQ(plan.subresources[0].nativeRowPitch, formatCase.expectedTopRowPitch);
        EXPECT_EQ(plan.subresources[0].nativeSlicePitch, formatCase.expectedTopSlicePitch);

        EXPECT_EQ(plan.subresources[1].width, 4u);
        EXPECT_EQ(plan.subresources[1].height, 4u);
        EXPECT_EQ(plan.subresources[1].dataOffset, formatCase.expectedTopSlicePitch);
        EXPECT_EQ(plan.subresources[1].rowPitch, formatCase.format == NLS::Render::TextureFormat::BC1 ? 8u : 16u);
        EXPECT_EQ(plan.subresources[1].slicePitch, formatCase.format == NLS::Render::TextureFormat::BC1 ? 8u : 16u);

        EXPECT_EQ(plan.subresources[2].width, 2u);
        EXPECT_EQ(plan.subresources[2].height, 2u);
        EXPECT_EQ(plan.subresources[2].rowPitch, formatCase.format == NLS::Render::TextureFormat::BC1 ? 8u : 16u);
        EXPECT_EQ(plan.subresources[2].slicePitch, formatCase.format == NLS::Render::TextureFormat::BC1 ? 8u : 16u);
    }
}

TEST(DX12TextureUploadUtilsTests, BuildsSingleMipCompressedPlanForUnalignedTopLevelDimensions)
{
    NLS::Render::RHITextureDesc desc;
    desc.extent.width = 2;
    desc.extent.height = 2;
    desc.extent.depth = 1;
    desc.dimension = NLS::Render::TextureDimension::Texture2D;
    desc.format = NLS::Render::TextureFormat::BC1;
    desc.mipLevels = 1;

    const auto plan = NLS::Render::BuildDX12TextureUploadPlan(desc);

    ASSERT_EQ(plan.subresources.size(), 1u);
    EXPECT_EQ(plan.totalBytes, 8u);
    EXPECT_EQ(plan.nativeTotalBytes, 8u);
    EXPECT_EQ(plan.subresources[0].rowPitch, 8u);
    EXPECT_EQ(plan.subresources[0].slicePitch, 8u);
    EXPECT_EQ(plan.subresources[0].nativeRowPitch, 8u);
    EXPECT_EQ(plan.subresources[0].nativeSlicePitch, 8u);
}

TEST(DX12TextureUploadUtilsTests, BuildsRgba16fSingleAndMultiMipPlans)
{
    NLS::Render::RHITextureDesc singleMipDesc;
    singleMipDesc.extent.width = 4;
    singleMipDesc.extent.height = 2;
    singleMipDesc.extent.depth = 1;
    singleMipDesc.dimension = NLS::Render::TextureDimension::Texture2D;
    singleMipDesc.format = NLS::Render::TextureFormat::RGBA16F;
    singleMipDesc.mipLevels = 1;

    const auto singleMipPlan = NLS::Render::BuildDX12TextureUploadPlan(singleMipDesc);

    ASSERT_EQ(singleMipPlan.subresources.size(), 1u);
    EXPECT_EQ(singleMipPlan.totalBytes, 64u);
    EXPECT_EQ(singleMipPlan.nativeTotalBytes, 64u);
    EXPECT_EQ(singleMipPlan.subresources[0].rowPitch, 32u);
    EXPECT_EQ(singleMipPlan.subresources[0].slicePitch, 64u);

    NLS::Render::RHITextureDesc multiMipDesc;
    multiMipDesc.extent.width = 4;
    multiMipDesc.extent.height = 4;
    multiMipDesc.extent.depth = 1;
    multiMipDesc.dimension = NLS::Render::TextureDimension::Texture2D;
    multiMipDesc.format = NLS::Render::TextureFormat::RGBA16F;
    multiMipDesc.mipLevels = 3;

    const auto multiMipPlan = NLS::Render::BuildDX12TextureUploadPlan(multiMipDesc);

    ASSERT_EQ(multiMipPlan.subresources.size(), 3u);
    EXPECT_EQ(multiMipPlan.totalBytes, 168u);
    EXPECT_EQ(multiMipPlan.nativeTotalBytes, 168u);
    EXPECT_EQ(multiMipPlan.subresources[0].rowPitch, 32u);
    EXPECT_EQ(multiMipPlan.subresources[0].slicePitch, 128u);
    EXPECT_EQ(multiMipPlan.subresources[1].dataOffset, 128u);
    EXPECT_EQ(multiMipPlan.subresources[1].rowPitch, 16u);
    EXPECT_EQ(multiMipPlan.subresources[1].slicePitch, 32u);
    EXPECT_EQ(multiMipPlan.subresources[2].dataOffset, 160u);
    EXPECT_EQ(multiMipPlan.subresources[2].rowPitch, 8u);
    EXPECT_EQ(multiMipPlan.subresources[2].slicePitch, 8u);
}

TEST(DX12TextureUploadUtilsTests, Builds3DTexturePlanWithoutTreatingDepthAsArrayLayers)
{
    NLS::Render::RHITextureDesc desc;
    desc.extent.width = 4;
    desc.extent.height = 4;
    desc.extent.depth = 4;
    desc.dimension = NLS::Render::TextureDimension::Texture3D;
    desc.format = NLS::Render::TextureFormat::R8;
    desc.mipLevels = 3;

    const auto plan = NLS::Render::BuildDX12TextureUploadPlan(desc);

    ASSERT_EQ(plan.subresources.size(), 3u);
    EXPECT_EQ(plan.totalBytes, 73u);

    EXPECT_EQ(plan.subresources[0].arrayLayer, 0u);
    EXPECT_EQ(plan.subresources[0].width, 4u);
    EXPECT_EQ(plan.subresources[0].height, 4u);
    EXPECT_EQ(plan.subresources[0].depth, 4u);
    EXPECT_EQ(plan.subresources[0].rowPitch, 4u);
    EXPECT_EQ(plan.subresources[0].slicePitch, 64u);

    EXPECT_EQ(plan.subresources[1].width, 2u);
    EXPECT_EQ(plan.subresources[1].height, 2u);
    EXPECT_EQ(plan.subresources[1].depth, 2u);
    EXPECT_EQ(plan.subresources[1].dataOffset, 64u);
    EXPECT_EQ(plan.subresources[1].rowPitch, 2u);
    EXPECT_EQ(plan.subresources[1].slicePitch, 8u);

    EXPECT_EQ(plan.subresources[2].width, 1u);
    EXPECT_EQ(plan.subresources[2].height, 1u);
    EXPECT_EQ(plan.subresources[2].depth, 1u);
    EXPECT_EQ(plan.subresources[2].dataOffset, 72u);
    EXPECT_EQ(plan.subresources[2].rowPitch, 1u);
    EXPECT_EQ(plan.subresources[2].slicePitch, 1u);
}

TEST(DX12TextureUploadUtilsTests, Builds2DArrayTexturePlanFromArrayLayers)
{
    NLS::Render::RHITextureDesc desc;
    desc.extent.width = 2;
    desc.extent.height = 2;
    desc.extent.depth = 1;
    desc.dimension = NLS::Render::TextureDimension::Texture2DArray;
    desc.format = NLS::Render::TextureFormat::RG8;
    desc.mipLevels = 1;
    desc.arrayLayers = 3;

    const auto plan = NLS::Render::BuildDX12TextureUploadPlan(desc);

    ASSERT_EQ(plan.subresources.size(), 3u);
    EXPECT_EQ(plan.totalBytes, 24u);
    for (size_t layer = 0; layer < plan.subresources.size(); ++layer)
    {
        EXPECT_EQ(plan.subresources[layer].arrayLayer, layer);
        EXPECT_EQ(plan.subresources[layer].dataOffset, layer * 8u);
        EXPECT_EQ(plan.subresources[layer].rowPitch, 4u);
        EXPECT_EQ(plan.subresources[layer].slicePitch, 8u);
    }
}

TEST(DX12TextureUploadUtilsTests, DescribesPackedRgb8UploadAsOpaqueRgba8Expansion)
{
    const auto semantics = NLS::Render::GetDX12TextureUploadFormatSemantics(
        NLS::Render::TextureFormat::RGB8);

    EXPECT_EQ(semantics.sourceBytesPerPixel, 3u);
    EXPECT_EQ(semantics.nativeBytesPerPixel, 4u);
    EXPECT_TRUE(semantics.expandsPackedRgbToRgba8);
    EXPECT_EQ(semantics.expandedAlpha, 255u);
    EXPECT_NE(semantics.description.find("RGB8"), std::string::npos);
    EXPECT_NE(semantics.description.find("RGBA8"), std::string::npos);
}

TEST(DX12TextureUploadUtilsTests, BuildsRgb8PlanWithSeparateSourceAndNativeRowPitch)
{
    NLS::Render::RHITextureDesc desc;
    desc.extent.width = 2;
    desc.extent.height = 1;
    desc.extent.depth = 1;
    desc.dimension = NLS::Render::TextureDimension::Texture2D;
    desc.format = NLS::Render::TextureFormat::RGB8;
    desc.mipLevels = 1;

    const auto plan = NLS::Render::BuildDX12TextureUploadPlan(desc);

    ASSERT_EQ(plan.subresources.size(), 1u);
    EXPECT_EQ(plan.totalBytes, 6u);
    EXPECT_EQ(plan.nativeTotalBytes, 8u);
    EXPECT_EQ(plan.subresources[0].rowPitch, 6u);
    EXPECT_EQ(plan.subresources[0].slicePitch, 6u);
    EXPECT_EQ(plan.subresources[0].nativeRowPitch, 8u);
    EXPECT_EQ(plan.subresources[0].nativeSlicePitch, 8u);
}

TEST(DX12TextureUploadUtilsTests, ExpandsPackedRgb8RowsToOpaqueRgba8Rows)
{
    const std::array<uint8_t, 6> source{
        10u, 20u, 30u,
        40u, 50u, 60u
    };
    std::array<uint8_t, 8> destination{};

    const auto result = NLS::Render::CopyDX12TextureUploadRow(
        NLS::Render::TextureFormat::RGB8,
        source.data(),
        source.size(),
        destination.data(),
        destination.size(),
        2u);

    ASSERT_TRUE(result.succeeded);
    EXPECT_EQ(result.sourceBytesConsumed, 6u);
    EXPECT_EQ(result.destinationBytesWritten, 8u);
    EXPECT_EQ(destination, (std::array<uint8_t, 8>{
        10u, 20u, 30u, 255u,
        40u, 50u, 60u, 255u
    }));
}

TEST(DX12TextureUploadUtilsTests, CopiesNativeMatchingUploadRowsDirectly)
{
    const std::array<uint8_t, 8> source{
        10u, 20u, 30u, 40u,
        50u, 60u, 70u, 80u
    };
    std::array<uint8_t, 8> destination{};

    const auto result = NLS::Render::CopyDX12TextureUploadRow(
        NLS::Render::TextureFormat::RGBA8,
        source.data(),
        source.size(),
        destination.data(),
        destination.size(),
        2u);

    ASSERT_TRUE(result.succeeded);
    EXPECT_EQ(result.sourceBytesConsumed, source.size());
    EXPECT_EQ(result.destinationBytesWritten, destination.size());
    EXPECT_EQ(destination, source);
}

TEST(DX12TextureUploadUtilsTests, CopiesCompressedBlockRowsDirectly)
{
    struct FormatCase
    {
        NLS::Render::TextureFormat format;
        uint32_t width;
        size_t expectedRowBytes;
    };

    const std::array<FormatCase, 4u> cases{{
        {NLS::Render::TextureFormat::BC1, 4u, 8u},
        {NLS::Render::TextureFormat::BC3, 5u, 32u},
        {NLS::Render::TextureFormat::BC5, 5u, 32u},
        {NLS::Render::TextureFormat::BC7, 5u, 32u}
    }};

    for (const auto& formatCase : cases)
    {
        SCOPED_TRACE(static_cast<int>(formatCase.format));
        std::vector<uint8_t> source(formatCase.expectedRowBytes);
        std::vector<uint8_t> destination(formatCase.expectedRowBytes);
        for (size_t byteIndex = 0u; byteIndex < source.size(); ++byteIndex)
            source[byteIndex] = static_cast<uint8_t>((byteIndex * 3u) & 0xFFu);

        const auto result = NLS::Render::CopyDX12TextureUploadRow(
            formatCase.format,
            source.data(),
            source.size(),
            destination.data(),
            destination.size(),
            formatCase.width);

        ASSERT_TRUE(result.succeeded);
        EXPECT_EQ(result.sourceBytesConsumed, formatCase.expectedRowBytes);
        EXPECT_EQ(result.destinationBytesWritten, formatCase.expectedRowBytes);
        EXPECT_EQ(destination, source);
    }
}

TEST(DX12TextureUploadUtilsTests, BuildsInitialBufferUploadRequest)
{
    std::array<uint32_t, 4> data{ 1u, 2u, 3u, 4u };

    NLS::Render::RHIBufferDesc desc;
    desc.size = sizeof(data);
    desc.debugName = "InitialVertexBuffer";

    const auto request = NLS::Render::BuildDX12InitialBufferUploadRequest(desc, data.data());

    EXPECT_EQ(request.resourceKind, NLS::Render::DX12InitialUploadResourceKind::Buffer);
    EXPECT_EQ(request.data, data.data());
    EXPECT_EQ(request.dataSize, sizeof(data));
    EXPECT_EQ(request.destinationOffset, 0u);
    EXPECT_TRUE(request.texturePlan.subresources.empty());
    EXPECT_EQ(request.debugName, "InitialVertexBuffer");
}

TEST(DX12TextureUploadUtilsTests, BuildsInitialTextureUploadRequestFromTexturePlan)
{
    std::array<uint8_t, 84> data{};

    NLS::Render::RHITextureDesc desc;
    desc.extent.width = 4;
    desc.extent.height = 4;
    desc.extent.depth = 1;
    desc.dimension = NLS::Render::TextureDimension::Texture2D;
    desc.format = NLS::Render::TextureFormat::RGBA8;
    desc.mipLevels = 3;
    desc.debugName = "InitialTexture";

    const auto request = NLS::Render::BuildDX12InitialTextureUploadRequest(desc, data.data());

    EXPECT_EQ(request.resourceKind, NLS::Render::DX12InitialUploadResourceKind::Texture);
    EXPECT_EQ(request.data, data.data());
    EXPECT_EQ(request.dataSize, data.size());
    EXPECT_EQ(request.destinationOffset, 0u);
    EXPECT_EQ(request.texturePlan.subresources.size(), 3u);
    EXPECT_EQ(request.texturePlan.totalBytes, 84u);
    EXPECT_EQ(request.debugName, "InitialTexture");
}

TEST(DX12TextureUploadUtilsTests, BuildsInitialBufferUploadRequestFromExplicitUploadDesc)
{
    std::array<uint32_t, 4> data{ 1u, 2u, 3u, 4u };

    NLS::Render::RHIBufferDesc desc;
    desc.size = sizeof(data);
    desc.debugName = "InitialVertexBuffer";

    NLS::Render::RHIBufferUploadDesc uploadDesc;
    uploadDesc.data = data.data();
    uploadDesc.dataSize = sizeof(uint32_t) * 2u;
    uploadDesc.destinationOffset = sizeof(uint32_t);
    uploadDesc.debugName = "InitialVertexBufferSubsetUpload";

    const auto request = NLS::Render::BuildDX12InitialBufferUploadRequest(desc, uploadDesc);

    EXPECT_EQ(request.resourceKind, NLS::Render::DX12InitialUploadResourceKind::Buffer);
    EXPECT_EQ(request.data, uploadDesc.data);
    EXPECT_EQ(request.dataSize, uploadDesc.dataSize);
    EXPECT_EQ(request.destinationOffset, uploadDesc.destinationOffset);
    EXPECT_TRUE(request.texturePlan.subresources.empty());
    EXPECT_EQ(request.debugName, uploadDesc.debugName);
}

TEST(DX12TextureUploadUtilsTests, BuildsInitialTextureUploadRequestFromExplicitUploadDesc)
{
    std::array<uint8_t, 84> data{};

    NLS::Render::RHITextureDesc desc;
    desc.extent.width = 4;
    desc.extent.height = 4;
    desc.extent.depth = 1;
    desc.dimension = NLS::Render::TextureDimension::Texture2D;
    desc.format = NLS::Render::TextureFormat::RGBA8;
    desc.mipLevels = 3;
    desc.debugName = "InitialTexture";

    NLS::Render::RHITextureUploadDesc uploadDesc;
    uploadDesc.data = data.data();
    uploadDesc.dataSize = data.size();
    uploadDesc.debugName = "InitialTextureUpload";

    const auto request = NLS::Render::BuildDX12InitialTextureUploadRequest(desc, uploadDesc);

    EXPECT_EQ(request.resourceKind, NLS::Render::DX12InitialUploadResourceKind::Texture);
    EXPECT_EQ(request.data, uploadDesc.data);
    EXPECT_EQ(request.dataSize, uploadDesc.dataSize);
    EXPECT_EQ(request.destinationOffset, 0u);
    EXPECT_EQ(request.texturePlan.subresources.size(), 3u);
    EXPECT_EQ(request.texturePlan.totalBytes, 84u);
    EXPECT_EQ(request.debugName, uploadDesc.debugName);
}

TEST(DX12TextureUploadUtilsTests, BuildsInitialTextureUploadRequestFromSubresourceSpans)
{
    std::vector<uint8_t> mip0(64u, 1u);
    std::vector<uint8_t> mip1(16u, 2u);

    NLS::Render::RHITextureDesc desc;
    desc.extent.width = 4;
    desc.extent.height = 4;
    desc.extent.depth = 1;
    desc.dimension = NLS::Render::TextureDimension::Texture2D;
    desc.format = NLS::Render::TextureFormat::RGBA8;
    desc.mipLevels = 2;
    desc.debugName = "InitialTexture";

    NLS::Render::RHITextureUploadDesc uploadDesc;
    uploadDesc.subresources.push_back({ mip0.data(), mip0.size() });
    uploadDesc.subresources.push_back({ mip1.data(), mip1.size() });
    uploadDesc.debugName = "InitialTextureSpanUpload";

    const auto request = NLS::Render::BuildDX12InitialTextureUploadRequest(desc, uploadDesc);

    EXPECT_EQ(request.resourceKind, NLS::Render::DX12InitialUploadResourceKind::Texture);
    EXPECT_EQ(request.data, nullptr);
    EXPECT_EQ(request.dataSize, mip0.size() + mip1.size());
    ASSERT_EQ(request.textureSubresources.size(), 2u);
    EXPECT_EQ(request.textureSubresources[0].data, mip0.data());
    EXPECT_EQ(request.textureSubresources[0].dataSize, mip0.size());
    EXPECT_EQ(request.textureSubresources[1].data, mip1.data());
    EXPECT_EQ(request.textureSubresources[1].dataSize, mip1.size());
    EXPECT_EQ(request.texturePlan.subresources.size(), 2u);
    EXPECT_EQ(request.texturePlan.totalBytes, 80u);
    EXPECT_EQ(request.debugName, uploadDesc.debugName);
}
