#include <gtest/gtest.h>

#include "CookTypes.h"
#include "CookInputPath.h"

#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactDatabasePatch.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactReader.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetPipelineVersions.h"
#include "Assets/AssetTypeRegistry.h"
#include "Assets/StructuredArtifactCodec.h"
#include "Assets/ContentSource.h"
#include "Assets/SerializedFile.h"
#include "Assets/LocalIdentifier.h"
#include "Assets/NpakArchive.h"
#include "AnimationCompiler/AnimationCompiler.h"
#include "Build/BuildPipelineInternal.h"
#include "Core/AssemblyCore.h"
#include "Core/Inputs/InputSerialization.h"
#include "Core/ServiceLocator.h"
#include "UI/Text/UIFontAtlas.h"
#include "Engine/Assets/AssetLoadService.h"
#include "Engine/Assets/InputActionsAsset.h"
#include "Engine/Serialize/ObjectReferenceResolver.h"
#include "Engine/Assets/InputProfileAsset.h"
#include "Engine/Assets/PhysicsAssetCompiler.h"
#include "Engine/Assets/RuntimeManifestSerialization.h"
#include "Engine/Components/UICanvasComponent.h"
#include "UI/Documents/UIDocument.h"
#include "UI/Core/UIElement.h"
#include "UI/Styling/UIStyleSheet.h"
#include "UI/Documents/VisualTreeAssetCodec.h"
#include "Tests/Fixtures/StructuredAssets/StructuredAssetFixtures.h"
#include "Guid.h"
#include "Json/json.hpp"
#include "MaterialCompiler/MaterialGraph.h"
#include "Properties/StructuredAssetEditSession.h"
#include "Platform/Process/Process.h"
#include "Platform/Process/ProcessRunner.h"
#include "Reflection/Field.h"
#include "Reflection/Function.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Reflection/TypeCreator.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Assets/MaterialAsset.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Assets/TextureFileIcon.h"
#include "Rendering/Resources/Material.h"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Serialize/BinaryTransfer.h"
#include "Serialize/Serializer.h"
#include "Serialize/ObjectGraphDocument.h"
#include "Serialize/ObjectGraphArtifact.h"
#include "Serialize/ObjectGraphReader.h"
#include "Serialize/ObjectGraphWriter.h"
#include "UI/Documents/VisualTreeAssetCodec.h"
#include "VFX/Authoring/VfxLibrary.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

void NLS::Tests::ShopConfig::Transfer(NLS::Core::ObjectArchive& archive)
{
    archive.TransferField("name", name);
    archive.TransferField("reorderPoint", reorderPoint);
    if (archive.IsReading() && !archive.HasField("inventory"))
        throw std::invalid_argument("ShopConfig is missing its inventory field.");
    archive.TransferField("inventory", settings);
}

void NLS::Tests::ReflectedOwnedObjectAsset::Transfer(NLS::Core::ObjectArchive& archive)
{
    archive.TransferField("name", name);
    if (archive.IsReading() && !archive.HasField("storedValue"))
        throw std::invalid_argument("Reflected owned asset is missing its stored value.");
    archive.TransferField("storedValue", value);
}

namespace
{
using NLS::Cook::AssetCompiler;
using NLS::Cook::CookOptions;
using NLS::Core::ImportedAssetDB;
using NLS::Core::ArtifactRecordStatus;
using NLS::Core::ArtifactType;
using NLS::Core::AssetId;
using NLS::Core::AssetMeta;
using NLS::Core::ReadArtifactFile;
using NLS::Core::ReadSerializedFile;

TEST(AssetCompilerTests, AssetTypeRegistrationDoesNotConstructAssetInstances)
{
    const auto& registry = NLS::Core::AssetTypeRegistry::Get();
    const auto* descriptor = registry.FindDefinition(NLS::Tests::DescriptorProbeAsset::StaticMetaTypeKey());
    ASSERT_NE(descriptor, nullptr);
    ASSERT_TRUE(descriptor->definition);
    EXPECT_EQ(descriptor->definition->definitionTypeKey, NLS::Tests::DescriptorProbeAsset::StaticMetaTypeKey());
    EXPECT_EQ(NLS::Tests::DescriptorProbeAsset::constructionCount, 0u);

    const auto itemType = NLS_TYPEOF(NLS::Tests::ItemConfig);
    const auto& provider = itemType.GetStaticMethod("DescribeItemAsset");
    ASSERT_TRUE(provider.IsValid());
    const auto* tags = provider.GetMeta().GetProperty<NLS::meta::Tag>();
    ASSERT_NE(tags, nullptr);
    EXPECT_TRUE(tags->HasTag("AssetTypeDescriptor"));
    EXPECT_EQ(tags->GetTag("Category"), "inventory");
    EXPECT_EQ(provider.GetReturnType(), NLS_TYPEOF(NLS::Core::AssetTypeDescriptor));
    EXPECT_EQ(registry.FindById("test.assets:item-config"), registry.FindByExtension("Item.itemcfg"));

    NLS::Tests::DescriptorProbeAsset instance;
    EXPECT_EQ(NLS::Tests::DescriptorProbeAsset::constructionCount, 1u);
}

TEST(AssetCompilerTests, FunctionTagsSurviveReflectionCopiesAndParseMultipleValues)
{
    const auto methods = NLS_TYPEOF(NLS::Tests::ItemConfig).GetStaticMethods();
    const auto provider = std::find_if(methods.begin(), methods.end(),
        [](const auto& method) { return method.GetName() == "DescribeItemAsset"; });
    ASSERT_NE(provider, methods.end());
    const auto* tags = provider->GetMeta().GetProperty<NLS::meta::Tag>();
    ASSERT_NE(tags, nullptr);
    EXPECT_TRUE(tags->HasTag("AssetTypeDescriptor"));
    EXPECT_EQ(tags->GetTag("Category"), "inventory");

    const auto component = NLS_TYPEOF(NLS::Engine::UICanvasComponent);
    ASSERT_TRUE(component.IsValid());
    EXPECT_TRUE(component.GetMeta().HasTag("DisallowMultipleComponent"));
    const auto sample = NLS::meta::Type::GetFromName("NLS::meta::MetaParserFieldMethodSample");
    ASSERT_TRUE(sample.IsValid());
    EXPECT_TRUE(sample.GetField("inspectorMetadataValue").GetMeta().HasTag("ReadOnly"));
    EXPECT_TRUE(sample.GetField("inspectorMetadataValue").GetMeta().HasTag("Advanced"));

    const NLS::meta::Tag combined("-asset-type -mode=read-only -priority= -2", "empty=");
    EXPECT_TRUE(combined.HasTag("asset-type"));
    EXPECT_EQ(combined.GetTag("mode"), "read-only");
    EXPECT_EQ(combined.GetTag("priority"), "-2");
    EXPECT_TRUE(combined.HasTag("empty"));
    EXPECT_FALSE(combined.HasTag("missing"));
}

TEST(AssetCompilerTests, WrappedObjectReflectedBaseCastAdjustsMultipleInheritance)
{
    using namespace NLS;
    const auto type = NLS_TYPEOF(Tests::ReflectedMultiBaseObject);
    ASSERT_TRUE(type.IsValid());
    ASSERT_EQ(type.GetReflectedBaseKey(), Tests::ReflectedObjectBase::StaticMetaTypeKey());

    Tests::ReflectedMultiBaseObject object;
    const auto* expected = static_cast<const Tests::ReflectedObjectBase*>(&object);
    ASSERT_NE(static_cast<const void*>(&object), static_cast<const void*>(static_cast<const Object*>(&object)));

    meta::Variant reference(object, meta::variant_policy::NoCopy{});
    EXPECT_EQ(type.CastToReflectedBase(reference, Tests::ReflectedObjectBase::StaticMetaTypeKey()), expected);
    EXPECT_EQ(&reference.GetValue<Tests::ReflectedObjectBase>(), expected);

    meta::Variant wrapped(&object, meta::variant_policy::WrapObject{});
    ASSERT_EQ(wrapped.GetType(), type);
    EXPECT_EQ(type.CastToReflectedBase(wrapped, Tests::ReflectedObjectBase::StaticMetaTypeKey()), expected);
    EXPECT_EQ(type.CastToReflectedBase(wrapped, Core::Asset::StaticMetaTypeKey()), nullptr);
    const auto copied = wrapped;
    EXPECT_EQ(type.CastToReflectedBase(copied, Tests::ReflectedObjectBase::StaticMetaTypeKey()), expected);

    meta::Variant empty(static_cast<Tests::ReflectedMultiBaseObject*>(nullptr), meta::variant_policy::WrapObject{});
    ASSERT_EQ(empty.GetType(), type);
    EXPECT_EQ(type.CastToReflectedBase(empty, Tests::ReflectedObjectBase::StaticMetaTypeKey()), nullptr);
    EXPECT_THROW((void)empty.GetValue<Tests::ReflectedMultiBaseObject>(), std::bad_cast);

    struct UnrelatedObject : Object {};
    EXPECT_THROW((void)wrapped.GetValue<UnrelatedObject>(), std::bad_cast);

    const auto& readOnlyObject = object;
    meta::Variant readOnly(&readOnlyObject, meta::variant_policy::WrapObject{});
    EXPECT_TRUE(readOnly.IsConst());
    EXPECT_EQ(type.CastToReflectedBase(readOnly, Tests::ReflectedObjectBase::StaticMetaTypeKey()), expected);

    struct ExtraPrefix { virtual ~ExtraPrefix() = default; uint64_t padding = 0u; };
    struct UnreflectedDerived : ExtraPrefix, Tests::ReflectedMultiBaseObject {} derived;
    meta::Variant nested(&derived, meta::variant_policy::WrapObject{});
    ASSERT_EQ(nested.GetType(), type);
    EXPECT_EQ(type.CastToReflectedBase(nested, Tests::ReflectedObjectBase::StaticMetaTypeKey()),
        static_cast<const Tests::ReflectedObjectBase*>(&derived));
    meta::Variant nestedReference(derived, meta::variant_policy::NoCopy{});
    ASSERT_EQ(nestedReference.GetType(), type);
    EXPECT_EQ(type.CastToReflectedBase(nestedReference, Tests::ReflectedObjectBase::StaticMetaTypeKey()),
        static_cast<const Tests::ReflectedObjectBase*>(&derived));
    EXPECT_EQ(&nestedReference.GetValue<Tests::ReflectedObjectBase>(),
        static_cast<const Tests::ReflectedObjectBase*>(&derived));

    auto owned = std::make_unique<Tests::ReflectedMultiBaseObject>();
    const auto handle = owned->GetHandle();
    meta::Variant borrowed(*owned, meta::variant_policy::NoCopy{});
    const auto borrowedCopy = borrowed;
    ASSERT_TRUE(Object::IsHandleAlive(handle));
    EXPECT_EQ(&borrowedCopy.GetValue<Tests::ReflectedObjectBase>(),
        static_cast<const Tests::ReflectedObjectBase*>(owned.get()));
    owned.reset();
    EXPECT_FALSE(Object::IsHandleAlive(handle));

    Tests::ReflectedCrossObject cross;
    const auto crossType = NLS_TYPEOF(Tests::ReflectedCrossObject);
    ASSERT_TRUE(crossType.IsValid());
    const auto* crossBase = static_cast<const Tests::ReflectedIndependentBase*>(&cross);
    ASSERT_NE(static_cast<const void*>(crossBase), static_cast<const void*>(static_cast<const Object*>(&cross)));
    meta::Variant crossWrapped(&cross, meta::variant_policy::WrapObject{});
    EXPECT_EQ(crossType.CastToReflectedBase(crossWrapped, Tests::ReflectedIndependentBase::StaticMetaTypeKey()), crossBase);
    EXPECT_EQ(&crossWrapped.GetValue<Tests::ReflectedIndependentBase>(), crossBase);
    meta::Variant crossReference(cross, meta::variant_policy::NoCopy{});
    EXPECT_EQ(crossType.CastToReflectedBase(crossReference, Tests::ReflectedIndependentBase::StaticMetaTypeKey()), crossBase);
    EXPECT_EQ(&crossReference.GetValue<Tests::ReflectedIndependentBase>(), crossBase);
}

TEST(AssetCompilerTests, ReflectedObjectFactoryOwnsCreatedObject)
{
    using namespace NLS;
    const auto type = NLS_TYPEOF(Tests::ReflectedMultiBaseObject);
    ASSERT_TRUE(type.IsObject());
    auto object = meta::TypeCreator::CreateOwnedObject(type);
    ASSERT_NE(object, nullptr);
    EXPECT_NE(dynamic_cast<Tests::ReflectedMultiBaseObject*>(object.get()), nullptr);
    EXPECT_EQ(object->GetType(), type);
    const auto handle = object->GetHandle();
    ASSERT_TRUE(Object::IsHandleAlive(handle));
    object.reset();
    EXPECT_FALSE(Object::IsHandleAlive(handle));

    const auto copyableObject = NLS_TYPEOF(meta::MetaProperty);
    ASSERT_TRUE(copyableObject.IsObject());
    EXPECT_NE(meta::TypeCreator::CreateOwnedObject(copyableObject), nullptr);
    EXPECT_FALSE(NLS_TYPEOF(int).IsObject());
    EXPECT_EQ(meta::TypeCreator::CreateOwnedObject(NLS_TYPEOF(int)), nullptr);
}

TEST(AssetCompilerTests, ReflectedInstanceOwnsObjectsAndPreservesValueTypes)
{
    using namespace NLS;
    auto value = meta::TypeCreator::CreateInstance(NLS_TYPEOF(Tests::ItemSettings));
    ASSERT_TRUE(value.Value().IsValid());
    EXPECT_EQ(value.Value().GetValue<Tests::ItemSettings>().stackLimit, 99);

    const auto objectType = NLS_TYPEOF(Tests::ReflectedMultiBaseObject);
    auto object = meta::TypeCreator::CreateInstance(objectType);
    ASSERT_TRUE(object.Value().IsValid());
    EXPECT_EQ(object.Value().GetType(), objectType);
    auto& concrete = object.Value().GetValue<Tests::ReflectedMultiBaseObject>();
    concrete.value = 37;
    const auto originalHandle = concrete.GetHandle();

    auto moved = std::move(object);
    EXPECT_TRUE(Object::IsHandleAlive(originalHandle));
    EXPECT_EQ(moved.Value().GetValue<Tests::ReflectedMultiBaseObject>().value, 37);
    auto replacement = meta::TypeCreator::CreateInstance(objectType);
    ASSERT_TRUE(replacement.Value().IsValid());
    const auto replacementHandle = replacement.Value().GetValue<Tests::ReflectedMultiBaseObject>().GetHandle();
    moved = std::move(replacement);
    EXPECT_FALSE(Object::IsHandleAlive(originalHandle));
    EXPECT_TRUE(Object::IsHandleAlive(replacementHandle));
    moved = meta::TypeCreator::Instance();
    EXPECT_FALSE(Object::IsHandleAlive(replacementHandle));

    auto invalid = meta::TypeCreator::CreateInstance(meta::Type());
    EXPECT_FALSE(invalid.Value().IsValid());
    auto abstract = meta::TypeCreator::CreateInstance(NLS_TYPEOF(Tests::ShopAssetBase));
    EXPECT_FALSE(abstract.Value().IsValid());
}

TEST(AssetCompilerTests, CopyingReflectedFieldsPreservesObjectIdentity)
{
    using namespace NLS;
    Tests::ReflectedOwnedObjectAsset source;
    Tests::ReflectedOwnedObjectAsset target;
    source.value = 42;
    target.value = 11;
    const auto sourceHandle = source.GetHandle();
    const auto targetHandle = target.GetHandle();
    meta::Variant sourceValue(&source, meta::variant_policy::WrapObject {});
    meta::Variant targetValue(&target, meta::variant_policy::WrapObject {});

    ASSERT_NO_THROW(Core::AssetDefinitionSerializer::CopyFields(targetValue, sourceValue));
    EXPECT_EQ(target.value, 42);
    EXPECT_EQ(source.value, 42);
    EXPECT_EQ(target.GetHandle(), targetHandle);
    EXPECT_EQ(source.GetHandle(), sourceHandle);
    EXPECT_TRUE(Object::IsHandleAlive(targetHandle));
    EXPECT_TRUE(Object::IsHandleAlive(sourceHandle));
}

TEST(AssetCompilerTests, TemplateWrappedAssetInheritsReflectedFields)
{
    using namespace NLS;
    AssemblyCore::Initialize();
    Tests::TemplateAsset source;
    const auto type = NLS_TYPEOF(Tests::TemplateAsset);
    ASSERT_TRUE(type.IsObject());
    EXPECT_EQ(source.GetType(), type);
    ASSERT_NE(Core::AssetTypeRegistry::Get().FindDefinition(type.GetKey()), nullptr);
    source.inheritedValue = 47;
    source.ownValue = 71;
    const auto fields = Core::AssetDefinitionSerializer::SerializeFields(
        meta::Variant(source, meta::variant_policy::NoCopy {}));
    ASSERT_TRUE(fields.contains("inheritedValue"));
    EXPECT_EQ(fields.at("inheritedValue"), 47);
    EXPECT_EQ(fields.at("ownValue"), 71);

    Tests::TemplateAsset target;
    meta::Variant targetValue(target, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionSerializer::DeserializeFields(targetValue, fields);
    EXPECT_EQ(target.inheritedValue, 47);
    EXPECT_EQ(target.ownValue, 71);
}

std::filesystem::path MakeTemporaryDirectory(const std::string& name)
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("nullus-cook-" + name + "-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code error;
    std::filesystem::remove_all(directory, error);
    std::filesystem::create_directories(directory, error);
    return directory;
}

void WriteFile(const std::filesystem::path& path, const std::string& text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << text;
}

const std::array<uint8_t, 70u> kTinyPng {
    0x89,0x50,0x4E,0x47,0x0D,0x0A,0x1A,0x0A,0x00,0x00,0x00,0x0D,0x49,0x48,
    0x44,0x52,0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x01,0x08,0x06,0x00,0x00,
    0x00,0x1F,0x15,0xC4,0x89,0x00,0x00,0x00,0x0D,0x49,0x44,0x41,0x54,0x78,
    0xDA,0x63,0x64,0xF8,0xCF,0x50,0x0F,0x00,0x03,0x86,0x01,0x80,0x5A,0x34,
    0x7D,0x6B,0x00,0x00,0x00,0x00,0x49,0x45,0x4E,0x44,0xAE,0x42,0x60,0x82
};

struct CookFixture
{
    std::filesystem::path root;
    std::filesystem::path assets;
    std::filesystem::path database;
    std::filesystem::path artifacts;
    std::filesystem::path texturePath;
    std::filesystem::path prefabPath;
    std::filesystem::path materialPath;
    std::filesystem::path uiPath;
    std::filesystem::path scenePath;
};

CookFixture MakeCookFixture(const std::string& name)
{
    CookFixture fixture;
    fixture.root = MakeTemporaryDirectory(name);
    fixture.assets = fixture.root / "Assets";
    fixture.database = fixture.root / "Library" / "ArtifactDB";
    fixture.artifacts = fixture.root / "Library" / "Artifacts";
    std::filesystem::create_directories(fixture.assets);
    std::filesystem::create_directories(fixture.database);

    fixture.texturePath = fixture.assets / "Textures" / "White.png";
    std::filesystem::create_directories(fixture.texturePath.parent_path());
    {
        std::ofstream texture(fixture.texturePath, std::ios::binary | std::ios::trunc);
        texture.write(reinterpret_cast<const char*>(kTinyPng.data()), static_cast<std::streamsize>(kTinyPng.size()));
    }
    WriteFile(
        fixture.texturePath.string() + ".meta",
        "GUID=" + NLS::Guid::NewDeterministic("cook-texture-" + name).ToString() +
            "\nASSET_TYPE=texture\nIMPORTER_ID=texture\nIMPORTER_VERSION=1\nTEXTURE_SRGB=true\nTEXTURE_MIPMAP_ENABLED=true\n");

    fixture.prefabPath = fixture.assets / "Prefabs" / "Prop.prefab";
    WriteFile(
        fixture.prefabPath,
        "{\n"
        "  \"documentId\": \"" + NLS::Guid::NewDeterministic("cook-prefab-doc-" + name).ToString() + "\",\n"
        "  \"root\": \"" + NLS::Guid::NewDeterministic("cook-prefab-root-" + name).ToString() + "\",\n"
        "  \"format\": \"Nullus.ObjectGraph.Prefab\",\n"
        "  \"objects\": []\n"
        "}\n");
    WriteFile(
        fixture.prefabPath.string() + ".meta",
        "GUID=" + NLS::Guid::NewDeterministic("cook-prefab-" + name).ToString() +
            "\nASSET_TYPE=prefab\nIMPORTER_ID=prefab\nIMPORTER_VERSION=1\n");

    fixture.materialPath = fixture.assets / "Materials" / "Paint.mat";
    {
        NLS::Core::SerializedFileMetadata metadata;
        metadata.artifactType = NLS::Core::ArtifactType::Material;
        metadata.schemaName = "material";
        metadata.schemaVersion = 1u;
        metadata.displayName = "Paint";
        const std::string payload =
            "shaderLabMaterialVersion=1\n"
            "shader=Assets/Engine/Shaders/ShaderLab/StandardPBR.shader\n"
            "surfaceMode=Opaque\n";
        const auto bytes = NLS::Core::WriteSerializedFile(
            metadata,
            std::span<const uint8_t>(
                reinterpret_cast<const uint8_t*>(payload.data()),
                payload.size()));
        std::filesystem::create_directories(fixture.materialPath.parent_path());
        std::ofstream material(fixture.materialPath, std::ios::binary | std::ios::trunc);
        material.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    WriteFile(
        fixture.materialPath.string() + ".meta",
        "GUID=" + NLS::Guid::NewDeterministic("cook-material-" + name).ToString() +
            "\nASSET_TYPE=material\nIMPORTER_ID=material\nIMPORTER_VERSION=1\n");

    fixture.uiPath = fixture.assets / "UI" / "Hud.nxml";
    WriteFile(fixture.uiPath, "<VisualElement />");
    WriteFile(
        fixture.uiPath.string() + ".meta",
        "GUID=" + NLS::Guid::NewDeterministic("cook-ui-" + name).ToString() +
            "\nASSET_TYPE=visual-tree-asset\nIMPORTER_ID=visual-tree-asset\nIMPORTER_VERSION=1\n");

    fixture.scenePath = fixture.assets / "Scenes" / "Main.scene";
    WriteFile(
        fixture.scenePath,
        "{\n"
        "  \"documentId\": \"" + NLS::Guid::NewDeterministic("cook-scene-doc-" + name).ToString() + "\",\n"
        "  \"root\": \"" + NLS::Guid::NewDeterministic("cook-scene-root-" + name).ToString() + "\",\n"
        "  \"format\": \"Nullus.ObjectGraph.Scene\",\n"
        "  \"objects\": []\n"
        "}\n");
    WriteFile(
        fixture.scenePath.string() + ".meta",
        "GUID=" + NLS::Guid::NewDeterministic("cook-scene-" + name).ToString() +
            "\nASSET_TYPE=scene\nIMPORTER_ID=scene\nIMPORTER_VERSION=1\n");
    return fixture;
}

CookOptions MakeOptions(const CookFixture& fixture)
{
    CookOptions options;
    options.projectRoot = fixture.root;
    options.assetsRoot = fixture.assets;
    options.artifactDatabasePath = fixture.database;
    options.artifactRoot = fixture.artifacts;
    options.stagingRoot = fixture.root / "Library" / "ArtifactStaging" / "Cook";
    // Native collision cooking requires the host platform and architecture.
    options.target.artifactPlatform = NLS::Platform::CurrentArtifactPlatformTag();
    options.target.platform = options.target.artifactPlatform;
    options.target.architecture = NLS::Build::ToString(NLS::Build::DetectHostArchitecture());
    options.target.graphicsBackend = "dx12";
    return options;
}

TEST(AssetCompilerTests, FontImportBakesAStaticAtlasArtifact)
{
    const auto fixture = MakeCookFixture("font-bake");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup {fixture.root};
    const auto options = MakeOptions(fixture);

    const auto fontPath = fixture.assets / "Fonts" / "Ruda-Bold.ttf";
    std::filesystem::create_directories(fontPath.parent_path());
    std::filesystem::copy_file(
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Fonts/Ruda-Bold.ttf",
        fontPath,
        std::filesystem::copy_options::overwrite_existing);
    WriteFile(
        fontPath.string() + ".meta",
        "GUID=" + NLS::Guid::NewDeterministic("cook-font-bake").ToString() +
            "\nASSET_TYPE=font\nIMPORTER_ID=font\nIMPORTER_VERSION=1\n");

    const auto cooked = AssetCompiler::CookAssets(options, {fontPath});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    ASSERT_EQ(cooked.cooked, 1u);

    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto meta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(fontPath));
    ASSERT_TRUE(meta.has_value());
    const auto manifest = database.BuildManifestForSource(meta->id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest.has_value());
    ASSERT_FALSE(manifest->subAssets.empty());

    std::string readError;
    auto artifactPath = std::filesystem::path(manifest->subAssets.front().artifactPath);
    if (artifactPath.is_relative())
        artifactPath = fixture.root / artifactPath;
    NLS::Core::ArtifactReadOptions readOptions;
    readOptions.expectedType = NLS::Core::ArtifactType::Font;
    readOptions.requireRuntimeAuthorization = false;
    readOptions.payloadValidation =
        NLS::Core::SerializedFilePayloadValidation::TrustContentAddressedStorage;
    const auto container = NLS::Core::ReadArtifactFile(artifactPath, readOptions, &readError);
    ASSERT_TRUE(container.has_value()) << "path=" << artifactPath.string() << " error=" << readError;
    const auto& payload = container->payload;

    // The artifact must be a baked atlas, not the source TTF bytes.
    NLS::UI::UIFontAtlas loaded;
    ASSERT_TRUE(NLS::UI::LoadBakedUIFontAtlas(loaded, payload.data(), payload.size()));
    EXPECT_FALSE(loaded.GetPages().empty());
    EXPECT_TRUE(loaded.IsSdfEnabled());
    EXPECT_TRUE(loaded.Find({ 1u, 'A', 90u }).has_value());
}

CookOptions MakeWin64TextureOptions(const CookFixture& fixture)
{
    auto options = MakeOptions(fixture);
    options.target.platform = "windows";
    options.target.artifactPlatform = "win64";
    options.target.architecture = "x64";
    options.target.graphicsBackend = "dx12";
    return options;
}

TEST(AssetCompilerTests, TextureEncodingTracksBackendChangesWithinTheWin64ArtifactTarget)
{
    const auto fixture = MakeCookFixture("win64-texture-backend");
    auto options = MakeWin64TextureOptions(fixture);
    const auto meta = AssetMeta::Load(NLS::Core::GetAssetMetaPath(fixture.texturePath));
    ASSERT_TRUE(meta);
    ImportedAssetDB database;
    const auto cook = [&]
    { return AssetCompiler::CookAsset(options, fixture.texturePath, *meta, database); };
    const auto first = cook();
    ASSERT_TRUE(first.Succeeded()) << first.FormatSummary();
    EXPECT_EQ(first.cooked, 1u);
    EXPECT_EQ(cook().skipped, 1u);
    options.target.graphicsBackend = "vulkan";
    const auto second = cook();
    ASSERT_TRUE(second.Succeeded()) << second.FormatSummary();
    ASSERT_EQ(second.cooked, 1u);
    const auto manifest = database.BuildManifestForSource(meta->id, "win64");
    ASSERT_TRUE(manifest && manifest->FindPrimaryArtifact());
    const auto texture = NLS::Render::LoadTextureArtifact(fixture.root / manifest->FindPrimaryArtifact()->artifactPath);
    ASSERT_TRUE(texture);
    EXPECT_EQ(texture->format, NLS::Render::TextureFormat::RGBA8);
    EXPECT_EQ(texture->encoderId, "rgba8-passthrough");
    EXPECT_EQ(cook().skipped, 1u);
    std::filesystem::remove_all(fixture.root);
}

TEST(AssetCompilerTests, CookedTextureSupportsVerifiedMipReadsWithOriginalPrimaryIdentity)
{
    const auto fixture = MakeCookFixture("texture-indexed-mips");
    auto options = MakeOptions(fixture);
    options.target.graphicsBackend = "vulkan";
    const auto source = fixture.texturePath.parent_path() / "Small.tga";
    std::vector<uint8_t> image(18 + 8 * 4 * 3, 0);
    image[2] = 2;
    image[12] = 8;
    image[14] = 4;
    image[16] = 24;
    std::fill(image.begin() + 18, image.end(), 98u);
    std::ofstream(source, std::ios::binary).write(reinterpret_cast<const char*>(image.data()), image.size());
    auto meta = AssetMeta::CreateForAsset(source);
    meta.settings["TEXTURE_MIPMAP_ENABLED"] = "true";
    ASSERT_TRUE(meta.Save(NLS::Core::GetAssetMetaPath(source)));
    ImportedAssetDB database;
    const auto cooked = AssetCompiler::CookAsset(options, source, meta, database);
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    const auto manifest = database.BuildManifestForSource(meta.id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest && manifest->FindPrimaryArtifact());
    const auto& primary = *manifest->FindPrimaryArtifact();
    const auto path = fixture.root / primary.artifactPath;
    const auto complete = ReadArtifactFile(path, {ArtifactType::Texture, "texture"});
    ASSERT_TRUE(complete);
    const auto id = NLS::Core::MakeLocalIdentifierInFile(meta.id.GetGuid(), primary.subAssetKey);
    ASSERT_NE(complete->metadata.FindObject(id), nullptr);
    const auto texture = NLS::Render::DecodeTextureArtifact(*complete);
    ASSERT_TRUE(texture);
    ASSERT_GE(texture->mips.size(), 3u);
    EXPECT_EQ(complete->metadata.objects.size(), texture->mips.size() + 2u);
    const auto icon = NLS::Render::LoadTextureFileIcon(path, meta.id, primary.subAssetKey);
    ASSERT_TRUE(icon);
    EXPECT_EQ(icon->pixels[4u * 16u * 4u], 98u);
    EXPECT_EQ(icon->pixels[4u * 16u * 4u + 3u], 255u);
    EXPECT_EQ(icon->pixels[11u * 16u * 4u + 3u], 0u);
    EXPECT_FALSE(NLS::Render::LoadTextureFileIcon(path, NLS::Core::AssetId::New(), primary.subAssetKey));
    EXPECT_FALSE(NLS::Render::LoadTextureFileIcon(path, meta.id, "texture:other"));
    const auto selected = NLS::Render::LoadTextureArtifactForSize(path, 2u, NLS::Render::TextureMipSelection::Cover);
    ASSERT_TRUE(selected);
    ASSERT_EQ(selected->mips.size(), 1u);
    EXPECT_EQ(selected->mips[0].pixels, texture->mips[2].pixels);
    std::filesystem::remove_all(fixture.root);
}

TEST(AssetCompilerTests, CookInputPathsDistinguishMetadataAndSameNamedSources)
{
    using NLS::Cook::NormalizeCookInputPath;
    const auto project = std::filesystem::current_path();
    const auto inside = project / "Assets" / "Sprite.shader";
    EXPECT_EQ(NormalizeCookInputPath(project, inside), std::filesystem::path("Assets/Sprite.shader"));
#if defined(_WIN32)
    const auto external = std::filesystem::path(project.root_name() == "C:" ? "D:/" : "C:/") / "Engine";
    const auto source = external / "Shaders" / "Sprite.shader";
    const auto metadata = NLS::Core::GetAssetMetaPath(source);
    const auto other = external / "Overrides" / "Sprite.shader";
    EXPECT_EQ(NormalizeCookInputPath(project, source), source);
    EXPECT_EQ(NormalizeCookInputPath(project, metadata), metadata);
    EXPECT_NE(NormalizeCookInputPath(project, source), NormalizeCookInputPath(project, other));
#endif
}

TEST(AssetCompilerTests, TexturePipelineVersionInvalidatesTheCompilerCache)
{
    const auto fixture = MakeCookFixture("texture-pipeline-version");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup {fixture.root};
    const auto options = MakeOptions(fixture);
    const auto meta = AssetMeta::Load(NLS::Core::GetAssetMetaPath(fixture.texturePath));
    ASSERT_TRUE(meta.has_value());

    const auto first = AssetCompiler::CookAssets(options, {fixture.texturePath});
    ASSERT_TRUE(first.Succeeded()) << first.FormatSummary();
    ASSERT_EQ(first.cooked, 1u);
    const auto cached = AssetCompiler::CookAssets(options, {fixture.texturePath});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 1u);

    for (const bool removeVersion : {false, true})
    {
        ImportedAssetDB database;
        ASSERT_TRUE(database.Load(fixture.database));
        auto manifest = database.BuildManifestForSource(meta->id, options.target.artifactPlatform);
        ASSERT_TRUE(manifest.has_value());
        auto version = std::find_if(manifest->dependencies.begin(), manifest->dependencies.end(),
            [](const auto& dependency)
            {
                return dependency.kind == NLS::Core::AssetDependencyKind::PostprocessorVersion &&
                    dependency.value == NLS::Core::kExternalTextureBuildPipelineDependencyName;
            });
        ASSERT_NE(version, manifest->dependencies.end());
        if (removeVersion)
            manifest->dependencies.erase(version);
        else
            version->hashOrVersion = std::to_string(NLS::Core::kExternalTextureBuildPipelineVersion + 1u);
        database.UpsertManifest(*manifest, manifest->sourcePath, ArtifactRecordStatus::UpToDate);
        ASSERT_TRUE(database.Save(fixture.database)) << database.GetLastError();

        const auto current = AssetCompiler::AreCookedInputsCurrent(options, fixture.texturePath, *meta, *manifest);
        ASSERT_TRUE(current.has_value());
        EXPECT_FALSE(*current);
        const auto rebuilt = AssetCompiler::CookAssets(options, {fixture.texturePath});
        ASSERT_TRUE(rebuilt.Succeeded()) << rebuilt.FormatSummary();
        EXPECT_EQ(rebuilt.cooked, 1u);
        EXPECT_EQ(rebuilt.skipped, 0u);
    }
}

TEST(AssetCompilerTests, VfxSystemTracksShaderToolchainForCacheReuse)
{
    const auto fixture = MakeCookFixture("vfx-shader-toolchain");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup {fixture.root};
    const auto source = fixture.assets / "Effect.vfx";
    WriteFile(source, NLS::VFX::SerializeSystem(NLS::VFX::CreateDefaultSystem("Effect")));
    const auto meta = AssetMeta::CreateForAsset(source);
    ASSERT_TRUE(meta.Save(NLS::Core::GetAssetMetaPath(source)));
    const auto options = MakeOptions(fixture);

    const auto first = AssetCompiler::CookAssets(options, {source});
    ASSERT_TRUE(first.Succeeded()) << first.FormatSummary();
    ASSERT_EQ(first.cooked, 1u);
    const auto cached = AssetCompiler::CookAssets(options, {source});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 1u);

    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(fixture.database));
    auto manifest = database.BuildManifestForSource(meta.id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    const auto toolchain = std::find_if(manifest->dependencies.begin(), manifest->dependencies.end(),
        [](const auto& dependency)
        {
            return dependency.kind == NLS::Core::AssetDependencyKind::PostprocessorVersion &&
                dependency.value == "shader-compiler-toolchain";
        });
    ASSERT_NE(toolchain, manifest->dependencies.end());
    toolchain->hashOrVersion = "stale-toolchain";
    database.UpsertManifest(*manifest, manifest->sourcePath, ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.Save(fixture.database)) << database.GetLastError();
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, source, meta, *manifest), false);
    const auto rebuilt = AssetCompiler::CookAssets(options, {source});
    ASSERT_TRUE(rebuilt.Succeeded()) << rebuilt.FormatSummary();
    EXPECT_EQ(rebuilt.cooked, 1u);
}

