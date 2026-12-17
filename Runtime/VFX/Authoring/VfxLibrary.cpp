#include "VfxLibrary.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include "VfxAuthoringValidation.h"
#include "VFX/VfxAssetValidation.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include <Guid.h>

namespace NLS::VFX
{
namespace
{
template<class T> auto ScriptAuthoringState(T& asset)
{
    return std::tie(asset.version,asset.kind,asset.id,asset.name,asset.category,asset.description,
        asset.exposedVersion,asset.visible,asset.suggested,asset.deprecated,asset.versions);
}
template<class T> auto EmitterAuthoringState(T& asset)
{
    return std::tie(asset.version,asset.id,asset.name,asset.exposedVersion,asset.versions);
}
bool ValidId(const std::string& id) { const auto parsed = Guid::TryParse(id); return parsed && parsed->IsValid(); }
bool Finite(const Value& value) { return std::all_of(value.begin(),value.end(),[](float v) { return std::isfinite(v); }); }
std::string ScopedId(const std::string& scope,const std::string& id)
{
    const auto hash = [](std::string_view text,uint64_t seed) { for (unsigned char c : text) seed = (seed^c)*1099511628211ull; return seed; };
    const auto key = scope+":"+id; std::ostringstream stream;
    stream << std::hex << std::setfill('0') << std::setw(16) << hash(key,1469598103934665603ull) << std::setw(16) << hash(key,7809847782465536322ull);
    auto value = stream.str(); return value.substr(0,8)+"-"+value.substr(8,4)+"-"+value.substr(12,4)+"-"+value.substr(16,4)+"-"+value.substr(20);
}
template<class Asset> auto FindVersion(const Asset& asset,const std::string& id)
{
    const auto key = id.empty() ? asset.exposedVersion : id;
    const auto found = std::find_if(asset.versions.begin(),asset.versions.end(),[&](const auto& version) { return version.id == key; });
    return found == asset.versions.end() ? nullptr : &*found;
}
template<class Asset> void ValidateVersions(const Asset& asset)
{
    if ((asset.version != kSchemaVersion && asset.version != 4) || !ValidId(asset.id) || asset.name.empty() || asset.versions.empty() || asset.versions.size() > 256 || !FindVersion(asset,asset.exposedVersion))
        throw std::runtime_error("Invalid versioned VFX asset header or exposed version");
    std::set<std::string> ids; std::set<std::pair<uint32_t,uint32_t>> numbers;
    for (const auto& version : asset.versions)
        if (!ValidId(version.id) || !version.major || !ids.insert(version.id).second || !numbers.emplace(version.major,version.minor).second)
            throw std::runtime_error("Invalid or duplicate VFX version ID/number");
}
}
void ScriptAsset::CopyAuthoringStateFrom(const ScriptAsset& source)
{
    if (this == &source) return;
    ScriptAsset candidate;
    ScriptAuthoringState(candidate) = ScriptAuthoringState(source);
    SwapAuthoringState(candidate);
}

void ScriptAsset::SwapAuthoringState(ScriptAsset& other) noexcept
{
    if (this == &other) return;
    auto current = ScriptAuthoringState(*this);
    auto replacement = ScriptAuthoringState(other);
    static_assert(noexcept(current.swap(replacement)));
    current.swap(replacement);
}

void EmitterSource::CopyAuthoringStateFrom(const EmitterSource& source)
{
    if (this == &source) return;
    EmitterSource candidate;
    EmitterAuthoringState(candidate) = EmitterAuthoringState(source);
    SwapAuthoringState(candidate);
}

void EmitterSource::SwapAuthoringState(EmitterSource& other) noexcept
{
    if (this == &other) return;
    auto current = EmitterAuthoringState(*this);
    auto replacement = EmitterAuthoringState(other);
    static_assert(noexcept(current.swap(replacement)));
    current.swap(replacement);
}

std::unique_ptr<ScriptAsset> CreateScript(AssetKind kind,std::string name)
{
    auto asset = std::make_unique<ScriptAsset>(); asset->kind = kind; asset->id = Guid::New().ToString(); asset->name = std::move(name);
    ScriptVersion version; version.id = Guid::New().ToString(); version.graph.id = Guid::New().ToString();
    version.inputs.push_back({Guid::New().ToString(),"Value",ValueType::Float,{1,0,0,0}});
    const auto input = AddNode(version.graph,Operation::Parameter); FindNode(version.graph,input)->name = "Module.Value";
    const auto output = AddNode(version.graph,Operation::WriteAttribute); FindNode(version.graph,output)->name = kind == AssetKind::Module ? "Particles.Size" : "Output";
    FindNode(version.graph,output)->inputs = {input}; FindNode(version.graph,output)->position = {300,0};
    asset->exposedVersion = version.id; asset->versions.push_back(std::move(version)); return asset;
}
std::unique_ptr<ScriptAsset> CreateEngineModuleAsset(const ModuleDefinition& definition,const Graph& graph)
{
    auto asset = std::make_unique<ScriptAsset>(); asset->kind = AssetKind::Module;
    asset->id = ScopedId("vfx.engine.module",definition.id);
    asset->name = definition.name; asset->category = definition.category; asset->description = definition.description;
    asset->visible = true;
    ScriptVersion version;
    version.id = ScopedId("vfx.engine.module.version",definition.id+"/1.0");
    version.major = 1; version.minor = 0; version.description = definition.description;
    version.capabilities = definition.capabilities;
    version.graph = graph;
    version.attributes.clear();
    for (const auto& attribute : definition.attributes)
        version.attributes.push_back({attribute.name,attribute.type,attribute.defaultValue});
    if (!definition.requiresModule.empty())
    {
        // Dependencies are asset names, not code-defined ids.
        const auto* required = FindModule(definition.requiresModule);
        version.requiresBefore.push_back(required ? required->name : definition.requiresModule);
    }
    if (version.graph.id.empty()) version.graph.id = ScopedId("vfx.engine.module.graph",definition.id);
    version.stages = {definition.stage};
    for (const auto stage : definition.additionalStages)
        if (std::find(version.stages.begin(),version.stages.end(),stage) == version.stages.end()) version.stages.push_back(stage);
    for (const auto& input : definition.inputs)
        version.inputs.push_back({ScopedId("vfx.engine.module.input",definition.id+"/"+input.name),input.name,
            input.type,input.defaultValue,false,input.metadata});
    asset->exposedVersion = version.id; asset->versions.push_back(std::move(version)); return asset;
}
std::string EngineModuleAssetId(std::string_view moduleId)
{ return ScopedId("vfx.engine.module",std::string(moduleId)); }
std::string EngineModuleVersionId(std::string_view moduleId)
{ return ScopedId("vfx.engine.module.version",std::string(moduleId)+"/1.0"); }
std::unique_ptr<ScriptAsset> DuplicateScript(const ScriptAsset& source)
{
    auto copy = std::make_unique<ScriptAsset>();
    copy->CopyAuthoringStateFrom(source);
    copy->id = Guid::New().ToString();
    for (auto& version : copy->versions)
    {
        const auto wasExposed = version.id == source.exposedVersion;
        version.id = Guid::New().ToString();
        version.graph.id = Guid::New().ToString();
        for (auto& staged : version.stageGraphs) staged.graph.id = Guid::New().ToString();
        for (auto& input : version.inputs) input.id = Guid::New().ToString();
        if (wasExposed) copy->exposedVersion = version.id;
    }
    return copy;
}
bool IsPathWithin(const std::filesystem::path& path,const std::filesystem::path& root)
{
    const auto normalizedPath = std::filesystem::absolute(path).lexically_normal();
    const auto normalizedRoot = std::filesystem::absolute(root).lexically_normal();
    const auto relative = normalizedPath.lexically_relative(normalizedRoot);
    if (relative.empty() || relative.is_absolute()) return false;
    return *relative.begin() != "..";
}
std::unique_ptr<EmitterSource> CreateEmitterSource(std::string name)
{
    auto asset = std::make_unique<EmitterSource>(); asset->id = Guid::New().ToString(); asset->name = std::move(name);
    EmitterVersion version; version.id = Guid::New().ToString(); version.emitter = CreateEmitter(asset->name);
    asset->exposedVersion = version.id; asset->versions.push_back(std::move(version)); return asset;
}
const ScriptVersion* SelectVersion(const ScriptAsset& asset,const std::string& version) { return FindVersion(asset,version); }
const EmitterVersion* SelectVersion(const EmitterSource& asset,const std::string& version) { return FindVersion(asset,version); }
bool ValidateScript(const ScriptAsset& asset,std::string& error)
{
    try
    {
        ValidateVersions(asset);
        if (asset.kind != AssetKind::Module && asset.kind != AssetKind::Function && asset.kind != AssetKind::DynamicInput) throw std::runtime_error("Unsupported VFX script asset kind");
        for (const auto& version : asset.versions)
        {
            if (version.inputs.size() > 256 || version.stages.empty() || version.calls.size() > 1024 || version.switches.size() > 1024) throw std::runtime_error("Script input, stage or call limit exceeded");
            if (version.capabilities & ~static_cast<uint32_t>(ModuleCapability_All)) throw std::runtime_error("Unknown module capability");
            std::set<std::string> names,ids; std::set<uint32_t> stages; std::set<NodeId> special;
            for (const auto stage : version.stages) if (static_cast<uint32_t>(stage) > 7 || !stages.insert(static_cast<uint32_t>(stage)).second) throw std::runtime_error("Invalid script usage stages");
            for (const auto& input : version.inputs)
            {
                const auto& metadata = input.metadata;
                if (!ValidId(input.id) || input.name.empty() || !names.insert(input.name).second || !ids.insert(input.id).second || !ValidValue(input.defaultValue,input.type) || (input.isStatic && input.type != ValueType::Float && input.type != ValueType::Bool))
                    throw std::runtime_error("Invalid or duplicate script input");
                if (metadata.displayName.size() > 256 || metadata.tooltip.size() > 2048 || metadata.unit.size() > 32 ||
                    metadata.visibleIf.size() > 128 || !std::isfinite(metadata.minimum) || !std::isfinite(metadata.maximum) ||
                    !std::isfinite(metadata.step) || metadata.step < 0 || (metadata.hasRange && metadata.minimum > metadata.maximum))
                    throw std::runtime_error("Invalid script input metadata");
                if (!metadata.visibleIf.empty())
                    if (std::none_of(version.inputs.begin(),version.inputs.end(),
                        [&](const auto& other) { return other.name == metadata.visibleIf; }))
                        throw std::runtime_error("Input visibility references an unknown input: "+metadata.visibleIf);
            }
            std::set<std::string> attributeNames;
            for (const auto& attribute : version.attributes)
                if (attribute.name.empty() || !attributeNames.insert(attribute.name).second ||
                    !IsValueType(attribute.type) || !ValidValue(attribute.defaultValue,attribute.type))
                    throw std::runtime_error("Invalid or duplicate script attribute");
            // Metadata-only engine assets may be created before a graph is
            // captured. Runtime compilation still rejects them because they
            // cannot lower; validation only enforces outputs when a graph exists.
            const auto validateGraph = [&](const Graph& graph)
            {
                if (!ValidateGraphShape(graph, error))
                    throw std::runtime_error(error);
                if (graph.nodes.empty()) return;
                size_t outputs = 0; std::set<std::string> outputNames;
                for (const auto& node : graph.nodes) if (node.operation == Operation::WriteAttribute)
                {
                    ++outputs;
                    if (!outputNames.insert(node.name).second) throw std::runtime_error("Script has multiple writers for one output");
                    if (asset.kind != AssetKind::Module && node.name != "Output") throw std::runtime_error("Function and dynamic input scripts write only Output");
                    const bool validOutput = node.name.starts_with("Particles.") || node.name.starts_with("Emitter.");
                    if (asset.kind == AssetKind::Module && !validOutput) throw std::runtime_error("Module outputs must name particle or emitter attributes");
                }
                if (!outputs || (asset.kind != AssetKind::Module && outputs != 1))
                    throw std::runtime_error("Invalid script output count");
            };
            validateGraph(version.graph);
            std::set<uint32_t> stageGraphs;
            for (const auto& staged : version.stageGraphs)
            {
                if (static_cast<uint32_t>(staged.stage) > 7 || !stages.contains(static_cast<uint32_t>(staged.stage)) ||
                    !stageGraphs.insert(static_cast<uint32_t>(staged.stage)).second)
                    throw std::runtime_error("Invalid stage-specific graph");
                validateGraph(staged.graph);
            }
            for (const auto& call : version.calls)
            {
                const auto* node = FindNode(version.graph,call.node);
                if (!node || node->operation != Operation::Parameter || !special.insert(call.node).second || call.script.Empty() || call.arguments.size() > 256 || call.output != "Output") throw std::runtime_error("Invalid function call node");
                if (!IsValidVersionReference(call.script))
                    throw std::runtime_error("Invalid versioned asset reference");
                for (const auto& [name,id] : call.arguments)
                    if (const auto* argument = FindNode(version.graph,id); name.empty() || (id && (!argument || argument->operation == Operation::WriteAttribute))) throw std::runtime_error("Function argument references a missing or terminal node");
            }
            for (const auto& branch : version.switches)
            {
                const auto* node = FindNode(version.graph,branch.node);
                const auto input = std::find_if(version.inputs.begin(),version.inputs.end(),[&](const auto& value) { return value.name == branch.input && value.isStatic; });
                if (!node || node->operation != Operation::Parameter || !special.insert(branch.node).second || input == version.inputs.end() || (branch.whenTrue && !FindNode(version.graph,branch.whenTrue)) || (branch.whenFalse && !FindNode(version.graph,branch.whenFalse))) throw std::runtime_error("Invalid static switch node");
            }
        }
        error.clear(); return true;
    }
    catch (const std::exception& exception) { error = exception.what(); return false; }
}
bool ValidateEmitterSource(const EmitterSource& asset,std::string& error)
{
    try
    {
        ValidateVersions(asset);
        for (const auto& version : asset.versions)
        {
            System wrapper;
            wrapper.id = asset.id;
            wrapper.name = asset.name;
            wrapper.emitters = {version.emitter};
            std::vector<Issue> issues;
            if (!Validate(wrapper, issues))
            {
                error = issues.front().message;
                return false;
            }
            if (!ValidateEmitterAsset(version.emitter.settings, error))
                return false;
        }
        error.clear(); return true;
    }
    catch (const std::exception& exception) { error = exception.what(); return false; }
}
Module InstantiateModule(const ScriptAsset& asset,const std::string& version)
{
    Module module; const auto* selected = SelectVersion(asset,version);
    if (!selected || asset.kind != AssetKind::Module) return module;
    module.id = Guid::New().ToString();
    // The asset name is the stable display/diagnostic identity; execution is
    // resolved through scriptAsset and the asset graph.
    module.script = asset.name;
    module.scriptAsset = {asset.id,selected->id};
    for (const auto& input : selected->inputs) { module.inputs[input.name].value = input.defaultValue; module.inputs[input.name].type = input.type; }
    return module;
}
Emitter InstantiateEmitter(const EmitterSource& asset,const std::string& version)
{
    auto emitter = CreateEmitter(asset.name); emitter.stacks.clear();
    if (const auto* selected = SelectVersion(asset,version)) emitter.parent = {asset.id,selected->id};
    return emitter;
}
bool SourceLibrary::Add(const ScriptAsset& asset,std::filesystem::path path,std::string& error)
{
    if (!ValidateScript(asset,error)) return false;
    if (m_paths.contains(asset.id)) { error = "Duplicate VFX source identity: "+asset.id; return false; }
    auto snapshot = std::make_shared<ScriptAsset>(); snapshot->CopyAuthoringStateFrom(asset);
    m_paths[asset.id] = std::move(path); m_scripts.emplace(asset.id,std::move(snapshot)); return true;
}
bool SourceLibrary::Add(const EmitterSource& asset,std::filesystem::path path,std::string& error)
{
    if (!ValidateEmitterSource(asset,error)) return false;
    if (m_paths.contains(asset.id)) { error = "Duplicate VFX source identity: "+asset.id; return false; }
    auto snapshot = std::make_shared<EmitterSource>(); snapshot->CopyAuthoringStateFrom(asset);
    m_paths[asset.id] = std::move(path); m_emitters.emplace(asset.id,std::move(snapshot)); return true;
}
const ScriptAsset* SourceLibrary::Script(std::string_view id) const { const auto found = m_scripts.find(std::string(id)); return found == m_scripts.end() ? nullptr : found->second.get(); }
const EmitterSource* SourceLibrary::EmitterAsset(std::string_view id) const { const auto found = m_emitters.find(std::string(id)); return found == m_emitters.end() ? nullptr : found->second.get(); }
std::optional<SourceDependency> SourceLibrary::Dependency(std::string_view id) const
{
    const auto path = m_paths.find(std::string(id)); if (path == m_paths.end()) return {};
    if (const auto* asset = Script(id)) return SourceDependency{std::string(id),SerializeScript(*asset,false),path->second};
    if (const auto* asset = EmitterAsset(id)) return SourceDependency{std::string(id),SerializeEmitterSource(*asset,false),path->second};
    return {};
}
std::string SourceLibrary::SemanticSource() const
{
    std::string result; for (const auto& [id,path] : m_paths) { result += id; result += Dependency(id)->semanticSource; } return result;
}
bool SourceLibrary::Refresh(std::span<const std::filesystem::path> roots,std::string& error)
{
    SourceLibrary candidate; std::set<std::filesystem::path> visited;
    try
    {
        for (const auto& root : roots)
        {
            if (root.empty() || !NLS::Core::FilesystemQuery::Exists(root).value) continue;
            for (const auto& entry : std::filesystem::recursive_directory_iterator(root,std::filesystem::directory_options::skip_permission_denied))
            {
                if (!entry.is_regular_file()) continue;
                // Keep the source root spelling for project-relative dependency tracking.
                // Canonical paths are only used to deduplicate overlapping roots and aliases.
                const auto path = std::filesystem::absolute(entry.path()).lexically_normal();
                if (!visited.insert(std::filesystem::weakly_canonical(path)).second) continue;
                auto extension = path.extension().string(); std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (extension == ".vfxscript") { ScriptAsset asset; if (!LoadScript(path,asset,error) || !candidate.Add(asset,path,error)) throw std::runtime_error(path.string()+": "+error); }
                if (extension == ".vfxemitter") { EmitterSource asset; if (!LoadEmitterSource(path,asset,error) || !candidate.Add(asset,path,error)) throw std::runtime_error(path.string()+": "+error); }
            }
        }
        *this = std::move(candidate); error.clear(); return true;
    }
    catch (const std::exception& exception) { error = exception.what(); return false; }
}
bool SourceLibrary::Resolve(const System& source,System& result,std::vector<SourceDependency>& dependencies,std::vector<Issue>& issues) const
{
    issues.clear(); std::map<std::string,SourceDependency> captured; std::set<std::string> visiting;
    std::function<bool(const Emitter&,Emitter&,uint32_t)> resolve = [&](const Emitter& input,Emitter& output,uint32_t depth)
    {
        if (depth > 32) { issues.push_back({"Emitter inheritance depth exceeds 32",input.settings.id}); return false; }
        if (input.parent.Empty()) { output = input; return true; }
        const auto* asset = EmitterAsset(input.parent.asset);
        const auto* version = asset ? SelectVersion(*asset,input.parent.version) : nullptr;
        const auto key = input.parent.asset+":"+(version ? version->id : input.parent.version);
        if (!version || !visiting.insert(key).second) { issues.push_back({version ? "Emitter inheritance cycle" : "Emitter asset or pinned version is missing",input.settings.id}); return false; }
        captured[asset->id] = *Dependency(asset->id); Emitter parent;
        if (!resolve(version->emitter,parent,depth+1)) return false;
        visiting.erase(key);
        output = std::move(parent);
        std::string error;
        if (!ApplyEmitterSettingsOverrides(output.settings, input, error))
        {
            issues.push_back({error, input.settings.id});
            return false;
        }
        output.enabled = input.enabled;
        output.position = input.position;
        for (const auto& stack : input.stacks)
        {
            Stack* target = nullptr;
            if (stack.stage == AuthoringStage::Simulation || stack.stage == AuthoringStage::Event)
            { for (auto& candidate : output.stacks) if (candidate.id == stack.id) target = &candidate; }
            else target = FindStack(output,stack.stage);
            if (target) target->modules.insert(target->modules.end(),stack.modules.begin(),stack.modules.end()); else output.stacks.push_back(stack);
        }
        for (const auto& item : input.overrides)
        {
            Module* module = nullptr; for (auto& stack : output.stacks) for (auto& candidate : stack.modules) if (candidate.id == item.module) module = &candidate;
            if (!module) { issues.push_back({"Inherited override addresses a removed module",input.settings.id,{},item.module}); return false; }
            if (item.enabled) module->enabled = *item.enabled;
            for (const auto& [name,value] : item.inputs)
            {
                if (!module->inputs.contains(name)) { issues.push_back({"Inherited override addresses a removed input",input.settings.id,{},item.module,name}); return false; }
                module->inputs[name] = value;
            }
        }
        for (const auto& item : input.stackOverrides)
        {
            const auto stack = std::find_if(output.stacks.begin(),output.stacks.end(),[&](const auto& value) { return value.id == item.stack && value.stage == AuthoringStage::Simulation; });
            if (stack == output.stacks.end()) { issues.push_back({"Inherited override addresses a removed Simulation AuthoringStage",input.settings.id,item.stack}); return false; }
            if (item.enabled) stack->enabled = *item.enabled;
            if (item.iterations) stack->iterations = *item.iterations;
            if (item.name) stack->name = *item.name;
            if (item.bindings) stack->bindings = *item.bindings;
        }
        output.parent = {}; output.overrides.clear(); output.settingsOverrides.clear(); output.stackOverrides.clear(); return true;
    };
    System candidate;
    candidate.CopyAuthoringStateFrom(source);
    for (size_t i = 0; i < source.emitters.size(); ++i)
    {
        if (!resolve(source.emitters[i],candidate.emitters[i],0)) return false;
        if (!source.emitters[i].parent.Empty())
        {
            auto& emitter = candidate.emitters[i]; const auto scope = source.emitters[i].settings.id;
            emitter.settings.spawn.id = ScopedId(scope,emitter.settings.spawn.id); emitter.settings.update.id = ScopedId(scope,emitter.settings.update.id);
            for (auto& stack : emitter.stacks)
            {
                stack.inheritedId = stack.id;
                stack.id = ScopedId(scope,stack.id);
                for (auto& module : stack.modules)
                {
                    module.inheritedId = module.id;
                    module.id = ScopedId(scope,module.id);
                    for (auto& [name,input] : module.inputs) if (input.mode == InputMode::DynamicInput) input.expression.id = ScopedId(scope,input.expression.id);
                }
            }
        }
    }
    if (!Validate(candidate,issues)) return false;
    result.SwapAuthoringState(candidate); dependencies.clear(); for (auto& [id,value] : captured) dependencies.push_back(std::move(value)); return true;
}
}
