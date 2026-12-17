#include "Assets/AssetImporter.h"

#include "Assets/ImporterConfigSettings.h"
#include "Assets/ImporterConfigCodec.h"

namespace NLS::Editor
{
template <typename TImporter>
bool ReadSettingsInto(TImporter& importer,
    const std::map<std::string, std::string>& settings,
    std::string& error)
{
    static_assert(std::is_base_of_v<AssetImporter, TImporter>,
        "ReadSettingsInto expects a concrete AssetImporter type.");
    // Importers are plain movable reflected values, so the codec must be bound
    // to the concrete object. NoCopy keeps the Variant pointing at live storage;
    // a copied AssetImporter base would make every field write land in a
    // temporary.
    meta::Variant view(importer, meta::variant_policy::NoCopy{});
    return DecodeImporterConfig(NLS_TYPEOF(TImporter), settings, view, &error);
}

template <typename TImporter>
void WriteSettingsFrom(const TImporter& importer,
    std::map<std::string, std::string>& settings)
{
    static_assert(std::is_base_of_v<AssetImporter, TImporter>,
        "WriteSettingsFrom expects a concrete AssetImporter type.");
    meta::Variant view(const_cast<TImporter&>(importer), meta::variant_policy::NoCopy{});
    EncodeImporterConfig(NLS_TYPEOF(TImporter), view, settings);
}

// Explicit instantiations keep the template bodies in one translation unit; the
// set matches the built-in importer types in ImporterTypeRegistry.
template bool ReadSettingsInto<ModelImporter>(ModelImporter&,
    const std::map<std::string, std::string>&, std::string&);
template void WriteSettingsFrom<ModelImporter>(const ModelImporter&,
    std::map<std::string, std::string>&);
template bool ReadSettingsInto<TextureImporter>(TextureImporter&,
    const std::map<std::string, std::string>&, std::string&);
template void WriteSettingsFrom<TextureImporter>(const TextureImporter&,
    std::map<std::string, std::string>&);
template bool ReadSettingsInto<GenericImporter>(GenericImporter&,
    const std::map<std::string, std::string>&, std::string&);
template void WriteSettingsFrom<GenericImporter>(const GenericImporter&,
    std::map<std::string, std::string>&);

meta::Type AssetImporter::ConfigType() const
{
    return NLS_TYPEOF(AssetImporter);
}

bool AssetImporter::ReadSettings(
    const std::map<std::string, std::string>&,
    std::string& error)
{
    // Reachable only when a concrete importer forgets to override. Fail loudly
    // instead of decoding against the abstract base, which declares no fields.
    error = "The importer configuration type is unavailable.";
    return false;
}

void AssetImporter::WriteSettings(std::map<std::string, std::string>&) const
{
}

bool AssetImporter::Import(AssetImportContext& context)
{
    // Reachable only when a concrete importer forgets to override. Fail loudly so
    // a missing pipeline shows up as an import error instead of a silent no-op.
    context.succeeded = false;
    context.error = "No import pipeline is implemented for importer '" +
        std::string(ImporterId() ? ImporterId() : "unknown") + "'.";
    return false;
}
} // namespace NLS::Editor