TEST(AssetCompilerTests, ChangedManifestImporterIdentityInvalidatesTheCompilerCache)
{
    const auto fixture = MakeCookFixture("importer-identity");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup {fixture.root};
    const auto options = MakeOptions(fixture);
    const auto meta = AssetMeta::Load(NLS::Core::GetAssetMetaPath(fixture.texturePath));
    ASSERT_TRUE(meta);
    const auto first = AssetCompiler::CookAssets(options, {fixture.texturePath});
    ASSERT_TRUE(first.Succeeded()) << first.FormatSummary();
    ASSERT_EQ(first.cooked, 1u);

    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(fixture.database));
    auto manifest = database.BuildManifestForSource(meta->id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    manifest->importerId = "different-importer";
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, fixture.texturePath, *meta, *manifest), false);
    database.UpsertManifest(*manifest, manifest->sourcePath, ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.Save(fixture.database)) << database.GetLastError();
    const auto rebuilt = AssetCompiler::CookAssets(options, {fixture.texturePath});
    ASSERT_TRUE(rebuilt.Succeeded()) << rebuilt.FormatSummary();
    EXPECT_EQ(rebuilt.cooked, 1u);
}

constexpr const char* kArtifactDatabaseChildPath = "NLS_TEST_ARTIFACT_DATABASE_CHILD";

NLS::Platform::ProcessRunResult RunArtifactDatabaseChild(const std::filesystem::path& path)
{
    NLS::Platform::ProcessRunOptions child;
    child.executable = NLS::Platform::GetCurrentExecutablePath();
    child.workingDirectory = NLS_ROOT_DIR;
    child.arguments = {"--gtest_filter=AssetCompilerTests.ConditionalArtifactDatabaseCommitPreservesConcurrentWrites"};
    child.environment[kArtifactDatabaseChildPath] = path.generic_string();
    for (const auto* key : {"PATH", "SystemRoot", "WINDIR", "TMP", "TEMP", "LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"})
        if (const auto* value = std::getenv(key)) child.environment[key] = value;
    child.timeout = std::chrono::seconds(20);
    return NLS::Platform::Run(child);
}

std::optional<NLS::Core::SerializedFile> ReadCookedFixtureArtifact(
    const CookFixture& fixture, const CookOptions& options, AssetId id, ArtifactType type)
{
    ImportedAssetDB database;
    if (!database.Load(options.artifactDatabasePath)) return std::nullopt;
    const auto manifest = database.BuildManifestForSource(id, options.target.artifactPlatform);
    if (!manifest || !manifest->FindPrimaryArtifact()) return std::nullopt;
    std::ifstream input(fixture.root / manifest->FindPrimaryArtifact()->artifactPath, std::ios::binary);
    if (!input) return std::nullopt;
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    return NLS::Core::ReadSerializedFile(bytes, type, NLS::Core::ArtifactSchemaVersion(type));
}
} // namespace

TEST(AssetCompilerTests, ArtifactDatabaseCommitObserversOnlyAdvanceForSuccessfulWrites)
{
    const auto root = MakeTemporaryDirectory("artifact-commit-observer");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup {root};
    const auto path = root / "Library" / "ArtifactDB";
    const auto observer = NLS::Core::ObserveArtifactDatabaseCommits(path);
    const auto same = NLS::Core::ObserveArtifactDatabaseCommits(path / ".." / "ArtifactDB");
    const auto other = NLS::Core::ObserveArtifactDatabaseCommits(root / "OtherDB");
    ASSERT_EQ(observer.get(), same.get());
    ImportedAssetDB database;
    ASSERT_TRUE(database.Save(path)) << database.GetLastError();
    EXPECT_EQ(observer->load(), 1u);
    EXPECT_EQ(other->load(), 0u);

#if defined(NLS_ENABLE_TEST_HOOKS)
    NLS::Core::SetArtifactDatabaseFailNextSaveForTesting(true);
    EXPECT_FALSE(database.Save(path));
    EXPECT_EQ(observer->load(), 1u);
#endif
    NLS::Core::ArtifactManifest manifest;
    manifest.sourceAssetId = AssetId::New();
    manifest.targetPlatform = "editor";
    manifest.importerId = "test";
    std::string error;
    ASSERT_TRUE(NLS::Core::WriteArtifactDatabaseManifest(path, manifest, "Assets/test",
        ArtifactRecordStatus::UpToDate, nullptr, &error)) << error;
    EXPECT_EQ(observer->load(), 2u);
    EXPECT_EQ(other->load(), 0u);
    auto mismatched = manifest;
    ++mismatched.importerVersion;
    EXPECT_FALSE(NLS::Core::WriteArtifactDatabaseManifest(path, manifest, "Assets/test",
        ArtifactRecordStatus::UpToDate, &mismatched, &error));
    EXPECT_EQ(observer->load(), 2u);

    auto updated = manifest;
    ++updated.importerVersion;
    EXPECT_FALSE(NLS::Core::WriteArtifactDatabaseManifest(path, updated, "Assets/test",
        ArtifactRecordStatus::UpToDate, &manifest, &error, [](std::string& reason)
        {
            reason = "Input changed at incremental commit";
            return false;
        }));
    EXPECT_EQ(error, "Input changed at incremental commit");
    EXPECT_EQ(observer->load(), 2u);
    const auto retained = NLS::Core::ReadArtifactDatabaseManifest(path, manifest.sourceAssetId, "editor");
    ASSERT_TRUE(retained);
    EXPECT_EQ(retained->importerVersion, manifest.importerVersion);
    ASSERT_TRUE(NLS::Core::WriteArtifactDatabaseManifest(path, updated, "Assets/test",
        ArtifactRecordStatus::UpToDate, &manifest, &error, [](std::string&) { return true; })) << error;
    EXPECT_EQ(observer->load(), 3u);
}

TEST(AssetCompilerTests, ConditionalArtifactDatabaseCommitPreservesConcurrentWrites)
{
    const auto concurrentId = AssetId(NLS::Guid::NewDeterministic("artifact-database-external-writer"));
    if (const auto* childPath = std::getenv(kArtifactDatabaseChildPath); childPath && *childPath)
    {
        ImportedAssetDB external;
        ASSERT_TRUE(external.Load(childPath)) << external.GetLastError();
        NLS::Core::ArtifactManifest manifest;
        manifest.sourceAssetId = concurrentId;
        manifest.targetPlatform = "editor";
        external.UpsertManifest(manifest, "Assets/Concurrent.asset", ArtifactRecordStatus::UpToDate);
        ASSERT_TRUE(external.SaveIfUnchanged(childPath)) << external.GetLastError();
        return;
    }
    const auto root = MakeTemporaryDirectory("database-conditional-commit");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};
    const auto path = root / "ArtifactDB";
    ImportedAssetDB initial;
    ASSERT_TRUE(initial.SaveIfUnchanged(path)) << initial.GetLastError();
    ImportedAssetDB stale;
    ASSERT_TRUE(stale.Load(path));
    EXPECT_TRUE(stale.IsSnapshotCurrent(path));
    const auto observer = NLS::Core::ObserveArtifactDatabaseCommits(path);
    const auto localRevision = observer->load();
    const auto external = RunArtifactDatabaseChild(path);
    ASSERT_TRUE(external.Succeeded()) << external.output << external.error;
    EXPECT_EQ(observer->load(), localRevision);
    EXPECT_FALSE(stale.IsSnapshotCurrent(path));
    NLS::Core::ArtifactManifest pending;
    pending.sourceAssetId = AssetId::New();
    pending.targetPlatform = "editor";
    stale.UpsertManifest(pending, "Assets/Pending.asset", ArtifactRecordStatus::UpToDate);
    EXPECT_FALSE(stale.SaveIfUnchanged(path));
    EXPECT_EQ(stale.GetLastSaveStatus(), NLS::Core::ArtifactDatabaseSaveStatus::Conflict);
    ImportedAssetDB current;
    ASSERT_TRUE(current.Load(path));
    EXPECT_TRUE(current.BuildManifestForSource(concurrentId, "editor"));
    EXPECT_FALSE(current.BuildManifestForSource(pending.sourceAssetId, "editor"));

    current.UpsertManifest(pending, "Assets/Pending.asset", ArtifactRecordStatus::UpToDate);
    EXPECT_FALSE(current.SaveIfUnchanged(path, [](std::string& error)
    {
        error = "Input changed";
        return false;
    }));
    EXPECT_EQ(current.GetLastSaveStatus(), NLS::Core::ArtifactDatabaseSaveStatus::ValidationFailed);
    EXPECT_EQ(current.GetLastError(), "Input changed");
    ImportedAssetDB retained;
    ASSERT_TRUE(retained.Load(path));
    EXPECT_FALSE(retained.BuildManifestForSource(pending.sourceAssetId, "editor"));
    ASSERT_TRUE(current.SaveIfUnchanged(path)) << current.GetLastError();
    ASSERT_TRUE(retained.Load(path));
    EXPECT_TRUE(retained.BuildManifestForSource(pending.sourceAssetId, "editor"));

    // A recreated database can have the same LMDB transaction number. Its
    // persistent identity must still prevent a snapshot of the old DB writing it.
    ImportedAssetDB originalSnapshot;
    ASSERT_TRUE(originalSnapshot.Load(path));
    const auto replacementPath = root / "ReplacementDB";
    ImportedAssetDB replacement;
    for (int index = 0; index < 3; ++index)
        ASSERT_TRUE(replacement.Save(replacementPath)) << replacement.GetLastError();
    std::filesystem::rename(path, root / "RetiredDB");
    std::filesystem::rename(replacementPath, path);
    EXPECT_FALSE(originalSnapshot.SaveIfUnchanged(path));
    EXPECT_EQ(originalSnapshot.GetLastSaveStatus(), NLS::Core::ArtifactDatabaseSaveStatus::Conflict);
    EXPECT_NE(originalSnapshot.GetLastError().find("identity"), std::string::npos);
}

