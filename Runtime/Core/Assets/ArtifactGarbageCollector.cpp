#include "Assets/ArtifactGarbageCollector.h"

#include "Assets/ImportedAssetDB.h"
#include "Core/Filesystem/FileSystem.h"

#include <algorithm>
#include <unordered_set>

namespace NLS::Core
{
namespace
{
std::string GenericPathString(const std::filesystem::path& path)
{
    return path.generic_string();
}

void AddReferencedPath(
    std::unordered_set<std::string>& referencedPaths,
    std::unordered_set<std::string>& referencedFileNames,
    const std::filesystem::path& artifactRoot,
    const std::string& recordPath)
{
    if (recordPath.empty())
        return;
    const auto path = std::filesystem::path(recordPath);
    referencedPaths.insert(GenericPathString(path));
    referencedFileNames.insert(path.filename().generic_string());

    // Portable record paths look like "Library/Artifacts/<hash>/<name>".
    const auto generic = GenericPathString(path);
    constexpr std::string_view artifactsMarker = "Artifacts/";
    if (const auto marker = generic.find(artifactsMarker); marker != std::string::npos)
        referencedPaths.insert(generic.substr(marker + artifactsMarker.size()));

    std::error_code error;
    const auto relative = path.lexically_relative(artifactRoot);
    if (!relative.empty() && *relative.begin() != "..")
        referencedPaths.insert(GenericPathString(relative));
}
} // namespace

ArtifactGcReport CollectOrphanedArtifacts(
    const std::filesystem::path& artifactRoot,
    const std::filesystem::path& artifactDatabasePath,
    const std::chrono::hours minimumAge,
    const bool dryRun)
{
    ArtifactGcReport report;
    std::error_code error;
    if (!std::filesystem::exists(artifactRoot / "data.mdb", error) &&
        !std::filesystem::exists(artifactDatabasePath / "data.mdb", error))
    {
        // Without the database there is no authoritative reference set;
        // deleting on that basis could destroy live artifacts.
        if (!std::filesystem::exists(artifactDatabasePath, error))
        {
            report.error = "artifact database not found; refusing to collect: " +
                artifactDatabasePath.generic_string();
            return report;
        }
    }
    if (!std::filesystem::exists(artifactRoot, error))
    {
        report.error = "artifact root does not exist: " + artifactRoot.generic_string();
        return report;
    }

    ImportedAssetDB database;
    if (std::filesystem::exists(artifactDatabasePath / "data.mdb", error) &&
        !database.Load(artifactDatabasePath))
    {
        report.error = "artifact database could not be loaded: " + database.GetLastError();
        return report;
    }

    std::unordered_set<std::string> referencedPaths;
    std::unordered_set<std::string> referencedFileNames;
    for (const auto& record : database.GetRecords())
        AddReferencedPath(referencedPaths, referencedFileNames, artifactRoot, record.artifactPath);

    std::vector<std::filesystem::path> files;
    std::vector<std::filesystem::path> directories;
    for (std::filesystem::recursive_directory_iterator iterator(artifactRoot, error), end;
         !error && iterator != end;
         iterator.increment(error))
    {
        if (iterator->is_regular_file(error))
            files.push_back(iterator->path());
        else if (iterator->is_directory(error))
            directories.push_back(iterator->path());
    }
    if (error)
    {
        report.error = "artifact root enumeration failed: " + error.message();
        return report;
    }

    const auto now = std::filesystem::file_time_type::clock::now();
    for (const auto& file : files)
    {
        ++report.scannedFiles;
        const auto relative = file.lexically_relative(artifactRoot);
        if (referencedPaths.contains(GenericPathString(relative)) ||
            referencedPaths.contains(GenericPathString(file)) ||
            referencedFileNames.contains(file.filename().generic_string()))
        {
            ++report.referencedFiles;
            continue;
        }

        const auto modified = std::filesystem::last_write_time(file, error);
        if (error || now - modified < minimumAge)
        {
            ++report.skippedYoungFiles;
            continue;
        }

        const auto size = std::filesystem::file_size(file, error);
        if (error)
        {
            ++report.skippedYoungFiles;
            continue;
        }
        if (dryRun || GetFileSystem().Delete(file.string(), false))
        {
            ++report.deletedFiles;
            report.freedBytes += size;
        }
    }

    if (!dryRun)
    {
        std::sort(directories.begin(), directories.end(), [](const auto& left, const auto& right)
        {
            return std::distance(left.begin(), left.end()) > std::distance(right.begin(), right.end());
        });
        for (const auto& directory : directories)
        {
            std::error_code removeError;
            std::filesystem::remove(directory, removeError);
        }
    }
    return report;
}
}
