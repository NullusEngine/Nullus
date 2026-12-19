#include "AnimationWorkbench.h"

#include "Animation/AnimationDocument.h"
#include "Animation/AnimationPreview.h"
#include "Core/EditorActions.h"
#include "Core/Editor.h"
#include "UI/RetainedEditorForm.h"
#include <UI/Controls/NodeCanvas.h>
#include <UI/Controls/NumericFields.h>
#include <cstdlib>
#include <AnimationCompiler/AnimationSourceCompiler.h>
#include <Assets/SerializedFile.h>
#include <fstream>
#include <UI/Core/IdentityScope.h>

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <type_traits>

namespace NLS::Editor
{
using namespace Animation;

namespace
{
constexpr std::array nodeNames{"Reference Pose", "Sequence Player", "Sequence Evaluator", "BlendSpace Player",
    "Blend", "Multi Blend", "Layered Blend", "Additive", "State Machine", "Save Cached Pose", "Use Cached Pose", "Output Pose"};

EditorUndoService* UndoService()
{
    return NLS::Core::ServiceLocator::Contains<EditorUndoService>() ? &NLS_SERVICE(EditorUndoService) : nullptr;
}

template<class T>
uint64_t NextId(const std::vector<T>& values)
{
    uint64_t id = 1;
    for (const auto& value : values) id = std::max(id, value.id + 1);
    return id;
}

template<class T>
constexpr InspectorPropertyKind Kind()
{
    if constexpr (std::is_same_v<T, std::string>) return InspectorPropertyKind::String;
    else if constexpr (std::is_same_v<T, bool>) return InspectorPropertyKind::Boolean;
    else if constexpr (std::is_same_v<T, float>) return InspectorPropertyKind::Float;
    else if constexpr (std::is_same_v<T, double>) return InspectorPropertyKind::Double;
    else if constexpr (std::is_same_v<T, uint64_t>) return InspectorPropertyKind::UnsignedInteger64;
    else if constexpr (std::is_same_v<T, uint32_t>) return InspectorPropertyKind::UnsignedInteger32;
    else return InspectorPropertyKind::SignedInteger32;
}

bool CreatesCycle(const GraphAsset& graph, uint64_t source, uint64_t destination)
{
    std::vector<uint64_t> pending{source};
    std::set<uint64_t> visited;
    while (!pending.empty())
    {
        const auto id = pending.back();
        pending.pop_back();
        if (!id || !visited.insert(id).second) continue;
        if (id == destination) return true;
        const auto node = std::find_if(graph.nodes.begin(), graph.nodes.end(), [id](const Node& value) { return value.id == id; });
        if (node != graph.nodes.end()) pending.insert(pending.end(), node->inputs.begin(), node->inputs.end());
    }
    return false;
}
}

struct AnimationWorkbench::State
{
    struct Session
    {
        AnimationDocument document{UndoService()};
        AnimationCompiler::SourceCompileResult compiled;
        std::string savePath;
        uint64_t selected = 0;
        int32_t newNode = 1;
    };

    std::filesystem::path root;
    AnimationPreview* preview = nullptr;
    Core::ImportedAssetDB database;
    bool databaseLoaded = false;
    std::map<std::string, std::shared_ptr<Session>> sessions;
    std::string active;
    std::string error;
    std::string openPath;
    std::string previewPath;
    std::string pendingClose;
    bool paused = true;
    bool loop = true;
    bool showSource = false;
    bool showSkeleton = false;
    bool showRuntimeDebug = false;
    float speed = 1.0f;
    size_t clip = 0;
    std::shared_ptr<std::vector<NotifyEvent>> events = std::make_shared<std::vector<NotifyEvent>>();
    UI::NodeCanvas m_graphCanvas;
    bool m_graphCanvasInitialized = false;
    std::vector<std::pair<std::string, std::string>> m_graphLinkPins;

    void BindPreviewEvents()
    {
        if (auto* animator = preview->Animator())
        {
            animator->SetLooping(loop);
            animator->SetPlaybackSpeed(speed);
            animator->Pause(paused);
            animator->NotifyEvent.AddListener([weak = std::weak_ptr(events)](const auto& event) {
                if (auto log = weak.lock())
                {
                    log->push_back(event);
                    if (log->size() > 128) log->erase(log->begin());
                }
            });
        }
    }

    void Refresh() { database.Load(root / "Library" / "ArtifactDB"); }

    bool Compile(Session& session)
    {
        Refresh();
        AnimationCompiler::SourceCompileResult result;
        const auto& document = session.document.State();
        if (!AnimationCompiler::CompileSource(root, database, "editor", document.path, document.source, result, error)) return false;
        if (result.program)
        {
            AnimationInstance validation;
            if (!validation.SetProgram(result.program, error)) return false;
        }
        session.compiled = std::move(result);
        error.clear();
        return true;
    }

