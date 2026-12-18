#include "VfxAuthoringValidation.h"
#include "Core/Filesystem/FileSystem.h"
#include "VfxDefinitionFields.h"
#include "VFX/VfxGraphSchemaSerialization.h"
#include "VFX/VfxSystemSerialization.h"
#include "Serialize/ObjectArchive.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <system_error>

#include <Guid.h>
#include "Core/Filesystem/FileSystemQuery.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <cmath>
#endif

namespace NLS::VFX
{
namespace
{
constexpr size_t kMaxSourceBytes = 64u * 1024u * 1024u;
constexpr uint32_t kStageControlVersion = 3;
bool HasStageControls(const System& system)
{
    for (const auto& emitter : system.emitters)
    {
        for (const auto& override : emitter.stackOverrides) if (override.bindings) return true;
        for (const auto& stack : emitter.stacks)
            if (!stack.bindings.enabled.empty() || !stack.bindings.iterations.empty() || (stack.stage == AuthoringStage::Simulation && !stack.iterations)) return true;
    }
    return false;
}
const char* KindName(AssetKind kind)
{
    switch (kind) { case AssetKind::Module: return "Module"; case AssetKind::Function: return "Function"; case AssetKind::DynamicInput: return "DynamicInput"; default: return "Unknown"; }
}
bool IsSystemHeader(const Json& source)
{
    const auto version = source.value("version", 0u);
    return version >= kSchemaVersion && version <= 5 && source.value("kind", std::string{}) == "System";
}

std::string ReadSourceFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input)
        throw std::runtime_error("Cannot open VFX asset: " + path.string());
    const auto length = input.tellg();
    if (length < 0 || length > kMaxSourceBytes)
        throw std::runtime_error("Invalid VFX file size");
    std::string text(static_cast<size_t>(length), '\0');
    input.seekg(0);
    input.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (!input)
        throw std::runtime_error("Cannot read complete VFX asset");
    return text;
}

bool WriteSourceFile(const std::filesystem::path& path, const std::string& text, std::string& error)
{
    if (text.size() > kMaxSourceBytes)
    {
        error = "VFX source exceeds 64 MiB";
        return false;
    }

    auto temporary = path;
    temporary += "." + Guid::New().ToString() + ".tmp";
    try
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        file.close();
        if (!file)
            throw std::runtime_error("Cannot write VFX asset");
#if defined(_WIN32)
        if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Cannot replace VFX asset");
#else
        std::filesystem::rename(temporary, path);
#endif
        error.clear();
        return true;
    }
    catch (const std::exception& exception)
    {
        std::error_code ignored;
        (void)NLS::Core::GetFileSystem().Delete(temporary.string(), /*recurse=*/false);;
        error = exception.what();
        return false;
    }
}

