#include <gtest/gtest.h>

#include "Assets/ImporterRegistry.h"

namespace
{
NLS::Core::RegisteredImporter MakeEntry(
    const std::string& stableId, int priority, int fakeId,
    std::function<bool(const NLS::Core::AssetTypeDescriptor&)> canImport = {})
{
    NLS::Core::RegisteredImporter entry;
    entry.stableId = stableId;
    entry.selectionPriority = priority;
    entry.revision = std::to_string(fakeId);
    if (canImport)
        entry.canImport = [callback = std::move(canImport)](const auto& descriptor, const auto&)
        { return callback(descriptor); };
    entry.compile = [](const auto&, auto&)
    { return true; };
    return entry;
}

NLS::Core::AssetTypeDescriptor MakeDescriptor(const std::string& stableId, bool genericSerializer = false)
{
    NLS::Core::AssetTypeDescriptor descriptor;
    if (const auto* known = NLS::Core::AssetTypeRegistry::Get().FindById(stableId))
        descriptor = *known;
    descriptor.stableId = stableId;
    if (genericSerializer)
        descriptor.definition = NLS::Core::AssetDefinitionBinding{NLS::meta::InvalidTypeKey, "test", 1u, true};
    return descriptor;
}

} // namespace

TEST(ImporterRegistryTests, IsolatedRegistrationsLeaveProcessImportersIntact)
{
    auto& shared = NLS::Core::ImporterRegistry::Instance();
    const auto before = shared.FindByStableId("texture");
    {
        NLS::Core::ImporterRegistry local;
        EXPECT_TRUE(local.FindByStableId("texture").empty());
        ASSERT_TRUE(local.RegisterImporter(MakeEntry("texture", 1, 1)));
        EXPECT_EQ(shared.FindByStableId("texture"), before);
    }
    EXPECT_EQ(shared.FindByStableId("texture"), before);
}

TEST(ImporterRegistryTests, SelectsLowestPriorityEntryForStableId)
{
    NLS::Core::ImporterRegistry registry;
    ASSERT_TRUE(registry.RegisterImporter(MakeEntry("texture", 5, 5)));
    ASSERT_TRUE(registry.RegisterImporter(MakeEntry("texture", 1, 1)));

    const auto* selected = registry.SelectImporter(MakeDescriptor("texture"));
    ASSERT_NE(selected, nullptr);
    EXPECT_EQ(selected->revision, "1");
}

