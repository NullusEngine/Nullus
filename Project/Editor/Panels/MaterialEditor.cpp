#include "MaterialEditor.h"

#include "Assets/AssetDocumentEditor.h"
#include "Core/EditorActions.h"
#include "Materials/MaterialGraphView.h"
#include "Panels/AssetView.h"
#include "Rendering/Resources/Shader.h"
#include "Assets/EditorAssetDragPayload.h"
#include "UI/RetainedEditorForm.h"
#include "Inspector/PropertyTypeTraits.h"
#include <Math/Color.h>
#include <Math/Vector4.h>
#include <UI/Core/IdentityScope.h>

#include <array>
#include <chrono>
#include <type_traits>
#include <utility>

namespace NLS::Editor
{
namespace
{
EditorUndoService* UndoService()
{
    return NLS::Core::ServiceLocator::Contains<EditorUndoService>() ? &NLS_SERVICE(EditorUndoService) : nullptr;
}

double Now()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void ShowPreview(const std::shared_ptr<Render::Material>& preview)
{
    if (auto* view = EDITOR_EXEC(GetPanelsManager()).TryGetPanelAs<AssetView>("Asset View"))
    {
        view->SetOwnedMaterial(preview);
        view->Open();
        view->Focus();
    }
}

void History(RetainedEditorForm& form)
{
    auto* undo = UndoService();
    form.Button("undo", "Undo", undo && undo->CanUndo() ? std::function<void()>{[undo] { (void)undo->RequestUndo(); }} : nullptr);
    form.Button("redo", "Redo", undo && undo->CanRedo() ? std::function<void()>{[undo] { (void)undo->RequestRedo(); }} : nullptr);
}

void BuildParameters(RetainedEditorForm& form, MaterialEditingService& service,
    const std::shared_ptr<MaterialEditSession>& session, const std::string& filter)
{
    if (!session->preview || !session->preview->GetShader())
    {
        form.Label("parameters-pending", "Material parameters are waiting for a compiled shader.");
        return;
    }
    const auto schema = session->preview->GetShader()->GetMaterialParameterSchema();
    if (!schema) return;
    for (const auto& parameter : schema->parameters)
    {
        if (!filter.empty() && parameter.name.find(filter) == std::string::npos &&
            parameter.displayName.find(filter) == std::string::npos) continue;
        auto value = parameter.defaultValue;
        if (session->compiled)
        {
            const auto& resolved = session->compiled->resolved;
            if (const auto item = resolved.parameters.find(parameter.name); item != resolved.parameters.end()) value = item->second.GetValue();
            if (parameter.isStatic)
                if (const auto item = resolved.staticParameters.find(parameter.name); item != resolved.staticParameters.end()) value = item->second;
        }
        if (parameter.isStatic)
        {
            const auto& switches = session->document.Asset().staticParameters;
            if (const auto item = switches.find(parameter.name); item != switches.end()) value = item->second;
        }
        for (const auto& item : session->document.Asset().parameters)
            if (item.id == parameter.id || item.name == parameter.name) value = item.GetValue();

        const auto id = "parameter/" + parameter.name;
        const auto label = parameter.displayName.empty() ? parameter.name : parameter.displayName;
        const auto commit = [&service, session, parameter](Render::MaterialParameterValue next) {
            auto& document = session->document;
            if (!document.BeginEdit("Edit " + parameter.name)) return;
            const bool applied = service.SetParameter(*session, parameter, std::move(next));
            if (!document.EndEdit(applied) || !applied)
            {
                session->previewUpdates.clear();
                (void)service.RequestPreview(*session);
                session->error = document.Error();
            }
        };
        auto property = [&](std::string key, std::string title, InspectorPropertyKind kind) {
            auto node = FormProperty(std::move(key), std::move(title), kind);
            if (parameter.range)
            {
                node.metadata.rangeMin = (*parameter.range)[0];
                node.metadata.rangeMax = (*parameter.range)[1];
            }
            return node;
        };
        std::visit([&]<class T>(const T& item) {
            if constexpr (std::is_same_v<T, std::monostate>)
                form.Label(id, label + " (unavailable)");
            else if constexpr (std::is_same_v<T, std::array<float, 4>>)
            {
                if (parameter.color)
                    form.Field(property(id, label, InspectorPropertyKind::Color), Maths::Color(item[0], item[1], item[2], item[3]),
                        [commit](meta::Variant edited, uint64_t) {
                            const auto color = edited.GetValue<Maths::Color>();
                            commit(std::array{color.r, color.g, color.b, color.a});
                        });
                else
                    form.Field(property(id, label, InspectorPropertyKind::Vector4), Maths::Vector4(item[0], item[1], item[2], item[3]),
                        [commit](meta::Variant edited, uint64_t) {
                            const auto vector = edited.GetValue<Maths::Vector4>();
                            commit(std::array{vector.x, vector.y, vector.z, vector.w});
                        });
            }
            else if constexpr (std::is_same_v<T, std::array<float, 16>>)
            {
                for (size_t row = 0; row < 4; ++row)
                {
                    const size_t offset = row * 4;
                    form.Field(property(id + '/' + std::to_string(row), label + " row " + std::to_string(row + 1), InspectorPropertyKind::Vector4),
                        Maths::Vector4(item[offset], item[offset + 1], item[offset + 2], item[offset + 3]),
                        [commit, matrix = item, offset](meta::Variant edited, uint64_t) mutable {
                            const auto vector = edited.GetValue<Maths::Vector4>();
                            matrix[offset] = vector.x;
                            matrix[offset + 1] = vector.y;
                            matrix[offset + 2] = vector.z;
                            matrix[offset + 3] = vector.w;
                            commit(matrix);
                        });
                }
            }
            else
            {
                constexpr auto kind = std::is_same_v<T, bool> ? InspectorPropertyKind::Boolean :
                    std::is_same_v<T, int32_t> ? InspectorPropertyKind::SignedInteger32 :
                    std::is_same_v<T, float> ? InspectorPropertyKind::Float : InspectorPropertyKind::String;
                const auto stringCommit = [commit](meta::Variant edited, uint64_t) {
                    commit(edited.GetValue<T>());
                };
                if (parameter.type == Render::UniformType::UNIFORM_SAMPLER_2D ||
                    parameter.type == Render::UniformType::UNIFORM_SAMPLER_CUBE)
                {
                    form.FieldWithDrop(property(id, label, kind), meta::Variant(item), stringCommit,
                        [](const EditorAssetDragPayload& payload) {
                            const auto artifact = GetEditorAssetDragPayloadArtifactType(payload);
                            return artifact == NLS::Core::ArtifactType::Texture ||
                                artifact == NLS::Core::ArtifactType::Sprite;
                        },
                        [commit](const EditorAssetDragPayload& payload) {
                            commit(GetEditorAssetDragPayloadPath(payload));
                        });
                }
                else
                {
                    form.Field(property(id, label, kind), meta::Variant(item), stringCommit);
                }
            }
        }, value);
        const auto& asset = session->document.Asset();
        if (asset.staticParameters.contains(parameter.name) || std::any_of(asset.parameters.begin(), asset.parameters.end(),
            [&](const auto& entry) { return entry.id == parameter.id || entry.name == parameter.name; }))
            form.Button(id + "/inherit", "Inherit " + label, [&service, session, parameter] {
                (void)service.ClearParameter(*session, parameter.id, parameter.name);
            });
    }
}
}

MaterialEditor::MaterialEditor(const std::string& title, bool opened, std::filesystem::path projectRoot,
    std::filesystem::path engineRoot)
    : UI::Panel({.name = title, .identity = "material-editor", .dock = UI::EPanelDock::Center, .opened = opened}),
      m_service(std::move(projectRoot), std::move(engineRoot), UndoService())
{
}

MaterialEditor::~MaterialEditor() = default;

bool MaterialEditor::OpenDocument(const std::filesystem::path& path)
{
    const bool opened = path.extension() == ".mat" ? static_cast<bool>(m_service.Open(path, m_error)) :
        static_cast<bool>(m_service.OpenSource(path, m_error));
    if (!opened) return false;
    m_active = std::filesystem::absolute(path).lexically_normal().generic_string();
    Open();
    Focus();
    return true;
}

DragVisualMode MaterialEditor::HandleExternalAssetDrag(const EditorAssetDragPayload* payload,
                                                       const Maths::Vector2 localPosition, const bool delivered)
{
    if (payload == nullptr)
    {
        m_dropHoverId.clear();
        return DragVisualMode::None;
    }

    const auto* surface = GetVisualPanel();
    const auto* root = surface ? surface->GetRoot() : nullptr;
    const float contentY = localPosition.y + (root ? root->GetScrollOffset().y : 0.0f);
    const RetainedEditorForm::DropZone* hovered = nullptr;
    for (const auto& zone : m_dropZones)
    {
        if (localPosition.x >= zone.rect.x && localPosition.x < zone.rect.x + zone.rect.width && contentY >= zone.rect.y && contentY < zone.rect.y + zone.rect.height && zone.accepts && zone.accepts(*payload))
        {
            hovered = &zone;
            break;
        }
    }

    m_dropHoverId = hovered != nullptr ? hovered->id : std::string{};
    if (!delivered || hovered == nullptr)
        return hovered != nullptr ? DragVisualMode::Copy : DragVisualMode::None;

    hovered->assign(*payload);
    m_dropHoverId.clear();
    return DragVisualMode::Copy;
}

void MaterialEditor::PrepareContent()
{
    ObserveContent(m_active, m_error, m_filter, m_keyword, m_showGraph, m_dropHoverId);
    if (const auto graph = m_graphViews.find(m_active); m_showGraph && graph != m_graphViews.end())
        ObserveContent(graph->second->SelectedNode(), graph->second->Error());
    if (auto* undo = UndoService())
        ObserveContent(undo->CanUndo(), undo->CanRedo());

    const auto now = Now();
    const auto previewDue = [&](const auto& document, double delay)
    {
        if (m_revisions[m_active] != document.Revision())
        {
            m_revisions[m_active] = document.Revision();
            m_lastChange[m_active] = now;
        }
        return !document.IsEditing() && now - m_lastChange[m_active] >= delay;
    };
    for (const auto& [key, session] : m_service.SourceSessions())
    {
        const auto& document = session->document;
        if (key == m_active && session->preview && previewDue(document, 0.5))
            (void)m_service.PreviewSource(*session);
        ObserveContent(key, document.Revision(), document.IsDirty(), session->error);
    }
    for (const auto& [key, session] : m_service.Sessions())
    {
        const auto& document = session->document;
        if (key == m_active)
        {
            if (m_revisions[m_active] != document.Revision())
                session->failedSource.clear();
            if (previewDue(document, 0.3))
                (void)m_service.RequestPreview(*session);
        }
        ObserveContent(key, document.Revision(), document.IsDirty(), document.IsApplied(), session->error);
        ObserveContent(session->pending.valid(), session->pendingCook.valid(), session->compiled.has_value());
        ObserveContent(session->preview.get(), session->appliedGeneration, session->lastRelease);
    }
}

std::unique_ptr<UI::UIElement> MaterialEditor::BuildContent(float width, float height)
{
    UI::IdentityScopeGuard identity(GetContentIdentity());
    RetainedEditorForm form("material-content/" + m_active, width, height);
    if (!m_error.empty())
        form.Label("editor-error", m_error);
    for (const auto& [key, session] : m_service.Sessions())
    {
        if (session->sourcePreview) continue;
        auto title = session->document.Path().filename().string();
        if (session->document.IsDirty()) title += " *";
        form.Button("document/" + key, std::move(title), [this, key] { m_active = key; }, m_active == key);
    }
    for (const auto& [key, session] : m_service.SourceSessions())
        form.Button("source/" + key, session->document.Path().filename().string() + (session->document.IsDirty() ? " *" : ""),
            [this, key] { m_active = key; }, m_active == key);

    if (const auto source = m_service.SourceSessions().find(m_active); source != m_service.SourceSessions().end())
    {
        const auto session = source->second;
        auto& document = session->document;
        form.Button("save-source", "Save Source", [session] { session->error = session->document.Save() ? std::string{} : session->document.Error(); });
        form.Button("compile-source", "Compile / Preview", [this, session] { m_service.PreviewSource(*session); });
        form.Button("apply-source", "Apply to Scene", [this, session] { m_service.ApplySource(*session); });
        form.Button("save-apply-source", "Save and Apply", [this, session] {
            if (session->document.Save()) m_service.ApplySource(*session);
            else session->error = session->document.Error();
        });
        form.Button("revert-source", "Revert Working", [session] {
            (void)session->document.Apply(session->document.SavedSource(), "Revert material source");
        });
        History(form);
        if (!session->error.empty()) form.Label("source-error", session->error);
        if (session->preview)
        {
            if (!session->preview->error.empty()) form.Label("preview-error", session->preview->error);
            if (session->preview->preview)
                form.Button("view-preview", "Show Live Preview", [preview = session->preview->preview] { ShowPreview(preview); });
        }
        const bool graph = document.Path().extension() != ".shader";
        if (graph)
            form.Button("view-mode", m_showGraph ? "Edit Source JSON" : "Edit Graph", [this] { m_showGraph = !m_showGraph; });
        if (graph && m_showGraph)
        {
            auto& view = m_graphViews[m_active];
            if (!view) view = std::make_unique<MaterialGraphView>();
            form.Add(view->Build(std::shared_ptr<SourcePropertyDocument>(session, &session->document), width - 8, 540), 540);
        }
        else
        {
            auto property = FormProperty("source-text", graph ? "Source JSON" : "ShaderLab / HLSL", InspectorPropertyKind::String);
            property.metadata.multiline = true;
            form.Field(std::move(property), meta::Variant(document.Asset()), [session](meta::Variant value, uint64_t) {
                if (!session->document.Apply(value.GetValue<std::string>(), "Edit material source")) session->error = session->document.Error();
            });
        }
        m_dropZones.clear();
        m_dropHoverId.clear();
        return form.Finish();
    }

    const auto material = m_service.Sessions().find(m_active);
    if (material == m_service.Sessions().end())
    {
        form.Label("material-empty", "Open a material or shader asset from the Asset Browser.");
        m_dropZones.clear();
        m_dropHoverId.clear();
        return form.Finish();
    }
    const auto session = material->second;
    auto& document = session->document;
    const bool compiled = session->compiled && !session->pending.valid();
    form.Button("save", "Save", [this, session] { m_service.Save(*session); });
    form.Button("apply", "Apply to Scene", compiled ? std::function<void()>{[this, session] { m_service.ApplyToScene(*session); }} : nullptr);
    form.Button("save-apply", "Save and Apply", compiled ? std::function<void()>{[this, session] {
        if (m_service.Save(*session)) m_service.ApplyToScene(*session);
    }} : nullptr);
    form.Button("compile", "Compile", [this, session] {
        session->failedSource.clear();
        session->compiled.reset();
        m_service.RequestPreview(*session);
    });
    History(form);
    form.Button("revert", "Revert Working", [session] { (void)session->document.DiscardWorking(); });
    form.Button("publish", "Publish Resources", !session->pendingCook.valid() && document.IsApplied()
        ? std::function<void()>{[this, session] { m_service.PublishResources(*session); }} : nullptr);
    if (!session->lastRelease.empty()) form.Label("release", session->lastRelease.string());
    if (session->preview) form.Button("view", "Show Live Preview", [preview = session->preview] { ShowPreview(preview); });
    if (!session->error.empty()) form.Label("material-error", session->error);
    form.Label("status", std::string(document.IsDirty() ? "Unsaved" : "Saved") + " | " +
        (document.IsApplied() ? "Applied" : "Unapplied") + (session->pending.valid() ? " | Compiling" : ""));

    const auto& asset = document.Asset();
    const auto mutate = [session](std::string title, auto transform) -> PropertyValueCommit {
        return [session, title = std::move(title), transform](meta::Variant value, uint64_t) mutable {
            Render::MaterialAsset candidate;
            candidate.CopyAuthoringStateFrom(session->document.Asset());
            transform(candidate, value);
            if (!session->document.Apply(candidate, title)) session->error = session->document.Error();
        };
    };
    const auto shaderCommit = mutate("Change material shader", [this](auto& candidate, const meta::Variant& value) {
        candidate.parent = {};
        candidate.shader = m_service.ResolveReference(value.GetValue<std::string>());
    });
    form.FieldWithDrop(FormProperty("shader", "Shader asset", InspectorPropertyKind::String), meta::Variant(asset.shader.path),
        shaderCommit,
        [](const EditorAssetDragPayload& payload) {
            return GetEditorAssetDragPayloadArtifactType(payload) == NLS::Core::ArtifactType::Shader;
        },
        [shaderCommit](const EditorAssetDragPayload& payload) {
            shaderCommit(meta::Variant(GetEditorAssetDragPayloadPath(payload)), ~0ull);
        });
    const auto parentCommit = mutate("Change parent material", [this](auto& candidate, const meta::Variant& value) {
        const auto path = value.GetValue<std::string>();
        if (!path.empty()) candidate.shader = {};
        candidate.parent = path.empty() ? Render::MaterialAssetReference{} : m_service.ResolveReference(path, "material:main");
    });
    form.FieldWithDrop(FormProperty("parent", "Parent material", InspectorPropertyKind::String), meta::Variant(asset.parent.path),
        parentCommit,
        [](const EditorAssetDragPayload& payload) {
            return GetEditorAssetDragPayloadArtifactType(payload) == NLS::Core::ArtifactType::Material;
        },
        [parentCommit](const EditorAssetDragPayload& payload) {
            parentCommit(meta::Variant(GetEditorAssetDragPayloadPath(payload)), ~0ull);
        });
    if (session->compiled)
        form.Button("edit-shader", "Edit Shader / Graph", [this, path = session->compiled->resolved.shader.path] {
            OpenDocument(m_service.ResolvePath(path));
        });
    else if (!asset.shader.Empty())
        form.Button("use-shader", "Use Current Shader Dependency", [this, session, path = asset.shader.path] {
            session->workingDependencies.insert("file:" + std::filesystem::absolute(m_service.ResolvePath(path)).lexically_normal().generic_string());
            session->failedSource.clear();
            m_service.RequestPreview(*session);
        });
    form.Field(FormProperty("filter", "Search parameters", InspectorPropertyKind::String), meta::Variant(m_filter),
        [this](meta::Variant value, uint64_t) { m_filter = value.GetValue<std::string>(); });
    BuildParameters(form, m_service, session, m_filter);
    for (const auto& [name, enabled] : asset.staticParameters)
        form.Field(FormProperty("static/" + name, name, InspectorPropertyKind::Boolean), meta::Variant(enabled),
            mutate("Set static switch", [name](auto& candidate, const meta::Variant& value) { candidate.staticParameters[name] = value.GetValue<bool>(); }));
    form.Field(FormProperty("keyword", "New keyword", InspectorPropertyKind::String), meta::Variant(m_keyword),
        [this](meta::Variant value, uint64_t) { m_keyword = value.GetValue<std::string>(); });
    if (!m_keyword.empty()) form.Button("add-keyword", "Add Switch", [this, session] {
        Render::MaterialAsset candidate;
        candidate.CopyAuthoringStateFrom(session->document.Asset());
        candidate.staticParameters[m_keyword] = true;
        if (session->document.Apply(candidate, "Add static switch")) m_keyword.clear();
    });
    if (session->compiled)
        for (const auto& [id, source] : session->compiled->dependencies.sources)
        {
            if (id == "material:" + asset.identity.Key() || id.find("Generated") != std::string::npos) continue;
            form.Field(FormProperty("dependency/" + id, id, InspectorPropertyKind::Boolean), meta::Variant(session->workingDependencies.contains(id)),
                [session, id](meta::Variant value, uint64_t) {
                    if (value.GetValue<bool>()) session->workingDependencies.insert(id);
                    else session->workingDependencies.erase(id);
                    session->compiled.reset();
                    session->failedSource.clear();
                });
        }
    auto budget = FormProperty("budget", "Variant budget", InspectorPropertyKind::SignedInteger32);
    budget.metadata.min = 1;
    budget.metadata.max = 4096;
    form.Field(std::move(budget), meta::Variant(static_cast<int32_t>(session->variantBudget)),
        [session](meta::Variant value, uint64_t) { session->variantBudget = static_cast<size_t>(value.GetValue<int32_t>()); });
    for (const auto& [key, label, fallback] : std::array{
        std::tuple{"doubleSided", "Double sided", false}, std::tuple{"depthWrite", "Write depth", true}})
    {
        const auto setting = asset.renderStateOverrides.find(key);
        const bool value = setting == asset.renderStateOverrides.end() ? fallback : setting->second == "true";
        form.Field(FormProperty(key, label, InspectorPropertyKind::Boolean), meta::Variant(value),
            mutate("Edit material render state", [key](auto& candidate, const meta::Variant& edited) {
                candidate.renderStateOverrides[key] = edited.GetValue<bool>() ? "true" : "false";
            }));
    }
    form.Button("inherit-state", "Inherit Render State", [session] {
        Render::MaterialAsset candidate;
        candidate.CopyAuthoringStateFrom(session->document.Asset());
        candidate.renderStateOverrides.clear();
        (void)session->document.Apply(candidate, "Inherit render state");
    });
    if (session->preview && session->preview->GetShader())
    {
        for (const auto& property : session->preview->GetShader()->GetReflection().properties)
        {
            if (property.kind != Render::ShaderResourceKind::Sampler || property.bindingSpace != 2) continue;
            const auto local = asset.samplerOverrides.find(property.name);
            auto sampler = local == asset.samplerOverrides.end() ? Render::SamplerDesc{} : local->second;
            if (local == asset.samplerOverrides.end())
                if (const auto* inherited = session->preview->GetSamplerOverride(property.name)) sampler = *inherited;
            const auto samplerField = [&]<class T>(const char* name, T Render::SamplerDesc::* member,
                std::initializer_list<const char*> choices = {}) {
                const auto id = "sampler/" + property.name + '/' + name;
                const auto label = property.name + ' ' + name;
                auto field = choices.size() ? FormChoice(id, label, choices) : FormProperty(id, label,
                    std::is_floating_point_v<T> ? InspectorPropertyKind::Float : InspectorPropertyKind::UnsignedInteger32);
                const auto value = choices.size() ? meta::Variant(static_cast<int32_t>(sampler.*member)) : meta::Variant(sampler.*member);
                form.Field(std::move(field), value, mutate("Edit material sampler",
                    [sampler, member, name = property.name](auto& candidate, const meta::Variant& edited) mutable {
                        if constexpr (std::is_enum_v<T>) sampler.*member = static_cast<T>(edited.GetValue<int32_t>());
                        else sampler.*member = edited.GetValue<T>();
                        candidate.samplerOverrides[name] = sampler;
                    }));
            };
            samplerField("Wrap U", &Render::SamplerDesc::wrapU, {"Clamp", "Repeat", "Mirror", "Border"});
            samplerField("Wrap V", &Render::SamplerDesc::wrapV, {"Clamp", "Repeat", "Mirror", "Border"});
            samplerField("Wrap W", &Render::SamplerDesc::wrapW, {"Clamp", "Repeat", "Mirror", "Border"});
            samplerField("Min", &Render::SamplerDesc::minFilter, {"Nearest", "Linear"});
            samplerField("Mag", &Render::SamplerDesc::magFilter, {"Nearest", "Linear"});
            samplerField("Mip", &Render::SamplerDesc::mipFilter, {"Nearest", "Linear"});
            samplerField("Anisotropy", &Render::SamplerDesc::maxAnisotropy);
            samplerField("Mip bias", &Render::SamplerDesc::mipLodBias);
            if (local != asset.samplerOverrides.end()) form.Button("inherit-sampler/" + property.name, "Inherit " + property.name,
                [session, name = property.name] {
                    Render::MaterialAsset candidate;
                    candidate.CopyAuthoringStateFrom(session->document.Asset());
                    candidate.samplerOverrides.erase(name);
                    (void)session->document.Apply(candidate, "Inherit sampler");
                });
        }
    }
    m_dropZones = form.DropZones();
    return form.Finish(m_dropHoverId);
}
}
