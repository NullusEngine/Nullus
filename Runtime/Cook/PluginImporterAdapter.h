#pragma once
#include "CookTypes.h"
#include "Assets/ImportedAssetDB.h"

namespace NLS::Cook
{
// Returns no value for built-in producers; failures of a selected plugin
// producer are explicit failures, never a fallback to an unrelated importer.
// cacheOnly probes existing artifacts and never invokes plugin code or writes.
NLS_COOK_API std::optional<CookAssetOutcome> TryCookPluginAsset(const CookOptions& options, const std::filesystem::path& source,
                                                                const Core::AssetMeta& meta, Core::ImportedAssetDB& database, bool cacheOnly = false);
NLS_COOK_API bool IsPluginImporterManifestCurrent(const Core::ArtifactManifest& manifest);
}
