#include <gtest/gtest.h>
#include <algorithm>
#include <cstring>

#include <filesystem>
#include <fstream>
#include "Guid.h"
#include "Math/Vector4.h"
#include "Math/Vector2.h"
#include "Math/Vector3.h"
#include "Math/Matrix4.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Resources/Loaders/ShaderLoader.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/MaterialInstance.h"

namespace
{
namespace R = NLS::Render;
R::ShaderReflection Layout(uint32_t offset, uint32_t binding)
{
    R::ShaderReflection reflection;
    reflection.constantBuffers.push_back({"MaterialProperties", R::ShaderCompilationStage::Pixel, 2, binding,
        offset+16, {{"_Tint", R::UniformType::UNIFORM_FLOAT_VEC4, offset, 16, 1}}, R::ShaderStageMask::Fragment});
    reflection.properties.push_back({"_Tint", R::UniformType::UNIFORM_FLOAT_VEC4,
        R::ShaderResourceKind::Value, R::ShaderCompilationStage::Pixel, 2, binding, -1, 1,
        offset, 16, "MaterialProperties", R::ShaderStageMask::Fragment});
    return reflection;
}
}

TEST(MaterialRuntimeTests, ArtifactRoundTripKeepsTargetVariantLayoutsAndLogicalDefaults)
{
    R::ShaderArtifact artifact;
    artifact.sourcePath = "Assets/Tint.shader";
    artifact.subAssetKey = "shader:Tint";
    artifact.reflection = Layout(0,0);
    artifact.variantReflections = {
        {R::ShaderTargetPlatform::DXIL, 0, Layout(0,0)},
        {R::ShaderTargetPlatform::DXIL, 77, Layout(32,3)},
        {R::ShaderTargetPlatform::SPIRV, 77, Layout(16,2)}};
    R::MaterialParameterDesc tint;
    tint.id = R::MakeMaterialParameterId("tint-guid", "_Tint");
    tint.name = "_Tint";
    tint.displayName = "Tint";
    tint.type = R::UniformType::UNIFORM_FLOAT_VEC4;
    tint.defaultValue = std::array<float,4>{0.2f,0.4f,0.6f,1.0f};
    artifact.parameterSchema.parameters.push_back(tint);
    const auto bytes = R::SerializeShaderArtifact(artifact);
    const auto decoded = R::DeserializeShaderArtifact(bytes);
    ASSERT_TRUE(decoded);
    ASSERT_EQ(decoded->variantReflections.size(),3);
    EXPECT_EQ(decoded->variantReflections[1].reflection.constantBuffers[0].members[0].byteOffset,32);
    EXPECT_EQ(decoded->variantReflections[2].reflection.constantBuffers[0].bindingIndex,2);
    ASSERT_EQ(decoded->parameterSchema.parameters.size(),1);
    EXPECT_EQ(decoded->parameterSchema.parameters[0].id,tint.id);
    EXPECT_EQ((std::get<std::array<float,4>>(decoded->parameterSchema.parameters[0].defaultValue)[2]),0.6f);
}

TEST(MaterialRuntimeTests, ShaderSelectsPhysicalVariantAndKeepsPriorSnapshotAfterReload)
{
    const auto root = std::filesystem::temp_directory_path()/ ("nullus_material_runtime_"+NLS::Guid::New().ToString());
    const auto path = root/"Library"/"Artifacts"/"Tint"/std::string(64,'c');
    std::filesystem::create_directories(path.parent_path());
    R::ShaderArtifact artifact;
    artifact.sourcePath = "Assets/Tint.shader";
    artifact.subAssetKey = "shader:Tint";
    artifact.reflection = Layout(0,0);
    artifact.variantReflections = {{R::ShaderTargetPlatform::DXIL,0,Layout(0,0)},
        {R::ShaderTargetPlatform::DXIL,77,Layout(32,3)}};
    auto bytes = R::SerializeShaderArtifact(artifact);
    std::ofstream file(path,std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size()); file.close();
    auto* shader = R::ShaderLoader::Create(path.string());
    ASSERT_NE(shader,nullptr);
    const auto old = shader->GetReflectionSnapshot(R::ShaderTargetPlatform::DXIL,77);
    ASSERT_NE(old,nullptr);
    EXPECT_EQ(old->constantBuffers[0].bindingIndex,3);
    EXPECT_EQ(shader->GetReflectionSnapshot(R::ShaderTargetPlatform::DXIL,99),nullptr);
    EXPECT_EQ(shader->GetReflectionSnapshot(R::ShaderTargetPlatform::SPIRV,77),nullptr);
    R::ShaderLoader::Destroy(shader);
    EXPECT_EQ(old->constantBuffers[0].members[0].byteOffset,32);
    std::filesystem::remove_all(root);
}

