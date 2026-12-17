#include <gtest/gtest.h>
#include <array>
#include <fstream>
#include "Core/AssemblyCore.h"
#include "Rendering/AssemblyRender.h"
#include "Guid.h"
#include "Assets/AssetMeta.h"
#include "Assets/ArtifactWriter.h"
#include "Rendering/Assets/MaterialAsset.h"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Rendering/Resources/Loaders/MaterialLoader.h"
#include "Reflection/Variant.h"
#include "Serialize/Serializer.h"
#include "Assets/SerializedFile.h"
#include "Json/json.hpp"
#include "Materials/MaterialDocument.h"
#include "Undo/EditorUndoService.h"



// These types live in NLS::Editor; this file is in NLS::Tests and names them unqualified.
using namespace NLS::Editor;
namespace
{
using namespace NLS::Render;
void InitializeRoot(MaterialAsset& asset)
{
    asset.identity = {"root", "material:main", "Assets/Root.mat"};
    asset.shader = {"shader","shader:Main","Assets/Main.shader"};
    asset.parameters.push_back({1,"_Value",UniformType::UNIFORM_FLOAT,0.1f});
    asset.staticParameters["FEATURE"] = true;
}
}

TEST(MaterialAssetTests, ChildOverrideAndExplicitFalseWinWithoutChangingParent)
{
    MaterialAsset root;
    InitializeRoot(root);
    MaterialAsset middle;
    middle.identity = {"middle","material:main","Assets/Middle.mat"}; middle.parent = root.identity;
    middle.parameters.push_back({1,"_Value",UniformType::UNIFORM_FLOAT,0.5f});
    MaterialAsset leaf;
    leaf.identity = {"leaf","material:main","Assets/Leaf.mat"}; leaf.parent = middle.identity;
    leaf.staticParameters["FEATURE"] = false;
    std::string error;
    auto rootState = std::make_shared<MaterialAsset>();
    rootState->CopyAuthoringStateFrom(root);
    auto middleState = std::make_shared<MaterialAsset>();
    middleState->CopyAuthoringStateFrom(middle);
    auto provider = [&](const MaterialAssetReference& ref) -> std::shared_ptr<const MaterialAsset>
        { if (ref.guid == "root") return rootState; if (ref.guid == "middle") return middleState; return {}; };
    const auto result = MaterialAssetResolver::Resolve(leaf,provider,error);
    ASSERT_TRUE(result) << error;
    EXPECT_FLOAT_EQ(std::get<float>(result->parameters.at("_Value").GetValue()),0.5f);
    EXPECT_FALSE(result->staticParameters.at("FEATURE"));
    EXPECT_TRUE(root.staticParameters.at("FEATURE"));
    EXPECT_EQ(result->ancestry.size(),3);
}

TEST(MaterialAssetTests, RejectsMissingParentsCyclesAndAmbiguousShaderOwnership)
{
    MaterialAsset child;
    child.identity = {"child",{},"Assets/Child.mat"}; child.parent = {"parent",{},"Assets/Parent.mat"};
    std::string error;
    EXPECT_FALSE(MaterialAssetResolver::Resolve(child,{},error));
    EXPECT_NE(error.find("Missing parent"),std::string::npos);
    const auto cycle = MaterialAssetResolver::Resolve(child,[&](const auto& ref) -> std::shared_ptr<const MaterialAsset>
    { auto parent = std::make_shared<MaterialAsset>(); parent->CopyAuthoringStateFrom(child);
      parent->identity = ref; parent->parent = child.identity; return parent; },error);
    EXPECT_FALSE(cycle);
    EXPECT_NE(error.find("cycle"),std::string::npos);
    MaterialAsset root;
    InitializeRoot(root);
    child.shader = root.shader;
    EXPECT_FALSE(child.Validate(error));
}

