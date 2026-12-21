#include <gtest/gtest.h>

#include "Assets/AssetBrowserPresentation.h"
#include "Assets/AssetSearchQuery.h"
#include "Assets/AssetThumbnailService.h"
#include "Panels/QuickSearchPanel.h"
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/TextField.h>
#include "Guid.h"
#include <Assets/AssetMeta.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace
{
using namespace NLS::Editor;

AssetBrowserItem MakeMaterialItem(
    const std::string& path,
    std::vector<std::string> labels,
    bool hasWarning,
    bool hasError)
{
    AssetBrowserItem item;
    item.displayName = std::filesystem::path(path).filename().generic_string();
    item.projectRelativePath = path;
    item.sourceAssetPath = path;
    item.kind = AssetBrowserItemKind::SourceAsset;
    item.type = AssetBrowserItemType::Material;
    item.labels = std::move(labels);
    item.importHasWarning = hasWarning;
    item.importHasError = hasError;
    item.importSeverity = hasError ? 2 : (hasWarning ? 1 : 0);
    return item;
}

std::vector<std::string> ItemPaths(const std::vector<AssetBrowserItem>& items)
{
    std::vector<std::string> paths;
    paths.reserve(items.size());
    for (const auto& item : items)
        paths.push_back(item.projectRelativePath);
    return paths;
}

std::vector<std::string> VisiblePaths(const AssetBrowserPresentationBundle& bundle)
{
    return ItemPaths(bundle.visibleItems);
}

std::vector<AssetBrowserItem> SampleMaterials()
{
    return {
        MakeMaterialItem("Assets/Art/Hero2.mat", {"hero"}, true, false),
        MakeMaterialItem("Assets/Art/Hero10.mat", {"prop"}, false, true),
        MakeMaterialItem("Assets/Art/Nested/Hero3.mat", {"hero"}, true, true),
    };
}

AssetBrowserBuildOptions MaterialLabelOptions()
{
    AssetBrowserBuildOptions options;
    options.typeFilter = AssetBrowserItemType::Material;
    options.labels = {"hero"};
    return options;
}
} // namespace

// A1: the synchronous fill and the async bundle must apply the same
// name/type/label/log conditions and return the same identities.
TEST(AssetBrowserPresentationTests, QuickSearchDelaysOnlyWhileBoundAndCoalescesRepeatedLayouts)
{
    using namespace std::chrono_literals;
    QuickSearchPreviews previews;
    const QuickSearchPreviews::Clock::time_point start{};
    previews.BeginLayout(12);
    EXPECT_FALSE(previews.Bind("first", start));
    previews.EndLayout();
    previews.BeginLayout(12);
    EXPECT_FALSE(previews.Bind("first", start + 150ms));
    EXPECT_FALSE(previews.Bind("second", start + 150ms));
    previews.EndLayout();
    EXPECT_FALSE(previews.HasDue(start + 199ms));
    EXPECT_TRUE(previews.TakeDue("first", start + 200ms));
    EXPECT_FALSE(previews.TakeDue("first", start + 200ms));
    EXPECT_FALSE(previews.TakeDue("second", start + 200ms));
    previews.BeginLayout(12);
    EXPECT_FALSE(previews.Bind("second", start + 225ms));
    previews.EndLayout();
    previews.Complete("first", std::make_shared<AssetThumbnailServiceResult>());
    EXPECT_FALSE(previews.TakeDue("first", start + 500ms));
    EXPECT_TRUE(previews.TakeDue("second", start + 350ms));
    EXPECT_FALSE(previews.TakeDue("second", start + 649ms));
    EXPECT_TRUE(previews.TakeDue("second", start + 650ms));
    previews.Clear();
    EXPECT_FALSE(previews.HasDue(start + 10s));
}

TEST(AssetBrowserPresentationTests, SearchCompletionWakesOnlyTheCurrentBindingBeforeItsNextRetry)
{
    using namespace std::chrono_literals;
    QuickSearchPreviews previews;
    const QuickSearchPreviews::Clock::time_point start{};
    previews.BeginLayout(2);
    EXPECT_FALSE(previews.Bind("first", start));
    EXPECT_FALSE(previews.Bind("second", start));
    previews.EndLayout();
    auto first = std::make_shared<AssetThumbnailServiceResult>();
    auto second = std::make_shared<AssetThumbnailServiceResult>();
    first->status = second->status = AssetThumbnailServiceStatus::Pending;
    ASSERT_TRUE(previews.TakeDue("first", start + 200ms));
    ASSERT_TRUE(previews.TakeDue("second", start + 200ms));
    previews.Track("first", first);
    previews.Track("second", second);
    previews.BeginLayout(1);
    EXPECT_FALSE(previews.Bind("second", start + 210ms));
    previews.EndLayout();
    first->status = AssetThumbnailServiceStatus::Fresh;
    EXPECT_FALSE(previews.HasDue(start + 220ms));
    second->status = AssetThumbnailServiceStatus::Fresh;
    EXPECT_TRUE(previews.HasDue(start + 230ms));
    EXPECT_EQ(previews.Bind("second", start + 230ms), second);
    EXPECT_FALSE(previews.HasDue(start + 600ms));
    EXPECT_FALSE(previews.Bind("first", start + 600ms));
}

TEST(AssetBrowserPresentationTests, QuickSearchStopsPollingAfterOneHundredRetries)
{
    using namespace std::chrono_literals;
    QuickSearchPreviews previews;
    const QuickSearchPreviews::Clock::time_point start{};
    previews.BeginLayout(1);
    EXPECT_FALSE(previews.Bind("wait", start));
    previews.EndLayout();
    ASSERT_TRUE(previews.TakeDue("wait", start + 200ms));
    for (int tick = 1; tick <= 100; ++tick)
        ASSERT_TRUE(previews.TakeDue("wait", start + tick * 500ms));
    EXPECT_FALSE(previews.HasDue(start + 51s));
    EXPECT_FALSE(previews.TakeDue("wait", start + 51s));
}

TEST(AssetBrowserPresentationTests, QuickSearchEvictsByCreationTimeAndGrowsWithTheViewport)
{
    using namespace std::chrono_literals;
    QuickSearchPreviews previews;
    const QuickSearchPreviews::Clock::time_point start{};
    previews.BeginLayout(3);
    ASSERT_EQ(previews.Capacity(), 128u);
    for (size_t i = 0; i < 129u; ++i)
    {
        const auto name = std::to_string(i);
        ASSERT_FALSE(previews.Bind(name, start));
        ASSERT_TRUE(previews.TakeDue(name, start + 200ms));
        previews.Complete(name, std::make_shared<AssetThumbnailServiceResult>());
        if (i == 127)
            EXPECT_TRUE(previews.Bind("0", start + 210ms));
    }
    EXPECT_FALSE(previews.Bind("0", start + 220ms));
    EXPECT_TRUE(previews.Bind("1", start + 220ms));
    previews.EndLayout();
    previews.BeginLayout(60);
    EXPECT_EQ(previews.Capacity(), 150u);
    previews.BeginLayout(2);
    EXPECT_EQ(previews.Capacity(), 150u);
}

TEST(AssetBrowserPresentationTests, SearchImageSharesNotificationsWithoutBecomingAFileIcon)
{
    AssetFileIconSubscriptions subscribers;
    auto first = std::make_shared<uint64_t>(0);
    auto second = std::make_shared<uint64_t>(0);
    subscribers.WatchImage("preview.png", first);
    subscribers.WatchImage("preview.png", first);
    subscribers.WatchImage("preview.png", second);
    EXPECT_TRUE(subscribers.IsWatched("preview.png"));
    EXPECT_EQ(subscribers.Find("preview.png"), nullptr);
    subscribers.Notify("preview.png");
    EXPECT_EQ(*first, 1u);
    EXPECT_EQ(*second, 1u);
    first.reset();
    EXPECT_TRUE(subscribers.Prune().empty());
    second.reset();
    EXPECT_FALSE(subscribers.IsWatched("preview.png"));
    EXPECT_EQ(subscribers.Prune(), std::vector<std::string>{"preview.png"});
}

