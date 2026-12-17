#include "UI/UIDocumentDesignerModel.h"
#include "Core/Filesystem/FileSystem.h"
#include "UI/Documents/NxmlWriter.h"
#include "UI/Documents/NxmlTypeRegistry.h"
#include "UI/Documents/VisualTreeAssetCodec.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <unordered_set>
#include <utility>

#include <Guid.h>
#include <Reflection/Variant.h>
#include <ServiceLocator.h>

namespace NLS::Editor
{
    namespace
    {
        using State = Detail::UIDocumentDesignerState;
        using Node = UIDocumentDesignerModel::Node;
        using Value = UIDocumentDesignerModel::PropertyValue;
        using UI::VisualTreeAsset;
        using UI::VisualTreeAssetCodec;
        using EditState = Detail::UIDocumentDesignerEditState;
        using UndoService = NLS::Editor::EditorUndoService;
        using UndoScopeId = NLS::Editor::UndoScopeId;

        UndoService* TryGetUndoService()
        {
            if (!NLS::Core::ServiceLocator::Contains<UndoService>())
                return nullptr;
            return &NLS::Core::ServiceLocator::Get<UndoService>();
        }

        std::string CanonicalPathKey(const std::filesystem::path& path)
        {
            std::error_code error;
            auto canonical = std::filesystem::weakly_canonical(path, error);
            if (error)
            {
                error.clear();
                canonical = std::filesystem::absolute(path, error);
            }
            if (error)
                canonical = path;
            return canonical.lexically_normal().generic_string();
        }

        UndoScopeId MakeScope(const State& state)
        {
            return {
                NLS::Editor::UndoScopeKind::UIDocument,
                state.canonicalPath,
                state.generation
            };
        }

        bool ContainsNode(const Node& node, const Guid& nodeGuid)
        {
            return node.nodeGuid == nodeGuid || std::any_of(node.children.begin(), node.children.end(),
                [&nodeGuid](const auto& child) { return ContainsNode(*child, nodeGuid); });
        }

        void RevalidateState(State& state)
        {
            state.diagnostics.clear();
            if (!state.document.GetRoot())
                state.diagnostics.push_back({"$.root", "UI document requires a root element", true});
        }

        // Keeps the primary selection (first entry) and the selection list in
        // sync, dropping entries whose node disappeared from the document.
        void FilterSelection(State& state, std::vector<std::string> requested)
        {
            const auto* root = state.document.GetRoot();
            const std::string rootGuid = root ? root->nodeGuid.ToString() : std::string {};

            std::vector<std::string> filtered;
            filtered.reserve(requested.size());
            for (auto& guid : requested)
            {
                if (guid.empty() || std::find(filtered.begin(), filtered.end(), guid) != filtered.end())
                    continue;
                if (const auto key = Guid::TryParse(guid); root && key && ContainsNode(*root, *key))
                    filtered.push_back(std::move(guid));
            }
            if (filtered.empty() && !rootGuid.empty())
                filtered.push_back(rootGuid);
            state.selectedNodeGuids = std::move(filtered);
            state.selectedNodeGuid = state.selectedNodeGuids.empty()
                ? std::string {}
                : state.selectedNodeGuids.front();
        }

        bool RestoreState(State& state, const std::string_view snapshot,
            std::vector<std::string> selection, const bool localDirty)
        {
            auto asset = VisualTreeAssetCodec::Decode(snapshot);
            if (!asset)
                return false;
            state.document = std::move(*asset);
            FilterSelection(state, std::move(selection));
            state.localDirty = localDirty;
            ++state.documentRevision;
            RevalidateState(state);
            return true;
        }

        // Snapshots use the same typed encoding as imported assets, allowing
        // large history entries to use the Editor's existing blob store.
        class UIDocumentSnapshotStorage final
        {
        public:
            UIDocumentSnapshotStorage() = default;
            ~UIDocumentSnapshotStorage()
            {
                ReleaseBlob();
            }

            UIDocumentSnapshotStorage(const UIDocumentSnapshotStorage&) = delete;
            UIDocumentSnapshotStorage& operator=(const UIDocumentSnapshotStorage&) = delete;

            UIDocumentSnapshotStorage(UIDocumentSnapshotStorage&& other) noexcept
                : m_inlineDocument(std::move(other.m_inlineDocument))
                , m_inlineBytes(other.m_inlineBytes)
                , m_store(std::move(other.m_store))
                , m_blob(std::move(other.m_blob))
            {
                other.m_inlineBytes = 0u;
                other.m_blob = {};
            }

            UIDocumentSnapshotStorage& operator=(UIDocumentSnapshotStorage&& other) noexcept
            {
                if (this == &other)
                    return *this;

                ReleaseBlob();
                m_inlineDocument = std::move(other.m_inlineDocument);
                m_inlineBytes = other.m_inlineBytes;
                m_store = std::move(other.m_store);
                m_blob = std::move(other.m_blob);
                other.m_inlineBytes = 0u;
                other.m_blob = {};
                return *this;
            }

            [[nodiscard]] static UIDocumentSnapshotStorage Create(std::string document)
            {
                UIDocumentSnapshotStorage result;
                const auto& serialized = document;
                if (auto* undo = TryGetUndoService())
                {
                    if (auto store = undo->GetSnapshotBlobStore();
                        store && store->ShouldStoreOutOfLine(serialized.size()))
                    {
                        const std::vector<uint8_t> bytes(serialized.begin(), serialized.end());
                        const auto stored = store->Store(bytes);
                        if (stored.Succeeded())
                        {
                            result.m_store = std::move(store);
                            result.m_blob = stored.reference;
                            return result;
                        }
                    }
                }

                result.m_inlineBytes = serialized.size();
                result.m_inlineDocument.emplace(std::move(document));
                return result;
            }

            [[nodiscard]] bool Materialize(std::string& document, std::string& error) const
            {
                if (m_inlineDocument.has_value())
                {
                    document = *m_inlineDocument;
                    return true;
                }
                if (!m_store || !m_blob.IsValid())
                {
                    error = "The UI document snapshot is unavailable.";
                    return false;
                }

                const auto loaded = m_store->Load(m_blob);
                if (!loaded.Succeeded())
                {
                    error = loaded.message.empty()
                        ? "The UI document snapshot could not be loaded."
                        : loaded.message;
                    return false;
                }

                document.assign(loaded.bytes.begin(), loaded.bytes.end());
                return true;
            }

            [[nodiscard]] std::optional<UIDocumentSnapshotStorage> Clone() const
            {
                std::string document;
                std::string error;
                if (!Materialize(document, error))
                    return std::nullopt;
                return Create(std::move(document));
            }

            [[nodiscard]] size_t GetMemoryBytes() const noexcept
            {
                return m_inlineDocument.has_value()
                    ? m_inlineBytes
                    : sizeof(NLS::Editor::UndoBlobReference);
            }

            [[nodiscard]] size_t GetBlobBytes() const noexcept
            {
                return m_blob.IsValid() ? static_cast<size_t>(m_blob.GetByteCount()) : 0u;
            }

        private:
            void ReleaseBlob()
            {
                if (m_store && m_blob.IsValid())
                    static_cast<void>(m_store->Release(m_blob));
                m_blob = {};
                m_store.reset();
            }

            std::optional<std::string> m_inlineDocument;
            size_t m_inlineBytes = 0u;
            std::shared_ptr<NLS::Editor::UndoBlobStore> m_store;
            NLS::Editor::UndoBlobReference m_blob;
        };

        class UIDocumentSnapshotUndoCommand final : public NLS::Editor::IEditorUndoCommand
        {
        public:
            UIDocumentSnapshotUndoCommand(
                std::weak_ptr<State> state,
                NLS::Editor::UndoCommandInfo info,
                std::string beforeDocument,
                std::vector<std::string> beforeSelection,
                const bool beforeLocalDirty,
                std::string afterDocument,
                std::vector<std::string> afterSelection,
                const bool afterLocalDirty)
                : m_state(std::move(state))
                , m_info(std::move(info))
                , m_beforeDocument(UIDocumentSnapshotStorage::Create(std::move(beforeDocument)))
                , m_beforeSelection(std::move(beforeSelection))
                , m_beforeLocalDirty(beforeLocalDirty)
                , m_afterDocument(UIDocumentSnapshotStorage::Create(std::move(afterDocument)))
                , m_afterSelection(std::move(afterSelection))
                , m_afterLocalDirty(afterLocalDirty)
            {
                RefreshEstimatedSizes();
            }

            [[nodiscard]] NLS::Editor::UndoCommandInfo GetInfo() const override
            {
                return m_info;
            }

            [[nodiscard]] NLS::Editor::UndoValidationResult Validate(
                const NLS::Editor::UndoDirection,
                const NLS::Editor::UndoExecutionContext&) const override
            {
                const auto state = m_state.lock();
                if (!state || state->path.empty())
                    return NLS::Editor::UndoValidationResult::Stale("UI document is no longer open");
                if (m_info.scopes.empty() || MakeScope(*state) != m_info.scopes.front())
                    return NLS::Editor::UndoValidationResult::Stale("UI document was reloaded");
                return NLS::Editor::UndoValidationResult::Ready();
            }

            NLS::Editor::UndoStartResult Apply(
                const NLS::Editor::UndoDirection direction,
                const NLS::Editor::UndoExecutionContext&,
                NLS::Editor::UndoCompletion) override
            {
                const auto state = m_state.lock();
                if (!state)
                    return NLS::Editor::UndoStartResult::Failed("UI document is no longer open");

                const bool undo = direction == NLS::Editor::UndoDirection::Undo;
                const auto& storage = undo ? m_beforeDocument : m_afterDocument;
                std::string snapshot;
                std::string error;
                if (!storage.Materialize(snapshot, error))
                    return NLS::Editor::UndoStartResult::Failed(std::move(error));
                if (!RestoreState(*state, snapshot, undo ? m_beforeSelection : m_afterSelection,
                        undo ? m_beforeLocalDirty : m_afterLocalDirty))
                    return NLS::Editor::UndoStartResult::Failed("The UI document snapshot is invalid");
                return NLS::Editor::UndoStartResult::Completed();
            }

