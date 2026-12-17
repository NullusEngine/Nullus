#include <gtest/gtest.h>

#include <algorithm>

#include "Rendering/RHI/BindingPointMap.h"
#include "Math/Matrix4.h"
#include "Rendering/Resources/ComputeShaderUtils.h"
#include "Rendering/Resources/ShaderBindingLayoutUtils.h"
#include "Rendering/Resources/ShaderParameterStruct.h"
#include "Rendering/Resources/ShaderReflection.h"

namespace
{
    using NLS::Render::ShaderConstantBufferDesc;
    using NLS::Render::ShaderPropertyDesc;
    using NLS::Render::ShaderReflection;
    using NLS::Render::ShaderResourceKind;
    using NLS::Render::UniformType;
    using NLS::Render::ShaderCompilationStage;

    class ContractBuffer final : public NLS::Render::RHIBuffer
    {
    public:
        explicit ContractBuffer(NLS::Render::RHIBufferDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override
        {
            return m_desc.debugName.empty() ? std::string_view("ContractBuffer") : std::string_view(m_desc.debugName);
        }

        const NLS::Render::RHIBufferDesc& GetDesc() const override
        {
            return m_desc;
        }

        NLS::Render::ResourceState GetState() const override
        {
            return NLS::Render::ResourceState::Unknown;
        }

        uint64_t GetGPUAddress() const override
        {
            return 0u;
        }

    private:
        NLS::Render::RHIBufferDesc m_desc;
    };

    class ContractTexture final : public NLS::Render::RHITexture
    {
    public:
        explicit ContractTexture(NLS::Render::RHITextureDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override
        {
            return m_desc.debugName.empty() ? std::string_view("ContractTexture") : std::string_view(m_desc.debugName);
        }

        const NLS::Render::RHITextureDesc& GetDesc() const override
        {
            return m_desc;
        }

        NLS::Render::ResourceState GetState() const override
        {
            return NLS::Render::ResourceState::Unknown;
        }

    private:
        NLS::Render::RHITextureDesc m_desc;
    };

    class ContractTextureView final : public NLS::Render::RHITextureView
    {
    public:
        ContractTextureView(
            std::shared_ptr<NLS::Render::RHITexture> texture,
            NLS::Render::RHITextureViewDesc desc)
            : m_texture(std::move(texture))
            , m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override
        {
            return m_desc.debugName.empty() ? std::string_view("ContractTextureView") : std::string_view(m_desc.debugName);
        }

        const NLS::Render::RHITextureViewDesc& GetDesc() const override
        {
            return m_desc;
        }

        const std::shared_ptr<NLS::Render::RHITexture>& GetTexture() const override
        {
            return m_texture;
        }

    private:
        std::shared_ptr<NLS::Render::RHITexture> m_texture;
        NLS::Render::RHITextureViewDesc m_desc;
    };

    ShaderReflection BuildGridLikeReflection()
    {
        ShaderReflection reflection;
        reflection.constantBuffers = {
            { "FrameConstants", ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kFrameBindingSpace, 0u, 64u, {} },
            { "ObjectConstants", ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kObjectBindingSpace, 0u, 64u, {} },
            { "MaterialConstants", ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kMaterialBindingSpace, 0u, 16u, {} }
        };
        reflection.properties = {
            { "u_Color", UniformType::UNIFORM_FLOAT_VEC3, ShaderResourceKind::Value, ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kMaterialBindingSpace, 0u, -1, 1, 0u, 12u, "MaterialConstants" }
        };
        return reflection;
    }

