#include "MaterialGraphView.h"

#include "MaterialCompiler/MaterialGraph.h"
#include "Properties/SourcePropertyDocument.h"
#include "UI/RetainedEditorForm.h"
#include <Math/Vector4.h>

#include <algorithm>
#include <cstdlib>
#include <array>
#include <map>
#include <set>
#include <string_view>

namespace NLS::Editor
{
namespace
{
using namespace MaterialCompiler;

constexpr std::array operations{"Constant", "Parameter", "StaticSwitch", "UV", "WorldPosition", "WorldNormal",
    "ViewDirection", "Time", "Add", "Subtract", "Multiply", "Divide", "Lerp", "Clamp", "Power", "OneMinus",
    "Saturate", "Sine", "Cosine", "Frac", "Abs", "Normalize", "Length", "Dot", "Cross", "Fresnel", "Noise",
    "NormalMap", "Sampler", "SampleTexture", "Swizzle", "Append", "DDX", "DDY", "Function", "FunctionInput",
    "CustomHLSL", "ParticleColor", "ParticleBaseColor", "ParticleAge", "ParticleNormalizedAge", "ParticleVelocity",
    "DynamicParameter"};

std::set<std::string> Inputs(const MaterialGraphNode& node)
{
    static const std::map<std::string_view, std::initializer_list<std::string_view>, std::less<>> pins{
        {"StaticSwitch", {"True", "False"}}, {"SampleTexture", {"Texture", "Sampler", "UV", "LOD"}},
        {"Add", {"A", "B"}}, {"Subtract", {"A", "B"}}, {"Multiply", {"A", "B"}}, {"Divide", {"A", "B"}},
        {"Dot", {"A", "B"}}, {"Cross", {"A", "B"}}, {"Append", {"A", "B"}}, {"Lerp", {"A", "B", "T"}},
        {"Clamp", {"Value", "Min", "Max"}}, {"Power", {"Base", "Exponent"}}, {"Fresnel", {"Exponent"}},
        {"Noise", {"Position"}}, {"NormalMap", {"Sample"}}, {"Swizzle", {"Value"}}, {"OneMinus", {"Value"}},
        {"Saturate", {"Value"}}, {"Sine", {"Value"}}, {"Cosine", {"Value"}}, {"Frac", {"Value"}},
        {"Abs", {"Value"}}, {"Normalize", {"Value"}}, {"Length", {"Value"}}, {"DDX", {"Value"}}, {"DDY", {"Value"}}};
    std::set<std::string> result;
    if (const auto found = pins.find(node.operation); found != pins.end())
        for (auto name : found->second) result.emplace(name);
    for (const auto& port : node.customInputs) result.insert(port.name);
    for (const auto& [name, link] : node.inputs) result.insert(name);
    return result;
}

bool WouldCycle(const MaterialGraphAsset& graph, uint64_t source, uint64_t destination)
{
    std::set<uint64_t> visited;
    std::vector<uint64_t> pending{source};
    while (!pending.empty())
    {
        const auto id = pending.back();
        pending.pop_back();
        if (id == destination) return true;
        if (!visited.insert(id).second) continue;
        if (const auto* node = FindMaterialGraphNode(graph, id))
            for (const auto& [name, link] : node->inputs)
                if (link.node) pending.push_back(link.node);
    }
    return false;
}

PropertyNode TypeField(std::string id, std::string title)
{
    return FormChoice(std::move(id), std::move(title),
        {"Float", "Float2", "Float3", "Float4", "Int", "Bool", "Texture2D", "TextureCube", "Sampler"});
}

std::string NodeLabel(const MaterialGraphNode& node)
{
    return node.name.empty() ? node.operation + " #" + std::to_string(node.id) : node.name;
}
}

std::unique_ptr<UI::UIElement> MaterialGraphView::Build(const std::shared_ptr<SourcePropertyDocument>& document,
    float width, float height)
{
    RetainedEditorForm form("graph", width, height);
    MaterialGraphAsset graph;
    if (!DeserializeMaterialGraph(document->Asset(), graph, m_error))
    {
        form.Label("parse-error", m_error);
        return form.Finish();
    }
    if (!m_error.empty()) form.Label("graph-error", m_error);
    const auto edit = [this, document](std::string label, auto operation) -> PropertyValueCommit {
        return [this, document, label = std::move(label), operation](meta::Variant value, uint64_t) {
            MaterialGraphAsset current;
            if (!DeserializeMaterialGraph(document->Asset(), current, m_error) || !operation(current, value)) return;
            if (!document->Apply(SerializeMaterialGraph(current), label)) m_error = document->Error();
            else m_error.clear();
        };
    };
    const auto graphText = [&](const char* id, const char* label, const std::string& value, std::string MaterialGraphAsset::* member) {
        form.Field(FormProperty(id, label, InspectorPropertyKind::String), meta::Variant(value), edit(label,
            [member](auto& current, const meta::Variant& next) { current.*member = next.GetValue<std::string>(); return true; }));
    };
    graphText("graph-name", "Graph name", graph.name, &MaterialGraphAsset::name);
    if (!graph.function)
    {
        form.Field(FormChoice("domain", "Domain", {"Surface", "Particle Sprite"}), meta::Variant(int32_t(graph.domain)),
            edit("Change graph domain", [](auto& current, const meta::Variant& value) {
                current.domain = static_cast<MaterialGraphDomain>(value.GetValue<int32_t>()); return true;
            }));
        form.Field(FormChoice("shading", "Shading", {"PBR", "Unlit"}), meta::Variant(int32_t(graph.shading)),
            edit("Change graph shading", [](auto& current, const meta::Variant& value) {
                current.shading = static_cast<MaterialGraphShading>(value.GetValue<int32_t>()); return true;
            }));
        form.Field(FormChoice("blend", "Blend", {"Opaque", "Masked", "Alpha", "Premultiplied", "Additive"}),
            meta::Variant(int32_t(graph.blend)), edit("Change graph blend", [](auto& current, const meta::Variant& value) {
                current.blend = static_cast<MaterialGraphBlend>(value.GetValue<int32_t>()); return true;
            }));
        form.Field(FormProperty("double-sided", "Double sided", InspectorPropertyKind::Boolean), meta::Variant(graph.doubleSided),
            edit("Change graph culling", [](auto& current, const meta::Variant& value) { current.doubleSided = value.GetValue<bool>(); return true; }));
        form.Field(FormProperty("displacement", "Maximum displacement", InspectorPropertyKind::Float), meta::Variant(graph.maximumWorldDisplacement),
            edit("Change maximum displacement", [](auto& current, const meta::Variant& value) {
                current.maximumWorldDisplacement = value.GetValue<float>(); return true;
            }));
    }
    auto operation = FormProperty("operation", "New operation", InspectorPropertyKind::Choice);
    for (const auto* name : operations) operation.choices.push_back({name, name});
    form.Field(std::move(operation), meta::Variant(m_newOperation), [this](meta::Variant selected, uint64_t) {
        m_newOperation = selected.GetValue<std::string>();
    });
    form.Button("add-node", "Add Node", [this, apply = edit("Add material node", [this](auto& current, const meta::Variant& value) {
        m_selected = AddMaterialGraphNode(current, value.GetValue<std::string>());
        if (auto* node = FindMaterialGraphNode(current, m_selected); node && node->operation == "CustomHLSL") node->code = "return 0.0;";
        return m_selected != 0;
    })] { apply(meta::Variant(m_newOperation), ~0ull); });
    // The canvas is the graph: nodes are positioned in canvas space, links are the graph's own connections, and
    // selection/move/connect edits go back through the document so Undo sees one command per gesture.
    const std::string outputId = "__output";
    std::vector<UI::NodeCanvasNode> canvasNodes;
    float rightMost = 0.0f;
    for (const auto& node : graph.nodes)
    {
        UI::NodeCanvasNode view;
        view.id = std::to_string(node.id);
        view.title = NodeLabel(node);
        view.position = { node.position[0], node.position[1] };
        for (const auto& pin : Inputs(node)) view.inputs.push_back({ pin, pin });
        if (node.customOutputs.empty())
            view.outputs.push_back({ "out", "Out" });
        else
            for (const auto& port : node.customOutputs) view.outputs.push_back({ std::to_string(port.id), port.name });
        view.accent = node.operation == "CustomHLSL" ? Maths::Color{ 0.55f, 0.45f, 0.85f, 1.0f } : Maths::Color{ 0.35f, 0.55f, 0.85f, 1.0f };
        canvasNodes.push_back(std::move(view));
        rightMost = (std::max)(rightMost, node.position[0] + 200.0f);
    }
    UI::NodeCanvasNode outputView;
    outputView.id = outputId;
    outputView.title = graph.function ? "Function Output" : "Material Output";
    outputView.position = { rightMost + 260.0f, 40.0f };
    outputView.size = { 200.0f, 150.0f };
    outputView.accent = { 0.85f, 0.65f, 0.30f, 1.0f };
    std::vector<std::string> outputPins = graph.function
        ? std::vector<std::string>(graph.functionOutputs.size())
        : std::vector<std::string>{ "BaseColor", "Metallic", "Roughness", "AmbientOcclusion", "Normal", "Emissive", "Opacity", "AlphaCutoff", "WorldPositionOffset" };
    if (graph.function)
        for (size_t index = 0u; index < graph.functionOutputs.size(); ++index) outputPins[index] = graph.functionOutputs[index].name;
    for (const auto& pin : outputPins) outputView.inputs.push_back({ pin, pin });
    canvasNodes.push_back(std::move(outputView));

    std::vector<UI::NodeCanvasLink> canvasLinks;
    m_linkPins.clear();
    const auto outputPortId = [](const MaterialGraphNode& node, const uint32_t output) {
        return output < node.customOutputs.size() ? std::to_string(node.customOutputs[output].id) : std::string("out");
    };
    for (const auto& node : graph.nodes)
        for (const auto& [pin, link] : node.inputs)
        {
            if (!link.node) continue;
            if (const auto* source = FindMaterialGraphNode(graph, link.node))
            {
                canvasLinks.push_back({ std::to_string(source->id),
                    outputPortId(*source, link.output), std::to_string(node.id), pin });
                m_linkPins.emplace_back(std::to_string(node.id), pin);
            }
        }
    for (const auto& [pin, link] : graph.outputs)
    {
        if (!link.node) continue;
        if (const auto* source = FindMaterialGraphNode(graph, link.node))
        {
            canvasLinks.push_back({ std::to_string(source->id), outputPortId(*source, link.output), outputId, pin });
            m_linkPins.emplace_back(outputId, pin);
        }
    }

    // The canvas needs a link's source node to exist; a link that names a node the graph lost is dropped from the
    // view rather than drawn as a dangling edge.
    std::erase_if(canvasLinks, [&](const UI::NodeCanvasLink& link)
    {
        return link.fromNode.empty() ||
            std::none_of(canvasNodes.begin(), canvasNodes.end(), [&](const UI::NodeCanvasNode& node) { return node.id == link.fromNode; });
    });

    m_canvas.SetGraph(std::move(canvasNodes), std::move(canvasLinks));
    const float canvasHeight = (std::min)(360.0f, (std::max)(220.0f, height * 0.5f));
    UI::NodeCanvasCallbacks canvasCallbacks;
    canvasCallbacks.onNodeSelected = [this, outputId](const std::string& id) {
        m_selected = id == outputId ? 0u : static_cast<uint64_t>(std::strtoull(id.c_str(), nullptr, 10));
    };
    canvasCallbacks.onNodeMoved = [this, document, outputId](const std::string& id, const Maths::Vector2 position) {
        if (id == outputId) return;
        MaterialGraphAsset current;
        if (!DeserializeMaterialGraph(document->Asset(), current, m_error)) return;
        if (auto* node = FindMaterialGraphNode(current, static_cast<uint64_t>(std::strtoull(id.c_str(), nullptr, 10))))
        {
            node->position = { position.x, position.y };
            if (!document->Apply(SerializeMaterialGraph(current), "Move material node")) m_error = document->Error();
            else m_error.clear();
        }
    };
    canvasCallbacks.onLinkCreated = [this, document, outputId](const UI::NodeCanvasLink& link) {
        MaterialGraphAsset current;
        if (!DeserializeMaterialGraph(document->Asset(), current, m_error)) return;
        const uint64_t sourceId = static_cast<uint64_t>(std::strtoull(link.fromNode.c_str(), nullptr, 10));
        if (!FindMaterialGraphNode(current, sourceId)) return;
        uint32_t output = 0u;
        if (const auto* source = FindMaterialGraphNode(current, sourceId))
            for (size_t index = 0u; index < source->customOutputs.size(); ++index)
                if (std::to_string(source->customOutputs[index].id) == link.fromPort) output = static_cast<uint32_t>(index);
        if (link.toNode == outputId)
        {
            current.outputs[link.toPort] = { sourceId, output };
        }
        else
        {
            const uint64_t destinationId = static_cast<uint64_t>(std::strtoull(link.toNode.c_str(), nullptr, 10));
            auto* destination = FindMaterialGraphNode(current, destinationId);
            if (!destination || WouldCycle(current, sourceId, destinationId)) return;
            destination->inputs[link.toPort] = { sourceId, output };
        }
        if (!document->Apply(SerializeMaterialGraph(current), "Connect material pin")) m_error = document->Error();
        else m_error.clear();
    };
    canvasCallbacks.onLinkDeleted = [this, document, outputId](const size_t index) {
        if (index >= m_linkPins.size()) return;
        MaterialGraphAsset current;
        if (!DeserializeMaterialGraph(document->Asset(), current, m_error)) return;
        const auto& [destination, pin] = m_linkPins[index];
        if (destination == outputId) current.outputs.erase(pin);
        else if (auto* node = FindMaterialGraphNode(current, static_cast<uint64_t>(std::strtoull(destination.c_str(), nullptr, 10))))
            node->inputs.erase(pin);
        else return;
        if (!document->Apply(SerializeMaterialGraph(current), "Disconnect material pin")) m_error = document->Error();
        else m_error.clear();
    };
    if (!m_canvasInitialized)
    {
        m_canvas.FitToContent({ (std::max)(width - 8.0f, 1.0f), canvasHeight });
        m_canvasInitialized = true;
    }
    auto canvasElement = m_canvas.Build({(std::max)(width - 8.0f, 1.0f), canvasHeight}, canvasCallbacks);
    form.Add(std::move(canvasElement), canvasHeight);



    const auto* selected = FindMaterialGraphNode(graph, m_selected);
    const auto nodeId = selected ? selected->id : 0;
    const auto nodeEdit = [&](std::string label, auto action) {
        return edit(std::move(label), [nodeId, action](auto& current, const meta::Variant& value) {
            auto* node = FindMaterialGraphNode(current, nodeId);
            if (!node) return false;
            action(current, *node, value);
            return true;
        });
    };
    if (selected)
    {
        form.Field(FormProperty("node-name", "Node name", InspectorPropertyKind::String), meta::Variant(selected->name),
            nodeEdit("Rename material node", [](auto&, auto& node, const meta::Variant& value) { node.name = value.GetValue<std::string>(); }));
        form.Field(TypeField("node-type", "Result type"), meta::Variant(int32_t(selected->type)), nodeEdit("Change result type",
            [](auto&, auto& node, const meta::Variant& value) { node.type = static_cast<MaterialGraphType>(value.GetValue<int32_t>()); }));
        const auto& data = selected->value;
        form.Field(FormProperty("constant", "Value", InspectorPropertyKind::Vector4), Maths::Vector4(data[0], data[1], data[2], data[3]),
            nodeEdit("Change node value", [](auto&, auto& node, const meta::Variant& value) {
                const auto v = value.GetValue<Maths::Vector4>(); node.value = {v.x, v.y, v.z, v.w};
            }));
        auto parameter = FormProperty("node-parameter", "Parameter", InspectorPropertyKind::Choice);
        parameter.choices.push_back({"0", "None", {}, true, meta::Variant(uint64_t{0})});
        for (const auto& entry : graph.parameters)
            parameter.choices.push_back({std::to_string(entry.id), entry.name, {}, true, meta::Variant(uint64_t(entry.id))});
        form.Field(std::move(parameter), meta::Variant(uint64_t(selected->parameter)), nodeEdit("Set node parameter",
            [](auto&, auto& node, const meta::Variant& value) { node.parameter = value.GetValue<uint64_t>(); }));
        if (selected->operation == "CustomHLSL")
        {
            auto code = FormProperty("node-code", "HLSL", InspectorPropertyKind::String);
            code.metadata.multiline = true;
            form.Field(std::move(code), meta::Variant(selected->code), nodeEdit("Edit custom HLSL",
                [](auto&, auto& node, const meta::Variant& value) { node.code = value.GetValue<std::string>(); }));
        }
        const auto comment = graph.comments.find(nodeId);
        form.Field(FormProperty("node-comment", "Comment", InspectorPropertyKind::String),
            meta::Variant(comment == graph.comments.end() ? std::string{} : comment->second), nodeEdit("Change node comment",
                [nodeId](auto& current, auto&, const meta::Variant& value) { current.comments[nodeId] = value.GetValue<std::string>(); }));
        form.Button("delete-node", "Delete Node", [this, nodeId, apply = edit("Delete material node", [nodeId](auto& current, const meta::Variant&) {
            if (!std::erase_if(current.nodes, [nodeId](const auto& node) { return node.id == nodeId; })) return false;
            for (auto& node : current.nodes) std::erase_if(node.inputs, [nodeId](const auto& link) { return link.second.node == nodeId; });
            std::erase_if(current.outputs, [nodeId](const auto& link) { return link.second.node == nodeId; });
            current.comments.erase(nodeId);
            return true;
        })] { apply({}, ~0ull); m_selected = 0; });
    }

    return form.Finish();
}
}
