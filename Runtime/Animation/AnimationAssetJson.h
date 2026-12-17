#pragma once

#include "Animation/Graph.h"
#include "Json/json.hpp"
#include "Serialize/AssetDefinitionSerializer.h"
#include <stdexcept>

namespace NLS::Animation
{
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Channel,interpolation,times,values,inTangents,outTangents)
using Json = nlohmann::json;
template<class T>
nlohmann::json WriteFields(const T& asset)
{
    return Core::AssetDefinitionSerializer::SerializeFields(meta::Variant(asset, meta::variant_policy::NoCopy {}));
}
template<class T>
void ReadFields(const nlohmann::json& source, T& value)
{
    meta::Variant target(value, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionSerializer::DeserializeFields(target, source);
}

// The source graph keeps numeric enums, fixed-size tuples and exact 64-bit links.
inline void to_json(Json& out, const Parameter& value)
{
    out = WriteFields(value);
    out.update({{"id", value.id}, {"type", value.type}, {"initial", value.initial}});
}
inline void from_json(const Json& in, Parameter& value)
{
    ReadFields(in, value);
    value.id = in.value("id", uint64_t {});
    value.type = in.value("type", ParameterType::Float);
    value.initial = in.value("initial", Value {});
}
inline void to_json(Json& out, const Condition& value)
{
    out = WriteFields(value);
    out["operation"] = value.operation;
    out["children"] = value.children;
}
inline void from_json(const Json& in, Condition& value)
{
    ReadFields(in, value);
    value.operation = in.value("operation", Compare::True);
    value.children = in.value("children", std::vector<Condition> {});
}
inline void WriteNodeTopology(Json& out, const Node& value)
{
    out.update({{"id", value.id}, {"kind", value.kind}, {"inputs", value.inputs},
        {"machine", value.machine}, {"position", value.position}});
}
inline void ReadNodeTopology(const Json& in, Node& value)
{
    value.id = in.value("id", uint64_t {});
    value.kind = in.value("kind", NodeKind::ReferencePose);
    value.inputs = in.value("inputs", std::vector<uint64_t> {});
    value.machine = in.value("machine", uint64_t {});
    value.position = in.value("position", std::array<float, 2> {});
}
inline void to_json(Json& out, const Node& value)
{
    out = WriteFields(value);
    WriteNodeTopology(out, value);
}
inline void from_json(const Json& in, Node& value)
{
    ReadFields(in, value);
    ReadNodeTopology(in, value);
}
inline void to_json(Json& out, const State& value)
{
    out = WriteFields(value);
    out.update({{"id", value.id}, {"pose", value.pose}});
}
inline void from_json(const Json& in, State& value)
{
    ReadFields(in, value);
    value.id = in.value("id", uint64_t {});
    value.pose = in.value("pose", uint64_t {});
}
inline void to_json(Json& out, const Transition& value)
{
    out = WriteFields(value);
    out.update({{"id", value.id}, {"from", value.from}, {"to", value.to},
        {"condition", value.condition}, {"curve", value.curve}});
}
inline void from_json(const Json& in, Transition& value)
{
    ReadFields(in, value);
    value.id = in.value("id", uint64_t {});
    value.from = in.value("from", uint64_t {});
    value.to = in.value("to", uint64_t {});
    value.condition = in.value("condition", Condition {});
    value.curve = in.value("curve", BlendCurve::Linear);
}
inline void to_json(Json& out, const StateMachine& value)
{
    out = WriteFields(value);
    out.update({{"id", value.id}, {"initial", value.initial},
        {"states", value.states}, {"transitions", value.transitions}});
}
inline void from_json(const Json& in, StateMachine& value)
{
    ReadFields(in, value);
    value.id = in.value("id", uint64_t {});
    value.initial = in.value("initial", uint64_t {});
    value.states = in.value("states", std::vector<State> {});
    value.transitions = in.value("transitions", std::vector<Transition> {});
}
inline void to_json(Json& out, const Curve& value)
{
    out = WriteFields(value);
    out["channel"] = value.channel;
}
inline void from_json(const Json& in, Curve& value)
{
    ReadFields(in, value);
    value.channel = in.value("channel", Channel {});
}
inline void to_json(Json& out, const Notify& value)
{
    out = WriteFields(value);
    out["id"] = value.id;
}
inline void from_json(const Json& in, Notify& value)
{
    ReadFields(in, value);
    value.id = in.value("id", uint64_t {});
}

inline void to_json(nlohmann::json& out, const GraphAsset& graph)
{
    out = WriteFields(graph);
    out["output"] = graph.output;
    out["parameters"] = graph.parameters;
    auto& nodes = out.at("nodes");
    for (size_t index = 0; index < graph.nodes.size(); ++index)
        WriteNodeTopology(nodes.at(index), graph.nodes[index]);
    out["machines"] = graph.machines;
}
inline void from_json(const nlohmann::json& in, GraphAsset& graph)
{
    ReadFields(in, graph);
    graph.output = in.value("output", uint64_t{});
    graph.parameters = in.value("parameters", std::vector<Parameter>{});
    if (const auto nodes = in.find("nodes"); nodes != in.end())
    {
        if (!nodes->is_array() || nodes->size() != graph.nodes.size())
            throw std::invalid_argument("Invalid animation graph nodes");
        for (size_t index = 0; index < graph.nodes.size(); ++index)
            ReadNodeTopology(nodes->at(index), graph.nodes[index]);
    }
    else graph.nodes.clear();
    graph.machines = in.value("machines", std::vector<StateMachine>{});
}
inline void to_json(nlohmann::json& out, const BlendSpaceAsset& blend) { out = WriteFields(blend); }
inline void from_json(const nlohmann::json& in, BlendSpaceAsset& blend) { ReadFields(in, blend); }
inline void to_json(nlohmann::json& out, const BoneMaskAsset& mask)
{
    out = WriteFields(mask);
    out["weights"] = mask.weights;
}
inline void from_json(const nlohmann::json& in, BoneMaskAsset& mask)
{
    ReadFields(in, mask);
    mask.weights = in.value("weights", std::map<std::string, float>{});
}
inline void to_json(nlohmann::json& out, const ClipAsset& clip)
{
    out = WriteFields(clip);
    out["curves"] = clip.curves;
    out["notifies"] = clip.notifies;
}
inline void from_json(const nlohmann::json& in, ClipAsset& clip)
{
    ReadFields(in, clip);
    clip.curves = in.value("curves", std::vector<Curve>{});
    clip.notifies = in.value("notifies", std::vector<Notify>{});
}
}