            bool TryMergeFrom(const NLS::Editor::IEditorUndoCommand& newer) override
            {
                const auto* documentCommand = dynamic_cast<const UIDocumentSnapshotUndoCommand*>(&newer);
                if (documentCommand == nullptr ||
                    documentCommand->m_info.scopes != m_info.scopes ||
                    documentCommand->m_info.mergeKey != m_info.mergeKey)
                {
                    return false;
                }

                auto replacement = documentCommand->m_afterDocument.Clone();
                if (!replacement.has_value())
                    return false;
                m_afterDocument = std::move(*replacement);
                m_afterSelection = documentCommand->m_afterSelection;
                m_afterLocalDirty = documentCommand->m_afterLocalDirty;
                RefreshEstimatedSizes();
                return true;
            }

        private:
            void RefreshEstimatedSizes()
            {
                m_info.estimatedBytes = sizeof(UIDocumentSnapshotUndoCommand) +
                    m_beforeDocument.GetMemoryBytes() + m_afterDocument.GetMemoryBytes() +
                    m_beforeSelection.size() * sizeof(std::string) +
                    m_afterSelection.size() * sizeof(std::string);
                m_info.estimatedBlobBytes =
                    m_beforeDocument.GetBlobBytes() + m_afterDocument.GetBlobBytes();
            }

            std::weak_ptr<State> m_state;
            NLS::Editor::UndoCommandInfo m_info;
            UIDocumentSnapshotStorage m_beforeDocument;
            std::vector<std::string> m_beforeSelection;
            bool m_beforeLocalDirty = false;
            UIDocumentSnapshotStorage m_afterDocument;
            std::vector<std::string> m_afterSelection;
            bool m_afterLocalDirty = false;
        };

        class UIDocumentContinuousEdit final : public NLS::Editor::IEditorUndoEdit
        {
        public:
            UIDocumentContinuousEdit(
                std::shared_ptr<EditState> state,
                NLS::Editor::UndoCommandInfo info)
                : m_state(std::move(state))
                , m_info(std::move(info))
            {
            }

            [[nodiscard]] NLS::Editor::UndoValidationResult Validate(
                const NLS::Editor::UndoExecutionContext&) const override
            {
                if (!m_state)
                    return NLS::Editor::UndoValidationResult::Stale("UI document edit no longer exists");
                const auto target = m_state->target.lock();
                if (!target || target->path.empty())
                    return NLS::Editor::UndoValidationResult::Stale("UI document is no longer open");
                if (MakeScope(*target) != m_state->scope)
                    return NLS::Editor::UndoValidationResult::Stale("UI document was reloaded");
                return NLS::Editor::UndoValidationResult::Ready();
            }

            NLS::Editor::UndoStartResult Preview(
                const NLS::Editor::UndoExecutionContext&,
                NLS::Editor::UndoCompletion) override
            {
                if (!m_state)
                    return NLS::Editor::UndoStartResult::Failed("UI document edit no longer exists");
                const auto target = m_state->target.lock();
                if (!target || MakeScope(*target) != m_state->scope)
                    return NLS::Editor::UndoStartResult::Failed("UI document was reloaded");

                // A one-shot UI command restores its before snapshot before
                // beginning the service session.  Applying after here makes
                // Preview the sole mutation point; continuous edits reapply
                // their current state here under the same context.
                if (!RestoreState(
                    *target,
                    m_state->afterDocument,
                    m_state->afterSelection,
                    m_state->afterLocalDirty))
                    return NLS::Editor::UndoStartResult::Failed("The UI document snapshot is invalid");
                return NLS::Editor::UndoStartResult::Completed();
            }

            NLS::Editor::UndoStartResult Cancel(
                const NLS::Editor::UndoExecutionContext&,
                NLS::Editor::UndoCompletion) override
            {
                if (!m_state)
                    return NLS::Editor::UndoStartResult::Failed("UI document edit no longer exists");
                const auto target = m_state->target.lock();
                if (!target)
                    return NLS::Editor::UndoStartResult::Failed("UI document is no longer open");
                if (!RestoreState(
                    *target,
                    m_state->beforeDocument,
                    m_state->beforeSelection,
                    m_state->beforeLocalDirty))
                    return NLS::Editor::UndoStartResult::Failed("The UI document snapshot is invalid");
                return NLS::Editor::UndoStartResult::Completed();
            }

            [[nodiscard]] bool HasChanges() const override
            {
                return m_state && m_state->beforeDocument != m_state->afterDocument;
            }

            [[nodiscard]] NLS::Editor::UndoCommandPtr BuildCommand() override
            {
                if (!HasChanges())
                    return {};
                return std::make_unique<UIDocumentSnapshotUndoCommand>(
                    m_state->target,
                    m_info,
                    m_state->beforeDocument,
                    m_state->beforeSelection,
                    m_state->beforeLocalDirty,
                    m_state->afterDocument,
                    m_state->afterSelection,
                    m_state->afterLocalDirty);
            }

        private:
            std::shared_ptr<EditState> m_state;
            NLS::Editor::UndoCommandInfo m_info;
        };

        std::string DefaultNodeName(const std::string_view type)
        {
            if (type == "Panel") return "Panel";
            if (type == "Image") return "Image";
            if (type == "NineSlice") return "Nine Slice";
            if (type == "Text") return "Text";
            if (type == "RichText") return "Rich Text";
            if (type == "Button") return "Button";
            if (type == "Toggle") return "Toggle";
            if (type == "Radio") return "Radio";
            if (type == "Slider") return "Slider";
            if (type == "ProgressBar") return "Progress Bar";
            if (type == "TextField") return "Text Field";
            if (type == "Dropdown") return "Dropdown";
            if (type == "ScrollView") return "Scroll View";
            if (type == "Scrollbar") return "Scrollbar";
            if (type == "ListView") return "List View";
            return "Element";
        }

        enum class PropertyKind : uint8_t
        {
            String, Bool, Vector2, NonNegativeFloat, UnitFloat, UInt64, PositiveUInt,
            Color, LayoutMode, Direction, Align, AssetId
        };

        struct PropertySpec
        {
            std::string_view path;
            std::string_view attribute;
            PropertyKind kind;
            Value (*read)(const Node&);
            void (*write)(Node&, const Value&);
        };

        std::string CanonicalAttribute(std::string_view name)
        {
            std::string key;
            for (const unsigned char c : name)
                if (c != '-' && c != '_')
                    key.push_back(static_cast<char>(std::tolower(c)));
            if (key == "enable") return "styleenabled";
            if (key == "enabled" || key == "visible") return "style" + key;
            if (key == "fontsize") return "fontpixelsize";
            if (key == "fontresourcepath") return "fontpath";
            if (key == "textureresourcepath") return "texturepath";
            return key;
        }

        bool HasAttribute(const Node& node, std::string_view name)
        {
            const auto key = CanonicalAttribute(name);
            return std::any_of(node.authoredAttributes.begin(), node.authoredAttributes.end(),
                [&key](const auto& stored) { return CanonicalAttribute(stored) == key; });
        }

        void MarkAttribute(Node& node, std::string_view name)
        {
            if (!HasAttribute(node, name))
                node.authoredAttributes.emplace_back(name);
        }

        std::string FloatAttributeText(float value)
        {
            char buffer[64];
            const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
            return std::string(buffer, result.ptr);
        }

        UI::NxmlAttributeValue ToOverrideValue(const Value& value)
        {
            return std::visit([](const auto& field) -> UI::NxmlAttributeValue
            {
                using T = std::decay_t<decltype(field)>;
                if constexpr (std::is_same_v<T, Maths::Vector2>)
                    return FloatAttributeText(field.x) + "," + FloatAttributeText(field.y);
                else if constexpr (std::is_same_v<T, Maths::Color>)
                    return FloatAttributeText(field.r) + "," + FloatAttributeText(field.g) + "," +
                        FloatAttributeText(field.b) + "," + FloatAttributeText(field.a);
                else if constexpr (std::is_same_v<T, float>)
                    return static_cast<double>(field);
                else if constexpr (std::is_same_v<T, uint32_t>)
                    return static_cast<uint64_t>(field);
                else
                    return field;
            }, value);
        }

        constexpr std::array kModes{
            std::pair{"Absolute", UI::UILayoutMode::Absolute}, std::pair{"Stack", UI::UILayoutMode::Stack},
            std::pair{"Flex", UI::UILayoutMode::Flex}, std::pair{"Grid", UI::UILayoutMode::Grid},
            std::pair{"Overlay", UI::UILayoutMode::Overlay}, std::pair{"Scroll", UI::UILayoutMode::Scroll}};
        constexpr std::array kDirections{
            std::pair{"Vertical", UI::UIStackDirection::Vertical}, std::pair{"Horizontal", UI::UIStackDirection::Horizontal}};
        constexpr std::array kAlignments{
            std::pair{"Start", UI::UIAlign::Start}, std::pair{"Center", UI::UIAlign::Center},
            std::pair{"End", UI::UIAlign::End}, std::pair{"Stretch", UI::UIAlign::Stretch}};

        template<class Enum, size_t N>
        auto FindKeyword(const std::array<std::pair<const char*, Enum>, N>& keywords, std::string_view name)
        {
            return std::find_if(keywords.begin(), keywords.end(),
                [name](const auto& entry) { return entry.first == name; });
        }

        template<class Enum, size_t N>
        std::string FindSpelling(const std::array<std::pair<const char*, Enum>, N>& keywords, const Enum value)
        {
            const auto found = std::find_if(keywords.begin(), keywords.end(),
                [value](const auto& entry) { return entry.second == value; });
            return found != keywords.end() ? found->first : keywords.front().first;
        }

        template<auto Section, auto Field>
        constexpr PropertySpec MemberProperty(std::string_view path, std::string_view attribute, PropertyKind kind)
        {
            using T = std::remove_cvref_t<decltype((std::declval<Node>().*Section).*Field)>;
            return {path, attribute, kind,
                [](const Node& node) -> Value { return (node.*Section).*Field; },
                [](Node& node, const Value& value) { (node.*Section).*Field = std::get<T>(value); }};
        }

        template<auto Ref, auto Getter, auto Setter>
        constexpr PropertySpec ReferenceProperty(std::string_view path, std::string_view attribute, PropertyKind kind)
        {
            return {path, attribute, kind,
                [](const Node& node) -> Value { return ((node.*Ref).*Getter)(); },
                [](Node& node, const Value& value) { ((node.*Ref).*Setter)(std::get<std::string>(value)); }};
        }

        void SetNodeTextValue(Node& node, const std::string& value)
        {
            node.text = value;
            std::erase_if(node.attributes, [](const auto& attribute) { return attribute.name == "text"; });
        }

        std::string JoinClasses(const Node& node)
        {
            std::string value;
            for (const auto& name : node.classes)
            {
                if (!value.empty()) value += ' ';
                value += name;
            }
            return value;
        }

