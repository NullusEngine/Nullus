#include "UI/Rendering/UIDrawSnapshot.h"
#include "Components/UICanvasComponent.h"

#include "Assets/AssetLoadService.h"
#include "Serialize/PathNamePersistentManager.h"
#include "Assets/RuntimeAssetDatabase.h"
#include "Core/ResourceManagement/ShaderManager.h"
#include "Core/ServiceLocator.h"
#include "UI/Documents/UIDocumentSourceResolver.h"
#include "UI/Styling/UIStyleSheet.h"

#include <cmath>
#include <algorithm>
#include <memory>
#include <utility>

namespace NLS::Engine
{
    namespace
    {
        struct LoadedRuntimeUIDocument
        {
            Core::ResourceHandle<UI::UIDocument> source;
            UI::UIDocument styled;
        };

        // A UI element is identified by its document node GUID, not by an
        // engine InstanceID. The 64-bit handle packs the low word of that
        // GUID's hash with the document generation so a stale handle from a
        // previous document load is rejected.
        uint32_t ElementNodeKey(const NLS::UI::UIElement& element)
        {
            return static_cast<uint32_t>(std::hash<NLS::Guid>{}(element.GetNodeGuid()));
        }
    }

    void UICanvasComponent::SetRenderModeValue(const uint32_t value)
    {
        if (value <= static_cast<uint32_t>(RenderMode::World))
            SetRenderMode(static_cast<RenderMode>(value));
    }

    uint32_t UICanvasComponent::GetRenderModeValue() const
    {
        return static_cast<uint32_t>(renderModeValue);
    }

    void UICanvasComponent::SetWorldRenderPathValue(const uint32_t value)
    {
        if (value <= static_cast<uint32_t>(WorldRenderPath::RenderTarget))
            SetWorldRenderPath(static_cast<WorldRenderPath>(value));
    }

    uint32_t UICanvasComponent::GetWorldRenderPathValue() const
    {
        return static_cast<uint32_t>(worldRenderPathValue);
    }

    uint32_t UICanvasComponent::GetDocumentGeneration() const
    {
        return m_instance ? m_instance->GetGeneration() : 0u;
    }

    uint64_t UICanvasComponent::GetElementHandle(const std::string& name) const
    {
        const auto* element = m_instance ? m_instance->GetElementByName(name) : nullptr;
        if (!element || !m_instance)
            return 0u;

        const auto nodeKey = ElementNodeKey(*element);
        if (nodeKey == 0u)
            return 0u;
        return (static_cast<uint64_t>(m_instance->GetGeneration()) << 32u) | nodeKey;
    }

    NLS::UI::UIElement* UICanvasComponent::ResolveElementHandle(const uint64_t handle) const
    {
        if (!m_instance || handle == 0u)
            return nullptr;

        const auto nodeKey = static_cast<uint32_t>(handle & 0xffffffffu);
        const auto generation = static_cast<uint32_t>(handle >> 32u);
        if (nodeKey == 0u || generation == 0u || generation != m_instance->GetGeneration())
            return nullptr;

        // Walk the tree matching the GUID hash. The document generation already
        // proved this handle belongs to the current load, so only the node key
        // has to be matched here.
        return FindElementByNodeKey(m_instance->GetRoot(), nodeKey);
    }

    NLS::UI::UIElement* UICanvasComponent::FindElementByNodeKey(NLS::UI::UIElement* element, const uint32_t nodeKey)
    {
        if (element == nullptr)
            return nullptr;

        if (ElementNodeKey(*element) == nodeKey)
            return element;

        for (const auto& child : element->GetChildren())
        {
            if (auto* found = FindElementByNodeKey(child.get(), nodeKey))
                return found;
        }

        return nullptr;
    }

    bool UICanvasComponent::SetElementText(const uint64_t handle, const std::string& text)
    {
        if (auto* element = ResolveElementHandle(handle))
        {
            element->SetText(text);
            return true;
        }
        return false;
    }

    std::string UICanvasComponent::GetElementText(const uint64_t handle) const
    {
        if (const auto* element = ResolveElementHandle(handle))
            return element->GetText();
        return {};
    }

