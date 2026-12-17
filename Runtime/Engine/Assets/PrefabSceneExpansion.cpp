#include "Assets/PrefabSceneExpansion.h"
#include "Serialize/ObjectGraphInstantiator.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace NLS::Engine
{
namespace
{
using Index = std::unordered_map<ObjectId, size_t>;
using IdMap = std::unordered_map<ObjectId, ObjectId>;

Index MakeIndex(const ObjectGraphDocument& document)
{
    Index index;
    index.reserve(document.objects.size());
    for (size_t i = 0; i < document.objects.size(); ++i) index.emplace(document.objects[i].id, i);
    return index;
}

PropertyValue* Property(ObjectRecord& record, const std::string& name)
{
    for (auto& property : record.properties) if (property.name == name) return &property.value;
    return nullptr;
}

const PropertyValue* Property(const ObjectRecord& record, const std::string& name)
{
    for (const auto& property : record.properties) if (property.name == name) return &property.value;
    return nullptr;
}

std::vector<ObjectId> Components(const ObjectRecord& record)
{
    std::vector<ObjectId> ids;
    const auto* value = Property(record, "components");
    if (value && value->GetKind() == PropertyValue::Kind::Array)
        for (const auto& item : value->GetArray())
            if (item.GetKind() == PropertyValue::Kind::OwnedReference) ids.push_back(item.GetObjectId());
    return ids;
}

void Remap(PropertyValue& value, const IdMap& ids, const std::unordered_map<int64_t, int64_t>& files)
{
    ObjectGraphReferenceRemap remap;
    remap.objectIds = ids;
    remap.localIdentifiers = files;
    value = ObjectGraphReferenceRemapper::RemapValue(std::move(value), remap);
}

class Expander
{
public:
    const PrefabGraphResolver& resolver;
    std::string& error;
    std::unordered_map<std::string, ObjectGraphDocument> cache;
    std::unordered_set<std::string> active;

    bool Visit(ObjectGraphDocument& document, size_t depth)
    {
        if (depth > 64) { error = "Prefab nesting exceeds 64 levels."; return false; }
        const auto instances = document.prefabInstances;
        for (const auto& instance : instances)
        {
            const auto identity = instance.sourcePrefab.guid.IsValid() ? instance.sourcePrefab.guid.ToString() : instance.sourcePrefab.filePath;
            const auto key = identity + ":" + std::to_string(instance.sourcePrefab.localIdentifierInFile);
            if (!instance.sourcePrefab.IsAsset()) { error = "Invalid Prefab source reference."; return false; }
            if (!cache.contains(key))
            {
                if (!active.insert(key).second) { error = "Prefab dependency cycle: " + key; return false; }
                auto source = resolver ? resolver(instance.sourcePrefab, error) : std::nullopt;
                if (!source) { if (error.empty()) error = "Missing cooked Prefab: " + key; return false; }
                if (source->format != "Nullus.ObjectGraph.Prefab") { error = "Cooked Prefab has an invalid format."; return false; }
                for (const auto& patch : source->overrides)
                    if (patch.type == PatchOperationType::AddPrefabInstance)
                    { error = "Prefab insertion patches must be materialized before runtime scene expansion."; return false; }
                *source = ObjectGraphInstantiator::ResolvePrefabOverrides(std::move(*source));
                if (!Visit(*source, depth + 1)) return false;
                active.erase(key);
                cache.emplace(key, std::move(*source));
            }
            auto source = cache.at(key);
            auto sourceIndex = MakeIndex(source);
            for (const auto& added : instance.addedObjects)
            {
                if (sourceIndex.contains(added.id)) { error = "Prefab added object duplicates a source id."; return false; }
                sourceIndex.emplace(added.id, source.objects.size());
                source.objects.push_back(added);
            }
            source.overrides = instance.modifications;
            for (const auto& patch : source.overrides)
            {
                if (patch.type == PatchOperationType::AddPrefabInstance)
                { error = "Prefab insertion patches must be materialized before runtime scene expansion."; return false; }
                if (!sourceIndex.contains(patch.target)) { error = "Prefab override targets a missing source object."; return false; }
            }
            source = ObjectGraphInstantiator::ResolvePrefabOverrides(std::move(source));
            if (!Merge(document, source, instance)) return false;
        }
        document.prefabInstances.clear();
        for (const auto& object : document.objects)
            if (object.state == ObjectRecordState::Stripped) { error = "Unresolved stripped Prefab object."; return false; }
        const auto diagnostics = document.Validate();
        if (diagnostics.HasErrors())
        {
            error = "Expanded Prefab graph is invalid.";
            for (const auto& item : diagnostics.GetItems()) error += " " + item.GetMessage();
            return false;
        }
        return true;
    }

private:
    bool Merge(ObjectGraphDocument& scene, const ObjectGraphDocument& source, const PrefabInstanceRecord& instance)
    {
        auto sceneIndex = MakeIndex(scene);
        const auto sourceIndex = MakeIndex(source);
        if (!sourceIndex.contains(source.root) || !sceneIndex.contains(instance.instanceRoot))
        { error = "Prefab instance root is missing."; return false; }
        std::unordered_map<int64_t,ObjectId> sceneIdsByFile;
        std::unordered_map<ObjectId,std::vector<ObjectId>> sceneChildren;
        for(const auto& record:scene.objects)sceneIdsByFile.emplace(record.localIdentifierInFile,record.id);
        for(const auto& record:scene.objects)
        {
            const auto* parent=Property(record,"parent");
            if(!parent||parent->GetKind()!=PropertyValue::Kind::ObjectReference)continue;
            const auto& reference=parent->GetObjectReference();
            if(reference.IsLocalObject())if(const auto found=sceneIdsByFile.find(reference.localIdentifierInFile);found!=sceneIdsByFile.end())
                sceneChildren[found->second].push_back(record.id);
        }
        IdMap ids;
        for (const auto& pair : instance.correspondence) ids[pair.sourceObject] = pair.instanceObject;
        for (const auto& pair : instance.addedCorrespondence) ids[pair.sourceObject] = pair.instanceObject;
        ids[source.root] = instance.instanceRoot;
        std::unordered_set<ObjectId> addedIds,usedSceneObjects;
        for(const auto& added:instance.addedObjects)addedIds.insert(added.id);
        for(const auto& [from,to]:ids)usedSceneObjects.insert(to);
        const auto name=[](const ObjectRecord& record)
        {
            const auto* value=Property(record,"name");
            return value&&value->GetKind()==PropertyValue::Kind::String?value->GetString():record.debugName;
        };
        // Scene-local additions can have different template and placeholder IDs.
        // Recover their existing identities through their mapped parent before
        // matching components, preserving references from other Scene objects.
        std::vector<ObjectId> owners;
        for(const auto& record:source.objects)if(ids.contains(record.id)&&sceneIndex.contains(ids.at(record.id)))owners.push_back(record.id);
        std::unordered_set<ObjectId> visitedOwners;
        for(size_t i=0;i<owners.size();++i)
        {
            const auto owner=owners[i];if(!visitedOwners.insert(owner).second)continue;
            const auto* children=Property(source.objects[sourceIndex.at(owner)],"children");
            if(!children||children->GetKind()!=PropertyValue::Kind::Array)continue;
            for(const auto& child:children->GetArray())
            {
                if(child.GetKind()!=PropertyValue::Kind::OwnedReference)continue;
                const auto childId=child.GetObjectId();
                if(!sourceIndex.contains(childId)||!addedIds.contains(childId)||ids.contains(childId))continue;
                const auto& added=source.objects[sourceIndex.at(childId)];
                std::optional<ObjectId> match;
                for(const auto& candidateId:sceneChildren[ids.at(owner)])
                {
                    const auto& candidate=scene.objects[sceneIndex.at(candidateId)];
                    if(usedSceneObjects.contains(candidateId)||candidate.state!=ObjectRecordState::Stripped||candidate.typeName!=added.typeName||name(candidate)!=name(added))continue;
                    if(match){error="Ambiguous scene-local Prefab child placeholders.";return false;}
                    match=candidateId;
                }
                if(match){ids.emplace(childId,*match);usedSceneObjects.insert(*match);owners.push_back(childId);}
            }
        }

        // Scene correspondence tracks GameObjects. Recover existing component
        // identities by owner and type/order, including duplicate component types.
        for (const auto& owner : source.objects)
        {
            const auto mappedOwner = ids.find(owner.id);
            if (mappedOwner == ids.end() || !sceneIndex.contains(mappedOwner->second)) continue;
            const auto previous = Components(scene.objects[sceneIndex.at(mappedOwner->second)]);
            std::unordered_set<ObjectId> matched;
            for (const auto& componentId : Components(owner))
                if (const auto mapped = ids.find(componentId); mapped != ids.end()) matched.insert(mapped->second);
            for (const auto& componentId : Components(owner))
            {
                if (ids.contains(componentId) || !sourceIndex.contains(componentId)) continue;
                const auto& component = source.objects[sourceIndex.at(componentId)];
                for (const auto& oldId : previous)
                {
                    if (matched.contains(oldId) || !sceneIndex.contains(oldId)) continue;
                    if (scene.objects[sceneIndex.at(oldId)].typeName != component.typeName) continue;
                    ids.emplace(componentId, oldId);
                    matched.insert(oldId);
                    break;
                }
            }
        }
        for(const auto& added:instance.addedObjects)ids.try_emplace(added.id,added.id);
        std::unordered_set<ObjectId> destinations;
        std::unordered_set<int64_t> usedFiles;
        for (const auto& record : scene.objects) usedFiles.insert(record.localIdentifierInFile);
        std::unordered_map<int64_t, int64_t> files;
        std::unordered_map<ObjectId, int64_t> destinationFiles;
        for (const auto& record : source.objects)
        {
            ids.try_emplace(record.id, ObjectId(NLS::Guid::NewDeterministic(
                "Prefab.Scene:" + instance.instanceRoot.GetGuid().ToString() + ":" + record.id.GetGuid().ToString())));
            const auto destination = ids.at(record.id);
            if (!destinations.insert(destination).second) { error = "Prefab correspondence contains duplicate destinations."; return false; }
            int64_t file = 0;
            if (const auto old = sceneIndex.find(destination); old != sceneIndex.end())
            {
                const auto& previous = scene.objects[old->second];
                if (previous.typeName != record.typeName) { error = "Prefab correspondence has incompatible object types."; return false; }
                file = previous.localIdentifierInFile;
            }
            if (!file)
            {
                file = MakeLocalIdentifierInFile(destination);
                while (!file || usedFiles.contains(file)) file = file == INT64_MAX ? 1 : file + 1;
                usedFiles.insert(file);
            }
            destinationFiles.emplace(record.id, file);
            if (record.localIdentifierInFile) files.emplace(record.localIdentifierInFile, file);
        }

        // root placement in the reference layout is scene-local; the Prefab still supplies
        // component values, scale and all explicitly recorded overrides.
        std::unordered_map<std::string, PropertyValue> rootPlacement;
        ObjectId sourceTransform;
        for (const auto& componentId : Components(source.objects[sourceIndex.at(source.root)]))
        {
            if (!sourceIndex.contains(componentId)) continue;
            if (!source.objects[sourceIndex.at(componentId)].typeName.ends_with("::TransformComponent")) continue;
            sourceTransform = componentId;
            const auto old = sceneIndex.find(ids.at(componentId));
            if (old != sceneIndex.end())
                for (const auto* name : {"localPosition", "localRotation"})
                    if (const auto* value = Property(scene.objects[old->second], name)) rootPlacement.emplace(name, *value);
            break;
        }
        std::unordered_set<ObjectId> previousStripped;
        std::unordered_set<ObjectId> otherInstanceRoots;
        for(const auto& other:scene.prefabInstances)if(other.instanceRoot!=instance.instanceRoot)otherInstanceRoots.insert(other.instanceRoot);
        std::optional<PropertyValue> rootParent;
        if(const auto* parent=Property(scene.objects[sceneIndex.at(instance.instanceRoot)],"parent"))rootParent=*parent;
        std::function<void(const ObjectId&)> collect = [&](const ObjectId& id)
        {
            if(otherInstanceRoots.contains(id))return;
            const auto found = sceneIndex.find(id);
            if (found == sceneIndex.end() || scene.objects[found->second].state != ObjectRecordState::Stripped ||
                !previousStripped.insert(id).second) return;
            std::function<void(const PropertyValue&)> owned = [&](const PropertyValue& value)
            {
                if (value.GetKind() == PropertyValue::Kind::OwnedReference) collect(value.GetObjectId());
                else if (value.GetKind() == PropertyValue::Kind::Array) for (const auto& item : value.GetArray()) owned(item);
                else if (value.GetKind() == PropertyValue::Kind::Object) for (const auto& item : value.GetObject()) owned(item.second);
            };
            for (const auto& property : scene.objects[found->second].properties) owned(property.value);
            if(const auto children=sceneChildren.find(id);children!=sceneChildren.end())
                for(const auto& child:children->second)collect(child);
        };
        collect(instance.instanceRoot);
        if (scene.objects.size() + source.objects.size() > 1000000)
        { error = "Expanded Prefab scene exceeds the object limit."; return false; }
        for (auto record : source.objects)
        {
            const auto sourceId = record.id;
            record.id = ids.at(sourceId);
            record.localIdentifierInFile = destinationFiles.at(sourceId);
            for (auto& property : record.properties) Remap(property.value, ids, files);
            if(sourceId==source.root&&rootParent)
                if(auto* parent=Property(record,"parent"))*parent=*rootParent;
            if (sourceId == sourceTransform)
                for (const auto& [name, value] : rootPlacement)
                    if (auto* property = Property(record, name)) *property = value;
            if (const auto old = sceneIndex.find(record.id); old != sceneIndex.end()) scene.objects[old->second] = std::move(record);
            else { sceneIndex.emplace(record.id, scene.objects.size()); scene.objects.push_back(std::move(record)); }
        }
        std::erase_if(scene.objects, [&](const auto& record) { return previousStripped.contains(record.id) && !destinations.contains(record.id); });
        for(auto& record:scene.objects)if(auto* objects=Property(record,"gameObjects");objects&&objects->GetKind()==PropertyValue::Kind::Array)
            std::erase_if(objects->GetMutableArray(),[&](const auto& value){return value.GetKind()==PropertyValue::Kind::OwnedReference&&previousStripped.contains(value.GetObjectId())&&!destinations.contains(value.GetObjectId());});
        return true;
    }
};
}

bool ExpandPrefabInstances(ObjectGraphDocument& document, const PrefabGraphResolver& resolver, std::string& error)
{
    error.clear();
    if (document.objects.size() > 1000000) { error = "Prefab scene exceeds the object limit."; return false; }
    if (document.prefabInstances.empty())
    {
        if (std::none_of(document.objects.begin(), document.objects.end(), [](const auto& object) { return object.state == ObjectRecordState::Stripped; }))
            return true;
    }
    auto expanded = document;
    const auto authoringDiagnostics = expanded.Validate();
    if (authoringDiagnostics.HasErrors())
    {
        error = "Cannot expand an invalid authoring scene graph.";
        for (const auto& diagnostic : authoringDiagnostics.GetItems())
            error += " " + diagnostic.GetMessage();
        return false;
    }
    Expander expander {resolver, error};
    if (!expander.Visit(expanded, 0)) return false;
    document = std::move(expanded);
    return true;
}
}
