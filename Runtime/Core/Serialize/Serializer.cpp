#include "Serialize/Serializer.h"
#include "Assets/Asset.h"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Debug/Logger.h"
#include "Debug/Assertion.h"

namespace NLS
{

void Serializer::SerializeObject(const meta::Variant& obj, json& output, Core::TransferPurpose purpose)
{
    if (obj.IsValid())
    {
        const auto* asset = static_cast<const Core::Asset*>(
            obj.GetType().CastToReflectedBase(obj, Core::Asset::StaticMetaTypeKey()));
        if (asset)
        {
            Core::AssetDefinitionSerializer::SerializeValue(obj, output, purpose);
            return;
        }
    }

    const IJsonHandler* handler = GetHandler(obj.GetType(), obj.GetType().IsPointer());
    if (handler == nullptr)
    {
        return;
    }
    handler->SerializeImpl(obj, output, purpose);
}

void Serializer::DeserializeObject(meta::Variant& obj, const json& input)
{
    if (obj.IsValid())
    {
        const auto* asset = static_cast<const Core::Asset*>(
            obj.GetType().CastToReflectedBase(obj, Core::Asset::StaticMetaTypeKey()));
        if (asset)
        {
            Core::AssetDefinitionSerializer::DeserializeValue(obj, input);
            return;
        }
    }

    const IJsonHandler* handler = GetHandler(obj.GetType(), obj.GetType().IsPointer());
    if (handler == nullptr)
    {
        return;
    }
    handler->DeserializeImpl(obj, input);
}

const NLS::IJsonHandler* Serializer::GetHandler(const meta::Type& type, bool isPointer)
{
    NLS_ASSERT(!mHandlers.empty(), "No serialization strategy available!");

    const IJsonHandler* ret = nullptr;
    uint32_t retLvl = IJsonHandler::NoMatch;
    for (const auto handler : mHandlers)
    {
        const uint32_t tempLvl = handler->CalcMatchLevel(type, isPointer);
        if (tempLvl < retLvl)
        {
            ret = handler;
            retLvl = tempLvl;
        }
    }
    if (retLvl == IJsonHandler::NoMatch)
    {
        NLS_LOG_ERROR("No legal serializer handler found");
        return ret;
    }

    return ret;
}

} // namespace NLS