TEST(AssetBrowserPresentationTests, QuickSearchKeepsSelectionVisibleAndRejectsRowsFromAnOldCatalog)
{
    using namespace NLS;
    struct RestoreCatalog
    {
        std::vector<ObjectReferencePickerEntry> old = GetObjectReferencePickerEntries();
        ~RestoreCatalog() { SetObjectReferencePickerEntries(std::move(old)); }
    } restore;
    std::vector<ObjectReferencePickerEntry> entries;
    for (int i = 71; i >= 0; --i)
    {
        const auto name = "Tile" + std::to_string(i);
        entries.push_back({name, MakeEditorAssetDragPayload("Assets/" + name + ".png", Core::AssetId::New(), "texture:main", Core::ArtifactType::Texture, false, true, true)});
    }
    SetObjectReferencePickerEntries(std::move(entries));
    QuickSearchPanel panel("Search", true);
    auto root = panel.BuildContent(320, 145);
    auto* input = dynamic_cast<UI::TextField*>(root->FindByName("quick-search-field"));
    ASSERT_NE(input, nullptr);
    input->Synchronize("Tile", {});
    UI::UIEvent change{};
    change.type = UI::UIEventType::ValueChanged;
    change.target = input;
    input->InvokeEventListeners(change, false);
    root = panel.BuildContent(320, 145);
    ASSERT_NE(root->FindByName("quick-result/0"), nullptr);
    EXPECT_EQ(root->FindByName("quick-result/63"), nullptr);
    UI::UIEvent up{};
    up.target = root.get();
    up.type = UI::UIEventType::KeyDown;
    up.keyCode = 38;
    root->InvokeEventListeners(up, false);
    root = panel.BuildContent(320, 145);
    auto* last = root->FindByName("quick-result/63");
    ASSERT_NE(last, nullptr);
    EXPECT_EQ(root->FindByName("quick-result/0"), nullptr);
    ASSERT_NE(root->FindByName("quick-result-name/63"), nullptr);
    EXPECT_EQ(root->FindByName("quick-result-name/63")->GetText(), "Tile63");
    SetObjectReferencePickerEntries({});
    UI::UIEvent click{};
    click.type = UI::UIEventType::PointerUp;
    click.target = last;
    last->InvokeEventListeners(click, false);
    EXPECT_TRUE(panel.IsOpened());
    root = panel.BuildContent(320, 145);
    EXPECT_NE(root->FindByName("quick-search-empty"), nullptr);
}

TEST(AssetBrowserPresentationTests, ScrollingBackRequeuesOffscreenImagesWithoutDuplicatingActiveDecodes)
{
    std::vector<std::string> queue{"previous", "active", "picker", "cancelled", "visible"};
    std::unordered_set<std::string> queued{"previous", "active", "picker", "visible"};
    const std::unordered_set<std::string> decoding{"active"};
    PruneAssetBrowserThumbnailTextureQueue(queue, queued, decoding, [](const std::string& key)
                                           { return key == "visible" || key == "picker"; });
    EXPECT_EQ(queue, (std::vector<std::string>{"picker", "visible"}));
    EXPECT_TRUE(queued.contains("active"));
    EXPECT_FALSE(queued.contains("previous"));
    ASSERT_TRUE(queued.insert("previous").second);
    queue.push_back("previous");
    PruneAssetBrowserThumbnailTextureQueue(queue, queued, decoding, [](const std::string& key)
                                           { return key != "visible"; });
    EXPECT_EQ(queue, (std::vector<std::string>{"picker", "previous"}));
    EXPECT_EQ(queued, (std::unordered_set<std::string>{"active", "picker", "previous"}));
}

TEST(AssetBrowserPresentationTests, ThumbnailEvictionProtectsLiveViewsAndBoundsEachFrame)
{
    const std::list<std::string> keys{"browser", "first", "picker", "second", "third", "recent"};
    const auto visible = [](const std::string& key)
    { return key == "browser" || key == "picker"; };
    EXPECT_EQ(PlanAssetBrowserThumbnailEvictions(keys, 2u, 2u, visible),
              (std::vector<std::string>{"first", "second"}));
    EXPECT_EQ(PlanAssetBrowserThumbnailEvictions(keys, 5u, 4u, visible),
              std::vector<std::string>{"first"});
    EXPECT_TRUE(PlanAssetBrowserThumbnailEvictions(keys, 6u, 4u, visible).empty());
    EXPECT_TRUE(PlanAssetBrowserThumbnailEvictions(keys, 2u, 0u, visible).empty());
    EXPECT_TRUE(PlanAssetBrowserThumbnailEvictions({"browser", "picker"}, 1u, 4u, visible).empty());
}

TEST(AssetBrowserPresentationTests, ThumbnailFullClearDefersOnlyDisplayedTexturesUntilRebuild)
{
    const auto plan = PlanAssetBrowserThumbnailTextureFullClear(
        {"retained", "offscreen"}, {"retained"}, {"invalidated"});
    EXPECT_EQ(plan.releaseNow, std::vector<std::string>{"offscreen"});
    EXPECT_EQ(plan.pendingRelease, (std::unordered_set<std::string>{"invalidated", "retained"}));
    EXPECT_EQ(plan.usedThisFrame, std::unordered_set<std::string>{"retained"});
}

TEST(AssetBrowserPresentationTests, BundleAppliesLabelFilterLikeSynchronousFilter)
{
    const auto items = SampleMaterials();
    const auto options = MaterialLabelOptions();

    const auto filtered = FilterAssetBrowserItems(items, options);
    EXPECT_EQ(ItemPaths(filtered),
              std::vector<std::string>({"Assets/Art/Hero2.mat", "Assets/Art/Nested/Hero3.mat"}));

    const auto bundle = BuildAssetBrowserPresentationBundle(items, nullptr, options);
    EXPECT_EQ(VisiblePaths(bundle), ItemPaths(filtered));
}

TEST(AssetBrowserPresentationTests, BundleAppliesImportLogFilterLikeSynchronousFilter)
{
    const auto items = SampleMaterials();
    AssetBrowserBuildOptions options;
    options.importLogFilter = 1; // warnings only

    const auto filtered = FilterAssetBrowserItems(items, options);
    const auto bundle = BuildAssetBrowserPresentationBundle(items, nullptr, options);
    EXPECT_EQ(VisiblePaths(bundle), ItemPaths(filtered));
    EXPECT_EQ(VisiblePaths(bundle),
              std::vector<std::string>({"Assets/Art/Hero2.mat", "Assets/Art/Nested/Hero3.mat"}));
}

// A2: warnings / errors / any-problem log filters over mixed diagnostics.
TEST(AssetBrowserPresentationTests, ImportLogFiltersDistinguishWarningsErrorsAndAny)
{
    const auto items = SampleMaterials();

    AssetBrowserBuildOptions warnings;
    warnings.importLogFilter = 1;
    EXPECT_EQ(ItemPaths(FilterAssetBrowserItems(items, warnings)),
              std::vector<std::string>({"Assets/Art/Hero2.mat", "Assets/Art/Nested/Hero3.mat"}));

    AssetBrowserBuildOptions errors;
    errors.importLogFilter = 2;
    EXPECT_EQ(ItemPaths(FilterAssetBrowserItems(items, errors)),
              std::vector<std::string>({"Assets/Art/Hero10.mat", "Assets/Art/Nested/Hero3.mat"}));

    AssetBrowserBuildOptions any;
    any.importLogFilter = 3;
    EXPECT_EQ(ItemPaths(FilterAssetBrowserItems(items, any)).size(), 3u);

    AssetBrowserBuildOptions none;
    none.importLogFilter = 0;
    EXPECT_EQ(ItemPaths(FilterAssetBrowserItems(items, none)).size(), 3u);
}

// A2 fallback: items that only carry the legacy max severity still filter;
// severity 2 is treated as error-only because the warning bit is unknown.
TEST(AssetBrowserPresentationTests, ImportLogFilterFallsBackToLegacySeverity)
{
    auto items = SampleMaterials();
    for (auto& item : items)
    {
        item.importHasWarning = false;
        item.importHasError = false;
    }

    AssetBrowserBuildOptions warnings;
    warnings.importLogFilter = 1;
    EXPECT_EQ(ItemPaths(FilterAssetBrowserItems(items, warnings)),
              std::vector<std::string>({"Assets/Art/Hero2.mat"}));

    AssetBrowserBuildOptions errors;
    errors.importLogFilter = 2;
    EXPECT_EQ(ItemPaths(FilterAssetBrowserItems(items, errors)),
              std::vector<std::string>({"Assets/Art/Hero10.mat", "Assets/Art/Nested/Hero3.mat"}));
}