TEST(AssetCompilerTests, CookBatchRejectsExternalArtifactDatabaseCommit)
{
    const auto fixture = MakeCookFixture("cook-external-commit");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{fixture.root};
    const auto source = fixture.assets / "Surface.physmat";
    WriteFile(source, R"({"version":1,"friction2D":0.2})");
    const auto meta = AssetMeta::CreateForAsset(source);
    ASSERT_TRUE(meta.Save(NLS::Core::GetAssetMetaPath(source)));
    auto options = MakeOptions(fixture);
    ASSERT_TRUE(AssetCompiler::CookAssets(options, {source}).Succeeded());
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto previous = database.BuildManifestForSource(meta.id, options.target.artifactPlatform);
    ASSERT_TRUE(previous && previous->FindPrimaryArtifact());
    WriteFile(source, R"({"version":1,"friction2D":0.4})");
    bool childSucceeded = false;
    options.assetProgress = [&](const std::filesystem::path&, NLS::Cook::CookAssetStage stage)
    {
        if (childSucceeded || stage != NLS::Cook::CookAssetStage::AfterArtifactWrite)
            return;
        const auto child = RunArtifactDatabaseChild(options.artifactDatabasePath);
        EXPECT_TRUE(child.Succeeded()) << child.output << child.error;
        childSucceeded = child.Succeeded();
    };
    const auto stale = AssetCompiler::CookAssets(options, {source});
    EXPECT_TRUE(childSucceeded);
    EXPECT_FALSE(stale.Succeeded());
    EXPECT_NE(stale.FormatSummary().find("cook-database-conflict"), std::string::npos);
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto retained = database.BuildManifestForSource(meta.id, options.target.artifactPlatform);
    ASSERT_TRUE(retained && retained->FindPrimaryArtifact());
    EXPECT_EQ(retained->FindPrimaryArtifact()->contentHash, previous->FindPrimaryArtifact()->contentHash);
    const auto externalId = AssetId(NLS::Guid::NewDeterministic("artifact-database-external-writer"));
    EXPECT_TRUE(database.BuildManifestForSource(externalId, "editor"));
    options.assetProgress = {};
    ASSERT_TRUE(AssetCompiler::CookAssets(options, {source}).Succeeded());
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    EXPECT_TRUE(database.BuildManifestForSource(externalId, "editor"));
    EXPECT_NE(database.BuildManifestForSource(meta.id, options.target.artifactPlatform)
        ->FindPrimaryArtifact()->contentHash, previous->FindPrimaryArtifact()->contentHash);

    childSucceeded = false;
    options.progress = [&](const std::string&, size_t, size_t)
    {
        if (childSucceeded) return;
        const auto child = RunArtifactDatabaseChild(options.artifactDatabasePath);
        EXPECT_TRUE(child.Succeeded()) << child.output << child.error;
        childSucceeded = child.Succeeded();
    };
    const auto staleCache = AssetCompiler::CookAssets(options, {source});
    EXPECT_TRUE(childSucceeded);
    EXPECT_EQ(staleCache.skipped, 1u);
    EXPECT_FALSE(staleCache.Succeeded());
    EXPECT_NE(staleCache.FormatSummary().find("cook-database-conflict"), std::string::npos);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(AssetCompilerTests, CookBatchRejectsInputsChangedAtDatabaseCommit)
{
    struct ResetHook { ~ResetHook() { NLS::Core::SetArtifactDatabaseBeforeCommitForTesting({}); } } resetHook;
    const auto fixture = MakeCookFixture("commit-source-change");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{fixture.root};
    const auto first = fixture.assets / "First.physmat";
    const auto second = fixture.assets / "Second.physmat";
    WriteFile(first, R"({"version":1,"friction2D":0.1})");
    WriteFile(second, R"({"version":1,"friction2D":0.2})");
    const auto firstMeta = AssetMeta::CreateForAsset(first);
    const auto secondMeta = AssetMeta::CreateForAsset(second);
    ASSERT_TRUE(firstMeta.Save(NLS::Core::GetAssetMetaPath(first)));
    ASSERT_TRUE(secondMeta.Save(NLS::Core::GetAssetMetaPath(second)));
    auto options = MakeOptions(fixture);
    NLS::Core::SetArtifactDatabaseBeforeCommitForTesting([&]
    {
        WriteFile(second, R"({"version":1,"friction2D":0.25})");
    });
    EXPECT_FALSE(AssetCompiler::CookAssets(options, {first, second}).Succeeded());
    ImportedAssetDB empty;
    ASSERT_TRUE(empty.Load(options.artifactDatabasePath)) << empty.GetLastError();
    EXPECT_TRUE(empty.IsSnapshotCurrent(options.artifactDatabasePath));
    EXPECT_FALSE(empty.BuildManifestForSource(firstMeta.id, options.target.artifactPlatform));
    ASSERT_TRUE(AssetCompiler::CookAssets(options, {first, second}).Succeeded());
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto oldFirst = database.BuildManifestForSource(firstMeta.id, options.target.artifactPlatform);
    const auto oldSecond = database.BuildManifestForSource(secondMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(oldFirst && oldFirst->FindPrimaryArtifact());
    ASSERT_TRUE(oldSecond && oldSecond->FindPrimaryArtifact());

    WriteFile(first, R"({"version":1,"friction2D":0.3})");
    WriteFile(second, R"({"version":1,"friction2D":0.4})");
    NLS::Core::SetArtifactDatabaseBeforeCommitForTesting([&]
    {
        WriteFile(second, R"({"version":1,"friction2D":0.5})");
    });
    const auto stale = AssetCompiler::CookAssets(options, {first, second});
    EXPECT_FALSE(stale.Succeeded());
    EXPECT_NE(stale.FormatSummary().find("cook-stale-result"), std::string::npos);
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto retainedFirst = database.BuildManifestForSource(firstMeta.id, options.target.artifactPlatform);
    const auto retainedSecond = database.BuildManifestForSource(secondMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(retainedFirst && retainedFirst->FindPrimaryArtifact());
    ASSERT_TRUE(retainedSecond && retainedSecond->FindPrimaryArtifact());
    EXPECT_EQ(retainedFirst->FindPrimaryArtifact()->contentHash, oldFirst->FindPrimaryArtifact()->contentHash);
    EXPECT_EQ(retainedSecond->FindPrimaryArtifact()->contentHash, oldSecond->FindPrimaryArtifact()->contentHash);
    ASSERT_TRUE(AssetCompiler::CookAssets(options, {first, second}).Succeeded());
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    EXPECT_NE(database.BuildManifestForSource(secondMeta.id, options.target.artifactPlatform)
        ->FindPrimaryArtifact()->contentHash, oldSecond->FindPrimaryArtifact()->contentHash);

    const auto committedFirst = database.BuildManifestForSource(firstMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(committedFirst && committedFirst->FindPrimaryArtifact());
    WriteFile(first, R"({"version":1,"friction2D":0.7})");
    std::atomic_bool cancelled = false;
    options.cancel = &cancelled;
    NLS::Core::SetArtifactDatabaseBeforeCommitForTesting([&] { cancelled.store(true); });
    const auto stopped = AssetCompiler::CookAssets(options, {first});
    EXPECT_FALSE(stopped.Succeeded());
    EXPECT_NE(stopped.FormatSummary().find("cook-cancelled"), std::string::npos);
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    EXPECT_EQ(database.BuildManifestForSource(firstMeta.id, options.target.artifactPlatform)
        ->FindPrimaryArtifact()->contentHash, committedFirst->FindPrimaryArtifact()->contentHash);
}

TEST(AssetCompilerTests, PublicationRejectsMetadataChangedBeforeTheCompilerHashedIt)
{
    const auto fixture = MakeCookFixture("metadata-snapshot-race");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{fixture.root};
    const auto source = fixture.assets / "Surface.physmat";
    WriteFile(source, R"({"version":1,"friction2D":0.2})");
    const auto oldMeta = AssetMeta::CreateForAsset(source);
    ASSERT_TRUE(oldMeta.Save(NLS::Core::GetAssetMetaPath(source)));
    auto options = MakeOptions(fixture);
    ASSERT_TRUE(AssetCompiler::CookAssets(options, {source}).Succeeded());
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto previous = database.BuildManifestForSource(oldMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(previous && previous->FindPrimaryArtifact());

    WriteFile(source, R"({"version":1,"friction2D":0.4})");
    auto newMeta = oldMeta;
    newMeta.settings["physics.revision"] = "changed-before-hash";
    ASSERT_TRUE(newMeta.Save(NLS::Core::GetAssetMetaPath(source)));
    options.force = true;
    const auto compiled = AssetCompiler::CookAsset(options, source, oldMeta, database);
    ASSERT_TRUE(compiled.Succeeded()) << compiled.FormatSummary();
    ASSERT_EQ(compiled.assets.size(), 1u);
    EXPECT_FALSE(database.SaveIfUnchanged(options.artifactDatabasePath, [&](std::string& error)
    {
        return AssetCompiler::ValidatePublicationInputs(options, source, compiled.assets.front(), database, error);
    }));
    EXPECT_EQ(database.GetLastSaveStatus(), NLS::Core::ArtifactDatabaseSaveStatus::ValidationFailed);
    ImportedAssetDB retained;
    ASSERT_TRUE(retained.Load(options.artifactDatabasePath));
    EXPECT_EQ(retained.BuildManifestForSource(oldMeta.id, options.target.artifactPlatform)
        ->FindPrimaryArtifact()->contentHash, previous->FindPrimaryArtifact()->contentHash);
}
#endif

TEST(AssetCompilerTests, SharedCompilerReportsAssetStagesAndHonorsCancellation)
{
    const auto fixture = MakeCookFixture("compiler-cancellation");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup {fixture.root};
    const auto path = fixture.assets / "Surface.physmat";
    WriteFile(path, R"({"version":1,"friction2D":0.2})");
    const auto meta = AssetMeta::CreateForAsset(path);
    ASSERT_TRUE(meta.Save(NLS::Core::GetAssetMetaPath(path)));
    auto options = MakeOptions(fixture);
    const auto initial = AssetCompiler::CookAssets(options, {path});
    ASSERT_TRUE(initial.Succeeded()) << initial.FormatSummary();
    const auto cached = AssetCompiler::CookAssets(options, {path});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 1u);
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto previous = database.BuildManifestForSource(meta.id, options.target.artifactPlatform);
    ASSERT_TRUE(previous && previous->FindPrimaryArtifact());
    const auto previousHash = previous->FindPrimaryArtifact()->contentHash;

    WriteFile(path, R"({"version":1,"friction2D":0.4})");
    std::atomic_bool cancelled = false;
    std::vector<NLS::Cook::CookAssetStage> stages;
    options.force = true;
    options.cancel = &cancelled;
    options.assetProgress = [&](const std::filesystem::path& reported, NLS::Cook::CookAssetStage stage)
    {
        EXPECT_EQ(reported.lexically_normal(), path.lexically_normal());
        stages.push_back(stage);
        if (stage == NLS::Cook::CookAssetStage::BeforeArtifactWrite)
            cancelled.store(true);
    };
    const auto stopped = AssetCompiler::CookAsset(options, path, meta, database);
    EXPECT_FALSE(stopped.Succeeded());
    EXPECT_EQ(stages, (std::vector {NLS::Cook::CookAssetStage::InputsCaptured,
        NLS::Cook::CookAssetStage::BeforeArtifactWrite}));
    const auto retained = database.BuildManifestForSource(meta.id, options.target.artifactPlatform);
    ASSERT_TRUE(retained && retained->FindPrimaryArtifact());
    EXPECT_EQ(retained->FindPrimaryArtifact()->contentHash, previousHash);
}

TEST(AssetCompilerTests, ReflectedWideIntegersRoundTripExactlyAndRejectOverflow)
{
    using namespace NLS;
    const std::array values {
        std::pair{(std::numeric_limits<int64_t>::min)(), uint64_t{0}},
        std::pair{(std::numeric_limits<int64_t>::max)(), (std::numeric_limits<uint64_t>::max)()},
        std::pair{int64_t{9007199254740993LL}, uint64_t{9007199254740993ULL}}};
    for (const auto& [signedValue, unsignedValue] : values)
    {
        Tests::WideIntegerValues source;
        source.signedValue = signedValue;
        source.unsignedValue = unsignedValue;
        const auto fields = Core::AssetDefinitionSerializer::SerializeFields(
            meta::Variant(source, meta::variant_policy::NoCopy {}));
        EXPECT_EQ(fields.at("signedValue").get<int64_t>(), signedValue);
        EXPECT_EQ(fields.at("unsignedValue").get<uint64_t>(), unsignedValue);

        Tests::WideIntegerValues restored;
        meta::Variant target(restored, meta::variant_policy::NoCopy {});
        ASSERT_NO_THROW(Core::AssetDefinitionSerializer::DeserializeFields(target, fields));
        EXPECT_EQ(restored.signedValue, signedValue);
        EXPECT_EQ(restored.unsignedValue, unsignedValue);
    }

    Tests::WideIntegerValues targetValue;
    meta::Variant target(targetValue, meta::variant_policy::NoCopy {});
    EXPECT_THROW(Core::AssetDefinitionSerializer::DeserializeFields(target,
        {{"signedValue", (std::numeric_limits<uint64_t>::max)()}}), std::invalid_argument);
    EXPECT_THROW(Core::AssetDefinitionSerializer::DeserializeFields(target,
        {{"unsignedValue", -1}}), std::invalid_argument);
    EXPECT_THROW(Core::AssetDefinitionSerializer::DeserializeFields(target,
        {{"signedValue", 9007199254740994.0}}), std::invalid_argument);
    ASSERT_NO_THROW(Core::AssetDefinitionSerializer::DeserializeFields(target,
        {{"signedValue", 42.0}, {"unsignedValue", 7.0}}));
    EXPECT_EQ(targetValue.signedValue, 42);
    EXPECT_EQ(targetValue.unsignedValue, 7u);
}

TEST(AssetCompilerTests, ReflectedSmallIntegersAndEnumBitsRoundTrip)
{
    using namespace NLS;
    Tests::ReflectedInputValues source;
    source.small = 255u;
    source.control = 65535u;
    source.word = (std::numeric_limits<uint32_t>::max)();
    source.offset = -32768;
    source.identity = Guid::New();
    source.mode = Tests::ReflectedInputMode::Second;
    source.flags = static_cast<Tests::ReflectedInputFlags>(3u);
    source.signedFlags = Tests::ReflectedSignedInputFlags::Negative;
    const auto fields = Core::AssetDefinitionSerializer::SerializeFields(meta::Variant(source));
    EXPECT_TRUE(fields.at("small").is_number_unsigned());
    EXPECT_TRUE(fields.at("control").is_number_unsigned());
    EXPECT_TRUE(fields.at("word").is_number_unsigned());
    EXPECT_EQ(fields.at("word").get<uint32_t>(), source.word);
    EXPECT_EQ(fields.at("flags"), 3u);
    EXPECT_EQ(fields.at("signedFlags"), -7);

    Tests::ReflectedInputValues restored;
    meta::Variant target(restored, meta::variant_policy::NoCopy {});
    ASSERT_NO_THROW(Core::AssetDefinitionSerializer::DeserializeFields(target, fields));
    EXPECT_EQ(restored.small, source.small);
    EXPECT_EQ(restored.control, source.control);
    EXPECT_EQ(restored.word, source.word);
    EXPECT_EQ(restored.offset, source.offset);
    EXPECT_EQ(restored.identity, source.identity);
    EXPECT_EQ(restored.mode, source.mode);
    EXPECT_EQ(restored.flags, source.flags);
    EXPECT_EQ(restored.signedFlags, source.signedFlags);

    source.signedFlags = static_cast<Tests::ReflectedSignedInputFlags>((std::numeric_limits<int64_t>::min)());
    const auto minimum = Core::AssetDefinitionSerializer::SerializeFields(meta::Variant(source));
    EXPECT_EQ(minimum.at("signedFlags").get<int64_t>(), (std::numeric_limits<int64_t>::min)());
    ASSERT_NO_THROW(Core::AssetDefinitionSerializer::DeserializeFields(target, minimum));
    EXPECT_EQ(restored.signedFlags, source.signedFlags);

    auto legacy = fields;
    legacy["mode"] = 2;
    ASSERT_NO_THROW(Core::AssetDefinitionSerializer::DeserializeFields(target, legacy));
    EXPECT_EQ(restored.mode, source.mode);
    EXPECT_THROW(Core::AssetDefinitionSerializer::DeserializeFields(target, {{"control", 65536}}), std::exception);
    EXPECT_THROW(Core::AssetDefinitionSerializer::DeserializeFields(target, {{"offset", -32769}}), std::exception);
    EXPECT_THROW(Core::AssetDefinitionSerializer::DeserializeFields(target, {{"identity", "invalid"}}), std::exception);
}

TEST(AssetCompilerTests, ReflectedInputAssetsMigrateCookAndDecodeTypedValues)
{
    using namespace NLS;
    const auto fixture = MakeCookFixture("input-reflection");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{fixture.root};

    Input::InputDefinition actions;
    actions.id = Guid::New();
    Input::ActionDefinition action;
    action.id = Guid::New();
    action.name = "Move";
    action.type = Input::ValueType::Vector2;
    action.processors.push_back({Input::ProcessorKind::Scale, {2, 3, 1}, 0.1f, 0.9f});
    actions.actions.push_back(action);
    Input::ContextDefinition context;
    context.id = Guid::New();
    context.name = "Gameplay";
    context.priority = 17;
    Input::BindingDefinition binding;
    binding.id = Guid::New();
    binding.action = action.id;
    binding.composite = Input::Composite::Vector2;
    binding.chord.modifiers = Input::Modifier::Shift | Input::Modifier::Control;
    binding.chord.matchModifiers = true;
    binding.parts.push_back({{Input::DeviceKind::Keyboard, Input::ControlKind::Button, 257, {1234}}, {0, 1}});
    context.bindings.push_back(binding);
    actions.contexts.push_back(context);
    actions.defaultContext = context.id;

    Input::InputProfile profile;
    profile.pointerSensitivity = 1.5f;
    profile.gamepadSensitivity = 0.75f;
    Input::BindingOverride bindingOverride;
    bindingOverride.binding = binding.id;
    bindingOverride.state = Input::OverrideState::Override;
    bindingOverride.parts = binding.parts;
    bindingOverride.chord = binding.chord;
    profile.overrides.push_back(bindingOverride);

    const auto actionsSource = Core::SerializeInputDefinition(actions);
    const auto profileSource = Core::SerializeInputProfile(profile);
    EXPECT_EQ(actionsSource.find("serializedPayload"), std::string::npos);
    EXPECT_EQ(profileSource.find("serializedPayload"), std::string::npos);
    EXPECT_EQ(profileSource.find("sessionDevice"), std::string::npos);
    Input::InputDefinition restoredActions;
    Input::InputProfile restoredProfile;
    std::vector<std::string> diagnostics;
    ASSERT_TRUE(Core::ParseInputDefinition(actionsSource, restoredActions, diagnostics));
    ASSERT_TRUE(Core::ParseInputProfile(profileSource, restoredProfile, diagnostics))
        << testing::PrintToString(diagnostics);
    ASSERT_EQ(restoredActions.contexts.size(), 1u);
    ASSERT_EQ(restoredActions.contexts[0].bindings.size(), 1u);
    const auto& restoredBinding = restoredActions.contexts[0].bindings[0];
    ASSERT_EQ(restoredBinding.parts.size(), 1u);
    EXPECT_EQ(restoredActions.id, actions.id);
    EXPECT_EQ(restoredBinding.id, binding.id);
    EXPECT_EQ(restoredBinding.action, action.id);
    EXPECT_EQ(restoredBinding.parts[0].path.control, 257u);
    EXPECT_FALSE(restoredBinding.parts[0].path.deviceId);
    EXPECT_EQ(restoredBinding.chord.modifiers, binding.chord.modifiers);
    EXPECT_FLOAT_EQ(restoredActions.actions[0].processors[0].scale.y, 3.0f);
    ASSERT_EQ(restoredProfile.overrides.size(), 1u);
    ASSERT_TRUE(restoredProfile.overrides[0].chord);
    EXPECT_EQ(restoredProfile.overrides[0].chord->modifiers, binding.chord.modifiers);

    const auto actionsPath = fixture.assets / "Gameplay.inputactions";
    const auto profilePath = fixture.assets / "Gameplay.inputprofile";
    WriteFile(actionsPath, actionsSource);
    WriteFile(profilePath, profileSource);
    const auto actionsMeta = AssetMeta::CreateForAsset(actionsPath);
    const auto profileMeta = AssetMeta::CreateForAsset(profilePath);
    ASSERT_TRUE(actionsMeta.Save(Core::GetAssetMetaPath(actionsPath)));
    ASSERT_TRUE(profileMeta.Save(Core::GetAssetMetaPath(profilePath)));
    const auto* descriptor = Core::FindAssetTypeDescriptor(actionsMeta.assetTypeId.View());
    ASSERT_TRUE(descriptor && descriptor->definition);
    EXPECT_EQ(descriptor->definition->definitionTypeKey, Core::InputActionsDefinition::StaticMetaTypeKey());
    EXPECT_EQ(descriptor->definition->schemaVersion, 2u);
    EXPECT_TRUE(NLS_TYPEOF(Input::ActionDefinition).GetField("id").IsValid());
    EXPECT_TRUE(NLS_TYPEOF(Input::ControlPath).GetField("control").IsValid());

    const auto options = MakeOptions(fixture);
    ImportedAssetDB editorIndex;
    const auto imported = AssetCompiler::CookAsset(options, actionsPath, actionsMeta, editorIndex);
    ASSERT_TRUE(imported.Succeeded()) << imported.FormatSummary();
    const auto editorManifest = editorIndex.BuildManifestForSource(actionsMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(editorManifest && editorManifest->FindPrimaryArtifact());
    const auto cooked = AssetCompiler::CookAssets(options, {actionsPath, profilePath});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto manifest = database.BuildManifestForSource(actionsMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest && manifest->FindPrimaryArtifact());
    EXPECT_EQ(manifest->FindPrimaryArtifact()->contentHash, editorManifest->FindPrimaryArtifact()->contentHash);
    const auto actionsArtifact = ReadCookedFixtureArtifact(fixture, options, actionsMeta.id, ArtifactType::InputActions);
    const auto profileArtifact = ReadCookedFixtureArtifact(fixture, options, profileMeta.id, ArtifactType::InputProfile);
    ASSERT_TRUE(actionsArtifact && profileArtifact);
    ASSERT_FALSE(actionsArtifact->metadata.types.empty());
    const auto& fields = actionsArtifact->metadata.types.front().fields;
    EXPECT_TRUE(std::any_of(fields.begin(), fields.end(), [](const auto& field)
                            { return field.name == "actions"; }));
    EXPECT_FALSE(std::any_of(fields.begin(), fields.end(), [](const auto& field)
                             { return field.name == "serializedPayload"; }));

    const auto legacy = nlohmann::json{{"format", "Nullus.AssetDefinition"},
        {"assetTypeId", "input-actions"}, {"assetId", actionsMeta.id.ToString()},
        {"schemaId", "input-actions"}, {"schemaVersion", 1},
        {"value", {{"version", 1}, {"serializedPayload", actionsSource}}}};
    WriteFile(actionsPath, legacy.dump());
    const auto migrated = AssetCompiler::CookAssets(options, {actionsPath});
    ASSERT_TRUE(migrated.Succeeded()) << migrated.FormatSummary();
    const auto migratedArtifact = ReadCookedFixtureArtifact(fixture, options, actionsMeta.id, ArtifactType::InputActions);
    ASSERT_TRUE(migratedArtifact);
    EXPECT_EQ(migratedArtifact->payload, actionsArtifact->payload);
    const auto cached = AssetCompiler::CookAssets(options, {actionsPath, profilePath});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 2u);

    auto malformed = nlohmann::json::parse(actionsSource);
    malformed["actions"][0]["type"] = 256;
    const auto previousId = restoredActions.id;
    EXPECT_FALSE(Core::ParseInputDefinition(malformed.dump(), restoredActions, diagnostics));
    EXPECT_EQ(restoredActions.id, previousId);
    malformed = nlohmann::json::parse(profileSource);
    malformed["overrides"][0]["chord"]["modifiers"] = 32;
    const auto previousBinding = restoredProfile.overrides[0].binding;
    EXPECT_FALSE(Core::ParseInputProfile(malformed.dump(), restoredProfile, diagnostics));
    EXPECT_EQ(restoredProfile.overrides[0].binding, previousBinding);

    auto wrongIdentity = legacy;
    wrongIdentity["assetId"] = Core::AssetId::New().ToString();
    Core::ArtifactPayload rejected;
    rejected.payload = {7u};
    std::string error;
    EXPECT_FALSE(Core::CompileInputActionsAsset(wrongIdentity.dump(), actionsMeta.id, descriptor->Id(),
        descriptor->definition->schemaId, descriptor->definition->schemaVersion, rejected, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(rejected.payload, (std::vector<uint8_t>{7u}));

    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto publishedActions = database.BuildManifestForSource(actionsMeta.id, options.target.artifactPlatform);
    const auto publishedProfile = database.BuildManifestForSource(profileMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(publishedActions && publishedProfile);
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(*publishedActions);
    builder.AddArtifactManifest(*publishedProfile);
    const auto runtimeManifest = builder.Build({{actionsMeta.id, "input-actions:main"},
        {profileMeta.id, "input-profile:main"}}, options.target.artifactPlatform);
    ASSERT_FALSE(runtimeManifest.diagnostics.HasErrors());
    std::filesystem::rename(fixture.assets, fixture.root / "source-assets-hidden");
    Engine::RuntimeAssetDatabase runtime(runtimeManifest.manifest);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService service(runtime, fixture.root, &lifetime);
    Engine::AssetLoadError loadError;
    auto loadedActions = service.Load<Core::InputActionsDefinition>(
        {actionsMeta.id, "input-actions:main"}, {}, loadError);
    auto sameActions = service.Load<Core::InputActionsDefinition>(
        {actionsMeta.id, "input-actions:main"}, {}, loadError);
    auto loadedProfile = service.Load<Core::InputProfileDefinition>(
        {profileMeta.id, "input-profile:main"}, {}, loadError);
    ASSERT_TRUE(loadedActions) << loadError.message;
    ASSERT_TRUE(sameActions) << loadError.message;
    ASSERT_TRUE(loadedProfile) << loadError.message;
    EXPECT_EQ(loadedActions.Get(), sameActions.Get());
    ASSERT_TRUE(loadedActions->compiledInput);
    EXPECT_EQ(loadedActions->data.id, actions.id);
    EXPECT_EQ(loadedProfile->data.overrides[0].binding, binding.id);
    EXPECT_FALSE(service.Load<Core::InputProfileDefinition>(
        {actionsMeta.id, "input-actions:main"}, {}, loadError));

    auto* previousService = Core::ServiceLocator::Contains<Engine::AssetLoadService>()
        ? &Core::ServiceLocator::Get<Engine::AssetLoadService>() : nullptr;
    struct RestoreService
    {
        Engine::AssetLoadService* previous;
        ~RestoreService()
        {
            if (previous) Core::ServiceLocator::Provide(*previous);
            else Core::ServiceLocator::Remove<Engine::AssetLoadService>();
        }
    } restore{previousService};
    Core::ServiceLocator::Provide(service);
    const auto actionsReference = Engine::ObjectIdentifier::Asset(Engine::AssetId(actionsMeta.id.GetGuid()),
        Engine::MakeLocalIdentifierInFile(actionsMeta.id.GetGuid(), "input-actions:main"));
    const auto profileReference = Engine::ObjectIdentifier::Asset(Engine::AssetId(profileMeta.id.GetGuid()),
        Engine::MakeLocalIdentifierInFile(profileMeta.id.GetGuid(), "input-profile:main"));
    auto actionsResource = Engine::LoadInputActionsAsset(actionsReference, error);
    auto sameResource = Engine::LoadInputActionsAsset(actionsReference, error);
    auto profileResource = Engine::LoadInputProfileAsset(profileReference, error);
    ASSERT_TRUE(actionsResource) << error;
    ASSERT_TRUE(sameResource) << error;
    ASSERT_TRUE(profileResource) << error;
    EXPECT_EQ(actionsResource, sameResource);
    EXPECT_EQ(Engine::ObjectRef<Engine::InputActionsAsset>(actionsResource.get()).Get(), actionsResource.get());
    EXPECT_EQ(actionsResource->GetDefinition(), loadedActions->compiledInput);
    EXPECT_EQ(profileResource->GetDefinition()->overrides[0].binding, binding.id);
    auto metaReference = actionsReference;
    metaReference.fileType = Engine::FileType::MetaAssetType;
    auto metaResource = Engine::LoadInputActionsAsset(metaReference, error);
    ASSERT_TRUE(metaResource) << error;
    EXPECT_NE(metaResource, actionsResource);
    EXPECT_EQ(metaResource->GetDefinition(), actionsResource->GetDefinition());

    const auto oldPin = loadedActions.Pin();
    const auto oldDefinition = actionsResource->GetDefinition();
    const auto instanceId = actionsResource->GetInstanceID();
    std::filesystem::rename(fixture.root / "source-assets-hidden", fixture.assets);
    actions.actions[0].name = "MoveUpdated";
    WriteFile(actionsPath, Core::SerializeInputDefinition(actions));
    const auto recooked = AssetCompiler::CookAssets(options, {actionsPath});
    ASSERT_TRUE(recooked.Succeeded()) << recooked.FormatSummary();
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto updatedActions = database.BuildManifestForSource(actionsMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(updatedActions);
    Engine::RuntimeManifestBuilder updatedBuilder;
    updatedBuilder.AddArtifactManifest(*updatedActions);
    updatedBuilder.AddArtifactManifest(*publishedProfile);
    auto updated = updatedBuilder.Build({{actionsMeta.id, "input-actions:main"},
        {profileMeta.id, "input-profile:main"}}, options.target.artifactPlatform);
    ASSERT_FALSE(updated.diagnostics.HasErrors());
    std::filesystem::rename(fixture.assets, fixture.root / "source-assets-hidden");
    service.SetManifestSnapshot(std::make_shared<Engine::RuntimeAssetDatabase>(updated.manifest));
    auto refreshed = Engine::LoadInputActionsAsset(actionsReference, error);
    ASSERT_TRUE(refreshed) << error;
    EXPECT_EQ(refreshed, actionsResource);
    EXPECT_EQ(refreshed->GetInstanceID(), instanceId);
    EXPECT_EQ(refreshed->GetDefinition()->GetDefinition().actions[0].name, "MoveUpdated");
    EXPECT_EQ(oldDefinition->GetDefinition().actions[0].name, "Move");
    ASSERT_TRUE(oldPin);
    EXPECT_EQ(oldPin->data.actions[0].name, "Move");

    const auto validManifest = updated.manifest;
    for (auto& entry : updated.manifest.entries)
        if (entry.assetId == actionsMeta.id) entry.contentHash = "sha256:invalid";
    service.SetManifestSnapshot(std::make_shared<Engine::RuntimeAssetDatabase>(updated.manifest));
    EXPECT_FALSE(Engine::LoadInputActionsAsset(actionsReference, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(refreshed->GetDefinition()->GetDefinition().actions[0].name, "MoveUpdated");

    // A request that finishes decoding an older snapshot must not replace a
    // version already visible through a stable ObjectRef.
    service.SetManifestSnapshot(std::make_shared<Engine::RuntimeAssetDatabase>(validManifest));
    std::promise<void> decoding;
    std::promise<void> releaseDecoder;
    auto decodingStarted = decoding.get_future();
    auto release = releaseDecoder.get_future().share();
    ASSERT_TRUE(service.Register<Core::InputActionsDefinition>(ArtifactType::InputActions,
        "input-actions", Core::ResourceLifetimeResourceType::GenericAsset,
        [&](const Engine::LoadedArtifact&, Engine::AssetLoadError&)
        {
            decoding.set_value();
            release.wait();
            auto stale = std::make_shared<Core::InputActionsDefinition>();
            stale->compiledInput = oldDefinition;
            return stale;
        }, {}, &loadError)) << loadError.message;
    auto pending = std::async(std::launch::async, [&]
    {
        Engine::AssetLoadError failure;
        auto result = service.LoadReferencedObject<Engine::InputActionsAsset, Core::InputActionsDefinition>(
            actionsReference, failure);
        return std::pair{std::move(result), std::move(failure)};
    });
    if (decodingStarted.wait_for(std::chrono::seconds(10)) != std::future_status::ready)
    {
        releaseDecoder.set_value();
        const auto failure = pending.get();
        FAIL() << "The test loader did not start: " << failure.second.message;
    }
    service.SetManifestSnapshot(std::make_shared<Engine::RuntimeAssetDatabase>(validManifest));
    releaseDecoder.set_value();
    const auto staleResult = pending.get();
    EXPECT_FALSE(staleResult.first);
    EXPECT_EQ(staleResult.second.code, Engine::AssetLoadErrorCode::SnapshotChanged);
    EXPECT_EQ(refreshed->GetDefinition()->GetDefinition().actions[0].name, "MoveUpdated");
}

TEST(AssetCompilerTests, AnimationDefinitionsPreserveSpecialDataAndRejectInvalidUpdates)
{
    using namespace NLS;
    Animation::GraphAsset authoredGraph;
    authoredGraph.name = "Graph";
    authoredGraph.output = 42;
    Animation::Node node;
    node.id = 42;
    node.kind = Animation::NodeKind::OutputPose;
    node.inputs = {7, 9};
    node.position = {12.0f, 18.0f};
    authoredGraph.nodes.push_back(node);
    Animation::StateMachine machine;
    machine.id = 3;
    machine.initial = 8;
    authoredGraph.machines.push_back(machine);
    const auto graphText = AnimationCompiler::Serialize(authoredGraph);
    Animation::GraphAsset graph;
    std::string error;
    ASSERT_TRUE(AnimationCompiler::Deserialize(graphText, graph, error)) << error;
    ASSERT_EQ(graph.nodes.size(), 1u);
    EXPECT_EQ(graph.output, 42u);
    EXPECT_EQ(graph.nodes[0].id, 42u);
    EXPECT_EQ(graph.nodes[0].inputs, (std::vector<uint64_t>{7, 9}));
    EXPECT_FLOAT_EQ(graph.nodes[0].position[1], 18.0f);
    ASSERT_EQ(graph.machines.size(), 1u);
    EXPECT_EQ(graph.machines[0].initial, 8u);
    auto invalidGraph = nlohmann::json::parse(graphText);
    invalidGraph["version"] = 1.0;
    ASSERT_TRUE(AnimationCompiler::Deserialize(invalidGraph.dump(), graph, error)) << error;
    invalidGraph = nlohmann::json::parse(graphText);
    invalidGraph["nodes"][0]["position"] = "bad";
    EXPECT_FALSE(AnimationCompiler::Deserialize(invalidGraph.dump(), graph, error));
    EXPECT_EQ(graph.output, 42u);
    EXPECT_EQ(graph.nodes[0].inputs, (std::vector<uint64_t>{7, 9}));
    invalidGraph = nlohmann::json::parse(graphText);
    invalidGraph["version"] = 2;
    EXPECT_FALSE(AnimationCompiler::Deserialize(invalidGraph.dump(), graph, error));
    EXPECT_EQ(graph.machines[0].initial, 8u);

    Animation::BoneMaskAsset authoredMask;
    authoredMask.weights["hip"] = 0.75f;
    Animation::BoneMaskAsset mask;
    ASSERT_TRUE(AnimationCompiler::Deserialize(AnimationCompiler::Serialize(authoredMask), mask, error)) << error;
    EXPECT_FLOAT_EQ(mask.weights.at("hip"), 0.75f);

    Animation::ClipAsset authoredClip;
    Animation::Curve curve;
    curve.name = "turn";
    curve.channel.times = {0.0, 1.0};
    curve.channel.values = {{0, 0, 0, 0}, {1, 0, 0, 0}};
    authoredClip.curves.push_back(curve);
    Animation::Notify notify;
    notify.id = 23;
    notify.name = "step";
    authoredClip.notifies.push_back(notify);
    Animation::ClipAsset clip;
    ASSERT_TRUE(AnimationCompiler::Deserialize(AnimationCompiler::Serialize(authoredClip), clip, error)) << error;
    ASSERT_EQ(clip.curves.size(), 1u);
    ASSERT_EQ(clip.notifies.size(), 1u);
    EXPECT_EQ(clip.curves[0].channel.times.size(), 2u);
    EXPECT_EQ(clip.notifies[0].id, 23u);

    Animation::BlendSpaceAsset authoredBlend;
    authoredBlend.samples.push_back({"clip-guid", 1.0f, 2.0f});
    Animation::BlendSpaceAsset blend;
    ASSERT_TRUE(AnimationCompiler::Deserialize(AnimationCompiler::Serialize(authoredBlend), blend, error)) << error;
    ASSERT_EQ(blend.samples.size(), 1u);
    EXPECT_EQ(blend.samples[0].clip, "clip-guid");
}

TEST(AssetCompilerTests, PhysicsDefinitionsKeepStateOnFailureAndResetOmittedFields)
{
    using namespace NLS;
    Engine::PhysicsMaterialDefinition material;
    material.restitution = 0.9f;
    material.frictionCombine = "maximum";
    meta::Variant materialValue(material, meta::variant_policy::NoCopy {});
    ASSERT_NO_THROW(Core::AssetDefinitionSerializer::DeserializeValue(materialValue,
        nlohmann::json::parse(R"({"version":1,"staticFriction":0.2})")));
    EXPECT_FLOAT_EQ(material.staticFriction, 0.2f);
    EXPECT_FLOAT_EQ(material.restitution, 0.5f);
    EXPECT_EQ(material.frictionCombine, "average");
    EXPECT_THROW(Core::AssetDefinitionSerializer::DeserializeValue(materialValue,
        nlohmann::json::parse(R"({"version":1,"staticFriction":-1,"dynamicFriction":0.1})")), std::exception);
    EXPECT_FLOAT_EQ(material.staticFriction, 0.2f);
    EXPECT_FLOAT_EQ(material.dynamicFriction, 0.5f);

    Engine::PhysicsShapeDefinition shape;
    meta::Variant shapeValue(shape, meta::variant_policy::NoCopy {});
    ASSERT_NO_THROW(Core::AssetDefinitionSerializer::DeserializeValue(shapeValue,
        nlohmann::json::parse(R"({"version":1,"shapes":[{"id":17,"type":"sphere","radius":2}]})")));
    ASSERT_EQ(shape.shapes.size(), 1u);
    EXPECT_EQ(shape.shapes[0].id, 17u);
    EXPECT_THROW(Core::AssetDefinitionSerializer::DeserializeValue(shapeValue,
        nlohmann::json::parse(R"({"version":1,"shapes":[{"id":8,"type":"sphere","radius":-1}]})")), std::exception);
    ASSERT_EQ(shape.shapes.size(), 1u);
    EXPECT_EQ(shape.shapes[0].id, 17u);
    EXPECT_FLOAT_EQ(shape.shapes[0].radius, 2.0f);

    Engine::CollisionMeshDefinition mesh;
    meta::Variant meshValue(mesh, meta::variant_policy::NoCopy {});
    ASSERT_NO_THROW(Core::AssetDefinitionSerializer::DeserializeValue(meshValue,
        nlohmann::json::parse(R"({"version":1,"kind":"convex","vertices":[[1,2,3]],"weldTolerance":0.01})")));
    ASSERT_EQ(mesh.vertices.size(), 1u);
    EXPECT_THROW(Core::AssetDefinitionSerializer::DeserializeValue(meshValue,
        nlohmann::json::parse(R"({"version":1,"kind":"unknown","vertices":[[4,5,6]]})")), std::exception);
    ASSERT_EQ(mesh.vertices.size(), 1u);
    EXPECT_FLOAT_EQ(mesh.vertices[0].x, 1.0f);
    EXPECT_FLOAT_EQ(mesh.weldTolerance, 0.01f);
    ASSERT_NO_THROW(Core::AssetDefinitionSerializer::DeserializeValue(meshValue,
        nlohmann::json::parse(R"({"version":1,"kind":"convex"})")));
    EXPECT_TRUE(mesh.vertices.empty());
    EXPECT_FLOAT_EQ(mesh.weldTolerance, 0.001f);
}

TEST(AssetCompilerTests, PhysicsDefinitionsRoundTripInheritedAssetFields)
{
    using namespace NLS;
    const auto check = []<typename Definition>()
    {
        Definition authored;
        authored.name = "Named physics asset";
        meta::Variant source(authored, meta::variant_policy::NoCopy {});
        nlohmann::json payload;
        ASSERT_NO_THROW(Core::AssetDefinitionSerializer::SerializeValue(source, payload));
        ASSERT_EQ(payload.at("name"), "Named physics asset");

        Definition restored;
        meta::Variant target(restored, meta::variant_policy::NoCopy {});
        ASSERT_NO_THROW(Core::AssetDefinitionSerializer::DeserializeValue(target, payload));
        EXPECT_EQ(restored.name, authored.name);

        auto invalid = payload;
        invalid["name"] = 17;
        EXPECT_THROW(Core::AssetDefinitionSerializer::DeserializeValue(target, invalid), std::exception);
        EXPECT_EQ(restored.name, authored.name);
        invalid = payload;
        invalid["unrecognized"] = true;
        EXPECT_THROW(Core::AssetDefinitionSerializer::DeserializeValue(target, invalid), std::exception);
        EXPECT_EQ(restored.name, authored.name);
    };
    check.template operator()<Engine::PhysicsMaterialDefinition>();
    check.template operator()<Engine::CollisionMeshDefinition>();
    check.template operator()<Engine::PhysicsShapeDefinition>();
}

TEST(AssetCompilerTests, PhysicsMaterialLegacyAndReflectedSourcesShareValidationAndArtifact)
{
    using namespace NLS;
    const auto fixture = MakeCookFixture("physics-material-reflection");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{fixture.root};
    constexpr auto legacy = R"({"version":1,"staticFriction":0.2,"dynamicFriction":0.3,
        "restitution":0.4,"friction2D":0.6,"restitution2D":0.7,
        "frictionCombine":"minimum","restitutionCombine":"multiply"})";
    Engine::PhysicsMaterialDefinition definition;
    definition.staticFriction = 0.2f;
    definition.dynamicFriction = 0.3f;
    definition.restitution = 0.4f;
    definition.friction2D = 0.6f;
    definition.restitution2D = 0.7f;
    definition.frictionCombine = "minimum";
    definition.restitutionCombine = "multiply";
    Engine::PhysicsMaterialData parsed, converted;
    std::string error;
    ASSERT_TRUE(Engine::ParsePhysicsMaterial(legacy, parsed, error)) << error;
    ASSERT_TRUE(Engine::BuildPhysicsMaterialData(definition, converted, error)) << error;
    EXPECT_FLOAT_EQ(parsed.dynamicFriction, converted.dynamicFriction);
    EXPECT_FLOAT_EQ(parsed.restitution2D, converted.restitution2D);
    EXPECT_EQ(parsed.frictionCombine, converted.frictionCombine);
    EXPECT_EQ(parsed.restitutionCombine, converted.restitutionCombine);
    Engine::PhysicsMaterialDefinition invalid;
    invalid.dynamicFriction = -1.0f;
    EXPECT_FALSE(Engine::BuildPhysicsMaterialData(invalid, converted, error));
    EXPECT_FLOAT_EQ(converted.dynamicFriction, definition.dynamicFriction);
    invalid.dynamicFriction = 0.5f;
    invalid.version = 2;
    EXPECT_FALSE(Engine::BuildPhysicsMaterialData(invalid, converted, error));
    invalid.version = 1;
    invalid.frictionCombine = "unknown";
    EXPECT_FALSE(Engine::BuildPhysicsMaterialData(invalid, converted, error));
    EXPECT_FALSE(Engine::ParsePhysicsMaterial(R"({"version":1,"unexpected":1})", parsed, error));

    const auto source = fixture.assets / "Surface.physmat";
    WriteFile(source, legacy);
    const auto meta = AssetMeta::CreateForAsset(source);
    ASSERT_TRUE(meta.Save(Core::GetAssetMetaPath(source)));
    const auto* descriptor = Core::FindAssetTypeDescriptor(meta.assetTypeId.View());
    ASSERT_TRUE(descriptor && descriptor->definition);
    const auto options = MakeOptions(fixture);
    const auto legacyCook = AssetCompiler::CookAssets(options, {source});
    ASSERT_TRUE(legacyCook.Succeeded()) << legacyCook.FormatSummary();
    const auto legacyArtifact = ReadCookedFixtureArtifact(fixture, options, meta.id, ArtifactType::PhysicsMaterial);
    ASSERT_TRUE(legacyArtifact);
    const auto& legacyPayload = legacyArtifact->payload;
    Engine::LoadedArtifact loaded;
    loaded.entry.assetId = meta.id;
    loaded.entry.artifactType = ArtifactType::PhysicsMaterial;
    loaded.container = *legacyArtifact;
    Engine::AssetLoadError loadError;
    const auto decoded = Engine::PhysicsMaterialData::DecodeArtifact(loaded, loadError);
    ASSERT_TRUE(decoded) << loadError.message;
    EXPECT_FLOAT_EQ(decoded->restitution2D, definition.restitution2D);
    EXPECT_EQ(decoded->frictionCombine, converted.frictionCombine);
    const Core::StructuredArtifactCodecOptions incompatibleOptions {
        descriptor->Id(), meta.id, descriptor->definition->schemaId,
        descriptor->definition->schemaVersion + 1u};
    std::vector<uint8_t> incompatiblePayload;
    std::vector<Core::AssetDefinitionDiagnostic> incompatibleDiagnostics;
    ASSERT_TRUE(Core::GenericStructuredArtifactCodec::Encode(
        meta::Variant(definition, meta::variant_policy::NoCopy {}), incompatibleOptions,
        incompatiblePayload, incompatibleDiagnostics));
    loaded.container.payload = std::move(incompatiblePayload);
    EXPECT_FALSE(Engine::PhysicsMaterialData::DecodeArtifact(loaded, loadError));
    EXPECT_EQ(loadError.code, Engine::AssetLoadErrorCode::SchemaMismatch);

    // The compiler consumes the captured bytes even if the source file changes afterwards.
    WriteFile(source, R"({"version":1,"restitution2D":0.1})");
    Core::ArtifactPayload snapshotArtifact;
    ASSERT_TRUE(Engine::CompilePhysicsMaterialDefinition(legacy, meta.id, descriptor->Id(),
        descriptor->definition->schemaId, descriptor->definition->schemaVersion,
        options.target.artifactPlatform, snapshotArtifact, error)) << error;
    EXPECT_EQ(snapshotArtifact.payload, legacyPayload);

    std::string sourceText;
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(meta::Variant(definition, meta::variant_policy::NoCopy {}),
        {descriptor->Id(), meta.id, descriptor->definition->schemaId, descriptor->definition->schemaVersion},
        sourceText, diagnostics));
    auto previousEnvelope = nlohmann::json::parse(sourceText);
    previousEnvelope["value"]["version"] = 1.0;
    ASSERT_TRUE(Engine::CompilePhysicsMaterialDefinition(previousEnvelope.dump(), meta.id, descriptor->Id(),
        descriptor->definition->schemaId, descriptor->definition->schemaVersion,
        options.target.artifactPlatform, snapshotArtifact, error)) << error;
    EXPECT_EQ(snapshotArtifact.payload, legacyPayload);
    WriteFile(source, sourceText);
    const auto reflectedCook = AssetCompiler::CookAssets(options, {source});
    ASSERT_TRUE(reflectedCook.Succeeded()) << reflectedCook.FormatSummary();
    const auto reflectedArtifact = ReadCookedFixtureArtifact(fixture, options, meta.id, ArtifactType::PhysicsMaterial);
    ASSERT_TRUE(reflectedArtifact);
    EXPECT_EQ(reflectedArtifact->payload, legacyPayload);
}

TEST(AssetCompilerTests, CollisionMeshReflectedSettingsPreserveBulkGeometryAndCook)
{
    using namespace NLS;
    const auto fixture = MakeCookFixture("collision-mesh-reflection");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{fixture.root};
    const auto sourcePath = fixture.assets / "Hull.collisionmesh";
    const std::string legacy = R"({"version":1,"kind":"convex","vertices":[[0,0,0],[2,0,0],[0,2,0],[0,0,2]],"bakeScale":[2,1,1],"weldVertices":true,"weldTolerance":0.002,"convexVertexLimit":64})";
    WriteFile(sourcePath, legacy);
    const auto assetMeta = AssetMeta::CreateForAsset(sourcePath);
    ASSERT_TRUE(assetMeta.Save(Core::GetAssetMetaPath(sourcePath)));
    const auto* descriptor = Core::FindAssetTypeDescriptor(assetMeta.assetTypeId.View());
    ASSERT_TRUE(descriptor && descriptor->definition);
    EXPECT_EQ(descriptor->definition->definitionTypeKey, Engine::CollisionMeshDefinition::StaticMetaTypeKey());

    Engine::CollisionMeshDefinition definition;
    meta::Variant target(definition, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionReadOptions readOptions {
        descriptor->Id(), assetMeta.id, descriptor->definition->schemaId, descriptor->definition->schemaVersion};
    readOptions.allowLegacyValue = true;
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Deserialize(target, legacy, readOptions, diagnostics))
        << (diagnostics.empty() ? std::string{} : diagnostics.back().message);
    EXPECT_EQ(definition.vertices.size(), 4u);
    EXPECT_EQ(definition.kind, "convex");
    EXPECT_TRUE(definition.weldVertices);
    EXPECT_FLOAT_EQ(definition.weldTolerance, 0.002f);
    EXPECT_FLOAT_EQ(definition.bakeScale.x, 2.0f);
    EXPECT_EQ(definition.convexVertexLimit, 64u);

    const auto options = MakeOptions(fixture);
    ImportedAssetDB editorIndex;
    const auto imported = AssetCompiler::CookAsset(options, sourcePath, assetMeta, editorIndex);
    ASSERT_TRUE(imported.Succeeded()) << imported.FormatSummary();
    ASSERT_EQ(imported.cooked, 1u);
    const auto editorManifest = editorIndex.BuildManifestForSource(assetMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(editorManifest && editorManifest->FindPrimaryArtifact());
    const auto legacyCook = AssetCompiler::CookAssets(options, {sourcePath});
    ASSERT_TRUE(legacyCook.Succeeded()) << legacyCook.FormatSummary();
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto manifest = database.BuildManifestForSource(assetMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest && manifest->FindPrimaryArtifact());
    EXPECT_EQ(manifest->FindPrimaryArtifact()->contentHash, editorManifest->FindPrimaryArtifact()->contentHash);
    const auto legacyArtifact = ReadCookedFixtureArtifact(fixture, options, assetMeta.id, ArtifactType::CollisionMesh);
    ASSERT_TRUE(legacyArtifact);

    std::string source;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(target,
        {descriptor->Id(), assetMeta.id, descriptor->definition->schemaId, descriptor->definition->schemaVersion},
        source, diagnostics));
    Engine::CollisionMeshDefinition restored;
    meta::Variant restoredTarget(restored, meta::variant_policy::NoCopy {});
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Deserialize(restoredTarget, source, readOptions, diagnostics));
    ASSERT_EQ(restored.vertices.size(), definition.vertices.size());
    EXPECT_FLOAT_EQ(restored.vertices[1].x, 2.0f);
    EXPECT_FLOAT_EQ(restored.weldTolerance, definition.weldTolerance);
    WriteFile(sourcePath, source);
    const auto reflectedCook = AssetCompiler::CookAssets(options, {sourcePath});
    ASSERT_TRUE(reflectedCook.Succeeded()) << reflectedCook.FormatSummary();
    const auto reflectedArtifact = ReadCookedFixtureArtifact(fixture, options, assetMeta.id, ArtifactType::CollisionMesh);
    ASSERT_TRUE(reflectedArtifact);
    EXPECT_EQ(reflectedArtifact->payload, legacyArtifact->payload);
    const auto cached = AssetCompiler::CookAssets(options, {sourcePath});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 1u);

    std::string error;
    const auto cooked = Physics::CookedCollisionMesh::Deserialize(reflectedArtifact->payload, error);
    ASSERT_TRUE(cooked) << error;
    EXPECT_EQ(cooked->GetKind(), Physics::CollisionMeshKind::Convex);
    EXPECT_FLOAT_EQ(cooked->GetBakedScale().x, 2.0f);
}

TEST(AssetCompilerTests, CollisionMeshBulkTriangleAndHeightfieldRoundTrip)
{
    using namespace NLS;
    const auto* descriptor = Core::FindAssetTypeDescriptor(Core::AssetType::CollisionMesh);
    ASSERT_TRUE(descriptor && descriptor->definition);
    const std::array sources {
        R"({"version":1,"kind":"triangle","vertices":[[-1,0,-1],[1,0,-1],[1,0,1],[-1,0,1]],"indices":[0,2,1,0,3,2]})",
        R"({"version":1,"kind":"heightfield","rows":2,"columns":2,"rowSpacing":2,"columnSpacing":3,"heights":[0,0.25,0.5,1]})"};
    for (const auto* source : sources)
    {
        const auto assetId = Core::AssetId::New();
        Core::AssetDefinitionReadOptions options {
            descriptor->Id(), assetId, descriptor->definition->schemaId, descriptor->definition->schemaVersion};
        options.allowLegacyValue = true;
        Engine::CollisionMeshDefinition definition;
        meta::Variant target(definition, meta::variant_policy::NoCopy {});
        std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
        ASSERT_TRUE(Core::AssetDefinitionSerializer::Deserialize(target, source, options, diagnostics)) << source;
        std::string modern;
        ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(target,
            {descriptor->Id(), assetId, descriptor->definition->schemaId, descriptor->definition->schemaVersion},
            modern, diagnostics));
        Engine::CollisionMeshDefinition restored;
        meta::Variant restoredTarget(restored, meta::variant_policy::NoCopy {});
        ASSERT_TRUE(Core::AssetDefinitionSerializer::Deserialize(restoredTarget, modern, options, diagnostics));
        EXPECT_EQ(restored.indices, definition.indices);
        EXPECT_EQ(restored.heights, definition.heights);
        EXPECT_EQ(restored.vertices.size(), definition.vertices.size());

        Core::ArtifactPayload before, after;
        std::string error;
        ASSERT_TRUE(Engine::CompileCollisionMeshDefinition(source, assetId, descriptor->Id(),
            descriptor->definition->schemaId, descriptor->definition->schemaVersion,
            "editor", before, error)) << error;
        ASSERT_TRUE(Engine::CompileCollisionMeshDefinition(modern, assetId, descriptor->Id(),
            descriptor->definition->schemaId, descriptor->definition->schemaVersion,
            "editor", after, error)) << error;
        EXPECT_EQ(before.payload, after.payload);
    }
}

TEST(AssetCompilerTests, CollisionMeshDefinitionRejectsInvalidValuesWithoutPublishing)
{
    using namespace NLS;
    const auto* descriptor = Core::FindAssetTypeDescriptor(Core::AssetType::CollisionMesh);
    ASSERT_TRUE(descriptor && descriptor->definition);
    const auto assetId = Core::AssetId::New();
    const std::vector<std::string> invalid {
        R"({"version":1,"kind":"convex","vertices":[[1e100,0,0]]})",
        R"({"version":1,"kind":"triangle","indices":[-1]})",
        R"({"version":1,"kind":"heightfield","rows":1.5})",
        R"({"version":1,"kind":"convex","weldVertices":1})",
        R"({"version":1,"kind":"convex","version":1})",
        R"({"version":1,"kind":"unknown"})"};
    for (const auto& source : invalid)
    {
        Core::ArtifactPayload artifact;
        artifact.payload = {7u};
        std::string error;
        EXPECT_FALSE(Engine::CompileCollisionMeshDefinition(source, assetId, descriptor->Id(),
            descriptor->definition->schemaId, descriptor->definition->schemaVersion,
            "editor", artifact, error)) << source;
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(artifact.payload, (std::vector<uint8_t>{7u}));
    }

    Engine::CollisionMeshDefinition definition;
    std::string source;
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(meta::Variant(definition, meta::variant_policy::NoCopy {}),
        {descriptor->Id(), assetId, descriptor->definition->schemaId, descriptor->definition->schemaVersion},
        source, diagnostics));
    auto envelope = nlohmann::json::parse(source);
    envelope["schemaVersion"] = descriptor->definition->schemaVersion + 1u;
    Core::ArtifactPayload artifact;
    artifact.payload = {7u};
    std::string error;
    EXPECT_FALSE(Engine::CompileCollisionMeshDefinition(envelope.dump(), assetId, descriptor->Id(),
        descriptor->definition->schemaId, descriptor->definition->schemaVersion,
        "editor", artifact, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(artifact.payload, (std::vector<uint8_t>{7u}));
}

TEST(AssetCompilerTests, PhysicsShapeUsesReflectedDefinitionAndPublishesDependencies)
{
    using namespace NLS;
    const auto fixture = MakeCookFixture("physics-shape-reflection");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{fixture.root};
    const auto materialPath = fixture.assets / "Surface.physmat";
    const auto meshPath = fixture.assets / "Hull.collisionmesh";
    const auto shapePath = fixture.assets / "Compound.physshape";
    WriteFile(materialPath, R"({"version":1,"friction2D":0.25})");
    WriteFile(meshPath, R"({"version":1,"kind":"convex","vertices":[[0,0,0],[2,0,0],[0,2,0],[0,0,2]]})");
    const auto materialMeta = AssetMeta::CreateForAsset(materialPath);
    const auto meshMeta = AssetMeta::CreateForAsset(meshPath);
    ASSERT_TRUE(materialMeta.Save(Core::GetAssetMetaPath(materialPath)));
    ASSERT_TRUE(meshMeta.Save(Core::GetAssetMetaPath(meshPath)));

    const nlohmann::json legacy = {
        {"version", 1},
        {"shapes", nlohmann::json::array({
            {{"id", 9}, {"type", "mesh"}, {"mesh", {{"guid", meshMeta.id.ToString()}}},
                {"material", {{"guid", materialMeta.id.ToString()}, {"type", 3}, {"path", "Assets/Surface.physmat"}}}},
            {{"id", 2}, {"type", "box"}, {"rotation", {0, 0, 0, 2}}, {"position", {1, 2, 3}}}})}};
    WriteFile(shapePath, legacy.dump());
    const auto shapeMeta = AssetMeta::CreateForAsset(shapePath);
    ASSERT_TRUE(shapeMeta.Save(Core::GetAssetMetaPath(shapePath)));
    const auto* descriptor = Core::FindAssetTypeDescriptor(shapeMeta.assetTypeId.View());
    ASSERT_TRUE(descriptor && descriptor->definition);
    EXPECT_EQ(descriptor->definition->definitionTypeKey, Engine::PhysicsShapeDefinition::StaticMetaTypeKey());

    Engine::PhysicsShapeDefinition definition;
    meta::Variant target(definition, meta::variant_policy::NoCopy {});
    ASSERT_NO_THROW(Core::AssetDefinitionSerializer::DeserializeValue(target, legacy));
    ASSERT_EQ(definition.shapes.size(), 2u);
    EXPECT_EQ(definition.shapes[0].mesh.asset.subAssetKey, "collision-mesh:main");
    EXPECT_EQ(definition.shapes[0].material.asset.subAssetKey, "physics-material:main");
    EXPECT_EQ(definition.shapes[0].material.fileType, static_cast<int32_t>(Engine::FileType::MetaAssetType));
    std::vector<Core::AssetReference> references;
    Core::CollectAssetReferences(target, references);
    std::set<std::string> referenceKeys;
    for (const auto& reference : references) referenceKeys.insert(reference.Key());
    EXPECT_EQ(referenceKeys, (std::set<std::string>{meshMeta.id.ToString() + "#collision-mesh:main",
        materialMeta.id.ToString() + "#physics-material:main"}));

    const auto options = MakeOptions(fixture);
    const auto cooked = AssetCompiler::CookAssets(options, {shapePath, meshPath, materialPath});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    EXPECT_EQ(cooked.cooked, 3u);
    const auto legacyArtifact = ReadCookedFixtureArtifact(fixture, options, shapeMeta.id, ArtifactType::PhysicsShape);
    ASSERT_TRUE(legacyArtifact);
    ASSERT_TRUE(Core::IsBinaryTransfer(legacyArtifact->payload));
    EXPECT_EQ(legacyArtifact->metadata.schemaVersion, 2u);
    Engine::LoadedArtifact shapeArtifact;
    shapeArtifact.entry.assetId = shapeMeta.id;
    shapeArtifact.entry.artifactType = ArtifactType::PhysicsShape;
    shapeArtifact.container = *legacyArtifact;
    Engine::AssetLoadError decodeError;
    const auto version = Engine::PhysicsShapeVersion::DecodeArtifact(shapeArtifact, decodeError);
    ASSERT_TRUE(version) << decodeError.message;
    const auto& runtimeData = version->data;
    ASSERT_EQ(runtimeData->parts.size(), 2u);
    EXPECT_TRUE(runtimeData->parts[1].material.filePath.empty());
    EXPECT_EQ(runtimeData->parts[0].id, 2u);
    EXPECT_EQ(runtimeData->parts[1].collisionMesh.guid, meshMeta.id.GetGuid());
    EXPECT_EQ(runtimeData->parts[1].material.fileType, Engine::FileType::MetaAssetType);

    std::string sourceText;
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(target,
        {descriptor->Id(), shapeMeta.id, descriptor->definition->schemaId, descriptor->definition->schemaVersion},
        sourceText, diagnostics));
    WriteFile(shapePath, sourceText);
    const auto reflectedCook = AssetCompiler::CookAssets(options, {shapePath});
    ASSERT_TRUE(reflectedCook.Succeeded()) << reflectedCook.FormatSummary();
    const auto reflectedArtifact = ReadCookedFixtureArtifact(fixture, options, shapeMeta.id, ArtifactType::PhysicsShape);
    ASSERT_TRUE(reflectedArtifact);
    EXPECT_EQ(reflectedArtifact->payload, legacyArtifact->payload);
    const auto cached = AssetCompiler::CookAssets(options, {shapePath});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 1u);

    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    Engine::RuntimeManifestBuilder builder;
    for (const auto id : {shapeMeta.id, meshMeta.id, materialMeta.id})
    {
        const auto manifest = database.BuildManifestForSource(id, options.target.artifactPlatform);
        ASSERT_TRUE(manifest);
        builder.AddArtifactManifest(*manifest);
    }
    const auto manifest = database.BuildManifestForSource(shapeMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    ASSERT_EQ(AssetCompiler::AreCookedInputsCurrent(options, shapePath, shapeMeta, *manifest), true);
    auto previous = *manifest;
    const auto revision = std::find_if(previous.dependencies.begin(), previous.dependencies.end(), [](const auto& dependency)
                                       { return dependency.kind == Core::AssetDependencyKind::PostprocessorVersion && dependency.value == "nullus-cook"; });
    ASSERT_NE(revision, previous.dependencies.end());
    revision->hashOrVersion = "5";
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, shapePath, shapeMeta, previous), false);
    std::set<std::string> dependencyKeys;
    for (const auto& dependency : manifest->dependencies)
        if (dependency.kind == Core::AssetDependencyKind::ImportedArtifact)
            dependencyKeys.insert(dependency.value + "#" + dependency.hashOrVersion);
    EXPECT_EQ(dependencyKeys, referenceKeys);
    const auto built = builder.Build({{shapeMeta.id, "physics-shape:main"}}, options.target.artifactPlatform);
    ASSERT_FALSE(built.diagnostics.HasErrors());
    EXPECT_EQ(built.manifest.entries.size(), 3u);
    std::filesystem::rename(fixture.assets, fixture.root / "source-assets-hidden");
    Engine::RuntimeAssetDatabase runtime(built.manifest);
    Engine::AssetLoadService service(runtime, fixture.root);
    Engine::AssetLoadError loadError;
    const auto loaded = service.LoadArtifact({shapeMeta.id, "physics-shape:main"}, loadError,
        ArtifactType::PhysicsShape, "physics-shape");
    ASSERT_TRUE(loaded) << loadError.message;
    EXPECT_EQ(loaded->container.payload, legacyArtifact->payload);
}

TEST(AssetCompilerTests, PhysicsShapeRejectsInvalidGeometryAndSchemaWithoutPublishing)
{
    using namespace NLS;
    const auto assetId = Core::AssetId::New();
    const auto* descriptor = Core::FindAssetTypeDescriptor(Core::AssetType::PhysicsShape);
    ASSERT_TRUE(descriptor && descriptor->definition);
    const auto guid = Guid::New().ToString();
    const std::vector<std::string> invalid {
        R"({"version":1,"shapes":[]})",
        R"({"version":1,"shapes":[{"id":0,"type":"box"}]})",
        R"({"version":1,"shapes":[{"id":1,"type":"box","rotation":[0,0,0,0]}]})",
        R"({"version":1,"shapes":[{"id":1,"type":"sphere","halfExtents":[1,1,1]}]})",
        R"({"version":1,"shapes":[{"id":1,"id":2,"type":"box"}]})",
        "{\"version\":1,\"shapes\":[{\"id\":1,\"type\":\"mesh\",\"mesh\":{\"guid\":\"" + guid + "\",\"fileID\":2}}]}"};
    for (const auto& source : invalid)
    {
        Core::ArtifactPayload artifact;
        artifact.payload = {7};
        std::string error;
        EXPECT_FALSE(Engine::CompilePhysicsShapeDefinition(source, assetId, descriptor->Id(),
            descriptor->definition->schemaId, descriptor->definition->schemaVersion,
            "win64", artifact, error)) << source;
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(artifact.payload, (std::vector<uint8_t>{7}));
    }

    Engine::PhysicsShapeDefinition definition;
    std::string source;
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(meta::Variant(definition, meta::variant_policy::NoCopy {}),
        {descriptor->Id(), assetId, descriptor->definition->schemaId, descriptor->definition->schemaVersion},
        source, diagnostics));
    auto envelope = nlohmann::json::parse(source);
    envelope["schemaVersion"] = descriptor->definition->schemaVersion + 1u;
    Core::ArtifactPayload artifact;
    artifact.payload = {7};
    std::string error;
    EXPECT_FALSE(Engine::CompilePhysicsShapeDefinition(envelope.dump(), assetId, descriptor->Id(),
        descriptor->definition->schemaId, descriptor->definition->schemaVersion,
        "win64", artifact, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(artifact.payload, (std::vector<uint8_t>{7}));
}

TEST(AssetCompilerTests, PhysicsShapeDefaultAndLegacySourceUseSharedEditingSession)
{
    using namespace NLS;
    const auto fixture = MakeCookFixture("physics-shape-editing");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{fixture.root};
    const auto source = fixture.assets / "Sphere.physshape";
    const auto meta = AssetMeta::CreateForAsset(source);
    ASSERT_TRUE(meta.Save(Core::GetAssetMetaPath(source)));
    const auto* descriptor = Core::FindAssetTypeDescriptor(meta.assetTypeId.View());
    ASSERT_TRUE(descriptor && descriptor->SupportsDefinitionEditing());
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    std::string defaultSource;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::SerializeDefault(meta, defaultSource, diagnostics));
    const auto initial = nlohmann::json::parse(defaultSource);
    EXPECT_EQ(initial.at("value").at("shapes").at(0).at("type"), "box");
    auto brokenEnvelope = initial;
    brokenEnvelope.erase("format");
    Engine::PhysicsShapeDefinition ignored;
    meta::Variant ignoredTarget(ignored, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionReadOptions readOptions {
        descriptor->Id(), meta.id, descriptor->definition->schemaId, descriptor->definition->schemaVersion};
    readOptions.allowLegacyValue = true;
    diagnostics.clear();
    EXPECT_FALSE(Core::AssetDefinitionSerializer::Deserialize(ignoredTarget, brokenEnvelope.dump(), readOptions, diagnostics));
    const auto textureMeta = AssetMeta::CreateForAsset(fixture.texturePath);
    std::string unsupported;
    diagnostics.clear();
    EXPECT_FALSE(Core::AssetDefinitionSerializer::SerializeDefault(textureMeta, unsupported, diagnostics));

    WriteFile(source, R"({"version":1,"shapes":[{"id":17,"type":"sphere","radius":0.5}]})");
    Editor::EditorUndoService undo;
    Editor::StructuredAssetEditSession session(&undo);
    ASSERT_TRUE(session.Load(source)) << session.Error();
    auto& definition = session.Working().GetValue<Engine::PhysicsShapeDefinition>();
    ASSERT_EQ(definition.shapes.size(), 1u);
    EXPECT_FLOAT_EQ(definition.shapes[0].radius, 0.5f);
    definition.shapes[0].radius = 1.25f;
    ASSERT_TRUE(session.RecordEdit(true, true, false)) << session.Error();
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    ASSERT_TRUE(session.Synchronize()) << session.Error();
    EXPECT_FLOAT_EQ(session.Working().GetValue<Engine::PhysicsShapeDefinition>().shapes[0].radius, 0.5f);
    ASSERT_TRUE(undo.RequestRedo().Succeeded());
    ASSERT_TRUE(session.Synchronize()) << session.Error();
    EXPECT_FLOAT_EQ(session.Working().GetValue<Engine::PhysicsShapeDefinition>().shapes[0].radius, 1.25f);
    ASSERT_TRUE(session.Save()) << session.Error();
    ASSERT_TRUE(session.Load(source)) << session.Error();
    EXPECT_FLOAT_EQ(session.Working().GetValue<Engine::PhysicsShapeDefinition>().shapes[0].radius, 1.25f);
    const auto cooked = AssetCompiler::CookAssets(MakeOptions(fixture), {source});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    const auto artifact = ReadCookedFixtureArtifact(fixture, MakeOptions(fixture), meta.id, ArtifactType::PhysicsShape);
    ASSERT_TRUE(artifact);
    Engine::LoadedArtifact loaded;
    loaded.entry.assetId = meta.id;
    loaded.entry.artifactType = ArtifactType::PhysicsShape;
    loaded.container = *artifact;
    Engine::AssetLoadError error;
    const auto version = Engine::PhysicsShapeVersion::DecodeArtifact(loaded, error);
    ASSERT_TRUE(version) << error.message;
    const auto& data = version->data;
    ASSERT_EQ(data->parts.size(), 1u);
    EXPECT_FLOAT_EQ(data->parts[0].geometry.radius, 1.25f);
}

TEST(AssetCompilerTests, GameReleaseFiltersNestedFieldsAndPreservesTheAuthoredDocument)
{
    using namespace NLS;
    AssemblyCore::Initialize();
    Tests::ReleaseTransferFixture source;
    source.SetName("inventory");
    source.preview.guid = Guid::New().ToString();
    source.settings.stackLimit = 13;
    source.settings.transientReference.guid = Guid::New().ToString();
    source.settings.textures.push_back({Guid::New().ToString(), "texture:main", {}});
    source.variants.push_back(source.settings);
    source.variants.front().stackLimit = 42;
    meta::Variant reflected(source, meta::variant_policy::NoCopy{});
    Core::AssetDefinitionWriteOptions options{Core::MakeAssetTypeId("test:release"), Core::AssetId::New(), "test.release", 1u};
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    std::string document;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(reflected, options, document, diagnostics));
    const auto original = nlohmann::json::parse(document).at("value");
    EXPECT_TRUE(original.contains("preview"));
    EXPECT_TRUE(original.at("settings").contains("transientReference"));
    EXPECT_TRUE(original.at("variants").at(0).contains("transientReference"));

    options.purpose = Core::TransferPurpose::GameRelease;
    std::string released;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(reflected, options, released, diagnostics));
    const auto envelope = nlohmann::json::parse(released);
    const auto& payload = envelope.at("value");
    EXPECT_FALSE(payload.contains("preview"));
    EXPECT_FALSE(payload.at("settings").contains("transientReference"));
    EXPECT_FALSE(payload.at("variants").at(0).contains("transientReference"));
    EXPECT_EQ(payload.at("settings").at("stackLimit"), 13);
    EXPECT_EQ(payload.at("variants").at(0).at("stackLimit"), 42);
    EXPECT_EQ(payload.at("settings").at("textures"), original.at("settings").at("textures"));

    std::vector<Core::AssetReference> references;
    Core::CollectAssetReferences(reflected, references);
    ASSERT_EQ(references.size(), 2u);
    for (const auto& reference : references)
        EXPECT_EQ(reference.guid, source.settings.textures.front().guid);

    std::vector<uint8_t> encoded;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(reflected, options, SerializationFormat::Cbor, encoded, diagnostics));
    EXPECT_EQ(nlohmann::json::from_cbor(encoded), envelope);
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(reflected, options, SerializationFormat::Binary, encoded, diagnostics));
    Tests::ReleaseTransferFixture binaryRestored;
    meta::Variant binaryValue(binaryRestored, meta::variant_policy::NoCopy{});
    const Core::AssetDefinitionReadOptions binaryRead{options.assetTypeId, options.assetId, options.schemaId, options.schemaVersion};
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Deserialize(binaryValue, SerializationFormat::Binary, encoded.data(), encoded.size(), binaryRead, diagnostics));
    EXPECT_TRUE(binaryRestored.preview.Empty());
    EXPECT_TRUE(binaryRestored.settings.transientReference.Empty());
    EXPECT_EQ(binaryRestored.settings.stackLimit, 13);
    ASSERT_EQ(binaryRestored.variants.size(), 1u);
    EXPECT_EQ(binaryRestored.variants.front().stackLimit, 42);
    EXPECT_TRUE(binaryRestored.variants.front().transientReference.Empty());
    Tests::ReleaseTransferFixture restored;
    meta::Variant target(restored, meta::variant_policy::NoCopy{});
    const Core::AssetDefinitionReadOptions readOptions{options.assetTypeId, options.assetId, options.schemaId, options.schemaVersion};
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Deserialize(target, released, readOptions, diagnostics));
    EXPECT_EQ(restored.GetName(), "inventory");
    EXPECT_TRUE(restored.preview.Empty());
    EXPECT_TRUE(restored.settings.transientReference.Empty());
    ASSERT_EQ(restored.variants.size(), 1u);
    EXPECT_EQ(restored.variants.front().stackLimit, 42);

    options.purpose = Core::TransferPurpose::Document;
    std::string saved;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(reflected, options, saved, diagnostics));
    EXPECT_EQ(saved, document);
}

