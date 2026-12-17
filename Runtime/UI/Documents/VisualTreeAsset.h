#pragma once

#include "UI/UIDef.h"
#include "UI/Layout/UICommon.h"
#include "UI/Documents/UIResourceReference.h"
#include "Guid.h"

#include <cstdint>
#include <functional>
#include <string_view>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace NLS::UI
{
    class UIElement;
    struct NxmlImportDiagnostic
    {
        std::string path;
        std::string message;
        bool error = true;
    };

    using NxmlAttributeValue = std::variant<bool, int64_t, uint64_t, double, std::string>;

    struct NxmlAttribute
    {
        std::string name;
        NxmlAttributeValue value;
    };

    // The typed import model. It is what the importer writes into a
    // VisualTreeAsset and what the runtime instantiates; no text document
    // survives past import.
    struct VisualElementAsset
    {
        UIElementType type = UIElementType::Unknown;
        std::string text;
        std::optional<double> value;
        std::optional<bool> checked;
        std::optional<int32_t> selected;
        std::string xmlType;
        std::string name;
        std::vector<std::string> classes;
        NLS::Guid nodeGuid = NLS::Guid::Empty();
        UILayoutParams layout;
        UIStyle style;
        bool hasLayout = false;
        bool hasStyle = false;
        bool passwordMode = false;
        bool passwordModeSpecified = false;
        bool focusable = false;
        bool focusableSpecified = false;
        int32_t pickingMode = 0;
        bool pickingModeSpecified = false;
        std::string tooltip;
        int32_t tabIndex = 0;
        bool tabIndexSpecified = false;
        std::string bindingPath;
        bool requiresRenderTarget = false;
        uint64_t textureId = 0u;
        uint32_t textureGeneration = 0u;
        uint64_t fontAssetId = 0u;
        uint32_t fontPixelSize = 16u;
        UITextureReference texture;
        UIFontReference font;
        UIInsets nineSlice;
        bool hasNineSlice = false;
        // Attribute presence distinguishes an explicit default from an omitted value.
        std::vector<std::string> authoredAttributes;
        std::vector<NxmlAttribute> attributes;
        std::string templateSource;
        bool templateExpanded = false;
        std::vector<NxmlAttribute> templateOverrides;
        std::vector<std::unique_ptr<VisualElementAsset>> children;
    };

    class NLS_UI_API VisualTreeAsset final
    {
    public:
        static constexpr uint32_t CurrentVersion = 1u;

        VisualTreeAsset() = default;
        ~VisualTreeAsset() = default;
        VisualTreeAsset(VisualTreeAsset&&) noexcept = default;
        VisualTreeAsset& operator=(VisualTreeAsset&&) noexcept = default;
        VisualTreeAsset(const VisualTreeAsset&) = delete;
        VisualTreeAsset& operator=(const VisualTreeAsset&) = delete;

        [[nodiscard]] const VisualElementAsset* GetRoot() const { return m_root.get(); }
        [[nodiscard]] VisualElementAsset* GetRoot() { return m_root.get(); }
        void SetRoot(std::unique_ptr<VisualElementAsset> root) { m_root = std::move(root); }

        [[nodiscard]] std::unique_ptr<UIElement> Instantiate() const;

        // Deep copies the typed tree. Templates use this instead of re-reading
        // source XML; a cloned asset no longer owns the importer document.
        [[nodiscard]] std::unique_ptr<VisualTreeAsset> Clone() const;
        [[nodiscard]] static std::unique_ptr<VisualElementAsset> CloneTree(const VisualElementAsset& node);

        using TemplateResolver = std::function<std::shared_ptr<const VisualTreeAsset>(std::string_view)>;
        // Replaces <template> references with cloned template trees and applies
        // the instance AttributeOverrides to the cloned root.
        bool ExpandTemplates(const TemplateResolver& resolver, std::string* error = nullptr);

        [[nodiscard]] uint32_t GetVersion() const { return m_version; }
        [[nodiscard]] const NLS::Guid& GetDocumentId() const { return m_documentId; }
        [[nodiscard]] const std::vector<std::string>& GetDependencies() const { return m_dependencies; }
        [[nodiscard]] const std::vector<std::string>& GetStyleSheets() const { return m_styleSheets; }
        [[nodiscard]] const std::vector<std::string>& GetTemplates() const { return m_templates; }

        void SetVersion(uint32_t value) { m_version = value; }
        void SetDocumentId(NLS::Guid value) { m_documentId = value; }
        void SetDependencies(std::vector<std::string> value) { m_dependencies = std::move(value); }
        void SetStyleSheets(std::vector<std::string> value) { m_styleSheets = std::move(value); }
        void SetTemplates(std::vector<std::string> value) { m_templates = std::move(value); }

    private:
        std::unique_ptr<VisualElementAsset> m_root;
        uint32_t m_version = CurrentVersion;
        NLS::Guid m_documentId = NLS::Guid::Empty();
        std::vector<std::string> m_dependencies;
        std::vector<std::string> m_styleSheets;
        std::vector<std::string> m_templates;
    };

    // Imports a neutral NXML document into the typed asset model. The importer
    // is the only layer that reads text; the runtime sees VisualTreeAsset only.
    class NLS_UI_API NxmlImporter final
    {
    public:
        [[nodiscard]] static std::optional<VisualTreeAsset> Import(
            std::string_view text,
            std::vector<NxmlImportDiagnostic>* diagnostics = nullptr);
    };
}
