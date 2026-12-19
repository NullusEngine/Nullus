#include "SceneImportPipeline.h"
#include <Animation/Animation.h>
#include <ModelData/ModelGeometry.h>
#include <Json/json.hpp>
#include <algorithm>
#include <map>
#include <set>
#include <tuple>
#include <unordered_set>

namespace NLS::Render
{
namespace
{
using Identity = Core::ImportedObjectIdentity;
using KeyMap = std::unordered_map<std::string, std::string>;

struct Candidate
{
    Identity identity;
    std::string* sourceKey;
    std::string match;
};

template<typename T>
std::string BufferFingerprint(const std::vector<T>& data)
{
    return Core::BuildArtifactStorageFileName(reinterpret_cast<const uint8_t*>(data.data()), data.size() * sizeof(T));
}

std::string ChannelFingerprint(const Animation::Channel& channel)
{
    return Core::BuildArtifactStorageFileName(std::to_string(static_cast<unsigned>(channel.interpolation)) +
        BufferFingerprint(channel.times) + BufferFingerprint(channel.values) +
        BufferFingerprint(channel.inTangents) + BufferFingerprint(channel.outTangents));
}

std::string ClipFingerprint(const Animation::Clip& clip)
{
    nlohmann::json tracks = nlohmann::json::array();
    for (const auto& track : clip.tracks)
        tracks.push_back({track.bone, ChannelFingerprint(track.translation),
            ChannelFingerprint(track.rotation), ChannelFingerprint(track.scale)});
    for (const auto& curve : clip.curves)
        tracks.push_back({curve.name, ChannelFingerprint(curve.channel)});
    return Core::BuildArtifactStorageFileName(nlohmann::json({clip.duration, tracks}).dump());
}

std::vector<Identity> ReadHistory(const Core::ArtifactManifest* previous)
{
    if (!previous) return {};
    if (!previous->objectIdentities.empty()) return previous->objectIdentities;
    std::map<std::pair<std::string, std::string>, Identity> rows;
    const auto add = [&](const std::string& key, std::string name, bool retired)
    {
        const auto colon = key.find(':');
        if (colon == std::string::npos) return;
        auto kind = key.substr(0, colon);
        if (kind != "mesh" && kind != "material" && kind != "texture" && kind != "skeleton" &&
            kind != "skin" && kind != "skinned-mesh" && kind != "morph-target" && kind != "animation") return;
        auto source = key.substr(colon + 1);
        if (kind == "mesh")
        {
            if (const auto primitive = ParsePrimitiveMeshSourceKey(source))
            {
                source = primitive->first;
                const auto suffix = " Primitive " + std::to_string(primitive->second);
                if (name.ends_with(suffix)) name.resize(name.size() - suffix.size());
            }
        }
        rows.try_emplace({kind, source}, Identity{kind, source, {}, {}, std::move(name), {}, retired});
    };
    for (const auto& asset : previous->subAssets) add(asset.subAssetKey, asset.displayName, false);
    for (const auto& key : previous->removedSubAssets) add(key, {}, true);
    std::vector<Identity> result;
    for (auto& [key, row] : rows) result.push_back(std::move(row));
    return result;
}

// Only one-to-one evidence may transfer an existing key. Match an entire group
// before assigning any new keys, so visiting an inserted record first cannot
// take an old key that belongs to a later record.
bool MatchGroup(const std::string& kind, std::vector<Candidate>& candidates,
    const std::vector<Identity>& history, bool seedLegacyKeys, ImportedScene& scene,
    KeyMap& replacements, std::string& error)
{
    std::set<std::string> reserved, used, original;
    std::vector<const Identity*> live;
    for (const auto& row : history)
        if (row.kind == kind)
        {
            reserved.insert(row.key);
            if (!row.retired) live.push_back(&row);
        }
    for (const auto& c : candidates)
        if (c.sourceKey->empty() || !original.insert(*c.sourceKey).second)
        {
            error = "Duplicate or empty imported " + kind + " source key: " + *c.sourceKey;
            return false;
        }
    using Field = std::string Identity::*;
    const Field fields[] {&Identity::sourceId, &Identity::path, &Identity::fingerprint, &Identity::name};
    std::vector<std::string> seeds(candidates.size());
    for (const auto field : fields)
    {
        std::unordered_map<std::string, size_t> counts;
        std::unordered_map<std::string, const Identity*> old;
        for (const auto* row : live)
        {
            const auto& value = row->*field;
            if (value.empty() || used.contains(row->key)) continue;
            if (!old.emplace(value, row).second) old[value] = nullptr;
        }
        for (const auto& c : candidates)
            if (!(c.identity.*field).empty()) ++counts[c.identity.*field];
        for (size_t i = 0; i < candidates.size(); ++i)
        {
            auto& c = candidates[i];
            const auto& value = c.identity.*field;
            if (value.empty()) continue;
            if (counts[value] != 1)
            {
                if (field == &Identity::sourceId)
                {
                    error = "Duplicate explicit " + kind + " identity: " + value;
                    return false;
                }
                continue;
            }
            if (seeds[i].empty()) seeds[i] = value;
            if (!c.match.empty()) continue;
            const auto found = old.find(value);
            if (found == old.end() || !found->second) continue;
            const auto& row = *found->second;
            if (!row.sourceId.empty() && !c.identity.sourceId.empty() && c.identity.sourceId != row.sourceId)
                continue;
            c.match = row.key;
            used.insert(row.key);
        }
    }

    size_t unmatchedCount = 0u;
    std::string firstUnmatchedDescription;
    for (size_t i = 0; i < candidates.size(); ++i)
    {
        auto& c = candidates[i];
        const auto source = *c.sourceKey;
        if (c.match.empty() && seedLegacyKeys && !reserved.contains(source) && !used.contains(source))
        {
            c.match = source;
            used.insert(source);
        }
        if (c.match.empty())
        {
            // No unique matching evidence (e.g. duplicate names and identical
            // geometry, which is normal for instanced set dressing): assign a
            // fresh deterministic identity instead of failing the whole import.
            // This mirrors RecycleFileID fallback generation.
            const auto seed = scene.sourceAssetId.ToString() + "/" + kind + "/" +
                (seeds[i].empty() ? source : seeds[i]);
            size_t generation = 0;
            do
                c.match = "id/" + Guid::NewDeterministic(seed + "/" + std::to_string(generation++)).ToString();
            while (reserved.contains(c.match) || used.contains(c.match));
            if (!live.empty() || seeds[i].empty() || generation > 1)
            {
                if (unmatchedCount == 0u)
                    firstUnmatchedDescription = "'" + c.identity.name + "' (" + source + ")";
                ++unmatchedCount;
            }
            used.insert(c.match);
        }
        c.identity.key = c.match;
        replacements.emplace(source, c.match);
        *c.sourceKey = c.match;
        scene.objectIdentities.push_back(std::move(c.identity));
    }
    if (unmatchedCount > 0u)
    {
        scene.diagnostics.push_back({"subasset-identity-unmatched",
            "Assigned new " + kind + " identities to " + std::to_string(unmatchedCount) +
            " unmatched record(s) during reimport; first: " + firstUnmatchedDescription + "."});
    }
    for (auto row : history)
        if (row.kind == kind && !used.contains(row.key))
        {
            row.retired = true;
            scene.objectIdentities.push_back(std::move(row));
        }
    return true;
}

void Remap(std::string& value, const KeyMap& keys)
{
    if (const auto found = keys.find(value); found != keys.end()) value = found->second;
}
}

void RecordModelGeometryFingerprints(ImportedScene& scene, const std::vector<ParsedMeshData>& meshes)
{
    // Parsed vertex streams contain exactly position/UV/normal/tangent/bitangent.
    // Hash their contents without names, material ordinals or object addresses.
    static_assert(sizeof(Vertex) == 14 * sizeof(float));
    std::unordered_map<std::string, std::vector<std::string>> parts;
    for (const auto& mesh : meshes)
    {
        const auto& key = mesh.sourceKey;
        parts[key].push_back(BufferFingerprint(mesh.vertices) + BufferFingerprint(mesh.indices));
    }
    for (auto& mesh : scene.meshes)
        if (auto part = parts.find(mesh.sourceKey); part != parts.end())
        {
            std::sort(part->second.begin(), part->second.end());
            mesh.fingerprint = Core::BuildArtifactStorageFileName(nlohmann::json(part->second).dump());
        }
}

bool StabilizeModelSubAssetIdentities(ImportedScene& scene, const Core::ArtifactManifest* previous,
    std::string& error, std::unordered_map<std::string, std::string>* parserMeshKeys, uint32_t sourceImporterVersion)
{
    const auto history = ReadHistory(previous);
    // v23 and earlier published the parser key verbatim. Seed exactly that key
    // on a cold migration so references saved in source scenes and graphs survive.
    const bool seedLegacyKeys = sourceImporterVersion <= 23 && (!previous || previous->objectIdentities.empty());
    std::map<std::string, std::vector<Candidate>> groups;
    std::map<std::string, KeyMap> keys;
    scene.objectIdentities.clear();
    if (parserMeshKeys) parserMeshKeys->clear();
    for (const auto& row : history) groups.try_emplace(row.kind);

    const auto add = [&](const std::string& kind, auto& record, std::string path = {})
    {
        if (record.sourceKey.empty()) record.sourceKey = record.name;
        const auto name = record.name == record.sourceKey ? std::string{} : record.name;
        groups[kind].push_back({{kind, {}, record.sourceIdentity, std::move(path), name, record.fingerprint},
            &record.sourceKey, {}});
    };
    const auto collect = [&](const std::string& kind, auto& records)
    {
        for (auto& record : records) add(kind, record);
    };
    std::unordered_map<std::string, std::string> geometry;
    std::unordered_map<std::string, size_t> sectionCounts;
    for (const auto& mesh : scene.meshes)
    {
        geometry.emplace(mesh.sourceKey, mesh.fingerprint);
        sectionCounts.emplace(mesh.sourceKey, mesh.primitives.size());
    }
    for (const auto& node : scene.nodes)
    {
        if (node.materialBindings.empty())
            continue;
        const auto count = sectionCounts.find(node.meshKey);
        if (count == sectionCounts.end() || node.materialBindings.size() != count->second)
        {
            error = "Material binding count does not match source sections for " + node.sourceKey;
            return false;
        }
    }
    for (auto& node : scene.nodes)
        if (node.fingerprint.empty())
            node.fingerprint = Core::BuildArtifactStorageFileName(nlohmann::json(
                {node.translation, node.rotation, node.scale, geometry[node.meshKey]}).dump());
    for (auto& texture : scene.textures)
        if (texture.fingerprint.empty())
            texture.fingerprint = texture.embeddedBytes.empty() ?
                Core::BuildArtifactStorageFileName(texture.mimeType + "/" + texture.uri) : BufferFingerprint(texture.embeddedBytes);
    for (auto& material : scene.materials)
        if (material.fingerprint.empty())
            material.fingerprint = Core::BuildArtifactStorageFileName(nlohmann::json(
                {material.pbrWorkflow, material.baseColorFactor, material.emissiveFactor, material.metallicFactor,
                    material.roughnessFactor, material.alphaMode, material.alphaCutoff, material.doubleSided}).dump());
    if (scene.animationData)
    {
        const auto& model = *scene.animationData;
        for (auto& skeleton : scene.skeletons)
            if (skeleton.fingerprint.empty()) skeleton.fingerprint = model.skeleton.Signature();
        for (auto& skin : scene.skins)
        {
            if (!skin.fingerprint.empty()) continue;
            const auto found = std::find_if(model.skins.begin(), model.skins.end(),
                [&](const auto& binding) { return binding.id == skin.sourceKey; });
            if (found != model.skins.end())
            {
                Animation::Model shape;
                auto& binding = shape.skins.emplace_back(*found);
                binding.id.clear(); binding.skeleton.clear(); binding.meshNode.clear();
                skin.fingerprint = BufferFingerprint(Animation::SerializeModel(shape));
            }
        }
    }
    // Meshes share their referencing node's hierarchy path as matching
    // evidence, mirroring the node path computed further below. Without it a
    // mesh only has name/fingerprint evidence, which duplicates easily.
    std::unordered_map<std::string, std::string> meshHierarchyPaths;
    {
        std::unordered_map<std::string, const ImportedSceneNode*> nodesByKeyForMeshPath;
        for (const auto& node : scene.nodes)
            nodesByKeyForMeshPath.emplace(node.sourceKey, &node);
        for (const auto& node : scene.nodes)
        {
            if (node.meshKey.empty() || meshHierarchyPaths.contains(node.meshKey))
                continue;
            std::unordered_set<const ImportedSceneNode*> ancestors;
            std::string path;
            for (const ImportedSceneNode* current = &node; current;)
            {
                if (!ancestors.insert(current).second)
                {
                    path.clear();
                    break;
                }
                if (current->name.empty() || current->name == current->sourceKey)
                {
                    path.clear();
                    break;
                }
                path = std::to_string(current->name.size()) + ":" + current->name + "/" + path;
                const auto parent = nodesByKeyForMeshPath.find(current->parentKey);
                current = parent == nodesByKeyForMeshPath.end() ? nullptr : parent->second;
            }
            if (!path.empty())
                meshHierarchyPaths.emplace(node.meshKey, std::move(path));
        }
    }
    for (auto& mesh : scene.meshes)
    {
        const auto foundPath = meshHierarchyPaths.find(mesh.sourceKey);
        add("mesh", mesh, foundPath == meshHierarchyPaths.end() ? std::string{} : foundPath->second);
    }
    collect("material", scene.materials);
    collect("texture", scene.textures);
    collect("skin", scene.skins);
    collect("skeleton", scene.skeletons);
    collect("morph-target", scene.morphTargets);

    std::unordered_map<std::string, const ImportedSceneNode*> nodes;
    for (const auto& node : scene.nodes) nodes.emplace(node.sourceKey, &node);
    for (auto& node : scene.nodes)
    {
        std::unordered_set<const ImportedSceneNode*> ancestors;
        std::string path;
        for (const ImportedSceneNode* current = &node; current;)
        {
            if (!ancestors.insert(current).second)
            {
                error = "Cycle in imported node hierarchy at " + node.sourceKey;
                return false;
            }
            if (current->name.empty() || current->name == current->sourceKey) { path.clear(); break; }
            path = std::to_string(current->name.size()) + ":" + current->name + "/" + path;
            const auto parent = nodes.find(current->parentKey);
            current = parent == nodes.end() ? nullptr : parent->second;
        }
        add("node", node, std::move(path));
    }

    std::vector<ImportedSceneNamedRecord> skinned;
    if (scene.animationData)
    {
        // Animation importers can filter takes. Publish only the clips that survived.
        auto sourceAnimations = std::move(scene.animations);
        scene.animations.clear();
        for (auto& clip : scene.animationData->clips)
        {
            auto found = std::find_if(sourceAnimations.begin(), sourceAnimations.end(),
                [&](const auto& row) { return row.sourceKey == clip.id; });
            ImportedSceneNamedRecord record = found == sourceAnimations.end() ? ImportedSceneNamedRecord{} : *found;
            record.sourceKey = clip.id;
            record.name = clip.name;
            record.fingerprint = ClipFingerprint(clip);
            scene.animations.push_back(std::move(record));
        }
        for (const auto& mesh : scene.animationData->meshes)
        {
            auto& record = skinned.emplace_back();
            record.sourceKey = mesh.id;
            record.name = mesh.name;
            record.fingerprint = Core::BuildArtifactStorageFileName(BufferFingerprint(mesh.vertices) + BufferFingerprint(mesh.indices));
        }
    }
    collect("animation", scene.animations);
    collect("skinned-mesh", skinned);
    for (auto& [kind, group] : groups)
        if (!MatchGroup(kind, group, history, seedLegacyKeys, scene, keys[kind], error)) return false;
    for (auto& node : scene.nodes)
    {
        Remap(node.parentKey, keys["node"]);
        Remap(node.meshKey, keys["mesh"]);
        Remap(node.skinKey, keys["skin"]);
        for (auto& binding : node.materialBindings)
            Remap(binding, keys["material"]);
    }
    for (auto& mesh : scene.meshes)
        for (auto& primitive : mesh.primitives) Remap(primitive.materialKey, keys["material"]);
    for (auto& material : scene.materials)
    {
        for (auto* texture : {&material.baseColorTextureKey, &material.metallicRoughnessTextureKey,
                 &material.normalTextureKey, &material.occlusionTextureKey, &material.emissiveTextureKey})
            Remap(*texture, keys["texture"]);
        for (auto& channel : material.materialChannels) Remap(channel.textureKey, keys["texture"]);
    }
    for (auto& skin : scene.skins)
    {
        Remap(skin.skeletonKey, keys["skeleton"]);
        for (auto& joint : skin.joints) Remap(joint, keys["node"]);
    }
    for (auto& morph : scene.morphTargets) Remap(morph.meshKey, keys["mesh"]);
    for (auto& animation : scene.animations)
        for (auto& target : animation.targets)
        {
            const auto separator = target.find(':');
            auto node = target.substr(0, separator);
            Remap(node, keys["node"]);
            target = node + (separator == std::string::npos ? "" : target.substr(separator));
        }
    if (scene.animationData)
    {
        for (auto& clip : scene.animationData->clips) Remap(clip.id, keys["animation"]);
        auto sections = std::move(scene.skinnedMeshSections);
        scene.skinnedMeshSections.clear();
        for (auto& mesh : scene.animationData->meshes)
        {
            const auto section = sections.find(mesh.id);
            Remap(mesh.id, keys["skinned-mesh"]);
            Remap(mesh.skin, keys["skin"]);
            if (section != sections.end())
                scene.skinnedMeshSections.emplace(mesh.id, section->second);
        }
        for (auto& skin : scene.animationData->skins) { Remap(skin.id, keys["skin"]); Remap(skin.meshNode, keys["node"]); }
    }
    if (previous && previous->primarySubAssetKey.starts_with("prefab:"))
        scene.sceneKey = previous->primarySubAssetKey.substr(7);
    if (parserMeshKeys) *parserMeshKeys = std::move(keys["mesh"]);
    std::sort(scene.objectIdentities.begin(), scene.objectIdentities.end(), [](const Identity& a, const Identity& b)
    { return std::tie(a.kind, a.key) < std::tie(b.kind, b.key); });
    error.clear();
    return true;
}
}