template<class Asset>
bool LoadSourceAsset(const std::filesystem::path& path, Asset& asset,
    bool (*decode)(std::string_view, Asset&, std::string&), std::string& error)
{
    try
    {
        return decode(ReadSourceFile(path), asset, error);
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

template<class Asset>
bool SaveLibraryAsset(const std::filesystem::path& path, const Asset& asset, std::string_view kind,
    std::string (*encode)(const Asset&, bool), std::string& error)
{
    try
    {
        if (NLS::Core::FilesystemQuery::Exists(path).value)
        {
            const auto previous = Json::parse(ReadSourceFile(path));
            const auto version = previous.value("version", 0u);
            if ((version != kSchemaVersion && version != 4) || previous.value("kind", std::string{}) != kind)
            {
                error = "Refusing to replace a different VFX asset kind or legacy file";
                return false;
            }
        }
        return WriteSourceFile(path, encode(asset, true), error);
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}
bool HasTypedData(const Json& source)
{
    if (source.is_object())
    {
        if (source.contains("type") && source["type"].is_number_unsigned() && source["type"].get<uint32_t>() > 3) return true;
        if (source.contains("operation") && source["operation"].is_number_unsigned() && source["operation"].get<uint32_t>() > static_cast<uint32_t>(Operation::StageIteration)) return true;
        if (source.contains("typed") && source["typed"].is_boolean() && source["typed"].get<bool>()) return true;
        if (source.contains("argumentTypes") && source["argumentTypes"].is_object() && !source["argumentTypes"].empty()) return true;
    }
    if (source.is_object() || source.is_array()) for (const auto& child : source) if (HasTypedData(child)) return true;
    return false;
}
Json EncodeStageBindings(const SimulationStageBindings& bindings)
{
    auto result = WriteDefinitionFields(bindings);
    result.erase("enabledDefault");
    if (!bindings.typed)
        result.erase("typed");
    return result;
}
SimulationStageBindings DecodeStageBindings(const Json& source)
{
    SimulationStageBindings bindings;
    ReadDefinitionFields(source, bindings);
    bindings.enabledDefault = true;
    std::string error; if (!ValidateSimulationStageBindings(bindings,error)) throw std::runtime_error(error); return bindings;
}
Json EncodeReference(const VersionReference& reference) { return WriteDefinitionFields(reference); }
VersionReference DecodeReference(const Json& source)
{
    VersionReference result;
    ReadDefinitionFields(source, result, {"asset", "version"});
    if (!IsValidVersionReference(result)) throw std::runtime_error("Invalid versioned asset reference");
    return result;
}
Json EncodeInput(const Input& input,bool editor)
{
    auto result = WriteDefinitionFields(input);
    result["mode"] = static_cast<uint32_t>(input.mode);
    result["value"] = EncodeValue(input.value, input.type);
    if (IsIntegralType(input.type)) result["type"] = static_cast<uint32_t>(input.type);
    if (input.mode == InputMode::DynamicInput) result["expression"] = EncodeGraph(input.expression,editor);
    if (input.mode == InputMode::Curve)
    {
        result["curve"] = Json::array();
        for (const auto& key : input.curve) result["curve"].push_back({{"time",key.time},{"value",key.value},{"arrive",key.arriveTangent},{"leave",key.leaveTangent},{"interpolation",static_cast<uint32_t>(key.interpolation)}});
    }
    if (input.mode == InputMode::Script)
    {
        result["scriptAsset"] = EncodeReference(input.scriptAsset); result["arguments"] = Json::object(); result["argumentTypes"] = Json::object();
        for (const auto& [name,value] : input.scriptArguments)
        {
            const auto type = input.scriptArgumentTypes.contains(name) ? input.scriptArgumentTypes.at(name) : ValueType::Float4;
            result["arguments"][name] = NLS::VFX::EncodeValue(value,type);
            if (IsIntegralType(type)) result["argumentTypes"][name] = static_cast<uint32_t>(type);
        }
    }
    return result;
}
Input DecodeInput(const Json& source)
{
    Input result;
    ReadDefinitionFields(source, result, {"parameter"});
    const auto mode = source.at("mode").get<uint32_t>();
    if (mode > 4) throw std::runtime_error("Unknown input mode");
    result.type = static_cast<ValueType>(source.value("type",0u));
    result.mode = static_cast<InputMode>(mode); result.value = DecodeValue(source.at("value"), result.type);
    if (result.mode == InputMode::Script)
    {
        result.scriptAsset = DecodeReference(source.at("scriptAsset"));
        if (!source.at("arguments").is_object() || source.at("arguments").size() > 256) throw std::runtime_error("Invalid script argument list");
        const auto types = source.value("argumentTypes",Json::object());
        for (const auto& [name,value] : source.at("arguments").items())
        {
            const auto type = static_cast<ValueType>(types.value(name,static_cast<uint32_t>(ValueType::Float4)));
            result.scriptArguments[name] = NLS::VFX::DecodeValue(value,type); if (IsIntegralType(type)) result.scriptArgumentTypes[name] = type;
        }
    }
    if (result.mode == InputMode::DynamicInput) result.expression = DecodeGraph(source.at("expression"));
    if (result.mode == InputMode::Curve)
    {
        const auto& keys = source.at("curve");
        if (!keys.is_array() || keys.size() > 256) throw std::runtime_error("Invalid curve key list");
        for (const auto& key : keys)
        {
            const auto interpolation = key.at("interpolation").get<uint32_t>();
            if (interpolation > 1) throw std::runtime_error("Unknown curve interpolation");
            result.curve.push_back({key.at("time").get<float>(),key.at("value").get<Value>(),key.at("arrive").get<Value>(),key.at("leave").get<Value>(),static_cast<CurveInterpolation>(interpolation)});
        }
    }
    return result;
}
Json EncodeSystemSource(const System& system, bool editorData)
{
    SystemAsset runtime; runtime.id = system.id; runtime.name = system.name;
    runtime.timing = system.timing; runtime.completion = system.completion;
    runtime.systemAttributes = system.systemAttributes;
    runtime.systemSpawn = system.systemSpawn;
    runtime.systemUpdate = system.systemUpdate;
    for (const auto& emitter : system.emitters) runtime.emitters.push_back(emitter.settings);
    const auto version = HasStageControls(system) ? (std::max)(system.version,kStageControlVersion) : system.version;
    auto result = WriteDefinitionFields(system);
    result["version"] = version;
    result["kind"] = "System";
    result["runtime"] = EncodeSystemSettings(runtime, editorData);
    result["parameters"] = Json::array();
    result["emitters"] = Json::array();
    for (const auto& parameter : system.parameters)
    {
        auto fields = WriteDefinitionFields(parameter);
        fields["type"] = static_cast<uint32_t>(parameter.type);
        fields["value"] = EncodeValue(parameter.value, parameter.type);
        result["parameters"].push_back(std::move(fields));
    }
    for (const auto& emitter : system.emitters)
    {
        auto entry = WriteDefinitionFields(emitter);
        entry["id"] = emitter.settings.id;
        entry["stacks"] = Json::array();
        if (!emitter.parent.Empty()) entry["parent"] = EncodeReference(emitter.parent);
        if (emitter.settingsOverrides.empty()) entry.erase("settingsOverrides");
        if (!emitter.stackOverrides.empty())
        {
            entry["stackOverrides"] = Json::array();
            for (const auto& item : emitter.stackOverrides)
            {
                auto value = WriteDefinitionFields(item);
                if (item.enabled) value["enabled"] = *item.enabled;
                if (item.iterations) value["iterations"] = *item.iterations;
                if (item.name) value["name"] = *item.name;
                if (item.bindings) value["bindings"] = EncodeStageBindings(*item.bindings);
                entry["stackOverrides"].push_back(std::move(value));
            }
        }
        if (!emitter.overrides.empty())
        {
            entry["overrides"] = Json::array();
            for (const auto& item : emitter.overrides)
            {
                auto value = WriteDefinitionFields(item);
                value["inputs"] = Json::object();
                if (item.enabled) value["enabled"] = *item.enabled;
                for (const auto& [name,input] : item.inputs) value["inputs"][name] = EncodeInput(input,editorData);
                entry["overrides"].push_back(std::move(value));
            }
        }
        if (editorData) entry["position"] = emitter.position;
        for (const auto& stack : emitter.stacks)
        {
            auto stackJson = WriteDefinitionFields(stack);
            stackJson["stage"] = static_cast<uint32_t>(stack.stage);
            stackJson["modules"] = Json::array();
            if (!stack.bindings.enabled.empty() || !stack.bindings.iterations.empty()) stackJson["bindings"] = EncodeStageBindings(stack.bindings);
            for (const auto& module : stack.modules)
            {
                auto moduleJson = WriteDefinitionFields(module);
                moduleJson["inputs"] = Json::object();
                if (!module.scriptAsset.Empty()) moduleJson["scriptAsset"] = EncodeReference(module.scriptAsset);
                for (const auto& [name, input] : module.inputs)
                    moduleJson["inputs"][name] = EncodeInput(input, editorData);
                stackJson["modules"].push_back(std::move(moduleJson));
            }
            entry["stacks"].push_back(std::move(stackJson));
        }
        result["emitters"].push_back(std::move(entry));
    }
    if (HasTypedData(result)) result["version"] = (std::max)(result["version"].get<uint32_t>(),4u);
    if (system.timing != SystemTimingSettings{}) result["version"] = 5;
    // Completion settings are additive: they keep the runtime format valid on
    // their own but still require the v5 source layout that carries them.
    if (system.completion.enabled) result["version"] = (std::max)(result["version"].get<uint32_t>(),5u);
    // Comments and groups are editor-only annotations; they are omitted from
    // SemanticSource() and from runtime artifacts.
    if (editorData && !system.comments.empty())
    {
        result["comments"] = Json::array();
        for (const auto& comment : system.comments)
        {
            auto fields = WriteDefinitionFields(comment);
            fields["position"] = comment.position;
            fields["size"] = comment.size;
            result["comments"].push_back(std::move(fields));
        }
    }
    if (editorData && !system.groups.empty())
    {
        result["groups"] = Json::array();
        for (const auto& group : system.groups)
            result["groups"].push_back(WriteDefinitionFields(group));
    }
    return result;
}
bool DecodeSystemSource(const Json& source, System& system, std::string& error)
{
    try
    {
        System candidate;
        ReadDefinitionFields(source, candidate, {"id", "name", "version"});
        const auto version = candidate.version;
        if (version < kSchemaVersion || version > 5 || source.value("kind",std::string{}) != "System")
            throw std::runtime_error("Particle Editor requires a module-stack System asset (v2-v5). Legacy graph assets cannot be edited; the original file was not modified.");
        if (version < 4 && HasTypedData(source)) throw std::runtime_error("Typed values require source format v4");
        if (source.at("kind") != "System") throw std::runtime_error("Expected a System asset");
        SystemAsset runtime;
        if (!DecodeSystemSettings(source.at("runtime"),runtime,error)) return false;
        if (version < 5 && source.at("runtime").contains("timing")) throw std::runtime_error("System timing requires source format v5");
        candidate.timing = runtime.timing; candidate.completion = runtime.completion;
        candidate.systemAttributes = runtime.systemAttributes;
        candidate.systemSpawn = runtime.systemSpawn;
        candidate.systemUpdate = runtime.systemUpdate;
        if (version < 5 && runtime.completion.enabled) throw std::runtime_error("System completion requires source format v5");
        const auto& emitters = source.at("emitters"); const auto& parameters = source.at("parameters");
        if (runtime.id != candidate.id || runtime.name != candidate.name || !emitters.is_array() || emitters.size() != runtime.emitters.size() || !parameters.is_array() || parameters.size() > 4096)
            throw std::runtime_error("Inconsistent v2 system data");
        for (const auto& entry : parameters)
        {
            const auto type = entry.at("type").get<uint32_t>();
            if (type > static_cast<uint32_t>(ValueType::Bool)) throw std::runtime_error("Unsupported parameter type");
            Parameter parameter;
            ReadDefinitionFields(entry, parameter, {"id", "name"});
            parameter.type = static_cast<ValueType>(type);
            parameter.value = DecodeValue(entry.at("value"), parameter.type);
            candidate.parameters.push_back(std::move(parameter));
        }
        for (size_t i = 0; i < emitters.size(); ++i)
        {
            const auto& entry = emitters[i]; Emitter emitter;
            emitter.settings = std::move(runtime.emitters[i]);
            if (entry.at("id").get<std::string>() != emitter.settings.id) throw std::runtime_error("Emitter settings identity mismatch");
            ReadDefinitionFields(entry, emitter, {"enabled"});
            emitter.position = entry.value("position", std::array<float, 2> {});
            if (entry.contains("parent")) emitter.parent = DecodeReference(entry.at("parent"));
            if (entry.contains("stackOverrides"))
            {
                const auto& values = entry.at("stackOverrides");
                if (!values.is_array() || values.size() > 64) throw std::runtime_error("Invalid inherited stage override list");
                for (const auto& value : values)
                {
                    Emitter::StackOverride item;
                    ReadDefinitionFields(value, item, {"stack"});
                    if (value.contains("enabled")) item.enabled = value.at("enabled").get<bool>();
                    if (value.contains("iterations")) item.iterations = value.at("iterations").get<uint32_t>();
                    if (value.contains("name")) item.name = value.at("name").get<std::string>();
                    if (value.contains("bindings")) item.bindings = DecodeStageBindings(value.at("bindings"));
                    emitter.stackOverrides.push_back(std::move(item));
                }
            }
            if (entry.contains("overrides"))
            {
                const auto& values = entry.at("overrides");
                if (!values.is_array() || values.size() > 4096) throw std::runtime_error("Invalid inherited module override list");
                for (const auto& value : values)
                {
                    Emitter::ModuleOverride item;
                    ReadDefinitionFields(value, item, {"module"});
                    if (value.contains("enabled")) item.enabled = value.at("enabled").get<bool>();
                    if (!value.at("inputs").is_object() || value.at("inputs").size() > 256) throw std::runtime_error("Invalid override input list");
                    for (const auto& [name,input] : value.at("inputs").items()) item.inputs[name] = DecodeInput(input);
                    emitter.overrides.push_back(std::move(item));
                }
            }
            const auto& stacks = entry.at("stacks");
            if (!stacks.is_array() || stacks.size() > 128) throw std::runtime_error("Invalid stack list");
            for (const auto& stackJson : stacks)
            {
                Stack stack;
                ReadDefinitionFields(stackJson, stack, {"id", "name", "enabled", "iterations"});
                const auto stage = stackJson.at("stage").get<uint32_t>();
                if (stage > 7) throw std::runtime_error("Unknown stack stage");
                stack.stage = static_cast<AuthoringStage>(stage);
                if (stackJson.contains("bindings")) stack.bindings = DecodeStageBindings(stackJson.at("bindings"));
                const auto& modules = stackJson.at("modules");
                if (!modules.is_array() || modules.size() > 4096) throw std::runtime_error("Invalid module list");
                for (const auto& moduleJson : modules)
                {
                    Module module;
                    ReadDefinitionFields(moduleJson, module, {"id", "script", "enabled"});
                    if (moduleJson.contains("scriptAsset")) module.scriptAsset = DecodeReference(moduleJson.at("scriptAsset"));
                    if (!moduleJson.at("inputs").is_object() || moduleJson.at("inputs").size() > 256) throw std::runtime_error("Invalid input list");
                    for (const auto& [name,inputJson] : moduleJson.at("inputs").items())
                    {
                        Input input = DecodeInput(inputJson);
                        module.inputs.emplace(name,std::move(input));
                    }
                    stack.modules.push_back(std::move(module));
                }
                emitter.stacks.push_back(std::move(stack));
            }
            candidate.emitters.push_back(std::move(emitter));
        }
        if (source.contains("comments"))
        {
            const auto& comments = source.at("comments");
            if (!comments.is_array() || comments.size() > 256) throw std::runtime_error("Invalid comment list");
            for (const auto& entry : comments)
            {
                Comment comment;
                if (!entry.contains("id")) comment.id = Guid::New().ToString();
                ReadDefinitionFields(entry, comment);
                if (comment.text.size() > 4096) throw std::runtime_error("Comment text is too long");
                comment.position = entry.value("position",std::array<float,2>{});
                comment.size = entry.value("size",std::array<float,2>{220,120});
                candidate.comments.push_back(std::move(comment));
            }
        }
        if (source.contains("groups"))
        {
            const auto& groups = source.at("groups");
            if (!groups.is_array() || groups.size() > 256) throw std::runtime_error("Invalid group list");
            for (const auto& entry : groups)
            {
                Group group;
                if (!entry.contains("id")) group.id = Guid::New().ToString();
                ReadDefinitionFields(entry, group);
                if (group.title.size() > 256) throw std::runtime_error("Group title is too long");
                candidate.groups.push_back(std::move(group));
            }
        }
        if (candidate.version < kStageControlVersion && HasStageControls(candidate)) throw std::runtime_error("Simulation AuthoringStage controls require source format v3");
        std::vector<Issue> issues;
        if (!Validate(candidate,issues)) throw std::runtime_error(issues.front().message);
        system.SwapAuthoringState(candidate); error.clear(); return true;
    }
    catch (const std::exception& exception) { error = exception.what(); return false; }
}
}

// These built-in authoring types persist through their versioned VFX source
// codecs. Reject the generic archive route so it cannot hide a complete source
// document inside a string field.
void System::Transfer(Core::ObjectArchive& archive)
{
    (void)archive;
    throw std::invalid_argument(
        "VFX System uses its versioned source codec; generic ObjectArchive transfer is unsupported.");
}

std::string Serialize(const System& system, bool editorData)
{
    return EncodeSystemSource(system, editorData).dump(2);
}

std::string SemanticSource(const System& system)
{
    return Serialize(system, false);
}

bool Deserialize(std::string_view text, System& system, std::string& error)
{
    if (text.size() > kMaxSourceBytes)
    {
        error = "VFX source exceeds 64 MiB";
        return false;
    }
    try
    {
        return DecodeSystemSource(Json::parse(text), system, error);
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

bool IsSystemSource(std::string_view text)
{
    if (text.size() > kMaxSourceBytes)
        return false;
    try
    {
        return IsSystemHeader(Json::parse(text));
    }
    catch (const std::exception&)
    {
        return false;
    }
}

bool Load(const std::filesystem::path& path, System& system, std::string& error)
{
    return LoadSourceAsset(path, system, Deserialize, error);
}

bool Save(const std::filesystem::path& path, const System& system, std::string& error)
{
    try
    {
        if (NLS::Core::FilesystemQuery::Exists(path).value && !IsSystemSource(ReadSourceFile(path)))
        {
            error = "Choose a new file: saving v2-v5 over a legacy or different asset kind is not allowed";
            return false;
        }
        const auto source = EncodeSystemSource(system, true);
        System validated;
        if (!DecodeSystemSource(source, validated, error))
            return false;
        return WriteSourceFile(path, source.dump(2), error);
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

static Json EncodeScriptSource(const ScriptAsset& asset, bool editor)
{
    auto result = WriteDefinitionFields(asset);
    result["kind"] = KindName(asset.kind);
    result["versions"] = Json::array();
    for (const auto& version : asset.versions)
    {
        auto row = WriteDefinitionFields(version);
        row.update({{"stages", Json::array()}, {"inputs", Json::array()}, {"attributes", Json::array()},
            {"graph", EncodeGraph(version.graph, editor)}, {"calls", Json::array()}, {"switches", Json::array()}});
        if (!version.stageGraphs.empty())
        {
            row["stageGraphs"] = Json::array();
            for (const auto& staged : version.stageGraphs)
                row["stageGraphs"].push_back({{"stage",static_cast<uint32_t>(staged.stage)},
                    {"graph",EncodeGraph(staged.graph,editor)}});
        }
        for (auto stage : version.stages) row["stages"].push_back(static_cast<uint32_t>(stage));
        for (const auto& input : version.inputs)
        {
            auto inputRow = WriteDefinitionFields(input);
            // Preserve the source schema's spelling while the C++ field uses
            // a legal identifier. FormerlySerializedAs accepts existing files.
            inputRow["static"] = inputRow.at("isStatic");
            inputRow.erase("isStatic");
            inputRow["type"] = static_cast<uint32_t>(input.type);
            inputRow["default"] = EncodeValue(input.defaultValue, input.type);
            const auto& metadata = input.metadata;
            if (!metadata.displayName.empty() || !metadata.tooltip.empty() || !metadata.unit.empty() ||
                !metadata.visibleIf.empty() || metadata.hasRange || metadata.step > 0)
                inputRow["metadata"] = WriteDefinitionFields(metadata);
            row["inputs"].push_back(std::move(inputRow));
        }
        for (const auto& attribute : version.attributes)
        {
            auto fields = WriteDefinitionFields(attribute);
            fields["type"] = static_cast<uint32_t>(attribute.type);
            fields["default"] = EncodeValue(attribute.defaultValue, attribute.type);
            row["attributes"].push_back(std::move(fields));
        }
        for (const auto& call : version.calls)
        {
            auto fields = WriteDefinitionFields(call);
            fields.update({{"node", call.node}, {"script", EncodeReference(call.script)}, {"arguments", call.arguments}});
            row["calls"].push_back(std::move(fields));
        }
        for (const auto& branch : version.switches)
        {
            auto fields = WriteDefinitionFields(branch);
            fields.update({{"node", branch.node}, {"true", branch.whenTrue}, {"false", branch.whenFalse}});
            row["switches"].push_back(std::move(fields));
        }
        result["versions"].push_back(std::move(row));
    }
    if (HasTypedData(result)) result["version"] = 4;
    return result;
}

static bool DecodeScriptSource(const Json& source, ScriptAsset& asset, std::string& error)
{
    try
    {
        ScriptAsset candidate;
        ReadDefinitionFields(source, candidate, {"id", "name", "version", "category", "description", "exposedVersion"});
        if (candidate.version < 4 && HasTypedData(source)) throw std::runtime_error("Typed script data requires format v4");
        const auto kind = source.at("kind").get<std::string>();
        if (kind == "Module") candidate.kind = AssetKind::Module; else if (kind == "Function") candidate.kind = AssetKind::Function; else if (kind == "DynamicInput") candidate.kind = AssetKind::DynamicInput; else throw std::runtime_error("Expected a VFX script asset");
        const auto& versions = source.at("versions");
        if (!versions.is_array() || versions.size() > 256) throw std::runtime_error("Invalid script version list");
        for (const auto& row : versions)
        {
            ScriptVersion version;
            ReadDefinitionFields(row, version, {"id", "major", "minor", "description"});
            if (version.capabilities & ~static_cast<uint32_t>(ModuleCapability_All)) throw std::runtime_error("Unknown module capability");
            version.stages.clear(); if (!row.at("stages").is_array() || row.at("stages").size() > 8) throw std::runtime_error("Invalid script usage list");
            for (const auto& stage : row.at("stages")) { const auto value = stage.get<uint32_t>(); if (value > 7) throw std::runtime_error("Unknown script stage"); version.stages.push_back(static_cast<AuthoringStage>(value)); }
            if (!row.at("inputs").is_array() || row.at("inputs").size() > 256) throw std::runtime_error("Invalid script inputs");
            for (const auto& input : row.at("inputs"))
            {
                const auto type = input.at("type").get<uint32_t>(); if (type > static_cast<uint32_t>(ValueType::Bool)) throw std::runtime_error("Unknown script input type");
                ScriptInput parsed;
                ReadDefinitionFields(input, parsed, {"id", "name"});
                parsed.type = static_cast<ValueType>(type);
                parsed.defaultValue = DecodeValue(input.at("default"), parsed.type);
                if (input.contains("metadata"))
                {
                    ReadDefinitionFields(input.at("metadata"), parsed.metadata);
                    if (parsed.metadata.displayName.size() > 256 || parsed.metadata.tooltip.size() > 2048 ||
                        parsed.metadata.unit.size() > 32 || parsed.metadata.visibleIf.size() > 128 ||
                        !std::isfinite(parsed.metadata.minimum) || !std::isfinite(parsed.metadata.maximum) ||
                        !std::isfinite(parsed.metadata.step) || parsed.metadata.step < 0 ||
                        (parsed.metadata.hasRange && parsed.metadata.minimum > parsed.metadata.maximum))
                        throw std::runtime_error("Invalid script input metadata");
                }
                version.inputs.push_back(std::move(parsed));
            }
            if (row.contains("attributes"))
            {
                const auto& attributes = row.at("attributes");
                if (!attributes.is_array() || attributes.size() > 1024) throw std::runtime_error("Invalid script attribute list");
                std::unordered_set<std::string> names;
                for (const auto& data : attributes)
                {
                    Attribute attribute;
                    ReadDefinitionFields(data, attribute, {"name"});
                    const auto type = data.at("type").get<uint32_t>();
                    if (type > static_cast<uint32_t>(ValueType::Bool) || attribute.name.empty() || !names.insert(attribute.name).second)
                        throw std::runtime_error("Invalid script attribute");
                    attribute.type = static_cast<ValueType>(type);
                    attribute.defaultValue = NLS::VFX::DecodeValue(data.at("default"),attribute.type);
                    version.attributes.push_back(std::move(attribute));
                }
            }
            version.graph = DecodeGraph(row.at("graph"));
            if (row.contains("stageGraphs"))
            {
                const auto& stagedGraphs = row.at("stageGraphs");
                if (!stagedGraphs.is_array() || stagedGraphs.size() > 8) throw std::runtime_error("Invalid stage-specific graph list");
                for (const auto& staged : stagedGraphs)
                {
                    const auto stage = staged.at("stage").get<uint32_t>();
                    if (stage > 7) throw std::runtime_error("Unknown stage-specific graph stage");
                    version.stageGraphs.push_back({static_cast<AuthoringStage>(stage),DecodeGraph(staged.at("graph"))});
                }
            }
            if (!row.at("calls").is_array() || row.at("calls").size() > 1024 || !row.at("switches").is_array() || row.at("switches").size() > 1024) throw std::runtime_error("Invalid script call/switch list");
            for (const auto& entry : row.at("calls"))
            {
                ScriptCall call;
                ReadDefinitionFields(entry, call, {"output"});
                call.node = entry.at("node").get<NodeId>();
                call.script = DecodeReference(entry.at("script"));
                call.arguments = entry.at("arguments").get<std::map<std::string, NodeId>>();
                version.calls.push_back(std::move(call));
            }
            for (const auto& entry : row.at("switches"))
            {
                ScriptSwitch branch;
                ReadDefinitionFields(entry, branch, {"input"});
                branch.node = entry.at("node").get<NodeId>();
                branch.whenTrue = entry.at("true").get<NodeId>();
                branch.whenFalse = entry.at("false").get<NodeId>();
                version.switches.push_back(std::move(branch));
            }
            candidate.versions.push_back(std::move(version));
        }
        if (!ValidateScript(candidate,error)) return false;
        asset.SwapAuthoringState(candidate); error.clear(); return true;
    }
    catch (const std::exception& exception) { error = exception.what(); return false; }
}
static Json EncodeEmitterSource(const EmitterSource& asset, bool editor)
{
    auto result = WriteDefinitionFields(asset);
    result["kind"] = "Emitter";
    result["versions"] = Json::array();
    for (const auto& version : asset.versions)
    {
        System wrapper; wrapper.id = asset.id; wrapper.name = asset.name; wrapper.emitters = {version.emitter};
        auto fields = WriteDefinitionFields(version);
        fields["body"] = EncodeSystemSource(wrapper, editor);
        result["versions"].push_back(std::move(fields));
    }
    if (HasTypedData(result)) result["version"] = 4;
    return result;
}

static bool DecodeEmitterSource(const Json& source, EmitterSource& asset, std::string& error)
{
    try
    {
        if (source.at("kind") != "Emitter") throw std::runtime_error("Expected an emitter asset");
        EmitterSource candidate;
        ReadDefinitionFields(source, candidate, {"id", "name", "version", "exposedVersion"});
        if (!source.at("versions").is_array() || source.at("versions").size() > 256) throw std::runtime_error("Invalid emitter version list");
        for (const auto& row : source.at("versions"))
        {
            System body; if (!DecodeSystemSource(row.at("body"),body,error)) return false;
            if (body.id != candidate.id || body.name != candidate.name || body.emitters.size() != 1) throw std::runtime_error("Emitter body identity mismatch");
            EmitterVersion version;
            ReadDefinitionFields(row, version, {"id", "major", "minor", "description"});
            version.emitter = std::move(body.emitters.front());
            candidate.versions.push_back(std::move(version));
        }
        if (!ValidateEmitterSource(candidate,error)) return false;
        asset.SwapAuthoringState(candidate); error.clear(); return true;
    }
    catch (const std::exception& exception) { error = exception.what(); return false; }
}
void ScriptAsset::Transfer(Core::ObjectArchive& archive)
{
    (void)archive;
    throw std::invalid_argument(
        "VFX Script uses its versioned source codec; generic ObjectArchive transfer is unsupported.");
}

void EmitterSource::Transfer(Core::ObjectArchive& archive)
{
    (void)archive;
    throw std::invalid_argument(
        "VFX Emitter uses its versioned source codec; generic ObjectArchive transfer is unsupported.");
}

std::string SerializeScript(const ScriptAsset& asset, bool editorData)
{
    return EncodeScriptSource(asset, editorData).dump(2);
}

bool DeserializeScript(std::string_view text, ScriptAsset& asset, std::string& error)
{
    try
    {
        if (text.size() > kMaxSourceBytes) throw std::runtime_error("Script asset exceeds 64 MiB");
        return DecodeScriptSource(Json::parse(text), asset, error);
    }
    catch (const std::exception& exception) { error = exception.what(); return false; }
}

bool TryGetSourceAssetKind(std::string_view text, AssetKind& kind, std::string& error)
{
    error.clear();
    if (text.size() > kMaxSourceBytes)
    {
        error = "VFX source exceeds 64 MiB";
        return false;
    }

    try
    {
        const auto source = Json::parse(std::string(text));
        if (!source.is_object() || !source["kind"].is_string())
            throw std::invalid_argument("VFX source has no string asset kind.");

        const auto name = source["kind"].get<std::string>();
        static constexpr std::array<std::pair<std::string_view, AssetKind>, 10> kinds {{
            { "System", AssetKind::System },
            { "Emitter", AssetKind::Emitter },
            { "Module", AssetKind::Module },
            { "Function", AssetKind::Function },
            { "DynamicInput", AssetKind::DynamicInput },
            { "ParameterCollection", AssetKind::ParameterCollection },
            { "ParameterDefinitions", AssetKind::ParameterDefinitions },
            { "EffectType", AssetKind::EffectType },
            { "DataChannel", AssetKind::DataChannel },
            { "SimCache", AssetKind::SimCache }
        }};
        const auto match = std::find_if(kinds.begin(), kinds.end(), [&](const auto& entry)
        {
            return entry.first == name;
        });
        if (match == kinds.end())
            throw std::invalid_argument("Unknown VFX source asset kind: " + name);

        kind = match->second;
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

std::string SerializeEmitterSource(const EmitterSource& asset, bool editorData)
{
    return EncodeEmitterSource(asset, editorData).dump(2);
}

bool DeserializeEmitterSource(std::string_view text, EmitterSource& asset, std::string& error)
{
    try
    {
        if (text.size() > kMaxSourceBytes) throw std::runtime_error("Emitter asset exceeds 64 MiB");
        return DecodeEmitterSource(Json::parse(text), asset, error);
    }
    catch (const std::exception& exception) { error = exception.what(); return false; }
}

bool LoadScript(const std::filesystem::path& path, ScriptAsset& asset, std::string& error)
{
    return LoadSourceAsset(path, asset, DeserializeScript, error);
}

bool LoadEmitterSource(const std::filesystem::path& path, EmitterSource& asset, std::string& error)
{
    return LoadSourceAsset(path, asset, DeserializeEmitterSource, error);
}

bool SaveScript(const std::filesystem::path& path, const ScriptAsset& asset, std::string& error)
{
    return ValidateScript(asset, error) && SaveLibraryAsset(path, asset, KindName(asset.kind), SerializeScript, error);
}

bool SaveEmitterSource(const std::filesystem::path& path, const EmitterSource& asset, std::string& error)
{
    return ValidateEmitterSource(asset, error) && SaveLibraryAsset(path, asset, "Emitter", SerializeEmitterSource, error);
}
}
