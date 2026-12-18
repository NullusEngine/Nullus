#include "UI/Documents/XmlSyntaxTree.h"
#include "UI/Events/FocusController.h"
#include "UI/Events/FocusManager.h"
#include "UI/Events/UIInputRouter.h"
#include "UI/Documents/UIDocument.h"
#include "UI/Documents/UIElementFactory.h"
#include "UI/Documents/VisualTreeAsset.h"
#include "UI/Documents/NxmlWriter.h"
#include "UI/Documents/VisualTreeAssetCodec.h"
#include "UI/Styling/NSSParser.h"
#include "Core/Assets/SerializedFile.h"
#include "Core/Assets/ArtifactManifest.h"
#include "UI/Controls/Image.h"
#include "UI/Controls/TextField.h"
#include "UI/Controls/IdFields.h"
#include "UI/Controls/Toggle.h"
#include "UI/Controls/Slider.h"
#include "UI/Controls/ProgressBar.h"
#include "UI/Controls/TemplateContainer.h"
#include "UI/Controls/Mask.h"
#include "UI/Controls/RectMask2D.h"
#include "UI/Controls/VectorImage.h"
#include "UI/Rendering/UIVectorPath.h"
#include "UI/Dev/NxmlProbeControl.h"
#include "UI/Documents/NxmlTypeRegistry.h"
#include "Reflection/Field.h"
#include "Reflection/Type.h"

#include <gtest/gtest.h>

#include <algorithm>

#include <filesystem>
#include <fstream>

using namespace NLS::UI;

TEST(XmlSyntaxTreeTests, ParsesElementsAttributesTextAndEntities)
{
    std::vector<XmlDiagnostic> diagnostics;
    const auto document = XmlSyntaxTree::Parse(R"(<?xml version="1.0"?>
<VisualElement name="root" class="panel">
  <Label text="A &amp; B" />
</VisualElement>)",
                                               &diagnostics);
    ASSERT_TRUE(document.has_value());
    ASSERT_TRUE(diagnostics.empty());
    ASSERT_NE(document->GetRoot(), nullptr);
    const auto& root = *document->GetRoot();
    EXPECT_EQ(root.name, "VisualElement");
    ASSERT_NE(root.FindAttribute("name"), nullptr);
    EXPECT_EQ(*root.FindAttribute("name"), "root");
    ASSERT_EQ(root.children.size(), 1u);
    EXPECT_EQ(root.children[0].name, "Label");
    EXPECT_EQ(*root.children[0].FindAttribute("text"), "A & B");
}

TEST(XmlSyntaxTreeTests, ReportsMismatchedClosingTag)
{
    std::vector<XmlDiagnostic> diagnostics;
    EXPECT_FALSE(XmlSyntaxTree::Parse("<A><B></A></B>", &diagnostics).has_value());
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.front().message.find("does not match"), std::string::npos);
}

TEST(XmlSyntaxTreeTests, RoundTripsThroughTheWriter)
{
    XmlNode root;
    root.name = "VisualElement";
    root.attributes.push_back({ "name", "root" });
    XmlNode child;
    child.name = "Label";
    child.attributes.push_back({ "text", "A & B" });
    root.children.push_back(child);
    const std::string written = XmlSyntaxTree::Write(root);
    std::vector<XmlDiagnostic> diagnostics;
    const auto parsed = XmlSyntaxTree::Parse(written, &diagnostics);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->GetRoot()->children.front().attributes.front().value, "A & B");
}

TEST(XmlSyntaxTreeTests, LoadsUiDocumentFromMarkup)
{
    const std::string xml = R"(<?xml version="1.0" encoding="utf-8"?>
<?visual-tree-asset version="1"?>
<VisualElement name="root" layout-mode="Stack" layout-direction="Vertical" layout-spacing="4">
  <Label text="Hello" style-opacity="0.5" />
</VisualElement>)";
    std::vector<UIDocumentDiagnostic> diagnostics;
    const auto document = UIDocument::LoadFromXml(xml, &diagnostics);
    ASSERT_TRUE(document.has_value());
    EXPECT_TRUE(diagnostics.empty());
    const auto& root = document->GetRootAsset();
    EXPECT_EQ(root.type, UIElementType::Panel);
    EXPECT_EQ(root.name, "root");
    EXPECT_FLOAT_EQ(root.layout.spacing, 4.0f);
    ASSERT_EQ(root.children.size(), 1u);
    EXPECT_EQ(root.children[0]->type, UIElementType::Text);
    EXPECT_EQ(root.children[0]->text, "Hello");

    auto canonical = UIDocument::CanonicalizeSource(xml, &diagnostics);
    ASSERT_TRUE(canonical.has_value());
    EXPECT_NE(canonical->find("<?xml"), std::string::npos);
    EXPECT_NE(canonical->find("<?visual-tree-asset"), std::string::npos);
    EXPECT_NE(canonical->find("<ui:VisualElement"), std::string::npos);

    const auto reloaded = UIDocument::LoadFromXml(*canonical, &diagnostics);
    ASSERT_TRUE(reloaded.has_value());
    EXPECT_EQ(reloaded->GetRootAsset().children.size(), 1u);
}

TEST(XmlSyntaxTreeTests, RejectsLegacyJsonDocumentSource)
{
    const std::string json = R"({"version":1,"documentId":"44444444-4444-4444-8444-444444444444","root":{"type":"Text","name":"root","text":"legacy"}})";
    std::vector<UIDocumentDiagnostic> diagnostics;
    EXPECT_FALSE(UIDocument::LoadFromSource(json, &diagnostics).has_value());
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.front().message.find("XML"), std::string::npos);
    diagnostics.clear();
    EXPECT_FALSE(UIDocument::CanonicalizeSource(json, &diagnostics).has_value());
    EXPECT_FALSE(diagnostics.empty());

    const auto path = std::filesystem::temp_directory_path() / "nullus-legacy-json-document.nxml";
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(output);
        output << json;
    }
    diagnostics.clear();
    EXPECT_FALSE(UIDocument::LoadFromFile(path, &diagnostics).has_value());
    EXPECT_FALSE(diagnostics.empty());
    std::filesystem::remove(path);
}

TEST(XmlSyntaxTreeTests, ReportsInvalidUiMarkup)
{
    std::vector<UIDocumentDiagnostic> diagnostics;
    EXPECT_FALSE(UIDocument::LoadFromXml("<VisualElement><Label></VisualElement>", &diagnostics).has_value());
}

TEST(XmlSyntaxTreeTests, XmlAttributesMapLayoutAndStyleFields)
{
    const std::string xml = R"(<VisualElement name="root" style-background-color="#FF0000FF" layout-size="100,50">
  <Button text="Run" node-guid="00000000-0000-0000-0000-000000000001" />
</VisualElement>)";
    std::vector<UIDocumentDiagnostic> diagnostics;
    const auto document = UIDocument::LoadFromXml(xml, &diagnostics);
    ASSERT_TRUE(document.has_value());
    const auto& root = document->GetRootAsset();
    EXPECT_NEAR(root.style.backgroundColor.r, 1.0f, 0.001f);
    EXPECT_FLOAT_EQ(root.layout.size.x, 100.0f);
    EXPECT_FLOAT_EQ(root.layout.size.y, 50.0f);
    ASSERT_EQ(root.children.size(), 1u);
    EXPECT_EQ(root.children[0]->type, UIElementType::Button);
}