    void CompilePreview(Session& session)
    {
        if (!Compile(session)) return;
        if (session.compiled.program) { preview->SetProgram(session.compiled.program, error); return; }
        if (!session.compiled.model) return;
        auto existing = preview->Model();
        if (existing && !existing->meshes.empty() && existing->skeleton.Signature() == session.compiled.model->skeleton.Signature())
        {
            auto model = std::make_shared<Model>(*existing);
            model->clips = session.compiled.model->clips;
            preview->SetModel(std::move(model));
        }
        else preview->SetModel(session.compiled.model);
        paused = true;
        clip = 0;
        BindPreviewEvents();
    }

    void Apply(Session& session)
    {
        if (!Compile(session)) return;
        const auto meta = Core::AssetMeta::Load(Core::GetAssetMetaPath(session.document.State().path));
        if (!meta) { error = "Save this animation document before applying it to scene instances"; return; }
        auto program = session.compiled.program;
        if (program) session.document.MarkApplied(program->dependencySnapshot);
        else if (session.compiled.model && !session.compiled.model->clips.empty())
        {
            AnimationInstance instance;
            const auto& model = *session.compiled.model;
            if (!instance.PlayClip(std::make_shared<Skeleton>(model.skeleton), std::make_shared<Clip>(model.clips.front()), error)) return;
            program = instance.Program();
            session.document.MarkApplied(Core::ComputeSerializedFilePayloadHash(session.compiled.payload.payload.data(), session.compiled.payload.payload.size()));
        }
        if (!program) return;
        Engine::AnimatorComponent::PublishAppliedProgram(meta->id.ToString(), program);
        if (preview->Animator()) preview->SetProgram(program, error);
    }

    void New(Asset asset, std::string_view extension)
    {
        auto session = std::make_shared<Session>();
        const auto key = Guid::New().ToString();
        session->savePath = (root / "Assets" / ("Animation-" + key.substr(0, 8) + std::string(extension))).string();
        session->document.New(std::move(asset), session->savePath);
        active = key;
        sessions.emplace(key, std::move(session));
    }

    template<class A, class Edit>
    PropertyValueCommit UpdateAsset(const std::shared_ptr<Session>& session, std::string label, Edit edit)
    {
        return [this, session, label = std::move(label), edit](meta::Variant value, uint64_t) {
            Asset candidate;
            if (!session->document.Clone(candidate)) { error = session->document.Error(); return; }
            auto* asset = GetAnimationAsset<A>(candidate);
            if (!asset || !edit(*asset, value)) return;
            if (!session->document.Edit(std::move(candidate), label)) error = session->document.Error();
            else error.clear();
        };
    }

    template<class A, class T>
    void Field(RetainedEditorForm& form, const std::shared_ptr<Session>& session, const char* label, const A& asset, T A::* member)
    {
        form.Field(FormProperty(label, label, Kind<T>()), meta::Variant(asset.*member), UpdateAsset<A>(session, label,
            [member](A& current, const meta::Variant& value) { current.*member = value.GetValue<T>(); return true; }));
    }

    template<class A>
    void Reference(RetainedEditorForm& form, const std::shared_ptr<Session>& session, const char* label,
        const A& asset, std::string A::* member, Core::ArtifactType type)
    {
        Field(form, session, label, asset, member);
        auto choices = FormProperty(std::string(label) + "/assets", std::string("Choose ") + label, InspectorPropertyKind::Choice);
        for (const auto& record : database.GetRecords())
            if (record.artifactType == type)
                choices.choices.push_back({record.sourceAssetId.ToString() + "#" + record.subAssetKey, record.displayName});
        if (!choices.choices.empty()) form.Field(std::move(choices), meta::Variant(asset.*member), UpdateAsset<A>(session, label,
            [member](A& current, const meta::Variant& value) { current.*member = value.GetValue<std::string>(); return true; }));
    }

