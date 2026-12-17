#include "Rendering/Assets/StaticMeshBuilder.h"

#include "Rendering/Assets/MeshReduction.h"

#include <algorithm>
#include <cmath>

namespace NLS::Render
{
namespace
{
// Relative error budget handed to meshopt, tried in order. meshopt measures error
// relative to mesh extent, and very regular geometry (flat plates, boxy modular
// pieces) needs a wider budget than organic models before it will collapse at all.
// The pipeline starts strict to preserve silhouettes and only relaxes when the
// requested reduction cannot be reached, which keeps quality on detailed assets
// while still producing usable levels for simple ones.
constexpr float kErrorBudgetLadder[] = {
    0.005f,
    0.015f,
    0.040f,
};

// A level below this many triangles cannot describe an authored surface; keeping
// it would replace real geometry with one or two triangles.
constexpr uint32_t kMinimumLODTriangleCount = 12u;
// Never drop below this fraction of LOD0 triangles. Without this, a chain such as
// 8 -> 4 -> 2 -> 1 strips open surfaces (thin plates, roof tiles, trims).
constexpr float kMinimumLODTriangleRatio = 0.05f;
// Levels whose screen size is already this small are invisible in practice, so
// generating more of them only adds artifacts and residency cost.
constexpr float kMinimumUsefulScreenSize = 0.03125f;

bool HasMeshData(const MeshArtifactData& mesh)
{
    return !mesh.vertices.empty() && !mesh.indices.empty();
}

uint32_t FindRequiredLODCount(
    const StaticMeshSourceAsset& sourceAsset,
    const StaticMeshLODGroupPreset& preset)
{
    uint32_t requiredCount = preset.numLODs;
    for (size_t index = 1u; index < sourceAsset.sourceModels.size(); ++index)
    {
        if (sourceAsset.sourceModels[index].sourceKind == StaticMeshLODSourceKind::Authored)
        {
            requiredCount = (std::max)(
                requiredCount,
                static_cast<uint32_t>(index + 1u));
        }
    }
    return (std::max)(requiredCount, 1u);
}

float ComputeGeneratedScreenSize(const uint32_t lodIndex)
{
    return std::ldexp(1.0f, -static_cast<int>(lodIndex));
}

// Tries the budget ladder from strictest to loosest for one generated level.
// Returns the first result that reaches the requested reduction; falling through
// the whole ladder means the surface genuinely cannot be simplified that far and
// the caller stops generating further levels.
std::optional<MeshArtifactData> ReduceWithLadder(
    const MeshArtifactData& source,
    const uint32_t targetTriangleCount)
{
    for (const float budget : kErrorBudgetLadder)
    {
        auto reduced = ReduceMeshArtifactWithinError(
            source,
            targetTriangleCount,
            budget);
        if (reduced.has_value())
            return reduced;
    }
    return std::nullopt;
}

// Small meshes cannot be simplified without losing entire faces, so they must not
// receive generated levels at all.
uint32_t ResolveMinimumTriangleCount(const uint32_t lod0TriangleCount)
{
    const uint32_t ratioFloor = static_cast<uint32_t>(
        std::floor(static_cast<double>(lod0TriangleCount) * kMinimumLODTriangleRatio));
    return (std::min)(
        lod0TriangleCount,
        (std::max)(kMinimumLODTriangleCount, ratioFloor));
}
}

StaticMeshLODBuildResult BuildStaticMeshLODArtifact(
    const StaticMeshSourceAsset& sourceAsset,
    const MeshArtifactData& importedLOD0,
    const StaticMeshLODSettingsRegistry& settings)
{
    StaticMeshLODBuildResult result;
    const auto* preset = settings.Find(sourceAsset.lodGroup);
    if (preset == nullptr)
    {
        result.diagnostics.push_back("static-mesh-lod-group-unknown");
        return result;
    }

    const auto lod0TriangleCount = importedLOD0.indices.size() / 3u;
    auto validatedLOD0 = ReduceMeshArtifact(
        importedLOD0,
        static_cast<uint32_t>(lod0TriangleCount));
    if (!validatedLOD0.has_value())
    {
        result.diagnostics.push_back("static-mesh-lod0-invalid");
        return result;
    }

    if (!sourceAsset.sourceModels.empty())
    {
        const auto validation = ValidateStaticMeshSourceAsset(sourceAsset);
        if (!validation.valid)
        {
            result.diagnostics = validation.diagnostics;
            return result;
        }
    }

    // Guard against the classic "8 -> 4 -> 2 -> 1" chain: replacing authored
    // geometry with one or two triangles removes whole faces and silhouettes,
    // which is far worse than losing the LOD entirely. Authored chains are exempt
    // because the artist supplied the extra levels explicitly.
    const bool hasAuthoredLevels = std::any_of(
        sourceAsset.sourceModels.begin() + (std::min)(
            sourceAsset.sourceModels.size(),
            static_cast<size_t>(1u)),
        sourceAsset.sourceModels.end(),
        [](const StaticMeshSourceModel& model)
        {
            return model.sourceKind == StaticMeshLODSourceKind::Authored;
        });
    const auto minimumGeneratedTriangleCount =
        ResolveMinimumTriangleCount(lod0TriangleCount);

    auto requiredLODCount = FindRequiredLODCount(sourceAsset, *preset);
    // The ratio schedule must always be built for the preset's own level count; the
    // cap only limits how many of those levels actually get baked. Building the
    // schedule from the truncated count would shift every level's target density.
    //
    // Explicitly authored screen thresholds change how large each level appears,
    // so they also feed the pixel-error model. With the default auto-computed
    // thresholds the schedule stays on the UE 4.26 percentage ladder.
    StaticMeshLODTargetRatioContext ratioContext;
    if (!sourceAsset.autoComputeLODScreenSize)
    {
        ratioContext.screenSizes.reserve(sourceAsset.sourceModels.size());
        for (const auto& sourceModel : sourceAsset.sourceModels)
            ratioContext.screenSizes.push_back(sourceModel.screenSize);
    }
    const auto ratios = BuildStaticMeshLODTargetRatios(
        {
            preset->name,
            requiredLODCount,
            preset->lodPercentTriangles,
            preset->pixelError
        },
        ratioContext);

    // The project can cap the level count. Never truncate authored levels, because
    // the artist supplied them deliberately.
    if (sourceAsset.maxLOD != 0u && !hasAuthoredLevels)
    {
        requiredLODCount = (std::min)(
            requiredLODCount,
            sourceAsset.maxLOD + 1u);
        requiredLODCount = (std::min)(
            requiredLODCount,
            static_cast<uint32_t>(ratios.size()));
    }

    result.bundle.lodResources.reserve(requiredLODCount);
    result.bundle.lodResources.push_back({std::move(*validatedLOD0), 1.0f});
    for (uint32_t lodIndex = 1u; lodIndex < requiredLODCount; ++lodIndex)
    {
        const StaticMeshSourceModel* sourceModel =
            lodIndex < sourceAsset.sourceModels.size()
            ? &sourceAsset.sourceModels[lodIndex]
            : nullptr;
        if (sourceModel != nullptr &&
            sourceModel->sourceKind == StaticMeshLODSourceKind::Authored)
        {
            if (!HasMeshData(sourceModel->mesh))
            {
                result.bundle.lodResources.clear();
                result.diagnostics.push_back("static-mesh-authored-lod-missing-data");
                return result;
            }
            const auto authoredTriangleCount = sourceModel->mesh.indices.size() / 3u;
            auto authored = ReduceMeshArtifact(
                sourceModel->mesh,
                static_cast<uint32_t>(authoredTriangleCount));
            if (!authored.has_value())
            {
                result.bundle.lodResources.clear();
                result.diagnostics.push_back("static-mesh-authored-lod-invalid");
                return result;
            }
            result.bundle.lodResources.push_back({
                std::move(*authored),
                sourceModel->screenSize});
            continue;
        }

        const auto targetTriangleCount = (std::max)(
            1u,
            static_cast<uint32_t>(std::floor(
                static_cast<double>(lod0TriangleCount) * ratios[lodIndex])));
        const float screenSize =
            sourceModel != nullptr && !sourceAsset.autoComputeLODScreenSize
            ? sourceModel->screenSize
            : ComputeGeneratedScreenSize(lodIndex);

        // Nothing below this budget can be reduced without losing authored surfaces.
        if (!hasAuthoredLevels &&
            (targetTriangleCount < minimumGeneratedTriangleCount ||
             targetTriangleCount >= lod0TriangleCount ||
             screenSize < kMinimumUsefulScreenSize))
        {
            result.diagnostics.push_back(
                "static-mesh-lod-generation-stopped-below-useful-detail");
            break;
        }

        // No decimation fallback here: a level that cannot be simplified inside the
        // error budget is dropped instead of having triangles punched out of it.
        auto generated = hasAuthoredLevels
            ? ReduceMeshArtifact(importedLOD0, targetTriangleCount)
            : ReduceWithLadder(importedLOD0, targetTriangleCount);
        if (!generated.has_value())
        {
            result.diagnostics.push_back("static-mesh-generated-lod-over-budget");
            break;
        }
        result.bundle.lodResources.push_back({std::move(*generated), screenSize});
    }

    if (sourceAsset.minLOD >= result.bundle.lodResources.size())
    {
        result.bundle.lodResources.clear();
        result.diagnostics.push_back("static-mesh-min-lod-out-of-range");
        return result;
    }

    result.bundle.minLOD = sourceAsset.minLOD;

    result.success = true;
    return result;
}
}
