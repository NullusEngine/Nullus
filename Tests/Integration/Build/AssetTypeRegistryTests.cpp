#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include "Assets/Asset.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetReference.h"
#include "Assets/AssetTypeRegistry.h"
#include "Animation/AssemblyAnimation.h"
#include "UI/AssemblyUI.h"
#include "VFX/AssemblyVFX.h"
#include "AnimationCompiler/AnimationCompiler.h"
#include "UI/Text/UILocalizationTable.h"
#include "UI/Documents/UIDocument.h"
#include "UI/Documents/VisualTreeAssetCodec.h"
#include "UI/Documents/UIDocumentReference.h"
#include "UI/Styling/UIStyleSheet.h"
#include "VFX/Authoring/VfxAuthoring.h"
#include "VFX/Authoring/VfxLibrary.h"
#include "Json/json.hpp"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Serialize/Serializer.h"
#include "Reflection/Constructor.h"
#include "Reflection/Field.h"
#include "Reflection/RuntimeMetaProperties.h"

namespace
{
using NLS::Core::AssetType;
using NLS::Core::AssetTypeCapability;
using NLS::Core::AssetTypeRegistry;

TEST(AssetTypeRegistryTests, StableIdsRoundTripThroughOneRegistry)
{
    const auto& registry = AssetTypeRegistry::Get();
    for (const auto* descriptor : registry.All())
    {
        ASSERT_NE(descriptor, nullptr);
        EXPECT_FALSE(descriptor->stableId.empty());
        EXPECT_EQ(registry.FindById(descriptor->stableId), descriptor);
        EXPECT_EQ(NLS::Core::AssetTypeFromString(descriptor->stableId), descriptor->type);
        if (descriptor->moduleId == "nullus")
            EXPECT_STREQ(NLS::Core::ToString(descriptor->type), descriptor->stableId.c_str());
        else
            EXPECT_TRUE(descriptor->stableId.starts_with(descriptor->moduleId + ":"));
    }
}

TEST(AssetTypeRegistryTests, BuiltinTypesAreDiscoveredFromAssetClasses)
{
    const auto& registry = AssetTypeRegistry::Get();
    for (int value = static_cast<int>(AssetType::Unknown) + 1;
        value < static_cast<int>(AssetType::Count); ++value)
    {
        const auto* descriptor = registry.Find(static_cast<AssetType>(value));
        ASSERT_NE(descriptor, nullptr) << value;
        ASSERT_TRUE(descriptor->definition) << descriptor->stableId;
        const auto type = NLS::meta::ResolveTypeByKey(descriptor->definition->definitionTypeKey, false);
        EXPECT_EQ(type.GetReflectedBaseKey(), NLS::Core::Asset::StaticMetaTypeKey()) << descriptor->stableId;
    }
}

TEST(AssetTypeRegistryTests, EveryConcreteReflectedAssetHasOneDefinitionBinding)
{
    const auto& registry = AssetTypeRegistry::Get();
    const auto assetType = NLS::meta::ResolveTypeByKey(NLS::Core::Asset::StaticMetaTypeKey(), false);
    ASSERT_TRUE(assetType.IsValid());

    std::set<std::string> registeredIds;
    size_t concreteAssetCount = 0u;
    for (const auto& type : NLS::meta::Type::GetTypes())
    {
        if (!type.IsValid() || type == assetType || !type.DerivesFrom(assetType))
            continue;

        const auto& constructor = type.IsObject() ? type.GetDynamicConstructor() : type.GetConstructor();
        if (!constructor.IsValid())
            continue;

        ++concreteAssetCount;
        const auto* descriptor = registry.FindDefinition(type.GetKey());
        ASSERT_NE(descriptor, nullptr) << type.GetName();
        ASSERT_TRUE(descriptor->definition) << type.GetName();
        EXPECT_EQ(descriptor->definition->definitionTypeKey, type.GetKey()) << type.GetName();
        EXPECT_EQ(registry.FindById(descriptor->stableId), descriptor) << type.GetName();
        EXPECT_TRUE(registeredIds.insert(descriptor->stableId).second)
            << "Multiple concrete asset types use stable ID '" << descriptor->stableId << "'.";
    }

    EXPECT_GT(concreteAssetCount, 0u);
}

TEST(AssetTypeRegistryTests, SourceExtensionsResolveToStableTypes)
{
    const auto& registry = AssetTypeRegistry::Get();
    EXPECT_EQ(
        registry.FindByExtension("Hero.gltf")->type,
        AssetType::ModelScene);
    EXPECT_EQ(
        registry.FindByExtension("Assets/Scenes/Main.objectgraph.json")->type,
        AssetType::Scene);
    EXPECT_EQ(
        registry.FindByExtension("Assets/Input/game.inputactions")->type,
        AssetType::InputActions);
}

TEST(AssetTypeRegistryTests, SharedCompilerCapabilityIsExplicit)
{
    EXPECT_TRUE(NLS::Core::HasAssetTypeCapability(
        AssetType::Texture,
        AssetTypeCapability::SharedCompiler));
    EXPECT_TRUE(NLS::Core::HasAssetTypeCapability(
        AssetType::ModelScene,
        AssetTypeCapability::SharedCompiler));
    EXPECT_TRUE(NLS::Core::HasAssetTypeCapability(
        AssetType::Audio,
        AssetTypeCapability::SharedCompiler));
    EXPECT_TRUE(NLS::Core::HasAssetTypeCapability(
        AssetType::Font,
        AssetTypeCapability::SharedCompiler));
    EXPECT_TRUE(NLS::Core::HasAssetTypeCapability(
        AssetType::VfxSystem,
        AssetTypeCapability::SharedCompiler));
    EXPECT_TRUE(NLS::Core::HasAssetTypeCapability(
        AssetType::Scene,
        AssetTypeCapability::SharedCompiler));
    const auto* material = AssetTypeRegistry::Get().Find(AssetType::Material);
    ASSERT_NE(material, nullptr);
    ASSERT_EQ(material->artifactRoutes.size(), 1u);
    EXPECT_EQ(material->artifactRoutes.front().artifactType, NLS::Core::ArtifactType::Material);
    EXPECT_EQ(material->artifactRoutes.front().loaderId, "material");
}

TEST(AssetTypeRegistryTests, DescribesTheFiveAssetCategories)
{
    const auto& registry = AssetTypeRegistry::Get();
    ASSERT_NE(registry.Find(AssetType::Scene), nullptr);
    ASSERT_NE(registry.Find(AssetType::Texture), nullptr);
    ASSERT_NE(registry.Find(AssetType::Shader), nullptr);
    ASSERT_NE(registry.Find(AssetType::PhysicsShape), nullptr);
    ASSERT_NE(registry.Find(AssetType::Script), nullptr);

    EXPECT_EQ(registry.Find(AssetType::Scene)->category, NLS::Core::AssetCategory::NativeDocument);
    EXPECT_EQ(registry.Find(AssetType::Texture)->category, NLS::Core::AssetCategory::ExternalSource);
    EXPECT_EQ(registry.Find(AssetType::Shader)->category, NLS::Core::AssetCategory::Compiled);
    EXPECT_EQ(registry.Find(AssetType::PhysicsShape)->category, NLS::Core::AssetCategory::Generated);
    EXPECT_EQ(registry.Find(AssetType::Script)->category, NLS::Core::AssetCategory::RuntimeCode);
}

TEST(AssetTypeRegistryTests, AssetTypeIdsNormalizeStableText)
{
    const auto id = NLS::Core::MakeAssetTypeId("Company.Render:Foliage-Prototype");
    EXPECT_EQ(id.value, "company.render:foliage-prototype");
    EXPECT_EQ(NLS::Core::AssetTypeIdFor(AssetType::Material).value, "material");
}

TEST(AssetTypeRegistryTests, StructuredUiAnimationAndVfxTypesExposeDefinitionSchemas)
{
    NLS::UI::AssemblyUI::Initialize();
    NLS::Animation::AssemblyAnimation::Initialize();
    NLS::VFX::AssemblyVFX::Initialize();

    const auto& registry = AssetTypeRegistry::Get();
    for (const auto* descriptor : {
             registry.Find(AssetType::VisualTreeAsset),
             registry.Find(AssetType::UIStyleSheet),
             registry.Find(AssetType::LocalizationTable),
             registry.Find(AssetType::AnimationClip),
             registry.Find(AssetType::AnimationGraph),
             registry.Find(AssetType::BlendSpace),
             registry.Find(AssetType::BoneMask),
             registry.Find(AssetType::VfxSystem),
             registry.Find(AssetType::VfxScript),
             registry.Find(AssetType::VfxEmitter)})
    {
        ASSERT_NE(descriptor, nullptr);
        ASSERT_TRUE(descriptor->definition.has_value()) << descriptor->stableId;
        EXPECT_GE(descriptor->definition->schemaVersion, 1u);
        EXPECT_FALSE(descriptor->definition->schemaId.empty());
        EXPECT_FALSE(descriptor->definition->genericSerializer);
    }
}

TEST(AssetTypeRegistryTests, ReflectedDefinitionsRetainNestedValuesAndCompileDeterministically)
{
    const auto id = NLS::Core::AssetId::New();
    constexpr auto first = R"({"version":1,"locale":"zh","entries":{"items":"{count}","title":"Play"}})";
    constexpr auto reordered = R"({"entries":{"title":"Play","items":"{count}"},"locale":"zh","version":1})";
    std::string error;
    std::vector<uint8_t> bytes, same;
    ASSERT_TRUE(NLS::UI::UILocalizationTable::Compile(first, id, bytes, error)) << error;
    ASSERT_TRUE(NLS::UI::UILocalizationTable::Compile(reordered, id, same, error)) << error;
    ASSERT_EQ(bytes, same);
    const auto table = NLS::UI::UILocalizationTable::LoadFromArtifactPayload(bytes, id);
    ASSERT_TRUE(table);
    EXPECT_EQ(table->GetLocale(), "zh");
    EXPECT_EQ(table->Format("items", {{"count","3"}}), "3");

    NLS::Animation::BlendSpaceAsset blend;
    blend.id = "movement";
    blend.samples.push_back({"walk", 1.25f, -2.5f});
    NLS::Animation::BlendSpaceAsset decoded;
    ASSERT_TRUE(NLS::AnimationCompiler::Deserialize(NLS::AnimationCompiler::Serialize(blend), decoded, error)) << error;
    EXPECT_EQ(decoded.id, blend.id);
    ASSERT_EQ(decoded.samples.size(), 1u);
    EXPECT_EQ(decoded.samples.front().clip, "walk");
    EXPECT_EQ(decoded.samples.front().x, 1.25f);
    EXPECT_EQ(decoded.samples.front().y, -2.5f);
    EXPECT_FALSE(NLS::AnimationCompiler::Deserialize(R"({"samples":[{"clip":"walk","x":"bad"}]})", decoded, error));
    EXPECT_EQ(decoded.samples.front().x, 1.25f);
    NLS::Animation::GraphAsset graph;
    ASSERT_TRUE(NLS::AnimationCompiler::Deserialize(R"({
        "version":1.0,"output":9007199254740993,
        "nodes":[{"id":9007199254740993,"name":"Blend","clip":"walk","weights":[0.25,0.75],"loop":false,
                  "inputs":[9007199254740995],"machine":9007199254740997,"position":[2.5,-3.0]}]
    })", graph, error)) << error;
    EXPECT_EQ(graph.output, UINT64_C(9007199254740993));
    ASSERT_EQ(graph.nodes.size(), 1u);
    EXPECT_FALSE(graph.nodes[0].loop);
    EXPECT_EQ(graph.nodes[0].clip, "walk");
    EXPECT_EQ(graph.nodes[0].weights, (std::vector<float>{0.25f, 0.75f}));
    ASSERT_EQ(graph.nodes[0].inputs.size(), 1u);
    EXPECT_EQ(graph.nodes[0].inputs[0], UINT64_C(9007199254740995));
    EXPECT_EQ(graph.nodes[0].machine, UINT64_C(9007199254740997));
    EXPECT_FLOAT_EQ(graph.nodes[0].position[0], 2.5f);
    const auto serialized = nlohmann::json::parse(NLS::AnimationCompiler::Serialize(graph));
    EXPECT_EQ(serialized.at("nodes")[0].at("id").get<uint64_t>(), graph.output);
    EXPECT_EQ(serialized.at("nodes")[0].at("name"), "Blend");
    EXPECT_EQ(serialized.at("nodes")[0].at("inputs")[0].get<uint64_t>(), UINT64_C(9007199254740995));
    EXPECT_FALSE(NLS::AnimationCompiler::Deserialize(R"({"version":1.5})", graph, error));
}

TEST(AssetTypeRegistryTests, AnimationReferencesAreDiscoveredFromReflectedFields)
{
    namespace Animation = NLS::Animation;
    namespace Core = NLS::Core;
    const auto id = Core::AssetId::New();
    auto graphOwner = NLS::AnimationCompiler::CreateGraph();
    auto& graph = *graphOwner;
    graph.skeleton = id.ToString() + "#skeleton:rig";
    graph.nodes.front().clip = id.ToString() + "#animation:walk";
    graph.nodes.front().blendSpace = "Assets/Locomotion.blendspace";
    graph.nodes.front().mask = "Assets/UpperBody.bonemask";

    Animation::GraphAsset restored;
    std::string error;
    ASSERT_TRUE(NLS::AnimationCompiler::Deserialize(
        NLS::AnimationCompiler::Serialize(graph), restored, error)) << error;
    std::vector<Core::AssetReference> references;
    Core::CollectAssetReferences(NLS::meta::Variant(restored, NLS::meta::variant_policy::NoCopy {}), references);
    std::set<std::string> keys;
    for (const auto& reference : references)
        keys.insert(reference.Key());
    EXPECT_EQ(keys, (std::set<std::string>{id.ToString() + "#skeleton:rig",
        id.ToString() + "#animation:walk", "Assets/Locomotion.blendspace#", "Assets/UpperBody.bonemask#"}));

    Animation::BlendSpaceAsset blend;
    blend.samples.push_back({id.ToString() + "#animation:run", 0.0f, 0.0f});
    Animation::ClipAsset clip;
    clip.source = id.ToString() + "#animation:source";
    Animation::BoneMaskAsset mask;
    mask.skeleton = id.ToString() + "#skeleton:rig";
    references.clear();
    Core::CollectAssetReferences(NLS::meta::Variant(blend, NLS::meta::variant_policy::NoCopy {}), references);
    Core::CollectAssetReferences(NLS::meta::Variant(clip, NLS::meta::variant_policy::NoCopy {}), references);
    Core::CollectAssetReferences(NLS::meta::Variant(mask, NLS::meta::variant_policy::NoCopy {}), references);
    ASSERT_EQ(references.size(), 3u);
    EXPECT_EQ(references[0].subAssetKey, "animation:run");
    EXPECT_EQ(references[1].subAssetKey, "animation:source");
    EXPECT_EQ(references[2].subAssetKey, "skeleton:rig");
}

TEST(AssetTypeRegistryTests, UiCanonicalOutputUsesReflectedFieldsAndKeepsSparseOverrides)
{
    namespace UI = NLS::UI;
    const auto source = R"xml(<?visual-tree-asset version="1"?>
<TextField name="Label" password-mode="true" font-pixel-size="0"
           layout-spacing="-2" layout-grid-columns="0"
           style-opacity="1.25" style-interactive="false"
           nine-slice-left="-2" nine-slice-right="3"
           font-path="Fonts/Regular.ttf" text="Welcome">
  <VisualElement name="Child" />
</TextField>)xml";
    const auto original = UI::UIDocument::LoadFromXml(source);
    ASSERT_TRUE(original);
    const auto canonical = UI::UIDocument::CanonicalizeSource(source);
    ASSERT_TRUE(canonical);
    EXPECT_NE(canonical->find("<ui:TextField"), std::string::npos);
    EXPECT_EQ(canonical->find("\"version\""), std::string::npos);
    UI::UIDocumentAsset documentAsset;
    documentAsset.name = "Main UI";
    ASSERT_TRUE(documentAsset.Read(source, nullptr, -1));
    const auto expectedPayload = NLS::UI::VisualTreeAssetCodec::Encode(*original->GetAsset());
    std::string transferError;
    std::vector<uint8_t> documentPayload;
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::SerializeTransfer(
        documentAsset, NLS::SerializationFormat::JsonText, documentPayload, transferError)) << transferError;
    const auto documentValue = nlohmann::json::parse(documentPayload.begin(), documentPayload.end());
    ASSERT_TRUE(documentValue.is_object());
    EXPECT_EQ(documentValue.at("name"), "Main UI");
    EXPECT_EQ(documentValue.at("source"), expectedPayload);
    for (const auto format : {NLS::SerializationFormat::JsonText, NLS::SerializationFormat::Cbor, NLS::SerializationFormat::Binary})
    {
        std::vector<uint8_t> encoded;
        ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::SerializeTransfer(
            documentAsset, format, encoded, transferError)) << transferError;
        UI::UIDocumentAsset restored;
        ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::DeserializeTransfer(
            restored, format, encoded.data(), encoded.size(), transferError)) << transferError;
        EXPECT_EQ(restored.name, documentAsset.name);
        EXPECT_EQ(restored.Source(), expectedPayload);
    }

    UI::UIDocumentAsset legacyDocument;
    const auto legacyDocumentBytes = nlohmann::json(*canonical).dump();
    EXPECT_FALSE(NLS::Core::AssetDefinitionSerializer::DeserializeTransfer(
        legacyDocument, NLS::SerializationFormat::JsonText,
        reinterpret_cast<const uint8_t*>(legacyDocumentBytes.data()), legacyDocumentBytes.size(), transferError));
    const auto loaded = UI::UIDocument::LoadFromXml(*canonical);
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded->GetDocumentId(), original->GetDocumentId());
    const auto* loadedAsset = loaded->GetAsset();
    ASSERT_NE(loadedAsset, nullptr);
    const auto* loadedRoot = loadedAsset->GetRoot();
    ASSERT_NE(loadedRoot, nullptr);
    const auto& node = *loadedRoot;
    EXPECT_TRUE(node.passwordMode);
    EXPECT_EQ(node.fontPixelSize, 1u);
    EXPECT_EQ(node.text, "Welcome");
    EXPECT_EQ(node.nineSlice.right, 3.0f);
    EXPECT_TRUE(node.style.interactiveSpecified);
    EXPECT_FALSE(node.style.interactive);
    EXPECT_FLOAT_EQ(node.style.opacity, 1.0f);
    EXPECT_EQ(node.layout.gridColumns, 1u);
    EXPECT_EQ(node.font.GetResourcePath(), "Fonts/Regular.ttf");
    EXPECT_EQ(UI::UIDocument::CanonicalizeSource(*canonical), canonical);

    const auto sheet = UI::UIStyleSheet::CanonicalizeSource(
        R"css(.Action:hover { opacity: -1; enabled: false; }
)css");
    ASSERT_TRUE(sheet);
    UI::UIStyleSheetAsset sheetAsset;
    sheetAsset.name = "Default Style";
    ASSERT_TRUE(sheetAsset.Read(*sheet, nullptr));
    std::vector<uint8_t> sheetPayload;
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::SerializeTransfer(
        sheetAsset, NLS::SerializationFormat::JsonText, sheetPayload, transferError)) << transferError;
    const auto sheetValue = nlohmann::json::parse(sheetPayload.begin(), sheetPayload.end());
    ASSERT_TRUE(sheetValue.is_object());
    EXPECT_EQ(sheetValue.at("name"), "Default Style");
    EXPECT_EQ(sheetValue.at("source"), *sheet);
    for (const auto format : {NLS::SerializationFormat::JsonText, NLS::SerializationFormat::Cbor, NLS::SerializationFormat::Binary})
    {
        std::vector<uint8_t> encoded;
        ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::SerializeTransfer(
            sheetAsset, format, encoded, transferError)) << transferError;
        UI::UIStyleSheetAsset restored;
        ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::DeserializeTransfer(
            restored, format, encoded.data(), encoded.size(), transferError)) << transferError;
        EXPECT_EQ(restored.name, sheetAsset.name);
        EXPECT_EQ(restored.Source(), *sheet);
    }

    UI::UIStyleSheetAsset legacySheet;
    const auto legacySheetBytes = nlohmann::json(*sheet).dump();
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::DeserializeTransfer(
        legacySheet, NLS::SerializationFormat::JsonText,
        reinterpret_cast<const uint8_t*>(legacySheetBytes.data()), legacySheetBytes.size(), transferError)) << transferError;
    EXPECT_EQ(legacySheet.Source(), *sheet);
    const auto style = UI::UIStyleSheet::LoadFromUss(*sheet);
    ASSERT_TRUE(style);
    const auto& rule = style->GetRules().front();
    EXPECT_EQ(rule.selector.className, "Action");
    EXPECT_EQ(rule.selector.requiredStateMask, static_cast<uint32_t>(UI::UIStyleState::Hovered));
    EXPECT_EQ(rule.patch.opacity, 0.0f);
    EXPECT_EQ(rule.patch.enabled, false);
    EXPECT_FALSE(rule.patch.visible.has_value());
}

