#include <Guid.h>
#include <gtest/gtest.h>

#include "Rendering/Assets/StaticMeshLODSettings.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Assets/MeshReduction.h"
#include "Rendering/Assets/StaticMeshBuilder.h"
#include "Rendering/Assets/StaticMeshCookBuilder.h"

#include <cstring>
#include <filesystem>
#include <fstream>

namespace
{
using NLS::Render::BuildStaticMeshLODTargetRatios;
using NLS::Render::StaticMeshLODSourceKind;
using NLS::Render::StaticMeshLODSettingsRegistry;
using NLS::Render::StaticMeshSourceAsset;
using NLS::Render::StaticMeshSourceModel;
using NLS::Render::StaticMeshLODGroupPreset;
using NLS::Render::ValidateStaticMeshSourceAsset;
using NLS::Render::DeserializeMeshArtifactBundle;
using NLS::Render::MeshArtifactBundle;
using NLS::Render::MeshArtifactLODResource;
using NLS::Render::SerializeMeshArtifactBundle;
using NLS::Render::ReduceMeshArtifact;
using NLS::Render::BuildStaticMeshLODArtifact;
using NLS::Render::LoadMeshArtifact;
using NLS::Render::LoadMeshArtifactBundle;
using NLS::Render::SelectMeshArtifactLOD;
using NLS::Render::StaticMeshCookRequest;
using NLS::Render::BuildStaticMeshCookArtifact;

// A closed solid so meshopt has real volume to collapse. A flat single-sided
// plane is intentionally rejected by the LOD builder's error budget: merging
// coplanar triangles contributes nothing to the silhouette, so the strict path
// reports "over budget" instead of baking a degenerate level.
NLS::Render::MeshArtifactData MakeSubdividedCube(
    const uint32_t cellsPerSide,
    const uint32_t materialIndex = 0u)
{
    NLS::Render::MeshArtifactData mesh;
    mesh.materialIndex = materialIndex;
    const float extent = 1.0f;
    const uint32_t side = cellsPerSide + 1u;

    const auto emitFace = [&](const float nx, const float ny, const float nz)
    {
        const uint32_t baseVertex = static_cast<uint32_t>(mesh.vertices.size());
        for (uint32_t v = 0u; v < side; ++v)
        {
            for (uint32_t u = 0u; u < side; ++u)
            {
                const float s = (static_cast<float>(u) / static_cast<float>(cellsPerSide)) * 2.0f - 1.0f;
                const float t = (static_cast<float>(v) / static_cast<float>(cellsPerSide)) * 2.0f - 1.0f;
                NLS::Render::Vertex vertex {};
                if (nx != 0.0f)
                {
                    vertex.position[0] = extent * nx;
                    vertex.position[1] = s;
                    vertex.position[2] = t;
                }
                else if (ny != 0.0f)
                {
                    vertex.position[0] = s;
                    vertex.position[1] = extent * ny;
                    vertex.position[2] = t;
                }
                else
                {
                    vertex.position[0] = s;
                    vertex.position[1] = t;
                    vertex.position[2] = extent * nz;
                }
                vertex.normals[0] = nx;
                vertex.normals[1] = ny;
                vertex.normals[2] = nz;
                mesh.vertices.push_back(vertex);
            }
        }
        for (uint32_t v = 0u; v < cellsPerSide; ++v)
        {
            for (uint32_t u = 0u; u < cellsPerSide; ++u)
            {
                const uint32_t topLeft = baseVertex + v * side + u;
                mesh.indices.insert(mesh.indices.end(), {
                    topLeft, topLeft + side, topLeft + 1u,
                    topLeft + 1u, topLeft + side, topLeft + side + 1u});
            }
        }
    };

    emitFace(0.0f, 1.0f, 0.0f);
    emitFace(0.0f, -1.0f, 0.0f);
    emitFace(1.0f, 0.0f, 0.0f);
    emitFace(-1.0f, 0.0f, 0.0f);
    emitFace(0.0f, 0.0f, 1.0f);
    emitFace(0.0f, 0.0f, -1.0f);
    return mesh;
}

TEST(StaticMeshLODTests, SubMeshRangesRoundTripAcrossReductionAndLegacyPayloads)
{
    using namespace NLS::Render;
    auto mesh = MakeSubdividedCube(3u, 7u);
    const auto half = static_cast<uint32_t>(mesh.indices.size() / 2u);
    auto old = DeserializeMeshArtifact(SerializeMeshArtifact(mesh));
    ASSERT_TRUE(old);
    EXPECT_EQ(old->materialIndex, 7u);
    EXPECT_TRUE(old->subMeshes.empty());
    mesh.subMeshes = {{0, half, 7}, {half, half, 13}};
    auto reduced = ReduceMeshArtifact(mesh, 18u);
    ASSERT_TRUE(reduced);
    ASSERT_EQ(reduced->subMeshes.size(), 2u);
    EXPECT_EQ(reduced->subMeshes[0].materialIndex, 7u);
    EXPECT_EQ(reduced->subMeshes[1].materialIndex, 13u);
    EXPECT_EQ(reduced->subMeshes[1].firstIndex, reduced->subMeshes[0].indexCount);
    EXPECT_EQ(reduced->subMeshes[1].firstIndex + reduced->subMeshes[1].indexCount, reduced->indices.size());
    EXPECT_LE(reduced->indices.size(), 54u);
    MeshArtifactBundle bundle;
    bundle.lodResources = {{mesh, 1.0f}, {*reduced, 0.5f}};
    auto roundTrip = DeserializeMeshArtifactBundle(SerializeMeshArtifactBundle(bundle));
    ASSERT_TRUE(roundTrip);
    ASSERT_EQ(roundTrip->lodResources.size(), 2u);
    EXPECT_EQ(roundTrip->lodResources[0].mesh.subMeshes, mesh.subMeshes);
    EXPECT_EQ(roundTrip->lodResources[1].mesh.subMeshes, reduced->subMeshes);
    EXPECT_EQ(roundTrip->lodResources[0].mesh.indices, mesh.indices);
}

TEST(StaticMeshLODTests, RejectsInvalidSubMeshCoverageAndVertexReferences)
{
    using namespace NLS::Render;
    auto mesh = MakeSubdividedCube(1u);
    mesh.subMeshes = {{0, 18, 0}, {15, 18, 1}};
    EXPECT_TRUE(SerializeMeshArtifactPayload(mesh).empty());
    mesh.subMeshes[1] = {18, 21, 1};
    EXPECT_TRUE(SerializeMeshArtifactPayload(mesh).empty());
    mesh.subMeshes[1] = {18, 18, 1};
    EXPECT_FALSE(ReduceMeshArtifact(mesh, 1u));
    mesh.indices.back() = static_cast<uint32_t>(mesh.vertices.size());
    EXPECT_TRUE(SerializeMeshArtifactPayload(mesh).empty());
}

TEST(StaticMeshLODTests, BuiltinPresetsMatchUE426Defaults)
{
    const StaticMeshLODSettingsRegistry registry;

    const auto* none = registry.Find("None");
    ASSERT_NE(none, nullptr);
    EXPECT_EQ(none->numLODs, 1u);

    const auto* architecture = registry.Find("LevelArchitecture");
    ASSERT_NE(architecture, nullptr);
    EXPECT_EQ(architecture->numLODs, 4u);
    EXPECT_FLOAT_EQ(architecture->lodPercentTriangles, 50.0f);
    EXPECT_FLOAT_EQ(architecture->pixelError, 12.0f);

    const auto* smallProp = registry.Find("SmallProp");
    ASSERT_NE(smallProp, nullptr);
    EXPECT_EQ(smallProp->numLODs, 4u);
    EXPECT_FLOAT_EQ(smallProp->lodPercentTriangles, 50.0f);
    EXPECT_FLOAT_EQ(smallProp->pixelError, 10.0f);

    const auto* highDetail = registry.Find("HighDetail");
    ASSERT_NE(highDetail, nullptr);
    EXPECT_EQ(highDetail->numLODs, 6u);
    EXPECT_FLOAT_EQ(highDetail->lodPercentTriangles, 50.0f);
    EXPECT_FLOAT_EQ(highDetail->pixelError, 6.0f);
}

TEST(StaticMeshLODTests, PresetTargetsAreCumulativeFromLOD0)
{
    const StaticMeshLODSettingsRegistry registry;
    const auto* preset = registry.Find("SmallProp");
    ASSERT_NE(preset, nullptr);

    const auto ratios = BuildStaticMeshLODTargetRatios(*preset);

    ASSERT_EQ(ratios.size(), 4u);
    EXPECT_FLOAT_EQ(ratios[0], 1.0f);
    EXPECT_FLOAT_EQ(ratios[1], 0.5f);
    EXPECT_FLOAT_EQ(ratios[2], 0.25f);
    EXPECT_FLOAT_EQ(ratios[3], 0.125f);
}

TEST(StaticMeshLODTests, ErrorDrivenRatiosPreserveDefaultPresetSchedule)
{
    const StaticMeshLODSettingsRegistry registry;
    const auto* preset = registry.Find("LevelArchitecture");
    ASSERT_NE(preset, nullptr);

    // The authored auto screen sizes (0.5, 0.25, 0.125) are exactly what the
    // percentage preset was tuned for, so the error derivation must reproduce it.
    const auto percentage = BuildStaticMeshLODTargetRatios(*preset);
    const auto errorDriven = BuildStaticMeshLODTargetRatios(
        *preset,
        { {1.0f, 0.5f, 0.25f, 0.125f}, 1080.0f });

    ASSERT_EQ(errorDriven.size(), percentage.size());
    for (size_t index = 0u; index < percentage.size(); ++index)
    {
        EXPECT_NEAR(errorDriven[index], percentage[index], 1e-3f)
            << "Default thresholds must keep the UE 4.26 ladder.";
    }
}

TEST(StaticMeshLODTests, ErrorDrivenRatiosBackOffWhenThresholdsGetCloser)
{
    const StaticMeshLODSettingsRegistry registry;
    const auto* preset = registry.Find("LevelArchitecture");
    ASSERT_NE(preset, nullptr);

    // Levels that stay large on screen (screen size close to 1.0) tolerate much
    // less relative error, so the derived triangle ratio must stay far above the
    // percentage ladder instead of aggressively stripping detail.
    const auto ratios = BuildStaticMeshLODTargetRatios(
        *preset,
        { {1.0f, 0.9f, 0.8f, 0.7f}, 1080.0f });

    ASSERT_EQ(ratios.size(), 4u);
    for (size_t index = 1u; index < ratios.size(); ++index)
    {
        EXPECT_GT(ratios[index], 0.5f)
            << "Near-camera levels must not be simplified as hard as distant ones.";
        EXPECT_LE(ratios[index], ratios[index - 1u])
            << "Target density must stay monotonically non-increasing.";
    }
}

TEST(StaticMeshLODTests, ErrorDrivenRatiosGoDeeperForSmallOnScreenLevels)
{
    const StaticMeshLODSettingsRegistry registry;
    const auto* preset = registry.Find("LevelArchitecture");
    ASSERT_NE(preset, nullptr);

    // Levels that are tiny on screen can afford more error, so the derivation
    // is allowed to keep fewer triangles than the percentage ladder.
    const auto ratios = BuildStaticMeshLODTargetRatios(
        *preset,
        { {1.0f, 0.1f, 0.05f, 0.02f}, 1080.0f });

    ASSERT_EQ(ratios.size(), 4u);
    EXPECT_LT(ratios[1], 0.5f);
    EXPECT_LE(ratios[3], ratios[1]);
}

TEST(StaticMeshLODTests, ErrorDrivenRatiosRequirePixelError)
{
    const StaticMeshLODGroupPreset noError { "None", 3u, 50.0f, 0.0f };
    const auto ratios = BuildStaticMeshLODTargetRatios(
        noError,
        { {1.0f, 0.9f, 0.8f}, 1080.0f });

    ASSERT_EQ(ratios.size(), 3u);
    EXPECT_FLOAT_EQ(ratios[0], 1.0f);
    EXPECT_FLOAT_EQ(ratios[1], 0.5f);
    EXPECT_FLOAT_EQ(ratios[2], 0.25f);
}

TEST(StaticMeshLODTests, SourceAssetRequiresLOD0)
{
    const StaticMeshSourceAsset asset;

    const auto validation = ValidateStaticMeshSourceAsset(asset);

    EXPECT_FALSE(validation.valid);
    ASSERT_EQ(validation.diagnostics.size(), 1u);
    EXPECT_EQ(validation.diagnostics[0], "static-mesh-lod0-missing");
}

TEST(StaticMeshLODTests, SourceAssetRequiresStrictlyDescendingScreenSizes)
{
    StaticMeshSourceAsset asset;
    asset.sourceModels = {
        StaticMeshSourceModel {StaticMeshLODSourceKind::Imported, 1.0f},
        StaticMeshSourceModel {StaticMeshLODSourceKind::Generated, 1.0f}};

    const auto validation = ValidateStaticMeshSourceAsset(asset);

    EXPECT_FALSE(validation.valid);
    ASSERT_EQ(validation.diagnostics.size(), 1u);
    EXPECT_EQ(validation.diagnostics[0], "static-mesh-lod-screen-size-not-descending");
}

TEST(StaticMeshLODTests, ValidSourceAssetPreservesLevelProvenance)
{
    StaticMeshSourceAsset asset;
    asset.sourceModels = {
        StaticMeshSourceModel {StaticMeshLODSourceKind::Imported, 1.0f},
        StaticMeshSourceModel {StaticMeshLODSourceKind::Authored, 0.5f},
        StaticMeshSourceModel {StaticMeshLODSourceKind::Generated, 0.25f}};

    const auto validation = ValidateStaticMeshSourceAsset(asset);

    EXPECT_TRUE(validation.valid);
    EXPECT_TRUE(validation.diagnostics.empty());
    EXPECT_EQ(asset.sourceModels[1].sourceKind, StaticMeshLODSourceKind::Authored);
    EXPECT_EQ(asset.sourceModels[2].sourceKind, StaticMeshLODSourceKind::Generated);
}

TEST(StaticMeshLODTests, MultiLODArtifactRoundTripsAllLevels)
{
    MeshArtifactBundle bundle;
    bundle.lodResources = {
        MeshArtifactLODResource {{}, 1.0f},
        MeshArtifactLODResource {{}, 0.5f}};
    bundle.lodResources[0].mesh.materialIndex = 2u;
    bundle.lodResources[1].mesh.materialIndex = 7u;

    const auto bytes = SerializeMeshArtifactBundle(bundle);
    const auto decoded = DeserializeMeshArtifactBundle(bytes);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->lodResources.size(), 2u);
    EXPECT_FLOAT_EQ(decoded->lodResources[0].screenSize, 1.0f);
    EXPECT_FLOAT_EQ(decoded->lodResources[1].screenSize, 0.5f);
    EXPECT_EQ(decoded->lodResources[0].mesh.materialIndex, 2u);
    EXPECT_EQ(decoded->lodResources[1].mesh.materialIndex, 7u);
}

