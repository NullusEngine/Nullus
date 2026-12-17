#include "Assets/ImporterConfigSettings.h"
#include "Inspector/AssetImporterLayoutRegistry.h"
#include "Inspector/InspectorLayout.h"
#include "Inspector/InspectorTypes.h"

#include <Reflection/Type.h>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace A = NLS::Editor;
namespace I = NLS::Editor;

namespace
{
I::PropertyNode MakeSectionNode(std::string header, const bool advanced = false)
{
    I::PropertyNode node;
    node.displayName = header.empty() ? "field" : header;
    node.metadata.header = std::move(header);
    node.metadata.advanced = advanced;
    return node;
}

std::vector<std::string> SectionTitles(const std::vector<I::InspectorPropertySection>& sections)
{
    std::vector<std::string> titles;
    titles.reserve(sections.size());
    for (const auto& section : sections)
        titles.push_back(section.title);
    return titles;
}
} // namespace

TEST(AssetImporterLayoutTests, RegistersAndFindsLayoutByType)
{
    auto& registry = I::AssetImporterLayoutRegistry::Get();
    registry.Clear();

    I::AssetImporterLayout layout;
    layout.importerType = NLS_TYPEOF(A::ModelImporter);
    layout.sections = {{"LOD", "Level of Detail"}, {"Model", "Model"}};
    registry.Register(layout);

    const auto* found = registry.Find(NLS_TYPEOF(A::ModelImporter));
    ASSERT_NE(found, nullptr);
    ASSERT_EQ(found->sections.size(), 2u);
    EXPECT_EQ(found->sections[0].category, "LOD");
    EXPECT_EQ(registry.SectionOrder(NLS_TYPEOF(A::ModelImporter)),
        std::vector<std::string>({"LOD", "Model"}));

    // Unregistered types report no order so callers keep reflection order.
    EXPECT_EQ(registry.Find(NLS_TYPEOF(A::TextureImporter)), nullptr);
    EXPECT_TRUE(registry.SectionOrder(NLS_TYPEOF(A::TextureImporter)).empty());

    registry.Clear();
    EXPECT_EQ(registry.Find(NLS_TYPEOF(A::ModelImporter)), nullptr);
}

TEST(AssetImporterLayoutTests, ReplacingAnLayoutKeepsOneEntryPerType)
{
    auto& registry = I::AssetImporterLayoutRegistry::Get();
    registry.Clear();

    I::AssetImporterLayout first;
    first.importerType = NLS_TYPEOF(A::TextureImporter);
    first.sections = {{"Texture", {}}};
    registry.Register(first);

    I::AssetImporterLayout second;
    second.importerType = NLS_TYPEOF(A::TextureImporter);
    second.sections = {{"Sprite", {}}, {"Texture", {}}};
    registry.Register(second);

    const auto* found = registry.Find(NLS_TYPEOF(A::TextureImporter));
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->sections.size(), 2u);
    EXPECT_EQ(found->sections[0].category, "Sprite");

    registry.Clear();
}

TEST(AssetImporterLayoutTests, DeclaredOrderReordersReflectedSections)
{
    auto& registry = I::AssetImporterLayoutRegistry::Get();
    registry.Clear();

    // Reflected order would be Model, Meshes, LOD.
    const std::vector<I::PropertyNode> properties {
        MakeSectionNode("Model"),
        MakeSectionNode("Meshes"),
        MakeSectionNode("LOD"),
    };

    const auto reflectedOrder = I::BuildInspectorPropertySections(properties);
    EXPECT_EQ(SectionTitles(reflectedOrder),
        std::vector<std::string>({"Model", "Meshes", "LOD"}));

    // A declared order leads with it; the rest keeps reflected order.
    const auto declaredOrder = I::BuildInspectorPropertySections(
        properties, std::vector<std::string>{"LOD", "Model"});
    EXPECT_EQ(SectionTitles(declaredOrder),
        std::vector<std::string>({"LOD", "Model", "Meshes"}));

    registry.Clear();
}

TEST(AssetImporterLayoutTests, UnknownCategoriesKeepReflectedOrderAfterDeclaredOnes)
{
    auto& registry = I::AssetImporterLayoutRegistry::Get();
    registry.Clear();

    const std::vector<I::PropertyNode> properties {
        MakeSectionNode("Model"),
        MakeSectionNode("Extras"),
        MakeSectionNode("Meshes"),
    };

    // "Extras" is not in the declared order, so it follows the declared ones
    // while keeping its relative position among undeclared categories.
    const auto ordered = I::BuildInspectorPropertySections(
        properties, std::vector<std::string>{"Meshes"});
    EXPECT_EQ(SectionTitles(ordered),
        std::vector<std::string>({"Meshes", "Model", "Extras"}));

    registry.Clear();
}

TEST(AssetImporterLayoutTests, AdvancedSectionCanBeDeclaredFirst)
{
    const std::vector<I::PropertyNode> properties {
        MakeSectionNode("Model"),
        MakeSectionNode("", true),
    };

    // "Advanced" is a synthesized bucket, matched by its flag rather than header.
    const auto ordered = I::BuildInspectorPropertySections(
        properties, std::vector<std::string>{"Advanced", "Model"});
    ASSERT_EQ(ordered.size(), 2u);
    EXPECT_EQ(ordered[0].title, "Advanced");
    EXPECT_TRUE(ordered[0].advanced);
    EXPECT_EQ(ordered[1].title, "Model");
}

TEST(AssetImporterLayoutTests, BuiltinLayoutsCoverModelAndTextureOnly)
{
    I::AssetImporterLayoutRegistry::Get().Clear();
    I::EnsureBuiltinImporterLayoutsRegistered();

    auto& registry = I::AssetImporterLayoutRegistry::Get();
    const auto modelOrder = registry.SectionOrder(NLS_TYPEOF(A::ModelImporter));
    ASSERT_FALSE(modelOrder.empty());
    EXPECT_EQ(modelOrder.front(), "Model");

    const auto textureOrder = registry.SectionOrder(NLS_TYPEOF(A::TextureImporter));
    ASSERT_FALSE(textureOrder.empty());
    EXPECT_EQ(textureOrder.front(), "Texture");

    // GenericImporter and plugin importers keep the reflected Category order.
    EXPECT_TRUE(registry.SectionOrder(NLS_TYPEOF(A::GenericImporter)).empty());

    registry.Clear();
}
