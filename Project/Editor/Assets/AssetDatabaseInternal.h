#pragma once

#include "Assets/AssetDiagnostics.h"
#include "Assets/AssetImportManager.h"
#include "Assets/EditorAssetPath.h"
#include "Assets/SourceAssetDB.h"

#include <functional>
#include <optional>
#include <span>
#include <utility>

namespace NLS::Editor
{
/// @brief Filters a published source catalog using editor paths and labels.
/// @param roots Ordered asset mounts.
/// @param sources Catalog to search.
/// @param filter Name, type and label criteria.
/// @param searchInFolders Folders to include, or empty for all mounts.
/// @param readLabels Metadata lookup used only for label filters.
/// @return Matching paths in lexical order.
std::vector<std::string> SearchEditorAssets(
    const std::vector<EditorAssetRoot>& roots,
    const Core::SourceAssetDBRefreshResult& sources,
    const std::string& filter,
    const std::vector<std::string>& searchInFolders,
    const std::function<std::vector<std::string>(const std::string&)>& readLabels);

/// @brief Compares model texture lookup keys independently of letter case.
/// @param lhs First lookup key.
/// @param rhs Second lookup key.
/// @return True if the keys match.
bool EditorAssetNamesMatch(const std::string& lhs, const std::string& rhs);

/// @brief Computes the staging directory under the owning mount.
/// @param root Source mount.
/// @param id Source identity.
/// @return A short per-source path suitable for generated artifact names.
std::filesystem::path EditorArtifactStagingRoot(const EditorAssetRoot& root, Core::AssetId id);

/// @brief Validates and commits one catalog transaction before editor state is published.
/// @param roots Source mounts used to check captured inputs.
/// @param path Destination ArtifactDB.
/// @param sources Changes and dependencies belonging to this transaction.
/// @param expectedRevision Required snapshot, or null to merge with the latest catalog.
/// @param cancelled Optional cancellation probe checked immediately before commit.
/// @return Failure diagnostic, or no value on success.
std::optional<Core::AssetDiagnostic> CommitEditorArtifactBatch(
    const std::vector<EditorAssetRoot>& roots,
    const std::filesystem::path& path,
    std::span<const Core::AssetImportManager::Publication> sources,
    const std::pair<uint64_t, std::string>* expectedRevision,
    const std::function<bool()>& cancelled);
} // namespace NLS::Editor