TEST(StaticMeshLODTests, StrictReductionRefusesToDecimateBelowErrorBudget)
{
    // 8 separate quads: meshopt cannot merge disjoint components, so the strict
    // path must report failure instead of falling back to index decimation that
    // punches triangles out of the surface.
    NLS::Render::MeshArtifactData source;
    for (uint32_t quad = 0u; quad < 8u; ++quad)
    {
        const float x = static_cast<float>(quad) * 2.0f;
        const uint32_t base = static_cast<uint32_t>(source.vertices.size());
        source.vertices.push_back({{x, 0.0f, 0.0f}, {}, {}, {}, {}});
        source.vertices.push_back({{x + 1.0f, 0.0f, 0.0f}, {}, {}, {}, {}});
        source.vertices.push_back({{x + 1.0f, 1.0f, 0.0f}, {}, {}, {}, {}});
        source.vertices.push_back({{x, 1.0f, 0.0f}, {}, {}, {}, {}});
        source.indices.insert(source.indices.end(), {
            base, base + 1u, base + 2u,
            base, base + 2u, base + 3u});
    }

    const auto strict = NLS::Render::ReduceMeshArtifactWithinError(source, 1u, 0.003f);
    EXPECT_FALSE(strict.has_value())
        << "A surface that cannot be simplified inside the budget must be dropped, not decimated.";

    // The legacy helper keeps the decimation fallback for non-LOD callers.
    const auto legacy = ReduceMeshArtifact(source, 1u);
    ASSERT_TRUE(legacy.has_value());
    EXPECT_LE(legacy->indices.size(), 3u);
}