TEST(MaterialAssetTests, ParentReferenceSuppliesMissingIdentityWithoutMutatingSharedAsset)
{
    MaterialAsset child;
    child.identity = {"child", {}, "Assets/Child.mat"};
    child.parent = {"parent", "material:main", "Assets/Parent.mat"};
    auto parent = std::make_shared<MaterialAsset>();
    parent->shader.path = "Assets/Main.shader";
    std::string error;
    const auto provider = [&](const auto&) -> std::shared_ptr<const MaterialAsset> { return parent; };
    const auto resolved = MaterialAssetResolver::Resolve(child, provider, error);
    ASSERT_TRUE(resolved) << error;
    ASSERT_EQ(resolved->ancestry.size(), 2u);
    EXPECT_EQ(resolved->ancestry.front(), child.parent);
    EXPECT_TRUE(parent->identity.Empty());

    parent->shader = {};
    parent->parent = child.parent;
    EXPECT_FALSE(MaterialAssetResolver::Resolve(child, provider, error));
    EXPECT_NE(error.find("cycle"), std::string::npos);
    EXPECT_TRUE(parent->identity.Empty());
}

TEST(MaterialAssetTests, StableIdsSurviveParameterRenameAndUnknownValuesRemainRecoverable)
{
    MaterialAsset asset;
    InitializeRoot(asset);
    asset.parameters.push_back({2,"Removed",UniformType::UNIFORM_FLOAT,0.9f});
    MaterialParameterSchema schema;
    MaterialParameterDesc renamed;
    renamed.id = 1; renamed.name = "Renamed"; renamed.defaultValue = 0.0f;
    schema.parameters.push_back(renamed);
    std::string error;
    const auto resolved = MaterialAssetResolver::Resolve(asset,{},error,&schema);
    ASSERT_TRUE(resolved) << error;
    EXPECT_FLOAT_EQ(std::get<float>(resolved->parameters.at("Renamed").GetValue()),0.1f);
    EXPECT_EQ(resolved->orphanParameters.size(),1);
}

TEST(MaterialAssetTests, NativeAssetSaveReplacesOnlySourceAndPreservesInheritance)
{
    MaterialAsset asset;
    InitializeRoot(asset);
    asset.shader = {};
    asset.parent = asset.identity;
    asset.identity = {NLS::Guid::New().ToString(),"material:main","Assets/Child.mat"};
    const auto path = std::filesystem::temp_directory_path()/("NullusMaterial_"+NLS::Guid::New().ToString()+".mat");
    std::string error;
    ASSERT_TRUE(SaveMaterialAsset(asset,path,error)) << error;
    asset.staticParameters["FEATURE"] = false;
    ASSERT_TRUE(SaveMaterialAsset(asset,path,error)) << error;
    std::ifstream input(path,std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(input),{}};
    const auto envelope = nlohmann::json::parse(source);
    EXPECT_EQ(envelope.at("format"), "Nullus.AssetDefinition");
    EXPECT_EQ(envelope.at("schemaVersion"), MaterialAsset::DefinitionSchemaVersion);
    EXPECT_TRUE(envelope.at("value").contains("parent"));
    EXPECT_FALSE(envelope.at("value").contains("serializedPayload"));
    const auto decoded = LoadMaterialAsset(path,error);
    ASSERT_TRUE(decoded) << error;
    EXPECT_EQ(decoded->parent,asset.parent);
    EXPECT_FALSE(decoded->staticParameters.at("FEATURE"));
    NLS::Render::SamplerDesc sampler;sampler.wrapU=NLS::Render::TextureWrap::ClampToBorder;
    sampler.wrapV=NLS::Render::TextureWrap::MirrorRepeat;sampler.maxAnisotropy=8;sampler.mipLodBias=-1.5f;
    sampler.minLod=1;sampler.maxLod=6;sampler.compareEnabled=true;sampler.compareFunc=NLS::Render::EComparaisonAlgorithm::GREATER;
    sampler.borderColor={1,0.5f,0.25f,1};asset.samplerOverrides["sampler_Map"]=sampler;
    const auto roundtrip=DeserializeMaterialAsset(SerializeMaterialAsset(asset),error);ASSERT_TRUE(roundtrip)<<error;
    const auto& restored=roundtrip->samplerOverrides.at("sampler_Map");
    EXPECT_EQ(restored.wrapU,sampler.wrapU);EXPECT_EQ(restored.maxAnisotropy,8);EXPECT_EQ(restored.compareFunc,sampler.compareFunc);
    EXPECT_FLOAT_EQ(restored.mipLodBias,-1.5f);EXPECT_EQ(restored.borderColor,sampler.borderColor);
    const auto metadata = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(path));
    ASSERT_TRUE(metadata);
    EXPECT_EQ(metadata->id.ToString(), asset.identity.guid);
    input.close();
    std::filesystem::remove(path);
    std::filesystem::remove(NLS::Core::GetAssetMetaPath(path));
}

