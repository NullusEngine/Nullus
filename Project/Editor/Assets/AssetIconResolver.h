#pragma once

#include <string>
#include <string_view>
#include <unordered_map>

#include "Assets/AssetBrowserPresentation.h"
#include "Icons/EditorIconCatalog.h"

namespace NLS::Editor
{
    /**
    * The single authority for asset type -> icon id. Browser rows, file icons
    * and thumbnail fallbacks all delegate here; only this class owns the table.
    *
    * Priority for path-based lookups:
    *   plugin extension mapping
    *   -> language-specific extension (.cs/.lua)
    *   -> Core::InferAssetType(path)
    *   -> editor.icon.asset.default
    */
    class AssetIconResolver
    {
    public:
        static AssetIconResolver& Default();

        IconId ResolveAssetType(NLS::Core::AssetType p_type) const;
        IconId ResolvePath(std::string_view p_path) const;
        IconId ResolveImporter(std::string_view p_importerId) const;
        IconId ResolveBrowserType(AssetBrowserItemType p_type) const;
        /// @brief Resolves the folder icon for an empty/non-empty folder.
        /// @param empty Whether the folder has no assets.
        /// @return Folder or folder-empty icon id.
        IconId ResolveFolderIcon(bool empty) const;
        IconId ResolveThumbnailFallback(
            AssetThumbnailKind p_kind,
            std::string_view p_sourcePath = {}) const;

        // Plugins may override extension/importer mappings without touching the
        // Runtime AssetType enum. Keys are case-insensitive; extensions may be
        // passed with or without a leading dot.
        void RegisterExtension(std::string_view p_extension, IconId p_icon);
        void RegisterImporter(std::string_view p_importerId, IconId p_icon);
        void ClearPluginMappings();

        // Null-terminated id for legacy APIs that return const char*.
        static const char* IconIdCString(IconId p_icon) { return p_icon.value.data(); }

    private:
        static std::string NormalizeExtension(std::string_view p_extension);
        static std::string NormalizeKey(std::string_view p_key);

        std::unordered_map<std::string, std::string> m_extensionIcons;
        std::unordered_map<std::string, std::string> m_importerIcons;
    };
}
