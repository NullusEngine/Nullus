#include "Inspector/AssetImporterLayoutRegistry.h"

#include <algorithm>
#include <mutex>
#include <utility>

#include <Reflection/Type.h>

#include "Assets/ImporterConfigSettings.h"

namespace NLS::Editor
{
AssetImporterLayoutRegistry& AssetImporterLayoutRegistry::Get()
{
    static AssetImporterLayoutRegistry registry;
    return registry;
}

void AssetImporterLayoutRegistry::Register(AssetImporterLayout layout)
{
    if (!layout.importerType.IsValid())
        return;
    for (auto& existing : m_layouts)
    {
        if (existing.importerType == layout.importerType)
        {
            existing = std::move(layout);
            return;
        }
    }
    m_layouts.push_back(std::move(layout));
}

void AssetImporterLayoutRegistry::Unregister(const meta::Type importerType)
{
    m_layouts.erase(
        std::remove_if(m_layouts.begin(), m_layouts.end(), [&importerType](const auto& layout)
        {
            return layout.importerType == importerType;
        }),
        m_layouts.end());
}

void AssetImporterLayoutRegistry::Clear()
{
    m_layouts.clear();
}

const AssetImporterLayout* AssetImporterLayoutRegistry::Find(const meta::Type importerType) const
{
    if (!importerType.IsValid())
        return nullptr;
    for (const auto& layout : m_layouts)
        if (layout.importerType == importerType)
            return &layout;
    return nullptr;
}

std::vector<std::string> AssetImporterLayoutRegistry::SectionOrder(const meta::Type importerType) const
{
    std::vector<std::string> result;
    const auto* layout = Find(importerType);
    if (layout == nullptr)
        return result;
    result.reserve(layout->sections.size());
    for (const auto& section : layout->sections)
        if (!section.category.empty())
            result.push_back(section.category);
    return result;
}

void EnsureBuiltinImporterLayoutsRegistered()
{
    static std::once_flag once;
    std::call_once(once, []
    {
        auto& registry = AssetImporterLayoutRegistry::Get();

        // Model importers lead with the knobs artists change most often; the
        // assimp tuning categories trail. Ordering here only affects presentation
        // order, never persistence or field availability.
        registry.Register({
            NLS_TYPEOF(NLS::Editor::ModelImporter),
            {
                {"Model", "Model"},
                {"Meshes", "Meshes"},
                {"Normals & Tangents", "Normals & Tangents"},
                {"Rig", "Rig"},
                {"Animation", "Animation"},
                {"LOD", "Level of Detail"},
                {"Distance Field", "Distance Field"},
                {"Materials", "Materials"},
                {"Geometry", "Geometry"},
                {"Advanced", "Advanced"},
            }});

        // Texture importer ordering: texture settings first, then Sprite-specific rows, then
        // platform/compression.
        registry.Register({
            NLS_TYPEOF(NLS::Editor::TextureImporter),
            {
                {"Texture", "Texture"},
                {"Sprite", "Sprite"},
                {"Advanced", "Advanced"},
            }});

        // GenericImporter intentionally has no layout: plugin importers inherit
        // the reflected Category order without needing editor-specific code.
    });
}
} // namespace NLS::Editor