TEST(MaterialAssetTests, DefinitionArtifactRoundTripsThroughTheGenericCodec)
{
    NLS::AssemblyCore::Initialize();
    NLS::AssemblyRender::Initialize();
    const auto assetId = NLS::Core::AssetId(NLS::Guid::New());
    MaterialAsset root;
    InitializeRoot(root);
    NLS::Core::ArtifactPayload artifact;
    std::string error;
    ASSERT_TRUE(EncodeMaterialDefinitionArtifact(
        root,
        assetId,
        NLS::Core::MakeAssetTypeId("material"),
        "material",
        MaterialAsset::DefinitionSchemaVersion,
        artifact,
        error)) << error;

    MaterialAsset restored;
    ASSERT_TRUE(DecodeMaterialArtifact(artifact.payload, assetId, restored, error)) << error;
    EXPECT_EQ(restored.shader, root.shader);
    EXPECT_EQ(restored.staticParameters.at("FEATURE"), true);
    EXPECT_EQ(restored.identity.guid, assetId.ToString());

    auto altered = nlohmann::json{
        {"format", "Nullus.AssetDefinition"},
        {"assetTypeId", "material"},
        {"assetId", assetId.ToString()},
        {"schemaId", "material"},
        {"schemaVersion", MaterialAsset::DefinitionSchemaVersion},
        {"value", nlohmann::json::parse(SerializeMaterialAsset(restored))}};
    altered["value"]["identity"]["guid"] = NLS::Guid::New().ToString();
    const auto badArtifactPayload = nlohmann::json::to_cbor(altered);
    EXPECT_FALSE(DecodeMaterialArtifact(
        badArtifactPayload, assetId, restored, error));
    EXPECT_NE(error.find("identity"), std::string::npos);
    EXPECT_FALSE(DeserializeMaterialAsset(altered.dump(), error));
    EXPECT_NE(error.find("identity"), std::string::npos);

    MaterialAsset conflicting;
    InitializeRoot(conflicting);
    conflicting.identity.guid = NLS::Guid::New().ToString();
    EXPECT_FALSE(EncodeMaterialDefinitionArtifact(conflicting, assetId, NLS::Core::MakeAssetTypeId("material"),
        "material", MaterialAsset::DefinitionSchemaVersion, artifact, error));
    EXPECT_NE(error.find("identity"), std::string::npos);
}