// A4: shared query parsing, ':' and '=' forms, quoted values, round-trip.
TEST(AssetBrowserPresentationTests, SearchQueryParsesShortAndLongForms)
{
    const auto parsed = ParseAssetSearchQuery("hero t:Material l:outdoor");
    EXPECT_EQ(parsed.name, "hero");
    ASSERT_EQ(parsed.types.size(), 1u);
    EXPECT_EQ(parsed.types[0], AssetBrowserItemType::Material);
    ASSERT_EQ(parsed.labels.size(), 1u);
    EXPECT_EQ(parsed.labels[0], "outdoor");

    const auto longForms = ParseAssetSearchQuery("type=texture2d label=hero");
    ASSERT_EQ(longForms.types.size(), 1u);
    EXPECT_EQ(longForms.types[0], AssetBrowserItemType::Texture);
    ASSERT_EQ(longForms.labels.size(), 1u);
    EXPECT_EQ(longForms.labels[0], "hero");
}

TEST(AssetBrowserPresentationTests, SearchQueryParsesScopeAndImportLog)
{
    const auto warnings = ParseAssetSearchQuery("a:packages i:warnings");
    ASSERT_TRUE(warnings.scope.has_value());
    EXPECT_EQ(*warnings.scope, AssetBrowserSearchScope::Packages);
    EXPECT_EQ(warnings.importLogFilter, 1);

    const auto errors = ParseAssetSearchQuery("a=assets i:errors");
    ASSERT_TRUE(errors.scope.has_value());
    EXPECT_EQ(*errors.scope, AssetBrowserSearchScope::AllAssets);
    EXPECT_EQ(errors.importLogFilter, 2);

    const auto any = ParseAssetSearchQuery("i:all");
    EXPECT_EQ(any.importLogFilter, 3);
}

TEST(AssetBrowserPresentationTests, SearchQueryKeepsQuotedAndUnknownTokensAsName)
{
    const auto parsed = ParseAssetSearchQuery("rock \"hero mat\" x:custom");
    EXPECT_EQ(parsed.name, "rock hero mat x:custom");
    EXPECT_TRUE(parsed.types.empty());
    EXPECT_TRUE(parsed.labels.empty());
}

TEST(AssetBrowserPresentationTests, PackAndLabelTokensStayIndependent)
{
    const auto query = ParseAssetSearchQuery(R"(l:Shared l:"Day time" b:Shared pack:"UI icons" b:shared)");
    EXPECT_EQ(query.labels, (std::vector<std::string>{"Shared", "Day time"}));
    EXPECT_EQ(query.packNames, (std::vector<std::string>{"Shared", "UI icons"}));
    const auto restored = ParseAssetSearchQuery(BuildAssetSearchQueryText(query));
    EXPECT_EQ(restored.labels, query.labels);
    EXPECT_EQ(restored.packNames, query.packNames);
    EXPECT_TRUE(restored.name.empty());
    EXPECT_TRUE(ParseAssetSearchQuery(R"(b:"   ")").packNames.empty());
}

TEST(AssetBrowserPresentationTests, SearchQueryRoundTripsThroughText)
{
    const auto parsed = ParseAssetSearchQuery("hero t:Material l:outdoor i:warnings");
    const auto text = BuildAssetSearchQueryText(parsed);
    const auto reparsed = ParseAssetSearchQuery(text);
    EXPECT_EQ(reparsed.name, parsed.name);
    EXPECT_EQ(reparsed.types, parsed.types);
    EXPECT_EQ(reparsed.labels, parsed.labels);
    EXPECT_EQ(reparsed.importLogFilter, parsed.importLogFilter);
}

// A3: label list codec shared by panel and database key.
TEST(AssetBrowserPresentationTests, LabelCodecTrimsDedupesCaseInsensitively)
{
    const auto labels = ParseAssetBrowserLabels(" hero;prop ;HERO;; outdoor ");
    ASSERT_EQ(labels.size(), 3u);
    EXPECT_EQ(labels[0], "hero");
    EXPECT_EQ(labels[1], "prop");
    EXPECT_EQ(labels[2], "outdoor");

    EXPECT_EQ(JoinAssetBrowserLabels(labels), "hero;prop;outdoor");
    EXPECT_TRUE(ParseAssetBrowserLabels("").empty());
    EXPECT_TRUE(ParseAssetBrowserLabels(" ; ;").empty());
}

TEST(AssetBrowserPresentationTests, LabelReadUnionsCanonicalAndLegacyKeys)
{
    const std::map<std::string, std::string> settings{
        {"LABELS", "hero;prop"},
        {"labels", "legacy;HERO"},
    };
    const auto labels = ReadAssetBrowserLabels(settings);
    ASSERT_EQ(labels.size(), 3u);
    EXPECT_EQ(labels[0], "hero");
    EXPECT_EQ(labels[1], "prop");
    EXPECT_EQ(labels[2], "legacy");
}

// B2: root deduplication is path-segment aware (Art must not swallow Art2).
TEST(AssetBrowserPresentationTests, SearchRootsDedupeByPathSegment)
{
    const auto roots = DedupeAssetBrowserSearchRoots(
        {"Assets/Art", "Assets/Art/Nested", "Assets/Art2", "Assets/Art", "Assets/Art2/Sub"});
    ASSERT_EQ(roots.size(), 2u);
    EXPECT_EQ(roots[0], "Assets/Art");
    EXPECT_EQ(roots[1], "Assets/Art2");
}

TEST(AssetBrowserPresentationTests, CommittedPrefabAppearsAndMovesBeforeDatabasePublication)
{
    const auto assets = std::filesystem::temp_directory_path() / ("nullus_prefab_commit_" + NLS::Guid::New().ToString()) / "Assets";
    const auto prefabs = assets / "Prefabs";
    std::filesystem::create_directories(prefabs);
    std::ofstream(prefabs / "Other.prefab") << "other";
    auto items = BuildCurrentFolderAssetItems(assets, "Assets/Prefabs");
    ASSERT_EQ(items.size(), 1u);
    items.front().artifactPath = "cached-preview";

    const auto source = prefabs / "Cube.prefab";
    const auto destination = assets / source.filename();
    std::ofstream(source) << "cube";
    const auto meta = NLS::Core::AssetMeta::CreateForAsset(source);
    ASSERT_TRUE(meta.Save(NLS::Core::GetAssetMetaPath(source)));
    AssetBrowserBuildOptions options;
    options.selectedFolder = "Assets/Prefabs";
    const std::unordered_set<std::string> changes{"Assets/Prefabs/Cube.prefab", "Assets/Cube.prefab"};
    ASSERT_TRUE(ApplyAssetBrowserPrefabChanges(items, assets, changes, options));
    ASSERT_EQ(ItemPaths(items), (std::vector<std::string>{"Assets/Prefabs/Cube.prefab", "Assets/Prefabs/Other.prefab"}));
    EXPECT_EQ(items.front().assetId, meta.id);
    EXPECT_EQ(items.back().artifactPath, "cached-preview");
    EXPECT_FALSE(ApplyAssetBrowserPrefabChanges(items, assets, changes, options));

    std::filesystem::rename(source, destination);
    std::filesystem::rename(NLS::Core::GetAssetMetaPath(source), NLS::Core::GetAssetMetaPath(destination));
    EXPECT_TRUE(ApplyAssetBrowserPrefabChanges(items, assets, changes, options));
    EXPECT_EQ(ItemPaths(items), std::vector<std::string>{"Assets/Prefabs/Other.prefab"});
    options.selectedFolder = "Assets";
    std::vector<AssetBrowserItem> rootItems;
    ASSERT_TRUE(ApplyAssetBrowserPrefabChanges(rootItems, assets, changes, options));
    ASSERT_EQ(rootItems.size(), 1u);
    EXPECT_EQ(rootItems.front().assetId, meta.id);
    EXPECT_EQ(rootItems.front().dragResourcePath, "Assets/Cube.prefab");
    std::filesystem::remove_all(assets.parent_path());
}

TEST(AssetBrowserPresentationTests, FolderDropRejectsTheSourceDirectoryAndOccupiedDestinations)
{
    const auto root = std::filesystem::temp_directory_path() / ("nullus_folder_drop_" + NLS::Guid::New().ToString());
    const auto assets = root / "Assets";
    const auto prefabs = assets / "Prefabs";
    std::filesystem::create_directories(prefabs);
    AssetBrowserItem item;
    item.projectRelativePath = "Assets/Prefabs/Cube 3.prefab";
    item.absolutePath = root / item.projectRelativePath;
    std::ofstream(item.absolutePath) << "cube";

    EXPECT_FALSE(CanDropProjectBrowserItemIntoFolder(assets, item, prefabs, false));
    EXPECT_FALSE(CanDropProjectBrowserItemIntoFolder(assets, item, prefabs / ".", true));
    EXPECT_TRUE(CanDropProjectBrowserItemIntoFolder(assets, item, assets, false));
    std::ofstream(assets / "Cube 3.prefab.meta") << "existing";
    EXPECT_FALSE(CanDropProjectBrowserItemIntoFolder(assets, item, assets, false));
    std::ofstream(assets / "Cube 3.prefab") << "existing";
    EXPECT_TRUE(CanDropProjectBrowserItemIntoFolder(assets, item, assets, true));
    std::filesystem::remove_all(root);
}

