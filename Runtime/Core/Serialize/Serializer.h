#pragma once
#include "IJsonHandler.h"
#include "Singleton.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
namespace NLS
{
enum class SerializationFormat : std::uint8_t
{
    JsonText,
    Cbor,
    Binary
};

class NLS_CORE_API Serializer : public SingletonWithInst<Serializer>
{
public:
    /// @brief Serializes a reflected object through its registered handler.
    /// @param obj Input value.
    /// @param output Destination value.
    /// @param purpose Field selection for this object and its children.
    void SerializeObject(const meta::Variant& obj, json& output, Core::TransferPurpose purpose = Core::TransferPurpose::Document);

    void DeserializeObject(meta::Variant& obj, const json& input);

    template<class Handler>
    IJsonHandler* AddHandler();

private:
    const IJsonHandler* GetHandler(const meta::Type& type, bool isPointer);

private:
    std::vector<IJsonHandler*> mHandlers;
};

template<class Handler>
IJsonHandler* Serializer::AddHandler()
{
    static_assert(std::is_base_of<IJsonHandler, Handler>(), "Handler should be derived from IJsonHandler.");
    for (auto* handler : mHandlers)
    {
        if (typeid(*handler) == typeid(Handler))
            return handler;
    }
    mHandlers.push_back(new Handler);
    return mHandlers.back();
}
} // namespace NLS