TEST(XmlSyntaxTreeTests, ExpandsExternalTemplateFiles)
{
    const auto directory = std::filesystem::current_path() / "tmp" / "nullus-ui-xml-template";
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    {
        std::ofstream card(directory / "card.xml", std::ios::binary);
        card << R"xml(<Button name="CardButton" text="Card" />)xml";
    }
    {
        std::ofstream main(directory / "main.xml", std::ios::binary);
        main << R"xml(<?visual-tree-asset version="1"?>
<VisualElement name="Root">
  <template src="card.xml" name="Card" />
</VisualElement>)xml";
    }

    std::vector<UIDocumentDiagnostic> diagnostics;
    const auto document = UIDocument::LoadFromFile(directory / "main.xml", &diagnostics);
    ASSERT_TRUE(document.has_value());
    EXPECT_TRUE(diagnostics.empty());
    const auto& root = document->GetRootAsset();
    ASSERT_EQ(root.children.size(), 1u);
    EXPECT_EQ(root.children[0]->xmlType, "TemplateContainer");
    EXPECT_TRUE(root.children[0]->name.empty());
    ASSERT_EQ(root.children[0]->children.size(), 1u);
    EXPECT_EQ(root.children[0]->children[0]->name, "Card");
    EXPECT_EQ(root.children[0]->children[0]->type, UIElementType::Button);
    EXPECT_EQ(root.children[0]->children[0]->text, "Card");
    EXPECT_FALSE(document->GetDependencies().empty());
    std::filesystem::remove_all(directory);
}

TEST(XmlSyntaxTreeTests, StyleSourcesAreRecordedAsDependencies)
{
    const std::string xml = R"xml(<VisualElement>
  <style src="panel.nss" />
  <Label text="Styled" />
</VisualElement>)xml";
    std::vector<UIDocumentDiagnostic> diagnostics;
    const auto document = UIDocument::LoadFromXml(xml, &diagnostics);
    ASSERT_TRUE(document.has_value());
    ASSERT_EQ(document->GetDependencies().size(), 1u);
    EXPECT_EQ(document->GetDependencies().front(), "panel.nss");
}

TEST(XmlSyntaxTreeTests, LiveDocumentRecomputesClassAndStateVariablesBeforeLayout)
{
    const auto source = UIDocument::LoadFromXml(R"(<VisualElement><Button name="action"/></VisualElement>)");
    const auto theme = NSSParser::Parse(":root { --alpha: 0.7; } .dim { --alpha: 0.4; }");
    const auto rules = NSSParser::Parse("Button { opacity: var(--alpha); } Button:hover { --alpha: 0.9; }");
    ASSERT_TRUE(source);
    ASSERT_TRUE(theme);
    ASSERT_TRUE(rules);
    const auto document = source->CloneWithStyleSheets(
        {std::make_shared<UIStyleSheet>(*theme), std::make_shared<UIStyleSheet>(*rules)});
    auto instance = document.Instantiate();
    ASSERT_TRUE(instance);
    auto* button = instance->GetElementByName("action");
    ASSERT_NE(button, nullptr);
    EXPECT_FLOAT_EQ(button->GetStyle().opacity, 0.7f);
    instance->GetRoot()->AddClass("dim");
    instance->UpdateLayout({640, 480});
    EXPECT_FLOAT_EQ(button->GetStyle().opacity, 0.4f);
    button->SetHovered(true);
    instance->UpdateLayout({640, 480});
    EXPECT_FLOAT_EQ(button->GetStyle().opacity, 0.9f);
    button->SetHovered(false);
    instance->GetRoot()->RemoveClass("dim");
    instance->UpdateLayout({640, 480});
    EXPECT_FLOAT_EQ(button->GetStyle().opacity, 0.7f);
    ASSERT_TRUE(instance->Reload(*source));
    EXPECT_FLOAT_EQ(instance->GetElementByName("action")->GetStyle().opacity, 1.0f);
}

TEST(XmlSyntaxTreeTests, ImportedSheetsUseOwnerPathsAndPreserveSpecificityAndVariables)
{
    const auto root = std::filesystem::temp_directory_path() / NLS::Guid::New().ToString();
    std::filesystem::create_directories(root / "parts");
    std::ofstream(root / "tokens.nss") << ":root { --fade: 0.4; } #title { opacity: var(--fade); }";
    std::ofstream(root / "parts" / "controls.nss") << R"(@import url("../tokens.nss"); Label { color: #f08; })";
    std::ofstream(root / "theme.nss") << R"(/* imports */ @import "parts/controls.nss";
        Label { color: rgba(255, 128, 0, 0.5); opacity: 0.8; })";
    std::ofstream(root / "page.nxml") << R"(<VisualElement><Style src="theme.nss"/><Label name="title"/></VisualElement>)";
    std::vector<UIDocumentDiagnostic> diagnostics;
    auto document = UIDocument::LoadFromFile(root / "page.nxml", &diagnostics);
    ASSERT_TRUE(document) << (diagnostics.empty() ? "" : diagnostics.front().message);
    auto instance = document->Instantiate();
    ASSERT_TRUE(instance);
    const auto* label = instance->GetElementByName("title");
    ASSERT_NE(label, nullptr);
    EXPECT_FLOAT_EQ(label->GetStyle().opacity, 0.4f);
    EXPECT_NEAR(label->GetStyle().color.g, 128.0f / 255.0f, 0.001f);
    EXPECT_FLOAT_EQ(label->GetStyle().color.a, 0.5f);
    std::ofstream(root / "tokens.nss") << R"(@import "theme.nss";)";
    diagnostics.clear();
    EXPECT_FALSE(UIDocument::LoadFromFile(root / "page.nxml", &diagnostics));
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.front().message.find("cyclic"), std::string::npos);
    std::ofstream(root / "tokens.nss") << "/* unclosed";
    diagnostics.clear();
    EXPECT_FALSE(UIDocument::LoadFromFile(root / "page.nxml", &diagnostics));
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.front().path.find("tokens.nss:1:1"), std::string::npos);
    std::filesystem::remove_all(root);
}