    bool UICanvasComponent::SetElementValue(const uint64_t handle, const float value)
    {
        if (auto* element = ResolveElementHandle(handle))
        {
            return element->SetValue(value);
        }
        return false;
    }

    float UICanvasComponent::GetElementValue(const uint64_t handle) const
    {
        if (const auto* element = ResolveElementHandle(handle))
            return element->GetValue();
        return 0.0f;
    }

    bool UICanvasComponent::SetElementChecked(const uint64_t handle, const bool checked)
    {
        if (auto* element = ResolveElementHandle(handle))
        {
            return element->SetChecked(checked);
        }
        return false;
    }

    bool UICanvasComponent::GetElementChecked(const uint64_t handle) const
    {
        if (const auto* element = ResolveElementHandle(handle))
            return element->IsChecked();
        return false;
    }

    bool UICanvasComponent::FocusElement(const uint64_t handle)
    {
        if (auto* element = ResolveElementHandle(handle))
        {
            m_inputRouter.Focus(element);
            return true;
        }
        return false;
    }

    NLS::UI::UISignalSubscriptionHandle UICanvasComponent::ConnectSignal(
        std::string name,
        NLS::UI::UISignalBus::Handler handler)
    {
        return m_instance ? m_instance->Signals().Connect(std::move(name), std::move(handler)) :
            NLS::UI::UISignalSubscriptionHandle {};
    }

    bool UICanvasComponent::DisconnectSignal(
        const NLS::UI::UISignalSubscriptionHandle handle)
    {
        return m_instance && m_instance->Signals().Disconnect(handle);
    }

    uint32_t UICanvasComponent::EmitSignal(
        const std::string& name,
        const std::vector<NLS::UI::UIValue>& arguments)
    {
        return m_instance ? m_instance->Signals().Emit(name, arguments) : 0u;
    }

