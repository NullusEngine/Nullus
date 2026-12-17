#include <gtest/gtest.h>

#include "Assets/AssetBrowserPresentation.h"
#include "Assets/AssetSearchQuery.h"
#include "Assets/AssetThumbnailService.h"
#include "Panels/QuickSearchPanel.h"

#include <UI/Controls/TextField.h>

namespace NLS::Tests
{
TEST(QuickSearchPreviewTests, AudioIsDiscoverableAndFilteringExcludesTheTextureWithTheSameStem)
{
    using namespace NLS::Editor;
    const auto audio = Core::AssetId::New();
    const auto texture = Core::AssetId::New();
    auto entries = BuildObjectReferencePickerEntriesFromSnapshots({{"Assets/Hit.wav", audio, {{"audio:main", "hit.audio", Core::ArtifactType::Audio, "Hit"}}},
                                                                   {"Assets/Hit.png", texture, {{"texture:main", "hit.texture", Core::ArtifactType::Texture, "Hit"}}}});
    ASSERT_EQ(entries.size(), 2u);
    struct RestoreCatalog
    {
        std::vector<ObjectReferencePickerEntry> previous = GetObjectReferencePickerEntries();
        ~RestoreCatalog() { SetObjectReferencePickerEntries(std::move(previous)); }
    } restore;
    SetObjectReferencePickerEntries(std::move(entries));
    QuickSearchPanel panel("Search", true);
    auto root = panel.BuildContent(420, 210);
    auto* input = dynamic_cast<UI::TextField*>(root->FindByName("quick-search-field"));
    ASSERT_NE(input, nullptr);
    input->Synchronize("t:Audio Hit", {});
    UI::UIEvent change{};
    change.type = UI::UIEventType::ValueChanged;
    change.target = input;
    input->InvokeEventListeners(change, false);
    root = panel.BuildContent(420, 210);
    const auto* path = root->FindByName("quick-result-path/0");
    ASSERT_NE(path, nullptr);
    EXPECT_EQ(path->GetText(), "Assets/Hit.wav");
    EXPECT_EQ(root->FindByName("quick-result/1"), nullptr);
}

TEST(QuickSearchPreviewTests, DuplicateLabelsRetainDistinctSubAssetsAndCollapseRepeatedRecords)
{
    using namespace NLS::Editor;
    const auto asset = Core::AssetId::New();
    const ObjectReferencePickerSubAssetSnapshot a{"sprite:a", "a.artifact", Core::ArtifactType::Sprite, "Same"};
    const ObjectReferencePickerSubAssetSnapshot b{"sprite:b", "b.artifact", Core::ArtifactType::Sprite, "Same"};
    const auto entries = BuildObjectReferencePickerEntriesFromSnapshots({{"Assets/Atlas.png", asset, {a, b, a}}});
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(GetEditorAssetDragPayloadSubAssetKey(entries[0].payload), "sprite:a");
    EXPECT_EQ(GetEditorAssetDragPayloadSubAssetKey(entries[1].payload), "sprite:b");
}

TEST(QuickSearchPreviewTests, NormalTextureRouteUsesAnInclusiveSixteenMiBLimit)
{
    using namespace NLS::Editor;
    constexpr uint64_t limit = 16ull * 1024ull * 1024ull;
    AssetBrowserItem item;
    item.type = AssetBrowserItemType::Texture;
    item.artifactType = Core::ArtifactType::Texture;
    item.subAssetKey = "texture:main";
    EXPECT_TRUE(CanUseSearchTextureObject(item, limit - 1u));
    EXPECT_TRUE(CanUseSearchTextureObject(item, limit));
    EXPECT_FALSE(CanUseSearchTextureObject(item, limit + 1u));
    EXPECT_FALSE(CanUseSearchTextureObject(item, std::nullopt));
    item.kind = AssetBrowserItemKind::GeneratedSubAsset;
    EXPECT_FALSE(CanUseSearchTextureObject(item, 4096u));
    item.kind = AssetBrowserItemKind::SourceAsset;
    item.subAssetKey = "sprite:child";
    EXPECT_FALSE(CanUseSearchTextureObject(item, 4096u));
    item.type = AssetBrowserItemType::Audio;
    item.artifactType = Core::ArtifactType::Audio;
    item.subAssetKey = "audio:main";
    EXPECT_FALSE(CanUseSearchTextureObject(item, 4096u));
}
} // namespace NLS::Tests