    void BuildGraph(RetainedEditorForm& form, const std::shared_ptr<Session>& session, const GraphAsset& graph, const float width)
    {
        Reference(form, session, "Skeleton", graph, &GraphAsset::skeleton, Core::ArtifactType::Skeleton);
        auto kinds = FormProperty("new-node-kind", "New node kind", InspectorPropertyKind::Choice);
        for (size_t i = 0; i < nodeNames.size(); ++i) kinds.choices.push_back({{}, nodeNames[i], {}, true, meta::Variant(int32_t(i))});
        form.Field(std::move(kinds), meta::Variant(session->newNode), [session](meta::Variant value, uint64_t) {
            session->newNode = value.GetValue<int32_t>();
        });
        form.Button("add-node", "Add Node", [session, apply = UpdateAsset<GraphAsset>(session, "Add animation node",
            [session](GraphAsset& current, const meta::Variant&) {
                const auto kind = static_cast<size_t>(session->newNode);
                if (kind >= nodeNames.size()) return false;
                Node node;
                node.id = NextId(current.nodes);
                node.kind = static_cast<NodeKind>(kind);
                node.name = nodeNames[kind];
                switch (node.kind)
                {
                case NodeKind::Blend: case NodeKind::LayeredBlend: case NodeKind::Additive: node.inputs.resize(2); break;
                case NodeKind::OutputPose: case NodeKind::SaveCachedPose: case NodeKind::UseCachedPose: node.inputs.resize(1); break;
                default: break;
                }
                session->selected = node.id;
                current.nodes.push_back(std::move(node));
                return true;
            })] { apply({}, ~0ull); });
        const std::string outputNodeId = "__output";
        std::vector<UI::NodeCanvasNode> canvasNodes;
        float rightMost = 0.0f;
        for (const auto& node : graph.nodes)
        {
            UI::NodeCanvasNode view;
            view.id = std::to_string(node.id);
            const auto kind = static_cast<size_t>(node.kind);
            view.title = node.name.empty() ? (kind < nodeNames.size() ? nodeNames[kind] : "Node") : node.name;
            if (graph.output == node.id) view.title += " (output)";
            view.position = { node.position[0], node.position[1] };
            for (size_t input = 0u; input < node.inputs.size(); ++input)
                view.inputs.push_back({ "in" + std::to_string(input), "Pose " + std::to_string(input + 1) });
            view.outputs.push_back({ "out", "Pose" });
            canvasNodes.push_back(std::move(view));
            rightMost = (std::max)(rightMost, node.position[0] + 200.0f);
        }
        UI::NodeCanvasNode outputView;
        outputView.id = outputNodeId;
        outputView.title = "Graph Output";
        outputView.position = { rightMost + 260.0f, 40.0f };
        outputView.size = { 190.0f, 80.0f };
        outputView.accent = { 0.85f, 0.65f, 0.30f, 1.0f };
        outputView.inputs.push_back({ "Pose", "Pose" });
        canvasNodes.push_back(std::move(outputView));

        std::vector<UI::NodeCanvasLink> canvasLinks;
        m_graphLinkPins.clear();
        for (const auto& node : graph.nodes)
            for (size_t input = 0u; input < node.inputs.size(); ++input)
                if (node.inputs[input])
                {
                    canvasLinks.push_back({ std::to_string(node.inputs[input]), "out", std::to_string(node.id),
                        "in" + std::to_string(input) });
                    m_graphLinkPins.emplace_back(std::to_string(node.id), "in" + std::to_string(input));
                }
        if (graph.output)
        {
            canvasLinks.push_back({ std::to_string(graph.output), "out", outputNodeId, "Pose" });
            m_graphLinkPins.emplace_back(outputNodeId, "Pose");
        }

        m_graphCanvas.SetGraph(std::move(canvasNodes), std::move(canvasLinks));
        const float canvasHeight = 340.0f;
        UI::NodeCanvasCallbacks graphCanvasCallbacks;
        graphCanvasCallbacks.onNodeSelected = [session, graphOutput = graph.output, outputNodeId](const std::string& id) {
            session->selected = id == outputNodeId ? graphOutput :
                static_cast<uint64_t>(std::strtoull(id.c_str(), nullptr, 10));
        };
        graphCanvasCallbacks.onNodeMoved = [this, session, outputNodeId](const std::string& id, const Maths::Vector2 position) {
            if (id == outputNodeId) return;
            Asset candidate;
            if (!session->document.Clone(candidate)) { error = session->document.Error(); return; }
            auto* graph = GetAnimationAsset<GraphAsset>(candidate);
            if (!graph) return;
            const uint64_t nodeId = static_cast<uint64_t>(std::strtoull(id.c_str(), nullptr, 10));
            const auto found = std::find_if(graph->nodes.begin(), graph->nodes.end(), [nodeId](const Node& node)
            {
                return node.id == nodeId;
            });
            if (found == graph->nodes.end()) return;
            found->position = { position.x, position.y };
            if (!session->document.Edit(std::move(candidate), "Move animation node"))
                error = session->document.Error();
        };
        graphCanvasCallbacks.onLinkCreated = [this, session, outputNodeId](const UI::NodeCanvasLink& link) {
            Asset candidate;
            if (!session->document.Clone(candidate)) { error = session->document.Error(); return; }
            auto* graph = GetAnimationAsset<GraphAsset>(candidate);
            if (!graph) return;
            const uint64_t source = static_cast<uint64_t>(std::strtoull(link.fromNode.c_str(), nullptr, 10));
            if (link.toNode == outputNodeId)
            {
                graph->output = source;
            }
            else
            {
                const uint64_t destination = static_cast<uint64_t>(std::strtoull(link.toNode.c_str(), nullptr, 10));
                auto* node = [&]() -> Node* {
                    const auto found = std::find_if(graph->nodes.begin(), graph->nodes.end(), [destination](const Node& value)
                    {
                        return value.id == destination;
                    });
                    return found == graph->nodes.end() ? nullptr : &*found;
                }();
                if (!node || CreatesCycle(*graph, source, destination)) return;
                const auto port = link.toPort;
                if (port.rfind("in", 0) != 0) return;
                const size_t index = static_cast<size_t>(std::strtoull(port.c_str() + 2, nullptr, 10));
                if (index >= node->inputs.size()) return;
                node->inputs[index] = source;
            }
            if (!session->document.Edit(std::move(candidate), "Connect animation pose input"))
                error = session->document.Error();
        };
        graphCanvasCallbacks.onLinkDeleted = [this, session, outputNodeId](const size_t index) {
            if (index >= m_graphLinkPins.size()) return;
            Asset candidate;
            if (!session->document.Clone(candidate)) { error = session->document.Error(); return; }
            auto* graph = GetAnimationAsset<GraphAsset>(candidate);
            if (!graph) return;
            const auto& [destination, port] = m_graphLinkPins[index];
            if (destination == outputNodeId)
            {
                graph->output = 0;
            }
            else
            {
                const uint64_t nodeId = static_cast<uint64_t>(std::strtoull(destination.c_str(), nullptr, 10));
                const auto found = std::find_if(graph->nodes.begin(), graph->nodes.end(), [nodeId](const Node& node)
                {
                    return node.id == nodeId;
                });
                if (found == graph->nodes.end() || port.rfind("in", 0) != 0) return;
                const size_t input = static_cast<size_t>(std::strtoull(port.c_str() + 2, nullptr, 10));
                if (input >= found->inputs.size()) return;
                found->inputs[input] = 0;
            }
            if (!session->document.Edit(std::move(candidate), "Disconnect animation pose input"))
                error = session->document.Error();
        };
        if (!m_graphCanvasInitialized)
        {
            m_graphCanvas.FitToContent({ (std::max)(width - 8.0f, 1.0f), canvasHeight });
            m_graphCanvasInitialized = true;
        }
        auto canvasElement = m_graphCanvas.Build({(std::max)(width - 8.0f, 1.0f), canvasHeight}, graphCanvasCallbacks);
        form.Add(std::move(canvasElement), canvasHeight);

        const auto selected = std::find_if(graph.nodes.begin(), graph.nodes.end(), [&](const Node& node) { return node.id == session->selected; });
        if (selected == graph.nodes.end()) return;
        const auto id = selected->id;
        const auto nodeEdit = [&](std::string title, auto transform) {
            return UpdateAsset<GraphAsset>(session, std::move(title), [id, transform](GraphAsset& current, const meta::Variant& value) {
                const auto found = std::find_if(current.nodes.begin(), current.nodes.end(), [id](const Node& node) { return node.id == id; });
                if (found == current.nodes.end()) return false;
                return transform(current, *found, value);
            });
        };
        const auto nodeField = [&]<class T>(const char* label, T Node::* member) {
            form.Field(FormProperty(label, label, Kind<T>()), meta::Variant((*selected).*member), nodeEdit(label,
                [member](GraphAsset&, Node& node, const meta::Variant& value) { node.*member = value.GetValue<T>(); return true; }));
        };
        nodeField("Node Name", &Node::name);
        switch (selected->kind)
        {
        case NodeKind::SequencePlayer: case NodeKind::SequenceEvaluator: nodeField("Clip", &Node::clip); break;
        case NodeKind::BlendSpacePlayer:
            nodeField("Blend space", &Node::blendSpace); nodeField("X parameter", &Node::xParameter); nodeField("Y parameter", &Node::yParameter); break;
        case NodeKind::LayeredBlend: nodeField("Mask", &Node::mask); break;
        case NodeKind::StateMachine:
            nodeField("Machine ID", &Node::machine);
            if (!selected->machine) form.Button("add-machine", "Create State Machine", [apply = nodeEdit("Create state machine",
                [](GraphAsset& asset, Node& node, const meta::Variant&) {
                    StateMachine machine;
                    machine.id = NextId(asset.machines);
                    machine.name = "Locomotion";
                    node.machine = machine.id;
                    asset.machines.push_back(std::move(machine));
                    return true;
                })] { apply({}, ~0ull); });
            break;
        default: break;
        }
        nodeField("Control parameter", &Node::parameter);
        nodeField("Weight", &Node::weight);
        nodeField("Sample time", &Node::sampleTime);
        nodeField("Loop node", &Node::loop);
        if (selected->kind == NodeKind::MultiBlend)
            form.Button("add-blend-input", "Add Blend Input", [apply = nodeEdit("Add blend input", [](GraphAsset&, Node& node, const meta::Variant&) {
                node.inputs.push_back(0); node.weights.push_back(1); return true;
            })] { apply({}, ~0ull); });
        form.Button("set-output", "Use as Graph Output", [apply = nodeEdit("Set graph output",
            [](GraphAsset& current, Node& node, const meta::Variant&) { current.output = node.id; return true; })] { apply({}, ~0ull); });
        form.Button("delete-node", "Delete Node", [apply = UpdateAsset<GraphAsset>(session, "Delete animation node",
            [id](GraphAsset& current, const meta::Variant&) {
                if (!std::erase_if(current.nodes, [id](const Node& node) { return node.id == id; })) return false;
                for (auto& node : current.nodes) for (auto& input : node.inputs) if (input == id) input = 0;
                if (current.output == id) current.output = 0;
                for (auto& machine : current.machines) for (auto& state : machine.states) if (state.pose == id) state.pose = 0;
                return true;
            })] { apply({}, ~0ull); });
    }