TEST(AssetTypeRegistryTests, UiResourceReferenceTypesExposeReflectedIdentityFields)
{
    namespace UI = NLS::UI;
    UI::AssemblyUI::Initialize();
    EXPECT_EQ(NLS_TYPEOF(UI::UITextureReference).GetFields().size(), 3u);
    EXPECT_EQ(NLS_TYPEOF(UI::UIFontReference).GetFields().size(), 3u);
    EXPECT_EQ(NLS_TYPEOF(UI::UIDocumentReference).GetFields().size(), 2u);
    const auto documentId = NLS::Core::AssetId(NLS::Guid::New());
    UI::UIDocumentReference documentReference(documentId, "Assets\\UI\\Main.ui");
    auto referenceValue = NLS::meta::Variant(documentReference, NLS::meta::variant_policy::NoCopy {});
    const auto referenceFields = NLS::Core::AssetDefinitionSerializer::SerializeFields(referenceValue);
    EXPECT_EQ(referenceFields.at("assetId"), documentId.ToString());
    EXPECT_EQ(referenceFields.at("resourcePath"), "Assets/UI/Main.ui");
    documentReference.Reset();
    NLS::Core::AssetDefinitionSerializer::DeserializeFields(referenceValue, referenceFields);
    EXPECT_EQ(documentReference.GetAssetId(), documentId);
    EXPECT_EQ(documentReference.GetResourcePath(), "Assets/UI/Main.ui");

    constexpr auto source = R"xml(<?visual-tree-asset version="1"?>
<VisualElement name="Root">
  <dependency src="11111111-1111-4111-8111-111111111111" />
  <Image>
    <texture asset-id="22222222-2222-4222-8222-222222222222" sub-asset-key="texture:icon" path="UI/icon.png" />
  </Image>
  <Label>
    <font asset-id="33333333-3333-4333-8333-333333333333" sub-asset-key="font:main" />
  </Label>
</VisualElement>)xml";
    std::vector<NLS::Core::AssetReference> references;
    std::vector<UI::UIDocumentDiagnostic> diagnostics;
    const auto canonical = UI::UIDocument::CanonicalizeSource(source, &diagnostics, -1, &references);
    ASSERT_TRUE(canonical) << (diagnostics.empty() ? "" : diagnostics.front().message);
    ASSERT_EQ(references.size(), 3u);
    EXPECT_TRUE(std::any_of(references.begin(), references.end(), [](const auto& reference)
        { return reference.guid == "22222222-2222-4222-8222-222222222222" &&
            reference.subAssetKey == "texture:icon" && reference.path == "UI/icon.png"; }));
    EXPECT_TRUE(std::any_of(references.begin(), references.end(), [](const auto& reference)
        { return reference.guid == "33333333-3333-4333-8333-333333333333" && reference.subAssetKey == "font:main"; }));
    EXPECT_TRUE(std::any_of(references.begin(), references.end(), [](const auto& reference)
        { return reference.guid == "11111111-1111-4111-8111-111111111111"; }));
    EXPECT_EQ(UI::UIDocument::CanonicalizeSource(*canonical), canonical);
}