TEST(AssetCompilerTests, ReflectedAssetDeclarationsCookAndLoadWithoutManualRegistration)
{
    using namespace NLS;
    AssemblyCore::Initialize();
    const auto* itemType = Core::AssetTypeRegistry::Get().FindByExtension("Item.itemcfg");
    const auto* shopType = Core::AssetTypeRegistry::Get().FindDefinition(Tests::ShopConfig::StaticMetaTypeKey());
    ASSERT_NE(itemType, nullptr);
    ASSERT_NE(shopType, nullptr);
    EXPECT_EQ(Core::AssetTypeRegistry::Get().FindDefinition(Tests::ShopAssetBase::StaticMetaTypeKey()), nullptr);
    ASSERT_TRUE(itemType->definition);
    ASSERT_TRUE(shopType->definition);
    EXPECT_EQ(itemType->type, Core::AssetType::Unknown);
    EXPECT_EQ(itemType->Id().value, "test.assets:item-config");
    EXPECT_EQ(shopType->definition->definitionTypeKey, Tests::ShopConfig::StaticMetaTypeKey());
    EXPECT_EQ(itemType->definition->definitionTypeKey, Tests::ItemConfig::StaticMetaTypeKey());
    const auto reflectedType = NLS_TYPEOF(Tests::ItemConfig);
    ASSERT_TRUE(reflectedType.IsObject());
    Object::Handle ordinaryHandle;
    {
        Tests::ItemConfig ordinary;
        ordinaryHandle = ordinary.GetHandle();
        EXPECT_EQ(ordinary.GetType(), reflectedType);
        EXPECT_EQ(Object::HandleToPointer(ordinaryHandle), &ordinary);
    }
    EXPECT_FALSE(Object::IsHandleAlive(ordinaryHandle));
    const auto* label = reflectedType.GetMeta().GetProperty<Tests::Metadata::EditorLabel>();
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(label->value, "Items, Config");
    EXPECT_EQ(label->order, 3);
    const auto& settingsField = reflectedType.GetField("settings");
    EXPECT_TRUE(settingsField.GetMeta().HasTag("EditorMarker"));
    EXPECT_NE(settingsField.GetMeta().GetProperty<meta::Tooltip>(), nullptr);
    ASSERT_EQ(itemType->artifactRoutes.size(), 1u);
    ASSERT_EQ(shopType->artifactRoutes.size(), 1u);
    EXPECT_EQ(itemType->artifactRoutes.front().loaderId, shopType->artifactRoutes.front().loaderId);

    const auto shopMeta = AssetMeta::CreateForAsset("Shop.asset.nls.tests.shopconfig");
    EXPECT_EQ(shopMeta.assetTypeId, shopType->Id());
    const auto& shopDefinition = *shopType->definition;
    Tests::ShopConfig shop;
    shop.settings.stackLimit = 41;
    shop.reorderPoint = 14;
    std::string shopText;
    std::vector<Core::AssetDefinitionDiagnostic> shopDiagnostics;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(
        meta::Variant(shop, meta::variant_policy::NoCopy {}), {shopType->Id(), shopMeta.id, shopDefinition.schemaId, shopDefinition.schemaVersion},
        shopText, shopDiagnostics));
    const auto shopEnvelope = nlohmann::json::parse(shopText);
    EXPECT_EQ(shopEnvelope.at("value").at("inventory").at("stackLimit"), 41);
    EXPECT_EQ(shopEnvelope.at("value").at("reorderPoint"), 14);
    Tests::ShopConfig decodedShop;
    meta::Variant decodedShopValue(decodedShop, meta::variant_policy::NoCopy {});
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Deserialize(decodedShopValue, shopText,
        {shopType->Id(), shopMeta.id, shopDefinition.schemaId, shopDefinition.schemaVersion}, shopDiagnostics));
    EXPECT_EQ(decodedShop.settings.stackLimit, 41);
    EXPECT_EQ(decodedShop.reorderPoint, 14);

    auto fixture = MakeCookFixture("reflected-asset-declarations");
    const auto itemPath = fixture.assets / "Item.itemcfg";
    auto assetMeta = AssetMeta::CreateForAsset(itemPath);
    ASSERT_EQ(assetMeta.assetTypeId, itemType->Id());
    ASSERT_EQ(assetMeta.importerId, itemType->importerId);
    ASSERT_TRUE(assetMeta.Save(Core::GetAssetMetaPath(itemPath)));

    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    std::string defaultSource;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::SerializeDefault(assetMeta, defaultSource, diagnostics));

    constexpr int editedLimit = 42;
    Editor::EditorUndoService undo;
    Editor::StructuredAssetEditSession editor(&undo);
    auto legacySource = nlohmann::json::parse(defaultSource);
    auto& legacySettings = legacySource["value"]["settings"];
    ASSERT_EQ(legacySettings.erase("stackLimit"), 1u);
    legacySettings["maxStack"] = 25;
    WriteFile(itemPath, legacySource.dump());
    ASSERT_TRUE(editor.Load(itemPath)) << editor.Error();
    EXPECT_EQ(editor.Working().GetValue<Tests::ItemConfig>().settings.stackLimit, 25);

    legacySettings.erase("maxStack");
    WriteFile(itemPath, legacySource.dump());
    ASSERT_TRUE(editor.Load(itemPath)) << editor.Error();
    EXPECT_EQ(editor.Working().GetValue<Tests::ItemConfig>().settings.stackLimit, 99);
    WriteFile(itemPath, defaultSource);
    ASSERT_TRUE(editor.Load(itemPath)) << editor.Error();
    editor.Working().GetValue<Tests::ItemConfig>().settings.stackLimit = editedLimit;
    ASSERT_TRUE(editor.RecordEdit(true, true, false)) << editor.Error();
    EXPECT_TRUE(editor.IsDirty());
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    ASSERT_TRUE(editor.Synchronize()) << editor.Error();
    EXPECT_FALSE(editor.IsDirty());
    EXPECT_EQ(editor.Working().GetValue<Tests::ItemConfig>().settings.stackLimit, 99);
    ASSERT_TRUE(undo.RequestRedo().Succeeded());
    ASSERT_TRUE(editor.Synchronize()) << editor.Error();
    EXPECT_EQ(editor.Working().GetValue<Tests::ItemConfig>().settings.stackLimit, editedLimit);

    WriteFile(itemPath, defaultSource + "\n");
    EXPECT_FALSE(editor.Save());
    EXPECT_TRUE(editor.IsDirty());
    WriteFile(itemPath, defaultSource);
    ASSERT_TRUE(editor.Save()) << editor.Error();
    EXPECT_FALSE(editor.IsDirty());
    ASSERT_TRUE(editor.Load(itemPath)) << editor.Error();
    EXPECT_EQ(editor.Working().GetValue<Tests::ItemConfig>().settings.stackLimit, editedLimit);

    auto options = MakeOptions(fixture);
    ImportedAssetDB singleSourceDatabase;
    const auto single = AssetCompiler::CookAsset(options, itemPath, assetMeta, singleSourceDatabase);
    ASSERT_TRUE(single.Succeeded()) << single.FormatSummary();
    ASSERT_EQ(single.cooked, 1u);
    const auto singleManifest = singleSourceDatabase.BuildManifestForSource(
        assetMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(singleManifest);
    ASSERT_NE(singleManifest->FindPrimaryArtifact(), nullptr);

    const auto summary = AssetCompiler::CookAssets(options, {itemPath});
    ASSERT_TRUE(summary.Succeeded()) << summary.FormatSummary();
    EXPECT_EQ(summary.cooked, 1u);
    const auto cached = AssetCompiler::CookAssets(options, {itemPath});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 1u);

    ImportedAssetDB artifactDatabase;
    ASSERT_TRUE(artifactDatabase.Load(options.artifactDatabasePath));
    const auto manifest = artifactDatabase.BuildManifestForSource(assetMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    ASSERT_NE(manifest->FindPrimaryArtifact(), nullptr);
    EXPECT_EQ(singleManifest->FindPrimaryArtifact()->contentHash, manifest->FindPrimaryArtifact()->contentHash);
    const Engine::RuntimeAssetRef reference {assetMeta.id, manifest->primarySubAssetKey};
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(*manifest);
    const auto built = builder.Build({reference}, options.target.artifactPlatform);
    ASSERT_FALSE(built.diagnostics.HasErrors());
    ASSERT_EQ(built.manifest.entries.size(), 1u);
    const auto& publishedPath = built.manifest.entries.front().artifactPath;
    const auto installedRoot = fixture.root / "Player";
    std::filesystem::create_directories(installedRoot);
    const auto packagePath = installedRoot / "project.npak";
    auto manifestText = Engine::SerializeRuntimeAssetManifest(built.manifest);
    Core::NpakWriter package;
    ASSERT_TRUE(package.AddFileFromDisk(publishedPath, fixture.root / publishedPath));
    ASSERT_TRUE(package.AddFile("RuntimeManifest.json",
        {reinterpret_cast<const uint8_t*>(manifestText.data()), manifestText.size()}));
    std::string packageError;
    ASSERT_TRUE(package.Write(packagePath, {}, &packageError)) << packageError;
    auto archive = Core::NpakArchive::Open(packagePath, &packageError);
    ASSERT_TRUE(archive) << packageError;
    auto mounted = std::make_shared<Core::PackageContentSource>(
        std::make_shared<Core::NpakArchive>(std::move(*archive)));
    struct PackageMount
    {
        std::filesystem::path root;
        const Core::IContentSource* source;
        ~PackageMount() { Core::ContentSourceTable::Get().Unmount(root, source); }
    } mount {installedRoot, mounted.get()};
    Core::ContentSourceTable::Get().Mount(installedRoot.generic_string(), mounted);
    std::vector<uint8_t> manifestBytes;
    ASSERT_TRUE(Core::ContentSourceTable::Get().ReadAll(
        installedRoot / "RuntimeManifest.json", manifestBytes, &packageError)) << packageError;
    const std::string runtimeManifestText(reinterpret_cast<const char*>(manifestBytes.data()), manifestBytes.size());
    auto installed = Engine::DeserializeRuntimeAssetManifest(runtimeManifestText);
    ASSERT_TRUE(installed);
    ASSERT_TRUE(std::filesystem::remove(itemPath));
    ASSERT_TRUE(std::filesystem::remove(Core::GetAssetMetaPath(itemPath)));

    Engine::RuntimeAssetDatabase runtimeDatabase(std::move(*installed));
    Core::ResourceLifetimeRegistry lifetime;
    EXPECT_FALSE(std::filesystem::exists(installedRoot / "Assets"));
    EXPECT_FALSE(std::filesystem::exists(installedRoot / publishedPath));
    Engine::AssetLoadService assets(runtimeDatabase, installedRoot, &lifetime);
    Engine::AssetLoadError error;
    const auto wrongType = assets.Load<Tests::ShopConfig>(reference, "wrong-type", error);
    EXPECT_FALSE(wrongType);
    EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::TypeMismatch);
    const auto item = assets.Load<Tests::ItemConfig>(reference, "item", error);
    ASSERT_TRUE(item) << error.message;
    const auto again = assets.Load<Tests::ItemConfig>(reference, "again", error);
    ASSERT_TRUE(again) << error.message;
    ASSERT_NE(item.Get(), nullptr);
    EXPECT_EQ(item.Get(), again.Get());
    EXPECT_EQ(item.Get()->settings.stackLimit, editedLimit);
}