    void BuildClip(RetainedEditorForm& form, const std::shared_ptr<Session>& session, const ClipAsset& asset)
    {
        Reference(form, session, "Source clip", asset, &ClipAsset::source, Core::ArtifactType::AnimationClip);
        Field(form, session, "Trim start", asset, &ClipAsset::start);
        Field(form, session, "Trim end (-1 = source end)", asset, &ClipAsset::end);
        Field(form, session, "Loop clip", asset, &ClipAsset::loop);
        for (const auto& notify : asset.notifies)
        {
            const auto key = "notify/" + std::to_string(notify.id);
            const auto notifyField = [&]<class T>(const char* label, T Notify::* member) {
                form.Field(FormProperty(key + '/' + label, label, Kind<T>()), meta::Variant(notify.*member),
                    UpdateAsset<ClipAsset>(session, "Edit animation notify", [id = notify.id, member](ClipAsset& current, const meta::Variant& value) {
                        const auto found = std::find_if(current.notifies.begin(), current.notifies.end(), [id](const Notify& item) { return item.id == id; });
                        if (found == current.notifies.end()) return false;
                        (*found).*member = value.GetValue<T>();
                        return true;
                    }));
            };
            notifyField("Event", &Notify::name);
            notifyField("Start", &Notify::start);
            notifyField("End", &Notify::end);
            notifyField("Payload", &Notify::payload);
            notifyField("Weight threshold", &Notify::threshold);
            form.Button(key + "/remove", "Remove Notify", [apply = UpdateAsset<ClipAsset>(session, "Remove animation notify",
                [id = notify.id](ClipAsset& current, const meta::Variant&) {
                    return std::erase_if(current.notifies, [id](const Notify& item) { return item.id == id; }) != 0;
                })] { apply({}, ~0ull); });
        }
        form.Button("add-notify", "Add Notify", [apply = UpdateAsset<ClipAsset>(session, "Add animation notify",
            [](ClipAsset& current, const meta::Variant&) {
                Notify notify;
                notify.id = NextId(current.notifies);
                notify.name = "Notify";
                current.notifies.push_back(std::move(notify));
                return true;
            })] { apply({}, ~0ull); });
    }

