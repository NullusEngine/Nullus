#include "Assets/AssetReference.h"
#include "PhysicsAssetCompiler.h"
#include <Assets/StructuredArtifactCodec.h>
#include <Json/json.hpp>
#include <Platform/Process/Process.h>
#include <Serialize/ObjectGraphDocument.h>
#include <Serialize/AssetDefinitionSerializer.h>
#include <Reflection/Field.h>
#include <Reflection/RuntimeMetaProperties.h>
#include <Reflection/Variant.h>
#include <array>
#include <cmath>
#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>

namespace NLS::Engine
{
namespace
{
using Json=nlohmann::json;
Json Parse(std::string_view text)
{
    if (text.empty() || text.size()>64u*1024u*1024u) throw std::runtime_error("Physics source is empty or exceeds 64 MiB.");
    std::vector<std::set<std::string>> keys;
    auto result=Json::parse(text.begin(),text.end(),[&](int depth,Json::parse_event_t event,Json& value)
    {
        if(depth>32) throw std::runtime_error("Physics source nesting exceeds 32 levels.");
        if (event==Json::parse_event_t::object_start) keys.emplace_back();
        else if (event==Json::parse_event_t::key && !keys.back().insert(value.get<std::string>()).second)
            throw std::runtime_error("Duplicate physics source field: "+value.get<std::string>());
        else if (event==Json::parse_event_t::object_end) keys.pop_back();
        return true;
    });
    if (!result.is_object() || !result.contains("version") || !result["version"].is_number_integer() || result["version"]!=1)
        throw std::runtime_error("Physics source requires object schema version 1.");
    return result;
}
void Fields(const Json& object,std::initializer_list<std::string_view> allowed)
{
    if (!object.is_object()) throw std::runtime_error("Physics source must be an object.");
    for(auto it=object.begin();it!=object.end();++it)
        if(std::find(allowed.begin(),allowed.end(),it.key())==allowed.end()) throw std::runtime_error("Unknown physics source field: "+it.key());
}
void DefinitionFields(const Json& object, const meta::Variant& definition,
    std::initializer_list<std::string_view> specialized = {})
{
    if (!object.is_object()) throw std::runtime_error("Physics source must be an object.");
    const auto type = definition.GetType();
    if (!type.IsValid()) throw std::runtime_error("Physics definition has no reflected type.");
    const auto fields = type.GetAllFields();
    for (auto it = object.begin(); it != object.end(); ++it)
    {
        if (std::find(specialized.begin(), specialized.end(), it.key()) != specialized.end())
            continue;
        const auto field = std::find_if(fields.begin(), fields.end(), [&](const meta::Field& candidate)
        {
            if (candidate.GetName() == it.key()) return true;
            const auto* previous = candidate.GetMeta().GetProperty<meta::FormerlySerializedAs>();
            return previous != nullptr && previous->name == it.key();
        });
        if (field == fields.end()) throw std::runtime_error("Unknown physics source field: " + it.key());
    }
}
float Number(const Json& value)
{
    if (!value.is_number()) throw std::runtime_error("Physics numeric field has the wrong type.");
    const auto number=value.get<double>();
    if (!std::isfinite(number) || std::abs(number)>std::numeric_limits<float>::max()) throw std::runtime_error("Physics number is not finite or representable.");
    return static_cast<float>(number);
}
uint32_t Integer(const Json& value,uint32_t maximum)
{
    if(!value.is_number_integer() || (value.is_number_integer() && !value.is_number_unsigned() && value.get<int64_t>()<0))
        throw std::runtime_error("Physics integer field must be nonnegative.");
    const auto result=value.get<uint64_t>(); if(result>maximum) throw std::runtime_error("Physics integer field exceeds its limit.");
    return static_cast<uint32_t>(result);
}
Maths::Vector3 Vector(const Json& value)
{
    if(!value.is_array() || value.size()!=3) throw std::runtime_error("Physics vector requires exactly three numbers.");
    return {Number(value[0]),Number(value[1]),Number(value[2])};
}
constexpr std::array kCombineModes {
    std::pair{"average", Physics::MaterialCombineMode::Average},
    std::pair{"minimum", Physics::MaterialCombineMode::Minimum},
    std::pair{"multiply", Physics::MaterialCombineMode::Multiply},
    std::pair{"maximum", Physics::MaterialCombineMode::Maximum}};

Physics::MaterialCombineMode Combine(const std::string_view value)
{
    for (const auto& [name, mode] : kCombineModes)
        if (value == name) return mode;
    throw std::runtime_error("Unknown physics combine mode.");
}
bool ReadPhysicsMaterialDefinitionSource(std::string_view source, const Core::AssetId& assetId,
    const Core::AssetTypeId& assetTypeId, std::string_view schemaId, uint32_t schemaVersion,
    PhysicsMaterialDefinition& definition, std::string& error);
}
std::string PhysicsCookingFingerprint() { return "physics-assets2:"+Physics::CookedCollisionMesh::CompatibilityTag(); }
namespace
{
ObjectIdentifier Reference(const Json& value,const char* subAssetKey)
{
    Fields(value,{"guid","fileID","type","path"});
    const auto guid=Guid::Parse(value.at("guid").get<std::string>());
    if(!guid.IsValid()) throw std::runtime_error("Shape resource reference requires a nonzero GUID.");
    auto result=ObjectIdentifier::Asset(AssetId(guid),MakeLocalIdentifierInFile(guid,subAssetKey));
    if(value.contains("fileID"))
    {
        const auto& id=value["fileID"];
        if(!id.is_number_integer() || (id.is_number_unsigned() && id.get<uint64_t>()>uint64_t(INT64_MAX)) ||
            id.get<int64_t>()!=result.localIdentifierInFile)
            throw std::runtime_error("Shape reference fileID does not match the resource's stable main subasset.");
    }
    if(value.contains("type")) result.fileType=static_cast<FileType>(Integer(value["type"],3));
    if(value.contains("path"))
    {
        if (!value["path"].is_string()) throw std::runtime_error("Shape resource path must be a string.");
        result.filePath = value["path"].get<std::string>();
    }
    if(!result.IsAsset()) throw std::runtime_error("Shape resources require an asset file type.");
    return result;
}
enum ShapeField : uint32_t { ExtentsField = 1u, RadiusField = 2u, HeightField = 4u, MeshField = 8u };
struct ShapeRule
{
    std::string_view name;
    Physics::CollisionGeometryType3D geometry;
    uint32_t fields;
};
constexpr std::array kShapeRules {
    ShapeRule{"box", Physics::CollisionGeometryType3D::Box, ExtentsField},
    ShapeRule{"sphere", Physics::CollisionGeometryType3D::Sphere, RadiusField},
    ShapeRule{"capsule", Physics::CollisionGeometryType3D::Capsule, RadiusField | HeightField},
    ShapeRule{"cylinder", Physics::CollisionGeometryType3D::Cylinder, RadiusField | HeightField},
    ShapeRule{"mesh", Physics::CollisionGeometryType3D::CookedMesh, MeshField}};
constexpr std::array kShapeCommonFields {
    std::string_view{"id"}, std::string_view{"type"}, std::string_view{"position"},
    std::string_view{"rotation"}, std::string_view{"scale"}, std::string_view{"material"}};
constexpr std::array kShapeGeometryFields {
    std::pair{std::string_view{"halfExtents"}, uint32_t{ExtentsField}},
    std::pair{std::string_view{"radius"}, uint32_t{RadiusField}},
    std::pair{std::string_view{"halfHeight"}, uint32_t{HeightField}},
    std::pair{std::string_view{"mesh"}, uint32_t{MeshField}}};

const ShapeRule& FindShapeRule(const std::string_view name)
{
    const auto found = std::find_if(kShapeRules.begin(), kShapeRules.end(),
        [name](const ShapeRule& rule) { return rule.name == name; });
    if (found == kShapeRules.end()) throw std::runtime_error("Unknown shape resource geometry type.");
    return *found;
}

void ValidateShapeFields(const Json& value, const ShapeRule& rule)
{
    if (!value.is_object()) throw std::runtime_error("Physics source must be an object.");
    for (auto item = value.begin(); item != value.end(); ++item)
    {
        if (std::find(kShapeCommonFields.begin(), kShapeCommonFields.end(), item.key()) != kShapeCommonFields.end())
            continue;
        const auto field = std::find_if(kShapeGeometryFields.begin(), kShapeGeometryFields.end(),
            [&](const auto& entry) { return entry.first == item.key(); });
        if (field == kShapeGeometryFields.end() || !(rule.fields & field->second))
            throw std::runtime_error("Unknown physics source field: " + item.key());
    }
}

void NormalizeShapeVector(Json& value, const char* name, const size_t count)
{
    const auto field = value.find(name);
    if (field == value.end()) return;
    if (!field->is_array() || field->size() != count)
        throw std::runtime_error(count == 4 ? "Shape rotation requires a quaternion with four numbers."
                                            : "Physics vector requires exactly three numbers.");
    constexpr std::array components {"x", "y", "z", "w"};
    Json reflected = Json::object();
    for (size_t index = 0; index < count; ++index)
        reflected[components[index]] = Number(field->at(index));
    *field = std::move(reflected);
}

void NormalizeShapeReference(Json& value, const char* name, const char* subAssetKey)
{
    const auto field = value.find(name);
    if (field == value.end()) return;
    const auto identifier = Reference(*field, subAssetKey);
    PhysicsShapeReference reference;
    reference.asset.guid = identifier.guid.ToString();
    reference.asset.subAssetKey = subAssetKey;
    reference.asset.path = identifier.filePath;
    reference.fileType = static_cast<int32_t>(identifier.fileType);
    *field = Core::AssetDefinitionSerializer::SerializeFields(meta::Variant(reference, meta::variant_policy::NoCopy {}));
}

void ReadShapeDefinition(const Json& root, PhysicsShapeDefinition& definition)
{
    meta::Variant target(definition, meta::variant_policy::NoCopy {});
    DefinitionFields(root, target);
    if (!root.contains("version") || !root["version"].is_number_integer() || root["version"] != 1)
        throw std::runtime_error("Physics source requires object schema version 1.");
    const auto& parts = root.at("shapes");
    if (!parts.is_array() || parts.empty() || parts.size() > Physics::MaxCompoundShapes3D)
        throw std::runtime_error("Shape resource requires between 1 and 256 parts.");

    auto normalized = root;
    normalized["shapes"] = Json::array();
    for (const auto& source : parts)
    {
        if (!source.is_object()) throw std::runtime_error("Physics source must be an object.");
        const auto& rule = FindShapeRule(source.at("type").get<std::string>());
        ValidateShapeFields(source, rule);
        Integer(source.at("id"), UINT32_MAX);
        auto part = source;
        NormalizeShapeVector(part, "position", 3);
        NormalizeShapeVector(part, "scale", 3);
        NormalizeShapeVector(part, "rotation", 4);
        NormalizeShapeVector(part, "halfExtents", 3);
        NormalizeShapeReference(part, "material", "physics-material:main");
        if (rule.fields & MeshField)
        {
            if (!part.contains("mesh")) throw std::runtime_error("Shape mesh reference is missing.");
            NormalizeShapeReference(part, "mesh", "collision-mesh:main");
        }
        normalized["shapes"].push_back(std::move(part));
    }
    Core::AssetDefinitionSerializer::DeserializeFields(target, normalized, {"version", "shapes"});
}

bool EmptyShapeReference(const PhysicsShapeReference& reference)
{
    const auto& asset = reference.asset;
    return asset.guid.empty() && asset.path.empty() && asset.subAssetKey.empty() && asset.localId == 0;
}

ObjectIdentifier ResolveShapeReference(const PhysicsShapeReference& reference, const char* subAssetKey)
{
    const auto& asset = reference.asset;
    const auto guid = Guid::TryParse(asset.guid);
    if (!guid || !guid->IsValid()) throw std::runtime_error("Shape resource reference requires a nonzero GUID.");
    if (!asset.subAssetKey.empty() && asset.subAssetKey != subAssetKey)
        throw std::runtime_error("Shape resource reference has an incompatible subasset key.");
    const auto localId = MakeLocalIdentifierInFile(*guid, subAssetKey);
    if (asset.localId != 0 && asset.localId != localId)
        throw std::runtime_error("Shape reference fileID does not match the resource's stable main subasset.");
    auto result = ObjectIdentifier::Asset(AssetId(*guid), localId, asset.path);
    result.fileType = static_cast<FileType>(reference.fileType);
    if (!result.IsAsset()) throw std::runtime_error("Shape resources require an asset file type.");
    return result;
}

std::shared_ptr<const PhysicsShapeData> BuildShapeData(const PhysicsShapeDefinition& definition)
{
    if (definition.version != 1u) throw std::runtime_error("Physics source requires object schema version 1.");
    if (definition.shapes.empty() || definition.shapes.size() > Physics::MaxCompoundShapes3D)
        throw std::runtime_error("Shape resource requires between 1 and 256 parts.");
    auto result = std::make_shared<PhysicsShapeData>();
    result->parts.reserve(definition.shapes.size());
    std::set<uint32_t> ids;
    for (const auto& source : definition.shapes)
    {
        const auto& rule = FindShapeRule(source.type);
        if (!source.id || !ids.insert(source.id).second)
            throw std::runtime_error("Shape part IDs must be positive and unique.");
        PhysicsShapePart part;
        part.id = source.id;
        part.geometry.type = rule.geometry;
        part.position = source.position;
        part.scale = source.scale;
        for (const auto value : {part.position.x, part.position.y, part.position.z})
            if (!std::isfinite(value) || std::abs(value) > 1e7f)
                throw std::runtime_error("Shape part position is out of range.");
        for (const auto value : {part.scale.x, part.scale.y, part.scale.z})
            if (!std::isfinite(value) || std::abs(value) < 1e-6f || std::abs(value) > 1e7f)
                throw std::runtime_error("Shape part scale is out of range.");
        const std::array rotation {source.rotation.x, source.rotation.y, source.rotation.z, source.rotation.w};
        double length = 0;
        for (const auto value : rotation)
        {
            if (!std::isfinite(value)) throw std::runtime_error("Shape rotation is not finite.");
            length += double(value) * value;
        }
        if (length < 1e-12) throw std::runtime_error("Shape rotation quaternion is degenerate.");
        const double divisor = std::sqrt(length) * (rotation[3] < 0 ? -1 : 1);
        part.rotation = {float(rotation[0] / divisor), float(rotation[1] / divisor),
                         float(rotation[2] / divisor), float(rotation[3] / divisor)};

        if (rule.fields & ExtentsField)
        {
            const auto v = source.halfExtents;
            for (const auto value : {v.x, v.y, v.z})
                if (!std::isfinite(value) || value < 1e-6f || value > 1e7f)
                    throw std::runtime_error("Shape box half extents are out of range.");
            part.geometry.halfExtents = v;
        }
        if (rule.fields & RadiusField)
        {
            if (!std::isfinite(source.radius) || source.radius < 1e-6f || source.radius > 1e7f)
                throw std::runtime_error("Physics field is out of range: radius");
            part.geometry.radius = source.radius;
        }
        if (rule.fields & HeightField)
        {
            const auto minimum = rule.geometry == Physics::CollisionGeometryType3D::Cylinder ? 1e-6f : 0.0f;
            if (!std::isfinite(source.halfHeight) || source.halfHeight < minimum || source.halfHeight > 1e7f)
                throw std::runtime_error("Physics field is out of range: halfHeight");
            part.geometry.halfHeight = source.halfHeight;
        }
        if (rule.fields & MeshField)
            part.collisionMesh = ResolveShapeReference(source.mesh, "collision-mesh:main");
        if (!EmptyShapeReference(source.material))
            part.material = ResolveShapeReference(source.material, "physics-material:main");
        result->parts.push_back(std::move(part));
    }
    std::sort(result->parts.begin(), result->parts.end(),
        [](const auto& lhs, const auto& rhs) { return lhs.id < rhs.id; });
    return result;
}
Json CanonicalReference(const ObjectIdentifier& ref)
{ return {{"guid",ref.guid.ToString()},{"fileID",ref.localIdentifierInFile},{"type",static_cast<int32_t>(ref.fileType)}}; }
Json CanonicalShape(const PhysicsShapeData& data)
{
    Json parts=Json::array();
    for(const auto& part:data.parts)
    {
        const auto& geometry=part.geometry;
        Json value={{"id",part.id},{"position",{part.position.x,part.position.y,part.position.z}},
            {"scale",{part.scale.x,part.scale.y,part.scale.z}},{"rotation",{part.rotation.x,part.rotation.y,part.rotation.z,part.rotation.w}}};
        if(geometry.type==Physics::CollisionGeometryType3D::Box)
        { value["type"]="box"; value["halfExtents"]={geometry.halfExtents.x,geometry.halfExtents.y,geometry.halfExtents.z}; }
        else if(geometry.type==Physics::CollisionGeometryType3D::CookedMesh)
        {
            value["type"]="mesh"; value["mesh"]=CanonicalReference(part.collisionMesh);
        }
        else
        {
            value["type"]=geometry.type==Physics::CollisionGeometryType3D::Sphere?"sphere":
                geometry.type==Physics::CollisionGeometryType3D::Capsule?"capsule":"cylinder";
            value["radius"]=geometry.radius;
            if(geometry.type!=Physics::CollisionGeometryType3D::Sphere) value["halfHeight"]=geometry.halfHeight;
        }
        if(part.material.IsAsset())
        {
            value["material"] = CanonicalReference(part.material);
        }
        parts.push_back(std::move(value));
    }
    return {{"version",1},{"shapes",std::move(parts)}};
}

void CompileShapeArtifact(const PhysicsShapeDefinition& definition, Core::ArtifactPayload& result)
{
    const auto data = BuildShapeData(definition);
    const auto text = CanonicalShape(*data).dump();
    result.payload.assign(text.begin(), text.end());
    result.artifactType = Core::ArtifactType::PhysicsShape;
    result.loaderId = "physics-shape";
    result.subAssetKey = "physics-shape:main";

    std::vector<Core::AssetReference> references;
    Core::CollectAssetReferences(meta::Variant(definition, meta::variant_policy::NoCopy {}), references);
    for (const auto& reference : references)
    {
        const auto guid = Guid::TryParse(reference.guid);
        if (!guid || !guid->IsValid()) throw std::runtime_error("Shape resource reference requires a nonzero GUID.");
        Core::AddAssetReferenceDependency(result.dependencies, Core::AssetId(*guid),
            reference.subAssetKey, {}, reference.localId);
    }
}

constexpr std::array kCollisionMeshKinds {
    std::pair{"convex", Physics::CollisionMeshKind::Convex},
    std::pair{"triangle", Physics::CollisionMeshKind::Triangle},
    std::pair{"heightfield", Physics::CollisionMeshKind::HeightField}};

Physics::CollisionMeshKind ValidateCollisionMeshDefinition(const CollisionMeshDefinition& definition)
{
    if (definition.version != 1u)
        throw std::runtime_error("Physics source requires object schema version 1.");
    const auto kind = std::find_if(kCollisionMeshKinds.begin(), kCollisionMeshKinds.end(),
        [&](const auto& candidate) { return definition.kind == candidate.first; });
    if (kind == kCollisionMeshKinds.end()) throw std::runtime_error("Unknown collision mesh kind.");

    struct Limit { const char* name; float value; float minimum; float maximum; };
    const std::array limits {
        Limit{"weldTolerance", definition.weldTolerance, 0.0f, 1000.0f},
        Limit{"rowSpacing", definition.rowSpacing, 1e-4f, 1e7f},
        Limit{"columnSpacing", definition.columnSpacing, 1e-4f, 1e7f}};
    for (const auto& field : limits)
        if (!std::isfinite(field.value) || field.value < field.minimum || field.value > field.maximum)
            throw std::runtime_error(std::string("Physics field is out of range: ") + field.name);
    if (definition.rows > (1u << 20) || definition.columns > (1u << 20) || definition.convexVertexLimit > 255u)
        throw std::runtime_error("Physics integer field exceeds its limit.");
    if (definition.vertices.size() > (1u << 20) || definition.indices.size() > 3u * (1u << 20) ||
        definition.heights.size() > (1u << 20))
        throw std::runtime_error("Collision geometry array exceeds its limit.");
    const auto finiteVector = [](const Maths::Vector3& value)
        { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); };
    if (!finiteVector(definition.bakeScale) ||
        !std::all_of(definition.vertices.begin(), definition.vertices.end(), finiteVector) ||
        !std::all_of(definition.heights.begin(), definition.heights.end(), [](float value) { return std::isfinite(value); }))
        throw std::runtime_error("Physics geometry contains a nonfinite number.");
    return kind->second;
}

Physics::CollisionMeshSource MakeCollisionMeshSource(CollisionMeshDefinition& definition)
{
    Physics::CollisionMeshSource source;
    source.kind = ValidateCollisionMeshDefinition(definition);
    source.vertices = std::move(definition.vertices);
    source.indices = std::move(definition.indices);
    source.heights = std::move(definition.heights);
    source.rows = definition.rows;
    source.columns = definition.columns;
    source.rowSpacing = definition.rowSpacing;
    source.columnSpacing = definition.columnSpacing;
    source.bakeScale = definition.bakeScale;
    source.weldVertices = definition.weldVertices;
    source.weldTolerance = definition.weldTolerance;
    source.convexVertexLimit = definition.convexVertexLimit;
    return source;
}
}

