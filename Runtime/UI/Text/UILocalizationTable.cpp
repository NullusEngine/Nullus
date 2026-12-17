#include "UI/Text/UILocalizationTable.h"

#include "Assets/SerializedFile.h"
#include <Assets/StructuredArtifactCodec.h>
#include <AssemblyCore.h>
#include <Json/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace NLS::UI
{
    namespace
    {
        using Json = nlohmann::json;

        void AddDiagnostic(
            std::vector<UILocalizationDiagnostic>* diagnostics,
            std::string path,
            std::string message)
        {
            if (diagnostics)
                diagnostics->push_back({ std::move(path), std::move(message), true });
        }

        std::string ReplaceArguments(
            std::string value,
            const std::unordered_map<std::string, std::string>& arguments)
        {
            for (const auto& [name, replacement] : arguments)
            {
                const std::string token = "{" + name + "}";
                size_t offset = 0u;
                while ((offset = value.find(token, offset)) != std::string::npos)
                {
                    value.replace(offset, token.size(), replacement);
                    offset += replacement.size();
                }
            }
            return value;
        }

        bool ValidateDefinition(UILocalizationDefinition& value, std::string& error)
        {
            if (value.version != UILocalizationTable::CurrentSchemaVersion)
            {
                error = "unsupported .loc schema version";
                return false;
            }
            std::sort(value.entries.begin(), value.entries.end(),
                [](const auto& a, const auto& b) { return a.key < b.key; });
            if (std::adjacent_find(value.entries.begin(), value.entries.end(),
                    [](const auto& a, const auto& b) { return a.key == b.key; }) != value.entries.end())
            {
                error = "duplicate localization key";
                return false;
            }
            return true;
        }
    }

    static bool ReadDefinition(std::string_view source, const Core::AssetId& id,
        UILocalizationDefinition& value, std::string& error)
    {
        try
        {
            const auto json = Json::parse(source);
            AssemblyCore::Initialize();
            meta::Variant target(value, meta::variant_policy::NoCopy {});
            if (json.value("format", std::string {}) == "Nullus.AssetDefinition")
            {
                std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
                if (!Core::AssetDefinitionSerializer::Deserialize(target, source,
                    {Core::MakeAssetTypeId("localization"), id, "localization", UILocalizationTable::CurrentSchemaVersion}, diagnostics))
                {
                    error = diagnostics.front().message;
                    return false;
                }
            }
            else
            {
                const auto& entries = json.at("entries");
                if (!entries.is_object())
                    throw std::runtime_error("entries must be an object");
                auto fields = json;
                fields["entries"] = Json::array();
                for (const auto& [key, text] : entries.items())
                    fields["entries"].push_back({{"key", key}, {"text", text}});
                Core::AssetDefinitionSerializer::DeserializeFields(target, fields, {"version"});
            }
            return ValidateDefinition(value, error);
        }
        catch (const std::exception& exception)
        {
            error = exception.what();
            return false;
        }
    }

    bool UILocalizationTable::Compile(std::string_view source, const Core::AssetId& id,
        std::vector<uint8_t>& payload, std::string& error)
    {
        UILocalizationDefinition definition;
        if (!ReadDefinition(source, id, definition, error)) return false;
        AssemblyCore::Initialize();
        std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
        if (Core::GenericStructuredArtifactCodec::Encode(meta::Variant(definition, meta::variant_policy::NoCopy {}),
                {Core::MakeAssetTypeId("localization"), id, "localization", CurrentSchemaVersion}, payload, diagnostics))
            return true;
        error = diagnostics.front().message;
        return false;
    }

    std::optional<UILocalizationTable> UILocalizationTable::LoadFromJson(
        std::string_view source, std::vector<UILocalizationDiagnostic>* diagnostics)
    {
        UILocalizationDefinition definition;
        std::string error;
        if (!ReadDefinition(source, {}, definition, error))
        {
            AddDiagnostic(diagnostics, "$", std::move(error));
            return {};
        }
        UILocalizationTable table;
        table.m_locale = std::move(definition.locale);
        table.m_fallbackLocale = std::move(definition.fallbackLocale);
        for (auto& entry : definition.entries)
            table.m_entries.emplace(std::move(entry.key), std::move(entry.text));
        return table;
    }

    std::optional<UILocalizationTable> UILocalizationTable::LoadFromArtifactPayload(
        const std::span<const uint8_t> payload, const Core::AssetId& assetId,
        std::vector<UILocalizationDiagnostic>* diagnostics)
    {
        AssemblyCore::Initialize();
        UILocalizationDefinition definition;
        meta::Variant target(definition, meta::variant_policy::NoCopy {});
        std::vector<Core::AssetDefinitionDiagnostic> codecDiagnostics;
        if (!Core::GenericStructuredArtifactCodec::Decode(target, payload,
                {Core::MakeAssetTypeId("localization"), assetId, "localization", CurrentSchemaVersion},
                codecDiagnostics))
        {
            // Native importers emit the reflected CBOR payload above. Plugin
            // importers are also allowed to return the documented JSON table
            // payload; keep that boundary compatible without weakening native
            // artifact validation.
            const std::string text(reinterpret_cast<const char*>(payload.data()), payload.size());
            if (auto jsonTable = LoadFromJson(text, diagnostics); jsonTable.has_value())
                return jsonTable;
            AddDiagnostic(diagnostics, "$", codecDiagnostics.empty()
                ? "could not decode localization artifact payload"
                : codecDiagnostics.front().message);
            return {};
        }

        std::string error;
        if (!ValidateDefinition(definition, error))
        {
            AddDiagnostic(diagnostics, "$", std::move(error));
            return {};
        }

        UILocalizationTable table;
        table.m_locale = std::move(definition.locale);
        table.m_fallbackLocale = std::move(definition.fallbackLocale);
        for (auto& entry : definition.entries)
            table.m_entries.emplace(std::move(entry.key), std::move(entry.text));
        return table;
    }

    std::optional<UILocalizationTable> UILocalizationTable::LoadFromFile(
        const std::filesystem::path& path,
        std::vector<UILocalizationDiagnostic>* diagnostics)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
			AddDiagnostic(diagnostics, path.string(), "could not open .loc localization table");
            return std::nullopt;
        }
        std::ostringstream contents;
        contents << input.rdbuf();
        return LoadFromJson(contents.str(), diagnostics);
    }

    std::optional<UILocalizationTable> UILocalizationTable::LoadFromArtifactFile(
        const std::filesystem::path& path,
        std::vector<UILocalizationDiagnostic>* diagnostics)
    {
        const auto payload = NLS::Core::ReadSerializedFilePayloadTextFromFile(
            path,
            NLS::Core::ArtifactType::LocalizationTable,
            CurrentSchemaVersion);
        if (!payload.has_value())
        {
            AddDiagnostic(diagnostics, path.string(), "could not read .loc artifact container");
            return std::nullopt;
        }
        return LoadFromArtifactPayload(
            {reinterpret_cast<const uint8_t*>(payload->payload.data()), payload->payload.size()},
            payload->metadata.sourceAssetId, diagnostics);
    }

    bool UILocalizationTable::Contains(const std::string_view key) const
    {
        return m_entries.find(std::string(key)) != m_entries.end();
    }

    const std::string* UILocalizationTable::Lookup(const std::string_view key) const
    {
        const auto iterator = m_entries.find(std::string(key));
        return iterator == m_entries.end() ? nullptr : &iterator->second;
    }

    std::string UILocalizationTable::Format(
        const std::string_view key,
        const std::unordered_map<std::string, std::string>& arguments) const
    {
        const auto* value = Lookup(key);
        return value == nullptr ? std::string(key) : ReplaceArguments(*value, arguments);
    }
}
