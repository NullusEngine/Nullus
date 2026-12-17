#include "RuntimeAssetManifestStartup.h"
#include "Engine/Assets/AssetLoadService.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include <Debug/Logger.h>   // the logger moved to Runtime/Base; the Core/ prefix no longer resolves
#include <Core/ResourceManagement/ResourceLifetimeRegistry.h>
#include <Rendering/Resources/Material.h>

#include "Assets/ImportedAssetDB.h"
#include "Assets/ContentSource.h"
#include "Assets/NpakArchive.h"
#include "Engine/Assets/RuntimeManifestSerialization.h"
#include "Engine/Serialize/PathNamePersistentManager.h"
#include "Platform/Process/Process.h"
#include "Version.h"

#include <algorithm>
#include <fstream>
#include <queue>
#include <sstream>
#include <unordered_set>

namespace NLS::Game
{
namespace
{
    bool IsContentHashBoundToArtifactPath(
        const std::string& artifactPath,
        const std::string& contentHash)
    {
        if (contentHash.rfind("sha256:", 0u) != 0u)
            return false;

        const auto fileName = std::filesystem::path(artifactPath).filename().generic_string();
        return NLS::Core::IsArtifactStorageFileName(fileName) &&
            contentHash == "sha256:" + fileName;
    }

    bool IsValidRuntimeArtifactEntry(
        const NLS::Core::ArtifactType artifactType,
        const std::string& loaderId,
        const std::string& artifactPath,
        const std::string& contentHash)
    {
        return *NLS::Core::ArtifactSchemaName(artifactType) != '\0' &&
            !loaderId.empty() &&
            !artifactPath.empty() &&
            IsContentHashBoundToArtifactPath(artifactPath, contentHash) &&
            NLS::Core::IsContentStorageArtifactPath(artifactPath);
    }

    void RegisterRuntimeManifestArtifactAuthorizations(
        const NLS::Engine::RuntimeAssetManifest& manifest)
    {
        NLS::Core::ClearRuntimeArtifactAuthorization();
        for (const auto& entry : manifest.entries)
            NLS::Core::RegisterRuntimeAuthorizedArtifactPath(entry.artifactPath);
        for (const auto& pack : manifest.assetPacks)
        {
            for (const auto& entry : pack.entries)
                NLS::Core::RegisterRuntimeAuthorizedArtifactPath(entry.artifactPath);
        }
        NLS::Core::SetRuntimeArtifactAuthorizationEnabled(true);
    }

    bool ContainsPackSelection(
        const std::vector<std::pair<std::string, std::string>>& packs,
        const NLS::Engine::RuntimeAssetPack& pack)
    {
        return std::any_of(
            packs.begin(),
            packs.end(),
            [&pack](const auto& selection)
            {
                return selection.first == pack.packName && selection.second == pack.packVariant;
            });
    }

    void AddUniqueReference(
        std::vector<NLS::Engine::RuntimeAssetRef>& references,
        const NLS::Engine::RuntimeAssetRef& reference)
    {
        if (std::find(references.begin(), references.end(), reference) == references.end())
            references.push_back(reference);
    }