    void BuildBlendSpace(RetainedEditorForm& form, const std::shared_ptr<Session>& session, const BlendSpaceAsset& asset)
    {
        Reference(form, session, "Skeleton", asset, &BlendSpaceAsset::skeleton, Core::ArtifactType::Skeleton);
        auto dimensions = FormProperty("dimensions", "Dimensions", InspectorPropertyKind::UnsignedInteger32);
        dimensions.metadata.min = 1;
        dimensions.metadata.max = 2;
        form.Field(std::move(dimensions), meta::Variant(asset.dimensions), UpdateAsset<BlendSpaceAsset>(session, "Edit blend-space dimensions",
            [](BlendSpaceAsset& current, const meta::Variant& value) { current.dimensions = value.GetValue<uint32_t>(); return true; }));
        for (size_t i = 0; i < asset.samples.size(); ++i)
        {
            const auto key = "sample/" + std::to_string(i);
            const auto sampleField = [&]<class T>(const char* title, T BlendSample::* member) {
                form.Field(FormProperty(key + '/' + title, title, Kind<T>()), meta::Variant(asset.samples[i].*member),
                    UpdateAsset<BlendSpaceAsset>(session, "Edit blend-space sample", [i, member](BlendSpaceAsset& current, const meta::Variant& value) {
                        if (i >= current.samples.size()) return false;
                        current.samples[i].*member = value.GetValue<T>();
                        return true;
                    }));
            };
            sampleField("Clip", &BlendSample::clip);
            sampleField("X", &BlendSample::x);
            if (asset.dimensions == 2) sampleField("Y", &BlendSample::y);
            form.Button(key + "/remove", "Remove Sample", [apply = UpdateAsset<BlendSpaceAsset>(session, "Remove blend-space sample",
                [i](BlendSpaceAsset& current, const meta::Variant&) {
                    if (i >= current.samples.size()) return false;
                    current.samples.erase(current.samples.begin() + i); return true;
                })] { apply({}, ~0ull); });
        }
        form.Button("add-sample", "Add Sample", [apply = UpdateAsset<BlendSpaceAsset>(session, "Add blend-space sample",
            [](BlendSpaceAsset& current, const meta::Variant&) { current.samples.emplace_back(); return true; })] { apply({}, ~0ull); });
    }

    void BuildMask(RetainedEditorForm& form, const std::shared_ptr<Session>& session, const BoneMaskAsset& asset)
    {
        Reference(form, session, "Skeleton", asset, &BoneMaskAsset::skeleton, Core::ArtifactType::Skeleton);
        Field(form, session, "Default weight", asset, &BoneMaskAsset::defaultWeight);
        const auto model = preview->Model();
        if (!model) return;
        for (const auto& bone : model->skeleton.bones)
        {
            const auto found = asset.weights.find(bone.id);
            auto property = FormProperty("bone/" + bone.id, bone.name, InspectorPropertyKind::Float);
            property.metadata.min = 0;
            property.metadata.max = 1;
            form.Field(std::move(property), meta::Variant(found == asset.weights.end() ? asset.defaultWeight : found->second),
                UpdateAsset<BoneMaskAsset>(session, "Edit bone-mask weight", [id = bone.id](BoneMaskAsset& current, const meta::Variant& value) {
                    current.weights[id] = value.GetValue<float>(); return true;
                }));
        }
    }

