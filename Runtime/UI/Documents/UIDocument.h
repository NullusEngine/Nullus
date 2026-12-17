#pragma once

#include "UI/UIDef.h"
#include "Base/Guid.h"
#include "Assets/Asset.h"
#include "Assets/AssetReference.h"
#include "UI/Core/VisualTree.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Core/UIElement.h"
#include "UI/Documents/UISignal.h"
#include "UI/Documents/VisualTreeAsset.h"
#include "UI/Documents/UIResourceReference.h"
#include "UI/Layout/YogaLayoutEngine.h"
#include "Reflection/RuntimeMetaProperties.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if !defined(__REFLECTION_PARSER__)
#include "Documents/UIDocument.generated.h"
#endif

namespace NLS::UI
{
    struct UIDocumentDiagnostic
    {
        std::string path;
        std::string message;
        bool error = true;
    };

    class UIDocumentInstance;
    class UIStyleSheet;

    class NLS_UI_API UIDocument final
    {
    public:
        static constexpr uint32_t CurrentSchemaVersion = 1u;

        UIDocument() = default;
        UIDocument(UIDocument&&) noexcept = default;
        UIDocument& operator=(UIDocument&&) noexcept = default;
        UIDocument(const UIDocument&) = delete;
        UIDocument& operator=(const UIDocument&) = delete;

        // Loads a neutral XML UI document.
        static std::optional<UIDocument> LoadFromSource(
            std::string_view sourceText,
            std::vector<UIDocumentDiagnostic>* diagnostics = nullptr);
        static std::optional<UIDocument> LoadFromXml(
            std::string_view xmlText,
            std::vector<UIDocumentDiagnostic>* diagnostics = nullptr);
        static std::optional<UIDocument> LoadFromFile(
            const std::filesystem::path& path,
            std::vector<UIDocumentDiagnostic>* diagnostics = nullptr);
        // Instantiate a working copy of an authored tree against its source folder.
        // Template expansion and style resolution belong to the preview copy.
        static std::optional<UIDocument> LoadFromAsset(
            VisualTreeAsset asset, const std::filesystem::path& sourcePath,
            std::vector<UIDocumentDiagnostic>* diagnostics = nullptr);
        static std::optional<UIDocument> LoadFromArtifactFile(
            const std::filesystem::path& path,
            std::vector<UIDocumentDiagnostic>* diagnostics = nullptr);
        static std::optional<UIDocument> LoadFromArtifactPayload(
            std::span<const uint8_t> payload,
            std::vector<UIDocumentDiagnostic>* diagnostics = nullptr);
        static std::optional<std::string> CanonicalizeSource(
            std::string_view sourceText, std::vector<UIDocumentDiagnostic>* diagnostics = nullptr, int indent = -1,
            std::vector<Core::AssetReference>* references = nullptr);

        [[nodiscard]] uint32_t GetSchemaVersion() const { return m_asset ? m_asset->GetVersion() : CurrentSchemaVersion; }
        [[nodiscard]] const NLS::Guid& GetDocumentId() const;
        [[nodiscard]] const std::string& GetSourceHash() const { return m_sourceHash; }
        [[nodiscard]] const std::vector<std::string>& GetDependencies() const;
        [[nodiscard]] const std::vector<std::shared_ptr<const UIStyleSheet>>& GetStyleSheets() const
        {
            return m_styleSheets;
        }
        [[nodiscard]] const VisualElementAsset& GetRootAsset() const
        {
            static const VisualElementAsset empty;
            return m_asset != nullptr && m_asset->GetRoot() != nullptr ? *m_asset->GetRoot() : empty;
        }
        [[nodiscard]] const VisualTreeAsset* GetAsset() const { return m_asset.get(); }

        std::unique_ptr<UIDocumentInstance> Instantiate() const;

        [[nodiscard]] UIDocument CloneWithStyleSheets(
            std::vector<std::shared_ptr<const UIStyleSheet>> styleSheets) const;

    private:
        friend struct UIDocumentAsset;
        static std::optional<UIDocument> FromAsset(VisualTreeAsset asset, std::string sourceHash = {}, std::vector<UIDocumentDiagnostic>* diagnostics = nullptr);
        std::unique_ptr<VisualTreeAsset> m_asset;
        std::string m_sourceHash;
        std::vector<std::shared_ptr<const UIStyleSheet>> m_styleSheets;
    };

    STRUCT(NLS_UI_API UIDocumentAsset)
        : Core::BuiltinAsset<Core::AssetType::VisualTreeAsset, UIDocument::CurrentSchemaVersion>
    {
        GENERATED_BODY()

        bool Read(std::string_view text, std::vector<UIDocumentDiagnostic>* diagnostics, int indent);
        const std::string& Source() const { return m_source; }
        void Transfer(Core::ObjectArchive& archive) override;

    private:
        std::string m_source;
    };