TEST(StaticMeshLODTests, StrictReductionKeepsConnectedSurfaceIntact)
{
    const auto source = MakeSubdividedCube(16u, 0u);
    const auto sourceTriangleCount = source.indices.size() / 3u;

    // A single strict budget cannot collapse very regular geometry: meshopt needs a
    // wider error allowance before it will merge coplanar/boxy surfaces at all.
    // That is exactly why the builder uses a ladder instead of one fixed value.
    const auto strictOnly = NLS::Render::ReduceMeshArtifactWithinError(
        source,
        sourceTriangleCount / 4u,
        0.005f);
    EXPECT_FALSE(strictOnly.has_value())
        << "A flat-ish boxy solid is not reducible inside a silhouette-safe budget.";

    // The builder's actual path relaxes the budget until the level can be produced.
    StaticMeshSourceAsset asset;
    asset.lodGroup = "SmallProp";
    const auto built = BuildStaticMeshLODArtifact(asset, source);
    ASSERT_TRUE(built.success);
    ASSERT_GE(built.bundle.lodResources.size(), 2u)
        << "The ladder must still yield usable levels for regular geometry.";
    for (size_t index = 1u; index < built.bundle.lodResources.size(); ++index)
    {
        EXPECT_GE(built.bundle.lodResources[index].mesh.indices.size() / 3u, 12u)
            << "The minimum triangle floor still applies after relaxing the budget.";
        EXPECT_LT(
            built.bundle.lodResources[index].mesh.indices.size(),
            built.bundle.lodResources[index - 1u].mesh.indices.size());
    }
}