TEST(AssetCompilerTests, ObjectBackedAssetEditsCooksLoadsAndReleases)
{
    using namespace NLS;
    static_assert(std::is_base_of_v<NLS::Object, Tests::ReflectedOwnedObjectAsset>);
    AssemblyCore::Initialize();
    const auto type = NLS_TYPEOF(Tests::ReflectedOwnedObjectAsset);
    ASSERT_TRUE(type.IsObject());
    ASSERT_FALSE(type.GetConstructor().IsValid());
    ASSERT_TRUE(type.GetDynamicConstructor().IsValid());
    const auto* descriptor = Core::AssetTypeRegistry::Get().FindByExtension("test.ownedasset");
    ASSERT_NE(descriptor, nullptr);
    ASSERT_TRUE(descriptor->definition);
    EXPECT_EQ(descriptor->Id().value, "test.assets:owned-object");
    EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::liveCount, 0);
    Tests::ReflectedOwnedObjectAsset::threadedAwakeCount = 0;
    Tests::ReflectedOwnedObjectAsset::mainAwakeCount = 0;
    Tests::ReflectedOwnedObjectAsset::threadedCleanupCount = 0;
    Tests::ReflectedOwnedObjectAsset::mainCleanupCount = 0;

    const auto fixture = MakeCookFixture("object-backed-asset");
    const auto source = fixture.assets / "Test.ownedasset";
    const auto assetMeta = AssetMeta::CreateForAsset(source);
    ASSERT_EQ(assetMeta.assetTypeId, descriptor->Id());
    ASSERT_TRUE(assetMeta.Save(Core::GetAssetMetaPath(source)));
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    std::string sourceText;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::SerializeDefault(assetMeta, sourceText, diagnostics));
    EXPECT_EQ(nlohmann::json::parse(sourceText).at("value").at("storedValue"), 7);
    EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::liveCount, 0);
    auto malformed = nlohmann::json::parse(sourceText);
    malformed["value"].erase("storedValue");
    WriteFile(source, malformed.dump());
    {
        Editor::EditorUndoService undo;
        Editor::StructuredAssetEditSession editor(&undo);
        EXPECT_FALSE(editor.Load(source));
        EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::liveCount, 0);
    }
    WriteFile(source, sourceText);

    {
        Editor::EditorUndoService undo;
        Editor::StructuredAssetEditSession editor(&undo);
        ASSERT_TRUE(editor.Load(source)) << editor.Error();
        EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::liveCount, 1);
        editor.Working().GetValue<Tests::ReflectedOwnedObjectAsset>().value = 73;
        ASSERT_TRUE(editor.RecordEdit(true, true, false)) << editor.Error();
        ASSERT_TRUE(undo.RequestUndo().Succeeded());
        ASSERT_TRUE(editor.Synchronize()) << editor.Error();
        EXPECT_EQ(editor.Working().GetValue<Tests::ReflectedOwnedObjectAsset>().value, 7);
        ASSERT_TRUE(undo.RequestRedo().Succeeded());
        ASSERT_TRUE(editor.Synchronize()) << editor.Error();
        EXPECT_EQ(editor.Working().GetValue<Tests::ReflectedOwnedObjectAsset>().value, 73);
        ASSERT_TRUE(editor.Save()) << editor.Error();
    }
    EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::liveCount, 0);

    const auto options = MakeOptions(fixture);
    const auto cooked = AssetCompiler::CookAssets(options, {source});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::liveCount, 0);
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto manifest = database.BuildManifestForSource(assetMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    const Engine::RuntimeAssetRef reference {assetMeta.id, manifest->primarySubAssetKey};
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(*manifest);
    auto built = builder.Build({reference}, options.target.artifactPlatform);
    ASSERT_FALSE(built.diagnostics.HasErrors());
    ASSERT_TRUE(std::filesystem::remove(source));
    ASSERT_TRUE(std::filesystem::remove(Core::GetAssetMetaPath(source)));

    Engine::RuntimeAssetDatabase runtimeDatabase(std::move(built.manifest));
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(runtimeDatabase, fixture.root, &lifetime);
    Engine::AssetLoadError error;
    Object::Handle loadedHandle;
    {
        const auto first = assets.Load<Tests::ReflectedOwnedObjectAsset>(reference, "first", error);
        ASSERT_TRUE(first) << error.message;
        const auto second = assets.Load<Tests::ReflectedOwnedObjectAsset>(reference, "second", error);
        ASSERT_TRUE(second) << error.message;
        ASSERT_NE(first.Get(), nullptr);
        EXPECT_EQ(first.Get(), second.Get());
        EXPECT_EQ(first.Get()->value, 73);
        EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::liveCount, 1);
        EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::threadedAwakeCount, 1);
        EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::mainAwakeCount, 1);
        loadedHandle = first.Get()->GetHandle();
        EXPECT_TRUE(Object::IsHandleAlive(loadedHandle));
    }
    EXPECT_FALSE(Object::IsHandleAlive(loadedHandle));
    EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::liveCount, 0);
    EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::threadedCleanupCount, 1);
    EXPECT_EQ(Tests::ReflectedOwnedObjectAsset::mainCleanupCount, 1);
}

TEST(AssetCompilerTests, CollectsReflectedAssetReferencesAndInvalidatesPathMappings)
{
    using namespace NLS;
    AssemblyCore::Initialize();
    const auto fixture = MakeCookFixture("reflected-asset-references");
    const auto options = MakeOptions(fixture);
    const auto source = fixture.assets / "Item.itemcfg";
    const auto itemMeta = AssetMeta::CreateForAsset(source);
    ASSERT_TRUE(itemMeta.Save(Core::GetAssetMetaPath(source)));
    const auto textureMetaPath = Core::GetAssetMetaPath(fixture.texturePath);
    auto textureMeta = AssetMeta::Load(textureMetaPath);
    ASSERT_TRUE(textureMeta);
    const auto originalTexture = textureMeta->id;

    Tests::ItemConfig item;
    item.settings.textures.push_back({originalTexture.ToString(), "texture:main", {}});
    item.settings.textures.push_back(item.settings.textures.front());
    item.settings.icon = "Textures/White.png#texture:main";
    item.settings.description = "Assets/Missing.png";
    item.settings.transientReference.guid = AssetId::New().ToString();
    item.settings.objectReference.guid = AssetId::New().ToString();
    std::string sourceText;
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    const auto* type = Core::FindAssetTypeDescriptor(itemMeta.assetTypeId.View());
    ASSERT_TRUE(type && type->definition);
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(meta::Variant(item, meta::variant_policy::NoCopy {}),
        {type->Id(), itemMeta.id, type->definition->schemaId, type->definition->schemaVersion},
        sourceText, diagnostics));
    WriteFile(source, sourceText);

    const auto cooked = AssetCompiler::CookAssets(options, {source, fixture.texturePath});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    EXPECT_EQ(cooked.cooked, 2u);
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto manifest = database.BuildManifestForSource(itemMeta.id, options.target.artifactPlatform);
    const auto texture = database.BuildManifestForSource(originalTexture, options.target.artifactPlatform);
    ASSERT_TRUE(manifest && texture);
    const auto isReference = [](const auto& dependency)
    { return dependency.kind == Core::AssetDependencyKind::ImportedArtifact; };
    ASSERT_EQ(std::count_if(manifest->dependencies.begin(), manifest->dependencies.end(), isReference), 1);
    const auto edge = std::find_if(manifest->dependencies.begin(), manifest->dependencies.end(), isReference);
    EXPECT_EQ(edge->value, originalTexture.ToString());
    EXPECT_EQ(edge->hashOrVersion, "texture:main");

    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(*manifest);
    const auto missing = builder.Build({{itemMeta.id, {}}}, options.target.artifactPlatform);
    EXPECT_TRUE(missing.diagnostics.HasErrors());
    builder.AddArtifactManifest(*texture);
    const auto runtime = builder.Build({{itemMeta.id, {}}}, options.target.artifactPlatform);
    EXPECT_FALSE(runtime.diagnostics.HasErrors());
    EXPECT_EQ(runtime.manifest.entries.size(), 2u);

    const auto cached = AssetCompiler::CookAssets(options, {source, fixture.texturePath});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 2u);
    textureMeta->id = AssetId::New();
    ASSERT_TRUE(textureMeta->Save(textureMetaPath));
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, source, itemMeta, *manifest), false);
    const auto changed = AssetCompiler::CookAssets(options, {source, fixture.texturePath});
    ASSERT_TRUE(changed.Succeeded()) << changed.FormatSummary();
    EXPECT_EQ(changed.cooked, 2u);
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto updated = database.BuildManifestForSource(itemMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(updated);
    EXPECT_EQ(std::count_if(updated->dependencies.begin(), updated->dependencies.end(), isReference), 2);
}