    std::vector<NLS::Engine::RuntimeAssetRef> ResolvePrewarmRoots(
        const NLS::Engine::RuntimeAssetManifest& manifest,
        const RuntimeMaterialPrewarmOptions& options)
    {
        std::vector<NLS::Engine::RuntimeAssetRef> roots = options.roots;

        for (const auto& pack : manifest.assetPacks)
        {
            if (!ContainsPackSelection(options.assetPacks, pack))
                continue;

            for (const auto& entry : pack.entries)
                AddUniqueReference(roots, entry.reference);
        }

        if (roots.empty() && options.assetPacks.empty())
            roots = manifest.roots;

        return roots;
    }

}

std::filesystem::path ResolveRuntimeArtifactDatabasePathForProjectSettings(
    const std::filesystem::path& projectSettingsPath)
{
    if (!projectSettingsPath.empty())
    {
        const auto projectRoot = projectSettingsPath.parent_path();
        if (!projectRoot.empty())
            return projectRoot / "Library" / "ArtifactDB";
    }

    return std::filesystem::current_path() / "Data" / "ArtifactDB";
}

std::optional<PackagedRuntime> DetectPackagedRuntime(const std::filesystem::path& installRoot)
{
    if (installRoot.empty())
        return std::nullopt;

    const auto contentRoot = installRoot / "Data" / "User";
    if (!NLS::Core::FilesystemQuery::IsDirectory(contentRoot).value)
        return std::nullopt;
    if (!NLS::Core::FilesystemQuery::IsRegularFile(contentRoot / "Game.ini").value)
        return std::nullopt;

    std::string descriptorError;
    const auto descriptor = NLS::Engine::PlayerDescriptor::LoadForInstallRoot(installRoot, &descriptorError);
    if (!descriptor.has_value())
        return std::nullopt;

    PackagedRuntime runtime;
    runtime.installRoot = installRoot;
    runtime.contentRoot = contentRoot;
    runtime.packagesRoot = contentRoot / "Packages";
    runtime.descriptor = *descriptor;
    runtime.manifestPath = descriptor->runtimeManifestPath.empty()
        ? contentRoot / "RuntimeAssetManifest.json"
        : installRoot / std::filesystem::path(descriptor->runtimeManifestPath);

    for (const auto& package : descriptor->contentPackages)
    {
        const auto packagePath = installRoot / std::filesystem::path(package);
        if (!NLS::Core::FilesystemQuery::IsRegularFile(packagePath).value)
        {
            NLS_LOG_ERROR("Packaged runtime is missing content package: " + packagePath.string());
            return std::nullopt;
        }
        runtime.packages.push_back(packagePath);
    }
    return runtime;
}

bool ValidatePackagedRuntimeCompatibility(const PackagedRuntime& runtime, std::string* error)
{
    const auto fail = [error](const std::string& message)
    {
        if (error != nullptr)
            *error = message;
        return false;
    };

    if (runtime.descriptor.schemaVersion == 0u || runtime.descriptor.schemaVersion > 1u)
        return fail("Player.info has an unsupported schema version");

    // Mount the shipped packages before validating the manifest so artifact
    // existence checks read the same bytes the runtime will load.
    NLS::Core::ClearContentMounts();
    for (const auto& package : runtime.packages)
    {
        std::string mountError;
        auto archive = NLS::Core::NpakArchive::Open(package, &mountError);
        if (!archive.has_value())
            return fail(mountError);
        if (archive->GetInfo().formatVersion != NLS::Core::NpakFormatVersion)
        {
            return fail(
                "content package '" + package.string() + "' uses container version " +
                std::to_string(archive->GetInfo().formatVersion) + " but this player expects " +
                std::to_string(NLS::Core::NpakFormatVersion));
        }
        if (!NLS::Core::MountContentPackage(package, runtime.contentRoot, &mountError))
            return fail(mountError);
    }

    if (!runtime.descriptor.engineVersion.empty() &&
        runtime.descriptor.engineVersion != NLS::Core::kEngineVersionString)
    {
        return fail(
            "player engine version '" + runtime.descriptor.engineVersion +
            "' does not match runtime '" + NLS::Core::kEngineVersionString + "'");
    }

    const auto hostPlatform =
#if defined(_WIN32)
        std::string("windows");
#elif defined(__APPLE__)
        std::string("macos");
#else
        std::string("linux");
#endif
    const auto hostArchitecture =
#if defined(_M_ARM64) || defined(__aarch64__)
        std::string("arm64");
#else
        std::string("x64");
#endif
    if (!runtime.descriptor.targetId.empty() &&
        runtime.descriptor.targetId.rfind(hostPlatform + "-" + hostArchitecture + "-", 0u) != 0u)
    {
        return fail(
            "player target '" + runtime.descriptor.targetId +
            "' is not compatible with this " + hostPlatform + "-" + hostArchitecture + " runtime");
    }

    const auto expectedPlatform =
#if defined(_WIN32)
        std::string("win64");
#elif defined(__APPLE__)
        std::string("macos");
#else
        std::string("linux");
#endif
    const auto isArtifactPlatformCompatible = [](const std::string& artifactPlatform)
    {
#if defined(_WIN32)
        // Windows artifacts carry the graphics backend in their target id,
        // for example win64-dx12 or win64-vulkan. A bare win64 remains valid
        // for legacy packages.
        return artifactPlatform == "win64" ||
            artifactPlatform.rfind("win64-", 0u) == 0u;
#elif defined(__APPLE__)
        return artifactPlatform == "macos";
#else
        return artifactPlatform == "linux";
#endif
    };
    if (!runtime.descriptor.artifactPlatform.empty() &&
        !isArtifactPlatformCompatible(runtime.descriptor.artifactPlatform) &&
        !(runtime.descriptor.buildMode != "Shipping" && runtime.descriptor.artifactPlatform == "editor"))
    {
        return fail(
            "player content target '" + runtime.descriptor.artifactPlatform +
            "' does not match this " + expectedPlatform + " runtime");
    }
    return true;
}

std::optional<NLS::Engine::RuntimeAssetDatabase> LoadRuntimeAssetDatabaseForProjectSettings(
    const std::filesystem::path& projectSettingsPath,
    const PackagedRuntime* packagedRuntime)
{
    NLS::Core::ClearRuntimeArtifactAuthorization();
    NLS::Core::SetRuntimeArtifactAuthorizationEnabled(false);

    if (packagedRuntime != nullptr)
    {
        // Packaged installs read the manifest written by the build pipeline.
        std::ifstream manifestStream(packagedRuntime->manifestPath, std::ios::binary);
        if (!manifestStream)
        {
            NLS_LOG_ERROR("Packaged runtime is missing the runtime asset manifest: " +
                packagedRuntime->manifestPath.string());
            return std::nullopt;
        }
        std::stringstream manifestText;
        manifestText << manifestStream.rdbuf();

        std::string manifestError;
        auto manifest = NLS::Engine::DeserializeRuntimeAssetManifest(
            manifestText.str(),
            &manifestError);
        if (!manifest.has_value())
        {
            NLS_LOG_ERROR("Packaged runtime asset manifest is invalid: " + manifestError);
            return std::nullopt;
        }

        if (!packagedRuntime->descriptor.artifactPlatform.empty() &&
            manifest->targetPlatform != packagedRuntime->descriptor.artifactPlatform &&
            !(packagedRuntime->descriptor.buildMode != "Shipping" &&
                packagedRuntime->descriptor.artifactPlatform == "editor"))
        {
            NLS_LOG_ERROR(
                "Packaged runtime manifest targets '" + manifest->targetPlatform +
                "' but Player.info declares '" + packagedRuntime->descriptor.artifactPlatform + "'.");
            return std::nullopt;
        }

        RegisterRuntimeManifestArtifactAuthorizations(*manifest);
        return NLS::Engine::RuntimeAssetDatabase(std::move(*manifest));
    }

    NLS::Core::ImportedAssetDB artifactDatabase;
    if (!artifactDatabase.Load(ResolveRuntimeArtifactDatabasePathForProjectSettings(projectSettingsPath)))
        return std::nullopt;

    const auto stats = artifactDatabase.GetStats();
    if (stats.totalRecords == 0u)
        return std::nullopt;

    // The development runtime accepts artifacts cooked for the host platform.
    // The value comes from the project settings the editor writes, not a
    // hard-coded win64 tag, so Linux/macOS development runs resolve too.
    std::string configuredPlatform;
    {
        std::ifstream settingsStream(projectSettingsPath, std::ios::binary);
        std::stringstream settingsText;
        if (settingsStream)
        {
            settingsText << settingsStream.rdbuf();
            std::stringstream lines(settingsText.str());
            std::string line;
            while (std::getline(lines, line))
            {
                if (line.rfind("runtime_target_platform=", 0u) == 0u)
                {
                    configuredPlatform = line.substr(std::string("runtime_target_platform=").size());
                    break;
                }
            }
        }
    }
    if (configuredPlatform.empty())
        configuredPlatform = NLS::Platform::CurrentArtifactPlatformTag();

    std::vector<const NLS::Core::ArtifactDatabaseRecord*> records;
    records.reserve(stats.totalRecords);
    bool hasInvalidRecord = false;
    std::string targetPlatform;
    artifactDatabase.VisitRecords([&](const NLS::Core::ArtifactDatabaseRecord& record)
    {
        if (record.status != NLS::Core::ArtifactRecordStatus::UpToDate)
            return;
        if (record.targetPlatform.empty())
        {
            hasInvalidRecord = true;
            return;
        }
        if (record.targetPlatform != configuredPlatform)
            return;
        if (targetPlatform.empty())
            targetPlatform = record.targetPlatform;
        else if (targetPlatform != record.targetPlatform)
        {
            hasInvalidRecord = true;
            return;
        }
        if (!IsValidRuntimeArtifactEntry(
            record.artifactType,
            record.loaderId,
            record.artifactPath,
            record.contentHash))
        {
            hasInvalidRecord = true;
            return;
        }
        records.push_back(&record);
    });

    if (hasInvalidRecord || records.empty())
        return std::nullopt;

    NLS::Engine::RuntimeManifestBuilder builder;
    std::unordered_set<NLS::Core::AssetId> addedSources;
    std::vector<NLS::Engine::RuntimeAssetRef> allArtifacts;
    std::vector<NLS::Engine::RuntimeAssetRef> primaryRoots;
    for (const auto* record : records)
    {
        if (record == nullptr)
            return std::nullopt;
        if (addedSources.insert(record->sourceAssetId).second)
        {
            auto sourceManifest = artifactDatabase.BuildManifestForSource(record->sourceAssetId, record->targetPlatform);
            if (!sourceManifest.has_value())
                return std::nullopt;
            builder.AddArtifactManifest(std::move(*sourceManifest));
        }
        const NLS::Engine::RuntimeAssetRef reference {
            record->artifactSourceAssetId.IsValid() ? record->artifactSourceAssetId : record->sourceAssetId,
            record->subAssetKey};
        allArtifacts.push_back(reference);
        if (record->primarySubAssetKey == record->subAssetKey)
            AddUniqueReference(primaryRoots, reference);
    }

    auto built = builder.Build(allArtifacts, targetPlatform);
    if (built.diagnostics.HasErrors())
    {
        for (const auto& diagnostic : built.diagnostics.GetItems())
            if (diagnostic.IsError())
                NLS_LOG_ERROR("Development runtime manifest: " + diagnostic.code + " " + diagnostic.path);
        return std::nullopt;
    }
    built.manifest.roots = std::move(primaryRoots);
    RegisterRuntimeManifestArtifactAuthorizations(built.manifest);
    return NLS::Engine::RuntimeAssetDatabase(std::move(built.manifest));
}

Engine::RuntimeAssetRef ResolvePlayerStartScene(
    const Engine::RuntimeAssetDatabase& database, Filesystem::IniFile& settings, Core::ArtifactType expectedType)
{
    const Engine::RuntimeAssetManifestEntry* entry = nullptr;
    if (const auto* files = database.PlayerFiles())
    {
        entry = files->ResolveRoot(settings.GetOrDefault<std::string>("start_scene_file", ""),
                                   settings.GetOrDefault<std::string>("start_scene_local_id", ""),
                                   expectedType);
    }
    else
    {
        const auto guid = Guid::TryParse(settings.GetOrDefault<std::string>("start_scene_asset", ""));
        const auto key = settings.GetOrDefault<std::string>("start_scene_subasset", "");
        if (guid && guid->IsValid())
            entry = database.Resolve({Core::AssetId(*guid), key});
    }
    if (!entry || entry->artifactType != expectedType)
        throw std::invalid_argument("The configured start scene is absent from the runtime manifest or has the wrong type.");
    return entry->Reference();
}

std::vector<NLS::Engine::RuntimeAssetRef> CollectRuntimeMaterialPrewarmTargets(
    const NLS::Engine::RuntimeAssetDatabase& runtimeDatabase,
    const RuntimeMaterialPrewarmOptions& options)
{
    std::vector<NLS::Engine::RuntimeAssetRef> targets;
    std::queue<NLS::Engine::RuntimeAssetRef> pending;
    std::unordered_set<NLS::Engine::RuntimeAssetRef> visited;

    for (const auto& root : ResolvePrewarmRoots(runtimeDatabase.GetManifest(), options))
        pending.push(root);

    while (!pending.empty())
    {
        const auto reference = pending.front();
        pending.pop();

        if (!visited.insert(reference).second)
            continue;

        const auto* entry = runtimeDatabase.Resolve(reference);
        if (entry == nullptr)
            continue;

        for (const auto& dependency : entry->dependencies)
            pending.push(dependency);

        if (entry->artifactPath.empty() || entry->artifactType != NLS::Core::ArtifactType::Material)
            continue;
        targets.push_back(reference);
    }

    return targets;
}

std::vector<NLS::Core::ResourceHandle<NLS::Render::Material>> PrewarmRuntimeMaterialAssets(
    NLS::Engine::AssetLoadService& assets,
    const RuntimeMaterialPrewarmOptions& options)
{
    std::vector<NLS::Core::ResourceHandle<NLS::Render::Material>> retainedMaterials;
    const auto database = assets.CurrentManifestSnapshot();
    if (!database)
        return retainedMaterials;

    const auto targets = CollectRuntimeMaterialPrewarmTargets(*database, options);
    retainedMaterials.reserve(targets.size());
    for (const auto& reference : targets)
    {
        NLS::Engine::AssetLoadError error;
        const auto ownerToken = "runtime-prewarm:" + reference.assetId.ToString() + "#" + reference.subAssetKey;
        auto material = assets.Load<NLS::Render::Material>(
            reference,
            ownerToken,
            error,
            NLS::Core::ResourceLifetimeOwnerKind::AsyncPrewarm);
        if (!material)
        {
            NLS_LOG_WARNING("Runtime material prewarm failed for " + ownerToken + ": " + error.message);
            continue;
        }
        retainedMaterials.push_back(std::move(material));
    }
    return retainedMaterials;
}
}