        void SetClasses(Node& node, std::string value)
        {
            node.classes.clear();
            std::replace(value.begin(), value.end(), ',', ' ');
            std::istringstream names(std::move(value));
            std::string name;
            while (names >> name)
                node.classes.push_back(std::move(name));
        }

        constexpr PropertySpec kPropertySpecs[] = {
            {"name", "name", PropertyKind::String,
                [](const Node& node) -> Value { return node.name; },
                [](Node& node, const Value& value) { node.name = std::get<std::string>(value); }},
            {"className", "class", PropertyKind::String,
                [](const Node& node) -> Value { return JoinClasses(node); },
                [](Node& node, const Value& value) { SetClasses(node, std::get<std::string>(value)); }},
            {"text", "text", PropertyKind::String,
                [](const Node& node) -> Value { return node.text; },
                [](Node& node, const Value& value) { SetNodeTextValue(node, std::get<std::string>(value)); }},
            {"password", "password-mode", PropertyKind::Bool,
                [](const Node& node) -> Value { return node.passwordMode; },
                [](Node& node, const Value& value) { node.passwordMode = std::get<bool>(value); node.passwordModeSpecified = true; }},
            {"requiresRenderTarget", "render-target", PropertyKind::Bool,
                [](const Node& node) -> Value { return node.requiresRenderTarget; },
                [](Node& node, const Value& value) { node.requiresRenderTarget = std::get<bool>(value); }},
            {"fontAssetId", "font-asset-id", PropertyKind::UInt64,
                [](const Node& node) -> Value { return node.fontAssetId; },
                [](Node& node, const Value& value) { node.fontAssetId = std::get<uint64_t>(value); }},
            {"fontPixelSize", "font-pixel-size", PropertyKind::PositiveUInt,
                [](const Node& node) -> Value { return node.fontPixelSize; },
                [](Node& node, const Value& value) { node.fontPixelSize = std::min(65535u, std::get<uint32_t>(value)); }},
            {"layout.mode", "layout-mode", PropertyKind::LayoutMode,
                [](const Node& node) -> Value { return FindSpelling(kModes, node.layout.mode); },
                [](Node& node, const Value& value) { node.layout.mode = FindKeyword(kModes, std::get<std::string>(value))->second; }},
            {"layout.direction", "layout-direction", PropertyKind::Direction,
                [](const Node& node) -> Value { return FindSpelling(kDirections, node.layout.direction); },
                [](Node& node, const Value& value) { node.layout.direction = FindKeyword(kDirections, std::get<std::string>(value))->second; }},
            {"layout.align", "layout-align", PropertyKind::Align,
                [](const Node& node) -> Value { return FindSpelling(kAlignments, node.layout.align); },
                [](Node& node, const Value& value) { node.layout.align = FindKeyword(kAlignments, std::get<std::string>(value))->second; }},
            MemberProperty<&Node::layout, &UI::UILayoutParams::anchorMin>("layout.anchorMin", "layout-anchor-min", PropertyKind::Vector2),
            MemberProperty<&Node::layout, &UI::UILayoutParams::anchorMax>("layout.anchorMax", "layout-anchor-max", PropertyKind::Vector2),
            MemberProperty<&Node::layout, &UI::UILayoutParams::pivot>("layout.pivot", "layout-pivot", PropertyKind::Vector2),
            MemberProperty<&Node::layout, &UI::UILayoutParams::offsetMin>("layout.offsetMin", "layout-offset-min", PropertyKind::Vector2),
            MemberProperty<&Node::layout, &UI::UILayoutParams::offsetMax>("layout.offsetMax", "layout-offset-max", PropertyKind::Vector2),
            MemberProperty<&Node::layout, &UI::UILayoutParams::size>("layout.size", "layout-size", PropertyKind::Vector2),
            MemberProperty<&Node::layout, &UI::UILayoutParams::minSize>("layout.minSize", "layout-min-size", PropertyKind::Vector2),
            MemberProperty<&Node::layout, &UI::UILayoutParams::maxSize>("layout.maxSize", "layout-max-size", PropertyKind::Vector2),
            MemberProperty<&Node::layout, &UI::UILayoutParams::margin>("layout.margin", "layout-margin", PropertyKind::Vector2),
            MemberProperty<&Node::layout, &UI::UILayoutParams::padding>("layout.padding", "layout-padding", PropertyKind::Vector2),
            MemberProperty<&Node::layout, &UI::UILayoutParams::aspectRatio>("layout.aspectRatio", "layout-aspect-ratio", PropertyKind::NonNegativeFloat),
            MemberProperty<&Node::layout, &UI::UILayoutParams::spacing>("layout.spacing", "layout-spacing", PropertyKind::NonNegativeFloat),
            MemberProperty<&Node::layout, &UI::UILayoutParams::flexGrow>("layout.flexGrow", "layout-flex-grow", PropertyKind::NonNegativeFloat),
            MemberProperty<&Node::layout, &UI::UILayoutParams::gridColumns>("layout.gridColumns", "layout-grid-columns", PropertyKind::PositiveUInt),
            MemberProperty<&Node::layout, &UI::UILayoutParams::clipChildren>("layout.clipChildren", "layout-clip-children", PropertyKind::Bool),
            MemberProperty<&Node::style, &UI::UIStyle::backgroundColor>("style.backgroundColor", "style-background-color", PropertyKind::Color),
            MemberProperty<&Node::style, &UI::UIStyle::color>("style.color", "style-color", PropertyKind::Color),
            MemberProperty<&Node::style, &UI::UIStyle::opacity>("style.opacity", "style-opacity", PropertyKind::UnitFloat),
            MemberProperty<&Node::style, &UI::UIStyle::visible>("style.visible", "style-visible", PropertyKind::Bool),
            MemberProperty<&Node::style, &UI::UIStyle::enabled>("style.enabled", "style-enabled", PropertyKind::Bool),
            MemberProperty<&Node::style, &UI::UIStyle::interactive>("style.interactive", "style-interactive", PropertyKind::Bool),
            ReferenceProperty<&Node::texture, &UI::UITextureReference::GetAssetIdString, &UI::UITextureReference::SetAssetIdString>(
                "texture.assetId", "texture-asset-id", PropertyKind::AssetId),
            ReferenceProperty<&Node::texture, &UI::UITextureReference::GetSubAssetKey, &UI::UITextureReference::SetSubAssetKey>(
                "texture.subAssetKey", "texture-sub-asset-key", PropertyKind::String),
            ReferenceProperty<&Node::texture, &UI::UITextureReference::GetResourcePath, &UI::UITextureReference::SetResourcePath>(
                "texture.path", "texture-path", PropertyKind::String),
            ReferenceProperty<&Node::font, &UI::UIFontReference::GetAssetIdString, &UI::UIFontReference::SetAssetIdString>(
                "font.assetId", "font-asset-id", PropertyKind::AssetId),
            ReferenceProperty<&Node::font, &UI::UIFontReference::GetSubAssetKey, &UI::UIFontReference::SetSubAssetKey>(
                "font.subAssetKey", "font-sub-asset-key", PropertyKind::String),
            ReferenceProperty<&Node::font, &UI::UIFontReference::GetResourcePath, &UI::UIFontReference::SetResourcePath>(
                "font.path", "font-path", PropertyKind::String),
            MemberProperty<&Node::nineSlice, &UI::UIInsets::left>("nineSlice.left", "nine-slice-left", PropertyKind::NonNegativeFloat),
            MemberProperty<&Node::nineSlice, &UI::UIInsets::top>("nineSlice.top", "nine-slice-top", PropertyKind::NonNegativeFloat),
            MemberProperty<&Node::nineSlice, &UI::UIInsets::right>("nineSlice.right", "nine-slice-right", PropertyKind::NonNegativeFloat),
            MemberProperty<&Node::nineSlice, &UI::UIInsets::bottom>("nineSlice.bottom", "nine-slice-bottom", PropertyKind::NonNegativeFloat),
        };

        const PropertySpec* FindPropertySpec(std::string_view path)
        {
            const auto found = std::find_if(std::begin(kPropertySpecs), std::end(kPropertySpecs),
                [path](const auto& spec) { return spec.path == path; });
            return found == std::end(kPropertySpecs) ? nullptr : &*found;
        }

        constexpr std::string_view kControlPrefix = "attribute.";

        const UI::NxmlAttributeDescriptor* ControlAttribute(const Node& node, std::string_view path)
        {
            if (!path.starts_with(kControlPrefix) || !node.templateSource.empty())
                return nullptr;
            const auto* type = UI::NxmlTypeRegistry::Find(node.xmlType);
            if (!type)
                return nullptr;
            path.remove_prefix(kControlPrefix.size());
            const auto found = std::find_if(type->attributes.begin(), type->attributes.end(), [path](const auto& field)
                                            { return field.name == path; });
            return found == type->attributes.end() ? nullptr : &*found;
        }

        bool NormalizePropertyValue(const PropertySpec& spec, Value& value)
        {
            switch (spec.kind)
            {
            case PropertyKind::String: return std::holds_alternative<std::string>(value);
            case PropertyKind::Bool: return std::holds_alternative<bool>(value);
            case PropertyKind::Vector2:
                if (const auto* point = std::get_if<Maths::Vector2>(&value))
                    return std::isfinite(point->x) && std::isfinite(point->y);
                return false;
            case PropertyKind::NonNegativeFloat:
            case PropertyKind::UnitFloat:
                if (auto* number = std::get_if<float>(&value); number && std::isfinite(*number))
                {
                    *number = spec.kind == PropertyKind::UnitFloat ? std::clamp(*number, 0.0f, 1.0f) : std::max(0.0f, *number);
                    return true;
                }
                return false;
            case PropertyKind::Color:
                if (auto* color = std::get_if<Maths::Color>(&value))
                {
                    for (auto* channel : {&color->r, &color->g, &color->b, &color->a})
                    {
                        if (!std::isfinite(*channel)) return false;
                        *channel = std::clamp(*channel, 0.0f, 1.0f);
                    }
                    return true;
                }
                return false;
            case PropertyKind::UInt64:
                if (const auto* number = std::get_if<uint32_t>(&value))
                    value = static_cast<uint64_t>(*number);
                return std::holds_alternative<uint64_t>(value);
            case PropertyKind::PositiveUInt:
                if (auto* number = std::get_if<uint32_t>(&value))
                {
                    *number = std::max(1u, *number);
                    if (spec.path == "fontPixelSize") *number = std::min(65535u, *number);
                    return true;
                }
                return false;
            case PropertyKind::LayoutMode:
            case PropertyKind::Direction:
            case PropertyKind::Align:
            case PropertyKind::AssetId:
                if (const auto* name = std::get_if<std::string>(&value))
                {
                    switch (spec.kind)
                    {
                    case PropertyKind::LayoutMode: return FindKeyword(kModes, *name) != kModes.end();
                    case PropertyKind::Direction: return FindKeyword(kDirections, *name) != kDirections.end();
                    case PropertyKind::Align: return FindKeyword(kAlignments, *name) != kAlignments.end();
                    case PropertyKind::AssetId: return name->empty() || Guid::TryParse(*name).has_value();
                    default: break;
                    }
                }
                return false;
            }
            return false;
        }
    }

