#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "UI/Documents/UIDocument.h"

using namespace NLS::UI;

namespace
{
constexpr const char* kTextureGuid = "0f3f794e-7578-4bcb-92cb-b3afb43ee861";
constexpr const char* kFontGuid = "861b35f8-3170-4d0b-9fdb-111b8e089a3d";

std::string ReferenceDocument()
{
    return R"xml(<?visual-tree-asset version="1" document-id="11111111-1111-4111-8111-111111111111"?>
<VisualElement node-guid="22222222-2222-4222-8222-222222222222" name="Root">
  <Image node-guid="33333333-3333-4333-8333-333333333333" name="Icon">
    <texture asset-id="0f3f794e-7578-4bcb-92cb-b3afb43ee861"
             sub-asset-key="texture:main" path="Assets/UI/icon.png" />
  </Image>
  <Label node-guid="44444444-4444-4444-8444-444444444444" name="Label"
         text="Hello" font-pixel-size="20">
    <font asset-id="861b35f8-3170-4d0b-9fdb-111b8e089a3d"
          path="Assets/Fonts/Inter.ttf" />
  </Label>
</VisualElement>)xml";
}
} // namespace

TEST(UIDocumentResourceReference, ParsesNestedTextureAndFontReferences)
{
    std::vector<UIDocumentDiagnostic> diagnostics;
    const auto document = UIDocument::LoadFromXml(ReferenceDocument(), &diagnostics);
    ASSERT_TRUE(document.has_value());
    EXPECT_TRUE(diagnostics.empty());

    const auto& children = document->GetRootAsset().children;
    ASSERT_EQ(children.size(), 2u);
    ASSERT_NE(children[0], nullptr);
    ASSERT_FALSE(children[0]->texture.IsNull());
    EXPECT_EQ(children[0]->texture.GetAssetIdString(), kTextureGuid);
    EXPECT_EQ(children[0]->texture.GetSubAssetKey(), "texture:main");
    EXPECT_EQ(children[0]->texture.GetResourcePath(), "Assets/UI/icon.png");

    ASSERT_NE(children[1], nullptr);
    ASSERT_FALSE(children[1]->font.IsNull());
    EXPECT_EQ(children[1]->font.GetAssetIdString(), kFontGuid);
    EXPECT_EQ(children[1]->font.GetResourcePath(), "Assets/Fonts/Inter.ttf");
    EXPECT_EQ(children[1]->fontPixelSize, 20u);
}

TEST(UIDocumentResourceReference, RejectsMalformedReferences)
{
    const auto reject = [](const std::string& childXml, const std::string& expectedPathFragment)
    {
        const auto xml = std::string(R"xml(<?visual-tree-asset version="1"
    document-id="11111111-1111-4111-8111-111111111111"?>
<VisualElement node-guid="22222222-2222-4222-8222-222222222222">
  <Image node-guid="33333333-3333-4333-8333-333333333333">
)xml") + childXml + R"xml(
  </Image>
</VisualElement>)xml";

        std::vector<UIDocumentDiagnostic> diagnostics;
        const auto document = UIDocument::LoadFromXml(xml, &diagnostics);
        EXPECT_FALSE(document.has_value());
        EXPECT_FALSE(diagnostics.empty());
        if (!diagnostics.empty())
        {
            EXPECT_NE(
                diagnostics.front().path.find(expectedPathFragment),
                std::string::npos)
                << diagnostics.front().path;
        }
    };

    reject(R"(<texture asset-id="not-a-guid" />)", ".texture.assetId");
    reject(R"(<Unknown />)", ".type");
}