TEST(ImporterRegistryTests, DuplicateStableIdAndPriorityIsRejected)
{
    NLS::Core::ImporterRegistry registry;
    ASSERT_TRUE(registry.RegisterImporter(MakeEntry("texture", 1, 1)));

    std::string error;
    EXPECT_FALSE(registry.RegisterImporter(MakeEntry("texture", 1, 2), &error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(registry.FindByStableId("texture").size(), 1u);
}

TEST(ImporterRegistryTests, CanImportRejectionFallsThroughToNextCandidate)
{
    NLS::Core::ImporterRegistry registry;
    ASSERT_TRUE(registry.RegisterImporter(
        MakeEntry("texture", 1, 1, [](const NLS::Core::AssetTypeDescriptor&)
                  { return false; })));
    ASSERT_TRUE(registry.RegisterImporter(MakeEntry("texture", 2, 2)));

    const auto* selected = registry.SelectImporter(MakeDescriptor("texture"));
    ASSERT_NE(selected, nullptr);
    EXPECT_EQ(selected->revision, "2");
}

TEST(ImporterRegistryTests, GenericSerializerFallsBackToEmptyStableIdEntry)
{
    NLS::Core::ImporterRegistry registry;
    ASSERT_TRUE(registry.RegisterImporter(MakeEntry("", 7, 9)));
    ASSERT_TRUE(registry.RegisterImporter(MakeEntry("texture", 1, 1)));

    const auto* generic = registry.SelectImporter(MakeDescriptor("some-reflected-type", true));
    ASSERT_NE(generic, nullptr);
    EXPECT_EQ(generic->stableId, "");

    const auto* specific = registry.SelectImporter(MakeDescriptor("texture", true));
    ASSERT_NE(specific, nullptr);
    EXPECT_EQ(specific->stableId, "texture");
}

TEST(ImporterRegistryTests, ImportOrderCallbackDoesNotAffectSelectionPriority)
{
    NLS::Core::ImporterRegistry registry;
    auto entry = MakeEntry("texture", 1, 1);
    entry.importOrder = 9;
    const auto descriptor = MakeDescriptor("texture");
    EXPECT_EQ(entry.ImportOrder(descriptor), 9);
    entry.getImportOrder = [](const auto& type)
    { return type.stableId == "texture" ? 12 : 0; };
    ASSERT_TRUE(registry.RegisterImporter(std::move(entry)));
    ASSERT_TRUE(registry.RegisterImporter(MakeEntry("texture", 2, 2)));
    const auto* selected = registry.SelectImporter(descriptor);
    ASSERT_NE(selected, nullptr);
    EXPECT_EQ(selected->selectionPriority, 1);
    EXPECT_EQ(selected->ImportOrder(descriptor), 12);
}

TEST(ImporterRegistryTests, RejectsMismatchedRouteBeforeReservingPriority)
{
    NLS::Core::ImporterRegistry registry;
    auto entry = MakeEntry("texture", 1, 1);
    entry.loaderId = "texture";
    entry.codecId = "invalid-codec";
    std::string error;
    EXPECT_FALSE(registry.RegisterImporter(entry, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(registry.FindByStableId("texture").empty());
    const auto* descriptor = NLS::Core::AssetTypeRegistry::Get().FindById("texture");
    ASSERT_NE(descriptor, nullptr);
    ASSERT_FALSE(descriptor->artifactRoutes.empty());
    entry.loaderId = descriptor->artifactRoutes.front().loaderId;
    entry.codecId = descriptor->artifactRoutes.front().codecId;
    EXPECT_TRUE(registry.RegisterImporter(std::move(entry)));
}

TEST(ImporterRegistryTests, FilenameFiltersPrecedeCallbacksAndRetainTieOrder)
{
    NLS::Core::ImporterRegistry registry;
    size_t calls = 0;
    auto specific = MakeEntry("texture", 1, 7);
    specific.sourceFileType = "PNG";
    specific.prefix = "Hero";
    specific.suffix = "_n.png";
    specific.canImport = [&](const auto&, const auto& source)
    {
        ++calls;
        return source.filename() != "hero_skip_n.png";
    };
    ASSERT_TRUE(registry.RegisterImporter(std::move(specific)));
    ASSERT_TRUE(registry.RegisterImporter(MakeEntry("texture", 1, 8)));
    const auto descriptor = MakeDescriptor("texture");
    const auto* general = registry.SelectImporter(descriptor, "Assets/Other_n.png");
    ASSERT_NE(general, nullptr);
    EXPECT_EQ(general->revision, "8");
    EXPECT_EQ(calls, 0u);
    const auto* selected = registry.SelectImporter(descriptor, "Assets/Hero01_N.PNG");
    ASSERT_NE(selected, nullptr);
    EXPECT_EQ(selected->revision, "7");
    EXPECT_EQ(registry.SelectImporter(descriptor, "hero_skip_n.png"), general);
    EXPECT_EQ(calls, 2u);
}

TEST(ImporterRegistryTests, ScriptCollisionsAreRejectedAndManagedImportersStayInProcess)
{
    NLS::Core::ImporterRegistry registry;
    auto script = MakeEntry("texture", 6, 1);
    script.scriptedImporterClass = "ImageImporter";
    script.sourceFileType = ".png";
    script.requiresWorkerIsolation = true;
    EXPECT_FALSE(registry.RegisterImporter(script));
    script.requiresWorkerIsolation = false;
    ASSERT_TRUE(registry.RegisterImporter(script));
    const auto* selected = registry.SelectImporter(MakeDescriptor("texture"), "hero.png");
    ASSERT_NE(selected, nullptr);
    EXPECT_EQ(selected->selectionPriority, -1);
    script.scriptedImporterClass = "OtherImporter";
    script.prefix = "hero";
    EXPECT_FALSE(registry.RegisterImporter(script));
    auto plugin = MakeEntry("texture", 4, 2);
    plugin.pluginId = "native-extension";
    plugin.requiresWorkerIsolation = true;
    EXPECT_FALSE(registry.RegisterImporter(plugin));
    auto collision = MakeEntry("texture", 5, 2);
    collision.importerCollision = [](const auto& candidate)
    { return !candidate.scriptedImporterClass.empty(); };
    EXPECT_FALSE(registry.RegisterImporter(collision));
    EXPECT_FALSE(registry.RegisterImporter(MakeEntry("missing-type", 2, 3)));
}

TEST(ImporterRegistryTests, TextureDefaultsToTheImageAndExposesSpriteAsAnExplicitOutput)
{
    using namespace NLS::Core;
    ImporterRegistry registry;
    ASSERT_TRUE(registry.RegisterImporter(MakeEntry("texture", 1, 1)));
    const auto* texture = AssetTypeRegistry::Get().Find(AssetType::Texture);
    ASSERT_NE(texture, nullptr);
    const auto* importer = registry.SelectImporter(*texture, "icon.png");
    ASSERT_NE(importer, nullptr);
    EXPECT_EQ(importer->primaryArtifactType, ArtifactType::Texture);
    const auto* sprite = texture->FindRoute(ArtifactType::Sprite);
    ASSERT_NE(sprite, nullptr);
    EXPECT_EQ(sprite->loaderId, "sprite");
    EXPECT_EQ(sprite->codecId, "sprite");
    EXPECT_EQ(texture->FindRoute(ArtifactType::Sprite, "texture"), nullptr);
    EXPECT_EQ(texture->FindRoute(ArtifactType::Unknown), nullptr);
}

TEST(ImporterRegistryTests, GeneratedAndStandaloneMaterialsShareOneRuntimeRoute)
{
    using namespace NLS::Core;
    const auto& types = AssetTypeRegistry::Get();
    const auto* generated = types.Find(AssetType::ModelScene);
    ASSERT_NE(generated, nullptr);
    const auto* route = generated->FindRoute(ArtifactType::Material);
    ASSERT_NE(route, nullptr);
    const auto* runtime = types.FindRoute(ArtifactType::Material, "material", route->codecId);
    ASSERT_NE(runtime, nullptr);
    EXPECT_EQ(route->loaderId, runtime->loaderId);
    EXPECT_EQ(types.FindRoute(ArtifactType::Material, "material", "texture"), nullptr);
}

TEST(ImporterRegistryTests, BuiltinsUseDescriptorRoutesAndPlatformDeclarations)
{
    auto& registry = NLS::Core::ImporterRegistry::Instance();
    const auto& types = NLS::Core::AssetTypeRegistry::Get();
    const auto* model = types.FindById("model-scene");
    const auto* scene = types.FindById("scene");
    ASSERT_TRUE(model && scene);
    const auto* modelImporter = registry.SelectImporter(*model, "Hero.gltf");
    const auto* sceneImporter = registry.SelectImporter(*scene, "Main.scene");
    ASSERT_TRUE(modelImporter && sceneImporter);
    EXPECT_TRUE(modelImporter->requiresWorkerIsolation);
    EXPECT_TRUE(modelImporter->hasDependencyOnTargetPlatform);
    EXPECT_EQ(modelImporter->primaryArtifactType, NLS::Core::ArtifactType::Prefab);
    EXPECT_EQ(modelImporter->importerVersion, model->importerVersion);
    EXPECT_FALSE(sceneImporter->requiresWorkerIsolation);
    EXPECT_FALSE(sceneImporter->hasDependencyOnTargetPlatform);
    EXPECT_EQ(sceneImporter->loaderId, scene->artifactRoutes.front().loaderId);
}

TEST(ImporterRegistryTests, UnknownStableIdSelectsNothing)
{
    NLS::Core::ImporterRegistry registry;
    ASSERT_TRUE(registry.RegisterImporter(MakeEntry("texture", 1, 1)));
    EXPECT_EQ(registry.SelectImporter(MakeDescriptor("mesh")), nullptr);
}