TEST(XmlSyntaxTreeTests, BoxShadowSurvivesTextAndArtifactRoundTrips)
{
    const auto tree = NxmlImporter::Import(R"xml(<VisualElement name="card" style-box-shadow="0 3px 2px -1 #00000066" />)xml");
    ASSERT_TRUE(tree);
    const auto saved = NxmlImporter::Import(NxmlWriter::Write(*tree));
    ASSERT_TRUE(saved);
    const auto cooked = VisualTreeAssetCodec::Decode(VisualTreeAssetCodec::Encode(*saved));
    ASSERT_TRUE(cooked);
    ASSERT_NE(cooked->GetRoot(), nullptr);
    const auto& shadow = cooked->GetRoot()->style.boxShadow;
    EXPECT_FLOAT_EQ(shadow.offset.y, 3.0f);
    EXPECT_FLOAT_EQ(shadow.blur, 2.0f);
    EXPECT_FLOAT_EQ(shadow.spread, -1.0f);
    EXPECT_FLOAT_EQ(shadow.color.a, 0.4f);
}

TEST(XmlSyntaxTreeTests, InlineNssOverridesSheetsAndSurvivesSourceAndArtifactRoundTrip)
{
    const auto tree = NxmlImporter::Import(R"xml(
<VisualElement style="--alpha: 0.45; flex-direction: row">
  <Button name="save" style="width: 50%; opacity: var(--alpha); background-color: #0f08;" />
  <Button name="other" />
</VisualElement>)xml");
    ASSERT_TRUE(tree);
    const auto saved = NxmlImporter::Import(NxmlWriter::Write(*tree));
    ASSERT_TRUE(saved);
    const auto cooked = VisualTreeAssetCodec::Decode(VisualTreeAssetCodec::Encode(*saved));
    ASSERT_TRUE(cooked);
    const auto sheet = NSSParser::Parse(
        ":root { --alpha: 0.1; } #save { width: 10px; opacity: 0.2; } #save:hover { opacity: 0.8; }"
        "#other { opacity: var(--alpha); }");
    ASSERT_TRUE(sheet);
    for (const auto* source : {&*tree, &*saved, &*cooked})
    {
        const auto root = source->Instantiate();
        ASSERT_TRUE(root);
        auto* save = root->FindByName("save");
        ASSERT_NE(save, nullptr);
        EXPECT_FLOAT_EQ(save->GetStyle().opacity, 0.45f);
        EXPECT_EQ(save->GetLayout().lengthUnits.width, UILengthUnit::Percent);
        EXPECT_FLOAT_EQ(sheet->Resolve(*save).opacity, 0.45f);
        EXPECT_FLOAT_EQ(sheet->ResolveLayout(*save).size.x, 50);
        save->SetHovered(true);
        sheet->Apply(*root);
        EXPECT_FLOAT_EQ(save->GetStyle().opacity, 0.45f);
        EXPECT_FLOAT_EQ(save->GetStyle().backgroundColor.a, 136.0f / 255.0f);
        EXPECT_FLOAT_EQ(root->FindByName("other")->GetStyle().opacity, 0.45f);
    }
    const auto document = UIDocument::LoadFromXml(NxmlWriter::Write(*tree));
    ASSERT_TRUE(document);
    const auto instance = document->CloneWithStyleSheets({std::make_shared<UIStyleSheet>(*sheet)}).Instantiate();
    ASSERT_TRUE(instance);
    instance->UpdateLayout({240, 100});
    auto* save = instance->GetElementByName("save");
    ASSERT_NE(save, nullptr);
    EXPECT_FLOAT_EQ(save->GetLayoutRect().width, 120);
    save->SetInlineStyleRule(nullptr);
    instance->UpdateLayout({240, 100});
    EXPECT_FLOAT_EQ(save->GetLayoutRect().width, 10);
    EXPECT_FLOAT_EQ(save->GetStyle().opacity, 0.2f);
}

TEST(XmlSyntaxTreeTests, InlineOnlyDocumentReactsToRuleReplacementAndRemoval)
{
    const auto document = UIDocument::LoadFromXml(R"xml(
<VisualElement style="--alpha: 0.45"><Button name="save" style="opacity: var(--alpha, 0.7); width: 50%"/></VisualElement>)xml");
    ASSERT_TRUE(document);
    auto instance = document->Instantiate();
    ASSERT_TRUE(instance);
    auto* button = instance->GetElementByName("save");
    ASSERT_NE(button, nullptr);
    instance->UpdateLayout({240, 100});
    EXPECT_FLOAT_EQ(button->GetStyle().opacity, 0.45f);
    EXPECT_FLOAT_EQ(button->GetLayoutRect().width, 120.0f);
    auto replacement = NSSParser::ParseInline("--alpha: 0.25;");
    ASSERT_TRUE(replacement);
    instance->GetRoot()->SetInlineStyleRule(std::make_shared<UIStyleRule>(std::move(*replacement)));
    instance->UpdateLayout({240, 100});
    EXPECT_FLOAT_EQ(button->GetStyle().opacity, 0.25f);
    instance->GetRoot()->SetInlineStyleRule(nullptr);
    instance->UpdateLayout({240, 100});
    EXPECT_FLOAT_EQ(button->GetStyle().opacity, 0.7f);
    button->SetInlineStyleRule(nullptr);
    instance->UpdateLayout({240, 100});
    EXPECT_FLOAT_EQ(button->GetStyle().opacity, 1.0f);
    EXPECT_EQ(button->GetLayout().lengthUnits.width, UILengthUnit::Unspecified);
}

TEST(XmlSyntaxTreeTests, InlineNssRejectsSelectorsAndInvalidDimensions)
{
    for (const auto* xml : {R"(<Button style="width: 3pp;"/>)",
                            R"(<Button style="color: red; } .escape { color: blue;"/>)",
                            R"(<Button style="unknown-name: 2;"/>)"})
    {
        std::vector<NxmlImportDiagnostic> diagnostics;
        EXPECT_FALSE(NxmlImporter::Import(xml, &diagnostics));
        ASSERT_FALSE(diagnostics.empty());
        EXPECT_NE(diagnostics.front().path.find("style"), std::string::npos);
    }
}

TEST(XmlSyntaxTreeTests, NssDimensionsKeepUnitsAcrossSerializationAndViewportChanges)
{
    const auto canonical = UIStyleSheet::CanonicalizeSource(R"(
        VisualElement { flex-direction: column; }
        #card { width: 50%; max-width: 140px; height: 25%; }
        #card:hover { width: 0px; }
        #card.expanded { width: 100%; max-width: none; }
        #card.automatic { width: auto; flex-basis: auto; }
    )");
    ASSERT_TRUE(canonical);
    EXPECT_NE(canonical->find("50%"), std::string::npos);
    EXPECT_NE(canonical->find("max-width: none"), std::string::npos);
    EXPECT_EQ(UIStyleSheet::CanonicalizeSource(*canonical), canonical);
    const auto sheet = NSSParser::Parse(*canonical);
    const auto tree = UIDocument::LoadFromXml(R"(<VisualElement><VisualElement name="card"/></VisualElement>)");
    ASSERT_TRUE(sheet);
    ASSERT_TRUE(tree);
    auto instance = tree->CloneWithStyleSheets({std::make_shared<UIStyleSheet>(*sheet)}).Instantiate();
    ASSERT_TRUE(instance);
    auto* item = instance->GetElementByName("card");
    ASSERT_NE(item, nullptr);
    instance->UpdateLayout({200, 160});
    EXPECT_FLOAT_EQ(item->GetLayoutRect().width, 100);
    EXPECT_FLOAT_EQ(item->GetLayoutRect().height, 40);
    instance->UpdateLayout({400, 240});
    EXPECT_FLOAT_EQ(item->GetLayoutRect().width, 140);
    EXPECT_FLOAT_EQ(item->GetLayoutRect().height, 60);
    item->SetHovered(true);
    instance->UpdateLayout({400, 240});
    EXPECT_FLOAT_EQ(item->GetLayoutRect().width, 0);
    item->SetHovered(false);
    item->AddClass("expanded");
    instance->UpdateLayout({400, 240});
    EXPECT_FLOAT_EQ(item->GetLayoutRect().width, 400);
    item->RemoveClass("expanded");
    item->AddClass("automatic");
    instance->UpdateLayout({400, 240});
    EXPECT_EQ(item->GetLayout().lengthUnits.width, UILengthUnit::Auto);
    EXPECT_EQ(item->GetLayout().lengthUnits.flexBasis, UILengthUnit::Auto);
    item->RemoveClass("automatic");
    instance->UpdateLayout({200, 160});
    EXPECT_FLOAT_EQ(item->GetLayoutRect().width, 100);
}

TEST(XmlSyntaxTreeTests, FlexBasisAndSizeConstraintsPreservePercentages)
{
    const auto source = UIStyleSheet::CanonicalizeSource(
        ".item { flex: 0 1 30%; min-width: 20%; max-height: 50%; }");
    ASSERT_TRUE(source);
    auto parsed = NSSParser::Parse(*source);
    ASSERT_TRUE(parsed);
    UIElement element(UIElementType::Panel, "target");
    element.AddClass("item");
    const auto layout = parsed->ResolveLayout(element);
    EXPECT_EQ(layout.lengthUnits.flexBasis, UILengthUnit::Percent);
    EXPECT_EQ(layout.lengthUnits.minWidth, UILengthUnit::Percent);
    EXPECT_EQ(layout.lengthUnits.maxHeight, UILengthUnit::Percent);
    EXPECT_FLOAT_EQ(layout.flexBasis, 30);
    EXPECT_FLOAT_EQ(layout.minSize.x, 20);
    EXPECT_FLOAT_EQ(layout.maxSize.y, 50);
    EXPECT_FALSE(UIStyleSheet::CanonicalizeSource(".item { height: 8%%; }"));
    EXPECT_FALSE(UIStyleSheet::CanonicalizeSource(".item { width: -10%; }"));
}

TEST(XmlSyntaxTreeTests, InvalidJsonStyleCannotCookAsAnEmptySheet)
{
    const auto json = R"json({
        "version": 1,
        "rules": [{ "selector": { "type": "Button" }, "style": { "opacity": 0.75 } }]
    })json";
    std::vector<UIStyleDiagnostic> diagnostics;
    EXPECT_FALSE(UIStyleSheet::CanonicalizeSource(json, &diagnostics));
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_TRUE(diagnostics.front().error);
}