TEST(AssetTypeRegistryTests, TypedVfxSourcesRoundTripAuthoredFieldsAndGraphData)
{
    namespace VFX = NLS::VFX;
    const auto root = std::filesystem::path(NLS_ROOT_DIR) / "Templates/VFX/Examples/TypedStages";
    std::string error;
    const auto checkArchive = [](const auto& asset, const std::string& source)
    {
        nlohmann::json payload;
        NLS::Core::AssetDefinitionSerializer::SerializeValue(
            NLS::meta::Variant(asset, NLS::meta::variant_policy::NoCopy{}), payload);
        const auto document = nlohmann::json::parse(source);
        EXPECT_EQ(payload, document);
        std::vector<uint8_t> binary;
        std::string diagnostic;
        ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::SerializeTransfer(
            asset, NLS::SerializationFormat::Binary, binary, diagnostic))
            << diagnostic;
        std::remove_cvref_t<decltype(asset)> restored;
        ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::DeserializeTransfer(
            restored, NLS::SerializationFormat::Binary, binary.data(), binary.size(), diagnostic))
            << diagnostic;
        nlohmann::json roundTrip;
        NLS::Core::AssetDefinitionSerializer::SerializeTransfer(restored, roundTrip);
        EXPECT_EQ(roundTrip, document);
    };
    VFX::System system, copy;
    ASSERT_TRUE(VFX::Load(root / "TypedSystem.vfx", system, error)) << error;
    const auto systemSource = VFX::Serialize(system);
    checkArchive(system, systemSource);
    ASSERT_TRUE(VFX::Deserialize(systemSource, copy, error)) << error;
    EXPECT_EQ(VFX::Serialize(copy), systemSource);
    VFX::ScriptAsset script, scriptCopy;
    ASSERT_TRUE(VFX::LoadScript(root / "IntegerState.vfxscript", script, error)) << error;
    ASSERT_FALSE(script.versions.empty());
    ASSERT_FALSE(script.versions.front().inputs.empty());
    script.versions.front().description = "Typed state settings";
    script.versions.front().inputs.front().metadata.tooltip = "Exact integer default";
    const auto scriptSource = VFX::SerializeScript(script);
    checkArchive(script, scriptSource);
    ASSERT_TRUE(VFX::DeserializeScript(scriptSource, scriptCopy, error)) << error;
    EXPECT_EQ(VFX::SerializeScript(scriptCopy), scriptSource);
    EXPECT_EQ(scriptCopy.versions.front().description, "Typed state settings");
    EXPECT_EQ(scriptCopy.versions.front().inputs.front().metadata.tooltip, "Exact integer default");
    const auto scriptJson = nlohmann::json::parse(scriptSource);
    EXPECT_EQ(scriptJson.at("versions")[0].at("inputs")[0].at("default"), 16777217);
    EXPECT_TRUE(scriptJson.at("versions")[0].at("inputs")[0].contains("static"));
    EXPECT_FALSE(scriptJson.at("versions")[0].at("inputs")[0].contains("isStatic"));
    ASSERT_GE(scriptCopy.versions.front().inputs.size(), 4u);
    EXPECT_TRUE(scriptCopy.versions.front().inputs[3].isStatic);
    EXPECT_TRUE(scriptJson.at("versions")[0].at("inputs")[3].at("static").get<bool>());
    VFX::EmitterSource emitter, emitterCopy;
    ASSERT_TRUE(VFX::LoadEmitterSource(root / "TypedEmitter.vfxemitter", emitter, error)) << error;
    const auto emitterSource = VFX::SerializeEmitterSource(emitter);
    checkArchive(emitter, emitterSource);
    ASSERT_TRUE(VFX::DeserializeEmitterSource(emitterSource, emitterCopy, error)) << error;
    EXPECT_EQ(VFX::SerializeEmitterSource(emitterCopy), emitterSource);

    VFX::SystemAsset settings;
    settings.id = NLS::Guid::New().ToString();
    settings.completion = {true, 0.25};
    VFX::SystemAsset reloaded;
    ASSERT_TRUE(VFX::DeserializeSystem(VFX::SerializeSystem(settings), reloaded, error)) << error;
    EXPECT_EQ(reloaded.completion, settings.completion);
}