TEST(MaterialRuntimeTests, ConstantCaptureUsesPhysicalOffsetsAndRejectsUnencodedArrays)
{
    R::MaterialParameterBlock parameters;
    parameters.Set("_Tint",NLS::Maths::Vector4(0.2f,0.4f,0.6f,1));
    auto layout = Layout(32,3).constantBuffers[0];
    std::vector<uint8_t> bytes;
    std::string error;
    ASSERT_TRUE(R::CaptureMaterialConstantBuffer(layout,parameters,bytes,error)) << error;
    EXPECT_EQ(bytes.size(),48);
    EXPECT_TRUE(std::all_of(bytes.begin(),bytes.begin()+32,[](uint8_t value){return value==0;}));
    float red = 0;
    std::memcpy(&red,bytes.data()+32,sizeof(red));
    EXPECT_FLOAT_EQ(red,0.2f);
    layout.members[0].arraySize = 2;
    EXPECT_FALSE(R::CaptureMaterialConstantBuffer(layout,parameters,bytes,error));
    EXPECT_NE(error.find("array"),std::string::npos);
}

TEST(MaterialRuntimeTests, RepeatedRawValuesPreserveParameterBindingAndGlobalRevisions)
{
    R::Material material;
    const std::any values[]{true, 3, 4u, .25f, .5,
        NLS::Maths::Vector2(1,2), NLS::Maths::Vector3(1,2,3), NLS::Maths::Vector4(1,2,3,4),
        NLS::Maths::Matrix4::Identity,
        static_cast<R::Texture2D*>(nullptr), static_cast<R::TextureCube*>(nullptr)};
    for (const auto& value : values)
    {
        material.SetRawParameter("value", value);
        const auto parameters = material.GetParameterRevision();
        const auto bindings = material.GetBindingRevision();
        const auto epoch = material.GetGlobalMutationEpoch();
        for (int frame = 0; frame < 3; ++frame) material.SetRawParameter("value", value);
        EXPECT_EQ(material.GetParameterRevision(), parameters);
        EXPECT_EQ(material.GetBindingRevision(), bindings);
        EXPECT_EQ(material.GetGlobalMutationEpoch(), epoch);
    }
    const auto before = material.GetBindingRevision();
    material.MarkParametersDirty();
    EXPECT_GT(material.GetBindingRevision(), before);
}

TEST(MaterialRuntimeTests, ChangedRawValuesAndUnknownPayloadsStillInvalidate)
{
    R::Material material;
    material.SetRawParameter("value", .0f);
    auto revision = material.GetBindingRevision();
    material.SetRawParameter("value", -.0f);
    EXPECT_GT(material.GetBindingRevision(), revision) << "Signed zero can affect shader arithmetic";
    revision = material.GetBindingRevision();
    material.SetRawParameter("value", 1);
    EXPECT_GT(material.GetBindingRevision(), revision);
    material.SetRawParameter("value", NLS::Maths::Vector3(1,2,3));
    revision = material.GetBindingRevision();
    material.SetRawParameter("value", NLS::Maths::Vector3(1,2,4));
    EXPECT_GT(material.GetBindingRevision(), revision);
    auto matrix = NLS::Maths::Matrix4::Identity;
    material.SetRawParameter("matrix", matrix);
    revision = material.GetBindingRevision();
    matrix.data[3] = 5;
    material.SetRawParameter("matrix", matrix);
    EXPECT_GT(material.GetBindingRevision(), revision);
    struct Unknown { int value; };
    material.SetRawParameter("unknown", Unknown{1});
    revision = material.GetBindingRevision();
    material.SetRawParameter("unknown", Unknown{1});
    EXPECT_GT(material.GetBindingRevision(), revision);
}

TEST(MaterialRuntimeTests, DynamicOverridesAreIndependentAndSurviveRebaseWithStableMaterialIdentity)
{
    auto* shader = R::Shader::CreateForTesting("Dynamic");
    shader->SetReflectionForTesting(Layout(0,0));
    {
        R::Material base(shader);
        base.Set("_Tint",NLS::Maths::Vector4(1,0,0,1));
        R::MaterialInstance first(base), second(base);
        const auto id = first.GetMaterial().GetInstanceId();
        std::string error;
        ASSERT_TRUE(first.SetParameter("_Tint",std::array<float,4>{0,1,0,1},error)) << error;
        EXPECT_FLOAT_EQ(base.Get<NLS::Maths::Vector4>("_Tint").x,1);
        EXPECT_FLOAT_EQ(second.GetMaterial().Get<NLS::Maths::Vector4>("_Tint").x,1);
        base.Set("_Tint",NLS::Maths::Vector4(0,0,1,1));
        ASSERT_TRUE(first.Rebase(base,error));
        EXPECT_EQ(first.GetMaterial().GetInstanceId(),id);
        EXPECT_FLOAT_EQ(first.GetMaterial().Get<NLS::Maths::Vector4>("_Tint").y,1);
        ASSERT_TRUE(first.ClearParameter("_Tint",error));
        EXPECT_FLOAT_EQ(first.GetMaterial().Get<NLS::Maths::Vector4>("_Tint").z,1);
        R::MaterialInstance grandchild(first.GetMaterial());
        base.Set("_Tint",NLS::Maths::Vector4(0.5f,0.25f,0.75f,1));
        R::MaterialInstance::NotifyBaseChanged(base);
        EXPECT_FLOAT_EQ(grandchild.GetMaterial().Get<NLS::Maths::Vector4>("_Tint").x,0.5f);
        EXPECT_TRUE(first.GetMaterial().IsDynamicInstance());
        EXPECT_FALSE(first.SetParameter("_Tint",2.0f,error));
    }
    R::Shader::DestroyForTesting(shader);
}
