#include "Assets/ImporterTypeRegistry.h"

#include <Reflection/Constructor.h>

#include <algorithm>
#include <mutex>

#include "Assets/AssetImporterSettings.h"
#include "Assets/ImporterConfigSettings.h"

namespace NLS::Editor
{
namespace
{
std::string LowerAscii(std::string_view value)
{
    std::string result;
    result.reserve(value.size());
    for (const unsigned char character : value)
        result.push_back(static_cast<char>(std::tolower(character)));
    return result;
}
} // namespace

ImporterTypeRegistry& ImporterTypeRegistry::Get()
{
    static ImporterTypeRegistry registry;
    return registry;
}

void ImporterTypeRegistry::Register(ImporterTypeDescriptor descriptor)
{
    if (descriptor.importerId.empty() || !descriptor.type.IsValid() || !descriptor.create)
        return;
    Unregister(descriptor.importerId);
    m_descriptors.push_back(std::move(descriptor));
}

void ImporterTypeRegistry::Unregister(const std::string_view importerId)
{
    const auto id = LowerAscii(importerId);
    std::erase_if(m_descriptors, [&id](const ImporterTypeDescriptor& descriptor)
    {
        return LowerAscii(descriptor.importerId) == id;
    });
}

void ImporterTypeRegistry::Clear()
{
    m_descriptors.clear();
}

const ImporterTypeDescriptor* ImporterTypeRegistry::FindById(const std::string_view importerId) const
{
    const auto id = LowerAscii(importerId);
    const auto found = std::find_if(m_descriptors.begin(), m_descriptors.end(),
        [&id](const ImporterTypeDescriptor& descriptor)
        {
            return LowerAscii(descriptor.importerId) == id;
        });
    return found != m_descriptors.end() ? &*found : nullptr;
}

const ImporterTypeDescriptor* ImporterTypeRegistry::FindForAssetType(
    const NLS::Core::AssetType assetType) const
{
    const auto found = std::find_if(m_descriptors.begin(), m_descriptors.end(),
        [assetType](const ImporterTypeDescriptor& descriptor)
        {
            return descriptor.assetType == assetType;
        });
    return found != m_descriptors.end() ? &*found : nullptr;
}

const std::vector<ImporterTypeDescriptor>& ImporterTypeRegistry::Descriptors() const
{
    return m_descriptors;
}

meta::Variant ImporterTypeRegistry::CreateImporter(
    const std::string_view importerId) const
{
    if (const auto* descriptor = FindById(importerId))
        return descriptor->create();
    // Unknown/plugin ids keep an editable reflected surface instead of failing.
    if (const auto* fallback = FindById(kGenericImporterId))
        return fallback->create();
    return {};
}

void ImporterTypeRegistry::RegisterPluginImporter(const std::string_view pluginImporterId)
{
    if (pluginImporterId.empty())
        return;
    // Already mapped: keep the existing descriptor so its version and hooks
    // survive repeated plugin refreshes.
    if (FindById(pluginImporterId) != nullptr)
        return;

    EnsureBuiltinImportersRegistered();
    const auto* generic = FindById(kGenericImporterId);
    if (generic == nullptr)
        return;

    // A plugin importer keeps its own IMPORTER_ID in .meta but exposes the
    // generic reflected configuration, exactly like a shared importer
    // for every type that reads the same fields.
    Register({
        .importerId = std::string(pluginImporterId),
        .assetType = generic->assetType,
        .type = generic->type,
        .currentVersion = generic->currentVersion,
        .create = generic->create});
}

void EnsureBuiltinImportersRegistered()
{
    // Idempotent rather than std::call_once: tests (and domain reloads) call
    // Clear() and must be able to re-register the built-ins afterwards. Re-check
    // membership on each call and only add what is missing.
    auto& registry = ImporterTypeRegistry::Get();

    // Importers are plain reflected value types, so their ordinary constructor
    // produces an owning Variant. No Object adoption is involved.
    const auto makeImporter = [](const meta::Type type)
    {
        return [type]
        {
            const auto constructor = type.GetConstructor();
            return constructor.IsValid() ? constructor.Invoke() : meta::Variant{};
        };
    };

    // Designated initializers keep this correct as the descriptor grows
    // (the import hook was added for step 7).
    if (registry.FindById("scene-model") == nullptr)
    {
        registry.Register({
            .importerId = "scene-model",
            .assetType = NLS::Core::AssetType::ModelScene,
            .type = NLS_TYPEOF(ModelImporter),
            .currentVersion = NLS::Core::GetCurrentImporterVersion(
                NLS::Core::AssetType::ModelScene),
            .create = makeImporter(NLS_TYPEOF(ModelImporter))});
    }

    if (registry.FindById("texture") == nullptr)
    {
        registry.Register({
            .importerId = "texture",
            .assetType = NLS::Core::AssetType::Texture,
            .type = NLS_TYPEOF(TextureImporter),
            .currentVersion = NLS::Core::GetCurrentImporterVersion(
                NLS::Core::AssetType::Texture),
            .create = makeImporter(NLS_TYPEOF(TextureImporter))});
    }

    if (registry.FindById(kGenericImporterId) == nullptr)
    {
        registry.Register({
            .importerId = kGenericImporterId,
            .assetType = NLS::Core::AssetType::Unknown,
            .type = NLS_TYPEOF(GenericImporter),
            .currentVersion = 1u,
            .create = makeImporter(NLS_TYPEOF(GenericImporter))});
    }
}
} // namespace NLS::Editor