TEST(AssetBrowserPresentationTests, NaturalLessOrdersDigitRunsNumerically)
{
    EXPECT_TRUE(AssetBrowserNaturalLess("Hero2", "Hero10"));
    EXPECT_FALSE(AssetBrowserNaturalLess("Hero10", "Hero2"));
    EXPECT_TRUE(AssetBrowserNaturalLess("a2b", "a10b"));
    EXPECT_TRUE(AssetBrowserNaturalLess("Hero", "Hero2"));
    EXPECT_FALSE(AssetBrowserNaturalLess("Hero2", "Hero2"));
}

// B1/B2: recursive search under selected roots, natural order, no duplicates.
TEST(AssetBrowserPresentationTests, RecursiveSearchCoversNestedFoldersOnce)
{
    const auto root = std::filesystem::temp_directory_path() / ("nullus_asset_browser_recursive_" + NLS::Guid::New().ToString());
    const auto writeFile = [&root](const std::string& relative)
    {
        const auto path = root / relative;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << "x";
    };
    writeFile("Assets/Art/Hero2.mat");
    writeFile("Assets/Art/Hero10.mat");
    writeFile("Assets/Art/Nested/Hero3.mat");
    writeFile("Assets/Art2/Hero2.mat");

    AssetBrowserBuildOptions options;
    options.searchQuery = "Hero";
    options.typeFilter = AssetBrowserItemType::Material;

    const auto oneRoot = BuildRecursiveFolderAssetItems(
        root, {"Assets/Art"}, nullptr, options);
    EXPECT_EQ(ItemPaths(oneRoot),
              std::vector<std::string>({
                  "Assets/Art/Hero2.mat",
                  "Assets/Art/Hero10.mat",
                  "Assets/Art/Nested/Hero3.mat",
              }));

    const auto nestedCovered = BuildRecursiveFolderAssetItems(
        root, {"Assets/Art", "Assets/Art/Nested", "Assets/Art2"}, nullptr, options);
    ASSERT_EQ(nestedCovered.size(), 4u);
    EXPECT_EQ(ItemPaths(nestedCovered)[3], "Assets/Art2/Hero2.mat");

    std::filesystem::remove_all(root);
}

// B2: only the latest queued request may publish; stale completions drop.
TEST(AssetBrowserPresentationTests, LatestRequestCoordinatorPublishesOnlyLatest)
{
    AssetBrowserLatestRequestCoordinator<int> coordinator;
    EXPECT_EQ(QueueAssetBrowserLatestRequest(coordinator, 1),
              AssetBrowserLatestRequestDisposition::StartNow);
    const auto activated = ActivateAssetBrowserLatestRequest(coordinator);
    ASSERT_TRUE(activated.has_value());
    EXPECT_EQ(*activated, 1);

    EXPECT_EQ(QueueAssetBrowserLatestRequest(coordinator, 2),
              AssetBrowserLatestRequestDisposition::PendingReplaced);
    EXPECT_EQ(QueueAssetBrowserLatestRequest(coordinator, 3),
              AssetBrowserLatestRequestDisposition::PendingReplaced);

    const auto stale = CompleteAssetBrowserLatestRequest(coordinator, 1);
    EXPECT_FALSE(stale.publish);
    ASSERT_TRUE(stale.nextKey.has_value());
    EXPECT_EQ(*stale.nextKey, 3);

    // The superseding request must be activated before it can complete.
    const auto reactivated = ActivateAssetBrowserLatestRequest(coordinator);
    ASSERT_TRUE(reactivated.has_value());
    EXPECT_EQ(*reactivated, 3);
    const auto fresh = CompleteAssetBrowserLatestRequest(coordinator, 3);
    EXPECT_TRUE(fresh.publish);
    EXPECT_FALSE(fresh.nextKey.has_value());
}

TEST(AssetBrowserPresentationTests, SearchActivityIgnoresScopeAlone)
{
    AssetBrowserBuildOptions options;
    options.searchScope = AssetBrowserSearchScope::AllAssets;
    EXPECT_FALSE(AssetBrowserSearchQueryIsActive(options));

    options.searchQuery = "hero";
    EXPECT_TRUE(AssetBrowserSearchQueryIsActive(options));

    options.searchQuery.clear();
    options.labels = {"hero"};
    EXPECT_TRUE(AssetBrowserSearchQueryIsActive(options));
}

TEST(AssetBrowserPresentationTests, PrefabTileSurvivesPublicationButNotReplacementAtTheSamePath)
{
    AssetBrowserItem item;
    item.kind = AssetBrowserItemKind::SourceAsset;
    item.type = AssetBrowserItemType::Prefab;
    item.projectRelativePath = "Assets/Prefabs/Cube.prefab";
    item.assetId = NLS::Core::AssetId::New();
    const auto before = BuildAssetBrowserThumbnailItemKey(item, 96u);
    item.artifactType = NLS::Core::ArtifactType::Prefab;
    item.subAssetKey = "prefab:Cube";
    EXPECT_EQ(BuildAssetBrowserThumbnailItemKey(item, 96u), before);
    item.projectRelativePath = "Assets/Cube.prefab";
    item.sourceAssetPath = item.projectRelativePath;
    EXPECT_EQ(BuildAssetBrowserThumbnailItemKey(item, 96u), before);
    item.assetId = NLS::Core::AssetId::New();
    EXPECT_NE(BuildAssetBrowserThumbnailItemKey(item, 96u), before);
}

TEST(AssetBrowserPresentationTests, AssetMutationKeepsPublishedTilesUntilReplacementIsReady)
{
    using namespace NLS::Editor;
    const auto mutation = BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::AssetDatabaseMutation);
    const auto start = PlanAssetDatabaseRefreshScheduling(false, mutation.refreshAssetDatabase, true, false);
    EXPECT_TRUE(start.startRefresh);
    EXPECT_TRUE(start.retainPublishedPresentation);
    const auto queued = PlanAssetDatabaseRefreshScheduling(false, mutation.refreshAssetDatabase, true, true);
    EXPECT_TRUE(queued.queueRefreshAfterInFlight);
    EXPECT_TRUE(queued.retainPublishedPresentation);
    const auto retry = PlanAssetDatabaseRefreshScheduling(false, mutation.refreshAssetDatabase, false, false);
    EXPECT_TRUE(retry.startRefresh);
    EXPECT_TRUE(retry.retainPublishedPresentation);
    EXPECT_TRUE(PlanAssetDatabaseRefreshScheduling(false, mutation.refreshAssetDatabase, false, true).retainPublishedPresentation);
    EXPECT_FALSE(PlanAssetDatabaseRefreshScheduling(false, false, false, false).retainPublishedPresentation);
    EXPECT_FALSE(PlanAssetDatabaseRefreshScheduling(true, mutation.refreshAssetDatabase, true, false).retainPublishedPresentation);
    const auto ready = BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::AssetDatabaseReady);
    EXPECT_TRUE(ready.rebuildCurrentFolderItems);
    EXPECT_FALSE(ready.clearCurrentFolderItemsBeforeAsyncRefresh);
}

TEST(AssetBrowserPresentationTests, InitialFolderUsesPublishedAssetsAndMutationsStillRequestARescan)
{
    using namespace NLS::Editor;
    const auto initial = BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::InitialBuild);
    EXPECT_TRUE(initial.rebuildFolderTree);
    EXPECT_TRUE(initial.rebuildCurrentFolderItems);
    EXPECT_FALSE(PlanAssetDatabaseRefreshScheduling(false, initial.refreshAssetDatabase, true, false).startRefresh);
    EXPECT_TRUE(PlanAssetDatabaseRefreshScheduling(false, initial.refreshAssetDatabase, false, false).startRefresh);

    const auto mutation = BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::AssetDatabaseMutation);
    EXPECT_TRUE(PlanAssetDatabaseRefreshScheduling(false, mutation.refreshAssetDatabase, true, false).startRefresh);
    EXPECT_TRUE(PlanAssetDatabaseRefreshScheduling(false, mutation.refreshAssetDatabase, false, true).queueRefreshAfterInFlight);
}