TEST(XmlSyntaxTreeTests, NssQuotedDelimitersAndStrictDiagnostics)
{
    const auto sheet = NSSParser::Parse(R"css(Image { background-image: url("ui/a;}/*b*/.png"); opacity: 0.4; })css");
    ASSERT_TRUE(sheet);
    ASSERT_EQ(sheet->GetRules().size(), 1u);
    EXPECT_EQ(sheet->GetRules()[0].patch.backgroundImagePath.value_or(""), "ui/a;}/*b*/.png");
    EXPECT_FLOAT_EQ(sheet->GetRules()[0].patch.opacity.value_or(0), 0.4f);
    for (const auto* invalid : {"Button { opacity: nan; }", "Button { opacity: 0.4; } garbage", "Button { color: #GGG; }", "Button { color: rgb(1,2); }", "Button { color: var(--oops; }"})
    {
        std::vector<UIStyleDiagnostic> errors;
        EXPECT_FALSE(UIStyleSheet::CanonicalizeSource(invalid, &errors)) << invalid;
        EXPECT_FALSE(errors.empty());
    }
}

TEST(XmlSyntaxTreeTests, AppliesReferencedStyleSheets)
{
    const auto directory = std::filesystem::current_path() / "tmp" / "nullus-ui-xml-style";
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    {
        std::ofstream style(directory / "panel.nss", std::ios::binary);
        style << "Button { opacity: 0.4; }\n";
    }
    {
        std::ofstream main(directory / "main.ui", std::ios::binary);
        main << R"xml(<?visual-tree-asset version="1"?>
<VisualElement>
  <style src="panel.nss" />
  <Button name="Action" />
</VisualElement>)xml";
    }

    std::vector<UIDocumentDiagnostic> diagnostics;
    const auto document = UIDocument::LoadFromFile(directory / "main.ui", &diagnostics);
    ASSERT_TRUE(document.has_value());
    EXPECT_TRUE(diagnostics.empty());
    ASSERT_EQ(document->GetStyleSheets().size(), 1u);
    const auto instance = document->Instantiate();
    ASSERT_NE(instance, nullptr);
    auto* action = instance->GetElementByName("Action");
    ASSERT_NE(action, nullptr);
    EXPECT_NEAR(action->GetStyle().opacity, 0.4f, 0.01f);
    std::filesystem::remove_all(directory);
}

TEST(XmlSyntaxTreeTests, LoadsNxmlDocumentWrapper)
{
    const std::string nxml = R"xml(<?xml version="1.0" encoding="utf-8"?>
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement name="Root" layout-size="320,80">
    <ui:Label name="Label" text="Hello" />
  </ui:VisualElement>
</NXML>)xml";
    std::vector<UIDocumentDiagnostic> diagnostics;
    const auto document = UIDocument::LoadFromXml(nxml, &diagnostics);
    ASSERT_TRUE(document.has_value());
    EXPECT_TRUE(diagnostics.empty());
    EXPECT_EQ(document->GetRootAsset().name, "Root");
    ASSERT_EQ(document->GetRootAsset().children.size(), 1u);
    EXPECT_EQ(document->GetRootAsset().children[0]->text, "Hello");
    const auto canonical = UIDocument::CanonicalizeSource(nxml, &diagnostics);
    ASSERT_TRUE(canonical.has_value());
    EXPECT_NE(canonical->find("<NXML"), std::string::npos);
    EXPECT_NE(canonical->find("xmlns:ui=\"nullus:ui\""), std::string::npos);
}

TEST(XmlSyntaxTreeTests, ValidatesNxmlElementsAndAttributes)
{
    std::vector<UIDocumentDiagnostic> diagnostics;
    const auto invalidElement = UIDocument::LoadFromXml(R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement>
    <ui:NotAControl />
  </ui:VisualElement>
</NXML>)xml", &diagnostics);
    EXPECT_FALSE(invalidElement.has_value());
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.front().message.find("unknown NXML element"), std::string::npos);

    diagnostics.clear();
    const auto invalidAttribute = UIDocument::LoadFromXml(R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:Button unknown-attribute="value" />
</NXML>)xml", &diagnostics);
    EXPECT_FALSE(invalidAttribute.has_value());
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.front().message.find("unknown NXML attribute"), std::string::npos);
}

TEST(XmlSyntaxTreeTests, TabOrderSurvivesSourceAndArtifactRoundTrips)
{
    const auto tree = NxmlImporter::Import(R"(
<VisualElement>
  <Button name="auto" />
  <Button name="last" tabindex="9" />
  <Button name="direct" tabindex="-1" />
  <Button name="off" focusable="false" tabindex="1" />
  <VisualElement enabled="false"><Button name="disabled" tabindex="1" /></VisualElement>
  <Button name="first" tabindex="2" />
  <Button name="tie" tabindex="2" />
</VisualElement>)");
    ASSERT_TRUE(tree);
    const auto saved = NxmlImporter::Import(NxmlWriter::Write(*tree));
    ASSERT_TRUE(saved);
    const auto cooked = VisualTreeAssetCodec::Decode(VisualTreeAssetCodec::Encode(*saved));
    ASSERT_TRUE(cooked);
    for (const auto* source : {&*tree, &*saved, &*cooked})
    {
        auto root = source->Instantiate();
        ASSERT_TRUE(root);
        UIInputRouter input;
        input.SetRoot(root.get());
        for (const auto* name : {"first", "tie", "last", "auto", "first"})
        {
            ASSERT_TRUE(input.Navigate(UIFocusDirection::Next));
            EXPECT_EQ(input.GetFocusedElement(), root->FindByName(name));
        }
        ASSERT_TRUE(input.Navigate(UIFocusDirection::Previous));
        EXPECT_EQ(input.GetFocusedElement(), root->FindByName("auto"));
        FocusController controller;
        ASSERT_TRUE(controller.SetFocused(root->FindByName("direct")));
        controller.Validate(*root);
        EXPECT_EQ(controller.GetFocused(), root->FindByName("direct"));
        ASSERT_TRUE(controller.FocusNext(*root));
        EXPECT_EQ(controller.GetFocused(), root->FindByName("first"));
        FocusManager manager;
        ASSERT_TRUE(manager.FocusPrevious(*root));
        EXPECT_EQ(manager.GetFocused(), root->FindByName("auto"));
    }
    std::vector<NxmlImportDiagnostic> diagnostics;
    EXPECT_FALSE(NxmlImporter::Import(R"(<Button tabindex="1x"/>)", &diagnostics));
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.front().path.find("tabindex"), std::string::npos);
}

