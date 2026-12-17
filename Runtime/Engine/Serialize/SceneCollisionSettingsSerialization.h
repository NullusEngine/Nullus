#pragma once
#include "SceneSystem/ScenePhysicsCollision.h"
#include "ObjectGraphDocument.h"
#include <set>

namespace NLS::Engine
{
inline PropertyValue WriteSceneCollisionSettings(const SceneCollisionSettings& settings)
{
    const auto matrix=[](const Physics::CollisionLayerMatrix& matrix)
    { PropertyValue::ArrayValue rows; for(auto row:matrix.rows) rows.push_back(PropertyValue::Integer(row)); return PropertyValue::Array(std::move(rows)); };
    return PropertyValue::Object({{"version",PropertyValue::Integer(1)},{"layers3D",matrix(settings.layers3D)},{"layers2D",matrix(settings.layers2D)}});
}
inline bool ReadSceneCollisionSettings(const PropertyValue& value,SceneCollisionSettings& output,std::string& error)
{
    using Kind=PropertyValue::Kind;
    if(value.GetKind()!=Kind::Object) { error="Scene collision settings require an object."; return false; }
    SceneCollisionSettings result; std::set<std::string> fields;
    for(const auto& [name,field]:value.GetObject())
    {
        if(!fields.insert(name).second) { error="Duplicate scene collision field: "+name; return false; }
        if(name=="version") { if(field.GetKind()!=Kind::Integer || field.GetInteger()!=1) { error="Unsupported scene collision settings version."; return false; } continue; }
        if(name!="layers3D" && name!="layers2D") { error="Unknown scene collision field: "+name; return false; }
        if(field.GetKind()!=Kind::Array || field.GetArray().size()!=32) { error="Scene collision matrix requires 32 integer rows."; return false; }
        auto& matrix=name=="layers3D"?result.layers3D:result.layers2D;
        for(size_t i=0;i<32;++i)
        {
            const auto& row=field.GetArray()[i];
            if(row.GetKind()!=Kind::Integer || row.GetInteger()<0 || row.GetInteger()>UINT32_MAX) { error="Scene collision row is outside uint32 range."; return false; }
            matrix.rows[i]=static_cast<uint32_t>(row.GetInteger());
        }
    }
    if(!fields.contains("version") || !result.IsValid()) { error="Scene collision settings require version 1 and symmetric layer matrices."; return false; }
    output=result; error.clear(); return true;
}
}
