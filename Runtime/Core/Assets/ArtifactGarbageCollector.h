#pragma once

#include "CoreDef.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>

namespace NLS::Core
{
struct ArtifactGcReport
{
    size_t scannedFiles = 0u;
    size_t referencedFiles = 0u;
    size_t deletedFiles = 0u;
    size_t skippedYoungFiles = 0u;
    uint64_t freedBytes = 0u;
    std::string error;
};

// Deletes content-addressed artifact files under artifactRoot that no
// ImportedAssetDB record references. Files younger than minimumAge are
// always kept, so artifacts produced by a still-running editor/import are
// never collected. With dryRun the report describes what would be freed
// without deleting anything.
NLS_CORE_API ArtifactGcReport CollectOrphanedArtifacts(
    const std::filesystem::path& artifactRoot,
    const std::filesystem::path& artifactDatabasePath,
    std::chrono::hours minimumAge = std::chrono::hours {24},
    bool dryRun = false);
}