TEST(AssetTypeRegistryTests, VfxGeneratedReflectionPreservesOverrideAndEventFields)
{
    namespace VFX = NLS::VFX;
    VFX::AssemblyVFX::Initialize();

    VFX::Emitter::StackOverride stage;
    stage.stack = "stage-id";
    const auto stageFields = NLS::Core::AssetDefinitionSerializer::SerializeFields(
        NLS::meta::Variant(stage, NLS::meta::variant_policy::NoCopy {}));
    EXPECT_EQ(stageFields.at("stack"), "stage-id");

    VFX::EmitterAsset::EventReceiver receiver;
    receiver.sourceEmitter = "source-id";
    receiver.spawnCount = 7;
    const auto fields = NLS::Core::AssetDefinitionSerializer::SerializeFields(
        NLS::meta::Variant(receiver, NLS::meta::variant_policy::NoCopy {}));
    EXPECT_EQ(fields.at("sourceEmitter"), "source-id");
    EXPECT_EQ(fields.at("spawnCount"), 7);
    VFX::EmitterAsset::EventReceiver restored;
    NLS::meta::Variant target(restored, NLS::meta::variant_policy::NoCopy {});
    NLS::Core::AssetDefinitionSerializer::DeserializeFields(target, fields);
    EXPECT_EQ(restored.sourceEmitter, receiver.sourceEmitter);
    EXPECT_EQ(restored.spawnCount, receiver.spawnCount);
}

