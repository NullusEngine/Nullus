#include "Animation/Graph.h"

#include "Serialize/AssetDefinitionSerializer.h"
#include "Reflection/Variant.h"

#include <map>
#include <stdexcept>
#include <utility>

namespace NLS::Animation
{
namespace
{
void TransferParameter(Core::ObjectArchive& archive, Parameter& parameter)
{
    meta::Variant value(parameter, meta::variant_policy::NoCopy {});
    archive.TransferObject(value, { "initial" });
    archive.TransferSequence("initial", parameter.initial);
}

void TransferNode(Core::ObjectArchive& archive, Node& node)
{
    meta::Variant value(node, meta::variant_policy::NoCopy {});
    archive.TransferObject(value, { "position" });
    archive.TransferSequence("position", node.position);
}

void TransferGraphFields(Core::ObjectArchive& archive, GraphAsset& graph)
{
    meta::Variant value(graph, meta::variant_policy::NoCopy {});
    archive.TransferObject(value, { "parameters", "nodes" });
    archive.TransferSequence("parameters", graph.parameters, TransferParameter);
    archive.TransferSequence("nodes", graph.nodes, TransferNode);
}

void TransferBoneWeights(Core::ObjectArchive& archive, std::map<std::string, float>& weights)
{
    if (!archive.BeginObjectField("weights"))
        return;

    if (archive.IsWriting())
    {
        for (auto& [name, weight] : weights)
            archive.TransferField(name, weight);
    }
    else
    {
        std::map<std::string, float> restored;
        for (const auto& name : archive.GetFieldNames())
        {
            float weight = 0;
            archive.TransferField(name, weight);
            restored.emplace(name, weight);
        }
        weights = std::move(restored);
    }
    archive.EndObject();
}

void TransferCurve(Core::ObjectArchive& archive, Curve& curve)
{
    archive.TransferField("name", curve.name);
    if (!archive.BeginObjectField("channel"))
        return;

    archive.TransferField("interpolation", curve.channel.interpolation);
    archive.TransferSequence("times", curve.channel.times);
    archive.TransferSequence("values", curve.channel.values,
        [](Core::ObjectArchive& nested, Value& sample) { nested.TransferSequence(sample); });
    archive.TransferSequence("inTangents", curve.channel.inTangents,
        [](Core::ObjectArchive& nested, Value& sample) { nested.TransferSequence(sample); });
    archive.TransferSequence("outTangents", curve.channel.outTangents,
        [](Core::ObjectArchive& nested, Value& sample) { nested.TransferSequence(sample); });
    archive.EndObject();
}

void TransferClipFields(Core::ObjectArchive& archive, ClipAsset& clip)
{
    meta::Variant value(clip, meta::variant_policy::NoCopy {});
    archive.TransferObject(value, { "curves" });
    archive.TransferSequence("curves", clip.curves, TransferCurve);
}
}

void GraphAsset::Transfer(Core::ObjectArchive& archive)
{
    if (archive.IsWriting())
    {
        TransferGraphFields(archive, *this);
        return;
    }

    GraphAsset candidate;
    TransferGraphFields(archive, candidate);
    meta::Variant targetValue(*this, meta::variant_policy::NoCopy {});
    meta::Variant candidateValue(candidate, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionSerializer::CopyFields(targetValue, candidateValue);
    parameters = std::move(candidate.parameters);
    nodes = std::move(candidate.nodes);
}

void BoneMaskAsset::Transfer(Core::ObjectArchive& archive)
{
    if (archive.IsWriting())
    {
        meta::Variant value(*this, meta::variant_policy::NoCopy {});
        archive.TransferObject(value, { "weights" });
        TransferBoneWeights(archive, weights);
        return;
    }

    BoneMaskAsset candidate;
    meta::Variant candidateValue(candidate, meta::variant_policy::NoCopy {});
    archive.TransferObject(candidateValue, { "weights" });
    TransferBoneWeights(archive, candidate.weights);
    meta::Variant targetValue(*this, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionSerializer::CopyFields(targetValue, candidateValue);
    weights = std::move(candidate.weights);
}

void ClipAsset::Transfer(Core::ObjectArchive& archive)
{
    if (archive.IsWriting())
    {
        TransferClipFields(archive, *this);
        return;
    }

    ClipAsset candidate;
    TransferClipFields(archive, candidate);
    meta::Variant targetValue(*this, meta::variant_policy::NoCopy {});
    meta::Variant candidateValue(candidate, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionSerializer::CopyFields(targetValue, candidateValue);
    curves = std::move(candidate.curves);
}
}