TEST(StaticMeshLODTests, MeshReductionPreservesMaterialAndValidIndices)
{
    const std::vector<NLS::Render::Vertex> vertices {
        {{0.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
        {{1.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
        {{1.0f, 1.0f, 0.0f}, {}, {}, {}, {}},
        {{0.0f, 1.0f, 0.0f}, {}, {}, {}, {}}
    };
    const NLS::Render::MeshArtifactData source {
        vertices,
        {0u, 1u, 2u, 0u, 2u, 3u},
        9u};

    const auto reduced = ReduceMeshArtifact(source, 1u);

    ASSERT_TRUE(reduced.has_value());
    EXPECT_LE(reduced->indices.size(), 3u);
    EXPECT_EQ(reduced->materialIndex, 9u);
    for (const auto index : reduced->indices)
        EXPECT_LT(index, reduced->vertices.size());
}

TEST(StaticMeshLODTests, MeshReductionRejectsEmptyAndInvalidInput)
{
    EXPECT_FALSE(ReduceMeshArtifact({}, 1u).has_value());

    NLS::Render::MeshArtifactData invalid;
    invalid.vertices.resize(3u);
    invalid.indices = {0u, 1u, 3u};
    EXPECT_FALSE(ReduceMeshArtifact(invalid, 1u).has_value());
}

TEST(StaticMeshLODTests, MeshReductionKeepsFullTopologyWhenTargetIsAtLeastSource)
{
    const std::vector<NLS::Render::Vertex> vertices {
        {{0.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
        {{1.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
        {{1.0f, 1.0f, 0.0f}, {}, {}, {}, {}}
    };
    const NLS::Render::MeshArtifactData source {
        vertices,
        {0u, 1u, 2u},
        4u};

    const auto reduced = ReduceMeshArtifact(source, 10u);

    ASSERT_TRUE(reduced.has_value());
    EXPECT_EQ(reduced->indices, source.indices);
    EXPECT_EQ(reduced->vertices.size(), source.vertices.size());
    EXPECT_EQ(reduced->materialIndex, source.materialIndex);
}

TEST(StaticMeshLODTests, MeshReductionIsDeterministic)
{
    const std::vector<NLS::Render::Vertex> vertices {
        {{0.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
        {{1.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
        {{1.0f, 1.0f, 0.0f}, {}, {}, {}, {}},
        {{0.0f, 1.0f, 0.0f}, {}, {}, {}, {}}
    };
    const NLS::Render::MeshArtifactData source {
        vertices,
        {0u, 1u, 2u, 0u, 2u, 3u},
        2u};

    const auto first = ReduceMeshArtifact(source, 1u);
    const auto second = ReduceMeshArtifact(source, 1u);

    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(first->indices, second->indices);
    ASSERT_EQ(first->vertices.size(), second->vertices.size());
    EXPECT_EQ(
        std::memcmp(
            first->vertices.data(),
            second->vertices.data(),
            first->vertices.size() * sizeof(NLS::Render::Vertex)),
        0);
}

TEST(StaticMeshLODTests, StaticMeshBuilderAlwaysEmitsLOD0WithoutLODData)
{
    const NLS::Render::MeshArtifactData lod0 {
        {{{0.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
         {{1.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
         {{0.0f, 1.0f, 0.0f}, {}, {}, {}, {}}},
        {0u, 1u, 2u},
        3u};

    const auto result = BuildStaticMeshLODArtifact({}, lod0);

    ASSERT_TRUE(result.success);
    ASSERT_EQ(result.bundle.lodResources.size(), 1u);
    EXPECT_EQ(result.bundle.lodResources[0].mesh.indices, lod0.indices);
    EXPECT_EQ(result.bundle.lodResources[0].mesh.materialIndex, 3u);
}

TEST(StaticMeshLODTests, StaticMeshBuilderGeneratesPresetLODsDeterministically)
{
    // 32x32 grid = 2048 triangles in one connected component so meshopt can
    // actually collapse it inside the error budget.
    const auto lod0 = MakeSubdividedCube(32u, 5u);

    StaticMeshSourceAsset source;
    source.lodGroup = "SmallProp";
    const auto first = BuildStaticMeshLODArtifact(source, lod0);
    const auto second = BuildStaticMeshLODArtifact(source, lod0);

    ASSERT_TRUE(first.success);
    ASSERT_TRUE(second.success);
    ASSERT_EQ(first.bundle.lodResources.size(), 4u);
    ASSERT_EQ(second.bundle.lodResources.size(), 4u);
    for (size_t index = 0u; index < first.bundle.lodResources.size(); ++index)
    {
        EXPECT_EQ(
            first.bundle.lodResources[index].mesh.indices,
            second.bundle.lodResources[index].mesh.indices);
        EXPECT_EQ(
            first.bundle.lodResources[index].mesh.materialIndex,
            lod0.materialIndex);
    }
    for (size_t index = 1u; index < first.bundle.lodResources.size(); ++index)
    {
        EXPECT_LT(
            first.bundle.lodResources[index].mesh.indices.size(),
            first.bundle.lodResources[index - 1u].mesh.indices.size())
            << "Generated LODs must keep reducing triangle counts.";
    }
}

TEST(StaticMeshLODTests, StaticMeshBuilderSkipsLODsForTinyMeshes)
{
    // A two-triangle plate cannot be simplified without deleting a whole face.
    // Previously this produced 2 -> 1 -> 1 -> 1 triangles, which is visible as
    // half of every plate disappearing once the camera selects a lower level.
    NLS::Render::MeshArtifactData lod0;
    const std::vector<NLS::Render::Vertex> vertices {
        {{0.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
        {{1.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
        {{1.0f, 1.0f, 0.0f}, {}, {}, {}, {}},
        {{0.0f, 1.0f, 0.0f}, {}, {}, {}, {}}};
    lod0.vertices = vertices;
    lod0.indices = {0u, 1u, 2u, 0u, 2u, 3u};

    StaticMeshSourceAsset source;
    source.lodGroup = "SmallProp";
    const auto result = BuildStaticMeshLODArtifact(source, lod0);

    ASSERT_TRUE(result.success);
    ASSERT_EQ(result.bundle.lodResources.size(), 1u)
        << "Tiny meshes must keep their authored geometry instead of collapsing to slivers.";
    EXPECT_EQ(result.bundle.lodResources.front().mesh.indices, lod0.indices);
}

TEST(StaticMeshLODTests, StaticMeshBuilderNeverGeneratesLevelBelowMinimumTriangles)
{
    // 6 faces x 8x8 cells x 2 = 768 triangles.
    const auto lod0 = MakeSubdividedCube(8u, 0u);

    StaticMeshSourceAsset source;
    source.lodGroup = "SmallProp";
    const auto result = BuildStaticMeshLODArtifact(source, lod0);

    ASSERT_TRUE(result.success);
    ASSERT_FALSE(result.bundle.lodResources.empty());
    for (const auto& level : result.bundle.lodResources)
    {
        EXPECT_GE(level.mesh.indices.size() / 3u, 12u)
            << "No generated level may fall below the minimum triangle count.";
    }
}

TEST(StaticMeshLODTests, MaxLODCapsGeneratedLevelCount)
{
    const auto lod0 = MakeSubdividedCube(32u, 0u);

    StaticMeshSourceAsset source;
    source.lodGroup = "SmallProp";
    source.maxLOD = 1u;
    const auto result = BuildStaticMeshLODArtifact(source, lod0);

    ASSERT_TRUE(result.success);
    ASSERT_EQ(result.bundle.lodResources.size(), 2u)
        << "MAX_LOD must cap how many generated levels are baked.";
}

TEST(StaticMeshLODTests, StaticMeshBuilderPreservesAuthoredLOD)
{
    const NLS::Render::MeshArtifactData lod0 {
        {{{0.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
         {{1.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
         {{0.0f, 1.0f, 0.0f}, {}, {}, {}, {}}},
        {0u, 1u, 2u},
        1u};
    const NLS::Render::MeshArtifactData authored {
        {{{0.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
         {{2.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
         {{0.0f, 2.0f, 0.0f}, {}, {}, {}, {}}},
        {0u, 1u, 2u},
        8u};

    StaticMeshSourceAsset source;
    source.lodGroup = "SmallProp";
    source.sourceModels = {
        StaticMeshSourceModel {StaticMeshLODSourceKind::Imported, 1.0f},
        StaticMeshSourceModel {StaticMeshLODSourceKind::Authored, 0.4f, authored}};

    const auto result = BuildStaticMeshLODArtifact(source, lod0);

    ASSERT_TRUE(result.success);
    ASSERT_EQ(result.bundle.lodResources.size(), 4u);
    EXPECT_EQ(result.bundle.lodResources[1].mesh.materialIndex, 8u);
    EXPECT_EQ(result.bundle.lodResources[1].mesh.vertices[1].position[0], 2.0f);
    EXPECT_EQ(result.bundle.lodResources[1].screenSize, 0.4f);
}

TEST(StaticMeshLODTests, FormalLODSelectionUsesDescendingScreenSizeThresholds)
{
    MeshArtifactBundle bundle;
    bundle.lodResources = {
        {{{}, {0u, 1u, 2u}, 0u}, 1.0f},
        {{{}, {0u, 1u, 2u}, 1u}, 0.5f},
        {{{}, {0u, 1u, 2u}, 2u}, 0.25f}};

    EXPECT_EQ(SelectMeshArtifactLOD(bundle, 1.2f), 0u);
    EXPECT_EQ(SelectMeshArtifactLOD(bundle, 0.75f), 1u);
    EXPECT_EQ(SelectMeshArtifactLOD(bundle, 0.25f), 2u);
    EXPECT_EQ(SelectMeshArtifactLOD(bundle, 0.01f), 2u);
}

TEST(StaticMeshLODTests, BundleFileLoadsAllLODsAndLegacyLoadReturnsLOD0)
{
    MeshArtifactBundle bundle;
    bundle.lodResources = {
        {{{{{0.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
           {{1.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
           {{0.0f, 1.0f, 0.0f}, {}, {}, {}, {}}}, {0u, 1u, 2u}, 4u}, 1.0f},
        {{{{{0.0f, 0.0f, 0.0f}, {}, {}, {}, {}},
           {{0.5f, 0.0f, 0.0f}, {}, {}, {}, {}},
           {{0.0f, 0.5f, 0.0f}, {}, {}, {}, {}}}, {0u, 1u, 2u}, 7u}, 0.5f}};
    const auto bytes = SerializeMeshArtifactBundle(bundle);
    ASSERT_FALSE(bytes.empty());

    const auto path = std::filesystem::temp_directory_path() / "nullus-static-mesh-lod-bundle.nmesh";
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }

    const auto loadedBundle = LoadMeshArtifactBundle(path);
    const auto legacyLOD0 = LoadMeshArtifact(path);

    ASSERT_TRUE(loadedBundle.has_value());
    ASSERT_EQ(loadedBundle->lodResources.size(), 2u);
    EXPECT_EQ(loadedBundle->lodResources[1].mesh.materialIndex, 7u);
    ASSERT_TRUE(legacyLOD0.has_value());
    EXPECT_EQ(legacyLOD0->materialIndex, 4u);
    std::filesystem::remove(path);
}

TEST(StaticMeshLODTests, BundleRoundTripPreservesMinimumLOD)
{
    NLS::Render::MeshArtifactData mesh;
    mesh.vertices.resize(3u);
    mesh.vertices[1].position[0] = 1.0f;
    mesh.vertices[2].position[1] = 1.0f;
    mesh.indices = {0u, 1u, 2u};
    NLS::Render::MeshArtifactBundle bundle;
    bundle.minLOD = 1u;
    bundle.lodResources = {
        {mesh, 1.0f},
        {mesh, 0.5f}};

    const auto loaded = NLS::Render::DeserializeMeshArtifactBundle(
        NLS::Render::SerializeMeshArtifactBundle(bundle));

    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->minLOD, 1u);
}

TEST(StaticMeshLODTests, OptionalCacheFailurePreservesTheCookedPayload)
{
    StaticMeshCookRequest request;
    request.importedLOD0 = MakeSubdividedCube(2u, 0u);
    request.sourceAssetIdentity = "asset:optional-cache";
    request.targetPlatform = "editor";
    request.requireOutputFile = false;
    const auto root = std::filesystem::temp_directory_path() / ("model-lod-" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    request.outputPath = root / "occupied" / "mesh";
    std::ofstream(root / "occupied") << "file in place of cache directory";
    const auto uncached = BuildStaticMeshCookArtifact(request);
    request.requireOutputFile = true;
    request.outputPath = root / "writable" / "mesh";
    const auto published = BuildStaticMeshCookArtifact(request);
    const auto reused = BuildStaticMeshCookArtifact(request);
    std::filesystem::remove_all(root);
    ASSERT_TRUE(published.success);
    ASSERT_TRUE(reused.cacheHit);
    EXPECT_EQ(uncached.artifactBytes, published.artifactBytes);
    EXPECT_EQ(reused.artifactBytes, published.artifactBytes);
    ASSERT_TRUE(uncached.success);
    EXPECT_FALSE(uncached.cacheHit);
    EXPECT_NE(std::find(uncached.diagnostics.begin(), uncached.diagnostics.end(), "static-mesh-lod-cache-write-failed"), uncached.diagnostics.end());
    const auto mesh = NLS::Render::DeserializeMeshArtifact(uncached.artifactBytes);
    ASSERT_TRUE(mesh);
    const auto expectedLOD0 = NLS::Render::SerializeMeshArtifactPayload(*mesh);
    EXPECT_EQ(NLS::Render::SerializeMeshArtifactPayload(published.cookedLOD0), expectedLOD0);
    EXPECT_EQ(NLS::Render::SerializeMeshArtifactPayload(reused.cookedLOD0), expectedLOD0);
    EXPECT_EQ(mesh->indices.size(), request.importedLOD0.indices.size());
    EXPECT_EQ(mesh->vertices.size(), request.importedLOD0.vertices.size());
}

TEST(StaticMeshLODTests, CachedSectionsTrackSourceBindingsAndAuthoredLevels)
{
    StaticMeshCookRequest request;
    request.sourceAssetIdentity = "asset:section-cache";
    request.targetPlatform = "editor";
    request.importedLOD0 = MakeSubdividedCube(2u, 0u);
    const auto half = static_cast<uint32_t>(request.importedLOD0.indices.size() / 2);
    request.importedLOD0.subMeshes = {{0, half, 0, 7}, {half, half, 1, 7}};
    request.sourceAsset.sourceModels = {{StaticMeshLODSourceKind::Imported, 1.f, {}}, {StaticMeshLODSourceKind::Authored, .5f, request.importedLOD0}};
    const auto first = NLS::Render::BuildStaticMeshCookIdentity(request);
    request.importedLOD0.subMeshes[1].sourceMaterialIndex = 9;
    EXPECT_NE(first, NLS::Render::BuildStaticMeshCookIdentity(request));
    request.importedLOD0.subMeshes[1].sourceMaterialIndex = 7;
    request.sourceAsset.sourceModels[1].mesh.vertices.at(0).position[0] += 1.f;
    EXPECT_NE(first, NLS::Render::BuildStaticMeshCookIdentity(request));
}

TEST(StaticMeshLODTests, StaticMeshCookUsesSharedBuilderAndPlatformScopedCache)
{
    // The cook path shares the same LOD builder, so it needs geometry that can
    // actually produce several levels; a single triangle now correctly yields a
    // one-level artifact.
    auto lod0 = MakeSubdividedCube(16u, 6u);

    const auto root = std::filesystem::temp_directory_path() / "nullus-static-mesh-cook-cache";
    std::filesystem::remove_all(root);

    StaticMeshCookRequest request;
    request.sourceAsset = {};
    request.sourceAsset.lodGroup = "SmallProp";
    request.importedLOD0 = lod0;
    request.sourceAssetIdentity = "asset:static-mesh-cook-test";
    request.sourceContentHash = "source-hash-v1";
    request.targetPlatform = "editor";
    request.outputPath = root / "editor" / "mesh.nmesh";

    const auto first = BuildStaticMeshCookArtifact(request);
    ASSERT_TRUE(first.success);
    EXPECT_FALSE(first.cacheHit);
    ASSERT_FALSE(first.artifactBytes.empty());
    EXPECT_TRUE(std::filesystem::exists(request.outputPath));
    EXPECT_EQ(request.sourceAsset.lodGroup, "SmallProp");
    EXPECT_TRUE(request.sourceAsset.sourceModels.empty());

    const auto second = BuildStaticMeshCookArtifact(request);
    ASSERT_TRUE(second.success);
    EXPECT_TRUE(second.cacheHit);
    EXPECT_EQ(second.buildIdentity, first.buildIdentity);
    EXPECT_EQ(second.artifactBytes, first.artifactBytes);

    request.targetPlatform = "win64-dx12";
    request.outputPath = root / "win64-dx12" / "mesh.nmesh";
    const auto otherPlatform = BuildStaticMeshCookArtifact(request);
    ASSERT_TRUE(otherPlatform.success);
    EXPECT_FALSE(otherPlatform.cacheHit);
    EXPECT_NE(otherPlatform.buildIdentity, first.buildIdentity);

    const auto loaded = NLS::Render::DeserializeMeshArtifactBundle(otherPlatform.artifactBytes);
    ASSERT_TRUE(loaded.has_value());
    // The cook path shares the LOD builder, so the level count follows the same
    // quality rules: several levels for this cube, but not necessarily the preset
    // maximum of four.
    ASSERT_GE(loaded->lodResources.size(), 2u);
    EXPECT_EQ(loaded->lodResources[0].mesh.materialIndex, 6u);
    for (size_t index = 1u; index < loaded->lodResources.size(); ++index)
    {
        EXPECT_GE(loaded->lodResources[index].mesh.indices.size() / 3u, 12u);
        EXPECT_LT(
            loaded->lodResources[index].mesh.indices.size(),
            loaded->lodResources[index - 1u].mesh.indices.size());
    }

    std::filesystem::remove_all(root);
}
}