    float UICanvasComponent::ComputeEffectiveScale(
        const NLS::Maths::Vector2 viewportSize,
        const float dpiScale) const
    {
        const float baseScale = dpiScale > 0.0f ? dpiScale : 1.0f;
        if (dpiScaleMode != DpiScaleMode::ScaleWithScreenSize ||
            referenceResolution.x <= 0.0f || referenceResolution.y <= 0.0f ||
            viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
        {
            return baseScale;
        }

        const float widthScale = std::max(0.0001f, viewportSize.x / referenceResolution.x);
        const float heightScale = std::max(0.0001f, viewportSize.y / referenceResolution.y);
        const float match = std::clamp(dpiMatch, 0.0f, 1.0f);
        return baseScale * std::exp(
            std::log(widthScale) * (1.0f - match) + std::log(heightScale) * match);
    }

    void UICanvasComponent::OnCreate()
    {
        if (!m_document && !document.IsNull())
            (void)LoadDocumentReference(document, nullptr);
        m_inputRouter.SetRoot(m_instance ? m_instance->GetRoot() : nullptr);
    }

    void UICanvasComponent::OnDestroy()
    {
        m_inputRouter.Clear();
        m_instance.reset();
        m_document.reset();
    }

    bool UICanvasComponent::LoadDocument(
        const std::string& path,
        std::vector<NLS::UI::UIDocumentDiagnostic>* diagnostics)
    {
        return LoadDocumentFile(path, true, diagnostics);
    }

    bool UICanvasComponent::LoadDocumentResolvedPath(
        const std::string& path,
        std::vector<NLS::UI::UIDocumentDiagnostic>* diagnostics)
    {
        auto loadedDocument = NLS::UI::UIDocument::LoadFromFile(path, diagnostics);
        if (!loadedDocument)
            return false;
        SetDocument(std::make_shared<NLS::UI::UIDocument>(std::move(*loadedDocument)));
        return true;
    }

    bool UICanvasComponent::LoadDocumentResolvedPathAsReference(
        const std::string& resolvedPath,
        NLS::UI::UIDocumentReference reference,
        std::vector<NLS::UI::UIDocumentDiagnostic>* diagnostics)
    {
        if (reference.IsNull())
            return false;

        // LoadDocumentFile updates the live document only after parsing has
        // succeeded. Commit the serialized reference afterwards so a failed
        // picker assignment leaves both the old document and old path intact.
        if (!LoadDocumentResolvedPath(resolvedPath, diagnostics))
            return false;

        document = std::move(reference);
        return true;
    }

    bool UICanvasComponent::LoadDocumentResolvedPathAsReference(
        const std::string& resolvedPath,
        const std::string& logicalPath,
        std::vector<NLS::UI::UIDocumentDiagnostic>* diagnostics)
    {
        return LoadDocumentResolvedPathAsReference(
            resolvedPath,
            NLS::UI::UIDocumentReference({}, logicalPath),
            diagnostics);
    }

    bool UICanvasComponent::LoadDocumentReference(
        const NLS::UI::UIDocumentReference& reference,
        std::vector<NLS::UI::UIDocumentDiagnostic>* diagnostics,
        NLS::UI::UIDocumentReference* resolvedReference)
    {
        if (resolvedReference != nullptr)
            *resolvedReference = reference;

        if (NLS::Core::ServiceLocator::Contains<RuntimeAssetDatabase>())
        {
            AssetLoadError error;
            const auto* player = PathNamePersistentManager::Active();
            auto* assets = Core::ServiceLocator::Contains<AssetLoadService>() ? &Core::ServiceLocator::Get<AssetLoadService>() : nullptr;
            if (!player && !assets)
            {
                if (diagnostics) diagnostics->push_back({reference.GetResourcePath(), "UI asset loading session is unavailable", true});
                return false;
            }

            const auto current = [&]
            { return player ? player->CurrentManifestSnapshot() : assets->CurrentManifestSnapshot(); };
            const auto manifest = current();
            if (!manifest)
            {
                if (diagnostics) diagnostics->push_back({reference.GetResourcePath(), "Runtime asset manifest is unavailable", true});
                return false;
            }

            const auto* entry = !player && reference.GetAssetId().IsValid() ? manifest->ResolvePrimary(reference.GetAssetId()) : manifest->ResolveSourcePath(reference.GetResourcePath(), Core::ArtifactType::VisualTreeAsset);
            if (entry == nullptr || entry->artifactType != Core::ArtifactType::VisualTreeAsset)
            {
                if (diagnostics) diagnostics->push_back({reference.GetResourcePath(),
                    "Published UI document does not resolve uniquely in the runtime manifest", true});
                return false;
            }

            auto handle = player ? player->Load<UI::UIDocument>(entry->Reference(), {}, error) :
                                   assets->Load<UI::UIDocument>(entry->Reference(), {}, error);
            if (!handle)
            {
                if (diagnostics) diagnostics->push_back({reference.GetResourcePath(), error.message, true});
                return false;
            }
            auto* loaded = handle.Get();
            if (current() != manifest)
            {
                if (diagnostics) diagnostics->push_back({reference.GetResourcePath(),
                    "Runtime asset manifest changed while the UI document was loading", true});
                return false;
            }
            if (loaded == nullptr || loaded->GetAsset() == nullptr)
            {
                if (diagnostics) diagnostics->push_back({reference.GetResourcePath(),
                    "Published UI document has no visual tree", true});
                return false;
            }

            std::vector<std::shared_ptr<const UI::UIStyleSheet>> styleSheets;
            std::vector<std::string> resolvedStyleReferences;
            for (const auto& styleSource : loaded->GetAsset()->GetStyleSheets())
            {
                if (std::find(resolvedStyleReferences.begin(), resolvedStyleReferences.end(), styleSource) !=
                    resolvedStyleReferences.end())
                    continue;
                resolvedStyleReferences.push_back(styleSource);

                const auto styleGuid = NLS::Guid::TryParse(styleSource);
                const auto* styleEntry = styleGuid
                    ? manifest->ResolvePrimary(Core::AssetId(*styleGuid))
                    : manifest->ResolveSourcePath(styleSource, Core::ArtifactType::UIStyleSheet);
                if (styleEntry == nullptr || styleEntry->artifactType != Core::ArtifactType::UIStyleSheet)
                {
                    if (diagnostics) diagnostics->push_back({styleSource,
                        "UI style sheet does not resolve to a published NSS asset", true});
                    return false;
                }

                const auto owner = "ui-document-style:" + entry->artifactPath + ":" + styleEntry->artifactPath;
                auto styleHandle = player ? player->Load<UI::UIStyleSheet>(styleEntry->Reference(), owner, error) :
                                            assets->Load<UI::UIStyleSheet>(styleEntry->Reference(), owner, error);
                if (!styleHandle)
                {
                    if (diagnostics) diagnostics->push_back({styleSource, error.message, true});
                    return false;
                }
                auto styleOwner = std::make_shared<Core::ResourceHandle<UI::UIStyleSheet>>(std::move(styleHandle));
                const auto* style = styleOwner->Get();
                if (style == nullptr)
                {
                    if (diagnostics) diagnostics->push_back({styleSource,
                        "Loaded UI style sheet has no runtime resource", true});
                    return false;
                }
                styleSheets.emplace_back(std::move(styleOwner), style);
                if (current() != manifest)
                {
                    if (diagnostics) diagnostics->push_back({reference.GetResourcePath(),
                        "Runtime asset manifest changed while UI style sheets were loading", true});
                    return false;
                }
            }

            auto documentOwner = std::make_shared<LoadedRuntimeUIDocument>();
            documentOwner->source = std::move(handle);
            documentOwner->styled = documentOwner->source->CloneWithStyleSheets(std::move(styleSheets));
            auto* styledDocument = &documentOwner->styled;
            SetDocument(std::shared_ptr<const UI::UIDocument>(std::move(documentOwner), styledDocument));
            if (resolvedReference != nullptr)
            {
                const auto resolvedPath = reference.GetResourcePath().empty()
                    ? entry->sourcePath : reference.GetResourcePath();
                *resolvedReference = NLS::UI::UIDocumentReference(entry->assetId, resolvedPath);
            }
            return true;
        }

        const auto sourcePath = NLS::UI::ResolveUIDocumentSourcePath(reference);
        if (sourcePath.empty())
        {
            if (diagnostics != nullptr)
            {
                NLS::UI::UIDocumentDiagnostic diagnostic;
                diagnostic.path = reference.GetResourcePath();
                diagnostic.message =
                    "UI document source could not be resolved; the reference is kept for a later reload";
                diagnostics->push_back(std::move(diagnostic));
            }
            return false;
        }

        auto loadedDocument = NLS::UI::UIDocument::LoadFromFile(sourcePath, diagnostics);
        if (!loadedDocument.has_value())
            return false;
        SetDocument(std::make_shared<NLS::UI::UIDocument>(std::move(*loadedDocument)));
        return true;
    }

    bool UICanvasComponent::LoadDocumentFile(
        const std::string& path,
        const bool updateSerializedPath,
        std::vector<NLS::UI::UIDocumentDiagnostic>* diagnostics)
    {
        NLS::UI::UIDocumentReference resolvedReference;
        if (!LoadDocumentReference(NLS::UI::UIDocumentReference({}, path), diagnostics, &resolvedReference))
            return false;
        if (updateSerializedPath)
            document = std::move(resolvedReference);
        return true;
    }

    void UICanvasComponent::SetDocumentPath(std::string path)
    {
        SetDocumentReference(NLS::UI::UIDocumentReference({}, std::move(path)));
    }

    void UICanvasComponent::SetDocumentReference(NLS::UI::UIDocumentReference reference)
    {
        if (reference.IsNull())
        {
            document.Reset();
            SetDocument(nullptr);
            return;
        }

        if (reference == document && m_document)
            return;

        // An import or asset database rebuild can temporarily leave the source
        // unavailable. Preserve the stable reference and only clear the live
        // document in that case so a later reload can restore it.
        if (LoadDocumentReference(reference, nullptr))
        {
            document = std::move(reference);
            return;
        }

        document = std::move(reference);
        SetDocument(nullptr);
    }

    bool UICanvasComponent::LoadDocumentArtifact(
        const std::string& path,
        std::vector<NLS::UI::UIDocumentDiagnostic>* diagnostics)
    {
        if (NLS::Core::ServiceLocator::Contains<RuntimeAssetDatabase>())
        {
            if (diagnostics)
            {
                const auto* message = PathNamePersistentManager::Active() ? "Published UI documents must resolve through the active runtime manifest" : "Published UI documents must be loaded through AssetLoadService";
                diagnostics->push_back({path, message, true});
            }
            return false;
        }
        auto loadedDocument = NLS::UI::UIDocument::LoadFromArtifactFile(path, diagnostics);
        if (!loadedDocument.has_value())
            return false;
        document = NLS::UI::UIDocumentReference({}, path);
        SetDocument(std::make_shared<NLS::UI::UIDocument>(std::move(*loadedDocument)));
        return true;
    }

    bool UICanvasComponent::LoadDocumentMarkup(
        const std::string_view markup,
        std::vector<NLS::UI::UIDocumentDiagnostic>* diagnostics)
    {
        auto loadedDocument = NLS::UI::UIDocument::LoadFromSource(markup, diagnostics);
        if (!loadedDocument.has_value())
            return false;
        document.Reset();
        SetDocument(std::make_shared<NLS::UI::UIDocument>(std::move(*loadedDocument)));
        return true;
    }

    void UICanvasComponent::SetDocument(std::shared_ptr<const NLS::UI::UIDocument> document)
    {
        if (m_instance && m_document && document &&
            m_document->GetDocumentId() == document->GetDocumentId())
        {
            std::optional<NLS::Guid> focusedGuid;
            if (const auto* focused = m_inputRouter.GetFocusedElement())
                focusedGuid = focused->GetNodeGuid();
            // Reload replaces the element tree. Clear all pointer/focus
            // references before the old Object instances are destroyed, then
            // restore focus by stable NodeGuid on the new tree.
            auto* oldRoot = m_instance->GetRoot();
            m_inputRouter.Clear();
            if (m_instance->Reload(*document))
            {
                m_document = std::move(document);
                m_inputRouter.SetRoot(m_instance->GetRoot());
                if (focusedGuid)
                {
                    if (auto* restored = m_instance->GetElement(*focusedGuid))
                        m_inputRouter.Focus(restored);
                }
                return;
            }
            // A failed reload leaves the old tree intact. Restore the router
            // root so the caller can continue using the existing document.
            m_inputRouter.SetRoot(oldRoot);
            if (focusedGuid)
            {
                if (auto* restored = m_instance->GetElement(*focusedGuid))
                    m_inputRouter.Focus(restored);
            }
        }
        m_inputRouter.Clear();
        m_document = std::move(document);
        m_instance = m_document ? m_document->Instantiate() : nullptr;
        m_inputRouter.SetRoot(m_instance ? m_instance->GetRoot() : nullptr);
        if (m_instance && m_lastViewport.x > 0.0f && m_lastViewport.y > 0.0f)
            m_instance->UpdateLayout(m_lastViewport, m_lastDpiScale);
    }

    UICanvasComponent::WorldRenderPath UICanvasComponent::GetResolvedWorldRenderPath() const
    {
        if (worldRenderPathValue != WorldRenderPath::Auto)
            return worldRenderPathValue;
        return m_instance && m_instance->RequiresRenderTarget()
            ? WorldRenderPath::RenderTarget
            : WorldRenderPath::Direct;
    }

    void UICanvasComponent::Tick(
        const float deltaSeconds,
        const NLS::Maths::Vector2 viewportSize,
        const float dpiScale,
        const uint64_t frameId)
    {
        if (!m_instance || !IsRenderable())
            return;
        m_lastViewport = viewportSize;
        m_lastDpiScale = dpiScale > 0.0f ? dpiScale : 1.0f;
        m_lastFrameId = frameId;
        if (updatePolicy != UpdatePolicy::Manual)
            m_instance->UpdateLayout(viewportSize, m_lastDpiScale);
        if (updatePolicy == UpdatePolicy::EveryFrame)
            m_instance->Tick(deltaSeconds);
        else
            m_instance->RefreshResources();
    }

    std::shared_ptr<NLS::UI::UIDrawSnapshot> UICanvasComponent::BuildDrawSnapshot(
        const uint64_t frameId,
        const uint32_t viewportWidth,
        const uint32_t viewportHeight,
        const float dpiScale) const
    {
        if (!m_instance || !IsRenderable())
            return nullptr;
        return m_instance->BuildDrawSnapshot(frameId, viewportWidth, viewportHeight, dpiScale);
    }
}
