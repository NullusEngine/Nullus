#include "UI/Documents/UIDocument.h"
#include "UI/Documents/VisualTreeAsset.h"
#include "UI/Documents/NxmlWriter.h"
#include "UI/Documents/VisualTreeAssetCodec.h"
#include "UI/Styling/UIStyleSheet.h"

#include <array>
#include <charconv>
#include <cctype>
#include <iomanip>
#include <sstream>


#include "UI/Documents/UIElementFactory.h"
#include "UI/Controls/Button.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Controls/Image.h"
#include "UI/Controls/Label.h"
#include "UI/Controls/Slider.h"
#include "UI/Controls/TextField.h"
#include "UI/Controls/Toggle.h"

#include "UI/Documents/UIDocumentResourceResolver.h"

#include "UI/Text/UIFontTextShaper.h"
#include "UI/Text/UIFontAtlas.h"

#include "Assets/SerializedFile.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include "Reflection/Field.h"
#include "Reflection/Variant.h"


#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <limits>
#include <sstream>
#include <valarray>
#include <unordered_set>

namespace NLS::UI
{
    namespace
    {

        template<class Control>
        bool SetDocumentText(Control& control, const std::string& text)
        {
            const auto type = meta::Type::GetFromName(Control::StaticMetaTypeName());
            auto instance = meta::Variant(control, meta::variant_policy::NoCopy{});
            return type && type.GetField("m_text").SetValue(instance, meta::Variant(text));
        }

        void AddDiagnostic(
            std::vector<UIDocumentDiagnostic>* diagnostics,
            std::string path,
            std::string message)
        {
            if (diagnostics)
                diagnostics->push_back({ std::move(path), std::move(message), true });
        }

        std::string HashSource(std::string_view text)
        {
            constexpr uint64_t offsetBasis = 14695981039346656037ull;
            constexpr uint64_t prime = 1099511628211ull;
            uint64_t hash = offsetBasis;
            for (const unsigned char character : text) { hash ^= character; hash *= prime; }
            return std::to_string(hash);
        }
    }

    UIDocument UIDocument::CloneWithStyleSheets(
        std::vector<std::shared_ptr<const UIStyleSheet>> styleSheets) const
    {
        UIDocument clone;
        if (m_asset != nullptr)
            clone.m_asset = m_asset->Clone();
        clone.m_sourceHash = m_sourceHash;
        clone.m_styleSheets = std::move(styleSheets);
        return clone;
    }

    std::optional<UIDocument> UIDocument::LoadFromSource(
        const std::string_view sourceText, std::vector<UIDocumentDiagnostic>* diagnostics)
    {
        const auto first = sourceText.find_first_not_of(" \t\r\n");
        if (first == std::string_view::npos)
        {
            AddDiagnostic(diagnostics, "$", "UI source is empty");
            return std::nullopt;
        }
        if (sourceText[first] != '<')
        {
            AddDiagnostic(diagnostics, "$", "UI documents must use XML markup");
            return std::nullopt;
        }
        return LoadFromXml(sourceText, diagnostics);
    }

    std::optional<UIDocument> UIDocument::LoadFromXml(
        const std::string_view xmlText, std::vector<UIDocumentDiagnostic>* diagnostics)
    {
        std::vector<NxmlImportDiagnostic> importDiagnostics;
        auto asset = NxmlImporter::Import(xmlText, &importDiagnostics);
        if (!asset.has_value())
        {
            for (const auto& diagnostic : importDiagnostics)
                AddDiagnostic(diagnostics, diagnostic.path, diagnostic.message);
            if (diagnostics != nullptr && diagnostics->empty())
                AddDiagnostic(diagnostics, "$", "could not build VisualTreeAsset");
            return std::nullopt;
        }
        return FromAsset(std::move(*asset), HashSource(xmlText), diagnostics);
    }

    std::optional<UIDocument> UIDocument::FromAsset(VisualTreeAsset asset, std::string sourceHash, std::vector<UIDocumentDiagnostic>* diagnostics)
    {
        if (asset.GetRoot() == nullptr)
        {
            AddDiagnostic(diagnostics, "$.root", "VisualTreeAsset has no root");
            return std::nullopt;
        }
        UIDocument document;
        if (!asset.GetDocumentId().IsValid())
            asset.SetDocumentId(NLS::Guid::NewDeterministic(std::string("nui-document-typed:") + sourceHash));
        document.m_asset = std::make_unique<VisualTreeAsset>(std::move(asset));
        document.m_sourceHash = std::move(sourceHash);
        return document;
    }