TEST(AssetBrowserPresentationTests, CameraNavigationDefersNewPreviewsAndRetiresReadbacks)
{
    AssetBrowserPostDrawThumbnailPumpInput input;
    input.nowSeconds = 5.0;
    input.sceneViewCameraNavigationActive = true;
    const auto moving = PlanAssetBrowserPostDrawThumbnailPump(input);
    EXPECT_FALSE(moving.allowGpuPreviewStart);
    EXPECT_FALSE(moving.allowHeavyGpuPreview);

    AssetBrowserHeavyGpuThumbnailPumpInput pending;
    pending.hasQueuedWork = true;
    pending.hasPreviewRenderer = true;
    pending.sceneViewCameraNavigationActive = true;
    pending.allowHeavyGpuPreview = moving.allowHeavyGpuPreview;
    pending.hasQueuedResourceContinuation = true;
    EXPECT_FALSE(PlanAssetBrowserHeavyGpuThumbnailPump(pending).shouldPump);
    pending.hasQueuedReadback = true;
    EXPECT_TRUE(PlanAssetBrowserHeavyGpuThumbnailPump(pending).shouldPump);

    input.sceneViewCameraNavigationActive = false;
    input.interactive = true;
    EXPECT_FALSE(PlanAssetBrowserPostDrawThumbnailPump(input).allowGpuPreviewStart);
    input.interactive = false;
    const auto idle = PlanAssetBrowserPostDrawThumbnailPump(input);
    EXPECT_TRUE(idle.allowGpuPreviewStart);
    EXPECT_TRUE(idle.allowHeavyGpuPreview);
}

TEST(AssetBrowserPresentationTests, ThumbnailGenerationFollowsNormalizedFolderAndRequestedSize)
{
    const auto initial = BuildAssetBrowserThumbnailGenerationScopeKey("Assets/Characters", 128u);
    EXPECT_EQ(initial, BuildAssetBrowserThumbnailGenerationScopeKey("Assets\\Characters/", 128u));
    EXPECT_NE(initial, BuildAssetBrowserThumbnailGenerationScopeKey("Assets/Characters/Props", 128u));
    EXPECT_NE(initial, BuildAssetBrowserThumbnailGenerationScopeKey("Assets/Characters", 64u));
}

TEST(AssetBrowserPresentationTests, RevealSeparatesResourcePathFromOpaqueChildKey)
{
    const auto relative = ResolveAssetBrowserRevealTarget("Models\\House.fbx#mesh:id/level/1");
    ASSERT_TRUE(relative);
    EXPECT_EQ(relative->sourcePath, "Assets/Models/House.fbx");
    EXPECT_EQ(relative->subAssetKey, "mesh:id/level/1");
    const auto project = ResolveAssetBrowserRevealTarget("Assets/Models/House.fbx");
    ASSERT_TRUE(project);
    EXPECT_EQ(project->sourcePath, relative->sourcePath);
    EXPECT_TRUE(project->subAssetKey.empty());
    AssetBrowserItem model;
    model.kind = AssetBrowserItemKind::SourceAsset;
    model.sourceAssetPath = project->sourcePath;
    model.subAssetKey = "prefab:House";
    EXPECT_TRUE(project->Matches(model));
    EXPECT_FALSE(relative->Matches(model));
    model.kind = AssetBrowserItemKind::GeneratedSubAsset;
    model.subAssetKey = relative->subAssetKey;
    EXPECT_TRUE(relative->Matches(model));
    EXPECT_FALSE(project->Matches(model));
    EXPECT_FALSE(ResolveAssetBrowserRevealTarget("Assets/../Outside.asset"));
    EXPECT_FALSE(ResolveAssetBrowserRevealTarget("../Outside.asset"));
    EXPECT_FALSE(ResolveAssetBrowserRevealTarget("C:/Other/House.fbx"));
    EXPECT_FALSE(ResolveAssetBrowserRevealTarget("Packages/pkg/icon.png"));
}

TEST(AssetBrowserPresentationTests, GridPagingKeepsColumnAtBothEndsOfAPartialGrid)
{
    const auto layout = ComputeAssetBrowserGridLayout(400.0f, 64.0f, 17, 14.0f);
    EXPECT_EQ(layout.PageTarget(8, 17, 300.0f, false), 3u);
    EXPECT_EQ(layout.PageTarget(8, 17, 300.0f, true), 13u);
    EXPECT_EQ(layout.PageTarget(1, 17, 300.0f, true), 16u);
    EXPECT_EQ(layout.PageTarget(13, 17, 300.0f, true), 13u);
}

TEST(AssetBrowserPresentationTests, GridRevealHonorsMarginsAndClampsShortViewports)
{
    const auto layout = ComputeAssetBrowserGridLayout(400.0f, 64.0f, 42, 14.0f);
    const auto offset = layout.Reveal(12, 0.0f, 130.0f);
    const auto rect = AssetBrowserGridLayoutCellRect(layout, 12, offset);
    EXPECT_GE(rect.min.y, 0.0f);
    EXPECT_LE(rect.max.y, 130.0f);
    EXPECT_FLOAT_EQ(layout.Reveal(12, offset, 130.0f), offset);
    EXPECT_FLOAT_EQ(layout.Reveal(0, offset, 130.0f), 0.0f);
    EXPECT_FLOAT_EQ(layout.Reveal(41, 0.0f, 130.0f), layout.contentHeight - 130.0f);
    EXPECT_FLOAT_EQ(layout.Reveal(12, offset, 40.0f), AssetBrowserGridLayoutCellRect(layout, 12, 0.0f).min.y);
}

TEST(AssetBrowserPresentationTests, ReflowKeepsTheFirstVisibleAssetAcrossColumnAndZoomChanges)
{
    const auto before = ComputeAssetBrowserGridLayout(400.0f, 64.0f, 128, 14.0f);
    const auto after = ComputeAssetBrowserGridLayout(350.0f, 96.0f, 128, 14.0f);
    const float offset = AssetBrowserGridLayoutCellRect(before, 20, 0.0f).min.y + 39.0f;
    const float next = after.ReflowOffset(before, offset, 128);
    const auto rect = AssetBrowserGridLayoutCellRect(after, 20, next);
    EXPECT_FLOAT_EQ(rect.min.y, -55.0f);
    EXPECT_FLOAT_EQ(rect.max.y, 55.0f);
    EXPECT_FLOAT_EQ(after.ReflowOffset(before, 0.0f, 128), 0.0f);
    EXPECT_FLOAT_EQ(before.ReflowOffset(before, offset, 128), offset);
}

TEST(AssetBrowserPresentationTests, OneColumnTreeUsesListKeysAndWheelSkipsTheSliderDeadBand)
{
    EXPECT_EQ(ResolveAssetBrowserContentViewMode(96.0f, false, false), AssetBrowserContentViewMode::List);
    EXPECT_EQ(ResolveAssetBrowserContentViewMode(96.0f, false, true), AssetBrowserContentViewMode::Grid);
    EXPECT_FLOAT_EQ(StepAssetBrowserThumbnailSize(16.0f, true), 32.0f);
    EXPECT_FLOAT_EQ(StepAssetBrowserThumbnailSize(24.0f, true), 39.0f);
    EXPECT_FLOAT_EQ(StepAssetBrowserThumbnailSize(36.0f, false), 16.0f);
    EXPECT_FLOAT_EQ(StepAssetBrowserThumbnailSize(96.0f, true), 96.0f);
    EXPECT_EQ(RestoreAssetBrowserSearchScope(3), AssetBrowserSearchScope::All);
}

TEST(AssetBrowserPresentationTests, ThumbnailDisplaySizeNormalizesSliderBands)
{
    EXPECT_FLOAT_EQ(ResolveAssetBrowserThumbnailDisplaySize(0.0f), 16.0f);
    EXPECT_FLOAT_EQ(ResolveAssetBrowserThumbnailDisplaySize(16.0f), 16.0f);
    EXPECT_FLOAT_EQ(ResolveAssetBrowserThumbnailDisplaySize(19.0f), 16.0f);
    EXPECT_FLOAT_EQ(ResolveAssetBrowserThumbnailDisplaySize(20.0f), 32.0f);
    EXPECT_FLOAT_EQ(ResolveAssetBrowserThumbnailDisplaySize(31.0f), 32.0f);
    EXPECT_FLOAT_EQ(ResolveAssetBrowserThumbnailDisplaySize(32.0f), 32.0f);
    EXPECT_FLOAT_EQ(ResolveAssetBrowserThumbnailDisplaySize(64.0f), 64.0f);
    EXPECT_FLOAT_EQ(ResolveAssetBrowserThumbnailDisplaySize(96.0f), 96.0f);
    EXPECT_FLOAT_EQ(ResolveAssetBrowserThumbnailDisplaySize(200.0f), 96.0f);
}