TEST(MaterialAssetTests, TransferRoundTripsTheSameMaterialThroughTextAndBinaryArchives)
{
    NLS::AssemblyCore::Initialize();
    NLS::AssemblyRender::Initialize();
    MaterialAsset source;
    InitializeRoot(source);
    source.name = "Archive Material";
    source.parameters.emplace_back(2u, "_Albedo", UniformType::UNIFORM_SAMPLER_2D,
        std::string("Assets/Albedo.png#texture:main"));
    source.parameters.emplace_back(3u, "_Tint", UniformType::UNIFORM_FLOAT_VEC4,
        std::array<float, 4>{0.1f, 0.2f, 0.3f, 1.0f});
    source.parameters.emplace_back(4u, "_Enabled", UniformType::UNIFORM_BOOL, true);
    source.renderStateOverrides["surfaceMode"] = "transparent";
    SamplerDesc sampler;
    sampler.wrapU = TextureWrap::ClampToBorder;
    sampler.maxAnisotropy = 8u;
    sampler.borderColor = {1.0f, 0.5f, 0.25f, 1.0f};
    source.samplerOverrides.emplace("_Albedo", sampler);

    std::vector<uint8_t> text;
    std::vector<uint8_t> binary;
    std::string error;
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::SerializeTransfer(
        source, NLS::SerializationFormat::JsonText, text, error)) << error;
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::SerializeTransfer(
        source, NLS::SerializationFormat::Cbor, binary, error)) << error;
    EXPECT_EQ(nlohmann::json::parse(text.begin(), text.end()),
        nlohmann::json::from_cbor(binary.begin(), binary.end()));

    for (const auto format : {NLS::SerializationFormat::JsonText, NLS::SerializationFormat::Cbor, NLS::SerializationFormat::Binary})
    {
        std::vector<uint8_t> bytes;
        ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::SerializeTransfer(source, format, bytes, error)) << error;
        MaterialAsset restored;
        ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::DeserializeTransfer(
            restored, format, bytes.data(), bytes.size(), error)) << error;
        EXPECT_EQ(restored.name, source.name);
        EXPECT_EQ(restored.identity, source.identity);
        EXPECT_EQ(restored.parameters.size(), source.parameters.size());
        EXPECT_EQ(restored.parameters[0].GetValue(), source.parameters[0].GetValue());
        EXPECT_EQ(restored.parameters[1].GetValue(), source.parameters[1].GetValue());
        EXPECT_EQ(restored.parameters[2].GetValue(), source.parameters[2].GetValue());
        EXPECT_EQ(restored.renderStateOverrides, source.renderStateOverrides);
        EXPECT_EQ(restored.samplerOverrides.at("_Albedo").wrapU, sampler.wrapU);
        EXPECT_EQ(restored.samplerOverrides.at("_Albedo").maxAnisotropy, sampler.maxAnisotropy);
        EXPECT_EQ(restored.samplerOverrides.at("_Albedo").borderColor, sampler.borderColor);
    }
}

TEST(MaterialAssetTests, ReflectionFindsTextureReferencesInsideParameters)
{
    NLS::AssemblyCore::Initialize();
    NLS::AssemblyRender::Initialize();
    MaterialAsset material;
    material.shader.path = "Assets/Main.shader";
    material.parameters.emplace_back(1u, "_Map", UniformType::UNIFORM_SAMPLER_2D,
        std::string("Textures/Albedo.png#texture:main"));
    const auto textureId = NLS::Guid::New().ToString();
    material.parameters.emplace_back(2u, "_Cube", UniformType::UNIFORM_SAMPLER_CUBE,
        textureId + "#texture:sky");
    material.parameters.back().textureReference.path = "Textures/Sky.cubemap";
    material.parameters.emplace_back(3u, "_Default", UniformType::UNIFORM_SAMPLER_2D,
        std::string("white"));
    material.parameters.emplace_back(4u, "_Roughness", UniformType::UNIFORM_FLOAT, 0.4f);
    std::vector<NLS::Core::AssetReference> references;
    NLS::Core::CollectAssetReferences(NLS::meta::Variant(material, NLS::meta::variant_policy::NoCopy{}), references);
    ASSERT_EQ(references.size(), 3u);
    EXPECT_TRUE(std::any_of(references.begin(), references.end(), [](const auto& reference)
        { return reference.path == "Textures/Albedo.png" && reference.subAssetKey == "texture:main"; }));
    EXPECT_TRUE(std::any_of(references.begin(), references.end(), [&](const auto& reference)
        { return reference.guid == textureId && reference.subAssetKey == "texture:sky" &&
            reference.path == "Textures/Sky.cubemap"; }));
    EXPECT_TRUE(std::any_of(references.begin(), references.end(), [](const auto& reference)
        { return reference.path == "Assets/Main.shader"; }));
    std::string error;
    const auto serialized = SerializeMaterialAsset(material);
    const auto payload = nlohmann::json::parse(serialized);
    const auto& encoded = payload.at("parameters").at("parameters").at(0);
    EXPECT_EQ(encoded.at("textureReference").at("path"), "Textures/Albedo.png");
    EXPECT_EQ(encoded.at("textureReference").at("subAssetKey"), "texture:main");
    EXPECT_TRUE(encoded.at("default").is_null());
    auto ambiguous = payload;
    ambiguous["parameters"]["parameters"][0]["valueType"] = 5u;
    ambiguous["parameters"]["parameters"][0]["default"] = "Textures/Other.png";
    EXPECT_FALSE(DeserializeMaterialAsset(ambiguous.dump(), error));
    EXPECT_NE(error.find("both"), std::string::npos);
    auto restored = DeserializeMaterialAsset(serialized, error);
    ASSERT_TRUE(restored) << error;
    references.clear();
    auto value = NLS::meta::Variant(*restored, NLS::meta::variant_policy::NoCopy{});
    NLS::Core::CollectAssetReferences(value, references);
    EXPECT_EQ(references.size(), 3u);
    EXPECT_TRUE(std::any_of(references.begin(), references.end(), [&](const auto& reference)
        { return reference.guid == textureId && reference.subAssetKey == "texture:sky" &&
            reference.path == "Textures/Sky.cubemap"; }));
    restored->parameters.front().textureReference = {};
    EXPECT_TRUE(restored->Validate(error)) << error;
    EXPECT_TRUE(std::get<std::string>(restored->parameters.front().GetValue()).empty());
    references.clear();
    NLS::Core::CollectAssetReferences(value, references);
    EXPECT_EQ(references.size(), 2u);
}

