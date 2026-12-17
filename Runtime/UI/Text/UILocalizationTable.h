#pragma once

#include "UI/UIDef.h"
#include "Assets/Asset.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <Reflection/Macros.h>
#include "Text/UILocalizationTable.generated.h"

namespace NLS::Core { class AssetId; }

namespace NLS::UI
{
    STRUCT(UILocalizationEntry)
    {
        GENERATED_BODY()
        PROPERTY() std::string key;
        PROPERTY() std::string text;
    };

    STRUCT(UILocalizationDefinition) : Core::BuiltinAsset<Core::AssetType::LocalizationTable>
    {
        GENERATED_BODY()
        PROPERTY() uint32_t version = 1;
        PROPERTY() std::string locale;
        PROPERTY() std::string fallbackLocale;
        PROPERTY() std::vector<UILocalizationEntry> entries;
    };

    struct NLS_UI_API UILocalizationDiagnostic
    {
        std::string path;
        std::string message;
        bool error = true;
    };

    class NLS_UI_API UILocalizationTable final
    {
    public:
        static constexpr uint32_t CurrentSchemaVersion = 1u;
        static bool Compile(std::string_view source, const Core::AssetId& id,
            std::vector<uint8_t>& payload, std::string& error);

        static std::optional<UILocalizationTable> LoadFromJson(
            std::string_view json,
            std::vector<UILocalizationDiagnostic>* diagnostics = nullptr);
        static std::optional<UILocalizationTable> LoadFromArtifactPayload(
            std::span<const uint8_t> payload,
            const Core::AssetId& assetId,
            std::vector<UILocalizationDiagnostic>* diagnostics = nullptr);
        static std::optional<UILocalizationTable> LoadFromFile(
            const std::filesystem::path& path,
            std::vector<UILocalizationDiagnostic>* diagnostics = nullptr);
        static std::optional<UILocalizationTable> LoadFromArtifactFile(
            const std::filesystem::path& path,
            std::vector<UILocalizationDiagnostic>* diagnostics = nullptr);

        [[nodiscard]] uint32_t GetSchemaVersion() const { return m_schemaVersion; }
        [[nodiscard]] const std::string& GetLocale() const { return m_locale; }
        [[nodiscard]] const std::string& GetFallbackLocale() const { return m_fallbackLocale; }
        void SetFallbackLocale(std::string locale) { m_fallbackLocale = std::move(locale); }

        [[nodiscard]] bool Contains(std::string_view key) const;
        [[nodiscard]] const std::string* Lookup(std::string_view key) const;
        [[nodiscard]] std::string Format(
            std::string_view key,
            const std::unordered_map<std::string, std::string>& arguments = {}) const;

    private:
        uint32_t m_schemaVersion = CurrentSchemaVersion;
        std::string m_locale;
        std::string m_fallbackLocale;
        std::unordered_map<std::string, std::string> m_entries;
    };
}