// D2: VerticalGrid geometry (10 margins, 12 min spacing, 15 row spacing).
TEST(AssetBrowserPresentationTests, GridLayoutMatchesVerticalGridExample)
{
    const auto wide = ComputeAssetBrowserGridLayout(400.0f, 64.0f, 11, 14.0f);
    EXPECT_EQ(wide.columns, 5u);
    EXPECT_EQ(wide.rows, 3u);
    EXPECT_FLOAT_EQ(wide.contentHeight, 284.0f);
    EXPECT_FLOAT_EQ(wide.cellHeight, 78.0f);
    EXPECT_FLOAT_EQ(wide.cellWidth, 64.0f);

    const auto narrow = ComputeAssetBrowserGridLayout(387.0f, 64.0f, 11, 14.0f);
    EXPECT_EQ(narrow.columns, 4u);
    EXPECT_EQ(narrow.rows, 3u);

    const auto fifthWide = AssetBrowserGridLayoutCellRect(wide, 4, 0.0f);
    EXPECT_FLOAT_EQ(fifthWide.min.y, 10.0f);
    const auto fifthNarrow = AssetBrowserGridLayoutCellRect(narrow, 4, 0.0f);
    EXPECT_FLOAT_EQ(fifthNarrow.min.y, 103.0f);
    EXPECT_LT(fifthNarrow.min.x, fifthWide.min.x);
}

TEST(AssetBrowserPresentationTests, ExpandedStripSkipsParentsAndKeepsContinuityAcrossRows)
{
    std::vector<AssetBrowserDisplayItem> items(6);
    for (size_t i = 0; i < items.size(); ++i)
    {
        items[i].groupId = i < 4 ? 1u : 2u;
        items[i].subAsset = i != 0 && i != 4;
    }

    const auto first = ResolveAssetBrowserGridRowGroupSegments(items, 0, 3);
    ASSERT_EQ(first.size(), 1u);
    EXPECT_EQ(first[0].range.begin, 1u);
    EXPECT_EQ(first[0].range.count, 2u);
    EXPECT_TRUE(first[0].trueSegmentStart);
    EXPECT_FALSE(first[0].trueSegmentEnd);

    const auto second = ResolveAssetBrowserGridRowGroupSegments(items, 3, 3);
    ASSERT_EQ(second.size(), 2u);
    EXPECT_FALSE(second[0].trueSegmentStart);
    EXPECT_TRUE(second[0].trueSegmentEnd);
    EXPECT_EQ(second[0].range.count, 1u);
    EXPECT_EQ(second[1].range.begin, 5u);
    EXPECT_TRUE(second[1].trueSegmentStart);
    EXPECT_TRUE(second[1].trueSegmentEnd);
}

TEST(AssetBrowserPresentationTests, GridLabelHeightFitsBodyFontLine)
{
    // The 11-point face the 14px band was authored for stays at 14.
    EXPECT_FLOAT_EQ(AssetBrowserGridLabelHeight(11.0f), 14.0f);
    // The editor body font (13) lays a line out at 1.25x, so a fixed 14px
    // band clipped the descenders under the icon.
    EXPECT_FLOAT_EQ(AssetBrowserGridLabelHeight(13.0f), 17.0f);
    const auto tall = ComputeAssetBrowserGridLayout(400.0f, 64.0f, 5, AssetBrowserGridLabelHeight(13.0f));
    EXPECT_FLOAT_EQ(tall.cellHeight, 81.0f);
}

TEST(AssetBrowserPresentationTests, AudioItemsAreThumbnailableAudioType)
{
    AssetBrowserItem item;
    item.kind = AssetBrowserItemKind::SourceAsset;
    item.projectRelativePath = "Assets/Audio/Theme.wav";
    item.sourceAssetPath = item.projectRelativePath;
    item.type = AssetBrowserItemTypeFromPathParserFileType(
        NLS::Utils::PathParser::GetFileType(item.projectRelativePath));
    EXPECT_EQ(item.type, AssetBrowserItemType::Audio);
    EXPECT_TRUE(CanGenerateAssetBrowserThumbnail(item));
    EXPECT_EQ(AssetBrowserGeneratedArtifactItemType(NLS::Core::ArtifactType::Audio),
              std::optional<AssetBrowserItemType>(AssetBrowserItemType::Audio));
}

TEST(AssetBrowserPresentationTests, SearchQueryParsesGlobAndPack)
{
    const auto parsed = ParseAssetSearchQuery("b:world glob:\"**/*.mat\"");
    ASSERT_EQ(parsed.packNames.size(), 1u);
    EXPECT_EQ(parsed.packNames[0], "world");
    EXPECT_EQ(parsed.pathGlob, "**/*.mat");
    EXPECT_TRUE(parsed.labels.empty());

    const auto reparsed = ParseAssetSearchQuery(BuildAssetSearchQueryText(parsed));
    EXPECT_EQ(reparsed.packNames, parsed.packNames);
    EXPECT_EQ(reparsed.pathGlob, parsed.pathGlob);
}

TEST(AssetBrowserPresentationTests, GlobMatchesSegmentsAndDoubleStar)
{
    EXPECT_TRUE(AssetBrowserPathMatchesGlob("Assets/Art/Hero.mat", "**/*.mat"));
    EXPECT_TRUE(AssetBrowserPathMatchesGlob("Assets/Art/Nested/Hero.mat", "Assets/**/*.mat"));
    EXPECT_TRUE(AssetBrowserPathMatchesGlob("Assets/Art/Hero2.mat", "Assets/Art/Hero?.mat"));
    EXPECT_FALSE(AssetBrowserPathMatchesGlob("Assets/Art/Hero2.mat", "Assets/*.mat"));
    EXPECT_FALSE(AssetBrowserPathMatchesGlob("Assets/Art/Hero.png", "**/*.mat"));
    EXPECT_TRUE(AssetBrowserPathMatchesGlob("assets/art/hero.MAT", "**/*.mat"));
}

TEST(AssetBrowserPresentationTests, PackAndGlobFiltersApplyTogether)
{
    auto items = SampleMaterials();
    items[0].packName = "world";
    items[1].packName = "world";
    items[2].packName = "other";

    AssetBrowserBuildOptions packOnly;
    packOnly.packNames = {"WORLD"};
    EXPECT_EQ(ItemPaths(FilterAssetBrowserItems(items, packOnly)).size(), 2u);

    AssetBrowserBuildOptions globOnly;
    globOnly.pathGlob = "**/Nested/*.mat";
    EXPECT_EQ(ItemPaths(FilterAssetBrowserItems(items, globOnly)),
              std::vector<std::string>({"Assets/Art/Nested/Hero3.mat"}));

    AssetBrowserBuildOptions both;
    both.packNames = {"world"};
    both.pathGlob = "**/*.mat";
    EXPECT_EQ(ItemPaths(FilterAssetBrowserItems(items, both)),
              std::vector<std::string>({"Assets/Art/Hero2.mat", "Assets/Art/Hero10.mat"}));
    EXPECT_TRUE(AssetBrowserSearchQueryIsActive(both));
}

TEST(AssetBrowserPresentationTests, SearchQueryParsesReferenceTarget)
{
    const auto parsed = ParseAssetSearchQuery("ref:\"Assets/Textures/Hero.png\"");
    ASSERT_EQ(parsed.referencedBy.size(), 1u);
    EXPECT_EQ(parsed.referencedBy[0], "Assets/Textures/Hero.png");

    const auto reparsed = ParseAssetSearchQuery(BuildAssetSearchQueryText(parsed));
    EXPECT_EQ(reparsed.referencedBy, parsed.referencedBy);
}