TEST(MaterialAssetTests, SchemaTwoStringTextureMigratesToReflectedReference)
{
    MaterialAsset material;
    material.shader.path = "Assets/Main.shader";
    material.parameters.emplace_back(7u, "_Map", UniformType::UNIFORM_SAMPLER_2D,
        std::string("Textures/Old.png#texture:main"));
    auto value = nlohmann::json::parse(SerializeMaterialAsset(material));
    value["version"] = 2u;
    auto& parameter = value["parameters"]["parameters"][0];
    parameter.erase("textureReference");
    parameter["valueType"] = 5u;
    parameter["default"] = "Textures/Old.png#texture:main";
    const auto assetId = NLS::Core::AssetId::New();
    const nlohmann::json envelope = {
        {"format", "Nullus.AssetDefinition"},
        {"assetTypeId", NLS::Core::MakeAssetTypeId("material").value},
        {"assetId", assetId.ToString()},
        {"schemaId", "material"},
        {"schemaVersion", 2u},
        {"value", value}
    };
    const auto text = envelope.dump();
    std::string error;
    auto source = DeserializeMaterialAsset(text, error);
    ASSERT_TRUE(source) << error;
    ASSERT_EQ(source->parameters.size(), 1u);
    EXPECT_EQ(source->version, MaterialAsset::DefinitionSchemaVersion);
    EXPECT_EQ(source->parameters.front().textureReference.path, "Textures/Old.png");
    EXPECT_EQ(source->parameters.front().textureReference.subAssetKey, "texture:main");
    MaterialAsset artifact;
    const auto artifactPayload = nlohmann::json::to_cbor(envelope);
    ASSERT_TRUE(DecodeMaterialArtifact(artifactPayload, assetId, artifact, error)) << error;
    ASSERT_EQ(artifact.parameters.size(), 1u);
    EXPECT_EQ(artifact.parameters.front().textureReference, source->parameters.front().textureReference);
}

TEST(MaterialAssetTests, LegacyNativeMaterialMigratesToReflectedSource)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("NullusLegacyMaterial_" + NLS::Guid::New().ToString() + ".mat");
    const std::string legacy =
        "shaderLabMaterialVersion=1\n"
        "shader=Assets/Main.shader\n"
        "keywordOff FEATURE\n"
        "property _Value Float 0.25\n";
    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::Material;
    metadata.schemaName = "material";
    const auto bytes = NLS::Core::WriteSerializedFile(metadata,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(legacy.data()), legacy.size()));
    {
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    std::string error;
    const auto material = LoadMaterialAsset(path, error);
    ASSERT_TRUE(material) << error;
    EXPECT_FALSE(material->staticParameters.at("FEATURE"));
    ASSERT_TRUE(SaveMaterialAsset(*material, path, error)) << error;
    const auto reloaded = LoadMaterialAsset(path, error);
    ASSERT_TRUE(reloaded) << error;
    ASSERT_EQ(reloaded->parameters.size(), 1u);
    EXPECT_FLOAT_EQ(std::get<float>(reloaded->parameters.front().GetValue()), 0.25f);
    EXPECT_FALSE(reloaded->staticParameters.at("FEATURE"));
    std::filesystem::remove(path);
    std::filesystem::remove(NLS::Core::GetAssetMetaPath(path));
}