TEST(AssetCompilerTests, StructuredCacheTracksReflectedDefaults)
{
    using namespace NLS;
    AssemblyCore::Initialize();
    auto fixture = MakeCookFixture("structured-defaults");
    auto options = MakeOptions(fixture);
    const auto sourcePath = fixture.assets / "Item.itemcfg";
    const auto assetMeta = AssetMeta::CreateForAsset(sourcePath);
    ASSERT_TRUE(assetMeta.Save(Core::GetAssetMetaPath(sourcePath)));

    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    std::string source;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::SerializeDefault(assetMeta, source, diagnostics));
    auto definition = nlohmann::json::parse(source);
    ASSERT_EQ(definition["value"]["settings"].erase("stackLimit"), 1u);
    WriteFile(sourcePath, definition.dump());

    const auto first = AssetCompiler::CookAssets(options, {sourcePath});
    ASSERT_TRUE(first.Succeeded()) << first.FormatSummary();
    ASSERT_EQ(first.cooked, 1u);
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto firstManifest = database.BuildManifestForSource(assetMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(firstManifest);
    ASSERT_NE(firstManifest->FindPrimaryArtifact(), nullptr);
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, sourcePath, assetMeta, *firstManifest), true);

    struct RestoreDefault
    {
        int saved = Tests::ItemSettings::defaultStackLimit;
        ~RestoreDefault() { Tests::ItemSettings::defaultStackLimit = saved; }
    } restoreDefault;
    constexpr int newDefault = 51;
    Tests::ItemSettings::defaultStackLimit = newDefault;

    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, sourcePath, assetMeta, *firstManifest), false);
    const auto changed = AssetCompiler::CookAssets(options, {sourcePath});
    ASSERT_TRUE(changed.Succeeded()) << changed.FormatSummary();
    EXPECT_EQ(changed.cooked, 1u);
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto changedManifest = database.BuildManifestForSource(assetMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(changedManifest);
    const auto* artifact = changedManifest->FindPrimaryArtifact();
    ASSERT_NE(artifact, nullptr);
    EXPECT_NE(artifact->contentHash, firstManifest->FindPrimaryArtifact()->contentHash);
    const auto payload = ReadArtifactFile(fixture.root / artifact->artifactPath, {ArtifactType::Structured, "structured"});
    ASSERT_TRUE(payload);
    Tests::ItemConfig cookedDefinition;
    cookedDefinition.settings.stackLimit = -1;
    meta::Variant cookedValue(cookedDefinition, meta::variant_policy::NoCopy{});
    const auto* descriptor = Core::FindAssetTypeDescriptor(assetMeta.assetTypeId.View());
    ASSERT_TRUE(descriptor && descriptor->definition);
    const Core::StructuredArtifactCodecOptions codecOptions{
        assetMeta.assetTypeId, assetMeta.id, descriptor->definition->schemaId, descriptor->definition->schemaVersion};
    ASSERT_TRUE(Core::GenericStructuredArtifactCodec::Decode(cookedValue, payload->payload, codecOptions, diagnostics));
    EXPECT_EQ(cookedDefinition.settings.stackLimit, newDefault);

    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, sourcePath, assetMeta, *changedManifest), true);
    const auto unchanged = AssetCompiler::CookAssets(options, {sourcePath});
    ASSERT_TRUE(unchanged.Succeeded()) << unchanged.FormatSummary();
    EXPECT_EQ(unchanged.skipped, 1u);
}

TEST(AssetCompilerTests, SingleSourceAndBatchPublishTheSameArtifact)
{
    const auto fixture = MakeCookFixture("shared-entry");
    const auto options = MakeOptions(fixture);
    const auto meta = AssetMeta::Load(NLS::Core::GetAssetMetaPath(fixture.uiPath));
    ASSERT_TRUE(meta);

    ImportedAssetDB editorIndex;
    const auto imported = AssetCompiler::CookAsset(options, fixture.uiPath, *meta, editorIndex);
    ASSERT_TRUE(imported.Succeeded()) << imported.FormatSummary();
    ASSERT_EQ(imported.cooked, 1u);
    const auto editorManifest = editorIndex.BuildManifestForSource(meta->id, options.target.artifactPlatform);
    ASSERT_TRUE(editorManifest);
    ASSERT_NE(editorManifest->FindPrimaryArtifact(), nullptr);
    const auto current = AssetCompiler::AreCookedInputsCurrent(options, fixture.uiPath, *meta, *editorManifest);
    ASSERT_TRUE(current && *current);

    const auto batch = AssetCompiler::CookAssets(options, {fixture.uiPath});
    ASSERT_TRUE(batch.Succeeded()) << batch.FormatSummary();
    ASSERT_EQ(batch.cooked, 1u);
    ImportedAssetDB onDisk;
    ASSERT_TRUE(onDisk.Load(options.artifactDatabasePath));
    const auto manifest = onDisk.BuildManifestForSource(meta->id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    ASSERT_NE(manifest->FindPrimaryArtifact(), nullptr);
    EXPECT_EQ(manifest->primarySubAssetKey, editorManifest->primarySubAssetKey);
    EXPECT_EQ(manifest->FindPrimaryArtifact()->contentHash, editorManifest->FindPrimaryArtifact()->contentHash);
    EXPECT_EQ(manifest->FindPrimaryArtifact()->codecId, "visual-tree-asset");

    auto withArtifactInput = *editorManifest;
    ASSERT_FALSE(withArtifactInput.subAssets.empty());
    ASSERT_TRUE(withArtifactInput.subAssets.front().dependencies);
    const auto dependencyPath = fixture.root / "BuildInputs" / "ui.txt";
    WriteFile(dependencyPath, "first");
    withArtifactInput.subAssets.front().dependencies->push_back({
        NLS::Core::AssetDependencyKind::SourceFileHash,
        "BuildInputs/ui.txt", NLS::Core::BuildArtifactStorageFileNameFromFile(dependencyPath)});
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, fixture.uiPath, *meta, withArtifactInput), true);
    auto duplicated = withArtifactInput;
    duplicated.dependencies.push_back(duplicated.subAssets.front().dependencies->back());
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, fixture.uiPath, *meta, duplicated), true);
    duplicated.dependencies.back().hashOrVersion = "outdated";
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, fixture.uiPath, *meta, duplicated), false);
    WriteFile(dependencyPath, "changed");
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, fixture.uiPath, *meta, withArtifactInput), false);
    withArtifactInput.subAssets.front().dependencies.reset();
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, fixture.uiPath, *meta, withArtifactInput), false);

    WriteFile(fixture.uiPath, "<VisualElement name=\"Changed\" />");
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, fixture.uiPath, *meta, *editorManifest), false);
    std::filesystem::remove_all(fixture.root);
}

TEST(AssetCompilerTests, ReflectedMaterialImportAndCookProduceTheSameArtifact)
{
    const auto fixture = MakeCookFixture("material-shared-entry");
    const auto options = MakeOptions(fixture);
    auto meta = AssetMeta::Load(NLS::Core::GetAssetMetaPath(fixture.materialPath));
    ASSERT_TRUE(meta);
    NLS::Render::MaterialAsset definition;
    definition.identity.guid = meta->id.ToString();
    definition.shader.path = "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader";
    definition.staticParameters["FEATURE"] = false;
    definition.parameters.push_back({42u, "_Value", NLS::Render::UniformType::UNIFORM_FLOAT, 0.75f});
    std::string error;
    ASSERT_TRUE(NLS::Render::SaveMaterialAsset(definition, fixture.materialPath, error)) << error;

    ImportedAssetDB editorIndex;
    const auto imported = AssetCompiler::CookAsset(options, fixture.materialPath, *meta, editorIndex);
    ASSERT_TRUE(imported.Succeeded()) << imported.FormatSummary();
    const auto editorManifest = editorIndex.BuildManifestForSource(meta->id, options.target.artifactPlatform);
    ASSERT_TRUE(editorManifest);
    ASSERT_NE(editorManifest->FindPrimaryArtifact(), nullptr);

    const auto cooked = AssetCompiler::CookAssets(options, {fixture.materialPath});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto manifest = database.BuildManifestForSource(meta->id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    ASSERT_NE(manifest->FindPrimaryArtifact(), nullptr);
    EXPECT_EQ(manifest->FindPrimaryArtifact()->contentHash, editorManifest->FindPrimaryArtifact()->contentHash);
    const auto cached = AssetCompiler::CookAssets(options, {fixture.materialPath});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 1u);
    std::error_code ignored;
    std::filesystem::remove_all(fixture.root, ignored);
}

TEST(AssetCompilerTests, UiReflectedReferencesCookAndLoadFromPackageWithoutSources)
{
    using namespace NLS;
    const auto fixture = MakeCookFixture("ui-reflected-package");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup {fixture.root};
    const auto options = MakeOptions(fixture);
    const auto uiMeta = AssetMeta::Load(Core::GetAssetMetaPath(fixture.uiPath));
    const auto textureMeta = AssetMeta::Load(Core::GetAssetMetaPath(fixture.texturePath));
    ASSERT_TRUE(uiMeta && textureMeta);
    const std::string document =
        "<VisualElement name=\"Hud\"><Image name=\"Icon\"><texture asset-id=\"" +
        textureMeta->id.ToString() + "\" sub-asset-key=\"texture:main\" /></Image></VisualElement>";
    WriteFile(fixture.uiPath, document);
    ImportedAssetDB editorDatabase;
    const auto imported = AssetCompiler::CookAsset(options, fixture.uiPath, *uiMeta, editorDatabase);
    ASSERT_TRUE(imported.Succeeded()) << imported.FormatSummary();
    const auto editorManifest = editorDatabase.BuildManifestForSource(uiMeta->id, options.target.artifactPlatform);
    ASSERT_TRUE(editorManifest && editorManifest->FindPrimaryArtifact());
    const auto cooked = AssetCompiler::CookAssets(options, {fixture.uiPath, fixture.texturePath});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto uiManifest = database.BuildManifestForSource(uiMeta->id, options.target.artifactPlatform);
    const auto textureManifest = database.BuildManifestForSource(textureMeta->id, options.target.artifactPlatform);
    ASSERT_TRUE(uiManifest && textureManifest && uiManifest->FindPrimaryArtifact());
    EXPECT_EQ(uiManifest->FindPrimaryArtifact()->contentHash, editorManifest->FindPrimaryArtifact()->contentHash);
    const auto cached = AssetCompiler::CookAssets(options, {fixture.uiPath, fixture.texturePath});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 2u);

    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(*uiManifest);
    builder.AddArtifactManifest(*textureManifest);
    const Engine::RuntimeAssetRef reference {uiMeta->id, uiManifest->primarySubAssetKey};
    const auto built = builder.Build({reference}, options.target.artifactPlatform);
    ASSERT_FALSE(built.diagnostics.HasErrors());
    ASSERT_EQ(built.manifest.entries.size(), 2u);
    const auto installedRoot = fixture.root / "Player";
    std::filesystem::create_directories(installedRoot);
    Core::NpakWriter package;
    for (const auto& entry : built.manifest.entries)
        ASSERT_TRUE(package.AddFileFromDisk(entry.artifactPath, fixture.root / entry.artifactPath));
    const auto manifestText = Engine::SerializeRuntimeAssetManifest(built.manifest);
    ASSERT_TRUE(package.AddFile("RuntimeManifest.json",
        {reinterpret_cast<const uint8_t*>(manifestText.data()), manifestText.size()}));
    std::string error;
    const auto packagePath = installedRoot / "ui.npak";
    ASSERT_TRUE(package.Write(packagePath, {}, &error)) << error;
    auto archive = Core::NpakArchive::Open(packagePath, &error);
    ASSERT_TRUE(archive) << error;
    auto mounted = std::make_shared<Core::PackageContentSource>(
        std::make_shared<Core::NpakArchive>(std::move(*archive)));
    struct PackageMount
    {
        std::filesystem::path root;
        const Core::IContentSource* source;
        ~PackageMount() { Core::ContentSourceTable::Get().Unmount(root, source); }
    } mount {installedRoot, mounted.get()};
    Core::ContentSourceTable::Get().Mount(installedRoot.generic_string(), mounted);
    std::vector<uint8_t> manifestBytes;
    ASSERT_TRUE(Core::ContentSourceTable::Get().ReadAll(installedRoot / "RuntimeManifest.json", manifestBytes, &error)) << error;
    auto installed = Engine::DeserializeRuntimeAssetManifest(
        std::string(reinterpret_cast<const char*>(manifestBytes.data()), manifestBytes.size()));
    ASSERT_TRUE(installed);
    std::filesystem::remove_all(fixture.assets);
    std::filesystem::remove_all(fixture.root / "Library");
    Engine::RuntimeAssetDatabase runtime(std::move(*installed));
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadService assets(runtime, installedRoot, &lifetime);
    Engine::AssetLoadError loadError;
    const auto loaded = assets.Load<UI::UIDocument>(reference, "ui", loadError);
    ASSERT_TRUE(loaded) << loadError.message;
    const auto again = assets.Load<UI::UIDocument>(reference, "ui-again", loadError);
    ASSERT_TRUE(again) << loadError.message;
    EXPECT_EQ(loaded.Get(), again.Get());
    const auto* loadedTree = loaded->GetAsset();
    ASSERT_NE(loadedTree, nullptr);
    const auto* loadedRoot = loadedTree->GetRoot();
    ASSERT_NE(loadedRoot, nullptr);
    ASSERT_EQ(loadedRoot->children.size(), 1u);
    ASSERT_NE(loadedRoot->children.front(), nullptr);
    const auto& icon = *loadedRoot->children.front();
    EXPECT_EQ(icon.texture.GetAssetId(), textureMeta->id);
    EXPECT_EQ(icon.texture.GetSubAssetKey(), "texture:main");
    EXPECT_NE(loaded->Instantiate()->GetElementByName("Icon"), nullptr);
    auto* previousDatabase = Core::ServiceLocator::Contains<Engine::RuntimeAssetDatabase>()
        ? &Core::ServiceLocator::Get<Engine::RuntimeAssetDatabase>() : nullptr;
    auto* previousService = Core::ServiceLocator::Contains<Engine::AssetLoadService>()
        ? &Core::ServiceLocator::Get<Engine::AssetLoadService>() : nullptr;
    struct RestoreServices
    {
        Engine::RuntimeAssetDatabase* database;
        Engine::AssetLoadService* service;
        ~RestoreServices()
        {
            Core::ServiceLocator::Remove<Engine::AssetLoadService>();
            Core::ServiceLocator::Remove<Engine::RuntimeAssetDatabase>();
            if (database) Core::ServiceLocator::Provide(*database);
            if (service) Core::ServiceLocator::Provide(*service);
        }
    } restore {previousDatabase, previousService};
    Core::ServiceLocator::Provide(runtime);
    Core::ServiceLocator::Provide(assets);
    Engine::UICanvasComponent canvas;
    canvas.SetDocumentReference(UI::UIDocumentReference(uiMeta->id, "Assets/UI/Hud.nxml"));
    ASSERT_NE(canvas.GetDocument(), nullptr);
    EXPECT_NE(canvas.GetElementHandle("Icon"), 0u);
    std::vector<UI::UIDocumentDiagnostic> diagnostics;
    ASSERT_TRUE(canvas.LoadDocument("Assets/UI/Hud.nxml", &diagnostics));
    EXPECT_EQ(canvas.GetDocumentReference().GetAssetId(), uiMeta->id);
    EXPECT_NE(canvas.GetElementHandle("Icon"), 0u);
    diagnostics.clear();
    EXPECT_FALSE(canvas.LoadDocumentArtifact(
        (installedRoot / uiManifest->FindPrimaryArtifact()->artifactPath).string(), &diagnostics));
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.front().message.find("AssetLoadService"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(installedRoot / "Assets"));
    EXPECT_FALSE(std::filesystem::exists(fixture.root / "Library"));
}

TEST(AssetCompilerTests, NssImportsCookInlineTrackChangesAndLoadWithoutSourceFiles)
{
    using namespace NLS;
    const auto fixture = MakeCookFixture("nss-imports");
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup()
        {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } cleanup{fixture.root};
    const auto options = MakeOptions(fixture);
    const auto theme = fixture.assets / "UI" / "Theme.nss";
    const auto colors = fixture.assets / "UI" / "Tokens.nss";
    const auto child = fixture.assets / "UI" / "Parts" / "Controls.nss";
    WriteFile(colors, ":root { --alpha: 0.4; }");
    WriteFile(child, R"(@import "../Tokens.nss"; Button { opacity: var(--alpha); })");
    WriteFile(theme, R"(@import "Parts/Controls.nss"; Button { color: #abc; })");
    WriteFile(theme.string() + ".meta",
              "GUID=" + Guid::New().ToString() + "\nASSET_TYPE=ui-style-sheet\nIMPORTER_ID=ui-style-sheet\nIMPORTER_VERSION=1\n");
    const auto meta = AssetMeta::Load(Core::GetAssetMetaPath(theme));
    ASSERT_TRUE(meta);
    const auto first = AssetCompiler::CookAssets(options, {theme});
    ASSERT_TRUE(first.Succeeded()) << first.FormatSummary();
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    auto manifest = database.BuildManifestForSource(meta->id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    for (const auto* name : {"Assets/UI/Tokens.nss", "Assets/UI/Parts/Controls.nss"})
    {
        EXPECT_TRUE(std::any_of(manifest->dependencies.begin(), manifest->dependencies.end(), [name](const auto& dependency)
                                { return dependency.kind == Core::AssetDependencyKind::SourceFileHash && dependency.value == name && !dependency.hashOrVersion.empty(); }))
            << name;
    }
    WriteFile(colors, ":root { --alpha: 0.75; }");
    const auto current = AssetCompiler::AreCookedInputsCurrent(options, theme, *meta, *manifest);
    ASSERT_TRUE(current.has_value());
    EXPECT_FALSE(*current);
    const auto second = AssetCompiler::CookAssets(options, {theme});
    ASSERT_TRUE(second.Succeeded()) << second.FormatSummary();
    ASSERT_EQ(second.cooked, 1u);
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    manifest = database.BuildManifestForSource(meta->id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    ASSERT_NE(manifest->FindPrimaryArtifact(), nullptr);
    const auto artifact = fixture.root / manifest->FindPrimaryArtifact()->artifactPath;
    const auto expected = UI::UIStyleSheet::LoadFromFile(theme);
    ASSERT_TRUE(expected);
    std::filesystem::remove_all(fixture.assets);
    const auto loaded = UI::UIStyleSheet::LoadFromArtifactFile(artifact);
    ASSERT_TRUE(loaded);
    UI::UIElement button(UI::UIElementType::Button, "action");
    const auto actual = loaded->Resolve(button);
    EXPECT_FLOAT_EQ(actual.opacity, 0.75f);
    EXPECT_FLOAT_EQ(actual.color.r, expected->Resolve(button).color.r);
}

TEST(AssetCompilerTests, NxmlTemplatesCookInlineInvalidateAndLoadWithoutSources)
{
    using namespace NLS;
    const auto fixture = MakeCookFixture("nxml-template-inline");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{fixture.root};
    const auto options = MakeOptions(fixture);
    const auto uiMeta = AssetMeta::Load(NLS::Core::GetAssetMetaPath(fixture.uiPath));
    const auto textureMeta = AssetMeta::Load(NLS::Core::GetAssetMetaPath(fixture.texturePath));
    ASSERT_TRUE(uiMeta && textureMeta);

    const auto card = fixture.assets / "UI" / "Templates" / "Card.nxml";
    const auto action = fixture.assets / "UI" / "Templates" / "Controls" / "Action.nxml";
    WriteFile(card, R"xml(<VisualElement name="CardRoot">
  <template src="Controls/Action.nxml" name="Action" text="Nested override" />
</VisualElement>)xml");
    const auto actionSource = std::string(R"xml(<Button name="ActionButton" text="Authored action">
  <texture asset-id=")xml") + textureMeta->id.ToString() + R"xml(" sub-asset-key="texture:main" path="Textures/White.png" />
</Button>)xml";
    WriteFile(action, actionSource);
    WriteFile(fixture.uiPath, R"xml(<VisualElement name="Hud">
  <template src="Templates/Card.nxml" name="Card" text="Outer override" />
</VisualElement>)xml");

    const auto textureCook = AssetCompiler::CookAssets(options, {fixture.texturePath});
    ASSERT_TRUE(textureCook.Succeeded()) << textureCook.FormatSummary();
    const auto firstCook = AssetCompiler::CookAssets(options, {fixture.uiPath});
    ASSERT_TRUE(firstCook.Succeeded()) << firstCook.FormatSummary();
    ASSERT_EQ(firstCook.cooked, 1u) << firstCook.FormatSummary();

    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    auto manifest = database.BuildManifestForSource(uiMeta->id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    const auto hasTemplateHash = [&manifest](const std::string& source)
    {
        return std::any_of(manifest->dependencies.begin(), manifest->dependencies.end(),
            [&source](const auto& dependency)
            {
                return dependency.kind == NLS::Core::AssetDependencyKind::SourceFileHash &&
                    dependency.value == source && !dependency.hashOrVersion.empty();
            });
    };
    EXPECT_TRUE(hasTemplateHash("Assets/UI/Templates/Card.nxml"));
    EXPECT_TRUE(hasTemplateHash("Assets/UI/Templates/Controls/Action.nxml"));
    EXPECT_TRUE(std::any_of(manifest->dependencies.begin(), manifest->dependencies.end(),
        [&textureMeta](const auto& dependency)
        {
            return dependency.kind == NLS::Core::AssetDependencyKind::ImportedArtifact &&
                dependency.value == textureMeta->id.ToString() && dependency.hashOrVersion == "texture:main";
        }));
    ASSERT_NE(manifest->FindPrimaryArtifact(), nullptr);

    const auto artifactPath = fixture.root / manifest->FindPrimaryArtifact()->artifactPath;
    std::vector<NLS::UI::UIDocumentDiagnostic> diagnostics;
    auto document = NLS::UI::UIDocument::LoadFromArtifactFile(artifactPath, &diagnostics);
    ASSERT_TRUE(document) << (diagnostics.empty() ? "" : diagnostics.front().message);
    ASSERT_TRUE(diagnostics.empty());
    const auto* cookedRoot = document->GetAsset()->GetRoot();
    ASSERT_NE(cookedRoot, nullptr);
    ASSERT_EQ(cookedRoot->children.size(), 1u);
    ASSERT_EQ(cookedRoot->children[0]->children.size(), 1u);
    ASSERT_EQ(cookedRoot->children[0]->children[0]->children.size(), 1u);
    EXPECT_TRUE(cookedRoot->children[0]->children[0]->children[0]->templateExpanded);
    EXPECT_EQ(cookedRoot->children[0]->children[0]->children[0]->children[0]->texture.GetAssetId(), textureMeta->id);
    const auto firstInstance = document->Instantiate();
    ASSERT_NE(firstInstance, nullptr);
    auto* button = firstInstance->GetElementByName("Action");
    ASSERT_NE(button, nullptr);
    EXPECT_EQ(button->GetText(), "Nested override");

    WriteFile(action, R"xml(<Button name="ActionButton" text="Changed source" />)xml");
    WriteFile(card, R"xml(<VisualElement name="CardRoot">
  <template src="Controls/Action.nxml" name="Action" />
</VisualElement>)xml");
    const auto stale = AssetCompiler::AreCookedInputsCurrent(options, fixture.uiPath, *uiMeta, *manifest);
    ASSERT_TRUE(stale.has_value());
    EXPECT_FALSE(*stale);

    const auto secondCook = AssetCompiler::CookAssets(options, {fixture.uiPath});
    ASSERT_TRUE(secondCook.Succeeded()) << secondCook.FormatSummary();
    EXPECT_EQ(secondCook.cooked, 1u);
    EXPECT_EQ(secondCook.skipped, 0u);
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    manifest = database.BuildManifestForSource(uiMeta->id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    const auto updatedPath = fixture.root / manifest->FindPrimaryArtifact()->artifactPath;
    const auto packagedPath = fixture.root / "Player" / "HUD.nlsa";
    std::filesystem::create_directories(packagedPath.parent_path());
    std::filesystem::copy_file(updatedPath, packagedPath);
    std::filesystem::remove_all(fixture.assets);
    std::filesystem::remove_all(fixture.root / "Library");
    document = NLS::UI::UIDocument::LoadFromArtifactFile(packagedPath, &diagnostics);
    ASSERT_TRUE(document) << (diagnostics.empty() ? "" : diagnostics.front().message);
    const auto updatedInstance = document->Instantiate();
    ASSERT_NE(updatedInstance, nullptr);
    button = updatedInstance->GetElementByName("Action");
    ASSERT_NE(button, nullptr);
    EXPECT_EQ(button->GetText(), "Changed source");
}
TEST(AssetCompilerTests, MaterialTextureReferencesEnterTheManifestAndInvalidateOnIdentityChange)
{
    const auto fixture = MakeCookFixture("material-texture-reference");
    const auto options = MakeOptions(fixture);
    const auto materialMeta = AssetMeta::Load(NLS::Core::GetAssetMetaPath(fixture.materialPath));
    auto textureMeta = AssetMeta::Load(NLS::Core::GetAssetMetaPath(fixture.texturePath));
    ASSERT_TRUE(materialMeta && textureMeta);
    NLS::Render::MaterialAsset material;
    material.identity.guid = materialMeta->id.ToString();
    material.shader.path = "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader";
    material.parameters.push_back({0u, "_BaseMap", NLS::Render::UniformType::UNIFORM_SAMPLER_2D,
        std::string("Textures/White.png#texture:main")});
    std::string error;
    ASSERT_TRUE(NLS::Render::SaveMaterialAsset(material, fixture.materialPath, error)) << error;
    const auto first = AssetCompiler::CookAssets(options, {fixture.materialPath, fixture.texturePath});
    ASSERT_TRUE(first.Succeeded()) << first.FormatSummary();
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto original = database.BuildManifestForSource(materialMeta->id, options.target.artifactPlatform);
    ASSERT_TRUE(original);
    const auto hasTexture = [](const auto& manifest, const AssetId& id)
    {
        return std::any_of(manifest.dependencies.begin(), manifest.dependencies.end(), [&](const auto& dependency)
        {
            return dependency.kind == NLS::Core::AssetDependencyKind::ImportedArtifact &&
                dependency.value == id.ToString() && dependency.hashOrVersion == "texture:main";
        });
    };
    EXPECT_TRUE(hasTexture(*original, textureMeta->id));
    const auto cached = AssetCompiler::CookAssets(options, {fixture.materialPath, fixture.texturePath});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 2u);

#if defined(NLS_ENABLE_TEST_HOOKS)
    struct ResetHook { ~ResetHook() { NLS::Core::SetArtifactDatabaseBeforeCommitForTesting({}); } } resetHook;
    auto changedTextureMeta = *textureMeta;
    changedTextureMeta.id = AssetId::New();
    NLS::Core::SetArtifactDatabaseBeforeCommitForTesting([&]
    {
        EXPECT_TRUE(changedTextureMeta.Save(NLS::Core::GetAssetMetaPath(fixture.texturePath)));
    });
    auto forced = options;
    forced.force = true;
    const auto stale = AssetCompiler::CookAssets(forced, {fixture.materialPath});
    EXPECT_FALSE(stale.Succeeded());
    EXPECT_NE(stale.FormatSummary().find("cook-stale-result"), std::string::npos);
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto retained = database.BuildManifestForSource(materialMeta->id, options.target.artifactPlatform);
    ASSERT_TRUE(retained && retained->FindPrimaryArtifact() && original->FindPrimaryArtifact());
    EXPECT_EQ(retained->FindPrimaryArtifact()->contentHash, original->FindPrimaryArtifact()->contentHash);
#endif

    textureMeta->id = AssetId::New();
    ASSERT_TRUE(textureMeta->Save(NLS::Core::GetAssetMetaPath(fixture.texturePath)));
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, fixture.materialPath, *materialMeta, *original), false);
    const auto rebuilt = AssetCompiler::CookAssets(options, {fixture.materialPath, fixture.texturePath});
    ASSERT_TRUE(rebuilt.Succeeded()) << rebuilt.FormatSummary();
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto updated = database.BuildManifestForSource(materialMeta->id, options.target.artifactPlatform);
    ASSERT_TRUE(updated);
    EXPECT_TRUE(hasTexture(*updated, textureMeta->id));
    std::error_code ignored;
    std::filesystem::remove_all(fixture.root, ignored);
}