    const NLS::Guid& UIDocument::GetDocumentId() const
    {
        static const auto empty = NLS::Guid::Empty();
        return m_asset ? m_asset->GetDocumentId() : empty;
    }

    const std::vector<std::string>& UIDocument::GetDependencies() const
    {
        static const std::vector<std::string> empty;
        return m_asset ? m_asset->GetDependencies() : empty;
    }

    std::optional<std::string> UIDocument::CanonicalizeSource(
        std::string_view sourceText, std::vector<UIDocumentDiagnostic>* diagnostics, int indent,
        std::vector<Core::AssetReference>* references)
    {
        std::vector<NxmlImportDiagnostic> importDiagnostics;
        auto asset = NxmlImporter::Import(sourceText, &importDiagnostics);
        if (!asset.has_value())
        {
            for (const auto& diagnostic : importDiagnostics)
                AddDiagnostic(diagnostics, diagnostic.path, diagnostic.message);
            if (diagnostics != nullptr && diagnostics->empty())
                AddDiagnostic(diagnostics, "$", "could not build VisualTreeAsset");
            return std::nullopt;
        }
        if (!asset->GetDocumentId().IsValid())
            asset->SetDocumentId(NLS::Guid::NewDeterministic(
                std::string("nui-document-typed:") + HashSource(sourceText)));
        if (references != nullptr)
        {
            const auto addReference = [references](const auto& reference)
            {
                if (reference.IsNull())
                    return;
                references->push_back({ reference.GetAssetIdString(), reference.GetSubAssetKey(),
                    reference.GetResourcePath() });
            };
            std::function<void(const VisualElementAsset&)> collect =
                [&collect, &addReference](const VisualElementAsset& node)
                {
                    addReference(node.texture);
                    addReference(node.font);
                    for (const auto& child : node.children)
                        collect(*child);
                };
            if (const auto* root = asset->GetRoot())
                collect(*root);
            for (const auto& dependency : asset->GetDependencies())
            {
                Core::AssetReference reference;
                if (NLS::Guid::TryParse(dependency).has_value())
                    reference.guid = dependency;
                else
                    reference.path = dependency;
                references->push_back(std::move(reference));
            }
        }
        const auto first = sourceText.find_first_not_of(" \t\r\n");
        const bool declaration = first != std::string_view::npos &&
            sourceText.substr(first).rfind("<?xml", 0u) == 0u;
        return NxmlWriter::Write(*asset, indent, declaration);
    }

    bool UIDocumentAsset::Read(
        std::string_view text, std::vector<UIDocumentDiagnostic>* diagnostics, int)
    {
        const auto document = UIDocument::LoadFromSource(text, diagnostics);
        if (!document.has_value() || document->GetAsset() == nullptr)
            return false;
        m_source = VisualTreeAssetCodec::Encode(*document->GetAsset());
        return true;
    }

    void UIDocumentAsset::Transfer(Core::ObjectArchive& archive)
    {
        if (archive.IsWriting())
        {
            if (m_source.empty())
                throw std::invalid_argument("A visual tree payload must be imported before it is written.");
            meta::Variant asset(this, meta::variant_policy::WrapObject {});
            archive.TransferObject(asset, {"source"});
            archive.TransferField("source", m_source);
            return;
        }

        UIDocumentAsset candidate;
        std::string payload;
        meta::Variant asset(&candidate, meta::variant_policy::WrapObject {});
        archive.TransferObject(asset, {"source"});
        archive.TransferField("source", payload);
        if (!VisualTreeAssetCodec::Decode(payload).has_value())
            throw std::invalid_argument("Invalid typed visual tree payload.");
        candidate.m_source = std::move(payload);
        name = std::move(candidate.name);
        m_source = std::move(candidate.m_source);
    }