    ShaderReflection BuildPassAndMaterialReflection()
    {
        ShaderReflection reflection;
        reflection.constantBuffers = {
            { "PassConstants", ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kPassBindingSpace, 0u, 64u, {} }
        };
        reflection.properties = {
            { "u_GBufferAlbedo", UniformType::UNIFORM_SAMPLER_2D, ShaderResourceKind::SampledTexture, ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kMaterialBindingSpace, 0u, -1, 1, 0u, 0u, {} },
            { "u_LinearWrapSampler", UniformType::UNIFORM_SAMPLER_2D, ShaderResourceKind::Sampler, ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kMaterialBindingSpace, 0u, -1, 1, 0u, 0u, {} }
        };
        return reflection;
    }
}

TEST(ShaderBindingLayoutUtilsTests, BuildsDenseDescriptorSetLayoutsForFrameMaterialAndObjectBindings)
{
    const auto layouts = NLS::Render::BuildExplicitBindingLayoutDescsBySet(
        BuildGridLikeReflection(),
        "Grid");

    ASSERT_EQ(layouts.size(), 3u);
    EXPECT_EQ(layouts[0].entries.size(), 1u);
    EXPECT_EQ(layouts[0].entries[0].name, "FrameConstants");
    EXPECT_EQ(layouts[1].entries.size(), 1u);
    EXPECT_EQ(layouts[1].entries[0].name, "MaterialConstants");
    EXPECT_EQ(layouts[1].entries[0].set, NLS::Render::BindingPointMap::kMaterialDescriptorSet);
    EXPECT_EQ(layouts[1].entries[0].registerSpace, NLS::Render::BindingPointMap::kMaterialBindingSpace);
    EXPECT_EQ(layouts[2].entries.size(), 1u);
    EXPECT_EQ(layouts[2].entries[0].name, "ObjectConstants");
    EXPECT_EQ(layouts[2].entries[0].set, NLS::Render::BindingPointMap::kObjectDescriptorSet);
    EXPECT_EQ(layouts[2].entries[0].registerSpace, NLS::Render::BindingPointMap::kObjectBindingSpace);
}

TEST(ShaderBindingLayoutUtilsTests, PreservesEmptyDescriptorSetSlotsNeededByHigherSetIndices)
{
    const auto layouts = NLS::Render::BuildExplicitBindingLayoutDescsBySet(
        BuildPassAndMaterialReflection(),
        "DeferredLighting");

    ASSERT_EQ(layouts.size(), 4u);
    EXPECT_TRUE(layouts[0].entries.empty());
    ASSERT_EQ(layouts[1].entries.size(), 2u);
    EXPECT_EQ(layouts[1].entries[0].name, "u_GBufferAlbedo");
    EXPECT_EQ(layouts[1].entries[0].set, NLS::Render::BindingPointMap::kMaterialDescriptorSet);
    EXPECT_EQ(layouts[1].entries[0].registerSpace, NLS::Render::BindingPointMap::kMaterialBindingSpace);
    EXPECT_EQ(layouts[1].entries[1].name, "u_LinearWrapSampler");
    EXPECT_EQ(layouts[1].entries[1].set, NLS::Render::BindingPointMap::kMaterialDescriptorSet);
    EXPECT_EQ(layouts[1].entries[1].registerSpace, NLS::Render::BindingPointMap::kMaterialBindingSpace);
    EXPECT_TRUE(layouts[2].entries.empty());
    ASSERT_EQ(layouts[3].entries.size(), 1u);
    EXPECT_EQ(layouts[3].entries[0].name, "PassConstants");
    EXPECT_EQ(layouts[3].entries[0].set, NLS::Render::BindingPointMap::kPassDescriptorSet);
    EXPECT_EQ(layouts[3].entries[0].registerSpace, NLS::Render::BindingPointMap::kPassBindingSpace);
}

TEST(ShaderBindingLayoutUtilsTests, ValidatesConflictingReflectionBindingsBeforeLayoutCreation)
{
    ShaderReflection reflection;
    reflection.properties = {
        { "u_Texture", UniformType::UNIFORM_SAMPLER_2D, ShaderResourceKind::SampledTexture, ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kMaterialBindingSpace, 0u, -1, 1, 0u, 0u, {} },
        { "u_OtherTexture", UniformType::UNIFORM_SAMPLER_2D, ShaderResourceKind::SampledTexture, ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kMaterialBindingSpace, 0u, -1, 1, 0u, 0u, {} },
        { "u_InvalidArray", UniformType::UNIFORM_SAMPLER_2D, ShaderResourceKind::SampledTexture, ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kMaterialBindingSpace, 1u, -1, 0, 0u, 0u, {} }
    };

    const auto validation = NLS::Render::ValidateShaderBindingReflection(reflection);

    EXPECT_TRUE(validation.HasErrors());
    ASSERT_EQ(validation.diagnostics.size(), 2u);
    EXPECT_EQ(validation.diagnostics[0].severity, NLS::Render::ShaderBindingValidationSeverity::Error);
    EXPECT_NE(validation.diagnostics[0].message.find("conflict"), std::string::npos);
    EXPECT_NE(validation.diagnostics[0].message.find("space2"), std::string::npos);
    EXPECT_NE(validation.diagnostics[1].message.find("arraySize"), std::string::npos);
}

TEST(ShaderBindingLayoutUtilsTests, UE427ShaderParameterGroupsPreserveFrameMaterialObjectPassOrder)
{
    ShaderReflection reflection;
    reflection.constantBuffers = {
        { "PassConstants", ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kPassBindingSpace, 0u, 64u, {} },
        { "ObjectConstants", ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kObjectBindingSpace, 0u, 64u, {} },
        { "FrameConstants", ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kFrameBindingSpace, 0u, 64u, {} }
    };
    reflection.properties = {
        { "u_BaseColor", UniformType::UNIFORM_SAMPLER_2D, ShaderResourceKind::SampledTexture, ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kMaterialBindingSpace, 0u, -1, 1, 0u, 0u, {} }
    };

    const auto groups = NLS::Render::BuildShaderParameterGroupContracts(
        reflection,
        "LitMesh");

    ASSERT_EQ(groups.size(), 4u);
    EXPECT_EQ(groups[0].groupKind, NLS::Render::ShaderParameterGroupKind::Frame);
    EXPECT_EQ(groups[0].descriptorSet, NLS::Render::BindingPointMap::kFrameDescriptorSet);
    ASSERT_EQ(groups[0].parameters.size(), 1u);
    EXPECT_EQ(groups[0].parameters[0].name, "FrameConstants");

    EXPECT_EQ(groups[1].groupKind, NLS::Render::ShaderParameterGroupKind::Material);
    EXPECT_EQ(groups[1].descriptorSet, NLS::Render::BindingPointMap::kMaterialDescriptorSet);
    ASSERT_EQ(groups[1].parameters.size(), 1u);
    EXPECT_EQ(groups[1].parameters[0].name, "u_BaseColor");

    EXPECT_EQ(groups[2].groupKind, NLS::Render::ShaderParameterGroupKind::Object);
    EXPECT_EQ(groups[2].descriptorSet, NLS::Render::BindingPointMap::kObjectDescriptorSet);
    ASSERT_EQ(groups[2].parameters.size(), 1u);
    EXPECT_EQ(groups[2].parameters[0].name, "ObjectConstants");

    EXPECT_EQ(groups[3].groupKind, NLS::Render::ShaderParameterGroupKind::Pass);
    EXPECT_EQ(groups[3].descriptorSet, NLS::Render::BindingPointMap::kPassDescriptorSet);
    ASSERT_EQ(groups[3].parameters.size(), 1u);
    EXPECT_EQ(groups[3].parameters[0].name, "PassConstants");
}

TEST(ShaderBindingLayoutUtilsTests, RendererOwnedObjectIndexConstantsAreSkippedForExplicitDescriptorLayouts)
{
    ShaderReflection reflection;
    reflection.constantBuffers = {
        { "FrameConstants", ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kFrameBindingSpace, 0u, 64u, {} },
        { "ObjectIndexConstants", ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kObjectBindingSpace, 1u, 16u, {} }
    };
    reflection.properties = {
        { "ObjectData", UniformType::UNIFORM_FLOAT_MAT4, ShaderResourceKind::StructuredBuffer, ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kObjectBindingSpace, 0u, -1, 1, 0u, sizeof(NLS::Maths::Matrix4), {} }
    };

    const auto layouts = NLS::Render::BuildExplicitBindingLayoutDescsBySet(
        reflection,
        "IndexedShader");

    ASSERT_EQ(layouts.size(), 3u);
    ASSERT_EQ(layouts[0].entries.size(), 1u);
    EXPECT_EQ(layouts[0].entries[0].name, "FrameConstants");
    ASSERT_EQ(layouts[2].entries.size(), 1u);
    EXPECT_EQ(layouts[2].entries[0].name, "ObjectData");
    EXPECT_EQ(layouts[2].entries[0].binding, 0u);
    EXPECT_NE(layouts[2].entries[0].name, "ObjectIndexConstants");
}

TEST(ShaderBindingLayoutUtilsTests, LegacyFourByteObjectIndexConstantsRemainExplicitReflectionBindings)
{
    ShaderReflection reflection;
    reflection.constantBuffers = {
        { "ObjectIndexConstants", ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kObjectBindingSpace, 1u, sizeof(uint32_t), {} }
    };

    const auto layouts = NLS::Render::BuildExplicitBindingLayoutDescsBySet(
        reflection,
        "LegacyIndexedShader");

    ASSERT_EQ(layouts.size(), 3u);
    ASSERT_EQ(layouts[2].entries.size(), 1u);
    EXPECT_EQ(layouts[2].entries[0].name, "ObjectIndexConstants");
    EXPECT_EQ(layouts[2].entries[0].type, NLS::Render::BindingType::UniformBuffer);
    EXPECT_EQ(layouts[2].entries[0].binding, 1u);

    const auto groups = NLS::Render::BuildShaderParameterGroupContracts(
        reflection,
        "LegacyIndexedShader");
    ASSERT_EQ(groups.size(), 4u);
    const auto objectGroup = std::find_if(
        groups.begin(),
        groups.end(),
        [](const NLS::Render::ShaderParameterGroupContract& group)
        {
            return group.groupKind == NLS::Render::ShaderParameterGroupKind::Object;
        });
    ASSERT_NE(objectGroup, groups.end());
    ASSERT_EQ(objectGroup->parameters.size(), 1u);
    EXPECT_EQ(objectGroup->parameters[0].name, "ObjectIndexConstants");
    EXPECT_EQ(objectGroup->parameters[0].binding, 1u);
}

TEST(ShaderBindingLayoutUtilsTests, ReflectionStructuredBuffersCarryElementStrideFromByteSize)
{
    ShaderReflection reflection;
    reflection.properties = {
        { "BoneMatrices", UniformType::UNIFORM_FLOAT_MAT4, ShaderResourceKind::StructuredBuffer, ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kObjectBindingSpace, 4u, -1, 1, 0u, sizeof(NLS::Maths::Matrix4), {} }
    };

    const auto layouts = NLS::Render::BuildExplicitBindingLayoutDescsBySet(
        reflection,
        "SkinnedShader");

    ASSERT_EQ(layouts.size(), 3u);
    ASSERT_EQ(layouts[2].entries.size(), 1u);
    EXPECT_EQ(layouts[2].entries[0].name, "BoneMatrices");
    EXPECT_EQ(layouts[2].entries[0].type, NLS::Render::BindingType::StructuredBuffer);
    EXPECT_EQ(layouts[2].entries[0].elementStride, sizeof(NLS::Maths::Matrix4));
}

TEST(ShaderBindingLayoutUtilsTests, RendererOwnedObjectIndexConstantsAreSkippedForParameterGroupContracts)
{
    ShaderReflection reflection;
    reflection.constantBuffers = {
        { "ObjectIndexConstants", ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kObjectBindingSpace, 1u, sizeof(NLS::Render::ObjectDrawConstants), {} }
    };
    reflection.properties = {
        { "ObjectData", UniformType::UNIFORM_FLOAT_MAT4, ShaderResourceKind::StructuredBuffer, ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kObjectBindingSpace, 0u, -1, 1, 0u, sizeof(NLS::Maths::Matrix4), {} }
    };

    const auto groups = NLS::Render::BuildShaderParameterGroupContracts(
        reflection,
        "IndexedShader");

    ASSERT_EQ(groups.size(), 4u);
    const auto objectGroup = std::find_if(
        groups.begin(),
        groups.end(),
        [](const NLS::Render::ShaderParameterGroupContract& group)
        {
            return group.groupKind == NLS::Render::ShaderParameterGroupKind::Object;
        });
    ASSERT_NE(objectGroup, groups.end());
    ASSERT_EQ(objectGroup->parameters.size(), 1u);
    EXPECT_EQ(objectGroup->parameters[0].name, "ObjectData");
    EXPECT_EQ(objectGroup->parameters[0].binding, 0u);
}

TEST(ShaderBindingLayoutUtilsTests, RendererOwnedObjectIndexConstantsAreSkippedForShaderParameterStructLayouts)
{
    const std::vector<NLS::Render::ShaderParameterStruct> parameterStructs = {
        NLS::Render::ShaderParameterStructBuilder("IndexedObjectParameters")
            .SetGroup(NLS::Render::ShaderParameterGroupKind::Object)
            .AddStructuredBuffer(
                "ObjectData",
                0u,
                NLS::Render::ShaderStageMask::Vertex,
                sizeof(NLS::Maths::Matrix4))
            .AddUniformBuffer(
                "ObjectIndexConstants",
                1u,
                sizeof(NLS::Render::ObjectDrawConstants),
                NLS::Render::ShaderStageMask::Vertex)
            .Build()
    };

    const auto layouts = NLS::Render::BuildBindingLayoutDescsFromShaderParameters(
        parameterStructs,
        "SelectionOutlineMask");

    ASSERT_EQ(layouts.size(), 3u);
    ASSERT_EQ(layouts[2].entries.size(), 1u);
    EXPECT_EQ(layouts[2].entries[0].name, "ObjectData");
    EXPECT_EQ(layouts[2].entries[0].binding, 0u);
    EXPECT_EQ(layouts[2].entries[0].type, NLS::Render::BindingType::StructuredBuffer);
}

TEST(ShaderBindingLayoutUtilsTests, LegacyFourByteObjectIndexConstantsRemainShaderParameterBindings)
{
    const auto parameters = NLS::Render::ShaderParameterStructBuilder("LegacyIndexedObjectParameters")
        .SetGroup(NLS::Render::ShaderParameterGroupKind::Object)
        .AddUniformBuffer(
            "ObjectIndexConstants",
            1u,
            sizeof(uint32_t),
            NLS::Render::ShaderStageMask::Vertex)
        .Build();

    const auto layout = NLS::Render::BuildBindingLayoutDescFromShaderParameters(parameters);
    ASSERT_EQ(layout.entries.size(), 1u);
    EXPECT_EQ(layout.entries[0].name, "ObjectIndexConstants");
    EXPECT_EQ(layout.entries[0].type, NLS::Render::BindingType::UniformBuffer);
    EXPECT_EQ(layout.entries[0].binding, 1u);

    const auto layouts = NLS::Render::BuildBindingLayoutDescsFromShaderParameters(
        { parameters },
        "LegacyIndexedShader");
    ASSERT_EQ(layouts.size(), 3u);
    ASSERT_EQ(layouts[2].entries.size(), 1u);
    EXPECT_EQ(layouts[2].entries[0].name, "ObjectIndexConstants");
    EXPECT_EQ(layouts[2].entries[0].type, NLS::Render::BindingType::UniformBuffer);
    EXPECT_EQ(layouts[2].entries[0].binding, 1u);
}

TEST(ShaderBindingLayoutUtilsTests, ReflectionParameterGroupContractsCarryStructuredBufferElementStride)
{
    ShaderReflection reflection;
    reflection.properties = {
        { "BoneMatrices", UniformType::UNIFORM_FLOAT_MAT4, ShaderResourceKind::StructuredBuffer, ShaderCompilationStage::Vertex, NLS::Render::BindingPointMap::kObjectBindingSpace, 4u, -1, 1, 0u, sizeof(NLS::Maths::Matrix4), {} }
    };

    const auto groups = NLS::Render::BuildShaderParameterGroupContracts(
        reflection,
        "SkinnedShader");

    const auto objectGroup = std::find_if(
        groups.begin(),
        groups.end(),
        [](const NLS::Render::ShaderParameterGroupContract& group)
        {
            return group.groupKind == NLS::Render::ShaderParameterGroupKind::Object;
        });
    ASSERT_NE(objectGroup, groups.end());
    ASSERT_EQ(objectGroup->parameters.size(), 1u);
    EXPECT_EQ(objectGroup->parameters[0].name, "BoneMatrices");
    EXPECT_EQ(objectGroup->parameters[0].type, NLS::Render::BindingType::StructuredBuffer);
    EXPECT_EQ(objectGroup->parameters[0].elementStride, sizeof(NLS::Maths::Matrix4));
}

TEST(ShaderBindingLayoutUtilsTests, UE427ShaderParameterGroupValidationReportsMissingAndStalePassBindings)
{
    ShaderReflection reflection;
    reflection.constantBuffers = {
        { "PassConstants", ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kPassBindingSpace, 0u, 64u, {} }
    };
    reflection.properties = {
        { "u_PassTexture", UniformType::UNIFORM_SAMPLER_2D, ShaderResourceKind::SampledTexture, ShaderCompilationStage::Pixel, NLS::Render::BindingPointMap::kPassBindingSpace, 1u, -1, 1, 0u, 0u, {} }
    };

    const auto groups = NLS::Render::BuildShaderParameterGroupContracts(
        reflection,
        "DeferredLighting");

    const std::vector<NLS::Render::ShaderParameterBindingResourceState> resources = {
        {
            "PassConstants",
            NLS::Render::ShaderParameterGroupKind::Pass,
            NLS::Render::BindingPointMap::kPassDescriptorSet,
            NLS::Render::BindingType::UniformBuffer,
            0u,
            false,
            7u,
            7u
        },
        {
            "u_PassTexture",
            NLS::Render::ShaderParameterGroupKind::Pass,
            NLS::Render::BindingPointMap::kPassDescriptorSet,
            NLS::Render::BindingType::Texture,
            1u,
            true,
            4u,
            7u
        }
    };

    const auto validation = NLS::Render::ValidateShaderParameterGroupResources(groups, resources);

    EXPECT_TRUE(validation.HasErrors());
    ASSERT_EQ(validation.diagnostics.size(), 2u);
    EXPECT_NE(validation.diagnostics[0].message.find("missing"), std::string::npos);
    EXPECT_NE(validation.diagnostics[0].message.find("PassConstants"), std::string::npos);
    EXPECT_NE(validation.diagnostics[1].message.find("stale"), std::string::npos);
    EXPECT_NE(validation.diagnostics[1].message.find("u_PassTexture"), std::string::npos);
}

TEST(ShaderBindingLayoutUtilsTests, ShaderParameterStructBuildsPassLayoutAndBindingSetLikeGlobalShaderParameters)
{
    using namespace NLS::Render;

    const auto parameters = ShaderParameterStructBuilder("LightGridInjectionParameters")
        .SetGroup(ShaderParameterGroupKind::Pass)
        .AddUniformBuffer("Forward", 0u, sizeof(uint32_t) * 16u, NLS::Render::ShaderStageMask::Compute)
        .AddStructuredBuffer("ForwardLocalLightBuffer", 0u, NLS::Render::ShaderStageMask::Compute)
        .AddStorageBuffer("RWStartOffsetGrid", 1u, NLS::Render::ShaderStageMask::Compute)
        .AddStorageBuffer("RWCulledLightLinks", 2u, NLS::Render::ShaderStageMask::Compute)
        .Build();

    const auto layoutDesc = BuildBindingLayoutDescFromShaderParameters(parameters);

    ASSERT_EQ(layoutDesc.debugName, "LightGridInjectionParametersBindingLayout");
    ASSERT_EQ(layoutDesc.entries.size(), 4u);
    EXPECT_EQ(layoutDesc.entries[0].name, "Forward");
    EXPECT_EQ(layoutDesc.entries[0].type, NLS::Render::BindingType::UniformBuffer);
    EXPECT_EQ(layoutDesc.entries[0].set, NLS::Render::BindingPointMap::kPassDescriptorSet);
    EXPECT_EQ(layoutDesc.entries[0].registerSpace, NLS::Render::BindingPointMap::kPassBindingSpace);
    EXPECT_EQ(layoutDesc.entries[1].name, "ForwardLocalLightBuffer");
    EXPECT_EQ(layoutDesc.entries[1].binding, 0u);
    EXPECT_EQ(layoutDesc.entries[2].name, "RWStartOffsetGrid");
    EXPECT_EQ(layoutDesc.entries[2].binding, 1u);
    EXPECT_EQ(layoutDesc.entries[3].name, "RWCulledLightLinks");
    EXPECT_EQ(layoutDesc.entries[3].binding, 2u);

    auto constants = std::make_shared<ContractBuffer>(NLS::Render::RHIBufferDesc{});
    auto lightBuffer = std::make_shared<ContractBuffer>(NLS::Render::RHIBufferDesc{});
    auto startOffsetGrid = std::make_shared<ContractBuffer>(NLS::Render::RHIBufferDesc{});
    auto culledLightLinks = std::make_shared<ContractBuffer>(NLS::Render::RHIBufferDesc{});

    const auto bindingSetDesc = BuildBindingSetDescFromShaderParameters(
        parameters,
        nullptr,
        {
            ShaderParameterBindingValue::UniformBuffer("Forward", constants, sizeof(uint32_t) * 16u),
            ShaderParameterBindingValue::StructuredBuffer("ForwardLocalLightBuffer", lightBuffer, 64u),
            ShaderParameterBindingValue::StorageBuffer("RWStartOffsetGrid", startOffsetGrid, 128u),
            ShaderParameterBindingValue::StorageBuffer("RWCulledLightLinks", culledLightLinks, 256u)
        },
        "LightGridInjectionBindingSet");

    EXPECT_EQ(bindingSetDesc.debugName, "LightGridInjectionBindingSet");
    ASSERT_EQ(bindingSetDesc.entries.size(), 4u);
    EXPECT_EQ(bindingSetDesc.entries[0].binding, 0u);
    EXPECT_EQ(bindingSetDesc.entries[0].type, NLS::Render::BindingType::UniformBuffer);
    EXPECT_EQ(bindingSetDesc.entries[1].binding, 0u);
    EXPECT_EQ(bindingSetDesc.entries[1].type, NLS::Render::BindingType::StructuredBuffer);
    EXPECT_EQ(bindingSetDesc.entries[2].binding, 1u);
    EXPECT_EQ(bindingSetDesc.entries[2].type, NLS::Render::BindingType::StorageBuffer);
}

TEST(ShaderBindingLayoutUtilsTests, ShaderParameterStructCarriesStructuredBufferElementStride)
{
    using namespace NLS::Render;

    const auto parameters = ShaderParameterStructBuilder("ObjectParameters")
        .SetGroup(ShaderParameterGroupKind::Object)
        .AddStructuredBuffer("ObjectData", 0u, NLS::Render::ShaderStageMask::Vertex, sizeof(NLS::Maths::Matrix4))
        .Build();

    const auto layoutDesc = BuildBindingLayoutDescFromShaderParameters(parameters);

    ASSERT_EQ(layoutDesc.entries.size(), 1u);
    EXPECT_EQ(layoutDesc.entries[0].type, NLS::Render::BindingType::StructuredBuffer);
    EXPECT_EQ(layoutDesc.entries[0].elementStride, sizeof(NLS::Maths::Matrix4));

    auto objectBuffer = std::make_shared<ContractBuffer>(NLS::Render::RHIBufferDesc{});
    const auto bindingSetDesc = BuildBindingSetDescFromShaderParameters(
        parameters,
        nullptr,
        {
            ShaderParameterBindingValue::StructuredBuffer(
                "ObjectData",
                objectBuffer,
                sizeof(NLS::Maths::Matrix4) * 4u,
                0u,
                sizeof(NLS::Maths::Matrix4))
        },
        "ObjectBindingSet");

    ASSERT_EQ(bindingSetDesc.entries.size(), 1u);
    EXPECT_EQ(bindingSetDesc.entries[0].elementStride, sizeof(NLS::Maths::Matrix4));
}

TEST(ShaderBindingLayoutUtilsTests, ShaderParameterStructCarriesStorageBufferElementStride)
{
    using namespace NLS::Render;

    const auto parameters = ShaderParameterStructBuilder("StorageParameters")
        .SetGroup(ShaderParameterGroupKind::Pass)
        .AddStorageBuffer("RWFloat4Data", 2u, NLS::Render::ShaderStageMask::Compute, sizeof(float) * 4u)
        .Build();

    const auto layoutDesc = BuildBindingLayoutDescFromShaderParameters(parameters);

    ASSERT_EQ(layoutDesc.entries.size(), 1u);
    EXPECT_EQ(layoutDesc.entries[0].type, NLS::Render::BindingType::StorageBuffer);
    EXPECT_EQ(layoutDesc.entries[0].elementStride, sizeof(float) * 4u);

    auto storageBuffer = std::make_shared<ContractBuffer>(NLS::Render::RHIBufferDesc{});
    const auto bindingSetDesc = BuildBindingSetDescFromShaderParameters(
        parameters,
        nullptr,
        {
            ShaderParameterBindingValue::StorageBuffer(
                "RWFloat4Data",
                storageBuffer,
                sizeof(float) * 4u * 8u,
                0u,
                sizeof(float) * 4u)
        },
        "StorageBindingSet");

    ASSERT_EQ(bindingSetDesc.entries.size(), 1u);
    EXPECT_EQ(bindingSetDesc.entries[0].type, NLS::Render::BindingType::StorageBuffer);
    EXPECT_EQ(bindingSetDesc.entries[0].elementStride, sizeof(float) * 4u);
}

TEST(ShaderBindingLayoutUtilsTests, ShaderParameterStructBuildsRWTextureBindingSetEntries)
{
    using namespace NLS::Render;

    const auto parameters = ShaderParameterStructBuilder("HZBBuildParameters")
        .SetGroup(ShaderParameterGroupKind::Pass)
        .AddTexture("u_HZBPreviousMip", 0u, NLS::Render::ShaderStageMask::Compute)
        .AddRWTexture("u_HZBOutputMip", 1u, NLS::Render::ShaderStageMask::Compute)
        .Build();

    const auto layoutDesc = BuildBindingLayoutDescFromShaderParameters(parameters);

    ASSERT_EQ(layoutDesc.entries.size(), 2u);
    EXPECT_EQ(layoutDesc.entries[0].type, NLS::Render::BindingType::Texture);
    EXPECT_EQ(layoutDesc.entries[1].name, "u_HZBOutputMip");
    EXPECT_EQ(layoutDesc.entries[1].type, NLS::Render::BindingType::RWTexture);
    EXPECT_EQ(layoutDesc.entries[1].binding, 1u);

    NLS::Render::RHITextureDesc textureDesc;
    textureDesc.debugName = "HZBMip0";
    textureDesc.format = NLS::Render::TextureFormat::R32F;
    textureDesc.usage = NLS::Render::TextureUsageFlags::Sampled |
        NLS::Render::TextureUsageFlags::Storage;
    auto texture = std::make_shared<ContractTexture>(textureDesc);

    NLS::Render::RHITextureViewDesc viewDesc;
    viewDesc.debugName = "HZBMip0UAV";
    viewDesc.format = textureDesc.format;
    auto textureView = std::make_shared<ContractTextureView>(texture, viewDesc);

    const auto bindingSetDesc = BuildBindingSetDescFromShaderParameters(
        parameters,
        nullptr,
        {
            ShaderParameterBindingValue::RWTexture("u_HZBOutputMip", textureView)
        },
        "HZBBuildBindingSet");

    ASSERT_EQ(bindingSetDesc.entries.size(), 1u);
    EXPECT_EQ(bindingSetDesc.entries[0].binding, 1u);
    EXPECT_EQ(bindingSetDesc.entries[0].type, NLS::Render::BindingType::RWTexture);
    EXPECT_EQ(bindingSetDesc.entries[0].textureView, textureView);
}

TEST(ShaderBindingLayoutUtilsTests, ShaderParameterStructsBuildDenseGraphicsPipelineLayouts)
{
    using namespace NLS::Render;

    const std::vector<ShaderParameterStruct> parameters = {
        ShaderParameterStructBuilder("StandardFrameParameters")
            .SetGroup(ShaderParameterGroupKind::Frame)
            .AddUniformBuffer("FrameConstants", 0u, 144u, NLS::Render::ShaderStageMask::AllGraphics)
            .Build(),
        ShaderParameterStructBuilder("StandardMaterialParameters")
            .SetGroup(ShaderParameterGroupKind::Material)
            .AddUniformBuffer("MaterialConstants", 0u, 64u, NLS::Render::ShaderStageMask::Fragment)
            .AddTexture("u_DiffuseMap", 0u, NLS::Render::ShaderStageMask::Fragment)
            .AddSampler("u_LinearWrapSampler", 0u, NLS::Render::ShaderStageMask::Fragment)
            .Build(),
        ShaderParameterStructBuilder("StandardObjectParameters")
            .SetGroup(ShaderParameterGroupKind::Object)
            .AddStructuredBuffer("ObjectData", 0u, NLS::Render::ShaderStageMask::Vertex, sizeof(NLS::Maths::Matrix4))
            .Build(),
        ShaderParameterStructBuilder("StandardPassParameters")
            .SetGroup(ShaderParameterGroupKind::Pass)
            .AddUniformBuffer("ForwardLightData", 0u, 352u, NLS::Render::ShaderStageMask::Fragment)
            .AddStructuredBuffer("u_ForwardLocalLightBuffer", 0u, NLS::Render::ShaderStageMask::Fragment)
            .AddStructuredBuffer("u_NumCulledLightsGrid", 1u, NLS::Render::ShaderStageMask::Fragment)
            .AddStructuredBuffer("u_CulledLightDataGrid", 2u, NLS::Render::ShaderStageMask::Fragment)
            .Build()
    };

    const auto layouts = BuildBindingLayoutDescsFromShaderParameters(parameters, "Standard");

    ASSERT_EQ(layouts.size(), 4u);
    ASSERT_EQ(layouts[0].entries.size(), 1u);
    EXPECT_EQ(layouts[0].entries[0].name, "FrameConstants");
    EXPECT_EQ(layouts[0].entries[0].set, NLS::Render::BindingPointMap::kFrameDescriptorSet);
    EXPECT_EQ(layouts[0].entries[0].registerSpace, NLS::Render::BindingPointMap::kFrameBindingSpace);

    ASSERT_EQ(layouts[1].entries.size(), 3u);
    EXPECT_EQ(layouts[1].entries[0].name, "MaterialConstants");
    EXPECT_EQ(layouts[1].entries[1].name, "u_DiffuseMap");
    EXPECT_EQ(layouts[1].entries[1].type, NLS::Render::BindingType::Texture);
    EXPECT_EQ(layouts[1].entries[2].name, "u_LinearWrapSampler");
    EXPECT_EQ(layouts[1].entries[2].type, NLS::Render::BindingType::Sampler);

    ASSERT_EQ(layouts[2].entries.size(), 1u);
    EXPECT_EQ(layouts[2].entries[0].name, "ObjectData");
    EXPECT_EQ(layouts[2].entries[0].type, NLS::Render::BindingType::StructuredBuffer);
    EXPECT_EQ(layouts[2].entries[0].elementStride, sizeof(NLS::Maths::Matrix4));
    EXPECT_EQ(layouts[2].entries[0].set, NLS::Render::BindingPointMap::kObjectDescriptorSet);

    ASSERT_EQ(layouts[3].entries.size(), 4u);
    EXPECT_EQ(layouts[3].entries[0].name, "ForwardLightData");
    EXPECT_EQ(layouts[3].entries[0].type, NLS::Render::BindingType::UniformBuffer);
    EXPECT_EQ(layouts[3].entries[0].binding, 0u);
    EXPECT_EQ(layouts[3].entries[1].name, "u_ForwardLocalLightBuffer");
    EXPECT_EQ(layouts[3].entries[2].name, "u_NumCulledLightsGrid");
    EXPECT_EQ(layouts[3].entries[3].name, "u_CulledLightDataGrid");
    EXPECT_EQ(layouts[3].entries[3].set, NLS::Render::BindingPointMap::kPassDescriptorSet);
}

TEST(ShaderBindingLayoutUtilsTests, ComputeShaderUtilsBuildsRecordedDispatchFromGlobalShaderParameterStruct)
{
    using namespace NLS::Render;

    GlobalShader lightGridInjectionShader;
    lightGridInjectionShader.debugName = "LightGridInjectionCS";
    lightGridInjectionShader.stage = NLS::Render::ShaderCompilationStage::Compute;
    lightGridInjectionShader.parameters = ShaderParameterStructBuilder("LightGridInjectionParameters")
        .SetGroup(ShaderParameterGroupKind::Pass)
        .AddUniformBuffer("Forward", 0u, sizeof(uint32_t) * 16u, NLS::Render::ShaderStageMask::Compute)
        .AddStorageBuffer("RWStartOffsetGrid", 1u, NLS::Render::ShaderStageMask::Compute)
        .Build();

    const auto dispatchInput = ComputeShaderUtils::BuildRecordedDispatch(
        lightGridInjectionShader,
        nullptr,
        nullptr,
        { 4u, 5u, 6u },
        "LightGridInjection");

    EXPECT_EQ(dispatchInput.debugName, "LightGridInjection");
    ASSERT_EQ(dispatchInput.bindingSets.size(), 1u);
    EXPECT_EQ(dispatchInput.bindingSets[0].setIndex, NLS::Render::BindingPointMap::kPassDescriptorSet);
    EXPECT_EQ(dispatchInput.groupCountX, 4u);
    EXPECT_EQ(dispatchInput.groupCountY, 5u);
    EXPECT_EQ(dispatchInput.groupCountZ, 6u);
}