TEST(XmlSyntaxTreeTests, MapsStandardNxmlElementAttributes)
{
    const std::string nxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement name="Root">
    <ui:Button name="Action" text="Run" focusable="true"
              picking-mode="Ignore" tooltip="Runs the action"
              tabindex="3" enabled="false" visible="false" />
  </ui:VisualElement>
</NXML>)xml";
    std::vector<UIDocumentDiagnostic> diagnostics;
    const auto document = UIDocument::LoadFromXml(nxml, &diagnostics);
    ASSERT_TRUE(document.has_value());
    EXPECT_TRUE(diagnostics.empty());
    const auto& button = *document->GetRootAsset().children.front();
    EXPECT_TRUE(button.focusableSpecified);
    EXPECT_TRUE(button.focusable);
    EXPECT_TRUE(button.pickingModeSpecified);
    EXPECT_EQ(button.pickingMode, static_cast<int32_t>(UIPickingMode::Ignore));
    EXPECT_EQ(button.tooltip, "Runs the action");
    EXPECT_TRUE(button.tabIndexSpecified);
    EXPECT_EQ(button.tabIndex, 3);
    EXPECT_FALSE(button.style.enabled);
    EXPECT_FALSE(button.style.visible);
}

TEST(XmlSyntaxTreeTests, ControlPropertiesAreExposedThroughReflection)
{
    const auto buttonType = GetControlReflectionType(UIElementType::Button);
    ASSERT_TRUE(buttonType.IsValid());
    const auto buttonProperties = GetControlNxmlPropertyNames(UIElementType::Button);
    ASSERT_FALSE(buttonProperties.empty());
    EXPECT_NE(std::find(buttonProperties.begin(), buttonProperties.end(), "label"), buttonProperties.end());
    const auto field = GetControlNxmlPropertyNames(UIElementType::TextField);
    EXPECT_NE(std::find(field.begin(), field.end(), "text"), field.end());
}

TEST(XmlSyntaxTreeTests, ImportsTypedVisualTreeAssetWithoutDocumentJson)
{
    const std::string nxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement name="Root" layout-size="320,80">
    <ui:Label name="Title" text="Hello" style-color="#FF0000FF" />
    <ui:Button name="Action" label="Reflected label" tooltip="Press" />
    <ui:TextField name="Input" text="typed" />
  </ui:VisualElement>
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    const auto asset = NxmlImporter::Import(nxml, &diagnostics);
    ASSERT_TRUE(asset.has_value());
    EXPECT_TRUE(diagnostics.empty());
    ASSERT_NE(asset->GetRoot(), nullptr);
    ASSERT_EQ(asset->GetRoot()->children.size(), 3u);
    EXPECT_EQ(asset->GetRoot()->children[1]->attributes.front().name, "label");

    const auto root = asset->Instantiate();
    ASSERT_NE(root, nullptr);
    auto* title = root->FindByName("Title");
    ASSERT_NE(title, nullptr);
    EXPECT_EQ(title->GetText(), "Hello");
    EXPECT_FLOAT_EQ(root->GetLayout().size.x, 320.0f);
    EXPECT_FLOAT_EQ(root->GetLayout().size.y, 80.0f);
    EXPECT_NEAR(title->GetStyle().color.r, 1.0f, 0.001f);
    EXPECT_NEAR(title->GetStyle().color.g, 0.0f, 0.001f);
    auto* action = root->FindByName("Action");
    ASSERT_NE(action, nullptr);
    EXPECT_EQ(action->GetText(), "Reflected label");
    EXPECT_EQ(action->GetTooltip(), "Press");
    auto* input = root->FindByName("Input");
    ASSERT_NE(input, nullptr);
    EXPECT_EQ(input->GetText(), "typed");
}

TEST(XmlSyntaxTreeTests, TypedAssetCarriesControlFieldsAndMetadata)
{
    const std::string nxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement name="Root">
    <ui:NineSlice name="Icon" texture-id="77" texture-generation="4">
      <nine-slice left="8" top="8" right="8" bottom="8" />
    </ui:NineSlice>
    <ui:TextField name="Secret" text="secret" password-mode="true" />
    <ui:Toggle name="Toggle" checked="true" />
    <ui:Slider name="Volume" value="0.25" />
  </ui:VisualElement>
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    const auto asset = NxmlImporter::Import(nxml, &diagnostics);
    ASSERT_TRUE(asset.has_value());
    const auto root = asset->Instantiate();
    ASSERT_NE(root, nullptr);
    auto* icon = dynamic_cast<Image*>(root->FindByName("Icon"));
    ASSERT_NE(icon, nullptr);
    EXPECT_EQ(icon->GetTextureId(), 77u);
    EXPECT_GT(icon->GetOptions().nineSlice.left, 0.0f);
    auto* secret = dynamic_cast<TextField*>(root->FindByName("Secret"));
    ASSERT_NE(secret, nullptr);
    EXPECT_TRUE(secret->GetOptions().masked);
    EXPECT_EQ(secret->GetDisplayText(), "******");
    auto* toggle = dynamic_cast<Toggle*>(root->FindByName("Toggle"));
    ASSERT_NE(toggle, nullptr);
    EXPECT_TRUE(toggle->IsChecked());
    auto* volume = dynamic_cast<Slider*>(root->FindByName("Volume"));
    ASSERT_NE(volume, nullptr);
    EXPECT_NEAR(volume->GetValue(), 0.25f, 0.001f);
}

TEST(XmlSyntaxTreeTests, AppliesAuthoredStateAfterReflectedBoundsAcrossCodecs)
{
    const auto asset = NxmlImporter::Import(R"(
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement>
    <ui:ProgressBar name="progress" value="42" low-value="10" high-value="100" />
    <ui:Button name="choice" selected="1" />
  </ui:VisualElement>
</NXML>)");
    ASSERT_TRUE(asset);
    const auto saved = NxmlImporter::Import(NxmlWriter::Write(*asset));
    ASSERT_TRUE(saved);
    const auto decoded = VisualTreeAssetCodec::Decode(VisualTreeAssetCodec::Encode(*saved));
    ASSERT_TRUE(decoded);
    const auto root = decoded->Instantiate();
    ASSERT_TRUE(root);
    auto* progress = dynamic_cast<ProgressBar*>(root->FindByName("progress"));
    ASSERT_NE(progress, nullptr);
    EXPECT_FLOAT_EQ(progress->GetProgressValue(), 42.0f);
    auto* choice = root->FindByName("choice");
    ASSERT_NE(choice, nullptr);
    EXPECT_TRUE(choice->IsSelected());
}