void PhysicsShapeDefinition::Transfer(Core::ObjectArchive& archive)
{
    const auto transferVector = [](Core::ObjectArchive& nested, const std::string_view field,
        Maths::Vector3& value)
    {
        std::array<float, 3> components { value.x, value.y, value.z };
        nested.TransferSequence(field, components);
        if (nested.IsReading())
            value = { components[0], components[1], components[2] };
    };
    const auto transferRotation = [](Core::ObjectArchive& nested, const std::string_view field,
        Maths::Quaternion& value)
    {
        std::array<float, 4> components { value.x, value.y, value.z, value.w };
        nested.TransferSequence(field, components);
        if (nested.IsReading())
            value = { components[0], components[1], components[2], components[3] };
    };
    const auto transferReference = [](Core::ObjectArchive& nested, const std::string_view field,
        PhysicsShapeReference& reference, const char* subAssetKey)
    {
        if (nested.IsWriting() && EmptyShapeReference(reference))
            return;
        if (!nested.BeginObjectField(field))
            return;

        if (nested.IsWriting())
        {
            const auto identifier = ResolveShapeReference(reference, subAssetKey);
            auto guid = identifier.guid.ToString();
            auto fileId = identifier.localIdentifierInFile;
            auto type = static_cast<int32_t>(identifier.fileType);
            auto path = identifier.filePath;
            nested.TransferField("guid", guid);
            nested.TransferField("fileID", fileId);
            nested.TransferField("type", type);
            if (!path.empty())
                nested.TransferField("path", path);
        }
        else
        {
            static constexpr std::array<std::string_view, 4> allowed { "guid", "fileID", "type", "path" };
            for (const auto& name : nested.GetFieldNames())
                if (std::find(allowed.begin(), allowed.end(), name) == allowed.end())
                    throw std::invalid_argument("Unknown physics shape reference field: " + name);

            std::string guid;
            int64_t fileId = 0;
            int32_t type = reference.fileType;
            std::string path;
            nested.TransferField("guid", guid);
            if (nested.HasField("fileID"))
                nested.TransferField("fileID", fileId);
            if (nested.HasField("type"))
                nested.TransferField("type", type);
            if (nested.HasField("path"))
                nested.TransferField("path", path);

            const auto parsed = Guid::TryParse(guid);
            if (!parsed || !parsed->IsValid())
                throw std::invalid_argument("Shape resource reference requires a nonzero GUID.");
            const auto stableFileId = MakeLocalIdentifierInFile(*parsed, subAssetKey);
            if (fileId != 0 && fileId != stableFileId)
                throw std::invalid_argument("Shape reference fileID does not match the resource's stable main subasset.");

            reference.asset.guid = parsed->ToString();
            reference.asset.subAssetKey = subAssetKey;
            reference.asset.localId = stableFileId;
            reference.asset.path = std::move(path);
            reference.fileType = type;
        }
        nested.EndObject();
    };
    const auto transferPart = [&](Core::ObjectArchive& nested, PhysicsShapePartDefinition& part)
    {
        meta::Variant reflected(part, meta::variant_policy::NoCopy {});
        nested.TransferObject(reflected,
            { "position", "scale", "rotation", "halfExtents", "radius", "halfHeight", "material", "mesh" });
        const auto& rule = FindShapeRule(part.type);
        if (nested.IsReading())
        {
            for (const auto& name : nested.GetFieldNames())
            {
                if (std::find(kShapeCommonFields.begin(), kShapeCommonFields.end(), name) != kShapeCommonFields.end())
                    continue;
                const auto field = std::find_if(kShapeGeometryFields.begin(), kShapeGeometryFields.end(),
                    [&](const auto& entry) { return entry.first == name; });
                if (field == kShapeGeometryFields.end() || !(rule.fields & field->second))
                    throw std::invalid_argument("Unknown physics shape field: " + name);
            }
        }

        transferVector(nested, "position", part.position);
        transferVector(nested, "scale", part.scale);
        transferRotation(nested, "rotation", part.rotation);
        transferReference(nested, "material", part.material, "physics-material:main");
        if (rule.fields & MeshField)
            transferReference(nested, "mesh", part.mesh, "collision-mesh:main");
        if (rule.fields & ExtentsField)
            transferVector(nested, "halfExtents", part.halfExtents);
        if (rule.fields & RadiusField)
            nested.TransferField("radius", part.radius);
        if (rule.fields & HeightField)
            nested.TransferField("halfHeight", part.halfHeight);
    };

    if (archive.IsWriting())
    {
        (void)BuildShapeData(*this);
        meta::Variant definition(*this, meta::variant_policy::NoCopy {});
        archive.TransferObject(definition, { "shapes" });
        archive.TransferSequence("shapes", shapes, transferPart, Physics::MaxCompoundShapes3D);
        return;
    }

    PhysicsShapeDefinition candidate;
    meta::Variant definition(candidate, meta::variant_policy::NoCopy {});
    archive.TransferObject(definition, { "shapes" });
    archive.TransferSequence("shapes", candidate.shapes, transferPart, Physics::MaxCompoundShapes3D);
    (void)BuildShapeData(candidate);
    meta::Variant target(*this, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionSerializer::CopyFields(target, meta::Variant(candidate, meta::variant_policy::NoCopy {}));
}

void PhysicsMaterialDefinition::Transfer(Core::ObjectArchive& archive)
{
    if (archive.IsWriting())
    {
        PhysicsMaterialData validated;
        std::string error;
        if (!BuildPhysicsMaterialData(*this, validated, error))
            throw std::runtime_error(error);
        meta::Variant definition(*this, meta::variant_policy::NoCopy {});
        archive.TransferObject(definition);
        return;
    }

    if (!archive.HasField("version"))
        throw std::runtime_error("Physics source requires object schema version 1.");

    PhysicsMaterialDefinition candidate;
    meta::Variant definition(candidate, meta::variant_policy::NoCopy {});
    archive.TransferObject(definition);

    PhysicsMaterialData validated;
    std::string error;
    if (!BuildPhysicsMaterialData(candidate, validated, error))
        throw std::runtime_error(error);

    meta::Variant target(*this, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionSerializer::CopyFields(target, definition);
}

void CollisionMeshDefinition::Transfer(Core::ObjectArchive& archive)
{
    const auto transferVector3 = [](Core::ObjectArchive& nested, std::string_view field, Maths::Vector3& value)
    {
        std::array<float, 3> components { value.x, value.y, value.z };
        nested.TransferSequence(field, components);
        if (nested.IsReading())
            value = { components[0], components[1], components[2] };
    };
    const auto transfer = [&archive, &transferVector3](CollisionMeshDefinition& definition)
    {
        meta::Variant reflected(definition, meta::variant_policy::NoCopy {});
        archive.TransferObject(reflected, {"bakeScale", "vertices", "indices", "heights"});
        transferVector3(archive, "bakeScale", definition.bakeScale);
        archive.TransferSequence("vertices", definition.vertices,
            [&](Core::ObjectArchive& nested, Maths::Vector3& value)
            {
                std::array<float, 3> components { value.x, value.y, value.z };
                nested.TransferSequence(components);
                if (nested.IsReading())
                    value = { components[0], components[1], components[2] };
            }, 1u << 20u);
        archive.TransferSequence("indices", definition.indices, 1u << 20u);
        archive.TransferSequence("heights", definition.heights, 1u << 20u);
    };

    if (archive.IsWriting())
    {
        (void)ValidateCollisionMeshDefinition(*this);
        transfer(*this);
        return;
    }

    CollisionMeshDefinition candidate;
    transfer(candidate);
    (void)ValidateCollisionMeshDefinition(candidate);
    meta::Variant target(*this, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionSerializer::CopyFields(target, meta::Variant(candidate, meta::variant_policy::NoCopy {}));
    vertices = std::move(candidate.vertices);
    indices = std::move(candidate.indices);
    heights = std::move(candidate.heights);
}

std::shared_ptr<const PhysicsShapeData> ParsePhysicsShape(std::string_view source,std::string& error)
{
    try
    {
        PhysicsShapeDefinition definition;
        ReadShapeDefinition(Parse(source), definition);
        auto result = BuildShapeData(definition);
        error.clear();
        return result;
    }
    catch(const std::exception& exception) { error=exception.what(); return {}; }
}
bool IsPhysicsCookingTargetSupported(std::string_view target,std::string_view architecture)
{
    const auto host=Platform::CurrentArtifactPlatformTag();
    const auto tag=Physics::CookedCollisionMesh::CompatibilityTag();
    const bool platform=target=="editor" || target==host || (target.size()>host.size() && target.substr(0,host.size())==host && target[host.size()]=='-');
    return platform && (architecture.empty() || (architecture=="x64" && tag.find("-x64-")!=std::string::npos) ||
        (architecture=="arm64" && tag.find("-arm64-")!=std::string::npos));
}
bool ParsePhysicsMaterial(std::string_view source,PhysicsMaterialData& data,std::string& error)
{
    PhysicsMaterialDefinition definition;
    return ReadPhysicsMaterialDefinitionSource(source, {}, Core::MakeAssetTypeId("physics-material"),
        "physics-material", 1u, definition, error) && BuildPhysicsMaterialData(definition, data, error);
}

bool BuildPhysicsMaterialData(
    const PhysicsMaterialDefinition& definition,
    PhysicsMaterialData& data,
    std::string& error)
{
    try
    {
        if (definition.version != 1u)
            throw std::runtime_error("Physics source requires object schema version 1.");
        struct Limit { const char* name; float value; float maximum; };
        const std::array limits {
            Limit{"staticFriction", definition.staticFriction, 10000.0f},
            Limit{"dynamicFriction", definition.dynamicFriction, 10000.0f},
            Limit{"restitution", definition.restitution, 1.0f},
            Limit{"friction2D", definition.friction2D, 10000.0f},
            Limit{"restitution2D", definition.restitution2D, 1.0f}};
        for (const auto& field : limits)
            if (!std::isfinite(field.value) || field.value < 0.0f || field.value > field.maximum)
                throw std::runtime_error(std::string("Physics field is out of range: ") + field.name);

        PhysicsMaterialData candidate;
        candidate.staticFriction = definition.staticFriction;
        candidate.dynamicFriction = definition.dynamicFriction;
        candidate.restitution = definition.restitution;
        candidate.friction2D = definition.friction2D;
        candidate.restitution2D = definition.restitution2D;
        candidate.frictionCombine = Combine(definition.frictionCombine);
        candidate.restitutionCombine = Combine(definition.restitutionCombine);
        data = candidate;
        error.clear();
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

namespace
{
bool ReadPhysicsMaterialDefinitionSource(
    const std::string_view source,
    const Core::AssetId& assetId,
    const Core::AssetTypeId& assetTypeId,
    const std::string_view schemaId,
    const uint32_t schemaVersion,
    PhysicsMaterialDefinition& definition,
    std::string& error)
{
    meta::Variant target(definition, meta::variant_policy::NoCopy {});
    Core::AssetDefinitionReadOptions options {assetTypeId, assetId, std::string(schemaId), schemaVersion};
    options.maxDepth = 32u;
    options.allowLegacyValue = true;
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    if (Core::AssetDefinitionSerializer::Deserialize(target, source, options, diagnostics))
        return true;
    error = diagnostics.empty() ? "Physics material definition is invalid." : diagnostics.front().message;
    return false;
}
}

bool CompilePhysicsMaterialDefinition(
    const std::string_view source,
    const Core::AssetId& assetId,
    const Core::AssetTypeId& assetTypeId,
    const std::string_view schemaId,
    const uint32_t schemaVersion,
    const std::string_view targetPlatform,
    Core::ArtifactPayload& artifact,
    std::string& error)
{
    if (targetPlatform.empty() || targetPlatform.size() > 128)
    {
        error = "Physics asset requires a target platform.";
        return false;
    }
    PhysicsMaterialDefinition definition;
    if (!ReadPhysicsMaterialDefinitionSource(
            source, assetId, assetTypeId, schemaId, schemaVersion, definition, error))
        return false;

    PhysicsMaterialData validated;
    if (!BuildPhysicsMaterialData(definition, validated, error))
        return false;

    Core::StructuredArtifactCodecOptions codecOptions;
    codecOptions.assetTypeId = assetTypeId;
    codecOptions.assetId = assetId;
    codecOptions.schemaId = std::string(schemaId);
    codecOptions.schemaVersion = schemaVersion;
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    Core::ArtifactPayload result;
    try
    {
        if (!Core::GenericStructuredArtifactCodec::Encode(
                meta::Variant(definition, meta::variant_policy::NoCopy {}), codecOptions, result.payload, diagnostics))
        {
            error = diagnostics.empty()
                ? "Physics material definition encoding failed."
                : diagnostics.front().message;
            return false;
        }
    }
    catch (const std::exception& exception)
    {
        error = std::string("Physics material definition cannot be encoded: ") + exception.what();
        return false;
    }

    result.artifactType = Core::ArtifactType::PhysicsMaterial;
    result.codecId = "physics-material";
    result.loaderId = "physics-material";
    result.subAssetKey = "physics-material:main";
    artifact = std::move(result);
    error.clear();
    return true;
}

bool CompilePhysicsShapeDefinition(
    const std::string_view source,
    const Core::AssetId& assetId,
    const Core::AssetTypeId& assetTypeId,
    const std::string_view schemaId,
    const uint32_t schemaVersion,
    const std::string_view targetPlatform,
    Core::ArtifactPayload& artifact,
    std::string& error)
{
    try
    {
        if (source.empty() || source.size() > 64u * 1024u * 1024u)
            throw std::runtime_error("Physics source is empty or exceeds 64 MiB.");
        if (targetPlatform.empty() || targetPlatform.size() > 128)
            throw std::runtime_error("Physics asset requires a target platform.");
        PhysicsShapeDefinition definition;
        meta::Variant target(definition, meta::variant_policy::NoCopy {});
        Core::AssetDefinitionReadOptions options {
            assetTypeId, assetId, std::string(schemaId), schemaVersion};
        options.maxDepth = 32u;
        options.allowLegacyValue = true;
        std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
        if (!Core::AssetDefinitionSerializer::Deserialize(target, source, options, diagnostics))
        {
            error = diagnostics.empty() ? "Physics shape definition is invalid."
                                        : diagnostics.front().message;
            return false;
        }
        Core::ArtifactPayload result;
        CompileShapeArtifact(definition, result);
        result.relativePath = "physics";
        result.dependencies.push_back({Core::AssetDependencyKind::PostprocessorVersion,
            "nullus-physics-cooking", PhysicsCookingFingerprint()});
        artifact = std::move(result);
        error.clear();
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

bool CompileCollisionMeshDefinition(
    const std::string_view source,
    const Core::AssetId& assetId,
    const Core::AssetTypeId& assetTypeId,
    const std::string_view schemaId,
    const uint32_t schemaVersion,
    const std::string_view targetPlatform,
    Core::ArtifactPayload& artifact,
    std::string& error)
{
    try
    {
        if (source.empty() || source.size() > 64u * 1024u * 1024u)
            throw std::runtime_error("Physics source is empty or exceeds 64 MiB.");
        if (targetPlatform.empty() || targetPlatform.size() > 128)
            throw std::runtime_error("Physics asset requires a target platform.");
        if (!IsPhysicsCookingTargetSupported(targetPlatform))
            throw std::runtime_error("Collision cooking requires a matching native host; cook this target on its own platform.");

        CollisionMeshDefinition definition;
        meta::Variant target(definition, meta::variant_policy::NoCopy {});
        Core::AssetDefinitionReadOptions options {assetTypeId, assetId, std::string(schemaId), schemaVersion};
        options.maxDepth = 32u;
        options.allowLegacyValue = true;
        std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
        if (!Core::AssetDefinitionSerializer::Deserialize(target, source, options, diagnostics))
        {
            error = diagnostics.empty() ? "Collision mesh definition is invalid." : diagnostics.front().message;
            return false;
        }

        auto cooked = Physics::CookedCollisionMesh::Cook(MakeCollisionMeshSource(definition), error);
        if (!cooked) return false;
        Core::ArtifactPayload result;
        result.payload = cooked->Serialize();
        result.artifactType = Core::ArtifactType::CollisionMesh;
        result.loaderId = "collision-mesh";
        result.subAssetKey = "collision-mesh:main";
        result.relativePath = "physics";
        result.dependencies.push_back({Core::AssetDependencyKind::PostprocessorVersion,
            "nullus-physics-cooking", PhysicsCookingFingerprint()});
        artifact = std::move(result);
        error.clear();
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

}