    class NLS_UI_API UIDocumentInstance final
    {
    public:
        UIDocumentInstance(const UIDocument& document, std::unique_ptr<UIElement> root);
        ~UIDocumentInstance() = default;

        // Owns a UI tree through unique_ptr; copying or moving would duplicate
        // element identity.
        UIDocumentInstance(const UIDocumentInstance&) = delete;
        UIDocumentInstance& operator=(const UIDocumentInstance&) = delete;
        UIDocumentInstance(UIDocumentInstance&&) = delete;
        UIDocumentInstance& operator=(UIDocumentInstance&&) = delete;

        [[nodiscard]] const NLS::Guid& GetDocumentId() const { return m_documentId; }
        [[nodiscard]] uint32_t GetGeneration() const { return m_generation; }
        [[nodiscard]] UIElement* GetRoot() { return m_tree.GetRoot(); }
        [[nodiscard]] const UIElement* GetRoot() const { return m_tree.GetRoot(); }
        [[nodiscard]] std::unique_ptr<UIElement> TakeRoot();
        UIElement* GetElement(const NLS::Guid& nodeGuid);
        const UIElement* GetElement(const NLS::Guid& nodeGuid) const;
        UIElement* GetElementByName(const std::string& name);
        const UIElement* GetElementByName(const std::string& name) const;

        void UpdateLayout(NLS::Maths::Vector2 viewportSize, float dpiScale = 1.0f);
        [[nodiscard]] std::shared_ptr<NLS::UI::UIDrawSnapshot> BuildDrawSnapshot(
            uint64_t frameId,
            uint32_t viewportWidth,
            uint32_t viewportHeight,
            float dpiScale = 1.0f) const;
        void Tick(float deltaSeconds);
        // Resolves authoring texture/font references against the installed
        // IUIDocumentResourceResolver and updates elements when async loads
        // complete. Safe to call every frame; no-op for documents without
        // resource references.
        void RefreshResources();
        [[nodiscard]] UISignalBus& Signals() { return m_signals; }
        [[nodiscard]] const UISignalBus& Signals() const { return m_signals; }
        [[nodiscard]] bool RequiresRenderTarget() const { return m_requiresRenderTarget; }

        // Rebuilds the tree while retaining compatible per-node state by
        // NodeGuid. Script handles are intentionally invalidated by the
        // generation increment, matching native-object hot reload semantics.
        bool Reload(const UIDocument& document, std::vector<UIDocumentDiagnostic>* diagnostics = nullptr);

    private:
        friend class UIDocument;

        struct ResourceSlot
        {
            NLS::Guid nodeGuid;
            UITextureReference texture;
            UIFontReference font;
            bool hasTexture = false;
            bool hasFont = false;
            uint64_t textureId = 0u;
            uint32_t textureGeneration = 0u;
            uint64_t fontId = 0u;
        };

        static void CopyCompatibleState(const UIElement& oldElement, UIElement& newElement);
        static bool ContainsRenderTargetRequirement(const VisualElementAsset& definition);

        NLS::Guid m_documentId = NLS::Guid::Empty();
        uint32_t m_generation = 1u;
        VisualTree m_tree;
        std::shared_ptr<const UIStyleSheet> m_cascade;
        std::vector<ResourceSlot> m_resourceSlots;
        NLS::Maths::Vector2 m_lastViewport;
        float m_lastDpiScale = 1.0f;
        // The document's own layout engine. One per instance: a node belongs to exactly one Yoga tree, so two
        // documents that shared an engine would hand Yoga two roots it cannot tell apart.
        YogaLayoutEngine m_layoutEngine;
        // The render thread receives a value snapshot. Keeping the last
        // immutable geometry here lets a static document skip layout and
        // geometry rebuilds while still producing a frame-scoped hand-off.
        mutable std::shared_ptr<NLS::UI::UIDrawSnapshot> m_cachedSnapshot;
        mutable NLS::Maths::Vector2 m_cachedViewport;
        mutable float m_cachedDpiScale = 1.0f;
        // Text geometry is resolved against the live font atlas, so the cache is
        // only valid for the atlas layout and texture identity it was built with.
        mutable uint64_t m_cachedFontAtlasTextureId = 0u;
        mutable uint32_t m_cachedFontAtlasTextureGeneration = 0u;
        mutable uint64_t m_cachedFontAtlasContentGeneration = 0u;
        bool m_requiresRenderTarget = false;
        UISignalBus m_signals;
    };
}