TEST(XmlSyntaxTreeTests, GeneratedRegistryConstructsAnUnlistedControl)
{
    EXPECT_GT(NxmlTypeRegistry::All().size(), 0u);
    const auto* descriptor = NxmlTypeRegistry::Find("NxmlProbeControl");
    ASSERT_NE(descriptor, nullptr);
    EXPECT_EQ(std::string(descriptor->qualifiedName), "NLS::UI::NxmlProbeControl");

    const std::string nxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:NxmlProbeControl name="Probe" probe-text="generated" mode="Second" />
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    const auto asset = NxmlImporter::Import(nxml, &diagnostics);
    ASSERT_TRUE(asset.has_value());
    EXPECT_TRUE(diagnostics.empty());
    const auto root = asset->Instantiate();
    ASSERT_NE(root, nullptr);
    auto* probe = dynamic_cast<NxmlProbeControl*>(root.get());
    ASSERT_NE(probe, nullptr);
    EXPECT_EQ(probe->GetName(), "Probe");
    EXPECT_EQ(probe->GetProbeText(), "generated");
    EXPECT_EQ(probe->GetProbeMode(), NxmlProbeMode::Second);
}

TEST(XmlSyntaxTreeTests, RegistryFollowsInheritanceThroughAnotherControl)
{
    // Hash128Field derives from TextField, not directly from UIElement. The
    // registry walks the base graph transitively, so a two-level control is
    // still discoverable.
    const auto* descriptor = NxmlTypeRegistry::Find("Hash128Field");
    ASSERT_NE(descriptor, nullptr);
    EXPECT_EQ(descriptor->qualifiedName, "NLS::UI::Hash128Field");

    const auto type = NLS_TYPEOF(NLS::UI::Hash128Field);
    ASSERT_TRUE(type.IsValid());
    EXPECT_TRUE(type.DerivesFrom(NLS_TYPEOF(NLS::UI::UIElement)));
    EXPECT_TRUE(type.IsA(NLS_TYPEOF(NLS::UI::TextField)));

    const auto bases = type.GetBaseTypes(true);
    EXPECT_EQ(bases.size(), 2u);
    EXPECT_TRUE(std::find(bases.begin(), bases.end(), NLS_TYPEOF(NLS::UI::TextField)) != bases.end());
    EXPECT_TRUE(std::find(bases.begin(), bases.end(), NLS_TYPEOF(NLS::UI::UIElement)) != bases.end());
}

TEST(XmlSyntaxTreeTests, ClonesTypedAssetWithoutReimportingXml)
{
    const std::string nxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement name="Root">
    <ui:Button name="Action" text="Run" />
  </ui:VisualElement>
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    const auto asset = NxmlImporter::Import(nxml, &diagnostics);
    ASSERT_TRUE(asset.has_value());
    const auto clone = asset->Clone();
    ASSERT_NE(clone, nullptr);
    ASSERT_NE(clone->GetRoot(), nullptr);
    EXPECT_EQ(clone->GetRoot()->name, "Root");
    ASSERT_EQ(clone->GetRoot()->children.size(), 1u);
    EXPECT_EQ(clone->GetRoot()->children[0]->name, "Action");
    clone->GetRoot()->children[0]->name = "Changed";
    EXPECT_EQ(asset->GetRoot()->children[0]->name, "Action");
}

TEST(XmlSyntaxTreeTests, TypedAssetRoundTripsThroughNxmlWriter)
{
    const std::string nxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement name="Root" layout-size="320,80" style-color="#FF0000FF">
    <ui:Button name="Action" text="Run" />
    <ui:NineSlice name="Icon" nine-slice-left="8" nine-slice-top="8">
      <texture asset-id="22222222-2222-4222-8222-222222222222" sub-asset-key="texture:icon" />
    </ui:NineSlice>
    <ui:Label name="Title" text="Hello">
      <font asset-id="33333333-3333-4333-8333-333333333333" sub-asset-key="font:main" />
    </ui:Label>
  </ui:VisualElement>
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    const auto asset = NxmlImporter::Import(nxml, &diagnostics);
    ASSERT_TRUE(asset.has_value());
    const std::string written = NxmlWriter::Write(*asset);
    std::vector<NxmlImportDiagnostic> writtenDiagnostics;
    const auto reloaded = NxmlImporter::Import(written, &writtenDiagnostics);
    ASSERT_TRUE(reloaded.has_value());
    EXPECT_TRUE(writtenDiagnostics.empty());
    ASSERT_NE(reloaded->GetRoot(), nullptr);
    EXPECT_EQ(reloaded->GetRoot()->name, "Root");
    EXPECT_FLOAT_EQ(reloaded->GetRoot()->layout.size.x, 320.0f);
    ASSERT_EQ(reloaded->GetRoot()->children.size(), 3u);
    EXPECT_EQ(reloaded->GetRoot()->children[0]->name, "Action");
    EXPECT_EQ(reloaded->GetRoot()->children[0]->text, "Run");
    EXPECT_FALSE(reloaded->GetRoot()->children[1]->texture.IsNull());
    EXPECT_FALSE(reloaded->GetRoot()->children[2]->font.IsNull());
}

TEST(XmlSyntaxTreeTests, TypedAssetCodecRoundTripsWithoutXml)
{
    const std::string nxml = R"xml(<?visual-tree-asset version="1" document-id="11111111-1111-4111-8111-111111111111"?>
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement name="Root" layout-size="320,80" style-color="#FF0000FF">
    <ui:Button name="Action" text="Run" />
    <ui:Label name="Title" text="Hello" />
  </ui:VisualElement>
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    const auto asset = NxmlImporter::Import(nxml, &diagnostics);
    ASSERT_TRUE(asset.has_value());
    const std::string payload = VisualTreeAssetCodec::Encode(*asset);
    EXPECT_EQ(payload.find('<'), std::string::npos);
    const auto decoded = VisualTreeAssetCodec::Decode(payload);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->GetDocumentId(), asset->GetDocumentId());
    ASSERT_NE(decoded->GetRoot(), nullptr);
    EXPECT_EQ(decoded->GetRoot()->name, "Root");
    EXPECT_FLOAT_EQ(decoded->GetRoot()->layout.size.x, 320.0f);
    EXPECT_NEAR(decoded->GetRoot()->style.color.r, 1.0f, 0.001f);
    ASSERT_EQ(decoded->GetRoot()->children.size(), 2u);
    EXPECT_EQ(decoded->GetRoot()->children[0]->name, "Action");
    const auto root = decoded->Instantiate();
    ASSERT_NE(root, nullptr);
    auto* action = root->FindByName("Action");
    ASSERT_NE(action, nullptr);
    EXPECT_EQ(action->GetText(), "Run");
}