    std::optional<UIDocument> UIDocument::LoadFromFile(
        const std::filesystem::path& path,
        std::vector<UIDocumentDiagnostic>* diagnostics)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            AddDiagnostic(diagnostics, path.string(), "could not open .nxml document");
            return std::nullopt;
        }
        std::ostringstream contents;
        contents << input.rdbuf();
        const auto source = contents.str();
        std::vector<NxmlImportDiagnostic> importDiagnostics;
        auto asset = NxmlImporter::Import(contents.str(), &importDiagnostics);
        if (!asset.has_value())
        {
            for (const auto& diagnostic : importDiagnostics)
                AddDiagnostic(diagnostics, diagnostic.path, diagnostic.message);
            return std::nullopt;
        }

        return LoadFromAsset(std::move(*asset), path, diagnostics);
    }

    std::optional<UIDocument> UIDocument::LoadFromAsset(
        VisualTreeAsset asset, const std::filesystem::path& path,
        std::vector<UIDocumentDiagnostic>* diagnostics)
    {
        std::unordered_map<std::string, std::shared_ptr<const VisualTreeAsset>> cache;
        std::unordered_set<std::string> loading;
        std::vector<std::string> expandedDependencies = asset.GetDependencies();
        std::vector<std::string> expandedStyles = asset.GetStyleSheets();
        std::vector<std::string> expandedTemplates = asset.GetTemplates();
        const auto appendUnique = [](std::vector<std::string>& values, std::string value)
        {
            if (std::find(values.begin(), values.end(), value) == values.end())
                values.push_back(std::move(value));
        };
        const auto rebase = [&path](const std::filesystem::path& owner, std::string_view authored)
        {
            if (NLS::Guid::TryParse(authored).has_value())
                return std::string(authored);
            const auto resolved = std::filesystem::weakly_canonical(owner.parent_path() /
                std::filesystem::path(std::string(authored)));
            const auto documentRoot = std::filesystem::weakly_canonical(path.parent_path());
            const auto relative = resolved.lexically_relative(documentRoot);
            return relative.empty() ? std::string(authored) : relative.generic_string();
        };
        std::function<bool(VisualTreeAsset&, const std::filesystem::path&, uint32_t)> expandAsset;
        expandAsset = [&](VisualTreeAsset& current, const std::filesystem::path& owner,
            const uint32_t depth) -> bool
        {
            if (depth > 64u)
            {
                AddDiagnostic(diagnostics, owner.string(), "template depth exceeded");
                return false;
            }
            std::unordered_map<std::string, std::shared_ptr<const VisualTreeAsset>> resolutions;
            const std::function<bool(const VisualElementAsset&)> visit =
                [&](const VisualElementAsset& node) -> bool
                {
                    if (!node.templateSource.empty())
                    {
                        const std::filesystem::path source(node.templateSource);
                        if (source.has_root_path())
                        {
                            AddDiagnostic(diagnostics, node.templateSource, "absolute template paths are not supported");
                            return false;
                        }
                        std::error_code error;
                        const auto templatePath = std::filesystem::weakly_canonical(owner.parent_path() / source, error);
                        if (error || !NLS::Core::FilesystemQuery::IsRegularFile(templatePath).value)
                        {
                            AddDiagnostic(diagnostics, (owner.parent_path() / source).string(), "could not open template");
                            return false;
                        }
                        const auto key = templatePath.generic_string();
                        auto found = cache.find(key);
                        if (found == cache.end())
                        {
                            if (!loading.insert(key).second)
                            {
                                AddDiagnostic(diagnostics, key, "cyclic template reference");
                                return false;
                            }
                            struct LoadingGuard
                            {
                                std::unordered_set<std::string>& paths;
                                std::string key;
                                ~LoadingGuard() { paths.erase(key); }
                            } guard{loading, key};
                            std::ifstream templateInput(templatePath, std::ios::binary);
                            std::ostringstream contents;
                            contents << templateInput.rdbuf();
                            std::vector<NxmlImportDiagnostic> templateDiagnostics;
                            auto imported = NxmlImporter::Import(contents.str(), &templateDiagnostics);
                            if (!imported)
                            {
                                for (const auto& diagnostic : templateDiagnostics)
                                    AddDiagnostic(diagnostics, diagnostic.path, diagnostic.message);
                                return false;
                            }
                            auto nested = std::make_shared<VisualTreeAsset>(std::move(*imported));
                            appendUnique(expandedDependencies, rebase(templatePath, templatePath.filename().generic_string()));
                            appendUnique(expandedTemplates, rebase(templatePath, templatePath.filename().generic_string()));
                            for (const auto& dependency : nested->GetDependencies())
                                appendUnique(expandedDependencies, rebase(templatePath, dependency));
                            for (const auto& style : nested->GetStyleSheets())
                                appendUnique(expandedStyles, rebase(templatePath, style));
                            for (const auto& nestedTemplate : nested->GetTemplates())
                                appendUnique(expandedTemplates, rebase(templatePath, nestedTemplate));
                            if (!expandAsset(*nested, templatePath, depth + 1u))
                                return false;
                            found = cache.emplace(key, std::move(nested)).first;
                        }
                        resolutions.insert_or_assign(node.templateSource, found->second);
                    }
                    for (const auto& child : node.children)
                        if (!visit(*child))
                            return false;
                    return true;
                };
            if (const auto* root = current.GetRoot(); root != nullptr && !visit(*root))
                return false;
            const auto resolver = [&resolutions](const std::string_view source)
                -> std::shared_ptr<const VisualTreeAsset>
            {
                const auto found = resolutions.find(std::string(source));
                return found == resolutions.end() ? nullptr : found->second;
            };
            std::string error;
            if (!current.ExpandTemplates(resolver, &error))
            {
                AddDiagnostic(diagnostics, owner.string(), error.empty() ? "template expansion failed" : error);
                return false;
            }
            return true;
        };
        if (!expandAsset(asset, path, 0u))
            return std::nullopt;
        asset.SetDependencies(std::move(expandedDependencies));
        asset.SetStyleSheets(std::move(expandedStyles));
        asset.SetTemplates(std::move(expandedTemplates));

        auto document = FromAsset(std::move(asset), "", diagnostics);
        if (!document.has_value())
            return document;
        for (const auto& styleSource : document->m_asset->GetStyleSheets())
        {
            std::vector<UIStyleDiagnostic> styleDiagnostics;
            auto sheet = UIStyleSheet::LoadFromFile(path.parent_path() / styleSource, &styleDiagnostics);
            for (const auto& diagnostic : styleDiagnostics)
                AddDiagnostic(diagnostics, diagnostic.path.empty() ? styleSource : diagnostic.path, diagnostic.message);
            if (!sheet)
                return std::nullopt;
            document->m_styleSheets.push_back(std::make_shared<UIStyleSheet>(std::move(*sheet)));
        }
        return document;
    }

    std::optional<UIDocument> UIDocument::LoadFromArtifactFile(
        const std::filesystem::path& path,
        std::vector<UIDocumentDiagnostic>* diagnostics)
    {
        const auto payload = NLS::Core::ReadSerializedFilePayloadTextFromFile(
            path,
            NLS::Core::ArtifactType::VisualTreeAsset,
            CurrentSchemaVersion);
        if (!payload.has_value())
        {
            AddDiagnostic(diagnostics, path.string(), "could not read .ui artifact container");
            return std::nullopt;
        }
        return LoadFromArtifactPayload(
            {reinterpret_cast<const uint8_t*>(payload->payload.data()), payload->payload.size()}, diagnostics);
    }

    std::optional<UIDocument> UIDocument::LoadFromArtifactPayload(
        const std::span<const uint8_t> payload,
        std::vector<UIDocumentDiagnostic>* diagnostics)
    {
        const auto encoded = payload.empty()
            ? std::string_view {}
            : std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size());
        if (auto asset = VisualTreeAssetCodec::Decode(encoded))
            return FromAsset(std::move(*asset));
        AddDiagnostic(diagnostics, "$", "typed visual tree artifact payload is invalid");
        return std::nullopt;
    }

    std::unique_ptr<UIDocumentInstance> UIDocument::Instantiate() const
    {
        std::vector<UIDocumentInstance::ResourceSlot> resourceSlots;
        std::unique_ptr<UIElement> root;
        if (m_asset != nullptr)
        {
            root = m_asset->Instantiate();
            const std::function<void(const VisualElementAsset&)> collectResources =
                [&collectResources, &resourceSlots](const VisualElementAsset& node)
                {
                    UIDocumentInstance::ResourceSlot slot;
                    slot.nodeGuid = node.nodeGuid;
                    slot.hasTexture = !node.texture.IsNull();
                    slot.hasFont = !node.font.IsNull();
                    slot.texture = node.texture;
                    slot.font = node.font;
                    slot.textureId = node.textureId;
                    slot.textureGeneration = node.textureGeneration;
                    slot.fontId = node.fontAssetId;
                    if (slot.hasTexture || slot.hasFont)
                        resourceSlots.push_back(std::move(slot));
                    for (const auto& child : node.children)
                        collectResources(*child);
                };
            if (const auto* assetRoot = m_asset->GetRoot())
                collectResources(*assetRoot);
        }
        if (!root)
            return nullptr;

        auto instance = std::make_unique<UIDocumentInstance>(*this, std::move(root));
        instance->m_resourceSlots = std::move(resourceSlots);
        instance->RefreshResources();
        return instance;
    }

    UIDocumentInstance::UIDocumentInstance(
        const UIDocument& document,
        std::unique_ptr<UIElement> root)
        : m_documentId(document.GetDocumentId())
        , m_cascade(UIStyleSheet::Combine(document.GetStyleSheets()))
    {
        if (root && m_cascade)
        {
            m_cascade->Apply(*root);
            root->ClearStyleDirtyFlags();
        }
        m_tree.SetRoot(std::move(root));
        if (m_tree.GetRoot() != nullptr)
            ConfigureAutomaticSubtreePaintCache(*m_tree.GetRoot(), true);
        m_requiresRenderTarget = document.GetAsset() != nullptr && document.GetAsset()->GetRoot() != nullptr &&
            ContainsRenderTargetRequirement(*document.GetAsset()->GetRoot());
    }

    std::unique_ptr<UIElement> UIDocumentInstance::TakeRoot()
    {
        return m_tree.TakeRoot();
    }

    UIElement* UIDocumentInstance::GetElement(const NLS::Guid& nodeGuid)
    {
        return m_tree.GetRoot() ? m_tree.GetRoot()->FindByGuid(nodeGuid) : nullptr;
    }

    const UIElement* UIDocumentInstance::GetElement(const NLS::Guid& nodeGuid) const
    {
        return m_tree.GetRoot() ? m_tree.GetRoot()->FindByGuid(nodeGuid) : nullptr;
    }

    UIElement* UIDocumentInstance::GetElementByName(const std::string& name)
    {
        return m_tree.GetRoot() ? m_tree.GetRoot()->FindByName(name) : nullptr;
    }

    const UIElement* UIDocumentInstance::GetElementByName(const std::string& name) const
    {
        return m_tree.GetRoot() ? m_tree.GetRoot()->FindByName(name) : nullptr;
    }

    void UIDocumentInstance::UpdateLayout(const NLS::Maths::Vector2 viewportSize, const float dpiScale)
    {
        const float normalizedDpiScale = dpiScale > 0.0f ? dpiScale : 1.0f;
        const bool viewportChanged = m_lastViewport != viewportSize ||
            std::abs(m_lastDpiScale - normalizedDpiScale) > 0.0001f;
        m_lastViewport = viewportSize;
        m_lastDpiScale = normalizedDpiScale;
        if (m_tree.IsEmpty() || m_tree.GetRoot() == nullptr)
            return;

        auto& root = *m_tree.GetRoot();
        if (root.IsStyleDirty() || root.HasActiveStyleTransition())
        {
            // An inline rule may have been removed since the last layout, even on a document with no sheets.
            static const auto inlineOnly = UIStyleSheet::FromRules({});
            const auto& cascade = m_cascade ? *m_cascade : inlineOnly;
            cascade.Apply(root);
            root.ClearStyleDirtyFlags();
        }

        // Measure/arrange is intentionally main-thread-only. A clean tree
        // with an unchanged viewport can be consumed as-is by the renderer.
        if (!viewportChanged && !m_tree.GetRoot()->IsLayoutDirty())
            return;

        // Layout is Yoga's, the same engine the panels drive: a document and a panel that laid out by
        // different arithmetic would place the same elements in different boxes, which is exactly the split
        // this framework exists to remove.
        m_layoutEngine.GetDirtyTracker().MarkAll();
        m_layoutEngine.Attach(*m_tree.GetRoot());
        m_layoutEngine.Calculate(viewportSize.x, viewportSize.y, normalizedDpiScale);
        m_tree.GetRoot()->ApplyComputedLayout();
    }

    std::shared_ptr<NLS::UI::UIDrawSnapshot> UIDocumentInstance::BuildDrawSnapshot(
        const uint64_t frameId,
        const uint32_t viewportWidth,
        const uint32_t viewportHeight,
        const float dpiScale) const
    {
        const float normalizedDpiScale = dpiScale > 0.0f ? dpiScale : 1.0f;
        const NLS::Maths::Vector2 viewport {
            static_cast<float>(viewportWidth),
            static_cast<float>(viewportHeight) };
        const bool cacheMatches = m_cachedSnapshot != nullptr &&
            m_cachedViewport == viewport &&
            std::abs(m_cachedDpiScale - normalizedDpiScale) <= 0.0001f &&
            !m_tree.IsEmpty() &&
            !m_tree.GetRoot()->IsLayoutDirty() &&
            !m_tree.GetRoot()->IsPaintDirty() &&
            m_cachedFontAtlasTextureId == NLS::UI::GetUiFontAtlasTextureId() &&
            m_cachedFontAtlasTextureGeneration ==
                NLS::UI::GetUiFontAtlasTextureGeneration() &&
            m_cachedFontAtlasContentGeneration ==
                NLS::UI::GetSharedUIFontAtlas().GetContentGeneration();

        if (cacheMatches)
        {
            auto snapshot = std::make_shared<NLS::UI::UIDrawSnapshot>(*m_cachedSnapshot);
            snapshot->frameId = frameId;
            snapshot->viewportWidth = viewportWidth;
            snapshot->viewportHeight = viewportHeight;
            snapshot->dpiScale = normalizedDpiScale;
            return snapshot;
        }

        auto snapshot = std::make_shared<NLS::UI::UIDrawSnapshot>();
        snapshot->frameId = frameId;
        snapshot->viewportWidth = viewportWidth;
        snapshot->viewportHeight = viewportHeight;
        snapshot->dpiScale = normalizedDpiScale;
        if (!m_tree.IsEmpty())
        {
            m_tree.GetRoot()->BuildDrawSnapshot(*snapshot);
            m_tree.GetRoot()->ClearDirtyFlags();
        }
        // Text runs stay in the snapshot for tooling, but the renderer consumes
        // vertices, so real glyph quads are appended here.
        NLS::UI::AppendTextQuadGeometry(*snapshot, frameId);
        // An open dropdown list carries an overlay-band sort key and has to paint past the
        // rows below its field; shaping first keeps its labels in that same move.
        snapshot->FinalizePaintOrder();
        m_cachedSnapshot = snapshot;
        m_cachedViewport = viewport;
        m_cachedDpiScale = normalizedDpiScale;
        m_cachedFontAtlasTextureId = NLS::UI::GetUiFontAtlasTextureId();
        m_cachedFontAtlasTextureGeneration =
            NLS::UI::GetUiFontAtlasTextureGeneration();
        m_cachedFontAtlasContentGeneration =
            NLS::UI::GetSharedUIFontAtlas().GetContentGeneration();
        return snapshot;
    }

    void UIDocumentInstance::Tick(const float deltaSeconds)
    {
        (void)deltaSeconds;
        RefreshResources();
    }

    void UIDocumentInstance::RefreshResources()
    {
        if (m_resourceSlots.empty())
            return;

        const auto resolver = EnsureUIDocumentResourceResolver();
        if (!resolver)
            return;

        resolver->Pump();
        for (auto& slot : m_resourceSlots)
        {
            auto* element = GetElement(slot.nodeGuid);
            if (element == nullptr)
                continue;

            if (auto* image = dynamic_cast<Image*>(element); slot.hasTexture && image)
            {
                const auto resolved = resolver->ResolveTexture(slot.texture);
                if (resolved.has_value() && resolved->IsValid() &&
                    (resolved->id != slot.textureId ||
                     resolved->generation != slot.textureGeneration))
                {
                    slot.textureId = resolved->id;
                    slot.textureGeneration = resolved->generation;
                    auto options = image->GetOptions();
                    options.textureId = resolved->id;
                    options.textureGeneration = resolved->generation;
                    options.textureWidth = resolved->width;
                    options.textureHeight = resolved->height;
                    (void)image->Synchronize(options);
                }
            }

            if (slot.hasFont)
            {
                const auto fontId = resolver->ResolveFont(slot.font);
                if (fontId.has_value() && *fontId != 0u && *fontId != slot.fontId)
                {
                    slot.fontId = *fontId;
                    element->SetFont(slot.fontId, element->GetFontPixelSize());
                }
            }
        }
    }

    bool UIDocumentInstance::Reload(
        const UIDocument& document,
        std::vector<UIDocumentDiagnostic>* diagnostics)
    {
        std::vector<ResourceSlot> nextResourceSlots;
        std::unique_ptr<UIElement> nextRoot;
        if (document.GetAsset() != nullptr)
        {
            nextRoot = document.GetAsset()->Instantiate();
            const std::function<void(const VisualElementAsset&)> collectResources =
                [&collectResources, &nextResourceSlots](const VisualElementAsset& node)
                {
                    ResourceSlot slot;
                    slot.nodeGuid = node.nodeGuid;
                    slot.hasTexture = !node.texture.IsNull();
                    slot.hasFont = !node.font.IsNull();
                    slot.texture = node.texture;
                    slot.font = node.font;
                    slot.textureId = node.textureId;
                    slot.textureGeneration = node.textureGeneration;
                    slot.fontId = node.fontAssetId;
                    if (slot.hasTexture || slot.hasFont)
                        nextResourceSlots.push_back(std::move(slot));
                    for (const auto& child : node.children)
                        collectResources(*child);
                };
            if (const auto* assetRoot = document.GetAsset()->GetRoot())
                collectResources(*assetRoot);
        }
        if (!nextRoot)
            return false;
        m_cascade = UIStyleSheet::Combine(document.GetStyleSheets());
        if (!m_tree.IsEmpty())
        {
            std::function<void(const UIElement&, UIElement&)> copyStates =
                [&copyStates](const UIElement& oldElement, UIElement& newElement)
                {
                    CopyCompatibleState(oldElement, newElement);
                    for (auto& child : newElement.GetChildren())
                    {
                        if (const auto* oldChild = oldElement.FindByGuid(child->GetNodeGuid()))
                            copyStates(*oldChild, *child);
                    }
                };
            copyStates(*m_tree.GetRoot(), *nextRoot);
        }
        if (m_cascade)
        {
            m_cascade->Apply(*nextRoot);
            nextRoot->ClearStyleDirtyFlags();
        }
        m_documentId = document.GetDocumentId();
        m_tree.SetRoot(std::move(nextRoot));
        if (m_tree.GetRoot() != nullptr)
            ConfigureAutomaticSubtreePaintCache(*m_tree.GetRoot(), true);
        m_resourceSlots = std::move(nextResourceSlots);
        m_requiresRenderTarget = document.GetAsset() != nullptr && document.GetAsset()->GetRoot() != nullptr &&
            ContainsRenderTargetRequirement(*document.GetAsset()->GetRoot());
        m_cachedSnapshot.reset();
        ++m_generation;
        if (m_lastViewport.x > 0.0f && m_lastViewport.y > 0.0f)
            UpdateLayout(m_lastViewport, m_lastDpiScale);
        RefreshResources();
        (void)diagnostics;
        return true;
    }


    bool UIDocumentInstance::ContainsRenderTargetRequirement(const VisualElementAsset& definition)
    {
        if (definition.requiresRenderTarget)
            return true;
        for (const auto& child : definition.children)
            if (ContainsRenderTargetRequirement(*child))
                return true;
        return false;
    }

    void UIDocumentInstance::CopyCompatibleState(const UIElement& oldElement, UIElement& newElement)
    {
        if (oldElement.GetElementType() != newElement.GetElementType())
            return;
        if (!oldElement.GetText().empty())
            newElement.SetText(oldElement.GetText());
        // Keep user-owned control state when a document is rebuilt.  These
        // values are intentionally keyed by NodeGuid by the caller, so a
        // source edit can replace unrelated nodes without losing input or
        // scroll position in compatible controls.
        newElement.SetValue(oldElement.GetValue());
        newElement.SetChecked(oldElement.IsChecked());
        newElement.SetSelected(oldElement.IsSelected());
        newElement.SetScrollOffset(oldElement.GetScrollOffset());

        // The text edit session transfers through the control that owns it, not through the element's own cursor
        // fields. Before, both a TextField and a bare element carried a caret, and this copied the element's copy --
        // which the field never read, so a reload kept a selection that the field had already forgotten.
        if (const auto* oldField = dynamic_cast<const TextField*>(&oldElement))
        {
            if (auto* newField = dynamic_cast<TextField*>(&newElement))
            {
                (void)newField->SetSelection(
                    oldField->GetSelectionAnchorByte(),
                    oldField->GetCaretByte());
            }
        }
    }
}