    double ClipDuration() const
    {
        const auto model = preview->Model();
        return model && !model->clips.empty() ? model->clips[std::min(clip, model->clips.size() - 1)].duration : 10.0;
    }

    float TimelineTime() const
    {
        const double time = preview->Animator()->GetTime();
        const double duration = ClipDuration();
        return static_cast<float>(loop && duration > 0 ? WrapTime(time, duration) : std::clamp(time, 0.0, duration));
    }

    void Playback(RetainedEditorForm& form)
    {
        if (!preview->Animator()) return;
        form.Button("play", paused ? "Play" : "Pause", [this] {
            if (auto* animator = preview->Animator()) { paused = !paused; animator->Pause(paused); }
        });
        form.Button("stop", "Stop", [this] { if (auto* animator = preview->Animator()) { paused = true; animator->Stop(); } });
        form.Field(FormProperty("loop-preview", "Loop preview", InspectorPropertyKind::Boolean), meta::Variant(loop),
            [this](meta::Variant value, uint64_t) { if (auto* animator = preview->Animator()) { loop = value.GetValue<bool>(); animator->SetLooping(loop); } });
        auto speedField = FormProperty("speed", "Playback speed", InspectorPropertyKind::Float);
        speedField.metadata.min = -4;
        speedField.metadata.max = 4;
        form.Field(std::move(speedField), meta::Variant(speed), [this](meta::Variant value, uint64_t) {
            if (auto* animator = preview->Animator()) { speed = value.GetValue<float>(); animator->SetPlaybackSpeed(speed); }
        });
        const auto model = preview->Model();
        auto timeline = FormProperty("seek", "Timeline (seconds)", InspectorPropertyKind::Float);
        timeline.metadata.min = 0;
        timeline.metadata.max = static_cast<float>(ClipDuration());
        form.Field(std::move(timeline), meta::Variant(TimelineTime()),
            [this](meta::Variant value, uint64_t) { if (auto* animator = preview->Animator()) animator->Seek(value.GetValue<float>()); });
        if (model)
        {
            auto takes = FormProperty("take", "Clip / Take", InspectorPropertyKind::Choice);
            for (size_t i = 0; i < model->clips.size(); ++i)
                takes.choices.push_back({{}, model->clips[i].name, {}, true, meta::Variant(uint64_t(i))});
            form.Field(std::move(takes), meta::Variant(uint64_t(clip)), [this](meta::Variant value, uint64_t) {
                clip = static_cast<size_t>(value.GetValue<uint64_t>()); preview->SelectClip(clip);
            });
            form.Button("reference-pose", "Reference Pose", [this, count = model->clips.size()] {
                preview->SelectClip(count);
                paused = true;
                if (auto* animator = preview->Animator()) animator->Pause();
            });
            form.Button("skeleton", "Skeleton", [this] { showSkeleton = !showSkeleton; }, showSkeleton);
            if (showSkeleton) for (const auto& bone : model->skeleton.bones) form.Label("debug-bone/" + bone.id, bone.name);
        }
        form.Button("runtime-debug", "Runtime Debug", [this] { showRuntimeDebug = !showRuntimeDebug; }, showRuntimeDebug);
        if (showRuntimeDebug)
        {
            const auto frame = preview->Animator()->CaptureFrame();
            if (frame) for (size_t i = 0; i < frame->activeStates.size(); ++i)
                form.Label("active-state/" + std::to_string(i), "Active state " + std::to_string(frame->activeStates[i]));
            for (size_t i = 0; i < events->size(); ++i)
                form.Label("notify-event/" + std::to_string(i), std::to_string((*events)[i].time) + "  " + (*events)[i].name);
        }
    }
};

AnimationWorkbench::AnimationWorkbench(const std::string& title, bool opened, std::filesystem::path projectRoot, AnimationPreview& preview)
    : UI::Panel({.name = title, .identity = "animation-workbench", .dock = UI::EPanelDock::Center, .opened = opened}),
      m(std::make_unique<State>())
{
    m->root = std::move(projectRoot);
    m->preview = &preview;
    // The full ArtifactDB load is deferred to first content build: constructing
    // this (closed) panel at startup paid a second whole-database decode.
}

AnimationWorkbench::~AnimationWorkbench() = default;
bool AnimationWorkbench::OwnsShortcuts() const { return IsOpened() && IsFocused(); }

bool AnimationWorkbench::OpenDocument(const std::filesystem::path& path)
{
    if (path.empty()) return false;
    Open();
    Focus();
    const auto extension = path.extension().string();
    if (extension == ".fbx" || extension == ".gltf" || extension == ".glb")
    {
        auto metadata = Core::AssetMeta::Load(Core::GetAssetMetaPath(path));
        if (!metadata)
        {
            m->error = "Import the model before opening animation preview.";
            return false;
        }
        m->Refresh();
        const auto manifest = m->database.BuildManifestForSource(metadata->id, "editor");
        if (!manifest)
        {
            m->error = "The model has no published editor artifacts.";
            return false;
        }
        auto preview = std::make_shared<Animation::Model>();
        for (const auto& artifact : manifest->subAssets)
        {
            const auto type = artifact.artifactType;
            if (type != Core::ArtifactType::Skeleton && type != Core::ArtifactType::Skin && type != Core::ArtifactType::SkeletalMesh && type != Core::ArtifactType::AnimationClip)
                continue;
            auto file = std::filesystem::path(artifact.artifactPath);
            if (file.is_relative())
                file = m->root / file;
            std::ifstream stream(file, std::ios::binary);
            const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(stream), {}};
            const auto container = Core::ReadSerializedFile(bytes, type, 1);
            if (!container)
            {
                m->error = "Invalid published animation artifact: " + artifact.subAssetKey;
                return false;
            }
            auto fragment = Animation::DeserializeModel(container->payload, m->error);
            if (!fragment)
                return false;
            if (preview->skeleton.bones.empty())
            {
                preview->skeleton = fragment->skeleton;
                preview->reader = fragment->reader;
            }
            else if (preview->skeleton.Signature() != fragment->skeleton.Signature())
            {
                m->error = "Inconsistent skeletons in published model.";
                return false;
            }
            for (auto& skin : fragment->skins)
                if (std::none_of(preview->skins.begin(), preview->skins.end(), [&](const auto& entry)
                                 { return entry.id == skin.id; }))
                    preview->skins.push_back(std::move(skin));
            for (auto& mesh : fragment->meshes)
                preview->meshes.push_back(std::move(mesh));
            for (auto& clip : fragment->clips)
                preview->clips.push_back(std::move(clip));
        }
        if (preview->skeleton.bones.empty())
        {
            m->error = "The imported model contains no skeleton.";
            return false;
        }
        if (!preview->Validate(m->error))
            return false;
        m->preview->SetModel(std::move(preview));
        m->previewPath = path.string();
        m->clip = 0;
        m->paused = true;
        m->BindPreviewEvents();
        return true;
    }
    const auto key = path.lexically_normal().generic_string();
    if (!m->sessions.contains(key))
    {
        auto session = std::make_shared<State::Session>();
        if (!session->document.Load(path)) { m->error = session->document.Error(); return false; }
        session->savePath = path.string();
        m->sessions.emplace(key, std::move(session));
    }
    m->active = key;
    return true;
}