TEST(MaterialAssetTests, LegacyNumbersAllowWhitespaceAndSkipInvalidValues)
{
    std::string error;
    const auto material = DeserializeMaterialAsset(
        "shaderLabMaterialVersion=1\n"
        "shader=Assets/Main.shader\n"
        "property _Value Float +0.25  \n"
        "property _Detail Int +1 \n"
        "property _Bad Float 1oops\n"
        "property _BadSign Float +-1\n", error);
    ASSERT_TRUE(material) << error;
    ASSERT_EQ(material->parameters.size(), 2u);
    EXPECT_FLOAT_EQ(std::get<float>(material->parameters[0].GetValue()), 0.25f);
    EXPECT_EQ(std::get<int32_t>(material->parameters[1].GetValue()), 1);
}

TEST(MaterialAssetTests, LegacyDefinitionEnvelopeMigratesAndRejectsInvalidIdentityOrSchema)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusMaterialLegacyEnvelope_" + NLS::Guid::New().ToString());
    const auto path = root / "Legacy.mat";
    std::filesystem::create_directories(root);
    const auto metadata = NLS::Core::AssetMeta::CreateForAsset(path);
    ASSERT_TRUE(metadata.Save(NLS::Core::GetAssetMetaPath(path)));
    nlohmann::json envelope = {
        {"format", "Nullus.AssetDefinition"},
        {"assetTypeId", NLS::Core::MakeAssetTypeId("material").value},
        {"assetId", metadata.id.ToString()},
        {"schemaId", "material"},
        {"schemaVersion", 1u},
        {"value", {{"serializedPayload", "shaderLabMaterialVersion=1\nshader=Assets/Main.shader\nkeywordOff FEATURE\n"}}}
    };
    const auto write = [&] { std::ofstream(path, std::ios::binary | std::ios::trunc) << envelope.dump(); };
    write();
    std::string error;
    const auto legacy = LoadMaterialAsset(path, error);
    ASSERT_TRUE(legacy) << error;
    EXPECT_FALSE(legacy->staticParameters.at("FEATURE"));
    ASSERT_TRUE(SaveMaterialAsset(*legacy, path, error)) << error;
    std::ifstream input(path, std::ios::binary);
    const auto migrated = nlohmann::json::parse(input);
    input.close();
    EXPECT_EQ(migrated.at("schemaVersion"), MaterialAsset::DefinitionSchemaVersion);
    EXPECT_FALSE(migrated.at("value").contains("serializedPayload"));

    envelope["schemaVersion"] = MaterialAsset::DefinitionSchemaVersion + 1u;
    write();
    EXPECT_FALSE(LoadMaterialAsset(path, error));
    EXPECT_NE(error.find("schema version"), std::string::npos);
    envelope["schemaVersion"] = 1u;
    envelope["assetId"] = NLS::Guid::New().ToString();
    write();
    EXPECT_FALSE(LoadMaterialAsset(path, error));
    EXPECT_NE(error.find("identity"), std::string::npos);
    envelope["assetId"] = metadata.id.ToString();
    envelope["assetTypeId"] = NLS::Core::MakeAssetTypeId("texture").value;
    write();
    EXPECT_FALSE(LoadMaterialAsset(path, error));
    EXPECT_NE(error.find("AssetTypeId"), std::string::npos);
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(MaterialAssetTests, EditorDocumentSavesReloadsAndUndoPreservesSparseOverrides)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusMaterialDocument_" + NLS::Guid::New().ToString());
    const auto path = root / "Assets" / "Material.mat";
    NLS::Editor::EditorUndoService undo;
    NLS::Editor::MaterialDocument document(&undo);
    MaterialAsset material;
    material.shader.path = "Assets/Main.shader";
    document.New(material);
    ASSERT_TRUE(document.Save(path)) << document.Error();
    const auto originalId = document.Asset().identity.guid;
    const auto metadata = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(path));
    ASSERT_TRUE(metadata);
    EXPECT_EQ(metadata->id.ToString(), originalId);

    MaterialAsset edited;
    edited.CopyAuthoringStateFrom(document.Asset());
    edited.staticParameters["FEATURE"] = false;
    edited.parameters.push_back({42u, "_Value", UniformType::UNIFORM_FLOAT, 0.5f});
    ASSERT_TRUE(document.Apply(edited, "Edit material")) << document.Error();
    EXPECT_TRUE(document.IsDirty());
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_FALSE(document.Asset().staticParameters.contains("FEATURE"));
    ASSERT_TRUE(undo.RequestRedo().Succeeded());
    EXPECT_FALSE(document.Asset().staticParameters.at("FEATURE"));
    ASSERT_TRUE(document.Save()) << document.Error();

    NLS::Editor::MaterialDocument reopened;
    ASSERT_TRUE(reopened.Load(path)) << reopened.Error();
    EXPECT_EQ(reopened.Asset().identity.guid, originalId);
    EXPECT_FALSE(reopened.Asset().staticParameters.at("FEATURE"));
    ASSERT_EQ(reopened.Asset().parameters.size(), 1u);
    EXPECT_FLOAT_EQ(std::get<float>(reopened.Asset().parameters.front().GetValue()), 0.5f);
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(MaterialAssetTests, EditorSaveAsCreatesANewAssetIdentity)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusMaterialSaveAs_" + NLS::Guid::New().ToString());
    const auto originalPath = root / "Assets" / "Original.mat";
    const auto copyPath = root / "Assets" / "Copy.mat";
    NLS::Editor::EditorUndoService undo;
    NLS::Editor::MaterialDocument document(&undo);
    MaterialAsset material;
    material.shader.path = "Assets/Main.shader";
    material.staticParameters["FEATURE"] = false;
    document.New(material);
    ASSERT_TRUE(document.Save(originalPath)) << document.Error();
    const auto originalId = document.Asset().identity.guid;
    ASSERT_TRUE(document.Save(copyPath)) << document.Error();
    EXPECT_NE(document.Asset().identity.guid, originalId);
    EXPECT_EQ(document.Asset().identity.path, "Assets/Copy.mat");
    EXPECT_FALSE(document.IsDirty());
    std::string error;
    const auto original = LoadMaterialAsset(originalPath, error);
    ASSERT_TRUE(original) << error;
    const auto copy = LoadMaterialAsset(copyPath, error);
    ASSERT_TRUE(copy) << error;
    EXPECT_EQ(original->identity.guid, originalId);
    EXPECT_EQ(copy->identity.guid, document.Asset().identity.guid);
    EXPECT_FALSE(copy->staticParameters.at("FEATURE"));
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(MaterialAssetTests, SaveRejectsConflictingExistingMetadataIdentity)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("NullusMaterialIdentity_" + NLS::Guid::New().ToString() + ".mat");
    MaterialAsset material;
    material.identity.guid = NLS::Guid::New().ToString();
    material.shader.path = "Assets/Main.shader";
    std::string error;
    ASSERT_TRUE(SaveMaterialAsset(material, path, error)) << error;
    MaterialAsset other;
    other.CopyAuthoringStateFrom(material);
    other.identity.guid = NLS::Guid::New().ToString();
    EXPECT_FALSE(SaveMaterialAsset(other, path, error));
    EXPECT_NE(error.find("identity"), std::string::npos);
    const auto existing = LoadMaterialAsset(path, error);
    ASSERT_TRUE(existing) << error;
    EXPECT_EQ(existing->identity.guid, material.identity.guid);
    std::filesystem::remove(path);
    std::filesystem::remove(NLS::Core::GetAssetMetaPath(path));
}

