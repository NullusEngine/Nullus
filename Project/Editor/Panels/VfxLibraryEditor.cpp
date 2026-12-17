#include "VfxLibraryEditor.h"
#include "Core/Filesystem/FileSystem.h"
#include "Core/Filesystem/FileSystemQuery.h"

#include "Assets/AssetDatabase.h"
#include "Core/Context.h"
#include "UI/RetainedEditorForm.h"
#include <UI/Controls/NodeCanvas.h>
#include <cstdlib>
#include <set>
#include "VFX/Editor/VfxLibraryDocument.h"
#include <Guid.h>
#include <ServiceLocator.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Controls/TextField.h>
#include <Windowing/Dialogs/OpenFileDialog.h>
#include <Windowing/Dialogs/SaveFileDialog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>

namespace NLS::Editor
{
namespace author = NLS::VFX;
struct VfxLibraryEditor::State
{
    EditorUndoService undo;
    VfxLibraryDocument document{&undo};
    std::string version, error;
    std::unique_ptr<Dialogs::OpenFileDialog> open;
    std::unique_ptr<Dialogs::SaveFileDialog> save;
    std::filesystem::path pendingPath;
    std::optional<author::AssetKind> pendingKind;
    bool prompt = false;
    bool waitingToApply = false;
    bool pendingReadOnly = false;
    bool showSource = false;
    std::string sourceDraft;
    uint64_t draftRevision = 0;
    author::SourceLibrary library;
    NLS::VFX::NodeId selectedNode = 0;
    UI::NodeCanvas graphCanvas;
    bool graphCanvasInitialized = false;
    std::vector<std::pair<std::string, std::string>> graphLinkPins;
    int32_t operation = 0;
};

VfxLibraryEditor::VfxLibraryEditor(const std::string& title, bool opened)
    : UI::Panel({.name = title, .identity = "vfx-library", .dock = UI::EPanelDock::Center, .opened = opened}),
      m_state(std::make_unique<State>())
{
}

VfxLibraryEditor::~VfxLibraryEditor() = default;


void VfxLibraryEditor::ApplyPending()
{
    MarkContentDirty();
    if (m_state->pendingKind) m_state->document.New(*m_state->pendingKind,*m_state->pendingKind == author::AssetKind::Emitter ? "Emitter" : "VFX Script");
    else if (!m_state->pendingPath.empty() && !m_state->document.Load(m_state->pendingPath,m_state->pendingReadOnly)) m_state->error = m_state->document.Error();
    m_state->prompt = false; m_state->pendingKind.reset(); m_state->pendingPath.clear(); m_state->pendingReadOnly = false; m_state->version.clear(); m_state->waitingToApply = false;
}
bool VfxLibraryEditor::OpenDocument(const std::filesystem::path& path)
{
    m_state->pendingPath = path; m_state->pendingKind.reset();
    m_state->pendingReadOnly = false;
    if (NLS::Core::ServiceLocator::Contains<Context>())
        m_state->pendingReadOnly = author::IsPathWithin(path,NLS::Core::ServiceLocator::Get<Context>().engineAssetsPath);
    const bool untouched = m_state->document.Path().empty() && m_state->document.Revision() == 1;
    if (m_state->document.IsDirty() && !untouched) m_state->prompt = true; else ApplyPending();
    Open(); Focus(); return true;
}
void VfxLibraryEditor::Save()
{
    if (m_state->document.Path().empty())
    {
        if (!m_state->save)
        {
            const bool emitter = m_state->document.Asset().kind == author::AssetKind::Emitter;
            m_state->save = std::make_unique<NLS::Dialogs::SaveFileDialog>("Save VFX Library Asset",emitter ? "Emitter.vfxemitter" : "Script.vfxscript",
                std::vector<std::string>{"VFX Library Asset",emitter ? "*.vfxemitter" : "*.vfxscript"},true);
        }
        return;
    }
    if (!m_state->document.Save()) m_state->error = m_state->document.Error();
    else { Publish(); if (m_state->waitingToApply) ApplyPending(); }
}
void VfxLibraryEditor::Publish()
{
    if (!NLS::Core::ServiceLocator::Contains<Context>()) return;
    const auto& context = NLS::Core::ServiceLocator::Get<Context>();
    const auto path = std::filesystem::absolute(m_state->document.Path()).lexically_normal();
    const auto relative = path.lexically_relative(std::filesystem::absolute(context.projectAssetsPath).lexically_normal());
    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") return;
    const auto roots = MakeProjectEditorAssetRoots(std::filesystem::path(context.projectPath));
    NLS::Core::AssetDiagnostics diagnostics;
    const auto mode = AssetDatabaseAccessMode::Editor;
    const auto assetPath = ToEditorAssetPath(roots, path);
    if (!AssetDatabase::Refresh(roots, mode, &diagnostics) || !AssetDatabase::ImportAsset(assetPath, roots, mode, &diagnostics))
    {
        m_state->error = "The source was saved but could not be imported.";
        if (!diagnostics.empty())
            m_state->error += "\n" + diagnostics.back().message;
    }
}
void VfxLibraryEditor::DuplicateToProject()
{
    auto& state = *m_state;
    if (!NLS::Core::ServiceLocator::Contains<Context>()) { state.error = "Open a project before duplicating engine content."; return; }
    const auto& asset = state.document.Asset();
    if (asset.kind != author::AssetKind::Module) { state.error = "Only module scripts can be duplicated into a project."; return; }
    auto copy = author::DuplicateScript(asset.script);
    const bool editable = std::any_of(copy->versions.begin(),copy->versions.end(),[](const auto& version) { return !version.graph.nodes.empty(); });
    if (!editable) { state.error = "This engine module has no graph; it cannot be duplicated into an editable script yet."; return; }
    const auto& context = NLS::Core::ServiceLocator::Get<Context>();
    const std::filesystem::path directory = std::filesystem::path(context.projectAssetsPath)/"VFX"/"Modules";
    (void)NLS::Core::GetFileSystem().CreatePath(directory.string(), nullptr);
    const auto sanitize = [](std::string value)
    {
        for (auto& character : value)
            if (!std::isalnum(static_cast<unsigned char>(character)) && character != ' ' && character != '-' && character != '_')
                character = '_';
        return value;
    };
    auto path = directory/(sanitize(copy->name)+".vfxscript");
    for (int suffix = 2; NLS::Core::FilesystemQuery::Exists(path).value; ++suffix)
        path = directory/(sanitize(copy->name)+" "+std::to_string(suffix)+".vfxscript");
    std::string error;
    if (!author::SaveScript(path,*copy,error)) { state.error = error; return; }
    state.error.clear();
    OpenDocument(path);
}
bool VfxLibraryEditor::ExecuteCommand(const std::string& id)
{
    auto& state = *m_state;
    if (id == "save") { Save(); return true; }
    if (id == "undo") { state.document.EndEdit(); return state.undo.RequestUndo().Succeeded(); }
    if (id == "redo") { state.document.EndEdit(); return state.undo.RequestRedo().Succeeded(); }
    if (id == "cancel" && state.document.IsEditing()) { state.document.EndEdit(false); return true; }
    return false;
}

void VfxLibraryEditor::PrepareContent()
{
    auto& state = *m_state;
    if (state.open && state.open->Ready(0))
    {
        const auto paths = state.open->Result();
        state.open.reset();
        if (!paths.empty()) OpenDocument(paths.front());
    }
    if (state.save && state.save->Ready(0))
    {
        auto path = std::filesystem::path(state.save->Result());
        state.save.reset();
        if (path.empty()) state.waitingToApply = false;
        else
        {
            if (path.extension().empty())
                path += state.document.Asset().kind == author::AssetKind::Emitter ? ".vfxemitter" : ".vfxscript";
            if (!state.document.Save(path)) state.error = state.document.Error();
            else
            {
                Publish();
                if (state.waitingToApply) ApplyPending();
            }
        }
    }

    ObserveContent(state.document.Revision(), state.document.Path(), state.document.IsDirty(), state.document.IsReadOnly());
    ObserveContent(state.undo.CanUndo(), state.undo.CanRedo(), state.version, state.error, state.prompt);
    ObserveContent(state.showSource, state.operation, state.selectedNode);
}

std::unique_ptr<UI::UIElement> VfxLibraryEditor::BuildContent(float width, float height)
{
    auto& state = *m_state;
    UI::IdentityScopeGuard identity(GetContentIdentity());
    RetainedEditorForm form("vfx-library", width, height);
    if (!state.error.empty()) form.Label("error", state.error);
    if (state.prompt)
    {
        form.Label("change-document", "Save changes to the current library asset?");
        form.Button("save-continue", "Save and Continue", [this] {
            m_state->waitingToApply = true;
            Save();
        });
        form.Button("discard-continue", "Discard and Continue", [this] { ApplyPending(); });
        form.Button("cancel-change", "Cancel", [this] {
            m_state->pendingKind.reset();
            m_state->pendingPath.clear();
            m_state->pendingReadOnly = m_state->waitingToApply = m_state->prompt = false;
        });
        return form.Finish();
    }
    constexpr std::array kinds{std::pair{author::AssetKind::Module, "Module"},
        std::pair{author::AssetKind::Function, "Function"}, std::pair{author::AssetKind::DynamicInput, "Dynamic Input"},
        std::pair{author::AssetKind::Emitter, "Emitter"}};
    for (const auto& [kind, name] : kinds)
        form.Button(std::string("new/") + name, std::string("New ") + name, [this, kind] {
            auto& state = *m_state;
            state.pendingKind = kind;
            state.pendingPath.clear();
            if (state.document.IsDirty() && (!state.document.Path().empty() || state.document.Revision() > 1)) state.prompt = true;
            else ApplyPending();
        });
    form.Button("open", "Open", [this] {
        if (!m_state->open) m_state->open = std::make_unique<Dialogs::OpenFileDialog>("Open VFX Library Asset", "",
            std::vector<std::string>{"VFX Library Asset", "*.vfxscript *.vfxemitter"});
    });
    const bool readOnly = state.document.IsReadOnly();
    if (readOnly)
    {
        form.Label("read-only", "Engine content (read-only)");
        form.Button("duplicate", "Duplicate to Project", [this] { DuplicateToProject(); });
    }
    else
    {
        form.Button("save", "Save", [this] { Save(); });
        form.Button("undo", "Undo", state.undo.CanUndo() ? std::function<void()>{[this] { (void)ExecuteCommand("undo"); }} : nullptr);
        form.Button("redo", "Redo", state.undo.CanRedo() ? std::function<void()>{[this] { (void)ExecuteCommand("redo"); }} : nullptr);
    }
    form.Button("refresh", "Refresh Library", [this] {
        if (!Core::ServiceLocator::Contains<Context>()) return;
        const auto& context = NLS_SERVICE(Context);
        const std::array roots{std::filesystem::path(context.projectAssetsPath), std::filesystem::path(context.engineAssetsPath)};
        if (m_state->library.Refresh(roots, m_state->error)) m_state->error.clear();
        MarkContentDirty();
    });
    const auto& asset = state.document.Asset();
    const bool emitter = asset.kind == author::AssetKind::Emitter;
    form.Label("asset", asset.Name() + (state.document.IsDirty() ? " *" : ""));
    const auto apply = [this](const char* title, auto change) {
        LibraryAsset candidate;
        candidate.CopyAuthoringStateFrom(m_state->document.Asset());
        if (!change(candidate)) return;
        m_state->error = m_state->document.Apply(candidate, title) ? std::string{} : m_state->document.Error();
    };
    if (readOnly) return form.Finish();
    form.Field(FormProperty("name", "Name", InspectorPropertyKind::String), meta::Variant(asset.Name()),
        [apply, emitter](meta::Variant edited, uint64_t) {
            apply("Rename VFX library asset", [&](LibraryAsset& candidate) {
                (emitter ? candidate.emitter.name : candidate.script.name) = edited.GetValue<std::string>();
                return true;
            });
        });
    const auto versions = [&]<class Source>(const Source& source, Source LibraryAsset::* member) {
        if (!author::SelectVersion(source, state.version)) state.version = source.exposedVersion;
        auto choices = FormProperty("version", "Version", InspectorPropertyKind::Choice);
        for (const auto& version : source.versions)
            choices.choices.push_back({version.id, std::to_string(version.major) + "." + std::to_string(version.minor)});
        form.Field(std::move(choices), meta::Variant(state.version), [this](meta::Variant value, uint64_t) {
            m_state->version = value.GetValue<std::string>();
        });
        form.Button("new-version", "New Version", [apply, this, member] {
            apply("Add VFX library version", [&](LibraryAsset& candidate) {
                auto& asset = candidate.*member;
                const auto* selected = author::SelectVersion(asset, m_state->version);
                if (!selected) return false;
                auto copy = *selected;
                copy.id = Guid::New().ToString();
                if constexpr (std::is_same_v<Source, author::ScriptAsset>) copy.graph.id = Guid::New().ToString();
                do { ++copy.minor; } while (std::any_of(asset.versions.begin(), asset.versions.end(), [&](const auto& item) {
                    return item.major == copy.major && item.minor == copy.minor;
                }));
                m_state->version = copy.id;
                asset.versions.push_back(std::move(copy));
                return true;
            });
        });
        form.Button("expose", "Expose Version", [apply, this, member] {
            apply("Expose VFX library version", [&](LibraryAsset& candidate) {
                (candidate.*member).exposedVersion = m_state->version;
                return true;
            });
        });
    };
    if (emitter) versions(asset.emitter, &LibraryAsset::emitter);
    else versions(asset.script, &LibraryAsset::script);
    form.Button("source-mode", state.showSource ? "Hide Source" : "Edit Source", [this] { m_state->showSource = !m_state->showSource; });
    if (state.showSource)
    {
        if (state.draftRevision != state.document.Revision())
        {
            state.sourceDraft = SerializeLibraryAsset(asset);
            state.draftRevision = state.document.Revision();
        }
        auto text = std::make_unique<UI::TextField>("source-json");
        UI::TextFieldOptions options;
        options.commitMode = UI::ETextFieldCommitMode::MultiLine;
        text->Synchronize(state.sourceDraft, options);
        text->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
            m_state->sourceDraft = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        });
        form.Add(std::move(text), 340);
        form.Button("apply-source", "Apply Source Edit", [apply, this] {
            apply("Edit VFX library source", [this](LibraryAsset& candidate) {
                return DeserializeLibraryAsset(m_state->sourceDraft, candidate, m_state->error);
            });
        });
        return form.Finish();
    }
    if (emitter)
    {
        const auto* version = author::SelectVersion(asset.emitter, state.version);
        if (!version) return form.Finish();
        auto parent = FormProperty("parent", "Parent emitter", InspectorPropertyKind::Choice);
        parent.choices.push_back({{}, "None", {}, true, meta::Variant(std::string{})});
        for (const auto& [id, candidate] : state.library.Emitters())
            if (id != asset.emitter.id) parent.choices.push_back({id, candidate->name});
        form.Field(std::move(parent), meta::Variant(version->emitter.parent.asset), [this, apply](meta::Variant value, uint64_t) {
            apply("Set emitter parent", [&](LibraryAsset& candidate) {
                const auto selected = std::find_if(candidate.emitter.versions.begin(), candidate.emitter.versions.end(),
                    [this](const auto& entry) { return entry.id == m_state->version; });
                if (selected == candidate.emitter.versions.end()) return false;
                auto& emitter = selected->emitter;
                const auto* parent = m_state->library.EmitterAsset(value.GetValue<std::string>());
                emitter.parent = parent ? author::VersionReference{parent->id, parent->exposedVersion} : author::VersionReference{};
                if (parent) emitter.stacks.clear();
                emitter.overrides.clear();
                emitter.stackOverrides.clear();
                return true;
            });
        });
        form.Field(FormChoice("target", "Simulation target", {"CPU", "GPU"}), meta::Variant(int32_t(version->emitter.settings.target)),
            [this, apply](meta::Variant edited, uint64_t) {
                apply("Change emitter simulation target", [&](LibraryAsset& candidate) {
                    const auto selected = std::find_if(candidate.emitter.versions.begin(), candidate.emitter.versions.end(),
                        [this](const auto& entry) { return entry.id == m_state->version; });
                    if (selected == candidate.emitter.versions.end()) return false;
                    auto& emitter = selected->emitter;
                    emitter.settings.target = author::SimulationTarget(edited.GetValue<int32_t>());
                    if (!emitter.parent.Empty() && std::find(emitter.settingsOverrides.begin(), emitter.settingsOverrides.end(), "target") == emitter.settingsOverrides.end())
                        emitter.settingsOverrides.emplace_back("target");
                    return true;
                });
            });
        for (const auto& stack : version->emitter.stacks)
        {
            form.Label("stack/" + stack.id, stack.name);
            for (const auto& module : stack.modules)
                form.Field(FormProperty("module/" + module.id, module.script, InspectorPropertyKind::Boolean), meta::Variant(module.enabled),
                    [this, apply, stackId = stack.id, moduleId = module.id](meta::Variant edited, uint64_t) {
                        apply("Toggle emitter module", [&](LibraryAsset& candidate) {
                            for (auto& version : candidate.emitter.versions) if (version.id == m_state->version)
                                for (auto& stack : version.emitter.stacks) if (stack.id == stackId)
                                    for (auto& module : stack.modules) if (module.id == moduleId)
                                    { module.enabled = edited.GetValue<bool>(); return true; }
                            return false;
                        });
                    });
        }
        return form.Finish();
    }

    form.Field(FormProperty("category", "Category", InspectorPropertyKind::String), meta::Variant(asset.script.category),
        [apply](meta::Variant value, uint64_t) {
            apply("Change VFX script category", [&](LibraryAsset& candidate) { candidate.script.category = value.GetValue<std::string>(); return true; });
        });
    using Script = author::ScriptAsset;
    for (const auto& [id, title, member] : std::array{std::tuple{"visible", "Visible in Library", &Script::visible},
        std::tuple{"suggested", "Suggested", &Script::suggested}, std::tuple{"deprecated", "Deprecated", &Script::deprecated}})
        form.Field(FormProperty(id, title, InspectorPropertyKind::Boolean), meta::Variant(asset.script.*member),
            [apply, member](meta::Variant value, uint64_t) {
                apply("Edit VFX script metadata", [&](LibraryAsset& candidate) { candidate.script.*member = value.GetValue<bool>(); return true; });
            });
    const auto* version = author::SelectVersion(asset.script, state.version);
    if (!version) return form.Finish();
    const auto graphEdit = [this, apply](const char* title, auto edit) {
        apply(title, [&](LibraryAsset& candidate) {
            auto& versions = candidate.script.versions;
            auto selected = std::find_if(versions.begin(), versions.end(), [this](const auto& item) { return item.id == m_state->version; });
            return selected != versions.end() && edit(*selected);
        });
    };
    auto operations = FormProperty("operation", "Operation", InspectorPropertyKind::Choice);
    for (int32_t i = 0; i <= static_cast<int32_t>(author::Operation::DataInterfaceCall); ++i)
        operations.choices.push_back({{}, author::OperationName(author::Operation(i)), {}, true, meta::Variant(i)});
    form.Field(std::move(operations), meta::Variant(state.operation), [this](meta::Variant value, uint64_t) {
        m_state->operation = value.GetValue<int32_t>();
    });
    form.Button("add-node", "Add Script Node", [this, graphEdit] {
        graphEdit("Add VFX script node", [this](author::ScriptVersion& version) {
            const auto operation = author::Operation(m_state->operation);
            m_state->selectedNode = author::AddNode(version.graph, operation);
            if (operation == author::Operation::WriteAttribute)
                if (auto* node = author::FindNode(version.graph, m_state->selectedNode))
                    node->name = m_state->document.Asset().kind == author::AssetKind::Module ? "Particles.Size" : "Output";
            return m_state->selectedNode != 0;
        });
    });
    const std::string outputNodeId = "__output";
    std::vector<UI::NodeCanvasNode> canvasNodes;
    float rightMost = 0.0f;
    size_t outputWriter = 0u;
    for (const auto& node : version->graph.nodes)
    {
        UI::NodeCanvasNode view;
        view.id = std::to_string(node.id);
        view.title = node.name.empty() ? std::string(author::OperationName(node.operation)) + " #" + std::to_string(node.id) : node.name;
        view.position = { node.position[0], node.position[1] };
        for (size_t input = 0u; input < node.inputs.size(); ++input)
            view.inputs.push_back({ "in" + std::to_string(input), "In " + std::to_string(input + 1) });
        view.outputs.push_back({ "out", "Out" });
        view.accent = node.operation == author::Operation::WriteAttribute
            ? Maths::Color{ 0.85f, 0.65f, 0.30f, 1.0f } : Maths::Color{ 0.35f, 0.55f, 0.85f, 1.0f };
        if (node.operation == author::Operation::WriteAttribute && outputWriter == 0u) outputWriter = node.id;
        canvasNodes.push_back(std::move(view));
        rightMost = (std::max)(rightMost, node.position[0] + 200.0f);
    }
    UI::NodeCanvasNode outputView;
    outputView.id = outputNodeId;
    outputView.title = "Graph Output";
    outputView.position = { rightMost + 260.0f, 40.0f };
    outputView.size = { 190.0f, 80.0f };
    outputView.accent = { 0.85f, 0.65f, 0.30f, 1.0f };
    outputView.inputs.push_back({ "Result", "Result" });
    canvasNodes.push_back(std::move(outputView));

    std::vector<UI::NodeCanvasLink> canvasLinks;
    m_state->graphLinkPins.clear();
    for (const auto& node : version->graph.nodes)
        for (size_t input = 0u; input < node.inputs.size(); ++input)
            if (node.inputs[input])
            {
                canvasLinks.push_back({ std::to_string(node.inputs[input]), "out", std::to_string(node.id),
                    "in" + std::to_string(input) });
                m_state->graphLinkPins.emplace_back(std::to_string(node.id), "in" + std::to_string(input));
            }
    if (outputWriter != 0u)
    {
        canvasLinks.push_back({ std::to_string(outputWriter), "out", outputNodeId, "Result" });
        m_state->graphLinkPins.emplace_back(outputNodeId, "Result");
    }

    m_state->graphCanvas.SetGraph(std::move(canvasNodes), std::move(canvasLinks));
    const float graphHeight = 340.0f;
    UI::NodeCanvasCallbacks graphCallbacks;
    graphCallbacks.onNodeSelected = [this, outputWriter, outputNodeId](const std::string& id) {
        m_state->selectedNode = id == outputNodeId ? outputWriter :
            static_cast<author::NodeId>(std::strtoull(id.c_str(), nullptr, 10));
    };
    graphCallbacks.onNodeMoved = [graphEdit, outputNodeId](const std::string& id, const Maths::Vector2 position) {
        if (id == outputNodeId) return;
        const auto nodeId = static_cast<author::NodeId>(std::strtoull(id.c_str(), nullptr, 10));
        graphEdit("Move VFX script node", [&](author::ScriptVersion& version) {
            auto* node = author::FindNode(version.graph, nodeId);
            if (!node) return false;
            node->position = { position.x, position.y };
            return true;
        });
    };
    graphCallbacks.onLinkCreated = [graphEdit, outputNodeId, graph = version->graph](const UI::NodeCanvasLink& link) {
        if (link.toNode == outputNodeId) return;
        const auto source = static_cast<author::NodeId>(std::strtoull(link.fromNode.c_str(), nullptr, 10));
        const auto destination = static_cast<author::NodeId>(std::strtoull(link.toNode.c_str(), nullptr, 10));
        if (link.toPort.rfind("in", 0) != 0) return;
        const size_t index = static_cast<size_t>(std::strtoull(link.toPort.c_str() + 2, nullptr, 10));
        graphEdit("Connect VFX script input", [&](author::ScriptVersion& version) {
            auto* node = author::FindNode(version.graph, destination);
            if (!node || index >= node->inputs.size()) return false;
            if (source && author::FindNode(version.graph, source) == nullptr) return false;
            std::set<author::NodeId> visited;
            std::vector<author::NodeId> pending{ source };
            while (!pending.empty())
            {
                const auto current = pending.back();
                pending.pop_back();
                if (current == destination) return false;
                if (!current || !visited.insert(current).second) continue;
                if (const auto* sourceNode = author::FindNode(version.graph, current))
                    pending.insert(pending.end(), sourceNode->inputs.begin(), sourceNode->inputs.end());
            }
            node->inputs[index] = source;
            return true;
        });
    };
    graphCallbacks.onLinkDeleted = [this, graphEdit, outputNodeId](const size_t index) {
        if (index >= m_state->graphLinkPins.size()) return;
        const auto& [destination, port] = m_state->graphLinkPins[index];
        if (destination == outputNodeId) return;
        if (port.rfind("in", 0) != 0) return;
        const auto nodeId = static_cast<author::NodeId>(std::strtoull(destination.c_str(), nullptr, 10));
        const size_t input = static_cast<size_t>(std::strtoull(port.c_str() + 2, nullptr, 10));
        graphEdit("Disconnect VFX script input", [&](author::ScriptVersion& version) {
            auto* node = author::FindNode(version.graph, nodeId);
            if (!node || input >= node->inputs.size()) return false;
            node->inputs[input] = 0;
            return true;
        });
    };
    if (!m_state->graphCanvasInitialized)
    {
        m_state->graphCanvas.FitToContent({ (std::max)(width - 8.0f, 1.0f), graphHeight });
        m_state->graphCanvasInitialized = true;
    }
    auto graphElement = m_state->graphCanvas.Build({(std::max)(width - 8.0f, 1.0f), graphHeight}, graphCallbacks);
    form.Add(std::move(graphElement), graphHeight);

    if (const auto* node = author::FindNode(version->graph, state.selectedNode))
    {
        const auto id = node->id;
        form.Field(FormProperty("node-name", "Node name", InspectorPropertyKind::String), meta::Variant(node->name),
            [graphEdit, id](meta::Variant value, uint64_t) {
                graphEdit("Edit VFX node name", [&](author::ScriptVersion& version) {
                    auto* node = author::FindNode(version.graph, id);
                    if (!node) return false;
                    node->name = value.GetValue<std::string>();
                    return true;
                });
            });
    }
    return form.Finish();
}
}
