#include "CookTypes.h"
#include "Core/Filesystem/FileSystemQuery.h"

namespace NLS::Cook
{
NLS::Guid MakeEngineAssetGuid(const std::string_view virtualPath)
{
    return NLS::Guid::NewDeterministic(
        "nullus-engine-asset:" + std::string(virtualPath));
}

bool IsEngineVirtualAssetPath(const std::string_view virtualPath)
{
    return virtualPath.starts_with("Assets/Engine/");
}

std::optional<NLS::Guid> ResolveEngineAssetGuid(
    const CookOptions& options, const std::string_view virtualPath)
{
    const auto path = std::filesystem::path(virtualPath).lexically_normal();
    const auto logicalPath = path.generic_string();
    if (path.has_root_path() || !IsEngineVirtualAssetPath(logicalPath))
        return std::nullopt;

    const auto source = options.projectRoot / path;
    // The typed query keeps the same three-way reading the error_code did: present, absent, or unanswerable.
    // Absence is a NORMAL answer here (a virtual asset that has no file), while an unanswerable query is not.
    const NLS::Core::StatusResult exists = NLS::Core::FilesystemQuery::Exists(source);
    if (!exists.Ok() && exists.error != NLS::Core::kFileSystemErrorNotFound)
        return std::nullopt;
    if (!exists.value)
        return MakeEngineAssetGuid(logicalPath);

    const NLS::Core::StatusResult regular = NLS::Core::FilesystemQuery::IsRegularFile(source);
    if (!regular.Ok() || !regular.value)
        return std::nullopt;

    const auto meta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(source));
    if (!meta || !meta->id.IsValid())
        return std::nullopt;
    return meta->id.GetGuid();
}
} // namespace NLS::Cook
