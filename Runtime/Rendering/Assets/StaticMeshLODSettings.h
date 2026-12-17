#pragma once

#include "Rendering/Assets/StaticMeshBuildDef.h"
#include "Rendering/Assets/MeshArtifact.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Render
{
enum class StaticMeshLODSourceKind
{
    Imported,
    Authored,
    Generated
};

struct StaticMeshSourceModel
{
    StaticMeshLODSourceKind sourceKind = StaticMeshLODSourceKind::Imported;
    float screenSize = 1.0f;
    MeshArtifactData mesh;
};

struct StaticMeshSourceAsset
{
    std::string lodGroup = "None";
    uint32_t minLOD = 0u;
    // Highest LOD level the runtime may select. 0 = no cap. Applied while building
    // so a project can stop before aggressive levels get baked into the artifact.
    uint32_t maxLOD = 0u;
    bool autoComputeLODScreenSize = true;
    std::vector<StaticMeshSourceModel> sourceModels;
};

struct StaticMeshLODValidationResult
{
    bool valid = false;
    std::vector<std::string> diagnostics;
};

struct StaticMeshLODGroupPreset
{
    std::string name;
    uint32_t numLODs = 1u;
    float lodPercentTriangles = 100.0f;
    // Screen-space error tolerance in pixels at the reference viewport. Drives
    // the reverse-derived triangle budget when it is positive.
    float pixelError = 0.0f;
};

struct StaticMeshLODTargetRatioContext
{
    // Per-level screen size as a fraction of viewport height. Empty means the
    // generated auto schedule (2^-level). The builder fills this from the source
    // models so custom thresholds drive the error model too.
    std::vector<float> screenSizes;
    // Viewport height used to turn a pixel error into a relative error budget.
    float referenceViewportHeightPixels = 1080.0f;
};

class NLS_STATIC_MESH_BUILD_API StaticMeshLODSettingsRegistry
{
public:
    StaticMeshLODSettingsRegistry();

    [[nodiscard]] const StaticMeshLODGroupPreset* Find(std::string_view name) const;
    [[nodiscard]] const std::vector<StaticMeshLODGroupPreset>& GetPresets() const;

private:
    std::vector<StaticMeshLODGroupPreset> m_presets;
};

// Builds the per-level triangle ratios against LOD0.
//
// Without a usable pixel error this is the UE 4.26 percentage schedule: each
// level keeps `lodPercentTriangles` of the previous one.
//
// With a positive pixel error the schedule is instead derived from the error
// budget at each level. The screen-relative budget grows as the level's screen
// size shrinks, and a linear simplification model (`triangles ∝ 1 / relative
// error`) turns that into a triangle target. The percentage schedule acts as a
// ceiling, so error derivation can only remove triangles, never add them. This
// reproduces the 50% schedule for the default auto screen sizes and adapts when
// a preset or the authored screen thresholds deviate from it.
NLS_STATIC_MESH_BUILD_API std::vector<float> BuildStaticMeshLODTargetRatios(
    const StaticMeshLODGroupPreset& preset,
    const StaticMeshLODTargetRatioContext& context = {});
NLS_STATIC_MESH_BUILD_API StaticMeshLODValidationResult ValidateStaticMeshSourceAsset(
    const StaticMeshSourceAsset& asset);
}