TEST(AssetBrowserPresentationTests, ReferencingSourcesFindsDirectReferences)
{
    using namespace NLS::Core;
    const auto textureId = AssetId(NLS::Guid::Parse("a2020202-0202-4202-8202-020202020202"));
    const auto materialId = AssetId(NLS::Guid::Parse("a3030303-0303-4303-8303-030303030303"));
    const auto otherId = AssetId(NLS::Guid::Parse("a4040404-0404-4404-8404-040404040404"));

    auto publication = std::make_shared<ImportedAssetDB::Publication>();
    ImportedAssetDB::PublishedSource texture;
    texture.manifest.sourcePath = "Assets/Textures/Hero.png";
    (*publication)[textureId] = texture;

    ImportedAssetDB::PublishedSource material;
    material.manifest.sourcePath = "Assets/Art/Hero2.mat";
    material.manifest.dependencies = {
        {AssetDependencyKind::SourceFileHash, "Assets/Art/Hero2.mat", "abc"},
        {AssetDependencyKind::SourceAssetGuid, textureId.ToString(), ""},
    };
    (*publication)[materialId] = material;

    ImportedAssetDB::PublishedSource other;
    other.manifest.sourcePath = "Assets/Art/Other.mat";
    other.manifest.dependencies = {
        {AssetDependencyKind::SourceFileHash, "Assets/Art/Other.mat", "def"},
    };
    (*publication)[otherId] = other;

    AssetDatabasePublishedState database;
    database.importedAssets = publication;

    const auto byPath = BuildAssetBrowserReferencingSources(database, "Assets/Textures/Hero.png");
    ASSERT_EQ(byPath.size(), 1u);
    EXPECT_TRUE(byPath.contains("Assets/Art/Hero2.mat"));

    const auto byGuid = BuildAssetBrowserReferencingSources(database, textureId.ToString());
    EXPECT_EQ(byGuid, byPath);

    EXPECT_TRUE(BuildAssetBrowserReferencingSources(database, "Assets/Missing.png").empty());

    // Matcher consumes the index: only referencing sources pass.
    auto items = SampleMaterials();
    AssetBrowserBuildOptions options;
    options.hasReferenceFilter = true;
    options.referencingSources = byPath;
    EXPECT_EQ(ItemPaths(FilterAssetBrowserItems(items, options)),
              std::vector<std::string>({"Assets/Art/Hero2.mat"}));
}

TEST(AssetBrowserPresentationTests, ExpandedFolderFilterHidesCollapsedDescendants)
{
    auto folderItem = [](const std::string& path) {
        AssetBrowserItem item;
        item.displayName = std::filesystem::path(path).filename().generic_string();
        item.projectRelativePath = path;
        item.kind = AssetBrowserItemKind::Folder;
        item.type = AssetBrowserItemType::Folder;
        return item;
    };
    const std::vector<AssetBrowserItem> items{
        folderItem("Assets/Art/Nested"),
        MakeMaterialItem("Assets/Art/Hero2.mat", {}, false, false),
        MakeMaterialItem("Assets/Art/Nested/Hero3.mat", {}, false, false),
    };

    const auto collapsed = FilterAssetBrowserItemsByExpandedFolders(
        items, "Assets/Art", {});
    EXPECT_EQ(ItemPaths(collapsed),
              std::vector<std::string>({"Assets/Art/Nested", "Assets/Art/Hero2.mat"}));

    const auto expanded = FilterAssetBrowserItemsByExpandedFolders(
        items, "Assets/Art", {"Assets/Art/Nested"});
    ASSERT_EQ(expanded.size(), 3u);

    // Segment boundary: expanding Art2 must not leak into Art.
    auto art2 = MakeMaterialItem("Assets/Art2/Hero.mat", {}, false, false);
    const auto withSibling = FilterAssetBrowserItemsByExpandedFolders(
        std::vector<AssetBrowserItem>{folderItem("Assets/Art2"), art2, items[1]},
        "Assets", {"Assets/Art2"});
    ASSERT_EQ(withSibling.size(), 2u);
    EXPECT_EQ(withSibling[1].projectRelativePath, "Assets/Art2/Hero.mat");
}

TEST(AssetBrowserPresentationTests, PackageRootsExcludeBuiltInShadersAndHidden)
{
    EditorAssetRoot assets{"Assets", false, "Assets", {}};
    EditorAssetRoot shaders{
        "Engine/Shaders", true, "Assets/Engine/Shaders", {}, "nullus-engine-asset:Assets/Engine/Shaders/"};
    EditorAssetRoot pkgA{"PkgA", true, "Packages/com.example.alpha", {}, "pkg-alpha"};
    EditorAssetRoot pkgB{"PkgB", true, "Packages/com.example.beta", {}, "pkg-beta"};

    EXPECT_FALSE(IsAssetBrowserPackageRoot(assets));
    EXPECT_FALSE(IsAssetBrowserPackageRoot(shaders));
    EXPECT_TRUE(IsAssetBrowserPackageRoot(pkgA));
    EXPECT_TRUE(IsAssetBrowserPackageRoot(pkgB));

    const std::vector<EditorAssetRoot> roots{assets, shaders, pkgA, pkgB};
    const auto all = FilterAssetBrowserPackageRoots(roots, {});
    ASSERT_EQ(all.size(), 2u);

    const auto filtered = FilterAssetBrowserPackageRoots(
        roots, {"Packages/com.example.alpha"});
    ASSERT_EQ(filtered.size(), 1u);
    EXPECT_EQ(filtered[0].mountPath.generic_string(), "Packages/com.example.beta");
}

TEST(AssetBrowserPresentationTests, GitStatusParserHandlesPorcelainForms)
{
    const auto status = ParseAssetBrowserGitStatus(
        " M Assets/Art/Hero2.mat\n"
        "A  Assets/Art/New.mat\n"
        "R  Assets/Art/Old.mat -> Assets/Art/Renamed.mat\n"
        "?? Assets/Art/Untracked.mat\n"
        "UU Assets/Art/Conflict.mat\n"
        " M \"Assets/Art/Spaced Name.mat\"\n"
        "bogus line\n");
    ASSERT_EQ(status.size(), 6u);
    EXPECT_EQ(status.at("Assets/Art/Hero2.mat"), " M");
    EXPECT_EQ(status.at("Assets/Art/New.mat"), "A ");
    EXPECT_EQ(status.at("Assets/Art/Renamed.mat"), "R ");
    EXPECT_EQ(status.at("Assets/Art/Untracked.mat"), "??");
    EXPECT_EQ(status.at("Assets/Art/Conflict.mat"), "UU");
    EXPECT_TRUE(status.contains("Assets/Art/Spaced Name.mat"));
}

TEST(AssetBrowserPresentationTests, VcsBadgeMapsStatuses)
{
    EXPECT_EQ(AssetBrowserVcsBadge(" M"), "M");
    EXPECT_EQ(AssetBrowserVcsBadge("MM"), "M");
    EXPECT_EQ(AssetBrowserVcsBadge("A "), "A");
    EXPECT_EQ(AssetBrowserVcsBadge("??"), "?");
    EXPECT_EQ(AssetBrowserVcsBadge("UU"), "!");
    EXPECT_EQ(AssetBrowserVcsBadge(" D"), "D");
    EXPECT_EQ(AssetBrowserVcsBadge("R "), "R");
    EXPECT_TRUE(AssetBrowserVcsBadge("  ").empty());
    EXPECT_TRUE(AssetBrowserVcsBadge("").empty());
}

TEST(AssetBrowserPresentationTests, SearchHitSubAssetVisibleUnderCollapsedParent)
{
    AssetBrowserItem parent;
    parent.displayName = "Hero.fbx";
    parent.projectRelativePath = "Assets/Art/Hero.fbx";
    parent.sourceAssetPath = parent.projectRelativePath;
    parent.kind = AssetBrowserItemKind::SourceAsset;
    parent.type = AssetBrowserItemType::Model;
    parent.hasGeneratedSubAssets = true;

    AssetBrowserItem child;
    child.displayName = "BodyMesh";
    child.projectRelativePath = "Assets/Art/Hero.fbx::mesh:Body";
    child.sourceAssetPath = parent.projectRelativePath;
    child.kind = AssetBrowserItemKind::GeneratedSubAsset;
    child.type = AssetBrowserItemType::Mesh;
    child.subAssetKey = "mesh:Body";

    const std::vector<AssetBrowserItem> items{parent, child};

    AssetBrowserBuildOptions searching;
    searching.searchQuery = "BodyMesh";
    const auto found = BuildFilteredAssetBrowserDisplayItems(items, {}, searching);
    ASSERT_EQ(found.size(), 2u);
    EXPECT_FALSE(found[0].subAsset);
    EXPECT_TRUE(found[1].subAsset);
    EXPECT_EQ(found[1].item.subAssetKey, "mesh:Body");

    // Browsing (no active query) keeps the collapsed parent's children hidden.
    const auto browsing = BuildFilteredAssetBrowserDisplayItems(items, {}, {});
    ASSERT_EQ(browsing.size(), 1u);
    EXPECT_EQ(browsing[0].item.projectRelativePath, "Assets/Art/Hero.fbx");
}

