#include "PluginInspectorAdapter.h"
#include "Inspector/InspectorRegistry.h"
#include "Serialization/SerializedProperty.h"
#include "Inspector/InspectorValueField.h"
#include <UI/Core/UIElement.h>
#include "Debug/Logger.h"
#include <cmath>
#include <limits>
#include <type_traits>

namespace NLS::Editor
{
namespace
{
using Json=nlohmann::json;
template<class T> T Number(const Json& value)
{
    if constexpr (std::is_floating_point_v<T>)
    {
        if (!value.is_number()) throw std::runtime_error("inspector response must be numeric");
        const auto number=value.get<double>();
        if (!std::isfinite(number) || number<(std::numeric_limits<T>::lowest)() || number>(std::numeric_limits<T>::max)())
            throw std::runtime_error("inspector response is outside the property range");
        return static_cast<T>(number);
    }
    else
    {
        if (!value.is_number_integer()) throw std::runtime_error("inspector response must be an integer");
        if (value.is_number_unsigned())
        {
            const auto number=value.get<uint64_t>();
            if (number>static_cast<uint64_t>((std::numeric_limits<T>::max)())) throw std::runtime_error("inspector integer overflow");
            return static_cast<T>(number);
        }
        const auto number=value.get<int64_t>();
        if constexpr (std::is_unsigned_v<T>)
        { if (number<0 || static_cast<uint64_t>(number)>(std::numeric_limits<T>::max)()) throw std::runtime_error("inspector unsigned integer overflow"); }
        else if (number<(std::numeric_limits<T>::lowest)() || number>(std::numeric_limits<T>::max)()) throw std::runtime_error("inspector integer overflow");
        return static_cast<T>(number);
    }
}
meta::Variant PropertyValue(const Json& value,InspectorPropertyKind kind)
{
    using Kind=InspectorPropertyKind;
    switch (kind)
    {
    case Kind::Float: return meta::Variant(Number<float>(value));
    case Kind::Double: return meta::Variant(Number<double>(value));
    case Kind::SignedInteger32: return meta::Variant(Number<int32_t>(value));
    case Kind::UnsignedInteger32: return meta::Variant(Number<uint32_t>(value));
    case Kind::SignedInteger64: return meta::Variant(Number<int64_t>(value));
    case Kind::UnsignedInteger64: return meta::Variant(Number<uint64_t>(value));
    default: throw std::runtime_error("plugin inspector control does not match a scalar property");
    }
}

}
bool ApplyPluginInspectorValue(NLS::Core::ExtensionRequests& requests,const NLS::Core::RequestExtensionDescription& description,const nlohmann::json& value,
    InspectorPropertyDrawerContext& context)
{
    if (!requests.IsCurrent(description) || context.readOnly || context.property.readOnly || context.property.metadata.readOnly || !context.preview) return false;
    const auto response=requests.Invoke(description,11,{{"schemaVersion",1},{"operation","edit"},
        {"path",context.property.path.ToString()},{"ownerType",context.property.ownerTypeName},{"value",value}});
    auto proposed=PropertyValue(response.at("value"),context.property.kind);
    context.changed=context.preview(std::move(proposed),"Edit "+context.property.displayName);
    return context.changed;
}
PluginInspectorAdapter::~PluginInspectorAdapter() { Clear(); }
void PluginInspectorAdapter::Clear()
{
    for (const auto& id : m_ids) InspectorRegistry::Get().UnregisterPropertyDrawer(id);
    m_ids.clear(); m_diagnostics.clear();
}
void PluginInspectorAdapter::Sync()
{
    Clear();
    for (const auto& extension : m_requests.Descriptions("editor.inspector"))
    {
        try
        {
            const auto key=extension.options.at("metadataKey").get<std::string>();
            const auto control=extension.options.at("control").get<std::string>();
            if (key.empty() || (control!="float" && control!="double" && control!="int32" && control!="uint32" && control!="int64" && control!="uint64"))
                throw std::runtime_error("inspector requires a metadataKey and supported scalar control");
            PropertyDrawerRegistration registration;
            registration.identifier="plugin:"+extension.id; registration.scope=InspectorDrawerScope::ExplicitMetadata;
            registration.metadataKey=key;
            registration.draw = [](InspectorPropertyDrawerContext&) { return false; };
            registration.build = [requests = &m_requests, alive = m_requests.Lifetime(), description = extension, control](
                const PropertyNode& property, const meta::Variant& value, bool mixed, PropertyValueCommit commit)
                -> std::unique_ptr<UI::UIElement> {
                if (alive.expired() || !requests->IsCurrent(description)) return {};
                using Kind = InspectorPropertyKind;
                if (!((control == "float" && property.kind == Kind::Float) ||
                      (control == "double" && property.kind == Kind::Double) ||
                      (control == "int32" && property.kind == Kind::SignedInteger32) ||
                      (control == "uint32" && property.kind == Kind::UnsignedInteger32) ||
                      (control == "int64" && property.kind == Kind::SignedInteger64) ||
                      (control == "uint64" && property.kind == Kind::UnsignedInteger64))) return {};
                auto field = property;
                const auto clampOption = [&](const char* key, std::optional<std::string>& target) {
                    if (description.options.contains(key))
                        target = description.options.at(key).dump();
                };
                clampOption("minimum", field.metadata.numericMinimum);
                clampOption("maximum", field.metadata.numericMaximum);
                if (!commit) return BuildInspectorValueField(field, value, mixed, {});
                return BuildInspectorValueField(field, value, mixed,
                    [requests, alive, description, kind = field.kind, id = field.path.ToString(),
                        ownerType = field.ownerTypeName, commit = std::move(commit)](meta::Variant changed, uint64_t) {
                        if (alive.expired() || !requests->IsCurrent(description)) return;
                        try
                        {
                            Json json;
                            switch (kind)
                            {
                            case Kind::Float: json = changed.GetValue<float>(); break;
                            case Kind::Double: json = changed.GetValue<double>(); break;
                            case Kind::SignedInteger32: json = changed.GetValue<int32_t>(); break;
                            case Kind::UnsignedInteger32: json = changed.GetValue<uint32_t>(); break;
                            case Kind::SignedInteger64: json = changed.GetValue<int64_t>(); break;
                            case Kind::UnsignedInteger64: json = changed.GetValue<uint64_t>(); break;
                            default: return;
                            }
                            const auto response = requests->Invoke(description, 11,
                                {{"schemaVersion", 1}, {"operation", "edit"}, {"path", id}, {"ownerType", ownerType}, {"value", json}});
                            commit(PropertyValue(response.at("value"), kind), ~0ull);
                        }
                        catch (const std::exception& error)
                        {
                            NLS_LOG_ERROR(description.id + ": " + error.what());
                        }
                    });
            };
            InspectorRegistry::Get().RegisterPropertyDrawer(std::move(registration)); m_ids.push_back("plugin:"+extension.id);
        }
        catch (const std::exception& error) { m_diagnostics.push_back(extension.id+": "+error.what()); NLS_LOG_ERROR(m_diagnostics.back()); }
    }
}
}
