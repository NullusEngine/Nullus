#include "CommonSerialize.h"
#include "Serializer.h"

namespace NLS
{
void CommonValueHandler::SerializeImpl(const meta::Variant& obj, json& j, Core::TransferPurpose purpose) const
{
    const auto type = obj.GetType();
    if (!type.IsValid())
        return;

    const auto filter = purpose == Core::TransferPurpose::GameRelease ? &Core::IncludeInGameRelease : nullptr;
    auto serialized = type.SerializeJson(obj, true, filter);
    j = json::parse(serialized.dump());
}

void CommonValueHandler::DeserializeImpl(meta::Variant& obj, const json& input) const
{
    const auto type = obj.GetType();
    if (!type.IsValid())
        return;

    std::string err;
    NLS::Json value = NLS::Json::parse(input.dump(), err);
    if (!err.empty())
        return;
    type.DeserializeJson(obj, value);
}

uint32_t CommonValueHandler::CalcMatchLevel(const meta::Type& type, bool isPointer) const
{
    (void)isPointer;
    if (!type.IsValid())
        return IJsonHandler::NoMatch;
    return DefaultMatch;
}
} // namespace NLS