TEST(XmlSyntaxTreeTests, LoadsTypedArtifactWithoutParsingXml)
{
    const std::string nxml = R"xml(<?visual-tree-asset version="1" document-id="11111111-1111-4111-8111-111111111111"?>
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement name="Root">
    <ui:Button name="Action" text="Run" />
  </ui:VisualElement>
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    const auto asset = NxmlImporter::Import(nxml, &diagnostics);
    ASSERT_TRUE(asset.has_value());
    const std::string payload = VisualTreeAssetCodec::Encode(*asset);

    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::VisualTreeAsset;
    metadata.schemaName = NLS::Core::ArtifactSchemaName(metadata.artifactType);
    metadata.schemaVersion = NLS::Core::ArtifactSchemaVersion(metadata.artifactType);
    metadata.codecId = "visual-tree-asset";
    metadata.importerId = "visual-tree-asset";
    const auto bytes = NLS::Core::WriteSerializedFile(
        metadata, std::vector<uint8_t>(payload.begin(), payload.end()));
    ASSERT_FALSE(bytes.empty());

    const auto path = std::filesystem::current_path() / "tmp" / "nullus-typed-artifact.bin";
    std::filesystem::create_directories(path.parent_path());
    {
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    std::vector<UIDocumentDiagnostic> documentDiagnostics;
    const auto document = UIDocument::LoadFromArtifactFile(path, &documentDiagnostics);
    std::filesystem::remove(path);
    ASSERT_TRUE(document.has_value());
    const auto instance = document->Instantiate();
    ASSERT_NE(instance, nullptr);
    auto* action = instance->GetElementByName("Action");
    ASSERT_NE(action, nullptr);
    EXPECT_EQ(action->GetText(), "Run");
}

TEST(XmlSyntaxTreeTests, TypedAssetKeepsTemplateReferences)
{
    const std::string nxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement name="Root">
    <template src="Card.nxml" name="Card" text="Override" />
  </ui:VisualElement>
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    const auto asset = NxmlImporter::Import(nxml, &diagnostics);
    ASSERT_TRUE(asset.has_value());
    ASSERT_EQ(asset->GetRoot()->children.size(), 1u);
    const auto& card = asset->GetRoot()->children[0];
    EXPECT_EQ(card->xmlType, "TemplateContainer");
    EXPECT_EQ(card->templateSource, "Card.nxml");
    EXPECT_EQ(card->name, "Card");
    ASSERT_EQ(card->templateOverrides.size(), 1u);
    EXPECT_EQ(card->templateOverrides[0].name, "text");

    const auto instance = asset->Instantiate();
    ASSERT_NE(instance, nullptr);
    auto* container = dynamic_cast<TemplateContainer*>(instance->FindByName("Card"));
    ASSERT_NE(container, nullptr);
    EXPECT_EQ(container->GetTemplatePath(), "Card.nxml");
}

TEST(XmlSyntaxTreeTests, NamedInstancesProjectIntoIndependentSlotsAcrossCodecs)
{
    auto card = NxmlImporter::Import(R"(<VisualElement><VisualElement slot-name="actions"/></VisualElement>)");
    const auto source = NxmlImporter::Import(R"(
<NXML xmlns:ui="nullus:ui">
  <ui:Template name="Card" src="Card.nxml"/>
  <ui:Style src="Card.nss"/>
  <ui:VisualElement>
    <ui:Instance name="left" template="Card"><ui:Button name="save" slot="actions"/></ui:Instance>
    <ui:Instance name="right" template="Card"><ui:Button name="cancel" slot="actions"/></ui:Instance>
  </ui:VisualElement>
</NXML>)");
    ASSERT_TRUE(card);
    ASSERT_TRUE(source);
    EXPECT_EQ(source->GetStyleSheets(), (std::vector<std::string>{"Card.nss"}));
    const auto rewritten = NxmlImporter::Import(NxmlWriter::Write(*source));
    ASSERT_TRUE(rewritten);
    auto decoded = VisualTreeAssetCodec::Decode(VisualTreeAssetCodec::Encode(*rewritten));
    ASSERT_TRUE(decoded);
    auto definition = std::make_shared<VisualTreeAsset>(std::move(*card));
    std::string error;
    ASSERT_TRUE(decoded->ExpandTemplates([&](std::string_view path)
                                         {
        EXPECT_EQ(path, "Card.nxml");
        return definition; },
                                         &error))
        << error;
    const auto cooked = VisualTreeAssetCodec::Decode(VisualTreeAssetCodec::Encode(*decoded));
    ASSERT_TRUE(cooked);
    auto root = cooked->Instantiate();
    ASSERT_TRUE(root);
    auto* left = root->FindByName("left");
    auto* right = root->FindByName("right");
    ASSERT_TRUE(left);
    ASSERT_TRUE(right);
    ASSERT_EQ(left->GetChildren().size(), 1u);
    ASSERT_EQ(right->GetChildren().size(), 1u);
    EXPECT_NE(left->GetChildren()[0]->GetNodeGuid(), right->GetChildren()[0]->GetNodeGuid());
    EXPECT_NE(left->GetChildren()[0]->FindByName("save"), nullptr);
    EXPECT_EQ(left->FindByName("cancel"), nullptr);
    EXPECT_NE(right->GetChildren()[0]->FindByName("cancel"), nullptr);
}

TEST(XmlSyntaxTreeTests, RootTemplateInstanceSurvivesCanonicalSource)
{
    const auto tree = NxmlImporter::Import(R"(
<NXML xmlns:ui="nullus:ui">
  <ui:Instance template="Card" name="header"/>
  <ui:Template name="Card" src="Card.nxml"/>
</NXML>)");
    ASSERT_TRUE(tree);
    EXPECT_EQ(tree->GetTemplates(), (std::vector<std::string>{"Card.nxml"}));
    auto saved = NxmlImporter::Import(NxmlWriter::Write(*tree));
    ASSERT_TRUE(saved);
    EXPECT_EQ(saved->GetRoot()->templateSource, "Card.nxml");
    EXPECT_EQ(saved->GetRoot()->name, "header");
}

TEST(XmlSyntaxTreeTests, RejectsUnboundInstancesAndInvalidSlotTargets)
{
    std::vector<NxmlImportDiagnostic> diagnostics;
    EXPECT_FALSE(NxmlImporter::Import(R"(<Instance template="Missing"/>)", &diagnostics));
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_NE(diagnostics.front().message.find("Missing"), std::string::npos);
    EXPECT_FALSE(NxmlImporter::Import(R"(<VisualElement><Button slot="x"/></VisualElement>)"));
    auto page = NxmlImporter::Import(R"(<VisualElement><template src="Card.nxml"><Label slot="body"/></template></VisualElement>)");
    ASSERT_TRUE(page);
    for (const auto* xml : {R"(<VisualElement/>)", R"(<VisualElement><Label slot-name="body"/><Label slot-name="body"/></VisualElement>)"})
    {
        auto asset = NxmlImporter::Import(xml);
        ASSERT_TRUE(asset);
        const auto definition = std::make_shared<VisualTreeAsset>(std::move(*asset));
        std::string error;
        EXPECT_FALSE(page->ExpandTemplates([&](std::string_view)
                                           { return definition; },
                                           &error));
        EXPECT_NE(error.find("body"), std::string::npos);
        EXPECT_FALSE(page->GetRoot()->children.front()->templateExpanded);
    }
}

TEST(XmlSyntaxTreeTests, ExpandsTemplateReferencesWithAttributeOverrides)
{
    const std::string cardNxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:Button name="CardButton" text="Card" />
</NXML>)xml";
    const std::string instanceNxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:VisualElement name="Root">
    <template src="Card.nxml" name="Card" text="Override" />
  </ui:VisualElement>
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    auto card = NxmlImporter::Import(cardNxml, &diagnostics);
    auto instance = NxmlImporter::Import(instanceNxml, &diagnostics);
    ASSERT_TRUE(card.has_value());
    ASSERT_TRUE(instance.has_value());
    auto cardAsset = std::make_shared<VisualTreeAsset>(std::move(*card));
    auto instanceAsset = std::move(*instance);
    std::string error;
    const auto resolver = [cardAsset](std::string_view) -> std::shared_ptr<const VisualTreeAsset>
    {
        return cardAsset;
    };
    ASSERT_TRUE(instanceAsset.ExpandTemplates(resolver, &error)) << error;
    ASSERT_NE(instanceAsset.GetRoot(), nullptr);
    ASSERT_EQ(instanceAsset.GetRoot()->children.size(), 1u);
    const auto& container = *instanceAsset.GetRoot()->children[0];
    EXPECT_EQ(container.xmlType, "TemplateContainer");
    ASSERT_EQ(container.children.size(), 1u);
    const auto& button = *container.children[0];
    EXPECT_EQ(button.xmlType, "Button");
    EXPECT_EQ(button.name, "Card");
    EXPECT_EQ(button.text, "Override");
}