bool AnimationWorkbench::OpenImportedAsset(const std::filesystem::path& path, std::string_view key)
{
    if (!OpenDocument(path)) return false;
    const auto model = m->preview->Model();
    if (!model) return false;
    for (size_t i = 0; i < model->clips.size(); ++i)
        if ("animation:" + model->clips[i].id == key) { m->clip = i; m->preview->SelectClip(i); break; }
    return true;
}

void AnimationWorkbench::PrepareContent()
{
    ObserveContent(m->active, m->error, m->pendingClose, m->showSource, m->showSkeleton, m->showRuntimeDebug);
    for (const auto& [key, session] : m->sessions)
    {
        const auto& state = session->document.State();
        ObserveContent(key, state.revision, state.path, state.source != state.saved, state.source == state.applied);
        if (key == m->active)
            ObserveContent(session->selected, session->newNode);
    }
    ObserveContent(m->preview->Model().get(), m->paused, m->loop, m->speed, m->clip);
    if (auto* animator = m->preview->Animator())
    {
        ObserveContent(animator);
        if (m->showRuntimeDebug)
        {
            if (const auto frame = animator->CaptureFrame())
                ObserveContent(frame->activeStates);
            for (const auto& event : *m->events)
                ObserveContent(event.time, event.name);
        }
    }
}

void AnimationWorkbench::UpdateContent(UI::UIElement& root, float, float)
{
    if (!m->preview->Animator())
        return;
    auto* timeline = dynamic_cast<UI::FloatField*>(root.FindByName("seek/editor"));
    if (!timeline || timeline->IsFocused())
        return;
    const float time = m->TimelineTime();
    if (timeline->GetOptions().value != time)
        timeline->SetNumericValue(time);
}

