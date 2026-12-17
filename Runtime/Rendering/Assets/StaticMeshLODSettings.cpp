#include "Rendering/Assets/StaticMeshLODSettings.h"

#include <algorithm>
#include <cmath>

namespace NLS::Render
{
StaticMeshLODSettingsRegistry::StaticMeshLODSettingsRegistry()
    : m_presets {
        {"None", 1u, 100.0f, 0.0f},
        {"LevelArchitecture", 4u, 50.0f, 12.0f},
        {"SmallProp", 4u, 50.0f, 10.0f},
        {"LargeProp", 4u, 50.0f, 10.0f},
        {"Deco", 4u, 50.0f, 10.0f},
        {"Vista", 1u, 100.0f, 0.0f},
        {"Foliage", 1u, 100.0f, 0.0f},
        {"HighDetail", 6u, 50.0f, 6.0f}}
{
}

const StaticMeshLODGroupPreset* StaticMeshLODSettingsRegistry::Find(
    const std::string_view name) const
{
    const auto it = std::find_if(
        m_presets.begin(),
        m_presets.end(),
        [name](const StaticMeshLODGroupPreset& preset)
        {
            return preset.name == name;
        });
    return it == m_presets.end() ? nullptr : &*it;
}

const std::vector<StaticMeshLODGroupPreset>& StaticMeshLODSettingsRegistry::GetPresets() const
{
    return m_presets;
}

std::vector<float> BuildStaticMeshLODTargetRatios(
    const StaticMeshLODGroupPreset& preset,
    const StaticMeshLODTargetRatioContext& context)
{
    std::vector<float> ratios;
    ratios.reserve(preset.numLODs);
    if (preset.numLODs == 0u)
        return ratios;

    // Baseline schedule: each level keeps lodPercentTriangles of the previous
    // one (UE 4.26 preset semantics).
    const auto reductionRatio = preset.lodPercentTriangles * 0.01f;
    auto ratio = 1.0f;
    for (uint32_t lodIndex = 0u; lodIndex < preset.numLODs; ++lodIndex)
    {
        ratios.push_back(ratio);
        ratio *= reductionRatio;
    }

    // Error-driven derivation is opt-in through an explicit screen-size schedule.
    // The implicit 2^-level schedule is exactly what the percentage presets were
    // authored against, so leaving it on the UE schedule keeps existing imports
    // bit-identical. Authoring custom thresholds, however, changes how large each
    // level appears, and then pixel error decides how many triangles that size can
    // afford.
    if (!(preset.pixelError > 0.0f) || context.screenSizes.empty())
        return ratios;

    const auto viewportHeight =
        context.referenceViewportHeightPixels > 1.0f
        ? context.referenceViewportHeightPixels
        : 1080.0f;

    // Calibration: the UE default presets pair a 12 px error with the auto screen
    // schedule, and that ladder is exactly `ratio = screenSize`. So a 12 px error
    // over a 1080p viewport is the reference point where the derived ratio equals
    // the level's screen coverage. The 12 px budget therefore permits roughly
    // `screenSize` of the triangles; a tighter budget keeps more detail, a looser
    // one keeps less. The viewport term keeps the mapping independent of the
    // reference resolution.
    constexpr float kReferencePixelError = 12.0f;
    constexpr float kReferenceViewportHeight = 1080.0f;
    const auto errorScale =
        (preset.pixelError * kReferenceViewportHeight) /
        (kReferencePixelError * viewportHeight);

    float previousRatio = 1.0f;
    for (uint32_t lodIndex = 1u; lodIndex < preset.numLODs; ++lodIndex)
    {
        const auto screenSize = lodIndex < context.screenSizes.size()
            ? context.screenSizes[lodIndex]
            : std::ldexp(1.0f, -static_cast<int>(lodIndex));
        if (!(screenSize > 0.0f))
            continue;

        // Screen coverage multiplied by the error allowance: a level that is large
        // on screen keeps a correspondingly large share of its triangles, and a
        // level that is barely visible may collapse much further. Monotonicity is
        // enforced against the previous level so a schedule never grows detail.
        const auto derived = screenSize * errorScale;
        // Never increase detail from the previous level and never exceed the
        // preset's own percentage ceiling. A tiny floor avoids emitting a level
        // that asks for zero triangles.
        const auto clamped = std::clamp(
            (std::min)(derived, previousRatio),
            (std::min)(previousRatio, 1e-3f),
            previousRatio);
        ratios[lodIndex] = clamped;
        previousRatio = clamped;
    }
    return ratios;
}

StaticMeshLODValidationResult ValidateStaticMeshSourceAsset(
    const StaticMeshSourceAsset& asset)
{
    StaticMeshLODValidationResult result;
    if (asset.sourceModels.empty())
    {
        result.diagnostics.push_back("static-mesh-lod0-missing");
        return result;
    }

    float previousScreenSize = asset.sourceModels.front().screenSize;
    if (!(previousScreenSize > 0.0f))
    {
        result.diagnostics.push_back("static-mesh-lod-screen-size-invalid");
        return result;
    }
    for (size_t index = 1u; index < asset.sourceModels.size(); ++index)
    {
        const float screenSize = asset.sourceModels[index].screenSize;
        if (!(screenSize > 0.0f) || !(screenSize < previousScreenSize))
        {
            result.diagnostics.push_back("static-mesh-lod-screen-size-not-descending");
            return result;
        }
        previousScreenSize = screenSize;
    }

    result.valid = true;
    return result;
}
}