TEST(XmlSyntaxTreeTests, MaskControlsAreDiscoverableAndInstantiateFromNxml)
{
    ASSERT_NE(NxmlTypeRegistry::Find("Mask"), nullptr);
    ASSERT_NE(NxmlTypeRegistry::Find("RectMask2D"), nullptr);

    const std::string nxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:Mask name="Clip" show-mask-graphic="true" inverted="true">
    <ui:RectMask2D name="Inset" padding-left="10" padding-top="20" padding-right="30"
        padding-bottom="40" corner-radius-top-left="4" corner-radius-bottom-right="2"
        softness="2.5" />
  </ui:Mask>
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    const auto asset = NxmlImporter::Import(nxml, &diagnostics);
    ASSERT_TRUE(asset.has_value());
    EXPECT_TRUE(diagnostics.empty()) << (diagnostics.empty() ? "" : diagnostics.front().message);
    const auto root = asset->Instantiate();
    ASSERT_NE(root, nullptr);

    auto* mask = dynamic_cast<Mask*>(root.get());
    ASSERT_NE(mask, nullptr);
    EXPECT_EQ(mask->GetName(), "Clip");
    EXPECT_TRUE(mask->GetShowMaskGraphic());
    EXPECT_TRUE(mask->IsInverted());
    ASSERT_EQ(mask->GetChildren().size(), 1u);

    auto* rectMask = dynamic_cast<RectMask2D*>(mask->GetChildren().front().get());
    ASSERT_NE(rectMask, nullptr);
    EXPECT_EQ(rectMask->GetName(), "Inset");
    EXPECT_FLOAT_EQ(rectMask->GetPaddingLeft(), 10.0f);
    EXPECT_FLOAT_EQ(rectMask->GetPaddingTop(), 20.0f);
    EXPECT_FLOAT_EQ(rectMask->GetPaddingRight(), 30.0f);
    EXPECT_FLOAT_EQ(rectMask->GetPaddingBottom(), 40.0f);
    EXPECT_FLOAT_EQ(rectMask->GetCornerRadiusTopLeft(), 4.0f);
    EXPECT_FLOAT_EQ(rectMask->GetCornerRadiusBottomRight(), 2.0f);
    EXPECT_FLOAT_EQ(rectMask->GetSoftness(), 2.5f);
}

TEST(XmlSyntaxTreeTests, VectorImageAttributesPopulatePathAndPaint)
{
    ASSERT_NE(NxmlTypeRegistry::Find("VectorImage"), nullptr);

    const std::string nxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:VectorImage name="Icon" path="M 0 0 L 10 0 L 10 10 Z"
      fill-color="#FF0000FF" stroke-color="#00FF0080" stroke-width="2"
      fill-rule="EvenOdd" view-box-width="10" view-box-height="10" tolerance="0.1" />
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    const auto asset = NxmlImporter::Import(nxml, &diagnostics);
    ASSERT_TRUE(asset.has_value());
    EXPECT_TRUE(diagnostics.empty()) << (diagnostics.empty() ? "" : diagnostics.front().message);
    const auto root = asset->Instantiate();
    ASSERT_NE(root, nullptr);

    auto* image = dynamic_cast<VectorImage*>(root.get());
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->GetPathData(), "M 0 0 L 10 0 L 10 10 Z");
    ASSERT_EQ(image->GetPath().GetSegments().size(), 4u);
    EXPECT_EQ(image->GetPath().GetSegments()[0].command, UIVectorPathCommand::MoveTo);
    EXPECT_EQ(image->GetPath().GetSegments()[3].command, UIVectorPathCommand::Close);
    EXPECT_FLOAT_EQ(image->GetFillColor().r, 1.0f);
    EXPECT_FLOAT_EQ(image->GetFillColor().g, 0.0f);
    EXPECT_FLOAT_EQ(image->GetStrokeColor().g, 1.0f);
    EXPECT_NEAR(image->GetStrokeColor().a, 128.0f / 255.0f, 0.002f);
    EXPECT_FLOAT_EQ(image->GetStrokeWidth(), 2.0f);
    EXPECT_EQ(image->GetFillRule(), UIVectorFillRule::EvenOdd);
    EXPECT_FLOAT_EQ(image->GetViewBoxWidth(), 10.0f);
    EXPECT_FLOAT_EQ(image->GetViewBoxHeight(), 10.0f);
    EXPECT_FLOAT_EQ(image->GetTolerance(), 0.1f);
}

TEST(XmlSyntaxTreeTests, NewControlAttributesSurviveWriterRoundTrip)
{
    const std::string nxml = R"xml(
<NXML xmlns:ui="nullus:ui">
  <ui:Mask name="Clip" show-mask-graphic="true">
    <ui:RectMask2D name="Inset" padding-left="6" softness="1.5" />
    <ui:VectorImage name="Icon" path="M 0 0 L 8 0 L 8 8 Z" fill-color="#10203040"
        view-box-width="8" view-box-height="8" />
  </ui:Mask>
</NXML>)xml";
    std::vector<NxmlImportDiagnostic> diagnostics;
    const auto asset = NxmlImporter::Import(nxml, &diagnostics);
    ASSERT_TRUE(asset.has_value());
    const auto written = NxmlWriter::Write(*asset);
    ASSERT_FALSE(written.empty());

    std::vector<NxmlImportDiagnostic> rewrittenDiagnostics;
    const auto rewritten = NxmlImporter::Import(written, &rewrittenDiagnostics);
    ASSERT_TRUE(rewritten.has_value());
    EXPECT_TRUE(rewrittenDiagnostics.empty())
        << (rewrittenDiagnostics.empty() ? "" : rewrittenDiagnostics.front().message);
    const auto root = rewritten->Instantiate();
    ASSERT_NE(root, nullptr);
    auto* mask = dynamic_cast<Mask*>(root.get());
    ASSERT_NE(mask, nullptr);
    EXPECT_TRUE(mask->GetShowMaskGraphic());
    ASSERT_EQ(mask->GetChildren().size(), 2u);
    auto* rectMask = dynamic_cast<RectMask2D*>(mask->GetChildren()[0].get());
    ASSERT_NE(rectMask, nullptr);
    EXPECT_FLOAT_EQ(rectMask->GetPaddingLeft(), 6.0f);
    EXPECT_FLOAT_EQ(rectMask->GetSoftness(), 1.5f);
    auto* image = dynamic_cast<VectorImage*>(mask->GetChildren()[1].get());
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->GetPathData(), "M 0 0 L 8 0 L 8 8 Z");
    EXPECT_NEAR(image->GetFillColor().r, 16.0f / 255.0f, 0.002f);
    EXPECT_NEAR(image->GetFillColor().a, 64.0f / 255.0f, 0.002f);
}