std::unique_ptr<UI::UIElement> AnimationWorkbench::BuildContent(float width, float height)
{
    if (!m->databaseLoaded)
    {
        m->Refresh();
        m->databaseLoaded = true;
    }
    UI::IdentityScopeGuard identity(GetContentIdentity());
    RetainedEditorForm form("animation-workbench", width, height);
    if (!m->error.empty()) form.Label("error", m->error);
    form.Button("new-graph", "New Graph", [this] { m->New(AnimationCompiler::CreateGraph(), ".animgraph"); });
    form.Button("new-clip", "New Clip", [this] { auto asset = std::make_unique<ClipAsset>(); asset->id = Guid::New().ToString(); m->New(std::move(asset), ".animclip"); });
    form.Button("new-blend", "New Blend Space", [this] { auto asset = std::make_unique<BlendSpaceAsset>(); asset->id = Guid::New().ToString(); m->New(std::move(asset), ".blendspace"); });
    form.Button("new-mask", "New Bone Mask", [this] { auto asset = std::make_unique<BoneMaskAsset>(); asset->id = Guid::New().ToString(); m->New(std::move(asset), ".bonemask"); });
    form.Field(FormProperty("open-path", "Source / preview model path", InspectorPropertyKind::String), meta::Variant(m->openPath),
        [this](meta::Variant value, uint64_t) { m->openPath = value.GetValue<std::string>(); });
    form.Button("open-source", "Open", [this] { OpenDocument(m->openPath); });
    if (const auto model = m->preview->Model(); model && !model->clips.empty())
    {
        form.Button("clip-from-take", "Create Clip from Preview Take", [this, model] {
            const auto metadata = Core::AssetMeta::Load(Core::GetAssetMetaPath(m->previewPath));
            if (!metadata) { m->error = "Import the preview model before creating a Clip asset"; return; }
            const auto& take = model->clips[std::min(m->clip, model->clips.size() - 1)];
            auto asset = std::make_unique<ClipAsset>();
            asset->id = Guid::New().ToString();
            asset->name = take.name;
            asset->source = metadata->id.ToString() + "#animation:" + take.id;
            asset->end = take.duration;
            m->New(std::move(asset), ".animclip");
        });
    }
    m->Playback(form);
    for (const auto& [key, session] : m->sessions)
    {
        const auto& state = session->document.State();
        form.Button("document/" + key, state.path.filename().string() + (state.source != state.saved ? " *" : ""),
            [this, key] { m->active = key; }, m->active == key);
    }
    const auto remove = [this](const std::string& key) {
        m->sessions.erase(key);
        if (m->active == key) m->active = m->sessions.empty() ? std::string{} : m->sessions.begin()->first;
        m->pendingClose.clear();
    };
    if (const auto pending = m->sessions.find(m->pendingClose); pending != m->sessions.end())
    {
        const auto session = pending->second;
        const auto key = pending->first;
        form.Label("close-message", "Save changes before closing this animation document?");
        form.Button("close-save", "Save and Close", [this, remove, key, session] {
            if (session->document.Save(session->savePath)) remove(key);
            else m->error = session->document.Error();
        });
        form.Button("close-discard", "Discard Changes", [remove, key] { remove(key); });
        form.Button("close-cancel", "Cancel", [this] { m->pendingClose.clear(); });
    }
    const auto selected = m->sessions.find(m->active);
    if (selected == m->sessions.end()) return form.Finish();
    const auto session = selected->second;
    const auto key = selected->first;
    const auto& state = session->document.State();
    UI::IdentityScopeGuard documentIdentity(key);
    form.Field(FormProperty("save-path", "Save path", InspectorPropertyKind::String), meta::Variant(session->savePath),
        [session](meta::Variant value, uint64_t) { session->savePath = value.GetValue<std::string>(); });
    form.Button("save", "Save", [this, session] { if (!session->document.Save(session->savePath)) m->error = session->document.Error(); });
    form.Button("compile", "Compile / Preview", [this, session]
                { m->CompilePreview(*session); MarkContentDirty(); });
    form.Button("apply", "Apply to Scene", [this, session]
                { m->Apply(*session); MarkContentDirty(); });
    form.Button("close", "Close Document", [this, remove, key, session] {
        const auto& state = session->document.State();
        if (state.source != state.saved) m->pendingClose = key;
        else remove(key);
    });
    form.Label("state", state.source == state.applied ? "Applied" : "Working");
    form.Button("source-mode", m->showSource ? "Show Fields" : "Edit Source", [this] { m->showSource = !m->showSource; });
    if (m->showSource)
    {
        auto source = FormProperty("source", "Animation source", InspectorPropertyKind::String);
        source.metadata.multiline = true;
        form.Field(std::move(source), meta::Variant(state.source), [this, session](meta::Variant edited, uint64_t) {
            Asset asset;
            if (!Deserialize(session->document.State().path, edited.GetValue<std::string>(), asset, m->error)) return;
            if (!session->document.Edit(std::move(asset), "Edit animation source")) m->error = session->document.Error();
        });
        return form.Finish();
    }
    session->document.Visit([&](const auto& asset) {
        using A = std::remove_cvref_t<decltype(asset)>;
        // Asset::name is inherited by every animation asset. A pointer to a
        // base member cannot be deduced by the typed Field helper, so route
        // this common property through the asset API and keep the editor
        // update path independent of the concrete definition type.
        form.Field(FormProperty("Asset Name", "Asset Name", InspectorPropertyKind::String),
            meta::Variant(asset.name),
            m->UpdateAsset<A>(session, "Asset Name", [](A& current, const meta::Variant& value) {
                current.SetName(value.GetValue<std::string>());
                return true;
            }));
        if constexpr (std::is_same_v<A, GraphAsset>) m->BuildGraph(form, session, asset, width);
        else if constexpr (std::is_same_v<A, ClipAsset>) m->BuildClip(form, session, asset);
        else if constexpr (std::is_same_v<A, BlendSpaceAsset>) m->BuildBlendSpace(form, session, asset);
        else m->BuildMask(form, session, asset);
    });
    return form.Finish();
}
}