TEST(MaterialAssetTests, RuntimeSavePreservesInheritanceAndRecordsOnlyChangedOverrides)
{
    const auto rootPath = std::filesystem::temp_directory_path() /
        ("NullusMaterialSparseSave_" + NLS::Guid::New().ToString());
    const auto path = rootPath / "Child.mat";
    MaterialAsset parent;
    InitializeRoot(parent);
    parent.staticParameters["INHERITED"] = true;
    MaterialAsset child;
    child.identity = {NLS::Guid::New().ToString(), "material:main", {}};
    child.parent = parent.identity;
    child.staticParameters["FEATURE"] = false;
    std::string error;
    auto parentState = std::make_shared<MaterialAsset>();
    parentState->CopyAuthoringStateFrom(parent);
    const auto resolved = MaterialAssetResolver::Resolve(child,
        [&](const auto&) -> std::shared_ptr<const MaterialAsset> { return parentState; }, error);
    ASSERT_TRUE(resolved) << error;

    MaterialLoader::LoadOptions options;
    options.loadMissingShaders = false;
    options.loadMissingTextures = false;
    std::unique_ptr<Material> runtime(MaterialLoader::CreateFromAsset(path.string(), child, *resolved, options));
    ASSERT_NE(runtime, nullptr);
    ASSERT_TRUE(MaterialLoader::TrySave(*runtime, path.string()));
    auto saved = LoadMaterialAsset(path, error);
    ASSERT_TRUE(saved) << error;
    EXPECT_EQ(saved->parent, child.parent);
    EXPECT_TRUE(saved->shader.Empty());
    EXPECT_FALSE(saved->staticParameters.at("FEATURE"));
    EXPECT_FALSE(saved->staticParameters.contains("INHERITED"));
    EXPECT_TRUE(saved->parameters.empty());

    runtime->DisableKeyword("INHERITED");
    runtime->SetRawParameter("_Value", 0.75f);
    ASSERT_TRUE(MaterialLoader::TrySave(*runtime, path.string()));
    saved = LoadMaterialAsset(path, error);
    ASSERT_TRUE(saved) << error;
    EXPECT_EQ(saved->parent, child.parent);
    EXPECT_FALSE(saved->staticParameters.at("FEATURE"));
    EXPECT_FALSE(saved->staticParameters.at("INHERITED"));
    ASSERT_EQ(saved->parameters.size(), 1u);
    EXPECT_EQ(saved->parameters.front().id, 1u);
    EXPECT_FLOAT_EQ(std::get<float>(saved->parameters.front().GetValue()), 0.75f);

    std::error_code ignored;
    std::filesystem::remove_all(rootPath, ignored);
}

TEST(MaterialAssetTests, RuntimeSaveWithoutAnAuthoringBaselineFailsWithoutOverwriting)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("NullusMaterialMissingBaseline_" + NLS::Guid::New().ToString() + ".mat");
    MaterialAsset child;
    MaterialAsset root;
    InitializeRoot(root);
    child.parent = root.identity;
    Material runtime;
    auto childState = std::make_shared<MaterialAsset>();
    childState->CopyAuthoringStateFrom(child);
    runtime.SetAssetData(childState);
    EXPECT_FALSE(MaterialLoader::TrySave(runtime, path.string()));
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST(MaterialAssetTests, RuntimeSaveDoesNotOverwriteArtifactStorage)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusMaterialArtifactSave_" + NLS::Guid::New().ToString());
    const auto path = root / "Library" / "Artifacts" / "ab" / std::string(64, 'a');
    std::filesystem::create_directories(path.parent_path());
    { std::ofstream output(path, std::ios::binary); output << "existing artifact"; }
    Material material;
    material.SetShaderLabSourcePath("Assets/Main.shader");
    EXPECT_FALSE(MaterialLoader::TrySave(material, path.string()));
    std::ifstream input(path, std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(input), {}), "existing artifact");
    input.close();
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}