TEST(AssetCompilerTests, ReflectedMaterialLoadsCompiledShaderWithoutSourceAssets)
{
    const auto fixture = MakeCookFixture("material-player");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup {fixture.root};
    const auto options = MakeOptions(fixture);
    const auto shaderPath = fixture.assets / "Shaders" / "MaterialTest.shader";
    WriteFile(shaderPath, R"(
Shader "Test/Material" {
Properties { _Value("Value", Float) = 0 }
SubShader { Pass { Name "Forward" Tags { "LightMode" = "Forward" }
HLSLPROGRAM
#pragma vertex VSMain
#pragma fragment PSMain
cbuffer MaterialProperties : register(b0, space2) { float _Value; };
float4 VSMain(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0, 1); }
float4 PSMain() : SV_Target0 { return float4(_Value, 0, 0, 1); }
ENDHLSL
} } }
)");
    const auto shaderMeta = AssetMeta::CreateForAsset(shaderPath);
    ASSERT_TRUE(shaderMeta.Save(NLS::Core::GetAssetMetaPath(shaderPath)));
    const auto materialMeta = AssetMeta::Load(NLS::Core::GetAssetMetaPath(fixture.materialPath));
    ASSERT_TRUE(materialMeta);
    NLS::Render::MaterialAsset source;
    source.identity.guid = materialMeta->id.ToString();
    source.shader = {shaderMeta.id.ToString(), "shader:MaterialTest", "Assets/Shaders/MaterialTest.shader"};
    source.parameters.push_back({0u, "_Value", NLS::Render::UniformType::UNIFORM_FLOAT, 0.75f});
    std::string error;
    ASSERT_TRUE(NLS::Render::SaveMaterialAsset(source, fixture.materialPath, error)) << error;
    const auto cooked = AssetCompiler::CookAssets(options, {fixture.materialPath, shaderPath});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto shader = database.BuildManifestForSource(shaderMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(shader);
    const auto* shaderEntry = shader->FindPrimaryArtifact();
    ASSERT_NE(shaderEntry, nullptr);
    const auto shaderContainer = ReadArtifactFile(fixture.root / shaderEntry->artifactPath,
        {ArtifactType::Shader, "shader"});
    ASSERT_TRUE(shaderContainer);
    const auto shaderArtifact = NLS::Render::DecodeShaderArtifact(*shaderContainer);
    ASSERT_TRUE(shaderArtifact);
    const auto* valueParameter = shaderArtifact->parameterSchema.Find("_Value");
    ASSERT_NE(valueParameter, nullptr);
    source.parameters.front().id = valueParameter->id;
    source.parameters.front().name = "_PreviousValue";
    ASSERT_TRUE(NLS::Render::SaveMaterialAsset(source, fixture.materialPath, error)) << error;
    const auto rebuilt = AssetCompiler::CookAssets(options, {fixture.materialPath});
    ASSERT_TRUE(rebuilt.Succeeded()) << rebuilt.FormatSummary();
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto material = database.BuildManifestForSource(materialMeta->id, options.target.artifactPlatform);
    ASSERT_TRUE(material);
    NLS::Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(*material);
    builder.AddArtifactManifest(*shader);
    const auto built = builder.Build({{materialMeta->id, "material:main"}}, options.target.artifactPlatform);
    ASSERT_FALSE(built.diagnostics.HasErrors());
    const auto installedRoot = fixture.root / "Player";
    std::filesystem::create_directories(installedRoot);
    NLS::Core::NpakWriter package;
    std::set<std::string> addedPaths;
    for (const auto& entry : built.manifest.entries)
        if (addedPaths.insert(entry.artifactPath).second)
            ASSERT_TRUE(package.AddFileFromDisk(entry.artifactPath, fixture.root / entry.artifactPath));
    const auto manifestText = NLS::Engine::SerializeRuntimeAssetManifest(built.manifest);
    ASSERT_TRUE(package.AddFile("RuntimeManifest.json",
        {reinterpret_cast<const uint8_t*>(manifestText.data()), manifestText.size()}));
    std::string packageError;
    const auto packagePath = installedRoot / "project.npak";
    ASSERT_TRUE(package.Write(packagePath, {}, &packageError)) << packageError;
    auto archive = NLS::Core::NpakArchive::Open(packagePath, &packageError);
    ASSERT_TRUE(archive) << packageError;
    auto mounted = std::make_shared<NLS::Core::PackageContentSource>(
        std::make_shared<NLS::Core::NpakArchive>(std::move(*archive)));
    struct PackageMount
    {
        std::filesystem::path root;
        const NLS::Core::IContentSource* source;
        ~PackageMount() { NLS::Core::ContentSourceTable::Get().Unmount(root, source); }
    } mount {installedRoot, mounted.get()};
    NLS::Core::ContentSourceTable::Get().Mount(installedRoot.generic_string(), mounted);
    std::vector<uint8_t> manifestBytes;
    ASSERT_TRUE(NLS::Core::ContentSourceTable::Get().ReadAll(
        installedRoot / "RuntimeManifest.json", manifestBytes, &packageError)) << packageError;
    const std::string installedText(reinterpret_cast<const char*>(manifestBytes.data()), manifestBytes.size());
    auto installedManifest = NLS::Engine::DeserializeRuntimeAssetManifest(installedText);
    ASSERT_TRUE(installedManifest);
    std::filesystem::remove_all(fixture.assets);
    std::filesystem::remove_all(fixture.root / "Library");

    NLS::Engine::RuntimeAssetDatabase runtime(std::move(*installedManifest));
    NLS::Core::ResourceLifetimeRegistry lifetime;
    NLS::Engine::AssetLoadService assets(runtime, installedRoot, &lifetime);
    NLS::Engine::AssetLoadError loadError;
    const auto loaded = assets.Load<NLS::Render::Material>({materialMeta->id, "material:main"}, "player-material", loadError);
    ASSERT_TRUE(loaded) << loadError.message;
    const auto again = assets.Load<NLS::Render::Material>({materialMeta->id, "material:main"}, "same-material", loadError);
    ASSERT_TRUE(again) << loadError.message;
    EXPECT_EQ(loaded.Get(), again.Get());
    ASSERT_NE(loaded->GetShader(), nullptr);
    EXPECT_FLOAT_EQ(loaded->Get<float>("_Value"), 0.75f);
    EXPECT_FALSE(std::filesystem::exists(fixture.assets));
    EXPECT_FALSE(std::filesystem::exists(fixture.root / "Library"));
    EXPECT_FALSE(std::filesystem::exists(installedRoot / "Assets"));
    EXPECT_FALSE(std::filesystem::exists(installedRoot / material->FindPrimaryArtifact()->artifactPath));
}

TEST(AssetCompilerTests, CooksTexturesScenesPrefabsMaterialsAndUiArtifacts)
{
    const auto fixture = MakeCookFixture("supported");
    const auto uiTexture = AssetMeta::Load(NLS::Core::GetAssetMetaPath(fixture.texturePath));
    ASSERT_TRUE(uiTexture);
    const std::string uiSource =
        "<VisualElement name=\"Hud\" layout-spacing=\"-1\"><Image text=\"Inventory\"><texture asset-id=\"" +
        uiTexture->id.ToString() + "\" sub-asset-key=\"texture:main\" /></Image></VisualElement>";
    WriteFile(fixture.uiPath, uiSource);
    const auto summary = AssetCompiler::CookProject(MakeWin64TextureOptions(fixture));
    ASSERT_TRUE(summary.Succeeded()) << summary.FormatSummary();
    EXPECT_EQ(summary.total, 5u);
    EXPECT_EQ(summary.cooked, 5u);
    EXPECT_EQ(summary.failed, 0u);
    EXPECT_EQ(summary.unsupported, 0u);

    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(fixture.database));
    EXPECT_EQ(database.GetRecords().size(), 5u);

    const auto findRecord = [&database](const std::filesystem::path& source)
    {
        const auto meta = AssetMeta::Load(source.string() + ".meta");
        if (!meta.has_value())
            return static_cast<const NLS::Core::ArtifactDatabaseRecord*>(nullptr);
        for (const auto* record : database.FindBySource(meta->id))
        {
            if (record != nullptr && record->targetPlatform == "win64" &&
                record->status == ArtifactRecordStatus::UpToDate)
            {
                return record;
            }
        }
        return static_cast<const NLS::Core::ArtifactDatabaseRecord*>(nullptr);
    };

    const auto* texture = findRecord(fixture.texturePath);
    ASSERT_NE(texture, nullptr);
    EXPECT_EQ(texture->artifactType, ArtifactType::Texture);
    EXPECT_EQ(texture->loaderId, "texture");
    EXPECT_FALSE(texture->artifactPath.empty());
    {
        const auto container = ReadArtifactFile(fixture.root / texture->artifactPath, {ArtifactType::Texture, "texture"});
        ASSERT_TRUE(container);
        const auto decoded = NLS::Render::DecodeTextureArtifact(*container);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(decoded->width, 1u);
        EXPECT_EQ(decoded->height, 1u);
        ASSERT_FALSE(decoded->mips.empty());
        EXPECT_TRUE(decoded->mips.front().HasPixels());
    }
    {
        const auto textureArtifact = NLS::Render::LoadTextureArtifact(
            fixture.root / texture->artifactPath);
        ASSERT_TRUE(textureArtifact.has_value());
#if defined(_WIN32)
        EXPECT_NE(textureArtifact->format, NLS::Render::TextureFormat::RGBA8);
        EXPECT_EQ(textureArtifact->encoderId, "directxtex-bc");
#else
        EXPECT_EQ(textureArtifact->format, NLS::Render::TextureFormat::RGBA8);
#endif
    }

    const auto* prefab = findRecord(fixture.prefabPath);
    ASSERT_NE(prefab, nullptr);
    EXPECT_EQ(prefab->artifactType, ArtifactType::Prefab);
    EXPECT_EQ(prefab->loaderId, "prefab");
    {
        const auto container = ReadArtifactFile(fixture.root / prefab->artifactPath,
            {ArtifactType::Prefab, "prefab"});
        ASSERT_TRUE(container);
        ASSERT_TRUE(NLS::Engine::ObjectGraphBinaryCache::IsBinary(container->payload));
        const auto document = NLS::Engine::ReadObjectGraphArtifact(container->payload);
        ASSERT_TRUE(document);
        EXPECT_EQ(document->format, "Nullus.ObjectGraph.Prefab");
        const auto text = NLS::Engine::ObjectGraphWriter::Write(*document);
        const auto previous = NLS::Engine::ReadObjectGraphArtifact(
            {reinterpret_cast<const uint8_t*>(text.data()), text.size()});
        ASSERT_TRUE(previous);
        EXPECT_EQ(NLS::Engine::ObjectGraphWriter::Write(*previous), text);
    }

    const auto* ui = findRecord(fixture.uiPath);
    ASSERT_NE(ui, nullptr);
    EXPECT_EQ(ui->artifactType, ArtifactType::VisualTreeAsset);
    const auto* uiType = NLS::Core::FindAssetTypeDescriptor(NLS::Core::AssetType::VisualTreeAsset);
    ASSERT_NE(uiType, nullptr);
    EXPECT_EQ(ui->loaderId, uiType->runtimeLoaderId);
    {
        std::ifstream input(fixture.root / ui->artifactPath, std::ios::binary);
        ASSERT_TRUE(input.good());
        std::vector<uint8_t> bytes(
            (std::istreambuf_iterator<char>(input)),
            std::istreambuf_iterator<char>());
        const auto container = ReadSerializedFile(bytes, ArtifactType::VisualTreeAsset, 1u);
        ASSERT_TRUE(container.has_value());
        const std::string payload(container->payload.begin(), container->payload.end());
        const auto decoded = NLS::UI::VisualTreeAssetCodec::Decode(payload);
        ASSERT_TRUE(decoded.has_value());
        ASSERT_NE(decoded->GetRoot(), nullptr);
        EXPECT_EQ(decoded->GetRoot()->xmlType, "VisualElement");
        const auto reencoded = NLS::UI::VisualTreeAssetCodec::Encode(*decoded);
        EXPECT_EQ(reencoded, payload);
    }
    const auto uiArtifact = database.BuildManifestForSource(ui->sourceAssetId, "win64");
    const auto textureManifest = database.BuildManifestForSource(uiTexture->id, "win64");
    ASSERT_TRUE(uiArtifact);
    ASSERT_TRUE(textureManifest);
    NLS::Engine::RuntimeManifestBuilder manifests;
    manifests.AddArtifactManifest(*uiArtifact);
    manifests.AddArtifactManifest(*textureManifest);
    auto published = manifests.Build({{ui->sourceAssetId, ui->subAssetKey}}, "win64");
    ASSERT_FALSE(published.diagnostics.HasErrors());
    EXPECT_EQ(published.manifest.entries.size(), 2u);
    NLS::Engine::RuntimeAssetDatabase runtime(std::move(published.manifest));
    NLS::Core::ResourceLifetimeRegistry lifetime;
    NLS::Engine::AssetLoadService assets(runtime, fixture.root, &lifetime);
    NLS::Engine::AssetLoadError error;
    const auto document = assets.Load<NLS::UI::UIDocument>({ui->sourceAssetId, ui->subAssetKey}, {}, error);
    ASSERT_TRUE(document) << error.message;
    const auto* documentTree = document->GetAsset();
    ASSERT_NE(documentTree, nullptr);
    const auto* root = documentTree->GetRoot();
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(root->name, "Hud");
    EXPECT_EQ(root->layout.spacing, 0.0f);
    ASSERT_EQ(root->children.size(), 1u);
    ASSERT_NE(root->children.front(), nullptr);
    const auto& image = *root->children.front();
    EXPECT_EQ(image.text, "Inventory");

    const auto* material = findRecord(fixture.materialPath);
    ASSERT_NE(material, nullptr);
    EXPECT_EQ(material->artifactType, ArtifactType::Material);
    EXPECT_EQ(material->loaderId, "material");
    {
        std::ifstream input(fixture.root / material->artifactPath, std::ios::binary);
        ASSERT_TRUE(input.good());
        std::vector<uint8_t> bytes(
            (std::istreambuf_iterator<char>(input)),
            std::istreambuf_iterator<char>());
        const auto container = ReadSerializedFile(bytes, ArtifactType::Material, 1u);
        ASSERT_TRUE(container.has_value());
        NLS::Render::MaterialAsset definition;
        std::string error;
        ASSERT_TRUE(NLS::Render::DecodeMaterialArtifact(container->payload,
            material->sourceAssetId, definition, error)) << error;
        EXPECT_EQ(definition.shader.path, "Assets/Engine/Shaders/ShaderLab/StandardPBR.shader");
        const auto* materialType = NLS::Core::FindAssetTypeDescriptor(NLS::Core::AssetType::Material);
        ASSERT_NE(materialType, nullptr);
        ASSERT_TRUE(materialType->definition.has_value());
        const NLS::Core::StructuredArtifactCodecOptions codecOptions {
            materialType->Id(), material->sourceAssetId,
            materialType->definition->schemaId, materialType->definition->schemaVersion};
        auto definitionValue = NLS::meta::Variant(
            definition, NLS::meta::variant_policy::NoCopy {});
        std::vector<NLS::Core::AssetDefinitionDiagnostic> diagnostics;
        ASSERT_TRUE(NLS::Core::GenericStructuredArtifactCodec::Decode(
            definitionValue, container->payload, codecOptions, diagnostics));
        const NLS::Core::AssetDefinitionWriteOptions writeOptions {
            materialType->Id(), material->sourceAssetId,
            materialType->definition->schemaId, materialType->definition->schemaVersion};
        std::string serializedDefinition;
        ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::Serialize(
            definitionValue, writeOptions, serializedDefinition, diagnostics));
        const auto envelope = nlohmann::json::parse(serializedDefinition);
        EXPECT_EQ(envelope.at("schemaVersion"), NLS::Render::MaterialAsset::DefinitionSchemaVersion);
        EXPECT_FALSE(envelope.at("value").contains("serializedPayload"));
    }

    std::error_code cleanupError;
    std::filesystem::remove_all(fixture.root, cleanupError);
}

TEST(AssetCompilerTests, VfxEmitterPublishesLibraryAndRendererReferences)
{
    using namespace NLS;
    const auto fixture = MakeCookFixture("vfx-emitter-dependencies");
    const auto options = MakeOptions(fixture);
    const auto parentPath = fixture.assets / "Parent.vfxemitter";
    const auto childPath = fixture.assets / "Child.vfxemitter";
    auto parentOwner = VFX::CreateEmitterSource("Parent"); const auto& parent = *parentOwner;
    auto childOwner = VFX::CreateEmitterSource("Child"); auto& child = *childOwner;
    child.versions.front().emitter.parent = {parent.id, parent.versions.front().id};
    const auto texture = AssetMeta::Load(Core::GetAssetMetaPath(fixture.texturePath));
    ASSERT_TRUE(texture);
    child.versions.front().emitter.settings.sprite.texture = {texture->id.ToString(),
        Engine::MakeLocalIdentifierInFile(texture->id.GetGuid(), "texture:main")};
    // Inactive renderer slots must not become runtime dependencies.
    child.versions.front().emitter.settings.ribbon.texture = {Guid::New().ToString(), 123};
    std::string error;
    ASSERT_TRUE(VFX::SaveEmitterSource(parentPath, parent, error)) << error;
    ASSERT_TRUE(VFX::SaveEmitterSource(childPath, child, error)) << error;
    const auto parentMeta = AssetMeta::CreateForAsset(parentPath);
    const auto childMeta = AssetMeta::CreateForAsset(childPath);
    ASSERT_NE(parentMeta.id.ToString(), parent.id);
    ASSERT_TRUE(parentMeta.Save(Core::GetAssetMetaPath(parentPath)));
    ASSERT_TRUE(childMeta.Save(Core::GetAssetMetaPath(childPath)));

    const auto cooked = AssetCompiler::CookAssets(options, {childPath, parentPath, fixture.texturePath});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    Engine::RuntimeManifestBuilder builder;
    for (const auto id : {childMeta.id, parentMeta.id, texture->id})
    {
        const auto manifest = database.BuildManifestForSource(id, options.target.artifactPlatform);
        ASSERT_TRUE(manifest);
        builder.AddArtifactManifest(*manifest);
    }
    const auto runtime = builder.Build({{childMeta.id, {}}}, options.target.artifactPlatform);
    EXPECT_FALSE(runtime.diagnostics.HasErrors());
    EXPECT_EQ(runtime.manifest.entries.size(), 3u);
}

TEST(AssetCompilerTests, AnimationReflectionPublishesReferencesAndTracksBuildInputs)
{
    using namespace NLS;
    namespace A = NLS::Animation;
    namespace C = NLS::AnimationCompiler;
    const auto fixture = MakeCookFixture("animation-reflection-dependencies");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{fixture.root};
    const auto options = MakeOptions(fixture);
    const auto importedId = AssetId::New();
    A::Model model;
    model.skeleton.id = "rig";
    model.skeleton.bones = {{"root", "root", A::NoBone, {}}};
    A::Clip clip;
    clip.id = "walk";
    clip.name = "Walk";
    clip.skeleton = "rig";
    clip.duration = 1.0;
    model.clips.push_back(clip);

    Core::ArtifactManifest imported;
    imported.sourceAssetId = importedId;
    imported.targetPlatform = options.target.artifactPlatform;
    imported.primarySubAssetKey = "skeleton:rig";
    const auto makeArtifact = [&](const std::string& key, ArtifactType type, const A::Model& data)
    {
        Core::SerializedFileMetadata metadata;
        metadata.artifactType = type;
        metadata.schemaName = "animation";
        metadata.sourceAssetId = importedId;
        metadata.subAssetKey = key;
        const auto bytes = Core::WriteSerializedFile(metadata, A::SerializeModel(data));
        const auto hash = Core::BuildArtifactStorageFileName(bytes.data(), bytes.size());
        const auto path = fixture.artifacts / hash.substr(0, 2) / hash;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        file.close();
        return Core::ImportedArtifact{importedId, key, type,
            type == ArtifactType::Skeleton ? "skeleton" : "animation",
            options.target.artifactPlatform, path.lexically_relative(fixture.root).generic_string(), hash, key};
    };
    auto skeleton = model;
    skeleton.clips.clear();
    imported.subAssets.push_back(makeArtifact("skeleton:rig", ArtifactType::Skeleton, skeleton));
    imported.subAssets.push_back(makeArtifact("animation:walk", ArtifactType::AnimationClip, model));
    ImportedAssetDB database;
    database.UpsertManifest(imported, "Assets/Character.glb", ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.Save(options.artifactDatabasePath));

    auto graphOwner = C::CreateGraph();
    auto& graph = *graphOwner;
    graph.skeleton = importedId.ToString() + "#skeleton:rig";
    graph.nodes.front().kind = A::NodeKind::SequencePlayer;
    graph.nodes.front().clip = importedId.ToString() + "#animation:walk";
    const auto graphPath = fixture.assets / "Hero.animgraph";
    WriteFile(graphPath, C::Serialize(graph));
    const auto graphMeta = AssetMeta::CreateForAsset(graphPath);
    ASSERT_TRUE(graphMeta.Save(Core::GetAssetMetaPath(graphPath)));
    const auto cooked = AssetCompiler::CookAssets(options, {graphPath});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    ASSERT_EQ(cooked.cooked, 1u);
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    const auto manifest = database.BuildManifestForSource(graphMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest);
    std::set<std::string> references;
    size_t buildInputs = 0;
    for (const auto& dependency : manifest->dependencies)
    {
        if (dependency.kind == Core::AssetDependencyKind::ImportedArtifact)
            references.insert(dependency.value + "#" + dependency.hashOrVersion);
        if (dependency.kind == Core::AssetDependencyKind::ArtifactBuildInput)
            ++buildInputs;
    }
    EXPECT_EQ(references, (std::set<std::string>{importedId.ToString() + "#skeleton:rig",
        importedId.ToString() + "#animation:walk"}));
    EXPECT_EQ(buildInputs, 2u);
    Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(*manifest);
    builder.AddArtifactManifest(imported);
    const auto runtime = builder.Build({{graphMeta.id, {}}}, options.target.artifactPlatform);
    EXPECT_FALSE(runtime.diagnostics.HasErrors());
    EXPECT_EQ(runtime.manifest.entries.size(), 3u);

    const auto cached = AssetCompiler::CookAssets(options, {graphPath});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 1u);
    const auto skipped = AssetCompiler::CookAsset(options, graphPath, graphMeta, database);
    ASSERT_TRUE(skipped.Succeeded()) << skipped.FormatSummary();
    ASSERT_EQ(skipped.skipped, 1u);
    const auto previousHash = imported.subAssets[1].contentHash;
    model.clips.front().name = "Updated Walk";
    imported.subAssets[1] = makeArtifact("animation:walk", ArtifactType::AnimationClip, model);
    ASSERT_NE(imported.subAssets[1].contentHash, previousHash);
    database.UpsertManifest(imported, "Assets/Character.glb", ArtifactRecordStatus::UpToDate);
    std::string validationError;
    EXPECT_FALSE(AssetCompiler::ValidatePublicationInputs(options, graphPath, skipped.assets.front(), database, validationError));
    EXPECT_FALSE(validationError.empty());
    ASSERT_TRUE(database.Save(options.artifactDatabasePath));
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, graphPath, graphMeta, *manifest), false);
    const auto rebuilt = AssetCompiler::CookAssets(options, {graphPath});
    ASSERT_TRUE(rebuilt.Succeeded()) << rebuilt.FormatSummary();
    EXPECT_EQ(rebuilt.cooked, 1u);
}

TEST(AssetCompilerTests, AnimationTemplateCooksAndCachesReflectedDependencies)
{
    using namespace NLS;
    const auto fixture = MakeCookFixture("animation-template-reflection");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{fixture.root};
    const auto templateRoot = std::filesystem::path(NLS_ROOT_DIR) / "Templates" / "Animation";
    const std::array<const char*, 8> names {"TwoBoneCharacter.gltf", "LinearSkinTwoTakes.fbx",
        "Walk.animclip", "Locomotion.blendspace", "UpperBody.bonemask", "Hero.animgraph",
        "AnimationSample.scene", "FbxSample.scene"};
    std::vector<std::filesystem::path> sources;
    for (const auto* name : names)
    {
        const auto source = templateRoot / name;
        const auto destination = fixture.assets / name;
        std::filesystem::copy_file(source, destination);
        std::filesystem::copy_file(Core::GetAssetMetaPath(source), Core::GetAssetMetaPath(destination));
        sources.push_back(destination);
    }
    auto options = MakeOptions(fixture);
    options.engineAssetsRoot = std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine";
    const auto cooked = AssetCompiler::CookAssets(options, sources);
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    EXPECT_EQ(cooked.cooked, sources.size());
    const auto cached = AssetCompiler::CookAssets(options, sources);
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, sources.size());

    const auto shaderRelative = std::filesystem::path("Shaders/ShaderLab/StandardPBR.shader");
    const auto shaderPath = fixture.assets / "Engine" / shaderRelative;
    // The closure needs the engine shader identity. A small valid payload keeps
    // this dependency test from compiling every StandardPBR variant on each run.
    WriteFile(shaderPath,
        "Shader \"Test/ManifestDependency\"\n"
        "{ SubShader { Pass { Name \"Forward\"\n"
        "Tags { \"LightMode\" = \"Forward\" }\n"
        "HLSLPROGRAM\n"
        "#pragma vertex VSMain\n#pragma fragment PSMain\n"
        "struct Varyings { float4 positionCS : SV_POSITION; };\n"
        "Varyings VSMain(float3 positionOS : POSITION)\n"
        "{ Varyings output; output.positionCS = float4(positionOS, 1); return output; }\n"
        "float4 PSMain(Varyings input) : SV_Target0 { return float4(1, 1, 1, 1); }\n"
        "ENDHLSL\n"
        "} } }\n");
    auto shaderMeta = AssetMeta::CreateForAsset(shaderPath);
    shaderMeta.id = Core::AssetId(Cook::MakeEngineAssetGuid("Assets/Engine/Shaders/ShaderLab/StandardPBR.shader"));
    ASSERT_TRUE(shaderMeta.Save(Core::GetAssetMetaPath(shaderPath)));
    const auto shaderCook = AssetCompiler::CookAssets(options, {shaderPath});
    ASSERT_TRUE(shaderCook.Succeeded()) << shaderCook.FormatSummary();

    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    Engine::RuntimeManifestBuilder builder;
    const auto shaderManifest = database.BuildManifestForSource(shaderMeta.id, options.target.artifactPlatform);
    ASSERT_TRUE(shaderManifest);
    builder.AddArtifactManifest(*shaderManifest);
    Core::AssetId graphId;
    for (const auto& source : sources)
    {
        const auto meta = AssetMeta::Load(Core::GetAssetMetaPath(source));
        ASSERT_TRUE(meta);
        const auto manifest = database.BuildManifestForSource(meta->id, options.target.artifactPlatform);
        ASSERT_TRUE(manifest);
        builder.AddArtifactManifest(*manifest);
        if (source.filename() == "Hero.animgraph")
            graphId = meta->id;
    }
    ASSERT_TRUE(graphId.IsValid());
    const auto runtime = builder.Build({{graphId, {}}}, options.target.artifactPlatform);
    std::ostringstream diagnostics;
    for (const auto& diagnostic : runtime.diagnostics.GetItems())
        diagnostics << diagnostic.code << ' ' << diagnostic.assetId.ToString() << '#'
                    << diagnostic.subAssetKey << ' ' << diagnostic.path << '\n';
    EXPECT_FALSE(runtime.diagnostics.HasErrors()) << diagnostics.str();
    EXPECT_GT(runtime.manifest.entries.size(), 1u);
}