TEST(AssetBrowserPresentationTests, RecursiveSearchFoldersFirstAndGlobalCap)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_asset_browser_ff_" + NLS::Guid::New().ToString());
    const auto writeFile = [&root](const std::string& relative) {
        const auto path = root / relative;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << "x";
    };
    writeFile("Assets/Art/Hero2.mat");
    writeFile("Assets/Art/Hero10.mat");
    writeFile("Assets/Art/Nested/Hero3.mat");

    AssetBrowserBuildOptions options;
    options.searchQuery = "e";
    options.searchScope = AssetBrowserSearchScope::AllAssets;
    options.foldersFirst = true;
    options.searchResultCap = 2u;

    const auto items = BuildRecursiveFolderAssetItems(root, {"Assets/Art"}, nullptr, options);
    ASSERT_EQ(items.size(), 2u);
    EXPECT_EQ(items[0].kind, AssetBrowserItemKind::Folder);
    EXPECT_EQ(items[0].projectRelativePath, "Assets/Art/Nested");
    EXPECT_EQ(items[1].projectRelativePath, "Assets/Art/Hero2.mat");

    std::filesystem::remove_all(root);
}

TEST(AssetBrowserPresentationTests, ThumbnailRequestsFollowVisibleRowsAndExpandedSubAssets)
{
    AssetBrowserItem model;
    model.projectRelativePath = "Assets/Hero.gltf";
    model.sourceAssetPath = model.projectRelativePath;
    model.kind = AssetBrowserItemKind::SourceAsset;
    model.type = AssetBrowserItemType::Model;
    model.hasGeneratedSubAssets = true;

    auto child = model;
    child.kind = AssetBrowserItemKind::GeneratedSubAsset;
    child.subAssetKey = "mesh:Body";
    child.projectRelativePath += "::" + child.subAssetKey;
    child.type = AssetBrowserItemType::Mesh;
    auto folder = model;
    folder.kind = AssetBrowserItemKind::Folder;

    EXPECT_TRUE(SelectAssetBrowserThumbnailGenerationItems({model}, false).empty());
    const auto folded = SelectAssetBrowserThumbnailGenerationItems({model, folder}, true);
    ASSERT_EQ(folded.size(), 1u);
    EXPECT_EQ(folded.front().kind, AssetBrowserItemKind::SourceAsset);
    const auto expanded = SelectAssetBrowserThumbnailGenerationItems({child, model, child}, true);
    ASSERT_EQ(expanded.size(), 2u);
    EXPECT_EQ(expanded.front().subAssetKey, child.subAssetKey);
    EXPECT_EQ(expanded.back().kind, AssetBrowserItemKind::SourceAsset);

    auto adjacent = child;
    adjacent.subAssetKey = "mesh:Head";
    adjacent.projectRelativePath = model.sourceAssetPath + "::" + adjacent.subAssetKey;
    const auto scrolled = SelectAssetBrowserThumbnailGenerationItems({child, model}, true, {adjacent, folder, child});
    ASSERT_EQ(scrolled.size(), 3u);
    EXPECT_EQ(scrolled[0], child);
    EXPECT_EQ(scrolled[1], model);
    EXPECT_EQ(scrolled[2], adjacent);
    EXPECT_TRUE(SelectAssetBrowserThumbnailGenerationItems({}, false, {adjacent}).empty());
}

TEST(AssetBrowserPresentationTests, TextureWithoutBrowsableChildrenShowsNoFoldout)
{
    // A PNG can generate artifacts (its texture record is a dependency of the
    // generated material), but none of them are browsable children. The
    // extension-based hint must not produce an expand arrow that opens nothing.
    AssetBrowserItem texture;
    texture.displayName = "Render_Main_A.png";
    texture.projectRelativePath = "Assets/Textures/Render_Main_A.png";
    texture.sourceAssetPath = texture.projectRelativePath;
    texture.kind = AssetBrowserItemKind::SourceAsset;
    texture.type = AssetBrowserItemType::Texture;
    texture.hasGeneratedSubAssets = true;

    const auto display = BuildAssetBrowserDisplayItems({texture}, {});
    ASSERT_EQ(display.size(), 1u);
    EXPECT_EQ(display.front().childCount, 0u);
    EXPECT_FALSE(ShouldShowAssetBrowserSubAssetDisclosure(display.front()));

    // The same texture with a real Sprite child keeps its foldout.
    AssetBrowserItem sprite = texture;
    sprite.kind = AssetBrowserItemKind::GeneratedSubAsset;
    sprite.type = AssetBrowserItemType::Texture;
    sprite.subAssetKey = "sprite:main";
    sprite.projectRelativePath += "::" + sprite.subAssetKey;

    const auto withSprite = BuildAssetBrowserDisplayItems(
        {texture, sprite}, {texture.sourceAssetPath});
    ASSERT_EQ(withSprite.size(), 2u);
    EXPECT_EQ(withSprite.front().childCount, 1u);
    EXPECT_TRUE(ShouldShowAssetBrowserSubAssetDisclosure(withSprite.front()));
}

TEST(AssetBrowserPresentationTests, ItemTypeForArtifactPrefersArtifactTypeOverExtension)
{
    EXPECT_EQ(
        AssetBrowserItemTypeForArtifact(NLS::Core::ArtifactType::Material, "Assets/hero.png"),
        AssetBrowserItemType::Material);
    EXPECT_EQ(
        AssetBrowserItemTypeForArtifact(NLS::Core::ArtifactType::Unknown, "Assets/hero.fbx"),
        AssetBrowserItemType::Model);
    EXPECT_EQ(
        AssetBrowserItemTypeForArtifact(NLS::Core::ArtifactType::Unknown, "Assets/hero.png"),
        AssetBrowserItemType::Texture);
    EXPECT_EQ(
        AssetBrowserItemTypeForArtifact(NLS::Core::ArtifactType::Audio, "Assets/hero.png"),
        AssetBrowserItemType::Audio);
}

// A source Prefab has no sub-asset key of its own, yet its published artifact is exactly what a
// Hierarchy drop instantiates. Marking it "not imported" sent the drag down the pending-import
// branch, so dropping a .prefab source asset on the Hierarchy created nothing.
TEST(AssetBrowserPresentationTests, SourcePrefabDragPayloadReportsAnImportedArtifact)
{
    AssetBrowserItem item;
    item.displayName = "Crate.prefab";
    item.projectRelativePath = "Assets/Prefabs/Crate.prefab";
    item.sourceAssetPath = item.projectRelativePath;
    item.dragResourcePath = item.projectRelativePath;
    item.selectionResourcePath = item.projectRelativePath;
    item.absolutePath = "Assets/Prefabs/Crate.prefab";
    item.kind = AssetBrowserItemKind::SourceAsset;
    item.type = AssetBrowserItemType::Prefab;
    item.artifactType = NLS::Core::ArtifactType::Prefab;
    item.artifactPath = "Library/Artifacts/Crate/prefab/crate.nprefab";
    item.assetId = NLS::Core::AssetId::New();

    const auto payload = MakeAssetBrowserItemDragPayload(item, nullptr);
    ASSERT_TRUE(payload.has_value());
    EXPECT_EQ(payload->imported, 1u);
    EXPECT_EQ(GetEditorAssetDragPayloadSubAssetKey(*payload), "prefab:Crate");
    EXPECT_EQ(GetEditorAssetDragPayloadArtifactType(*payload), NLS::Core::ArtifactType::Prefab);
}

// A source asset without a published artifact still reports "not imported" so the drop can wait
// for the import instead of failing outright.
TEST(AssetBrowserPresentationTests, UnimportedSourceAssetDragPayloadStaysPending)
{
    AssetBrowserItem item;
    item.displayName = "Crate.prefab";
    item.projectRelativePath = "Assets/Prefabs/Crate.prefab";
    item.sourceAssetPath = item.projectRelativePath;
    item.dragResourcePath = item.projectRelativePath;
    item.selectionResourcePath = item.projectRelativePath;
    item.absolutePath = "Assets/Prefabs/Crate.prefab";
    item.kind = AssetBrowserItemKind::SourceAsset;
    item.type = AssetBrowserItemType::Prefab;
    item.assetId = NLS::Core::AssetId::New();

    const auto payload = MakeAssetBrowserItemDragPayload(item, nullptr);
    ASSERT_TRUE(payload.has_value());
    EXPECT_EQ(payload->imported, 0u);
}