    UIDocumentDesignerModel::UIDocumentDesignerModel()
        : m_state(std::make_shared<State>())
    {
    }

    UIDocumentDesignerModel::~UIDocumentDesignerModel()
    {
        CancelActiveTransaction();
        const auto scope = GetUndoScope();
        if (scope.IsValid())
        {
            if (auto* undo = TryGetUndoService())
                undo->InvalidateScope(scope, NLS::Editor::UndoInvalidationReason::ScopeClosed);
        }
    }

    std::string UIDocumentDesignerModel::CreateDocumentSource(std::string_view documentName)
    {
        return UI::NxmlWriter::Write(CreateEmptyDocument(documentName));
    }

    bool UIDocumentDesignerModel::Load(const std::filesystem::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            m_state->diagnostics = {{path.string(), "could not open UI document", true}};
            return false;
        }
        std::ostringstream source;
        source << input.rdbuf();
        std::vector<UI::NxmlImportDiagnostic> diagnostics;
        auto document = UI::NxmlImporter::Import(source.str(), &diagnostics);
        if (!document)
        {
            m_state->diagnostics.clear();
            for (const auto& diagnostic : diagnostics)
                m_state->diagnostics.push_back({diagnostic.path, diagnostic.message, diagnostic.error});
            if (m_state->diagnostics.empty())
                m_state->diagnostics.push_back({path.string(), "could not import UI document", true});
            return false;
        }

        CancelActiveTransaction();
        const auto previousScope = GetUndoScope();
        if (previousScope.IsValid())
            if (auto* undo = TryGetUndoService())
                undo->InvalidateScope(previousScope, UndoInvalidationReason::Reloaded);