TEST(AssetCompilerTests, CooksObjectGraphSceneIntoRuntimeArtifact)
{
    const auto fixture = MakeCookFixture("scene");
    NLS::Engine::ObjectGraphDocument authored;
    authored.documentId = NLS::Guid::New();
    authored.root = NLS::Engine::ObjectId(NLS::Guid::New());
    authored.objects.push_back({authored.root, "NLS::Engine::Scene", "Main", "Main", NLS::Engine::ObjectRecordState::Alive, {}, 101});
    authored.objects.push_back({NLS::Engine::ObjectId(NLS::Guid::New()), "NLS::Engine::GameObject", "Second", "Main/Second", NLS::Engine::ObjectRecordState::Alive, {}, 57});
    WriteFile(fixture.scenePath, NLS::Engine::ObjectGraphWriter::Write(authored));
    const auto options = MakeOptions(fixture);
    const auto summary = AssetCompiler::CookAssets(options, {fixture.scenePath});
    ASSERT_TRUE(summary.Succeeded()) << summary.FormatSummary();

    const auto meta = AssetMeta::Load(fixture.scenePath.string() + ".meta");
    ASSERT_TRUE(meta.has_value());
    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(fixture.database));
    const auto manifest = database.BuildManifestForSource(meta->id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest.has_value());
    const auto* scene = manifest->FindSubAsset("scene:Main");
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(scene->artifactType, ArtifactType::Scene);
    EXPECT_EQ(scene->loaderId, "scene");
    const auto artifactPath = fixture.root / scene->artifactPath;
    std::ifstream input(artifactPath, std::ios::binary | std::ios::ate);
    ASSERT_TRUE(input);
    const auto size = input.tellg();
    ASSERT_GE(size, 0);
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    input.seekg(0, std::ios::beg);
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    const auto container = ReadSerializedFile(bytes, ArtifactType::Scene, 1u);
    ASSERT_TRUE(container.has_value());
    EXPECT_EQ(container->metadata.sourceAssetId, meta->id);
    ASSERT_TRUE(NLS::Engine::ObjectGraphBinaryCache::IsBinary(container->payload));
    const auto graph = NLS::Engine::ReadObjectGraphArtifact(container->payload);
    ASSERT_TRUE(graph);
    ASSERT_FALSE(graph->objects.empty());
    ASSERT_EQ(container->metadata.objects.size(), graph->objects.size());
    const auto& expected = graph->objects.front();
    const auto* entry = container->metadata.FindObject(expected.localIdentifierInFile);
    ASSERT_NE(entry, nullptr);
    ASSERT_LT(entry->typeIndex, container->metadata.types.size());
    EXPECT_EQ(container->metadata.types[entry->typeIndex].schemaName, expected.typeName);
    {
        NLS::Core::SerializedFileFileStream stream(artifactPath);
        const auto objectBytes = stream.ReadObject(ArtifactType::Scene, 1u, expected.localIdentifierInFile);
        ASSERT_TRUE(objectBytes);
        const auto object = NLS::Engine::ObjectGraphBinaryCache::ReadRecord(*objectBytes);
        ASSERT_TRUE(object);
        EXPECT_EQ(object->id, expected.id);
        EXPECT_EQ(object->typeName, expected.typeName);
        EXPECT_EQ(object->localIdentifierInFile, expected.localIdentifierInFile);
    }
    input.close();
    std::filesystem::remove_all(fixture.root);
}

TEST(AssetCompilerTests, CooksObjModelIntoMeshMaterialAndPrefab)
{
    auto fixture = MakeCookFixture("model");
    const auto modelPath = fixture.assets / "Models" / "Triangle.obj";
    const auto mtlPath = fixture.assets / "Models" / "Triangle.mtl";
    const auto externalTexturePath = fixture.assets / "Textures" / "TriangleAlbedo.png";
    std::filesystem::create_directories(externalTexturePath.parent_path());
    {
        std::ofstream texture(externalTexturePath, std::ios::binary | std::ios::trunc);
        texture.write(
            reinterpret_cast<const char*>(kTinyPng.data()),
            static_cast<std::streamsize>(kTinyPng.size()));
    }
    WriteFile(
        externalTexturePath.string() + ".meta",
        "GUID=" + NLS::Guid::NewDeterministic("cook-model-obj-texture").ToString() +
            "\nASSET_TYPE=texture\nIMPORTER_ID=texture\nIMPORTER_VERSION=1\n");
    WriteFile(
        mtlPath,
        "newmtl TriangleMaterial\n"
        "map_Kd ../Textures/TriangleAlbedo.png\n");
    WriteFile(
        modelPath,
        "mtllib Triangle.mtl\n"
        "v 0 0 0\n"
        "v 1 0 0\n"
        "v 0 1 0\n"
        "vt 0 0\n"
        "vt 1 0\n"
        "vt 0 1\n"
        "vn 0 0 1\n"
        "f 1/1/1 2/2/1 3/3/1\n");
    WriteFile(
        modelPath.string() + ".meta",
        "GUID=" + NLS::Guid::NewDeterministic("cook-model-" + std::string("obj")).ToString() +
            "\nASSET_TYPE=model-scene\nIMPORTER_ID=model\nIMPORTER_VERSION=1\n");

    const auto options = MakeOptions(fixture);
    const auto summary = AssetCompiler::CookProject(options);
    ASSERT_TRUE(summary.Succeeded()) << summary.FormatSummary();
    EXPECT_EQ(summary.cooked, 7u);

    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(fixture.database));
    const auto meta = AssetMeta::Load(modelPath.string() + ".meta");
    ASSERT_TRUE(meta.has_value());
    const auto manifest = database.BuildManifestForSource(meta->id, options.target.artifactPlatform);
    ASSERT_TRUE(manifest.has_value());
    const auto hasSourceDependency = [&manifest](const std::string& value)
    {
        return std::any_of(
            manifest->dependencies.begin(),
            manifest->dependencies.end(),
            [&value](const NLS::Core::AssetDependencyRecord& dependency)
            {
                return dependency.kind == NLS::Core::AssetDependencyKind::SourceFileHash &&
                    dependency.value == value;
            });
    };
    EXPECT_TRUE(hasSourceDependency("Assets/Models/Triangle.mtl"));
    EXPECT_TRUE(hasSourceDependency("Assets/Textures/TriangleAlbedo.png"));
    bool hasMesh = false;
    bool hasMaterial = false;
    bool hasPrefab = false;
    std::string meshArtifactPath;
    for (const auto* record : database.FindBySource(meta->id))
    {
        if (record == nullptr || record->targetPlatform != options.target.artifactPlatform ||
            record->status != ArtifactRecordStatus::UpToDate)
        {
            continue;
        }
        if (record->artifactType == ArtifactType::Mesh && meshArtifactPath.empty())
            meshArtifactPath = record->artifactPath;
        hasMesh = hasMesh || record->artifactType == ArtifactType::Mesh;
        hasMaterial = hasMaterial || record->artifactType == ArtifactType::Material;
        hasPrefab = hasPrefab ||
            (record->artifactType == ArtifactType::Prefab &&
                record->primarySubAssetKey == record->subAssetKey);
        EXPECT_FALSE(record->artifactPath.empty());
    }
    EXPECT_TRUE(hasMesh);
    EXPECT_TRUE(hasMaterial);
    EXPECT_TRUE(hasPrefab);
    const auto* prefabArtifact = manifest->FindPrimaryArtifact();
    ASSERT_NE(prefabArtifact, nullptr);
    ASSERT_TRUE(prefabArtifact->dependencies);
    const auto meshArtifact = std::find_if(manifest->subAssets.begin(), manifest->subAssets.end(),
        [](const auto& artifact) { return artifact.artifactType == ArtifactType::Mesh; });
    ASSERT_NE(meshArtifact, manifest->subAssets.end());
    EXPECT_TRUE(std::any_of(prefabArtifact->dependencies->begin(), prefabArtifact->dependencies->end(),
        [&](const auto& dependency)
        {
            return dependency.kind == NLS::Core::AssetDependencyKind::ImportedArtifact &&
                dependency.value == meta->id.ToString() && dependency.hashOrVersion == meshArtifact->subAssetKey;
        }));

    ASSERT_FALSE(meshArtifactPath.empty());
    const auto mesh = NLS::Render::LoadMeshArtifact(
        fixture.root / meshArtifactPath);
    ASSERT_TRUE(mesh.has_value());
    EXPECT_EQ(mesh->vertices.size(), 3u);
    EXPECT_EQ(mesh->indices.size(), 3u);
    for (const auto& vertex : mesh->vertices)
    {
        EXPECT_NEAR(vertex.normals[0], 0.0f, 0.01f);
        EXPECT_NEAR(vertex.normals[1], 0.0f, 0.01f);
        EXPECT_NEAR(vertex.normals[2], 1.0f, 0.01f);
    }

    const auto container = ReadArtifactFile(fixture.root / meshArtifactPath, {ArtifactType::Mesh, "mesh"});
    ASSERT_TRUE(container);
    const auto singleMesh = NLS::Render::DecodeMeshArtifactBundle(*container);
    ASSERT_TRUE(singleMesh);
    ASSERT_EQ(singleMesh->lodResources.size(), 1u);
    EXPECT_EQ(singleMesh->lodResources.front().mesh.indices, mesh->indices);

    auto lods = *singleMesh;
    lods.lodResources.push_back({*mesh, 0.25f});
    lods.minLOD = 1u;
    const auto lodPayload = NLS::Render::SerializeMeshArtifactBundle(lods);
    const auto lodContainer = ReadSerializedFile(
        NLS::Core::WriteSerializedFile(container->metadata, lodPayload),
        ArtifactType::Mesh, NLS::Core::ArtifactSchemaVersion(ArtifactType::Mesh));
    ASSERT_TRUE(lodContainer);
    const auto decodedLods = NLS::Render::DecodeMeshArtifactBundle(*lodContainer);
    ASSERT_TRUE(decodedLods);
    EXPECT_EQ(decodedLods->minLOD, 1u);
    ASSERT_EQ(decodedLods->lodResources.size(), 2u);
    EXPECT_FLOAT_EQ(decodedLods->lodResources.back().screenSize, 0.25f);

    std::error_code cleanupError;
    std::filesystem::remove_all(fixture.root, cleanupError);
}

TEST(AssetCompilerTests, CooksShaderLabIntoShaderArtifact)
{
    const auto fixture = MakeCookFixture("shader");
    const auto shaderPath = fixture.assets / "Shaders" / "Simple.shader";
    auto options = MakeOptions(fixture);
    options.engineAssetsRoot = fixture.root / "Template" / "Assets" / "Engine";
    const auto include = options.engineAssetsRoot / "Shaders" / "TestColor.hlsli";
    WriteFile(include, "#define COLOR_SCALE 1.0\n");
    WriteFile(
        shaderPath,
        "Shader \"Test/Simple\"\n"
        "{\n"
        "    Properties { _Color(\"Color\", Color) = (1, 1, 1, 1) }\n"
        "    SubShader\n"
        "    {\n"
        "        Pass\n"
        "        {\n"
        "            Name \"Forward\"\n"
        "            Tags { \"LightMode\" = \"Forward\" }\n"
        "            HLSLPROGRAM\n"
        "            #pragma vertex VSMain\n"
        "            #pragma fragment PSMain\n"
        "            #include \"TestColor.hlsli\"\n"
        "            float4 _Color;\n"
        "            struct Varyings { float4 positionCS : SV_POSITION; };\n"
        "            Varyings VSMain(float3 positionOS : POSITION)\n"
        "            { Varyings output; output.positionCS = float4(positionOS, 1); return output; }\n"
        "            float4 PSMain(Varyings input) : SV_Target0 { return _Color * COLOR_SCALE; }\n"
        "            ENDHLSL\n"
        "        }\n"
        "    }\n"
        "}\n");
    WriteFile(
        shaderPath.string() + ".meta",
        "GUID=" + NLS::Guid::NewDeterministic("cook-shader-simple").ToString() +
            "\nASSET_TYPE=shader\nIMPORTER_ID=shader\nIMPORTER_VERSION=1\n");

    options.pathFilter = "Simple.shader";
    const auto summary = AssetCompiler::CookProject(options);
    ASSERT_TRUE(summary.Succeeded()) << summary.FormatSummary();
    ASSERT_EQ(summary.cooked, 1u) << summary.FormatSummary();

    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(fixture.database));
    const auto meta = AssetMeta::Load(shaderPath.string() + ".meta");
    ASSERT_TRUE(meta.has_value());
    const NLS::Core::ArtifactDatabaseRecord* shaderRecord = nullptr;
    for (const auto* candidate : database.FindBySource(meta->id))
    {
        if (candidate != nullptr &&
            candidate->artifactType == ArtifactType::Shader &&
            candidate->targetPlatform == options.target.artifactPlatform &&
            candidate->primarySubAssetKey == candidate->subAssetKey)
        {
            shaderRecord = candidate;
        }
    }
    ASSERT_NE(shaderRecord, nullptr);
    EXPECT_EQ(shaderRecord->subAssetKey, "shader:Simple");

    const auto artifact = NLS::Render::LoadShaderArtifact(
        fixture.root / shaderRecord->artifactPath);
    ASSERT_TRUE(artifact.has_value());
    EXPECT_EQ(artifact->targetPlatform, options.target.artifactPlatform);
    EXPECT_FALSE(artifact->stages.empty());
    const auto container = ReadArtifactFile(fixture.root / shaderRecord->artifactPath, {ArtifactType::Shader, "shader"});
    ASSERT_TRUE(container);
    const auto decoded = NLS::Render::DecodeShaderArtifact(*container);
    ASSERT_TRUE(decoded);
    EXPECT_TRUE(NLS::Render::HasUsableShaderArtifactStage(*decoded));
    const auto current = AssetCompiler::CookProject(options);
    EXPECT_EQ(current.skipped, 1u) << current.FormatSummary();

    for (const bool removeToolchain : {false, true})
    {
        ASSERT_TRUE(database.Load(fixture.database));
        auto manifest = database.BuildManifestForSource(meta->id, options.target.artifactPlatform);
        ASSERT_TRUE(manifest);
        const auto toolchain = std::find_if(manifest->dependencies.begin(), manifest->dependencies.end(),
            [](const auto& dependency)
            {
                return dependency.kind == NLS::Core::AssetDependencyKind::PostprocessorVersion &&
                    dependency.value == "shader-compiler-toolchain";
            });
        ASSERT_NE(toolchain, manifest->dependencies.end());
        if (removeToolchain)
            manifest->dependencies.erase(toolchain);
        else
            toolchain->hashOrVersion = "stale-toolchain";
        database.UpsertManifest(*manifest, manifest->sourcePath, ArtifactRecordStatus::UpToDate);
        ASSERT_TRUE(database.Save(fixture.database)) << database.GetLastError();
        EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, shaderPath, *meta, *manifest), false);
        const auto rebuilt = AssetCompiler::CookProject(options);
        ASSERT_TRUE(rebuilt.Succeeded()) << rebuilt.FormatSummary();
        EXPECT_EQ(rebuilt.cooked, 1u);
    }

    ASSERT_TRUE(database.Load(fixture.database));
    const auto dxilManifest = database.BuildManifestForSource(meta->id, options.target.artifactPlatform);
    ASSERT_TRUE(dxilManifest);
    auto spirvOptions = options;
    spirvOptions.target.shaderTarget = "spirv";
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(spirvOptions, shaderPath, *meta, *dxilManifest), false);
    const auto spirv = AssetCompiler::CookProject(spirvOptions);
    ASSERT_TRUE(spirv.Succeeded()) << spirv.FormatSummary();
    EXPECT_EQ(spirv.cooked, 1u);
    ASSERT_TRUE(database.Load(fixture.database));
    const auto spirvManifest = database.BuildManifestForSource(meta->id, spirvOptions.target.artifactPlatform);
    ASSERT_TRUE(spirvManifest && spirvManifest->FindPrimaryArtifact());
    const auto spirvArtifact = NLS::Render::LoadShaderArtifact(
        fixture.root / spirvManifest->FindPrimaryArtifact()->artifactPath);
    ASSERT_TRUE(spirvArtifact);
    EXPECT_TRUE(std::all_of(spirvArtifact->stages.begin(), spirvArtifact->stages.end(), [](const auto& stage)
    {
        return stage.targetPlatform == NLS::Render::ShaderTargetPlatform::SPIRV;
    }));
    EXPECT_TRUE(std::any_of(spirvArtifact->reflection.constantBuffers.begin(),
        spirvArtifact->reflection.constantBuffers.end(), [](const auto& buffer)
    {
        return buffer.name == "$Globals" && buffer.bindingSpace == 0u && buffer.bindingIndex == 0u &&
            std::any_of(buffer.members.begin(), buffer.members.end(), [](const auto& member)
            {
                return member.name == "_Color";
            });
    }));
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(options, shaderPath, *meta, *spirvManifest), false);
    auto metalOptions = options;
    metalOptions.target.shaderTarget = "metal";
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(metalOptions, shaderPath, *meta, *dxilManifest), false);
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(metalOptions, shaderPath, *meta, *spirvManifest), true);
#if defined(__APPLE__)
    auto editorOptions = options;
    editorOptions.target.shaderTarget = "editor";
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(editorOptions, shaderPath, *meta, *dxilManifest), false);
    EXPECT_EQ(AssetCompiler::AreCookedInputsCurrent(editorOptions, shaderPath, *meta, *spirvManifest), true);
#endif
    options = spirvOptions;

    WriteFile(include, "#define COLOR_SCALE 0.5\n");
    const auto changed = AssetCompiler::CookProject(options);
    EXPECT_EQ(changed.cooked, 1u) << changed.FormatSummary();
    std::filesystem::remove(include);
    EXPECT_FALSE(AssetCompiler::CookProject(options).Succeeded());

    std::error_code cleanupError;
    std::filesystem::remove_all(fixture.root, cleanupError);
}

TEST(AssetCompilerTests, ShaderGraphTracksShaderFunctionSourceChanges)
{
    using namespace NLS::MaterialCompiler;
    const auto fixture = MakeCookFixture("shader-graph-dependencies");
    auto options = MakeOptions(fixture);
    options.engineAssetsRoot = std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine";
    const auto functionPath = fixture.assets / "Tint.shaderfunc";
    const auto graphPath = fixture.assets / "Graph.shadergraph";
    auto function = CreateDefaultMaterialGraph("Tint function");
    function.function = true;
    function.parameters.clear();
    function.nodes.clear();
    function.outputs.clear();
    function.functionOutputs = {{1, "Tint", MaterialGraphType::Float3}};
    const auto color = AddMaterialGraphNode(function, "Constant", MaterialGraphType::Float3);
    function.nodes.back().value = {0.1f, 0.4f, 0.8f, 0.0f};
    function.outputs["Tint"] = {color, 0};

    auto graph = CreateDefaultMaterialGraph("Function dependency");
    const auto call = AddMaterialGraphNode(graph, "Function", MaterialGraphType::Float3);
    graph.nodes.back().function = {function.id, {}, "Assets/Tint.shaderfunc"};
    graph.outputs["BaseColor"] = {call, 0};
    WriteFile(functionPath, SerializeMaterialGraph(function));
    WriteFile(graphPath, SerializeMaterialGraph(graph));
    const auto graphMeta = AssetMeta::CreateForAsset(graphPath);
    ASSERT_TRUE(graphMeta.Save(NLS::Core::GetAssetMetaPath(graphPath)));
    ASSERT_TRUE(AssetMeta::CreateForAsset(functionPath).Save(NLS::Core::GetAssetMetaPath(functionPath)));

    const auto first = AssetCompiler::CookAssets(options, {graphPath});
    ASSERT_TRUE(first.Succeeded()) << first.FormatSummary();
    ASSERT_EQ(first.cooked, 1u);
    const auto unchanged = AssetCompiler::CookAssets(options, {graphPath});
    ASSERT_TRUE(unchanged.Succeeded()) << unchanged.FormatSummary();
    EXPECT_EQ(unchanged.skipped, 1u);
    function.nodes.back().value[0] = 0.5f;
    WriteFile(functionPath, SerializeMaterialGraph(function));
    const auto changed = AssetCompiler::CookAssets(options, {graphPath});
    ASSERT_TRUE(changed.Succeeded()) << changed.FormatSummary();
    EXPECT_EQ(changed.cooked, 1u);
}

TEST(AssetCompilerTests, CooksEmbeddedGltfTextureIntoMaterialSlot)
{
    const auto fixture = MakeCookFixture("embedded-texture");
    const auto modelPath = fixture.assets / "Models" / "Embedded.gltf";
    const std::string bufferBase64 = "AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIA";
    const std::string imageBase64 =
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAFgwJ/lK3Q6wAAAABJRU5ErkJggg==";
    WriteFile(
        modelPath,
        "{\n"
        "  \"asset\": {\"version\": \"2.0\"},\n"
        "  \"buffers\": [{\"uri\": \"data:application/octet-stream;base64," + bufferBase64 + "\", \"byteLength\": 42}],\n"
        "  \"bufferViews\": [\n"
        "    {\"buffer\":0,\"byteOffset\":0,\"byteLength\":36,\"target\":34962},\n"
        "    {\"buffer\":0,\"byteOffset\":36,\"byteLength\":6,\"target\":34963}\n"
        "  ],\n"
        "  \"accessors\": [\n"
        "    {\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[1,1,0]},\n"
        "    {\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}\n"
        "  ],\n"
        "  \"images\": [{\"uri\": \"data:image/png;base64," + imageBase64 + "\"}],\n"
        "  \"textures\": [{\"source\":0}],\n"
        "  \"materials\": [{\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0},"
        "\"baseColorFactor\":[1,1,1,1],\"metallicFactor\":0,\"roughnessFactor\":1}}],\n"
        "  \"meshes\": [{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"material\":0}]}],\n"
        "  \"nodes\": [{\"mesh\":0}],\n"
        "  \"scenes\": [{\"nodes\":[0]}],\n"
        "  \"scene\": 0\n"
        "}\n");
    WriteFile(
        modelPath.string() + ".meta",
        "GUID=" + NLS::Guid::NewDeterministic("cook-embedded-gltf").ToString() +
            "\nASSET_TYPE=model-scene\nIMPORTER_ID=model\nIMPORTER_VERSION=1\n");

    auto options = MakeOptions(fixture);
    options.pathFilter = "Embedded.gltf";
    const auto summary = AssetCompiler::CookProject(options);
    ASSERT_TRUE(summary.Succeeded()) << summary.FormatSummary();
    ASSERT_EQ(summary.cooked, 1u) << summary.FormatSummary();

    ImportedAssetDB database;
    ASSERT_TRUE(database.Load(fixture.database));
    bool hasEmbeddedTexture = false;
    bool hasMaterialTextureSlot = false;
    for (const auto& record : database.GetRecords())
    {
        if (record.artifactType == ArtifactType::Texture &&
            record.sourcePath.find("Assets/Embedded/") != std::string::npos)
        {
            hasEmbeddedTexture = true;
            const auto texture = NLS::Render::LoadTextureArtifact(
                fixture.root / record.artifactPath);
            ASSERT_TRUE(texture.has_value());
            EXPECT_EQ(texture->width, 1u);
            EXPECT_EQ(texture->height, 1u);
        }
        if (record.artifactType == ArtifactType::Material)
        {
            const auto container = ReadArtifactFile(fixture.root / record.artifactPath, {ArtifactType::Material, "material"});
            ASSERT_TRUE(container);
            NLS::Render::MaterialAsset definition;
            std::string error;
            ASSERT_TRUE(NLS::Render::DecodeMaterialArtifact(container->payload, record.sourceAssetId, definition, error)) << error;
            const auto texture = std::find_if(definition.parameters.begin(), definition.parameters.end(), [](const auto& parameter)
            {
                return parameter.name == "_BaseMap" &&
                    parameter.type == NLS::Render::UniformType::UNIFORM_SAMPLER_2D &&
                    !std::get<std::string>(parameter.GetValue()).empty();
            });
            hasMaterialTextureSlot = texture != definition.parameters.end();
            EXPECT_TRUE(definition.samplerOverrides.contains("sampler_BaseMap"));
        }
    }
    EXPECT_TRUE(hasEmbeddedTexture);
    EXPECT_TRUE(hasMaterialTextureSlot);

    std::error_code cleanupError;
    std::filesystem::remove_all(fixture.root, cleanupError);
}

TEST(AssetCompilerTests, SecondRunSkipsUpToDateAssets)
{
    const auto fixture = MakeCookFixture("incremental");
    const auto options = MakeOptions(fixture);
    const auto first = AssetCompiler::CookProject(options);
    ASSERT_TRUE(first.Succeeded()) << first.FormatSummary();
    EXPECT_EQ(first.cooked, 5u);

    const auto second = AssetCompiler::CookProject(options);
    ASSERT_TRUE(second.Succeeded()) << second.FormatSummary();
    EXPECT_EQ(second.cooked, 0u);
    EXPECT_EQ(second.skipped, 5u);

    // A forced run bypasses the cache.
    CookOptions forced = options;
    forced.force = true;
    const auto third = AssetCompiler::CookProject(forced);
    ASSERT_TRUE(third.Succeeded()) << third.FormatSummary();
    EXPECT_EQ(third.cooked, 5u);

    std::error_code cleanupError;
    std::filesystem::remove_all(fixture.root, cleanupError);
}

TEST(AssetCompilerTests, UnsupportedAssetsAreWarnings)
{
    const auto fixture = MakeCookFixture("unsupported");
    const auto scriptPath = fixture.assets / "Scripts" / "Test.cs";
    WriteFile(scriptPath, "// script");
    WriteFile(
        scriptPath.string() + ".meta",
        "GUID=" + NLS::Guid::NewDeterministic("cook-script").ToString() +
            "\nASSET_TYPE=script\nIMPORTER_ID=script\nIMPORTER_VERSION=1\n");

    const auto summary = AssetCompiler::CookProject(MakeOptions(fixture));
    EXPECT_TRUE(summary.Succeeded()) << summary.FormatSummary();
    EXPECT_EQ(summary.cooked, 5u);
    EXPECT_EQ(summary.unsupported, 1u);
    EXPECT_EQ(summary.WarningCount(), 1u);

    std::error_code cleanupError;
    std::filesystem::remove_all(fixture.root, cleanupError);
}