TEST(AssetTypeRegistryTests, VfxRendererReferencesRoundTripAndCollectExactLocalIds)
{
    namespace VFX = NLS::VFX;
    namespace Core = NLS::Core;
    auto source = VFX::CreateDefaultSystem();
    ASSERT_FALSE(source.emitters.empty());
    auto& emitter = source.emitters.front();
    const auto guid = NLS::Guid::New().ToString();
    constexpr int64_t large = INT64_C(9007199254740993);
    emitter.sprite.texture = {guid, large};
    emitter.sprite.material = {guid, -large};
    emitter.mesh.meshes = {{guid, (std::numeric_limits<int64_t>::max)()}};
    emitter.mesh.materials = {{guid, (std::numeric_limits<int64_t>::min)()}};
    emitter.ribbon.material = {guid, large + 1};
    emitter.ribbon.texture = {guid, -large - 1};

    const auto serialized = VFX::SerializeSystem(source);
    const auto document = nlohmann::json::parse(serialized);
    const auto& encoded = document.at("emitters").at(0);
    EXPECT_EQ(encoded.at("sprite").at("texture").at("localId").get<int64_t>(), large);
    EXPECT_EQ(encoded.at("mesh").at("materials").at(0).at("localId").get<int64_t>(),
        (std::numeric_limits<int64_t>::min)());
    VFX::SystemAsset restored;
    std::string error;
    ASSERT_TRUE(VFX::DeserializeSystem(serialized, restored, error)) << error;
    ASSERT_EQ(restored.emitters.size(), 1u);
    const auto& result = restored.emitters.front();
    EXPECT_EQ(result.sprite.texture.localId, large);
    ASSERT_EQ(result.mesh.meshes.size(), 1u);
    ASSERT_EQ(result.mesh.materials.size(), 1u);
    EXPECT_EQ(result.mesh.meshes.front().localId, (std::numeric_limits<int64_t>::max)());
    EXPECT_EQ(result.mesh.materials.front().localId, (std::numeric_limits<int64_t>::min)());
    EXPECT_EQ(result.ribbon.texture.localId, -large - 1);

    std::vector<Core::AssetReference> references;
    Core::CollectAssetReferences(NLS::meta::Variant(result.sprite, NLS::meta::variant_policy::NoCopy {}), references);
    Core::CollectAssetReferences(NLS::meta::Variant(result.mesh, NLS::meta::variant_policy::NoCopy {}), references);
    Core::CollectAssetReferences(NLS::meta::Variant(result.ribbon, NLS::meta::variant_policy::NoCopy {}), references);
    std::set<int64_t> ids;
    for (const auto& reference : references)
    {
        EXPECT_EQ(reference.guid, guid);
        ids.insert(reference.localId);
    }
    EXPECT_EQ(ids, (std::set<int64_t>{large, -large, (std::numeric_limits<int64_t>::max)(),
        (std::numeric_limits<int64_t>::min)(), large + 1, -large - 1}));

    auto legacy = document;
    auto& mesh = legacy["emitters"][0]["mesh"];
    mesh["asset"] = mesh.at("meshes").at(0);
    mesh.erase("meshes");
    ASSERT_TRUE(VFX::DeserializeSystem(legacy.dump(), restored, error)) << error;
    EXPECT_EQ(restored.emitters.front().mesh.meshes.front().localId, (std::numeric_limits<int64_t>::max)());

    auto invalid = document;
    invalid["emitters"][0]["sprite"]["texture"]["localId"] = (std::numeric_limits<uint64_t>::max)();
    EXPECT_FALSE(VFX::DeserializeSystem(invalid.dump(), restored, error));
}

