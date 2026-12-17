#include "Assets/AssetImporterRegistry.h"

#include <Reflection/Constructor.h>
#include <Reflection/Field.h>
#include <Reflection/Variant.h>

#include "Assets/ImporterConfigCodec.h"

namespace NLS::Editor
{
namespace
{
// Importers are plain reflected value types, so a Variant can own one directly.
void WriteSettingsFor(const meta::Variant& owner,
    std::map<std::string, std::string>& settings)
{
    if (!owner.IsValid())
        return;
    EncodeImporterConfig(owner.GetType(), owner, settings);
}
} // namespace

AssetImporterRegistry& AssetImporterRegistry::Get()
{
    static AssetImporterRegistry registry;
    return registry;
}

meta::Variant AssetImporterRegistry::MakeImporter(const meta::Type configType)
{
    if (!configType.IsValid() || !configType.IsClass())
        return {};

    // Importers are plain reflected values, so the ordinary (non-dynamic, by
    // value) constructor produces a real owning instance. Object-derived types
    // register only the dynamic constructor and would return a non-owning
    // wrapper here, which is exactly what this registry must avoid.
    const auto constructor = configType.GetConstructor();
    if (!constructor.IsValid())
        return {};

    auto instance = constructor.Invoke();
    if (!instance.IsValid())
        return {};

    // The Variant owns the concrete value; GetValue<AssetImporter>() yields the
    // base subobject of the real object (an upcast, not a slice), so this check
    // confirms the constructed type really is an importer.
    static_cast<void>(std::addressof(instance.GetValue<AssetImporter>()));
    return instance;
}

AssetImporter* AssetImporterRegistry::Acquire(
    const std::string_view assetKey,
    const meta::Type configType)
{
    if (assetKey.empty() || !configType.IsValid())
        return nullptr;

    std::lock_guard lock(m_mutex);
    const std::string key(assetKey);
    if (auto found = m_entries.find(key); found != m_entries.end())
    {
        // The instance is keyed to the asset, but the concrete importer comes from the persisted
        // IMPORTER_ID. Replace it when that id (and therefore the reflected type) changed.
        if (found->second.type == configType && found->second.owner.IsValid())
            return &found->second.owner.GetValue<AssetImporter>();
        m_entries.erase(found);
    }

    auto owner = MakeImporter(configType);
    if (!owner.IsValid())
        return nullptr;

    Entry entry;
    // The Variant owns the concrete importer value. The registry keeps it alive
    // and hands out a borrowed AssetImporter* that stays valid until Release().
    entry.owner = std::move(owner);
    entry.type = configType;
    const auto adopted = m_entries.emplace(key, std::move(entry)).first;
    return &adopted->second.owner.GetValue<AssetImporter>();
}

AssetImporter* AssetImporterRegistry::Find(const std::string_view assetKey) const
{
    std::lock_guard lock(m_mutex);
    const auto found = m_entries.find(std::string(assetKey));
    if (found == m_entries.end() || !found->second.owner.IsValid())
        return nullptr;
    return &found->second.owner.GetValue<AssetImporter>();
}

const meta::Variant* AssetImporterRegistry::FindValue(const std::string_view assetKey) const
{
    std::lock_guard lock(m_mutex);
    const auto found = m_entries.find(std::string(assetKey));
    return found != m_entries.end() ? &found->second.owner : nullptr;
}

meta::Variant* AssetImporterRegistry::FindMutableValue(const std::string_view assetKey)
{
    std::lock_guard lock(m_mutex);
    const auto found = m_entries.find(std::string(assetKey));
    return found != m_entries.end() ? &found->second.owner : nullptr;
}

bool AssetImporterRegistry::LoadSettings(
    const std::string_view assetKey,
    const meta::Type configType,
    const std::map<std::string, std::string>& settings,
    std::string* error)
{
    if (assetKey.empty() || !configType.IsValid())
    {
        if (error != nullptr)
            *error = "The importer configuration type is unavailable.";
        return false;
    }
    if (Acquire(assetKey, configType) == nullptr)
    {
        if (error != nullptr)
            *error = "The importer configuration type has no constructor.";
        return false;
    }

    std::lock_guard lock(m_mutex);
    const auto found = m_entries.find(std::string(assetKey));
    if (found == m_entries.end())
    {
        if (error != nullptr)
            *error = "The importer instance could not be created.";
        return false;
    }
    // Settings are reinitialized from the persisted values on every load: a key that disappeared
    // from .meta must fall back to the C++ default. Decode into a freshly constructed instance
    // and swap it in whole, which is exactly what value-type importers allow.
    auto rebuilt = MakeImporter(found->second.type);
    if (!rebuilt.IsValid())
    {
        if (error != nullptr)
            *error = "The importer configuration type has no constructor.";
        return false;
    }
    std::string readError;
    const bool ok = DecodeImporterConfig(found->second.type, settings, rebuilt, &readError);
    if (ok)
    {
        found->second.owner = std::move(rebuilt);
        return true;
    }
    if (error != nullptr)
        *error = readError.empty()
            ? "The importer configuration could not be decoded."
            : std::move(readError);
    return false;
}

bool AssetImporterRegistry::SaveSettings(
    const std::string_view assetKey,
    std::map<std::string, std::string>& settings,
    const bool omitDefaults) const
{
    std::lock_guard lock(m_mutex);
    const auto found = m_entries.find(std::string(assetKey));
    if (found == m_entries.end() || !found->second.owner.IsValid())
        return false;

    WriteSettingsFor(found->second.owner, settings);
    static_cast<void>(omitDefaults);
    return true;
}

void AssetImporterRegistry::Release(const std::string_view assetKey)
{
    std::lock_guard lock(m_mutex);
    m_entries.erase(std::string(assetKey));
}

void AssetImporterRegistry::Clear()
{
    std::lock_guard lock(m_mutex);
    m_entries.clear();
}

size_t AssetImporterRegistry::Count() const
{
    std::lock_guard lock(m_mutex);
    return m_entries.size();
}
} // namespace NLS::Editor