        m_state->path = path;
        m_state->canonicalPath = CanonicalPathKey(path);
        m_state->requiresSave = EnsureStableIdentifiers(*document);
        m_state->document = std::move(*document);
        ++m_state->generation;
        m_state->localDirty = m_state->requiresSave;
        FilterSelection(*m_state, {GetRootGuid()});
        ++m_state->documentRevision;
        Revalidate();
        if (auto* undo = TryGetUndoService())
            undo->MarkSaved(GetUndoScope());
        return !HasErrors();
    }

    bool UIDocumentDesignerModel::Save()
    {
        if (!IsLoaded())
            return false;

        // Saving while a text/drag edit is active must first make its already
        // applied preview part of the same global history timeline.
        EndTransaction();
        Revalidate();
        if (HasErrors())
            return false;

        const auto source = UI::NxmlWriter::Write(m_state->document, 2);
        if (source.empty() || !WriteTextFileAtomically(m_state->path, source))
        {
            m_state->diagnostics.push_back({ m_state->path.string(), "could not save UI document", true });
            return false;
        }

        m_state->localDirty = false;
        m_state->requiresSave = false;
        if (auto* undo = TryGetUndoService())
            undo->MarkSaved(GetUndoScope());
        return true;
    }

    bool UIDocumentDesignerModel::Reload()
    {
        if (!IsLoaded())
            return false;
        return Load(m_state->path);
    }

    bool UIDocumentDesignerModel::IsDirty() const
    {
        const auto scope = GetUndoScope();
        if (scope.IsValid())
        {
            if (auto* undo = TryGetUndoService())
                return m_state->requiresSave || undo->GetScopeState(scope).IsDirty();
        }
        return m_state->localDirty || m_state->requiresSave;
    }

    bool UIDocumentDesignerModel::HasErrors() const
    {
        return std::any_of(
            m_state->diagnostics.begin(),
            m_state->diagnostics.end(),
            [](const UIDocumentDesignerDiagnostic& diagnostic) { return diagnostic.error; });
    }

    bool UIDocumentDesignerModel::HasWarnings() const
    {
        return std::any_of(
            m_state->diagnostics.begin(),
            m_state->diagnostics.end(),
            [](const UIDocumentDesignerDiagnostic& diagnostic) { return !diagnostic.error; });
    }

    NLS::Editor::UndoScopeId UIDocumentDesignerModel::GetUndoScope() const
    {
        return IsLoaded() ? MakeScope(*m_state) : NLS::Editor::UndoScopeId {};
    }

    std::string UIDocumentDesignerModel::GetRootGuid() const
    {
        const auto* root = m_state->document.GetRoot();
        return root ? root->nodeGuid.ToString() : std::string {};
    }

    const UIDocumentDesignerModel::Node* UIDocumentDesignerModel::FindNode(std::string_view nodeGuid) const
    {
        const auto guid = Guid::TryParse(nodeGuid);
        const auto* root = m_state->document.GetRoot();
        return guid && root ? FindNodeRecursive(*root, *guid) : nullptr;
    }

    UIDocumentDesignerModel::Node* UIDocumentDesignerModel::FindNode(std::string_view nodeGuid)
    {
        const auto guid = Guid::TryParse(nodeGuid);
        auto* root = m_state->document.GetRoot();
        return guid && root ? FindNodeRecursive(*root, *guid) : nullptr;
    }

    const UIDocumentDesignerModel::Node* UIDocumentDesignerModel::GetSelectedNode() const
    {
        return FindNode(m_state->selectedNodeGuid);
    }

    bool UIDocumentDesignerModel::IsRootNode(const std::string_view nodeGuid) const
    {
        return !nodeGuid.empty() && GetRootGuid() == nodeGuid;
    }

    std::string UIDocumentDesignerModel::GetNodeParentGuid(const std::string_view nodeGuid) const
    {
        std::string parent;
        size_t index = 0u;
        return TryGetNodeLocation(nodeGuid, parent, index) ? parent : std::string {};
    }

    bool UIDocumentDesignerModel::TryGetNodeLocation(
        std::string_view nodeGuid, std::string& parentNodeGuid, size_t& index) const
    {
        const auto guid = Guid::TryParse(nodeGuid);
        const auto* root = m_state->document.GetRoot();
        if (!guid || !root || root->nodeGuid == *guid)
            return false;
        const auto* parent = FindParentRecursive(*root, *guid);
        if (parent == nullptr)
            return false;
        parentNodeGuid = parent->nodeGuid.ToString();
        return TryGetNodeIndexInParent(*parent, *guid, index);
    }

    bool UIDocumentDesignerModel::IsNodeInSubtree(
        std::string_view nodeGuid, std::string_view candidateDescendant) const
    {
        const auto* node = FindNode(nodeGuid);
        const auto guid = Guid::TryParse(candidateDescendant);
        return node && guid && ContainsNode(*node, *guid);
    }

    size_t UIDocumentDesignerModel::GetChildCount(std::string_view nodeGuid) const
    {
        const auto* node = FindNode(nodeGuid);
        return node ? node->children.size() : 0u;
    }

    const UIDocumentDesignerModel::Node* UIDocumentDesignerModel::FindNodeByDiagnosticPath(
        std::string_view path) const
    {
        if (!path.starts_with("$.root") || (path.size() > 6 && path[6] != '.'))
            return nullptr;
        const auto* node = m_state->document.GetRoot();
        path.remove_prefix(6);
        constexpr std::string_view childSegment = ".children[";
        while (node && path.starts_with(childSegment))
        {
            path.remove_prefix(childSegment.size());
            const auto close = path.find(']');
            if (close == std::string_view::npos)
                break;
            size_t index{};
            const auto parsed = std::from_chars(path.data(), path.data() + close, index);
            if (parsed.ec != std::errc() || parsed.ptr != path.data() + close || index >= node->children.size())
                break;
            node = node->children[index].get();
            path.remove_prefix(close + 1);
        }
        return node;
    }

    std::string UIDocumentDesignerModel::BuildDiagnosticPath(std::string_view nodeGuid) const
    {
        const auto guid = Guid::TryParse(nodeGuid);
        const auto* root = m_state->document.GetRoot();
        if (!guid || !root)
            return {};
        std::string path = "$.root";
        const auto walk = [&](auto&& self, const Node& node) -> bool
        {
            if (node.nodeGuid == *guid)
                return true;
            const auto length = path.size();
            for (size_t index = 0; index < node.children.size(); ++index)
            {
                path += ".children[" + std::to_string(index) + "]";
                if (self(self, *node.children[index]))
                    return true;
                path.resize(length);
            }
            return false;
        };
        return walk(walk, *root) ? path : std::string {};
    }

    void UIDocumentDesignerModel::SelectNode(std::string nodeGuid)
    {
        SetSelection({ std::move(nodeGuid) });
    }

    void UIDocumentDesignerModel::AddToSelection(std::string nodeGuid)
    {
        if (FindNode(nodeGuid) == nullptr)
            return;
        auto& selection = m_state->selectedNodeGuids;
        if (std::find(selection.begin(), selection.end(), nodeGuid) != selection.end())
        {
            SyncPrimarySelection(*m_state);
            return;
        }
        selection.push_back(std::move(nodeGuid));
        SyncPrimarySelection(*m_state);
    }

    void UIDocumentDesignerModel::ToggleSelection(std::string nodeGuid)
    {
        if (FindNode(nodeGuid) == nullptr)
            return;
        auto& selection = m_state->selectedNodeGuids;
        const auto iterator = std::find(selection.begin(), selection.end(), nodeGuid);
        if (iterator != selection.end())
            selection.erase(iterator);
        else
            selection.push_back(std::move(nodeGuid));
        if (selection.empty())
            selection.push_back(GetRootGuid());
        SyncPrimarySelection(*m_state);
    }

    void UIDocumentDesignerModel::SetSelection(std::vector<std::string> nodeGuids)
    {
        FilterSelection(*m_state, std::move(nodeGuids));
    }

    void UIDocumentDesignerModel::ClearSelection()
    {
        SetSelection({});
    }

    const std::vector<std::string>& UIDocumentDesignerModel::GetElementTypes()
    {
        static const auto names = []
        {
            std::vector<std::string> result;
            for (unsigned index = 0; index < static_cast<unsigned>(UI::UIElementType::Unknown); ++index)
            {
                const auto type = static_cast<UI::UIElementType>(index);
                if (type != UI::UIElementType::TemplateContainer)
                    result.emplace_back(UI::ToString(type));
            }
            for (const auto& type : UI::NxmlTypeRegistry::All())
            {
                if (type.xmlType != "TemplateContainer" && type.xmlType != "Label")
                    result.push_back(type.xmlType);
            }
            std::sort(result.begin(), result.end());
            result.erase(std::unique(result.begin(), result.end()), result.end());
            return result;
        }();
        return names;
    }

    bool UIDocumentDesignerModel::IsSupportedPropertyPath(const std::string_view path)
    {
        if (!path.starts_with(kControlPrefix))
            return FindPropertySpec(path) != nullptr;
        const auto name = path.substr(kControlPrefix.size());
        for (const auto& type : UI::NxmlTypeRegistry::All())
            for (const auto& attribute : type.attributes)
                if (attribute.name == name)
                    return true;
        return false;
    }

    std::optional<UIDocumentDesignerModel::PropertyValue> UIDocumentDesignerModel::GetNodeProperty(
        const std::string_view nodeGuid,
        const std::string_view path) const
    {
        const auto* node = FindNode(nodeGuid);
        return node ? ReadNodeProperty(*node, path) : std::nullopt;
    }

    bool UIDocumentDesignerModel::SetNodeProperty(
        const std::string_view nodeGuid,
        const std::string_view path,
        PropertyValue value,
        const bool recordUndo,
        std::string label,
        std::string mergeKey,
        const bool allowMerge)
    {
        auto* node = FindNode(nodeGuid);
        const auto* spec = FindPropertySpec(path);
        if (!node || (spec ? !NormalizePropertyValue(*spec, value) : !ControlAttribute(*node, path)))
            return false;

        if (const auto current = ReadNodeProperty(*node, path); current && *current == value)
            return false;

        const auto mergeStartedAt = std::chrono::steady_clock::now();
        const auto before = CaptureSnapshot();
        if (!WriteNodeProperty(*node, path, value))
            return false;

        if (label.empty())
            label = DefaultPropertyLabel(path);
        if (mergeKey.empty() && allowMerge)
            mergeKey = "UIDocument.Property:" + std::string(path) + ":" + std::string(nodeGuid);
        return FinishChange(
            before,
            mergeStartedAt,
            recordUndo,
            std::move(label),
            std::string(nodeGuid),
            std::move(mergeKey),
            allowMerge);
    }

    bool UIDocumentDesignerModel::SetNodePropertyOnSelection(
        const std::string_view path,
        PropertyValue value,
        const bool recordUndo,
        std::string label,
        std::string mergeKey,
        const bool allowMerge)
    {
        if (!IsLoaded())
            return false;
        if (m_state->selectedNodeGuids.size() <= 1u)
        {
            return SetNodeProperty(
                m_state->selectedNodeGuid,
                path,
                std::move(value),
                recordUndo,
                std::move(label),
                std::move(mergeKey),
                allowMerge);
        }

        const bool ownTransaction = recordUndo && !HasActiveTransaction();
        if (ownTransaction)
            BeginTransaction(label.empty() ? "Edit UI Elements" : label, std::move(mergeKey));

        // UpdateActiveEdit()/RestoreState() replaces the selection vector during
        // each preview, so iterate over a stable copy.
        const auto selection = m_state->selectedNodeGuids;
        bool changed = false;
        for (const auto& nodeGuid : selection)
        {
            if (SetNodeProperty(nodeGuid, path, value, false, {}, {}, false))
                changed = true;
        }

        if (ownTransaction)
            EndTransaction();
        return changed;
    }

    bool UIDocumentDesignerModel::SetNodeVector2(
        const std::string_view nodeGuid,
        const std::string_view path,
        const float x,
        const float y,
        const bool recordUndo)
    {
        return SetNodeProperty(nodeGuid, path, Maths::Vector2{x, y}, recordUndo);
    }

    bool UIDocumentDesignerModel::SetNodeFloat(
        const std::string_view nodeGuid,
        const std::string_view path,
        const float value,
        const bool recordUndo)
    {
        return SetNodeProperty(nodeGuid, path, value, recordUndo);
    }

    bool UIDocumentDesignerModel::SetNodeUInt(
        const std::string_view nodeGuid,
        const std::string_view path,
        const uint32_t value,
        const bool recordUndo)
    {
        return SetNodeProperty(nodeGuid, path, value, recordUndo);
    }

    bool UIDocumentDesignerModel::SetNodeBool(
        const std::string_view nodeGuid,
        const std::string_view path,
        const bool value,
        const bool recordUndo)
    {
        return SetNodeProperty(nodeGuid, path, value, recordUndo);
    }

    bool UIDocumentDesignerModel::SetNodeColor(
        const std::string_view nodeGuid,
        const std::string_view path,
        const float red,
        const float green,
        const float blue,
        const float alpha,
        const bool recordUndo)
    {
        return SetNodeProperty(
            nodeGuid,
            path,
            Maths::Color{red, green, blue, alpha},
            recordUndo);
    }

    bool UIDocumentDesignerModel::SetNodeString(
        const std::string_view nodeGuid,
        const std::string_view path,
        std::string value,
        const bool recordUndo)
    {
        return SetNodeProperty(nodeGuid, path, std::move(value), recordUndo);
    }

    bool UIDocumentDesignerModel::SetNodeFont(
        const std::string_view nodeGuid,
        const uint64_t fontAssetId,
        const uint16_t pixelSize,
        const bool recordUndo)
    {
        auto* node = FindNode(nodeGuid);
        if (node == nullptr)
            return false;
        const auto normalizedSize = static_cast<uint32_t>(pixelSize == 0u ? 1u : pixelSize);
        if (node->fontAssetId == fontAssetId && node->fontPixelSize == normalizedSize)
            return false;

        const auto mergeStartedAt = std::chrono::steady_clock::now();
        const auto before = CaptureSnapshot();
        WriteNodeProperty(*node, "fontAssetId", fontAssetId);
        WriteNodeProperty(*node, "fontPixelSize", normalizedSize);
        return FinishChange(
            before,
            mergeStartedAt,
            recordUndo,
            "Edit UI Font",
            std::string(nodeGuid),
            "UIDocument.Font:" + std::string(nodeGuid),
            true);
    }

    bool UIDocumentDesignerModel::AddChild(const std::string_view parentNodeGuid, const std::string_view type)
    {
        if (!IsSupportedElementType(type))
            return false;
        auto* parent = FindNode(parentNodeGuid);
        if (parent == nullptr)
            return false;

        const auto mergeStartedAt = std::chrono::steady_clock::now();
        const auto before = CaptureSnapshot();
        auto node = CreateNode(type, DefaultNodeName(type));
        const auto nodeGuid = node->nodeGuid.ToString();
        parent->children.push_back(std::move(node));
        SetSelection({ nodeGuid });
        return FinishChange(before, mergeStartedAt, true, "Add UI Element", nodeGuid);
    }

    bool UIDocumentDesignerModel::RemoveNode(const std::string_view nodeGuid)
    {
        auto* root = m_state->document.GetRoot();
        const auto guid = Guid::TryParse(nodeGuid);
        if (!root || !guid || root->nodeGuid == *guid)
            return false;
        auto* parent = FindParentRecursive(*root, *guid);
        size_t index = 0;
        if (!parent || !TryGetNodeIndexInParent(*parent, *guid, index))
            return false;

        const auto mergeStartedAt = std::chrono::steady_clock::now();
        const auto before = CaptureSnapshot();
        const auto parentGuid = parent->nodeGuid.ToString();
        parent->children.erase(parent->children.begin() + static_cast<ptrdiff_t>(index));
        // Keep the surviving selection when a batch delete removed one node,
        // otherwise fall back to the parent.
        std::vector<std::string> surviving;
        for (const auto& selected : m_state->selectedNodeGuids)
        {
            if (selected != nodeGuid && FindNode(selected) != nullptr)
                surviving.push_back(selected);
        }
        if (surviving.empty())
            surviving.push_back(parentGuid);
        SetSelection(std::move(surviving));
        return FinishChange(before, mergeStartedAt, true, "Delete UI Element", guid->ToString());
    }

    bool UIDocumentDesignerModel::SetNodeName(
        const std::string_view nodeGuid,
        std::string value,
        const bool recordUndo)
    {
        return SetNodeProperty(
            nodeGuid,
            "name",
            std::move(value),
            recordUndo,
            "Rename UI Element",
            "UIDocument.Name:" + std::string(nodeGuid),
            true);
    }

    bool UIDocumentDesignerModel::SetNodeText(
        const std::string_view nodeGuid,
        std::string value,
        const bool recordUndo)
    {
        return SetNodeProperty(
            nodeGuid,
            "text",
            std::move(value),
            recordUndo,
            "Edit UI Text",
            "UIDocument.Text:" + std::string(nodeGuid),
            true);
    }

    bool UIDocumentDesignerModel::SetNodeLayoutSize(
        const std::string_view nodeGuid,
        const float width,
        const float height,
        const bool recordUndo)
    {
        return SetNodeProperty(
            nodeGuid,
            "layout.size",
            Maths::Vector2{std::max(0.0f, width), std::max(0.0f, height)},
            recordUndo,
            "Edit UI Size",
            "UIDocument.Size:" + std::string(nodeGuid),
            true);
    }

    bool UIDocumentDesignerModel::SetNodeLayoutMode(
        const std::string_view nodeGuid,
        const std::string_view mode,
        const bool recordUndo)
    {
        if (!IsSupportedLayoutMode(mode))
            return false;
        return SetNodeProperty(
            nodeGuid,
            "layout.mode",
            std::string(mode),
            recordUndo,
            "Edit UI Layout Mode",
            "UIDocument.LayoutMode:" + std::string(nodeGuid),
            true);
    }

    bool UIDocumentDesignerModel::SetNodeSpacing(
        const std::string_view nodeGuid,
        const float spacing,
        const bool recordUndo)
    {
        return SetNodeProperty(
            nodeGuid,
            "layout.spacing",
            std::max(0.0f, spacing),
            recordUndo,
            "Edit UI Spacing",
            "UIDocument.Spacing:" + std::string(nodeGuid),
            true);
    }

    bool UIDocumentDesignerModel::SetNodeBackgroundColor(
        const std::string_view nodeGuid,
        const float red,
        const float green,
        const float blue,
        const float alpha,
        const bool recordUndo)
    {
        return SetNodeProperty(
            nodeGuid,
            "style.backgroundColor",
            Maths::Color{red, green, blue, alpha},
            recordUndo,
            "Edit UI Background",
            "UIDocument.Background:" + std::string(nodeGuid),
            true);
    }

    bool UIDocumentDesignerModel::AddChildAt(
        const std::string_view parentNodeGuid,
        const std::string_view type,
        const float localX,
        const float localY)
    {
        if (!IsSupportedElementType(type))
            return false;
        auto* parent = FindNode(parentNodeGuid);
        if (parent == nullptr)
            return false;

        const auto mergeStartedAt = std::chrono::steady_clock::now();
        const auto before = CaptureSnapshot();
        auto node = CreateNode(type, DefaultNodeName(type));
        WriteNodeProperty(*node, "layout.offsetMin", Maths::Vector2{localX, localY});
        const auto nodeGuid = node->nodeGuid.ToString();
        parent->children.push_back(std::move(node));
        SetSelection({ nodeGuid });
        return FinishChange(before, mergeStartedAt, true, "Add UI Element", nodeGuid);
    }

    bool UIDocumentDesignerModel::DuplicateNode(
        const std::string_view nodeGuid,
        const bool selectCopy)
    {
        if (!IsLoaded() || IsRootNode(nodeGuid))
            return false;
        std::string parentGuid;
        size_t index = 0u;
        if (!TryGetNodeLocation(nodeGuid, parentGuid, index))
            return false;
        auto* parent = FindNode(parentGuid);
        const auto* source = FindNode(nodeGuid);
        if (parent == nullptr || source == nullptr)
            return false;

        const auto mergeStartedAt = std::chrono::steady_clock::now();
        const auto before = CaptureSnapshot();

        auto copy = VisualTreeAsset::CloneTree(*source);
        AssignFreshIdentifiers(*copy);
        const auto copyGuid = copy->nodeGuid.ToString();

        auto& children = parent->children;
        const auto insertPosition = children.begin() + static_cast<std::ptrdiff_t>(
            std::min(index + 1u, children.size()));
        children.insert(insertPosition, std::move(copy));
        if (selectCopy)
            SetSelection({ copyGuid });
        return FinishChange(before, mergeStartedAt, true, "Duplicate UI Element", copyGuid);
    }

    bool UIDocumentDesignerModel::MoveNode(
        const std::string_view nodeGuid,
        const std::string_view parentNodeGuid,
        const size_t index)
    {
        if (!IsLoaded() || IsRootNode(nodeGuid) || nodeGuid.empty())
            return false;
        auto* newParent = FindNode(parentNodeGuid);
        if (newParent == nullptr)
            return false;
        // Moving a node inside its own subtree would detach the tree.
        if (IsNodeInSubtree(nodeGuid, parentNodeGuid))
            return false;

        std::string oldParentGuid;
        size_t oldIndex = 0u;
        if (!TryGetNodeLocation(nodeGuid, oldParentGuid, oldIndex))
            return false;

        auto* oldParent = FindNode(oldParentGuid);
        if (oldParent == nullptr)
            return false;

        auto& oldChildren = oldParent->children;
        size_t targetIndex = index;
        if (oldParent == newParent && targetIndex > oldIndex)
            --targetIndex;
        targetIndex = std::min(targetIndex, newParent->children.size() - (oldParent == newParent ? 1u : 0u));
        if (oldParent == newParent && oldIndex == targetIndex)
            return false;

        const auto mergeStartedAt = std::chrono::steady_clock::now();
        const auto before = CaptureSnapshot();
        auto extracted = std::move(oldChildren[oldIndex]);
        const auto extractedGuid = extracted->nodeGuid;
        oldChildren.erase(oldChildren.begin() + static_cast<ptrdiff_t>(oldIndex));
        // Child assets keep their addresses when the vector moves its owning pointers.
        auto& newChildren = newParent->children;
        newChildren.insert(newChildren.begin() + static_cast<ptrdiff_t>(targetIndex), std::move(extracted));

        auto movedGuid = extractedGuid.ToString();
        SetSelection({movedGuid});
        return FinishChange(before, mergeStartedAt, true, "Move UI Element", std::move(movedGuid));
    }

    bool UIDocumentDesignerModel::NudgeNode(
        const std::string_view nodeGuid,
        const float deltaX,
        const float deltaY)
    {
        if (std::abs(deltaX) <= 0.0001f && std::abs(deltaY) <= 0.0001f)
            return false;
        auto* node = FindNode(nodeGuid);
        const auto* parent = FindNode(GetNodeParentGuid(nodeGuid));
        if (!node || !parent || IsRootNode(nodeGuid))
            return false;
        const auto parentMode = parent->layout.mode;
        if (parentMode != UI::UILayoutMode::Absolute && parentMode != UI::UILayoutMode::Overlay &&
            parentMode != UI::UILayoutMode::Scroll)
            return false;

        const auto mergeStartedAt = std::chrono::steady_clock::now();
        const auto before = CaptureSnapshot();
        const Maths::Vector2 delta{deltaX, deltaY};
        const auto& layout = node->layout;
        const bool stretchedX = std::abs(layout.anchorMax.x - layout.anchorMin.x) > 0.0001f;
        const bool stretchedY = std::abs(layout.anchorMax.y - layout.anchorMin.y) > 0.0001f;
        WriteNodeProperty(*node, "layout.offsetMin", layout.offsetMin + delta);
        if (stretchedX || stretchedY)
            WriteNodeProperty(*node, "layout.offsetMax", layout.offsetMax +
                Maths::Vector2{stretchedX ? deltaX : 0.0f, stretchedY ? deltaY : 0.0f});
        return FinishChange(
            before,
            mergeStartedAt,
            true,
            "Nudge UI Element",
            std::string(nodeGuid),
            "UIDocument.Nudge:" + std::string(nodeGuid),
            true);
    }

    bool UIDocumentDesignerModel::BringNodeForward(const std::string_view nodeGuid)
    {
        std::string parentGuid;
        size_t index = 0u;
        if (!IsLoaded() || !TryGetNodeLocation(nodeGuid, parentGuid, index))
            return false;
        const auto* parent = FindNode(parentGuid);
        if (parent == nullptr)
            return false;
        const auto count = GetChildCount(parentGuid);
        if (index + 1u >= count)
            return false;
        return MoveNode(nodeGuid, parentGuid, index + 2u);
    }

    bool UIDocumentDesignerModel::SendNodeBackward(const std::string_view nodeGuid)
    {
        std::string parentGuid;
        size_t index = 0u;
        if (!IsLoaded() || !TryGetNodeLocation(nodeGuid, parentGuid, index))
            return false;
        if (index == 0u)
            return false;
        return MoveNode(nodeGuid, parentGuid, index - 1u);
    }

    bool UIDocumentDesignerModel::BringNodeToFront(const std::string_view nodeGuid)
    {
        std::string parentGuid;
        size_t index = 0u;
        if (!IsLoaded() || !TryGetNodeLocation(nodeGuid, parentGuid, index))
            return false;
        const auto count = GetChildCount(parentGuid);
        if (index + 1u >= count)
            return false;
        return MoveNode(nodeGuid, parentGuid, count);
    }

    bool UIDocumentDesignerModel::SendNodeToBack(const std::string_view nodeGuid)
    {
        std::string parentGuid;
        size_t index = 0u;
        if (!IsLoaded() || !TryGetNodeLocation(nodeGuid, parentGuid, index))
            return false;
        if (index == 0u)
            return false;
        return MoveNode(nodeGuid, parentGuid, 0u);
    }

    bool UIDocumentDesignerModel::SetNodeVisible(
        const std::string_view nodeGuid,
        const bool visible)
    {
        const auto* node = FindNode(nodeGuid);
        if (node == nullptr)
            return false;
        const auto current = node->style.visible;
        if (current == visible)
            return false;
        return SetNodeProperty(
            nodeGuid,
            "style.visible",
            visible,
            true,
            visible ? "Show UI Element" : "Hide UI Element",
            "UIDocument.Visible:" + std::string(nodeGuid),
            false);
    }

    bool UIDocumentDesignerModel::SetNodeOffsets(
        const std::string_view nodeGuid,
        const NLS::Maths::Vector2 offsetMin,
        const NLS::Maths::Vector2 offsetMax,
        const bool recordUndo)
    {
        auto* node = FindNode(nodeGuid);
        if (node == nullptr)
            return false;

        if (node->layout.offsetMin == offsetMin &&
            node->layout.offsetMax == offsetMax)
            return false;

        const auto mergeStartedAt = std::chrono::steady_clock::now();
        const auto before = CaptureSnapshot();
        WriteNodeProperty(*node, "layout.offsetMin", offsetMin);
        WriteNodeProperty(*node, "layout.offsetMax", offsetMax);
        return FinishChange(
            before,
            mergeStartedAt,
            recordUndo,
            "Move UI Element",
            std::string(nodeGuid),
            "UIDocument.Offsets:" + std::string(nodeGuid),
            true);
    }

    bool UIDocumentDesignerModel::SetNodeSizeAndOffsets(
        const std::string_view nodeGuid,
        NLS::Maths::Vector2 size,
        const NLS::Maths::Vector2 offsetMin,
        const NLS::Maths::Vector2 offsetMax,
        const bool recordUndo)
    {
        auto* node = FindNode(nodeGuid);
        if (node == nullptr)
            return false;

        size = {std::max(0.0f, size.x), std::max(0.0f, size.y)};
        if (node->layout.size == size &&
            node->layout.offsetMin == offsetMin &&
            node->layout.offsetMax == offsetMax)
            return false;

        const auto mergeStartedAt = std::chrono::steady_clock::now();
        const auto before = CaptureSnapshot();
        WriteNodeProperty(*node, "layout.size", size);
        WriteNodeProperty(*node, "layout.offsetMin", offsetMin);
        WriteNodeProperty(*node, "layout.offsetMax", offsetMax);
        return FinishChange(
            before,
            mergeStartedAt,
            recordUndo,
            "Resize UI Element",
            std::string(nodeGuid),
            "UIDocument.Resize:" + std::string(nodeGuid),
            true);
    }

    std::string UIDocumentDesignerModel::SerializeNode(std::string_view nodeGuid) const
    {
        const auto* node = FindNode(nodeGuid);
        if (!node)
            return {};
        VisualTreeAsset subtree;
        subtree.SetRoot(VisualTreeAsset::CloneTree(*node));
        return VisualTreeAssetCodec::Encode(subtree);
    }

    bool UIDocumentDesignerModel::PasteNode(
        std::string_view parentNodeGuid, size_t index, std::string_view serializedNode)
    {
        auto* parent = FindNode(parentNodeGuid);
        if (!parent || serializedNode.empty())
            return false;
        auto subtree = VisualTreeAssetCodec::Decode(serializedNode);
        if (!subtree || !subtree->GetRoot() || !IsSupportedElementType(subtree->GetRoot()->xmlType))
            return false;
        auto child = VisualTreeAsset::CloneTree(*subtree->GetRoot());
        AssignFreshIdentifiers(*child);
        const auto copyGuid = child->nodeGuid.ToString();
        const auto mergeStartedAt = std::chrono::steady_clock::now();
        const auto before = CaptureSnapshot();
        auto& children = parent->children;
        children.insert(children.begin() + static_cast<ptrdiff_t>(std::min(index, children.size())), std::move(child));
        SetSelection({copyGuid});
        return FinishChange(before, mergeStartedAt, true, "Paste UI Element", copyGuid);
    }

    void UIDocumentDesignerModel::BeginTransaction(std::string label, std::string mergeKey)
    {
        if (m_activeTransaction.has_value() || !IsLoaded())
            return;

        auto* undo = TryGetUndoService();
        if (undo == nullptr)
            return;

        const auto before = CaptureSnapshot();
        auto edit = std::make_shared<EditState>();
        edit->target = m_state;
        edit->scope = GetUndoScope();
        edit->beforeDocument = before.document;
        edit->beforeSelection = before.selection;
        edit->beforeLocalDirty = before.localDirty;
        edit->afterDocument = before.document;
        edit->afterSelection = before.selection;
        edit->afterLocalDirty = before.localDirty;

        ActiveTransaction active { edit, std::nullopt };
        NLS::Editor::UndoCommandInfo info;
        info.label = std::move(label);
        info.sourceModule = "UIDocumentDesigner";
        info.scopes = { edit->scope };
        if (!before.selection.empty())
            info.affected = before.selection;
        info.mergeKey = std::move(mergeKey);

        NLS::Editor::UndoEditDesc description;
        description.info = info;
        description.edit = std::make_unique<UIDocumentContinuousEdit>(edit, std::move(info));
        auto begun = undo->BeginEditSession(std::move(description));
        if (begun.result.Succeeded() && begun.session.IsValid())
            active.session.emplace(std::move(begun.session));
        m_activeTransaction.emplace(std::move(active));
    }

    void UIDocumentDesignerModel::EndTransaction()
    {
        if (!m_activeTransaction.has_value())
            return;

        if (m_activeTransaction->edit &&
            VisualTreeAssetCodec::Encode(m_state->document) == m_activeTransaction->edit->beforeDocument)
        {
            // Even a no-op preview can have changed the selected node. Let the
            // session's cancel path restore the complete before snapshot.
            CancelActiveTransaction();
            return;
        }

        auto active = std::move(*m_activeTransaction);
        m_activeTransaction.reset();
        if (!active.edit)
            return;

        if (!active.session.has_value())
        {
            RestoreState(
                *m_state,
                active.edit->beforeDocument,
                active.edit->beforeSelection,
                active.edit->beforeLocalDirty);
            return;
        }

        if (auto* undo = TryGetUndoService())
        {
            const auto committed = undo->CommitEditSession(*active.session);
            if (committed.Succeeded())
            {
                m_state->localDirty = false;
                return;
            }

            // A failed commit must not leave the already-applied preview in
            // the document. Cancel can still succeed while history is frozen.
            const bool cancelled = active.session->IsValid() &&
                undo->CancelEditSession(*active.session).Succeeded();
            if (!cancelled)
            {
                RestoreState(
                    *m_state,
                    active.edit->beforeDocument,
                    active.edit->beforeSelection,
                    active.edit->beforeLocalDirty);
            }
        }
        else
        {
            RestoreState(
                *m_state,
                active.edit->beforeDocument,
                active.edit->beforeSelection,
                active.edit->beforeLocalDirty);
        }
    }

    void UIDocumentDesignerModel::CancelTransaction()
    {
        CancelActiveTransaction();
    }

    bool UIDocumentDesignerModel::BuildRuntimeDocument(
        UI::UIDocument& document, std::vector<UI::UIDocumentDiagnostic>* diagnostics) const
    {
        auto copy = m_state->document.Clone();
        auto preview = UI::UIDocument::LoadFromAsset(std::move(*copy), m_state->path, diagnostics);
        if (!preview)
            return false;
        document = std::move(*preview);
        return true;
    }

    std::unique_ptr<UIDocumentDesignerModel::Node> UIDocumentDesignerModel::CreateNode(
        std::string_view type, std::string_view name)
    {
        auto node = std::make_unique<Node>();
        node->xmlType = type == "Panel" ? "VisualElement" : type == "Text" ? "Label" : type;
        node->type = type == "VisualElement" ? UI::UIElementType::Panel
            : type == "Label" ? UI::UIElementType::Text : UI::ElementTypeFromString(type);
        node->name = name;
        node->nodeGuid = Guid::New();
        node->hasLayout = true;
        node->layout.size = {160.0f, 32.0f};
        node->authoredAttributes = {"name", "layout-mode", "layout-size", "node-guid"};
        switch (node->type)
        {
        case UI::UIElementType::Text:
        case UI::UIElementType::RichText:
        case UI::UIElementType::Button:
        case UI::UIElementType::TextField:
            SetNodeTextValue(*node, DefaultNodeName(type));
            MarkAttribute(*node, "text");
            break;
        case UI::UIElementType::Panel:
            node->hasStyle = true;
            node->style.backgroundColor = {0.12f, 0.13f, 0.16f, 1.0f};
            MarkAttribute(*node, "style-background-color");
            break;
        default: break;
        }
        return node;
    }

    VisualTreeAsset UIDocumentDesignerModel::CreateEmptyDocument(std::string_view name)
    {
        auto root = CreateNode("Panel", name.empty() ? "Root" : name);
        root->layout.mode = UI::UILayoutMode::Overlay;
        root->layout.size = {1920.0f, 1080.0f};
        root->style.backgroundColor = {0.0f, 0.0f, 0.0f, 0.0f};
        VisualTreeAsset document;
        document.SetDocumentId(Guid::New());
        document.SetRoot(std::move(root));
        return document;
    }

    UIDocumentDesignerModel::Node* UIDocumentDesignerModel::FindNodeRecursive(Node& node, const Guid& guid)
    {
        return const_cast<Node*>(FindNodeRecursive(std::as_const(node), guid));
    }

    const UIDocumentDesignerModel::Node* UIDocumentDesignerModel::FindNodeRecursive(const Node& node, const Guid& guid)
    {
        if (node.nodeGuid == guid)
            return &node;
        for (const auto& child : node.children)
            if (const auto* found = FindNodeRecursive(std::as_const(*child), guid))
                return found;
        return nullptr;
    }

    UIDocumentDesignerModel::Node* UIDocumentDesignerModel::FindParentRecursive(Node& node, const Guid& guid)
    {
        return const_cast<Node*>(FindParentRecursive(std::as_const(node), guid));
    }

    const UIDocumentDesignerModel::Node* UIDocumentDesignerModel::FindParentRecursive(const Node& node, const Guid& guid)
    {
        for (const auto& child : node.children)
        {
            if (child->nodeGuid == guid)
                return &node;
            if (const auto* parent = FindParentRecursive(std::as_const(*child), guid))
                return parent;
        }
        return nullptr;
    }

    bool UIDocumentDesignerModel::TryGetNodeIndexInParent(const Node& parent, const Guid& guid, size_t& index)
    {
        const auto found = std::find_if(parent.children.begin(), parent.children.end(),
            [&guid](const auto& child) { return child->nodeGuid == guid; });
        if (found == parent.children.end())
            return false;
        index = static_cast<size_t>(found - parent.children.begin());
        return true;
    }

    void UIDocumentDesignerModel::AssignFreshIdentifiers(Node& node)
    {
        node.nodeGuid = Guid::New();
        MarkAttribute(node, "node-guid");
        for (auto& child : node.children)
            AssignFreshIdentifiers(*child);
    }

    bool UIDocumentDesignerModel::EnsureStableIdentifiers(VisualTreeAsset& document)
    {
        bool changed = false;
        if (!document.GetDocumentId().IsValid())
        {
            document.SetDocumentId(Guid::New());
            changed = true;
        }
        std::unordered_set<Guid> used;
        const auto ensure = [&](auto&& self, Node& node) -> void
        {
            if (!node.nodeGuid.IsValid() || !used.insert(node.nodeGuid).second || !HasAttribute(node, "node-guid"))
            {
                node.nodeGuid = Guid::New();
                used.insert(node.nodeGuid);
                MarkAttribute(node, "node-guid");
                changed = true;
            }
            for (auto& child : node.children)
                self(self, *child);
        };
        if (auto* root = document.GetRoot())
            ensure(ensure, *root);
        return changed;
    }

    bool UIDocumentDesignerModel::IsSupportedElementType(std::string_view type)
    {
        return type == "VisualElement" || type == "Label" ||
            UI::ElementTypeFromString(type) != UI::UIElementType::Unknown || UI::NxmlTypeRegistry::Find(type) != nullptr;
    }

    bool UIDocumentDesignerModel::IsSupportedLayoutMode(std::string_view mode)
    {
        return FindKeyword(kModes, mode) != kModes.end();
    }

    bool UIDocumentDesignerModel::WriteNodeProperty(Node& node, std::string_view path, const PropertyValue& value)
    {
        if (const auto* field = ControlAttribute(node, path))
        {
            const auto* text = std::get_if<std::string>(&value);
            meta::Variant parsed;
            if (!text || !UI::NxmlTypeRegistry::ParseAttributeValue(field->field.GetType(), *text, parsed))
                return false;

            const auto& name = field->name;
            if (name == "value")
            {
                double number{};
                const auto end = text->data() + text->size();
                const auto result = std::from_chars(text->data(), end, number);
                if (result.ec != std::errc() || result.ptr != end || !std::isfinite(number))
                    return false;
                node.value = number;
            }
            else if (name == "selected")
            {
                int32_t index{};
                const auto end = text->data() + text->size();
                const auto result = std::from_chars(text->data(), end, index);
                if (result.ec != std::errc() || result.ptr != end)
                    return false;
                node.selected = index;
            }
            else
            {
                const auto match = [&name](const auto& attribute)
                { return attribute.name == name; };
                const auto it = std::find_if(node.attributes.begin(), node.attributes.end(), match);
                if (it == node.attributes.end())
                    node.attributes.push_back({name, *text});
                else
                    it->value = *text;
            }
            MarkAttribute(node, name);
            return true;
        }
        const auto* spec = FindPropertySpec(path);
        if (!spec)
            return false;
        spec->write(node, value);
        MarkAttribute(node, spec->attribute);
        if (path.starts_with("layout.")) node.hasLayout = true;
        if (path.starts_with("style.")) node.hasStyle = true;
        if (path.starts_with("nineSlice.")) node.hasNineSlice = true;
        if (path == "style.interactive") node.style.interactiveSpecified = true;
        if (path == "style.color") node.style.colorSpecified = true;
        if (path == "style.enabled" || path == "style.visible")
            std::erase_if(node.attributes, [path](const auto& attribute) { return path.substr(6) == attribute.name; });
        if (!node.templateSource.empty() && path != "name" && !path.starts_with("texture.") &&
            !path.starts_with("font.") && !path.starts_with("nineSlice."))
        {
            const auto key = CanonicalAttribute(spec->attribute);
            auto& overrides = node.templateOverrides;
            const auto found = std::find_if(overrides.begin(), overrides.end(), [&](const auto& attribute)
            {
                return CanonicalAttribute(attribute.name) == key;
            });
            UI::NxmlAttribute entry{std::string(spec->attribute), ToOverrideValue(spec->read(node))};
            if (found == overrides.end())
                overrides.push_back(std::move(entry));
            else
                *found = std::move(entry);
        }
        return true;
    }

    std::optional<UIDocumentDesignerModel::PropertyValue> UIDocumentDesignerModel::ReadNodeProperty(
        const Node& node, std::string_view path)
    {
        if (const auto* field = ControlAttribute(node, path))
        {
            if (field->name == "value" && node.value)
            {
                char buffer[64];
                const auto result = std::to_chars(buffer, buffer + sizeof(buffer), *node.value);
                return std::string(buffer, result.ptr);
            }
            if (field->name == "selected" && node.selected)
                return std::to_string(*node.selected);
            for (const auto& entry : node.attributes)
                if (entry.name == field->name)
                    if (const auto* text = std::get_if<std::string>(&entry.value))
                        return *text;
            return std::nullopt;
        }
        const auto* spec = FindPropertySpec(path);
        if (!spec || !HasAttribute(node, spec->attribute))
            return std::nullopt;
        return spec->read(node);
    }

    std::string UIDocumentDesignerModel::DefaultPropertyLabel(const std::string_view path)
    {
        if (path == "name") return "Rename UI Element";
        if (path == "text") return "Edit UI Text";
        if (path == "className") return "Edit UI Class";
        if (path == "password") return "Edit UI Password";
        if (path == "requiresRenderTarget") return "Edit UI Render Target";
        if (path == "fontAssetId" || path == "fontPixelSize") return "Edit UI Font";
        if (path.rfind("texture.", 0u) == 0u || path.rfind("font.", 0u) == 0u)
            return "Edit UI Resource Reference";
        if (path.rfind("nineSlice.", 0u) == 0u) return "Edit UI Nine Slice";
        if (path.rfind("style.", 0u) == 0u) return "Edit UI Style";
        return "Edit UI Layout";
    }

    bool UIDocumentDesignerModel::WriteTextFileAtomically(
        const std::filesystem::path& path,
        const std::string& text)
    {
        std::error_code error;
        if (!path.parent_path().empty())
        {
std::string directoryDiagnostics;
    if (!path.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(path.parent_path().string(), &directoryDiagnostics))

                return false;
        }

        const auto temporaryPath = path.string() + ".tmp";
        {
            std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
            if (!output)
                return false;
            output << text;
            if (!output.good())
                return false;
        }

        // Two atomic attempts: rename, and if that fails clear the target and try once more.
        std::string renameDiagnostics;
        if (!NLS::Core::GetFileSystem().AtomicMove(temporaryPath, path.string(), &renameDiagnostics))
        {
            (void)NLS::Core::GetFileSystem().Delete(path.string(), /*recurse=*/false);
            if (!NLS::Core::GetFileSystem().AtomicMove(temporaryPath, path.string(),
                    &renameDiagnostics))
            {
                (void)NLS::Core::GetFileSystem().Delete(temporaryPath, /*recurse=*/false);
                return false;
            }
        }
        return true;
    }

    void UIDocumentDesignerModel::SyncPrimarySelection(Detail::UIDocumentDesignerState& state)
    {
        state.selectedNodeGuid = state.selectedNodeGuids.empty()
            ? std::string {}
            : state.selectedNodeGuids.front();
    }

    UIDocumentDesignerModel::DocumentSnapshot UIDocumentDesignerModel::CaptureSnapshot() const
    {
        return {
            VisualTreeAssetCodec::Encode(m_state->document),
            m_state->selectedNodeGuids,
            m_state->localDirty,
            m_state->documentRevision
        };
    }

    bool UIDocumentDesignerModel::FinishChange(
        DocumentSnapshot before,
        const std::chrono::steady_clock::time_point mergeStartedAt,
        const bool recordUndo,
        std::string label,
        std::string affected,
        std::string mergeKey,
        const bool allowMerge)
    {
        m_state->localDirty = true;
        ++m_state->documentRevision;
        Revalidate();
        if (m_activeTransaction.has_value())
            return UpdateActiveEdit();
        if (!recordUndo)
        {
            // A recordUndo=false call is valid only inside an active edit
            // session. Keeping it outside one would bypass global history.
            RestoreSnapshot(before);
            return false;
        }

        if (TryGetUndoService() == nullptr)
        {
            RestoreSnapshot(before);
            return false;
        }

        if (CommitSnapshotChange(
                before,
                CaptureSnapshot(),
                std::move(label),
                std::move(affected),
                std::move(mergeKey),
                allowMerge,
                mergeStartedAt))
        {
            return true;
        }

        RestoreSnapshot(before);
        return false;
    }

    bool UIDocumentDesignerModel::CommitSnapshotChange(
        DocumentSnapshot before,
        DocumentSnapshot after,
        std::string label,
        std::string affected,
        std::string mergeKey,
        const bool allowMerge,
        const std::chrono::steady_clock::time_point mergeStartedAt)
    {
        const auto scope = GetUndoScope();
        auto* undo = TryGetUndoService();
        if (!scope.IsValid() || undo == nullptr || before.document == after.document)
            return false;

        NLS::Editor::UndoCommandInfo info;
        info.label = std::move(label);
        info.sourceModule = "UIDocumentDesigner";
        info.scopes = { scope };
        if (!affected.empty())
            info.affected = { std::move(affected) };
        info.mergeKey = std::move(mergeKey);
        info.allowMerge = allowMerge;
        info.estimatedBytes = before.document.size() + after.document.size();

        auto edit = std::make_shared<EditState>();
        edit->target = m_state;
        edit->scope = scope;
        edit->beforeDocument = before.document;
        edit->beforeSelection = before.selection;
        edit->beforeLocalDirty = before.localDirty;
        edit->afterDocument = after.document;
        edit->afterSelection = after.selection;
        edit->afterLocalDirty = after.localDirty;

        // This helper is reached after an immediate command updated the model
        // optimistically.  Stage it back to before, then let Preview apply the
        // durable after snapshot under the global Undo mutation context.
        RestoreSnapshot(before);
        auto commandInfo = info;
        NLS::Editor::UndoEditDesc description;
        description.info = std::move(info);
        description.edit = std::make_unique<UIDocumentContinuousEdit>(std::move(edit), std::move(commandInfo));
        description.mergeStartedAt = mergeStartedAt;
        auto begun = undo->BeginEditSession(std::move(description));
        if (!begun.result.Succeeded() || !begun.session.IsValid())
            return false;

        auto session = begun.session;
        if (!undo->PreviewEditSession(session).Succeeded())
        {
            if (session.IsValid())
                (void)undo->CancelEditSession(session);
            return false;
        }
        if (!undo->CommitEditSession(session).Succeeded())
        {
            if (session.IsValid())
                (void)undo->CancelEditSession(session);
            return false;
        }

        // The service owns dirty tracking for this scope after accepting the command.
        m_state->localDirty = false;
        return true;
    }

    bool UIDocumentDesignerModel::UpdateActiveEdit()
    {
        if (!m_activeTransaction.has_value() || !m_activeTransaction->edit)
            return false;

        auto& edit = *m_activeTransaction->edit;
        const auto after = CaptureSnapshot();
        edit.afterDocument = after.document;
        edit.afterSelection = after.selection;
        edit.afterLocalDirty = after.localDirty;

        if (!m_activeTransaction->session.has_value())
        {
            CancelActiveTransaction();
            return false;
        }
        auto* undo = TryGetUndoService();
        if (undo == nullptr)
        {
            CancelActiveTransaction();
            return false;
        }

        const auto previewed = undo->PreviewEditSession(*m_activeTransaction->session);
        if (!previewed.Succeeded())
        {
            CancelActiveTransaction();
            return false;
        }
        return true;
    }

    void UIDocumentDesignerModel::CancelActiveTransaction()
    {
        if (!m_activeTransaction.has_value())
            return;

        auto active = std::move(*m_activeTransaction);
        m_activeTransaction.reset();
        if (!active.edit)
            return;

        bool cancelledByService = false;
        if (active.session.has_value())
        {
            if (auto* undo = TryGetUndoService())
                cancelledByService = undo->CancelEditSession(*active.session).Succeeded();
        }
        if (cancelledByService)
            return;

        if (const auto target = active.edit->target.lock())
        {
            if (MakeScope(*target) == active.edit->scope)
            {
                RestoreState(
                    *target,
                    active.edit->beforeDocument,
                    active.edit->beforeSelection,
                    active.edit->beforeLocalDirty);
            }
        }
    }

    void UIDocumentDesignerModel::RestoreSnapshot(const DocumentSnapshot& snapshot)
    {
        RestoreState(
            *m_state,
            snapshot.document,
            snapshot.selection,
            snapshot.localDirty);
        m_state->documentRevision = snapshot.documentRevision;
    }

    void UIDocumentDesignerModel::Revalidate()
    {
        RevalidateState(*m_state);
    }
}