TEST(AssetTypeRegistryTests, VfxEmitterInheritanceAppliesTypedCollisionOverrides)
{
    namespace VFX = NLS::VFX;
    auto parentOwner = VFX::CreateEmitterSource("Parent"); auto& parent = *parentOwner;
    auto& parentSettings = parent.versions.front().emitter.settings;
    parentSettings.capacity = 128;
    parentSettings.restitution = 0.75f;
    parentSettings.collisionRadius = 0.2f;

    VFX::SourceLibrary library;
    std::string error;
    ASSERT_TRUE(library.Add(parent, {}, error)) << error;

    auto sourceOwner = VFX::CreateSystem(); auto& source = *sourceOwner;
    auto instance = VFX::InstantiateEmitter(parent);
    instance.settings.name = "Child";
    instance.settings.collisionEnabled = true;
    instance.settings.collisionRadius = 0.5f;
    instance.settings.collisionLayers = 0x0Au;
    instance.settingsOverrides = {"collisionEnabled", "collisionRadius", "collisionLayers"};
    source.emitters = {instance};
    const auto sourceValue = nlohmann::json::parse(VFX::Serialize(source));
    VFX::Emitter reflectedEmitter;
    NLS::meta::Variant reflectedEmitterValue(reflectedEmitter, NLS::meta::variant_policy::NoCopy {});
    NLS::Core::AssetDefinitionSerializer::DeserializeFields(
        reflectedEmitterValue, sourceValue.at("emitters").at(0), {"enabled"});
    EXPECT_EQ(reflectedEmitter.settingsOverrides, instance.settingsOverrides);
    VFX::System decoded;
    ASSERT_TRUE(VFX::Deserialize(VFX::Serialize(source), decoded, error)) << error;
    ASSERT_EQ(decoded.emitters.front().settingsOverrides, instance.settingsOverrides);

    VFX::System resolved;
    std::vector<VFX::SourceDependency> dependencies;
    std::vector<VFX::Issue> issues;
    ASSERT_TRUE(library.Resolve(decoded, resolved, dependencies, issues))
        << (issues.empty() ? std::string{} : issues.front().message);
    ASSERT_EQ(resolved.emitters.size(), 1u);
    const auto& settings = resolved.emitters.front().settings;
    EXPECT_EQ(settings.id, instance.settings.id);
    EXPECT_EQ(settings.name, "Child");
    EXPECT_TRUE(settings.collisionEnabled);
    EXPECT_EQ(settings.collisionLayers, 0x0Au);
    EXPECT_FLOAT_EQ(settings.collisionRadius, 0.5f);
    EXPECT_FLOAT_EQ(settings.restitution, 0.75f);
    EXPECT_EQ(settings.capacity, 128u);

    auto& invalid = decoded.emitters.front();
    invalid.settingsOverrides.push_back("collision");
    EXPECT_FALSE(library.Resolve(decoded, resolved, dependencies, issues));
    ASSERT_FALSE(issues.empty());
    EXPECT_NE(issues.front().message.find("Unknown or duplicate emitter setting override"), std::string::npos);
    EXPECT_FLOAT_EQ(resolved.emitters.front().settings.collisionRadius, 0.5f);
}
}
