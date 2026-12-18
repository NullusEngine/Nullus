#pragma once

#include "UI/UIDef.h"
#include "UI/Styling/UIStyleSheet.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <unordered_map>
#include <string_view>
#include <vector>

namespace NLS::UI
{
/** @brief Parses NSS declarations and resolves file-based style imports. */
class NLS_UI_API NSSParser final
{
public:
    using ImportPolicy = std::function<bool(const std::filesystem::path&)>;

    /**
     * @brief Parses a resolved box-shadow value shared by NSS and typed NXML attributes.
     * @param value Offsets, optional blur and spread, and color, or none.
     * @return Parsed shadow, or no value for malformed lengths or colors.
     */
    [[nodiscard]] static std::optional<UIBoxShadow> ParseBoxShadow(std::string_view value);

    /**
     * @brief Loads a sheet and its relative imports in cascade order.
     * @param path Source file path.
     * @param diagnostics Optional source locations and errors.
     * @param allowImport Optional check invoked before reading each canonical imported path.
     * @return A complete stylesheet, or no value if any file is invalid.
     */
    [[nodiscard]] static std::optional<UIStyleSheet> ParseFile(
        const std::filesystem::path& path, std::vector<UIStyleDiagnostic>* diagnostics = nullptr,
        const ImportPolicy& allowImport = {});
    /**
     * @brief Parses a single NXML style attribute without selectors or imports.
     * @param declarations Inline declarations.
     * @param diagnostics Optional syntax diagnostics.
     * @return A rule ready for the cascade, or no value for invalid declarations.
     */
    [[nodiscard]] static std::optional<UIStyleRule> ParseInline(
        std::string_view declarations, std::vector<UIStyleDiagnostic>* diagnostics = nullptr);

    /**
     * @brief Parses standalone NSS text.
     * @param text Source rules without file imports.
     * @param diagnostics Optional errors from parsing selectors and declarations.
     * @param inheritedVariables Optional values supplied by an enclosing theme.
     * @return Parsed rules or no value on a structural error.
     */
    [[nodiscard]] static std::optional<UIStyleSheet> Parse(
        std::string_view text,
        std::vector<UIStyleDiagnostic>* diagnostics = nullptr,
        const std::unordered_map<std::string, std::string>* inheritedVariables = nullptr);
};
}
