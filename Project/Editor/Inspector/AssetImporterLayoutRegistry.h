#pragma once

// AssetImporterLayoutRegistry — the per-type "AssetImporterEditor" hook.
//
// Importer UI is split into two layers: a shared header supplies Apply/Revert/Reimport, and a
// per-importer editor (model, texture) overrides the section layout.
// Nullus already has the first layer (InspectorView::DrawAssetImporterHeader
// plus AssetTargetAdapter actions). This registry is the second layer: it lets a
// concrete importer type declare which reflected Categories appear as Inspector
// sections and in what order.
//
// Design constraints:
//  * Field metadata (type, default, display name, tooltip) still comes only
//    from C++ reflection. This registry names *sections and table columns*, never
//    a field schema, so it does not duplicate ImporterConfigSchema data.
//  * Unregistered importer types keep the reflected Category order exactly as
//    BuildInspectorPropertySections already produces it, so plugins and the
//    generic importer need no registration.

#include <functional>
#include <string>
#include <vector>

#include <Reflection/Type.h>

namespace NLS::Editor
{
// One Inspector section declared for an importer type.
struct AssetImporterSection
{
    // Matches PropertyNode::metadata.header, which is the reflected Category
    // value (or a custom header) resolved by PropertyTypeTraits.
    std::string category;
    // Optional table title shown in the inspector. Empty keeps the category name.
    std::string displayName;
};

struct AssetImporterLayout
{
    // Reflected importer type this layout applies to.
    meta::Type importerType;
    // Sections in presentation order. Categories absent from this list keep their
    // reflected order and are appended after the declared ones.
    std::vector<AssetImporterSection> sections;
};

class AssetImporterLayoutRegistry
{
public:
    static AssetImporterLayoutRegistry& Get();

    // Registers (or replaces) the layout for `layout.importerType`.
    void Register(AssetImporterLayout layout);
    void Unregister(meta::Type importerType);
    void Clear();

    // Layout for a reflected importer type, or nullptr when it uses the reflected
    // Category order unchanged.
    [[nodiscard]] const AssetImporterLayout* Find(meta::Type importerType) const;

    // Declared section order for an importer type. Returns an empty vector when
    // the type has no layout, letting callers fall back to reflection order.
    [[nodiscard]] std::vector<std::string> SectionOrder(meta::Type importerType) const;

private:
    AssetImporterLayoutRegistry() = default;

    std::vector<AssetImporterLayout> m_layouts;
};

// Registers the built-in Model and Texture importer layouts. Safe to call
// repeatedly; skipped entirely when nothing is registered yet.
void EnsureBuiltinImporterLayoutsRegistered();
} // namespace NLS::Editor
