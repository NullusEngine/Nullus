#pragma once
#include "VfxAuthoring.h"
#include "Reflection/RuntimeMetaProperties.h"
#include <functional>
#include <set>

#if !defined(__REFLECTION_PARSER__)
#include "Authoring/VfxLibrary.generated.h"
#endif

namespace NLS::VFX
{
STRUCT(ScriptInput)
{
    GENERATED_BODY()
    PROPERTY() std::string id;
    PROPERTY() std::string name;
    ValueType type = ValueType::Float;
    Value defaultValue{};
    PROPERTY(FormerlySerializedAs("static")) bool isStatic = false;
    InputMetadata metadata;
};
// A call's result is represented by a Parameter node. The call metadata owns
// its named arguments; the node is eliminated before runtime IR compilation.
STRUCT(ScriptCall)
{
    GENERATED_BODY()
    NodeId node = 0;
    VersionReference script;
    PROPERTY() std::string output = "Output";
    std::map<std::string,NodeId> arguments;
};
STRUCT(ScriptSwitch)
{
    GENERATED_BODY()
    NodeId node = 0, whenTrue = 0, whenFalse = 0;
    PROPERTY() std::string input;
};
struct StageGraph
{
    AuthoringStage stage = AuthoringStage::ParticleUpdate;
    Graph graph;
};
STRUCT(ScriptVersion)
{
    GENERATED_BODY()
    PROPERTY() std::string id;
    PROPERTY() uint32_t major = 1;
    PROPERTY() uint32_t minor = 0;
    PROPERTY() std::string description;
    // Stack-level policy flags authored on the asset (force ordering, collision,
    // burst handling, partitioning). Compilers read these instead of module ids.
    PROPERTY() uint32_t capabilities = ModuleCapability_None;
    std::vector<AuthoringStage> stages{AuthoringStage::ParticleSpawn,AuthoringStage::ParticleUpdate};
    std::vector<ScriptInput> inputs;
    // Engine module renderer/input attribute contract, copied from the
    // generator definition so runtime compilation does not need to look up the
    // code-defined module table.
    std::vector<Attribute> attributes;
    Graph graph;
    // Modules whose lowering depends on the execution stage provide one graph
    // per stage; a missing entry falls back to graph.
    std::vector<StageGraph> stageGraphs;
    std::vector<ScriptCall> calls;
    std::vector<ScriptSwitch> switches;
    PROPERTY() std::vector<std::string> provides;
    PROPERTY() std::vector<std::string> requiresBefore;
};
STRUCT(ScriptAsset) : Core::BuiltinAsset<Core::AssetType::VfxScript, kSchemaVersion>
{
    GENERATED_BODY()
    NLS_VFX_API void Transfer(Core::ObjectArchive& archive) override;
    NLS_VFX_API void CopyAuthoringStateFrom(const ScriptAsset& source);
    NLS_VFX_API void SwapAuthoringState(ScriptAsset& other) noexcept;

    PROPERTY() uint32_t version = kSchemaVersion;
    AssetKind kind = AssetKind::Module;
    PROPERTY() std::string id;
    PROPERTY() std::string category;
    PROPERTY() std::string description;
    PROPERTY() std::string exposedVersion;
    PROPERTY() bool visible = true;
    PROPERTY() bool suggested = false;
    PROPERTY() bool deprecated = false;
    std::vector<ScriptVersion> versions;
};
STRUCT(EmitterVersion)
{
    GENERATED_BODY()
    PROPERTY() std::string id;
    PROPERTY() uint32_t major = 1;
    PROPERTY() uint32_t minor = 0;
    PROPERTY() std::string description;
    Emitter emitter;
};
STRUCT(EmitterSource) : Core::BuiltinAsset<Core::AssetType::VfxEmitter, kSchemaVersion>
{
    GENERATED_BODY()
    NLS_VFX_API void Transfer(Core::ObjectArchive& archive) override;
    NLS_VFX_API void CopyAuthoringStateFrom(const EmitterSource& source);
    NLS_VFX_API void SwapAuthoringState(EmitterSource& other) noexcept;

    PROPERTY() uint32_t version = kSchemaVersion;
    PROPERTY() std::string id;
    PROPERTY() std::string exposedVersion;
    std::vector<EmitterVersion> versions;
};
struct SourceDependency
{
    std::string asset, semanticSource;
    std::filesystem::path path;
};

NLS_VFX_API std::unique_ptr<ScriptAsset> CreateScript(AssetKind kind, std::string name);
// Copies a script asset with fresh asset/version/input/graph identities. The
// captured graph and capability flags remain the complete module contract.
NLS_VFX_API std::unique_ptr<ScriptAsset> DuplicateScript(const ScriptAsset& source);
// True when path is inside root (both normalized); used to mark engine content
// as read-only.
NLS_VFX_API bool IsPathWithin(const std::filesystem::path& path, const std::filesystem::path& root);
// Engine-provided Module asset generated from a module definition. Ids are
// deterministic so regenerating engine content is stable across builds; the
// optional graph is the captured lowering and the version owns the full input,
// attribute and capability contract.
NLS_VFX_API std::unique_ptr<ScriptAsset> CreateEngineModuleAsset(const ModuleDefinition& definition, const Graph& graph = {});
NLS_VFX_API std::string EngineModuleAssetId(std::string_view moduleId);
NLS_VFX_API std::string EngineModuleVersionId(std::string_view moduleId);
NLS_VFX_API std::unique_ptr<EmitterSource> CreateEmitterSource(std::string name);
NLS_VFX_API const ScriptVersion* SelectVersion(const ScriptAsset& asset, const std::string& version);
NLS_VFX_API const EmitterVersion* SelectVersion(const EmitterSource& asset, const std::string& version);
NLS_VFX_API bool ValidateScript(const ScriptAsset& asset, std::string& error);
NLS_VFX_API bool ValidateEmitterSource(const EmitterSource& asset, std::string& error);
// Reads the source document discriminator in the VFX authoring serializer
// boundary. Callers should not inspect the format-specific JSON envelope.
NLS_VFX_API bool TryGetSourceAssetKind(std::string_view text, AssetKind& kind, std::string& error);
NLS_VFX_API std::string SerializeScript(const ScriptAsset& asset, bool editorData = true);
NLS_VFX_API bool DeserializeScript(std::string_view text, ScriptAsset& asset, std::string& error);
NLS_VFX_API std::string SerializeEmitterSource(const EmitterSource& asset, bool editorData = true);
NLS_VFX_API bool DeserializeEmitterSource(std::string_view text, EmitterSource& asset, std::string& error);
NLS_VFX_API bool SaveScript(const std::filesystem::path& path, const ScriptAsset& asset, std::string& error);
NLS_VFX_API bool SaveEmitterSource(const std::filesystem::path& path, const EmitterSource& asset, std::string& error);
NLS_VFX_API bool LoadScript(const std::filesystem::path& path, ScriptAsset& asset, std::string& error);
NLS_VFX_API bool LoadEmitterSource(const std::filesystem::path& path, EmitterSource& asset, std::string& error);
NLS_VFX_API Module InstantiateModule(const ScriptAsset& asset, const std::string& version = {});
NLS_VFX_API Emitter InstantiateEmitter(const EmitterSource& asset, const std::string& version = {});

// Immutable copies are captured by compile jobs. Refresh builds a candidate
// library and publishes only on success; ambiguous GUIDs never choose a file.
class NLS_VFX_API SourceLibrary final
{
public:
    bool Add(const ScriptAsset& asset, std::filesystem::path path, std::string& error);
    bool Add(const EmitterSource& asset, std::filesystem::path path, std::string& error);
    bool Refresh(std::span<const std::filesystem::path> roots, std::string& error);
    const ScriptAsset* Script(std::string_view id) const;
    const EmitterSource* EmitterAsset(std::string_view id) const;
    const std::map<std::string,std::shared_ptr<const ScriptAsset>>& Scripts() const { return m_scripts; }
    const std::map<std::string,std::shared_ptr<const EmitterSource>>& Emitters() const { return m_emitters; }
    bool Resolve(const System& source, System& result, std::vector<SourceDependency>& dependencies, std::vector<Issue>& issues) const;
    std::optional<SourceDependency> Dependency(std::string_view asset) const;
    std::string SemanticSource() const;
private:
    std::map<std::string,std::shared_ptr<const ScriptAsset>> m_scripts;
    std::map<std::string,std::shared_ptr<const EmitterSource>> m_emitters;
    std::map<std::string,std::filesystem::path> m_paths;
};
}
