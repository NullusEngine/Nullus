#include "CookTypes.h"
#include "CookInputPath.h"
#include "Assets/ImporterRegistry.h"
#include "Core/Filesystem/FileSystem.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include "PluginImporterAdapter.h"
#include "ECSCooker.h"
#include <Engine/ECS/ECSAssets.h>
#include <Engine/Audio/AudioDevice.h>
#include <VFX/Authoring/VfxLibrary.h>
#include <VFX/Authoring/VfxAuthoring.h>
#include <VFXCompiler/VfxCompiler.h>
#include <VFXCompiler/VfxStackCompiler.h>
#include <VFXCompiler/VfxShaderCompiler.h>
#include <Rendering/ShaderCompiler/ShaderCompiler.h>
#include <Engine/Assets/PhysicsAssetCompiler.h>
#include <AnimationCompiler/AnimationSourceCompiler.h>
#include <Core/Inputs/InputSerialization.h>
#include <UI/Text/UIFontAtlas.h>
#include <MaterialCompiler/MaterialGraph.h>

#include "ModelCooker.h"
#include "ShaderCooker.h"
#include "TextureEncoder/DirectXTexCookEncoder.h"

#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/AudioWaveform.h"
#include "Assets/LocalIdentifier.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetReference.h"
#include "Assets/AssetTypeRegistry.h"
#include "Assets/SerializedFile.h"
#include "Assets/StructuredArtifactCodec.h"
#include "Debug/Logger.h"
#include "Engine/Assets/PrefabAsset.h"
#include "Engine/Serialize/ObjectGraphReader.h"
#include "Engine/Serialize/ObjectGraphArtifact.h"
#include "Platform/Process/Process.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Assets/TextureFileIcon.h"
#include "Assets/AssetPipelineVersions.h"
#include "Rendering/Assets/MaterialAsset.h"
#include "Assets/SpriteArtifact.h"
#include "Assets/SpriteSheet.h"
#include "Rendering/Assets/DistanceFieldBuilder.h"
#include "Rendering/Assets/DistanceFieldBuildService.h"
#include "Rendering/Assets/DistanceFieldArtifact.h"
#include "Rendering/Assets/TextureBuildSettings.h"
#include "Rendering/Assets/TextureEncoder.h"
#include "Rendering/Assets/TextureFormatResolver.h"
#include "Rendering/Assets/TextureMipGenerator.h"
#include "Serialize/ObjectRef.h"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Reflection/TypeCreator.h"
#include "Reflection/TypeConfig.h"
#include "Reflection/Variant.h"
#include "Json/json.hpp"
#include "Core/AssemblyCore.h"
#include "Engine/AssemblyEngine.h"
#include "Rendering/AssemblyRender.h"
#include "UI/AssemblyUI.h"
#include "UI/Text/UILocalizationTable.h"
#include "UI/Documents/UIDocument.h"
#include "UI/Documents/VisualTreeAssetCodec.h"
#include "UI/Styling/UIStyleSheet.h"
#include "UI/Styling/NSSParser.h"
#include "UI/Styling/NSSWriter.h"
#include "Animation/AssemblyAnimation.h"
#include "VFX/AssemblyVFX.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <set>
#include <sstream>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace NLS::Cook
{
namespace
{
using NLS::Core::ImportedAssetDB;
using NLS::Core::ArtifactDatabaseRecord;
using NLS::Core::ArtifactManifest;
using NLS::Core::ArtifactPayload;
using NLS::Core::ArtifactRecordStatus;
using NLS::Core::ArtifactType;
using NLS::Core::ArtifactWriteRequest;
using NLS::Core::ArtifactWriter;
using NLS::Core::AssetDependencyKind;
using NLS::Core::AssetDependencyRecord;
using NLS::Core::AssetId;
using NLS::Core::AssetMeta;
using NLS::Core::AssetType;
using NLS::Core::AssetCompileRequest;
using NLS::Core::AssetTypeInfo;
using NLS::Core::CanonicalAssetResult;
using NLS::Core::ImporterRegistry;
using NLS::Core::RegisteredImporter;
using NLS::Core::kDefaultCookPriority;

void EnsureBuiltinAssetModulesInitialized()
{
    static std::once_flag initialized;
    std::call_once(initialized, []
    {
        NLS::AssemblyCore::Initialize();
        NLS::AssemblyRender::Initialize();
        NLS::Engine::AssemblyEngine::Initialize();
        NLS::UI::AssemblyUI::Initialize();
        NLS::Animation::AssemblyAnimation::Initialize();
        NLS::VFX::AssemblyVFX::Initialize();
    });
}

std::string ToLower(std::string value)
{
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return value;
}

bool IsCancelled(const CookOptions& options)
{
    return options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed);
}

std::vector<uint8_t> ReadAllBytes(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input)
        return {};
    const auto end = input.tellg();
    if (end < 0)
        return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(end));
    input.seekg(0, std::ios::beg);
    if (!bytes.empty())
        input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}

bool CaptureBoundedSource(const std::filesystem::path& path, std::vector<uint8_t>& bytes, std::string& error)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto count = file ? file.tellg() : std::streampos(-1);
    if (count <= 0 || count > std::streampos(64u * 1024u * 1024u))
    {
        error = "Asset source is unavailable, empty or exceeds 64 MiB.";
        return false;
    }
    std::vector<uint8_t> snapshot(static_cast<size_t>(count));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(snapshot.data()), static_cast<std::streamsize>(snapshot.size())))
    {
        error = "Asset source changed or could not be read completely.";
        return false;
    }
    bytes = std::move(snapshot);
    error.clear();
    return true;
}

std::string ReadAllText(const std::filesystem::path& path);
std::string HashFile(const std::filesystem::path& path);

void CollectVfxRendererReferences(const VFX::EmitterAsset& emitter, std::vector<Core::AssetReference>& references)
{
    VFX::VisitRendererReferences(emitter, [&](const VFX::AssetReference& reference, bool active)
                                 {
        if (active && !reference.Empty())
            references.push_back({reference.guid, {}, {}, reference.localId}); });
}

bool CookVfxSystem(
    const CookOptions& options,
    const AssetMeta& meta,
    const std::filesystem::path& source,
    std::vector<uint8_t>& payload,
    std::vector<Core::AssetReference>& references,
    std::vector<AssetDependencyRecord>& dependencies,
    std::string& error)
{
    const auto sourceText = ReadAllText(source);
    const bool sourceFormat = NLS::VFX::IsSystemSource(sourceText);
    NLS::VFX::SystemAsset asset;
    NLS::VFX::CompiledSystem compiled;
    std::vector<NLS::VFX::SourceDependency> sourceDependencies;
    if (sourceFormat)
    {
        NLS::VFX::System authored;
        if (!NLS::VFX::Load(source, authored, error))
            return false;
        NLS::VFX::SourceLibrary library;
        std::vector<std::filesystem::path> roots {options.assetsRoot};
        if (!library.Refresh(roots, error))
            return false;
        std::vector<NLS::VFX::Issue> issues;
        if (!NLS::VFX::Compile(authored, library, compiled, sourceDependencies, issues))
        {
            error = issues.empty() ? "VFX system compilation failed" : issues.front().message;
            return false;
        }
        asset = compiled.asset;
    }
    else if (!NLS::VFX::LoadSystem(source, asset, error))
    {
        return false;
    }

    if (!sourceFormat)
    {
        std::vector<NLS::VFX::Diagnostic> diagnostics;
        if (!NLS::VFX::CompileSystem(asset, compiled, diagnostics))
        {
            error = diagnostics.empty() ? "VFX system compilation failed" : diagnostics.front().message;
            return false;
        }
    }

    const std::array targets {
        NLS::Render::NativeBackendType::DX12,
        NLS::Render::NativeBackendType::Vulkan,
        NLS::Render::NativeBackendType::Metal};
    std::vector<NLS::VFX::Diagnostic> diagnostics;
    const auto artifactRoot = options.artifactRoot.empty()
        ? options.projectRoot / "Library" / "Artifacts"
        : options.artifactRoot;
    if (!NLS::VFX::CompilePlatformPrograms(
            compiled,
            targets,
            artifactRoot.parent_path() / "VfxShaderCache",
            diagnostics))
    {
        error = diagnostics.empty() ? "VFX platform shader compilation failed" : diagnostics.front().message;
        return false;
    }

    for (const auto& dependency : sourceDependencies)
    {
        if (dependency.path.empty())
            continue;
        const auto hash = HashFile(dependency.path);
        if (hash.empty())
        {
            error = "Cannot read VFX build input: " + dependency.path.generic_string();
            return false;
        }
        dependencies.push_back({AssetDependencyKind::SourceFileHash,
                                NormalizeCookInputPath(options.projectRoot, dependency.path).generic_string(),
                                hash});
        if (const auto dependencyMeta = AssetMeta::Load(NLS::Core::GetAssetMetaPath(dependency.path)))
            dependencies.push_back({AssetDependencyKind::SourceAssetGuid, dependencyMeta->id.ToString(), {}});
    }

    for (const auto& emitter : compiled.asset.emitters)
        CollectVfxRendererReferences(emitter, references);
    const auto text = NLS::VFX::SerializeCompiledSystem(compiled, false);
    payload.assign(text.begin(), text.end());
    return true;
}

std::string ReadAllText(const std::filesystem::path& path)
{
    const auto bytes = ReadAllBytes(path);
    return std::string(bytes.begin(), bytes.end());
}

std::string HashBytes(const std::vector<uint8_t>& bytes)
{
    return NLS::Core::ToHexString(
        NLS::Core::ComputeSha256(bytes.data(), bytes.size()));
}

std::string HashFile(const std::filesystem::path& path)
{
    return Core::BuildArtifactStorageFileNameFromFile(path);
}

std::string HashMeta(const std::filesystem::path& path, const AssetMeta& meta, const bool metaIsFile)
{
    if (metaIsFile)
        return HashFile(path);

    std::error_code error;
    if (const auto sourceExists = NLS::Core::FilesystemQuery::Exists(path);
        sourceExists.value ||
            (!sourceExists.Ok() && sourceExists.error != NLS::Core::kFileSystemErrorNotFound))
        return {};

    std::ostringstream input;
    const auto append = [&](const std::string& value) { input << value.size() << ':' << value; };
    append(meta.id.ToString());
    append(meta.importerId);
    append(std::to_string(meta.importerVersion));
    append(std::to_string(static_cast<int>(meta.assetType)));
    append(meta.assetTypeId.value);
    for (const auto& [key, value] : meta.settings)
    {
        append(key);
        append(value);
    }
    return "virtual:" + Core::BuildArtifactStorageFileName(input.str());
}

bool ParseBoolSetting(
    const std::map<std::string, std::string>& settings,
    const char* key,
    const bool fallback)
{
    const auto found = settings.find(key);
    if (found == settings.end())
        return fallback;
    const auto value = ToLower(found->second);
    return value == "true" || value == "1" || value == "yes";
}

constexpr std::string_view kStructuredDefinitionDependency = "nullus-structured-definition";
constexpr std::string_view kReflectionJsonDependency = "nullus-reflection-json";
constexpr std::string_view kShaderToolchainDependency = "shader-compiler-toolchain";
constexpr std::string_view kShaderTargetDependency = "nullus-cook-shader-target";

const RegisteredImporter* FindSharedImporter(
    const Core::AssetTypeDescriptor* descriptor, const std::filesystem::path& source = {})
{
    if (!descriptor || !descriptor->Has(Core::AssetTypeCapability::SharedCompiler))
        return nullptr;
    return ImporterRegistry::Instance().SelectImporter(*descriptor, source);
}

const Core::AssetTypeDescriptor* ResolveSourceType(
    const std::filesystem::path& source,
    const AssetMeta* meta)
{
    if (meta && !meta->assetTypeId.Empty() && meta->assetTypeId.View() != "unknown")
        return Core::FindAssetTypeDescriptor(meta->assetTypeId.View());
    if (meta && meta->assetType != AssetType::Unknown)
        return Core::FindAssetTypeDescriptor(meta->assetType);
    return Core::FindAssetTypeDescriptor(Core::InferAssetTypeId(source).View());
}

std::string StemOf(const std::filesystem::path& path)
{
    return path.stem().generic_string();
}

AssetTypeInfo MakeTypeInfo(
    const Core::AssetTypeDescriptor& descriptor,
    const RegisteredImporter& binding,
    const std::filesystem::path& source)
{
    AssetTypeInfo info;
    info.importerId = !binding.importerId.empty() ? binding.importerId : descriptor.importerId;
    const auto primaryType = binding.primaryArtifactType;
    const auto& routes = descriptor.artifactRoutes;
    auto route = routes.end();
    if (primaryType == ArtifactType::Unknown)
    {
        if (descriptor.definition && descriptor.definition->genericSerializer)
        {
            route = std::find_if(routes.begin(), routes.end(), [](const auto& candidate)
            {
                return candidate.artifactType == ArtifactType::Structured;
            });
        }
        if (route == routes.end() && routes.size() == 1u)
            route = routes.begin();
    }
    else
    {
        route = std::find_if(routes.begin(), routes.end(), [primaryType](const auto& candidate)
        {
            return candidate.artifactType == primaryType;
        });
    }
    if (route == routes.end() || route->artifactType == ArtifactType::Unknown)
        return info;

    info.artifactType = route->artifactType;
    info.codecId = route->codecId;
    const std::string artifactName = Core::ArtifactSchemaName(route->artifactType);
    info.loaderId = route->loaderId.empty() ? artifactName : route->loaderId;
    const auto suffix = binding.primarySuffix;
    info.subAssetKey = artifactName + ":" + (suffix.empty() ? StemOf(source) : std::string(suffix));
    return info;
}

std::optional<Guid> ResolveReferencePath(const CookOptions& options, const std::string& logicalPath)
{
    auto normalized = logicalPath;
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    const auto path = std::filesystem::path(normalized).lexically_normal();
    if (path.empty() || path.has_root_path() || *path.begin() == "..")
        return std::nullopt;
    const auto logical = path.generic_string();
    if (IsEngineVirtualAssetPath(logical))
        return ResolveEngineAssetGuid(options, logical);

    for (const auto& root : {options.projectRoot, options.assetsRoot})
    {
        const auto source = root / path;
        const auto meta = AssetMeta::Load(Core::GetAssetMetaPath(source));
        std::error_code error;
        if (meta && meta->id.IsValid() && NLS::Core::FilesystemQuery::IsRegularFile(source).value)
            return meta->id.GetGuid();
    }
    return std::nullopt;
}

bool AppendAssetDependencies(const CookOptions& options, const ImportedAssetDB& database, AssetId owner,
                             const std::vector<Core::AssetReference>& references,
                             std::vector<AssetDependencyRecord>& dependencies, std::string& error)
{
    for (const auto& reference : references)
    {
        if (reference.Empty() || (reference.guid.empty() && reference.path.starts_with(':')))
            continue;

        const auto artifactPath = Core::TryMakePortableContentArtifactPath(reference.path);
        if (reference.guid.empty() && !artifactPath.empty())
        {
            const auto& records = database.GetRecords();
            const auto record = std::find_if(records.begin(), records.end(), [&](const auto& candidate)
            {
                return candidate.status == ArtifactRecordStatus::UpToDate &&
                    Engine::IsRuntimeAssetPlatformCompatible(candidate.artifactType, candidate.targetPlatform,
                        options.target.artifactPlatform) &&
                    Core::TryMakePortableContentArtifactPath(candidate.artifactPath) == artifactPath;
            });
            if (record == records.end())
            {
                error = "Unresolved artifact reference: " + reference.path;
                return false;
            }
            Core::AddAssetReferenceDependency(dependencies, record->sourceAssetId, record->subAssetKey);
            continue;
        }

        const auto guid = reference.guid.empty()
            ? ResolveReferencePath(options, reference.path)
            : Guid::TryParse(reference.guid);
        if (!guid || !guid->IsValid())
        {
            error = "Unresolved asset reference: " + reference.Key();
            return false;
        }

        const AssetId assetId(*guid);
        if (assetId != owner || !reference.subAssetKey.empty() || reference.localId != 0)
            Core::AddAssetReferenceDependency(dependencies, assetId, reference.subAssetKey, {}, reference.localId);

        if (reference.guid.empty())
        {
            const auto mapping = std::filesystem::path(reference.path).lexically_normal().generic_string();
            const auto id = guid->ToString();
            if (std::none_of(dependencies.begin(), dependencies.end(), [&](const auto& dependency)
                { return dependency.kind == AssetDependencyKind::PathToGuidMapping && dependency.value == mapping; }))
                dependencies.push_back({AssetDependencyKind::PathToGuidMapping, mapping, id});
        }
    }
    return true;
}

struct DistanceFieldInputs
{
    std::string version;
    bool enabled = false;
};

DistanceFieldInputs ReadDistanceFieldInputs(const AssetMeta& meta, const std::filesystem::path& projectRoot)
{
    const auto settings = Render::ReadDistanceFieldBuildSettings(meta.settings, projectRoot);
    const bool enabled = settings.Enabled();
    return {Render::ComputeDistanceFieldBuildIdentity("cook-settings", settings) + ":" + std::to_string(enabled), enabled};
}

std::string TextureEncodingPlatform(const CookTarget& target)
{
    if (target.artifactPlatform == "win64" && target.platform == "windows" && target.architecture == "x64" && target.graphicsBackend == "dx12")
        return "win64-dx12";
    return target.artifactPlatform;
}

std::string ValidationHash(const std::filesystem::path& path, const std::unordered_map<std::filesystem::path, std::string>* scannedHashes)
{
    if (scannedHashes)
    {
        const auto found = scannedHashes->find(path.lexically_normal());
        if (found != scannedHashes->end() && !found->second.empty())
            return found->second;
    }
    return HashFile(path);
}

bool SourceDependencyMatches(const CookOptions& options, const AssetDependencyRecord& dependency, const std::unordered_map<std::filesystem::path, std::string>* scannedHashes = nullptr)
{
    auto path = options.projectRoot / dependency.value;
    if (IsEngineVirtualAssetPath(dependency.value) && !NLS::Core::FilesystemQuery::IsRegularFile(path).value)
        path = options.engineAssetsRoot / std::filesystem::path(dependency.value).lexically_relative("Assets/Engine");
    std::error_code error;
    if (!NLS::Core::FilesystemQuery::IsRegularFile(path).value)
        return false;
    std::string hash;
    if (dependency.hashOrVersion.starts_with("fnv1a64:"))
    {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        const auto size = input ? input.tellg() : std::streampos(-1);
        if (size < 0)
            return false;
        const auto length = static_cast<std::streamoff>(size);
        if (static_cast<uintmax_t>(length) > static_cast<uintmax_t>((std::numeric_limits<size_t>::max)()) ||
            static_cast<uintmax_t>(length) > static_cast<uintmax_t>((std::numeric_limits<std::streamsize>::max)()))
            return false;
        std::vector<uint8_t> bytes(static_cast<size_t>(length));
        input.seekg(0);
        if (!bytes.empty() && !input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
            return false;
        hash = Core::ComputeSerializedFilePayloadHash(bytes);
    }
    else
        hash = ValidationHash(path, scannedHashes);
    return !hash.empty() && hash == dependency.hashOrVersion;
}

std::vector<const AssetDependencyRecord*> CollectManifestDependencies(const ArtifactManifest& manifest)
{
    std::vector<const AssetDependencyRecord*> dependencies;
    std::set<std::tuple<AssetDependencyKind, std::string_view, std::string_view>> seen;
    const auto append = [&](const auto& records)
    {
        for (const auto& dependency : records)
            if (seen.emplace(dependency.kind, dependency.value, dependency.hashOrVersion).second)
                dependencies.push_back(&dependency);
    };
    append(manifest.dependencies);
    for (const auto& artifact : manifest.subAssets)
        if (artifact.dependencies)
            append(*artifact.dependencies);
    return dependencies;
}

std::filesystem::path ResolveCookedArtifactPath(const CookOptions& options, const std::string& artifactPath)
{
    const std::filesystem::path path(artifactPath);
    if (path.is_absolute())
        return path;
    if (path.generic_string().starts_with("Library/Artifacts/"))
        return options.artifactRoot / path.lexically_relative("Library/Artifacts");
    return options.projectRoot / path;
}

bool ArtifactBuildDependencyMatches(const CookOptions& options, const ImportedAssetDB* database,
                                    const AssetDependencyRecord& dependency, bool requireArtifactFile = true)
{
    const auto reference = Core::AssetReference::Parse(dependency.value);
    const auto guid = Guid::TryParse(reference.guid);
    if (!guid || !database)
        return false;
    const auto records = database->FindBySource(AssetId(*guid));
    return std::any_of(records.begin(), records.end(), [&](const ArtifactDatabaseRecord* record)
    {
        if (record->subAssetKey != reference.subAssetKey || record->status != ArtifactRecordStatus::UpToDate ||
            record->contentHash != dependency.hashOrVersion ||
            !Engine::IsRuntimeAssetPlatformCompatible(record->artifactType, record->targetPlatform,
                options.target.artifactPlatform))
            return false;
        if (!requireArtifactFile)
            return true;
        const auto path = ResolveCookedArtifactPath(options, record->artifactPath);
        return NLS::Core::FilesystemQuery::IsRegularFile(path).value;
    });
}

bool HasCurrentCookRevisions(const ArtifactManifest& manifest, const RegisteredImporter& importer)
{
    const auto encoding = std::to_string(Core::AssetDefinitionSerializer::EncodingRevision);
    bool cook = false;
    bool reflection = false;
    for (const auto& dependency : manifest.dependencies)
    {
        if (dependency.kind != AssetDependencyKind::PostprocessorVersion)
            continue;
        if (dependency.value == "nullus-cook")
        {
            if (dependency.hashOrVersion != importer.revision)
                return false;
            cook = true;
        }
        if (dependency.value == kReflectionJsonDependency)
        {
            if (dependency.hashOrVersion != encoding)
                return false;
            reflection = true;
        }
    }
    return cook && reflection;
}

enum class CookMatch
{
    Stale,
    DistanceFieldsOnly,
    Current
};

bool HasCompleteDistanceFields(const ArtifactManifest& manifest, const CookOptions& options)
{
    namespace df = NLS::Render;
    const auto* input = manifest.FindSubAsset(df::DistanceFieldSourceKey);
    if (!input)
        return false;
    const auto description = df::DeserializeDistanceFieldSource(ReadAllBytes(ResolveCookedArtifactPath(options, input->artifactPath)));
    if (!description)
        return false;

    const auto complete = [&](const std::string& key)
    {
        for (uint32_t mip = 0; mip < 3; ++mip)
        {
            const auto* entry = manifest.FindSubAsset(df::DistanceFieldSubAssetKey(key, mip == 2 ? df::MipCount : mip));
            if (!entry)
                return false;
            const auto path = ResolveCookedArtifactPath(options, entry->artifactPath);
            std::error_code error;
            const auto size = std::filesystem::file_size(path, error);
            if (error || size <= Core::SerializedFileHeaderSize())
                return false;
        }
        return true;
    };
    for (const auto& mesh : description->meshes)
        if (mesh.participates && !complete(mesh.key))
            return false;
    for (const auto& group : description->groups)
        if (!complete(group.key))
            return false;
    return true;
}

CookMatch CheckCookInputs(
    const ArtifactManifest& manifest,
    const CookOptions& options,
    const std::string& sourceRelative,
    const std::string& sourceHash,
    const std::string& metaRelative,
    const std::string& metaHash,
    const uint32_t importerVersion,
    const Core::AssetTypeDescriptor& descriptor,
    const RegisteredImporter& binding,
    const AssetMeta& sourceMeta,
    const DistanceFieldInputs& distanceFields,
    const std::string_view structuredDefinitionHash = {},
    const ImportedAssetDB* database = nullptr,
    bool requireArtifactFiles = true,
    const std::unordered_map<std::filesystem::path, std::string>* scannedHashes = nullptr)
{
    const auto& targetPlatform = options.target.artifactPlatform;
    const auto sourceType = descriptor.type;
    const auto& expectedImporter = binding.importerId.empty() ? descriptor.importerId : binding.importerId;
    if (sourceHash.empty() || metaHash.empty() || manifest.sourceAssetId != sourceMeta.id || manifest.importerId != expectedImporter || manifest.importerVersion != importerVersion || (binding.hasDependencyOnTargetPlatform && manifest.targetPlatform != targetPlatform) || !HasCurrentSpriteCompilerDependency(manifest, sourceMeta))
        return CookMatch::Stale;

    const auto dependencies = CollectManifestDependencies(manifest);
    ImportedAssetDB loadedDatabase;
    if (!database)
    {
        const auto usesArtifact = [](const auto* input)
        { return input->kind == AssetDependencyKind::ArtifactBuildInput; };
        if (binding.getHashOfImportedAssetDependencyHints || std::any_of(dependencies.begin(), dependencies.end(), usesArtifact))
        {
            if (!loadedDatabase.Load(options.artifactDatabasePath))
                return CookMatch::Stale;
            database = &loadedDatabase;
        }
    }
    if (binding.getHashOfImportedAssetDependencyHints)
    {
        std::vector<AssetDependencyRecord> expected;
        std::string error;
        if (!binding.MergeDependencyHints(options, *database, options.projectRoot / sourceRelative, sourceMeta, expected, error))
            return CookMatch::Stale;
        for (const auto& hint : expected)
        {
            if (std::none_of(dependencies.begin(), dependencies.end(), [&](const auto* stored)
                             { return hint == *stored; }))
                return CookMatch::Stale;
        }
    }
    const auto shaderToolchain = binding.usesShaderToolchain ? Render::BuildShaderCompilerToolchainDependencyFingerprint() : std::string{};
    bool sourceMatches = false;
    bool metaMatches = false;
    bool targetMatches = !binding.hasDependencyOnTargetPlatform;
    bool textureCapMatches = false;
    bool texturePipelineMatches = sourceType != AssetType::Texture;
    bool texturePlatformMatches = sourceType != AssetType::Texture || targetPlatform != "win64";
    bool shaderToolchainMatches = !binding.usesShaderToolchain;
    bool shaderTargetMatches = !binding.usesShaderTarget;
    // Physics materials are structured data and do not depend on the native
    // collision cooking backend. Shape and collision artifacts do.
    bool physicsMatches = sourceType!=AssetType::CollisionMesh && sourceType!=AssetType::PhysicsShape;
    const bool isModel = sourceType == AssetType::ModelScene;
    bool distanceFieldMatches = distanceFields.version.empty();
    for (const auto* record : dependencies)
    {
        const auto& dependency = *record;
        if(isModel && dependency.kind==AssetDependencyKind::PostprocessorVersion && dependency.value=="nullus-model-import-settings" &&
            dependency.hashOrVersion==NLS::Core::ComputeModelImportSettingsFingerprint(sourceMeta))metaMatches=true;
        if (!isModel && dependency.kind == AssetDependencyKind::PostprocessorVersion &&
            dependency.value == "nullus-virtual-meta" && dependency.hashOrVersion == metaHash)
            metaMatches = true;
        if (dependency.kind==AssetDependencyKind::PostprocessorVersion && dependency.value=="nullus-physics-cooking" &&
            dependency.hashOrVersion==Engine::PhysicsCookingFingerprint()) physicsMatches=true;
        if (dependency.kind == AssetDependencyKind::PostprocessorVersion && dependency.value == "nullus-cook-distance-field" && dependency.hashOrVersion == distanceFields.version)
            distanceFieldMatches = true;
        if (dependency.kind == AssetDependencyKind::SourceFileHash)
        {
            if (dependency.value == sourceRelative)
            {
                if (dependency.hashOrVersion != sourceHash)
                    return CookMatch::Stale;
                sourceMatches = true;
            }
            else if (dependency.value == metaRelative)
            {
                if (!isModel && dependency.hashOrVersion != metaHash)
                    return CookMatch::Stale;
                if (!isModel)
                    metaMatches = true;
            }
            else if (!SourceDependencyMatches(options, dependency, scannedHashes))
                return CookMatch::Stale;
        }
        if (dependency.kind == AssetDependencyKind::PathToGuidMapping)
        {
            const auto expected = Guid::TryParse(dependency.hashOrVersion);
            if (expected && ResolveReferencePath(options, dependency.value) != expected)
                return CookMatch::Stale;
        }
        if (dependency.kind == AssetDependencyKind::ArtifactBuildInput && !ArtifactBuildDependencyMatches(options, database, dependency, requireArtifactFiles))
            return CookMatch::Stale;
        if (dependency.kind == AssetDependencyKind::PostprocessorVersion && dependency.value == "nullus-texture-platform" && dependency.hashOrVersion == TextureEncodingPlatform(options.target))
            texturePlatformMatches = true;
        if (dependency.kind == AssetDependencyKind::BuildTarget &&
            dependency.value == targetPlatform)
        {
            targetMatches = true;
        }
        if (dependency.kind == AssetDependencyKind::PostprocessorVersion &&
            dependency.value == "nullus-cook-texture-max" &&
            dependency.hashOrVersion == std::to_string(options.maxTextureSize))
        {
            textureCapMatches = true;
        }
        if (dependency.kind == AssetDependencyKind::PostprocessorVersion &&
            dependency.value == Core::kExternalTextureBuildPipelineDependencyName &&
            dependency.hashOrVersion == std::to_string(Core::kExternalTextureBuildPipelineVersion))
        {
            texturePipelineMatches = true;
        }
        if (dependency.kind == AssetDependencyKind::PostprocessorVersion &&
            dependency.value == kShaderToolchainDependency && dependency.hashOrVersion == shaderToolchain)
            shaderToolchainMatches = true;
        if (dependency.kind == AssetDependencyKind::PostprocessorVersion &&
            dependency.value == kShaderTargetDependency && dependency.hashOrVersion == options.target.shaderTarget)
            shaderTargetMatches = true;
    }
    if (!sourceMatches || !metaMatches || !targetMatches || !textureCapMatches || !texturePipelineMatches || !texturePlatformMatches || !shaderToolchainMatches || !shaderTargetMatches || !physicsMatches)
    {
        return CookMatch::Stale;
    }

    if (!structuredDefinitionHash.empty() &&
        std::none_of(manifest.dependencies.begin(), manifest.dependencies.end(), [&](const auto& dependency)
        {
            return dependency.kind == AssetDependencyKind::PostprocessorVersion &&
                dependency.value == kStructuredDefinitionDependency &&
                dependency.hashOrVersion == structuredDefinitionHash;
        }))
        return CookMatch::Stale;

    if (!distanceFieldMatches || (distanceFields.enabled && !HasCompleteDistanceFields(manifest, options)))
        return CookMatch::DistanceFieldsOnly;
    return CookMatch::Current;
}

const ArtifactDatabaseRecord* FindCurrentCook(
    AssetCompileRequest& request,
    const RegisteredImporter& binding,
    const ArtifactManifest& manifest,
    const DistanceFieldInputs& distanceFields,
    const std::string_view structuredDefinitionHash)
{
    if (!manifest.HasCompleteArtifactDependencies() || !HasCurrentCookRevisions(manifest, binding))
        return nullptr;
    const auto& options = request.options;
    const auto* primary = request.database.Find(request.meta.id, manifest.primarySubAssetKey, options.target.artifactPlatform);
    if (!primary || primary->status != ArtifactRecordStatus::UpToDate || primary->artifactPath.empty() || !Core::FilesystemQuery::IsRegularFile(ResolveCookedArtifactPath(options, primary->artifactPath)).value)
        return nullptr;

    const auto match = CheckCookInputs(
        manifest, options, request.sourceRelative, request.sourceHash, request.metaRelative, request.metaHash, request.importerVersion, request.descriptor, binding, request.meta, distanceFields, structuredDefinitionHash, &request.database);
    if (match == CookMatch::Current)
        return primary;
    if (match != CookMatch::DistanceFieldsOnly || !manifest.FindSubAsset(Render::DistanceFieldSourceKey))
        return nullptr;

    for (const auto& artifact : manifest.subAssets)
    {
        if (artifact.artifactType == ArtifactType::MeshDistanceField || artifact.subAssetKey == primary->subAssetKey)
            continue;
        if (!Core::FilesystemQuery::IsRegularFile(ResolveCookedArtifactPath(options, artifact.artifactPath)).value)
            return nullptr;
    }
    request.incrementalBase = &manifest;
    return nullptr;
}

void AddCommonDependencies(
    std::vector<AssetDependencyRecord>& dependencies,
    const std::string& sourceRelative,
    const std::string& sourceHash,
    const std::string& metaRelative,
    const std::string& metaHash,
    const bool metaIsFile,
    const AssetTypeInfo& typeInfo,
    const RegisteredImporter& binding,
    const CookTarget& target,
    const uint32_t importerVersion,
    const uint32_t maxTextureSize)
{
    dependencies.push_back({AssetDependencyKind::SourceFileHash, sourceRelative, sourceHash});
    dependencies.push_back({metaIsFile ? AssetDependencyKind::SourceFileHash : AssetDependencyKind::PostprocessorVersion,
        metaIsFile ? metaRelative : "nullus-virtual-meta", metaHash});
    if (typeInfo.artifactType == ArtifactType::Texture && target.artifactPlatform == "win64")
        dependencies.push_back({AssetDependencyKind::PostprocessorVersion, "nullus-texture-platform", TextureEncodingPlatform(target)});
    if (binding.hasDependencyOnTargetPlatform)
        dependencies.push_back({AssetDependencyKind::BuildTarget, target.artifactPlatform, {}});
    dependencies.push_back({
        AssetDependencyKind::ImporterVersion,
        typeInfo.importerId,
        std::to_string(importerVersion)});
    dependencies.push_back({AssetDependencyKind::PostprocessorVersion, "nullus-cook", std::string(binding.revision)});
    dependencies.push_back({AssetDependencyKind::PostprocessorVersion, std::string(kReflectionJsonDependency),
        std::to_string(Core::AssetDefinitionSerializer::EncodingRevision)});
    dependencies.push_back({
        AssetDependencyKind::PostprocessorVersion,
        "nullus-cook-texture-max",
        std::to_string(maxTextureSize)});
    if (binding.usesShaderToolchain)
        dependencies.push_back({AssetDependencyKind::PostprocessorVersion, std::string(kShaderToolchainDependency),
            Render::BuildShaderCompilerToolchainDependencyFingerprint()});
    if (binding.usesShaderTarget)
        dependencies.push_back({AssetDependencyKind::PostprocessorVersion, std::string(kShaderTargetDependency),
            target.shaderTarget});
}

std::string InferTextureIntent(const AssetMeta& meta, const std::filesystem::path& source)
{
    const auto importSettings = NLS::Render::ReadTextureImportSettingsSnapshot(meta.settings);
    if (!importSettings.textureType.empty())
    {
        const auto value = ToLower(importSettings.textureType);
        if (value.find("normal") != std::string::npos)
            return "normal";
        if (value.find("mask") != std::string::npos)
            return "mask";
        if (value.find("ui") != std::string::npos)
            return "ui";
    }
    if (ParseBoolSetting(meta.settings, "TEXTURE_NORMAL_MAP", false))
        return "normal";
    if (ParseBoolSetting(meta.settings, "TEXTURE_MASK", false))
        return "mask";

    const auto stem = ToLower(source.stem().string());
    const auto contains = [&stem](const std::string_view needle)
    {
        return stem.find(needle) != std::string::npos;
    };
    const bool endsWithNormalSuffix =
        stem.size() >= 2u && stem.compare(stem.size() - 2u, 2u, "_n") == 0;
    if (contains("normal") || contains("bump") || endsWithNormalSuffix)
        return "normal";
    if (contains("rough") || contains("metal") || contains("occlusion") ||
        contains("ambientocclusion") || contains("_ao") || contains("mask") ||
        contains("height") || contains("displace") || contains("specular"))
    {
        return "mask";
    }
    return "default";
}

bool CookTexture(
    const CookOptions& options,
    const AssetMeta& meta,
    const std::filesystem::path& source,
    const AssetTypeInfo& typeInfo,
    ArtifactPayload& primary,
    std::vector<AssetDependencyRecord>& dependencies,
    std::string& error, ArtifactWriteRequest& spriteSiblings)
{
    dependencies.push_back({
        AssetDependencyKind::PostprocessorVersion,
        Core::kExternalTextureBuildPipelineDependencyName,
        std::to_string(Core::kExternalTextureBuildPipelineVersion)});
    const auto sourceBytes = ReadAllBytes(source);
    if (sourceBytes.empty())
    {
        error = "texture source is empty or unreadable";
        return false;
    }

    const auto inferredIntent = InferTextureIntent(meta, source);
    NLS::Render::TextureImportSettingsSnapshot importDefaults;
    importDefaults.textureType = inferredIntent;
    importDefaults.srgbTexture = inferredIntent != "normal" && inferredIntent != "mask";
    importDefaults.mipmapEnabled = !IsSpriteTexture(meta);
    auto importSettings = NLS::Render::ReadTextureImportSettingsSnapshot(meta.settings, std::move(importDefaults));
    if ((importSettings.textureType.empty() || ToLower(importSettings.textureType) == "default") &&
        inferredIntent != "default")
    {
        importSettings.textureType = inferredIntent;
    }
    if (options.maxTextureSize != 0u)
        importSettings.maxTextureSize = options.maxTextureSize;
    importSettings.textureType = ToLower(importSettings.textureType);
    importSettings.resizePolicy = ToLower(importSettings.resizePolicy);
    importSettings.compressionIntent = ToLower(importSettings.compressionIntent);
    importSettings.explicitFormat = ToLower(importSettings.explicitFormat);
    for (auto& platform : importSettings.platformOverrides)
    {
        platform.format = ToLower(platform.format);
        platform.compressionQuality = ToLower(platform.compressionQuality);
        platform.resizePolicy = ToLower(platform.resizePolicy);
    }

    const auto mipIntent = [](const std::string& intent)
    {
        static const std::unordered_map<std::string, NLS::Render::TextureMipIntent> intents = {
            { "normal", NLS::Render::TextureMipIntent::Normal },
            { "mask", NLS::Render::TextureMipIntent::Mask },
            { "ui", NLS::Render::TextureMipIntent::UI },
            { "hdr", NLS::Render::TextureMipIntent::HDR },
            { "default", NLS::Render::TextureMipIntent::Color }
        };
        const auto found = intents.find(ToLower(intent));
        return found == intents.end() ? NLS::Render::TextureMipIntent::Color : found->second;
    };

    NLS::Render::TextureMipGeneratorSettings settings;
    settings.intent = mipIntent(importSettings.textureType);
    settings.colorSpace = importSettings.srgbTexture
        ? NLS::Render::TextureArtifactColorSpace::Srgb
        : NLS::Render::TextureArtifactColorSpace::Linear;
    settings.format = NLS::Render::TextureFormat::RGBA8;
    settings.mipmapEnabled = importSettings.mipmapEnabled;

    auto decodeSettings = settings;
    decodeSettings.mipmapEnabled = false;
    auto texture = NLS::Render::DecodeTextureArtifactFromEncodedImage(
        sourceBytes.data(),
        sourceBytes.size(),
        decodeSettings,
        false);
    if (!texture.has_value())
    {
        error = "texture could not be decoded by the cook decoders (png/jpg/tga/bmp/hdr)";
        return false;
    }
    if (texture->format == NLS::Render::TextureFormat::RGBA16F)
    {
        // HDR sources arrive as half float; keep downstream mip generation in
        // the same format instead of assuming RGBA8 (see decode branch above).
        settings.format = NLS::Render::TextureFormat::RGBA16F;
    }
    const std::span<const uint8_t> spritePixels = texture->format == NLS::Render::TextureFormat::RGBA8 && !texture->mips.empty()
        ? std::span<const uint8_t>(texture->mips.front().pixels) : std::span<const uint8_t>{};
    if(!AppendSpriteArtifacts(spriteSiblings,meta,texture->width,texture->height,
        typeInfo.subAssetKey,StemOf(source),error,spritePixels))return false;

    bool hasAlpha = false;
    if (!texture->mips.empty() && texture->format == NLS::Render::TextureFormat::RGBA8)
    {
        const auto& pixels = texture->mips.front().pixels;
        for (size_t alphaIndex = 3u; alphaIndex < pixels.size(); alphaIndex += 4u)
        {
            if (pixels[alphaIndex] != 255u)
            {
                hasAlpha = true;
                break;
            }
        }
    }

    auto encoder = IsSpriteTexture(meta)
        ? std::shared_ptr<NLS::Render::ITextureEncoder>{}
        : NLS::Cook::CreateDirectXTexCookEncoder();
    const auto texturePlatform = TextureEncodingPlatform(options.target);
    const bool canEncodeBC = encoder && texturePlatform == "win64-dx12";
    const auto capabilities = NLS::Render::BuildTextureBackendCapabilitiesForEncoder(
        texturePlatform,
        canEncodeBC ? encoder.get() : nullptr);
    const std::string encoderId = canEncodeBC
        ? std::string(encoder->GetId())
        : std::string("rgba8-passthrough");
    const uint32_t encoderVersion = canEncodeBC ? encoder->GetVersion() : 1u;

    NLS::Render::TextureSourceDescriptor sourceDescriptor;
    sourceDescriptor.assetPath = NormalizeCookInputPath(options.projectRoot, source).generic_string();
    sourceDescriptor.width = texture->width;
    sourceDescriptor.height = texture->height;
    sourceDescriptor.hasAlpha = hasAlpha;
    sourceDescriptor.isHDR = texture->format == NLS::Render::TextureFormat::RGBA16F;

    const auto platformOverride = std::find_if(
        importSettings.platformOverrides.begin(),
        importSettings.platformOverrides.end(),
        [&options](const NLS::Render::TexturePlatformOverrideSettings& candidate)
        {
            return candidate.platform == options.target.artifactPlatform;
        });
    const std::optional<NLS::Render::TexturePlatformOverrideSettings> selectedPlatformOverride =
        platformOverride != importSettings.platformOverrides.end()
            ? std::optional<NLS::Render::TexturePlatformOverrideSettings>(*platformOverride)
            : std::nullopt;
    auto resolved = NLS::Render::ResolveTextureBuildSettingsWithDiagnostics(
        importSettings,
        selectedPlatformOverride,
        sourceDescriptor,
        capabilities,
        encoderId,
        encoderVersion);
    if (!resolved.settings.has_value())
    {
        error = "texture build settings could not be resolved";
        for (const auto& diagnostic : resolved.diagnostics)
            error += "; " + diagnostic.reason;
        return false;
    }
    for (const auto& diagnostic : resolved.diagnostics)
    {
        NLS_LOG_WARNING(
            "Cook texture format resolution for '" + source.string() + "' on " +
            diagnostic.targetPlatform + ": " + diagnostic.reason);
    }
    auto buildSettings = std::move(*resolved.settings);
    settings.intent = mipIntent(buildSettings.textureIntent);
    settings.colorSpace = buildSettings.colorSpace == NLS::Render::TextureColorSpace::SRGB
        ? NLS::Render::TextureArtifactColorSpace::Srgb
        : NLS::Render::TextureArtifactColorSpace::Linear;
    settings.mipmapEnabled = buildSettings.mipmapEnabled;
    texture->colorSpace = settings.colorSpace;

    if (buildSettings.maxTextureSize > 0u &&
        texture->format == NLS::Render::TextureFormat::RGBA8 &&
        !texture->mips.empty() &&
        (texture->width > buildSettings.maxTextureSize || texture->height > buildSettings.maxTextureSize))
    {
        const auto scale = static_cast<float>(buildSettings.maxTextureSize) /
            static_cast<float>((std::max)(texture->width, texture->height));
        const uint32_t targetWidth = (std::max)(
            1u,
            static_cast<uint32_t>(std::lround(texture->width * scale)));
        const uint32_t targetHeight = (std::max)(
            1u,
            static_cast<uint32_t>(std::lround(texture->height * scale)));
        auto resized = NLS::Render::GenerateNextTextureMip(
            texture->format,
            settings.intent,
            settings.colorSpace,
            texture->mips.front().pixels,
            texture->width,
            texture->height,
            targetWidth,
            targetHeight);
        if (resized.has_value())
        {
            auto mipChain = NLS::Render::GenerateTextureMipChain(
                targetWidth,
                targetHeight,
                std::move(*resized),
                settings);
            if (mipChain.has_value())
                texture = std::move(*mipChain);
        }
    }
    else if (settings.mipmapEnabled && texture->mips.size() <= 1u)
    {
        auto mipChain = NLS::Render::GenerateTextureMipChain(
            texture->width,
            texture->height,
            texture->mips.empty() ? std::vector<uint8_t> {} : texture->mips.front().pixels,
            settings);
        if (mipChain.has_value())
            texture = std::move(*mipChain);
    }

    const auto icon = NLS::Render::BuildTextureFileIcon(
        *texture,
        importSettings.alphaIsTransparency,
        settings.intent == NLS::Render::TextureMipIntent::Normal,
        buildSettings.resolvedFormat,
        NLS::Render::TextureFileIconMipSource::FilterFromBase);

    if (buildSettings.resolvedFormat != NLS::Render::TextureFormat::RGBA8 &&
        buildSettings.resolvedFormat != NLS::Render::TextureFormat::RGBA16F && canEncodeBC)
    {
        auto encodeResult = encoder->Encode({ &buildSettings, &*texture });
        if (encodeResult.succeeded)
        {
            texture = std::move(encodeResult.artifact);
        }
        else
        {
            std::string detail;
            for (const auto& diagnostic : encodeResult.diagnostics)
                detail += " " + diagnostic.message;
            NLS_LOG_WARNING(
                "Cook texture compression failed for '" + source.string() + "':" + detail +
                " (falling back to RGBA8)");
            std::fprintf(
                stderr,
                "[cook] texture '%s' compression failed:%s\n",
                source.string().c_str(),
                detail.c_str());
            buildSettings.resolvedFormat = NLS::Render::TextureFormat::RGBA8;
            buildSettings.encoderId = "rgba8-passthrough";
            buildSettings.encoderVersion = 1u;
            buildSettings.encoderOptionsHash.clear();
            buildSettings.toolVersion.clear();
        }
    }

    buildSettings.sourceAssetPath = NormalizeCookInputPath(options.projectRoot, source).generic_string();
    buildSettings.sourceAssetIdentity = meta.id.ToString();
    if (!typeInfo.subAssetKey.empty())
        buildSettings.sourceAssetIdentity += "/" + typeInfo.subAssetKey;
    buildSettings.sourceContentHash = HashBytes(sourceBytes);
    buildSettings.importerVersion = meta.importerVersion;
    buildSettings.postprocessorVersion = Core::kExternalTextureBuildPipelineVersion;
    buildSettings.dependencyHash = Core::ComputeSerializedFileDependencyHash(dependencies);
    buildSettings.platformOverrideHash = selectedPlatformOverride.has_value()
        ? NLS::Render::SerializeTexturePlatformOverride(*selectedPlatformOverride)
        : "none";
    buildSettings.normalizedSettingsHash = NLS::Render::BuildTextureImportSettingsIdentity(importSettings);
    if (buildSettings.encoderId == "directxtex-bc")
        buildSettings.toolVersion = NLS::Cook::GetDirectXTexCookEncoderToolVersion();

    texture->targetPlatform = options.target.artifactPlatform;
    texture->encoderId = buildSettings.encoderId;
    texture->encoderVersion = buildSettings.encoderVersion;
    texture->buildIdentity = NLS::Render::BuildTextureBuildIdentity(buildSettings);
    const auto primaryId = Core::MakeLocalIdentifierInFile(meta.id.GetGuid(), primary.subAssetKey);
    primary.payload = NLS::Render::SerializeTextureArtifactPayload(*texture, &primary.objects, primaryId);
    if (primary.payload.empty() || (icon && !NLS::Render::AppendTextureFileIcon(primary, primaryId, *icon)))
    {
        error = "texture artifact serialization failed";
        return false;
    }
    return true;
}

bool ReadObjectGraphSource(
    const std::filesystem::path& source,
    ArtifactPayload& artifact,
    std::vector<Core::AssetReference>& references,
    std::string& error,
    std::string_view expectedFormat)
{
    const auto text = ReadAllText(source);
    const auto document = Engine::ObjectGraphReader::Read(text);
    if (!document || document->format != expectedFormat)
    {
        error = std::string(expectedFormat) + " document is invalid";
        return false;
    }

    document->VisitAssetReferences([&](const Engine::ObjectIdentifier& reference,
        const Engine::ObjectRecord*, std::string_view, std::string_view)
    {
        references.push_back({reference.guid.ToString(),
            Engine::ExtractPrefabAssetReferenceSubAssetKeyHint(reference.filePath),
            reference.filePath, reference.localIdentifierInFile});
    }, [&](Core::AssetReference reference)
    {
        references.push_back(std::move(reference));
    });
    return Engine::WriteObjectGraphArtifact(*document, artifact, error);
}

template <auto Compile>
bool CompilePhysicsDefinition(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    if (!request.descriptor.definition.has_value())
    {
        result.error = "Physics asset has no Definition Schema binding.";
        return false;
    }

    ArtifactPayload compiled;
    const auto& definition = *request.descriptor.definition;
    const auto bytes = request.sourceSnapshot;
    if (!Compile(
            std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()),
            request.meta.id, request.descriptor.Id(), definition.schemaId,
            definition.schemaVersion, request.options.target.artifactPlatform,
            compiled, result.error))
        return false;

    result.payload.assign(std::make_move_iterator(compiled.payload.begin()), std::make_move_iterator(compiled.payload.end()));
    result.dependencies.insert(result.dependencies.end(), compiled.dependencies.begin(), compiled.dependencies.end());
    return true;
}

const bool kPhysicsMaterialImporter = ImporterRegistry::DeclareBuiltin({.stableId = "physics-material",
                                                                        .compile = CompilePhysicsDefinition<Engine::CompilePhysicsMaterialDefinition>,
                                                                        .primaryArtifactType = ArtifactType::PhysicsMaterial,
                                                                        .primarySuffix = "main",
                                                                        .revision = "6",
                                                                        .captureSource = true});

const bool kCollisionMeshImporter = ImporterRegistry::DeclareBuiltin({.stableId = "collision-mesh",
                                                                      .compile = CompilePhysicsDefinition<Engine::CompileCollisionMeshDefinition>,
                                                                      .primaryArtifactType = ArtifactType::CollisionMesh,
                                                                      .primarySuffix = "main",
                                                                      .revision = "5",
                                                                      .captureSource = true});

const bool kPhysicsShapeImporter = ImporterRegistry::DeclareBuiltin({.stableId = "physics-shape",
                                                                     .compile = CompilePhysicsDefinition<Engine::CompilePhysicsShapeDefinition>,
                                                                     .primaryArtifactType = ArtifactType::PhysicsShape,
                                                                     .primarySuffix = "main",
                                                                     .revision = "5",
                                                                     .captureSource = true});

template <ECS::DocumentKind Kind>
bool CompileEcs(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    try
    {
        auto compiled = Engine::CompileECSAsset(
            ReadAllText(request.source), Kind, request.database,
            request.options.target.artifactPlatform, request.options.projectRoot);
        result.payload.assign(std::make_move_iterator(compiled.payload.begin()), std::make_move_iterator(compiled.payload.end()));
        result.dependencies.insert(result.dependencies.end(), compiled.dependencies.begin(), compiled.dependencies.end());
        return true;
    }
    catch (const std::exception& exception)
    {
        result.error = exception.what();
        return false;
    }
}

const bool kEcsSceneImporter = ImporterRegistry::DeclareBuiltin({.stableId = "ecs-scene",
                                                                 .compile = CompileEcs<ECS::DocumentKind::Scene>,
                                                                 .primaryArtifactType = ArtifactType::ECSScene,
                                                                 .primarySuffix = "main",
                                                                 .revision = "5"});

const bool kEcsPrefabImporter = ImporterRegistry::DeclareBuiltin({.stableId = "ecs-prefab",
                                                                  .compile = CompileEcs<ECS::DocumentKind::Prefab>,
                                                                  .primaryArtifactType = ArtifactType::ECSPrefab,
                                                                  .primarySuffix = "main",
                                                                  .revision = "5"});

void AppendPrimaryArtifact(const AssetCompileRequest& request, CanonicalAssetResult& result);

bool CompileTexture(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    AppendPrimaryArtifact(request, result);
    ArtifactWriteRequest spriteSiblings;
    if (!CookTexture(
            request.options, request.meta, request.source, request.typeInfo, result.artifacts.back(), result.dependencies, result.error, spriteSiblings))
        return false;

    result.siblingArtifacts.assign(std::make_move_iterator(spriteSiblings.artifacts.begin()), std::make_move_iterator(spriteSiblings.artifacts.end()));
    result.siblingDependencies.assign(std::make_move_iterator(spriteSiblings.dependencies.begin()), std::make_move_iterator(spriteSiblings.dependencies.end()));
    return true;
}

const bool kTextureImporter = ImporterRegistry::DeclareBuiltin({.stableId = "texture",
                                                                .selectionPriority = 1,
                                                                .compile = CompileTexture,
                                                                .importOrder = 1,
                                                                .primaryArtifactType = ArtifactType::Texture,
                                                                .primarySuffix = "main",
                                                                .revision = "7"});

bool CompileAudio(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    std::error_code error;
    const auto size = std::filesystem::file_size(request.source, error);
    if (error || !size || size > 256ull * 1024 * 1024)
    {
        result.error = "Audio source is empty, unavailable or exceeds 256 MiB.";
        return false;
    }
    result.payload = ReadAllBytes(request.source);
    const auto pcm = NLS::Engine::DecodeAudio(result.payload, result.error);
    if (!pcm)
        return false;

    const auto waveform = Core::BuildAudioWaveform(pcm->samples, pcm->channels, request.options.cancel);
    AppendPrimaryArtifact(request, result);
    if (!waveform || !Core::AppendAudioWaveform(result.artifacts.back(), request.meta.id, *waveform))
    {
        result.error = "Audio waveform generation failed or was cancelled.";
        return false;
    }
    return true;
}

const bool kAudioImporter = ImporterRegistry::DeclareBuiltin({.stableId = "audio",
                                                              .compile = CompileAudio,
                                                              .revision = "5"});

// Bakes the font's ASCII glyph set into a static atlas so a shipped game can
// render text without the source TTF. The TTF stays the source asset; this is
// the compiled artifact.
bool CompileFont(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    const auto bytes = ReadAllBytes(request.source);
    if (bytes.empty())
    {
        result.error = "Font source file is empty or unreadable";
        return false;
    }

    NLS::UI::UIFontAtlas atlas;
    if (!atlas.SetFaceData(1u, bytes.data(), bytes.size()))
    {
        result.error = "Font source is not a TrueType/OpenType face";
        return false;
    }
    atlas.Configure(1024u, 1024u, 8u);
    atlas.SetSdfSamplingPixelSize(90u);
    atlas.SetSdfEnabled(true);

    constexpr std::string_view prewarm =
        " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~";
    (void)atlas.EnsureText(1u, prewarm, 90u, 1u, true);

    result.payload = NLS::UI::SerializeBakedUIFontAtlas(atlas);
    if (result.payload.empty())
    {
        result.error = "Font atlas bake produced no pages";
        return false;
    }
    return true;
}

const bool kFontImporter = ImporterRegistry::DeclareBuiltin({.stableId = "font",
                                                             .compile = CompileFont});

class CookUiSources final
{
public:
    CookUiSources(const CookOptions& options, const std::filesystem::path& rootSource,
                  CanonicalAssetResult& result)
        : m_options(options), m_rootSource(rootSource), m_result(result)
    {
    }

    bool CompileStyle()
    {
        std::vector<UI::UIStyleDiagnostic> diagnostics;
        const auto sheet = UI::NSSParser::ParseFile(m_rootSource, &diagnostics, [this](const std::filesystem::path& path)
                                                    { return IsInsideCookRoots(path) && AddSourceDependency(path); });
        if (!sheet)
        {
            if (m_error.empty())
                m_error = diagnostics.empty() ? "Invalid NSS source" : diagnostics.front().path + ": " + diagnostics.front().message;
            return false;
        }
        const auto source = UI::NSSWriter::Write(*sheet);
        m_result.payload.assign(source.begin(), source.end());
        return true;
    }

    bool Expand(UI::VisualTreeAsset& asset)
    {
        if (!CollectMetadata(asset, m_rootSource))
            return false;
        std::unordered_map<std::string, std::shared_ptr<const UI::VisualTreeAsset>> templates;
        if (!CollectTemplateNodes(asset.GetRoot(), m_rootSource, templates))
            return false;
        const auto resolver = [&templates](std::string_view source)
            -> std::shared_ptr<const UI::VisualTreeAsset>
        {
            const auto found = templates.find(std::string(source));
            return found == templates.end() ? nullptr : found->second;
        };
        std::string error;
        if (!asset.ExpandTemplates(resolver, &error))
        {
            m_error = error.empty() ? "template expansion failed" : std::move(error);
            return false;
        }

        asset.SetDependencies(std::move(m_dependencies));
        asset.SetStyleSheets(std::move(m_styles));
        asset.SetTemplates(std::move(m_templates));
        CollectResourceReferences(asset.GetRoot());
        return true;
    }

    [[nodiscard]] const std::string& Error() const { return m_error; }

private:
    bool IsInsideCookRoots(const std::filesystem::path& path) const
    {
        const std::array roots{m_options.projectRoot, m_options.assetsRoot, m_options.engineAssetsRoot};
        for (const auto& root : roots)
        {
            if (root.empty())
                continue;
            std::error_code error;
            const auto canonicalRoot = std::filesystem::weakly_canonical(root, error);
            if (error)
                continue;
            const auto relative = path.lexically_relative(canonicalRoot);
            if (relative.empty() || relative.is_absolute())
                continue;
            const auto first = relative.begin();
            if (first != relative.end() && *first != "..")
                return true;
        }
        return false;
    }

    bool ResolveSourceFile(const std::filesystem::path& owner, std::string_view authored,
        std::filesystem::path& resolved)
    {
        if (authored.empty())
        {
            m_error = "template or dependency source path is empty";
            return false;
        }
        std::string normalized(authored);
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        const std::filesystem::path relative(normalized);
        if (relative.has_root_path())
        {
            m_error = "absolute NXML dependency paths are not supported: " + normalized;
            return false;
        }
        std::error_code error;
        resolved = std::filesystem::weakly_canonical(owner.parent_path() / relative, error);
        if (error || !NLS::Core::FilesystemQuery::IsRegularFile(resolved).value || !IsInsideCookRoots(resolved))
        {
            m_error = "NXML dependency is missing or escapes the project roots: " + normalized;
            return false;
        }
        return true;
    }

    std::string ProjectRelative(const std::filesystem::path& path) const
    {
        return NormalizeCookInputPath(m_options.projectRoot, path).lexically_normal().generic_string();
    }

    void AddReference(Core::AssetReference reference)
    {
        if (reference.Empty())
            return;
        if (std::find(m_result.references.begin(), m_result.references.end(), reference) ==
            m_result.references.end())
            m_result.references.push_back(std::move(reference));
    }

    void AddUnique(std::vector<std::string>& values, std::string value)
    {
        if (std::find(values.begin(), values.end(), value) == values.end())
            values.push_back(std::move(value));
    }

    bool AddFileReference(const std::filesystem::path& owner, std::string_view authored, bool style)
    {
        std::string key;
        if (const auto guid = Guid::TryParse(authored); guid && guid->IsValid())
        {
            key = guid->ToString();
            AddReference({key, {}, {}});
        }
        else
        {
            std::filesystem::path resolved;
            if (!ResolveSourceFile(owner, authored, resolved))
                return false;
            key = ProjectRelative(resolved);
            AddReference({{}, {}, key});
        }
        if (style)
            AddUnique(m_styles, key);
        AddUnique(m_dependencies, key);
        return true;
    }

    bool AddSourceDependency(const std::filesystem::path& resolved)
    {
        const auto logical = ProjectRelative(resolved);
        const auto found = std::find_if(m_result.dependencies.begin(), m_result.dependencies.end(),
            [&logical](const AssetDependencyRecord& dependency)
            {
                return dependency.kind == AssetDependencyKind::SourceFileHash && dependency.value == logical;
            });
        if (found != m_result.dependencies.end())
            return true;
        const auto hash = HashFile(resolved);
        if (hash.empty())
        {
            m_error = "could not hash UI source dependency: " + logical;
            return false;
        }
        m_result.dependencies.push_back({AssetDependencyKind::SourceFileHash, logical, hash});
        return true;
    }

    bool CollectMetadata(const UI::VisualTreeAsset& asset, const std::filesystem::path& owner)
    {
        std::unordered_set<std::string> templateSources(asset.GetTemplates().begin(), asset.GetTemplates().end());
        std::unordered_set<std::string> styles(asset.GetStyleSheets().begin(), asset.GetStyleSheets().end());
        for (const auto& source : asset.GetTemplates())
        {
            std::filesystem::path resolved;
            if (!ResolveSourceFile(owner, source, resolved))
                return false;
            AddUnique(m_templates, ProjectRelative(resolved));
        }
        for (const auto& style : asset.GetStyleSheets())
        {
            if (!AddFileReference(owner, style, true))
                return false;
        }
        for (const auto& dependency : asset.GetDependencies())
        {
            if (templateSources.contains(dependency) || styles.contains(dependency))
                continue;
            if (!AddFileReference(owner, dependency, false))
                return false;
        }
        return true;
    }

    bool LoadTemplate(std::string_view source, const std::filesystem::path& owner,
        std::shared_ptr<const UI::VisualTreeAsset>& output)
    {
        std::filesystem::path resolved;
        if (!ResolveSourceFile(owner, source, resolved) || !AddSourceDependency(resolved))
            return false;
        const auto key = resolved.generic_string();
        if (const auto found = m_cache.find(key); found != m_cache.end())
        {
            output = found->second;
            return true;
        }
        if (!m_loading.insert(key).second)
        {
            m_error = "cyclic NXML template reference: " + key;
            return false;
        }
        struct LoadingGuard
        {
            std::unordered_set<std::string>& loading;
            std::string key;
            ~LoadingGuard() { loading.erase(key); }
        } guard{m_loading, key};

        std::vector<UI::NxmlImportDiagnostic> diagnostics;
        const auto contents = ReadAllText(resolved);
        auto imported = UI::NxmlImporter::Import(contents, &diagnostics);
        if (!imported)
        {
            m_error = diagnostics.empty() ? "invalid NXML template: " + key
                : diagnostics.front().path + ": " + diagnostics.front().message;
            return false;
        }
        auto expanded = std::make_shared<UI::VisualTreeAsset>(std::move(*imported));
        if (!CollectMetadata(*expanded, resolved))
            return false;
        std::unordered_map<std::string, std::shared_ptr<const UI::VisualTreeAsset>> nested;
        if (!CollectTemplateNodes(expanded->GetRoot(), resolved, nested))
            return false;
        const auto resolver = [&nested](std::string_view nestedSource)
            -> std::shared_ptr<const UI::VisualTreeAsset>
        {
            const auto found = nested.find(std::string(nestedSource));
            return found == nested.end() ? nullptr : found->second;
        };
        if (!expanded->ExpandTemplates(resolver, &m_error))
        {
            if (m_error.empty())
                m_error = "template expansion failed: " + key;
            return false;
        }
        m_cache.emplace(key, expanded);
        output = std::move(expanded);
        return true;
    }

    bool CollectTemplateNodes(const UI::VisualElementAsset* root, const std::filesystem::path& owner,
        std::unordered_map<std::string, std::shared_ptr<const UI::VisualTreeAsset>>& templates)
    {
        if (root == nullptr)
            return true;
        if (!root->templateSource.empty())
        {
            std::shared_ptr<const UI::VisualTreeAsset> asset;
            if (!LoadTemplate(root->templateSource, owner, asset))
                return false;
            templates.insert_or_assign(root->templateSource, std::move(asset));
        }
        for (const auto& child : root->children)
            if (!CollectTemplateNodes(child.get(), owner, templates))
                return false;
        return true;
    }

    void CollectResourceReferences(const UI::VisualElementAsset* node)
    {
        if (node == nullptr)
            return;
        const auto append = [this](const auto& reference)
        {
            if (!reference.IsNull())
                AddReference({reference.GetAssetIdString(), reference.GetSubAssetKey(), reference.GetResourcePath()});
        };
        append(node->texture);
        append(node->font);
        for (const auto& child : node->children)
            CollectResourceReferences(child.get());
    }

    const CookOptions& m_options;
    const std::filesystem::path& m_rootSource;
    CanonicalAssetResult& m_result;
    std::unordered_map<std::string, std::shared_ptr<const UI::VisualTreeAsset>> m_cache;
    std::unordered_set<std::string> m_loading;
    std::vector<std::string> m_dependencies;
    std::vector<std::string> m_styles;
    std::vector<std::string> m_templates;
    std::string m_error;
};

template<class Asset, class Diagnostic>
bool CompileUiSource(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    CookUiSources sources(request.options, request.source, result);
    if constexpr (std::is_same_v<Asset, UI::UIDocument>)
    {
        const auto source = ReadAllText(request.source);
        std::vector<Diagnostic> typedDiagnostics;
        const auto document = UI::UIDocument::LoadFromSource(source, &typedDiagnostics);
        if (!document.has_value() || document->GetAsset() == nullptr)
        {
            result.error = typedDiagnostics.empty()
                ? "Invalid UI source"
                : typedDiagnostics.front().path + ": " + typedDiagnostics.front().message;
            return false;
        }
        auto cookedTree = document->GetAsset()->Clone();
        if (!sources.Expand(*cookedTree))
        {
            result.error = sources.Error();
            return false;
        }
        const auto payload = UI::VisualTreeAssetCodec::Encode(*cookedTree);
        result.payload.assign(payload.begin(), payload.end());
        return true;
    }

    else
    {
        static_assert(std::is_same_v<Asset, UI::UIStyleSheet>);
        if (sources.CompileStyle())
            return true;
        result.error = sources.Error();
        return false;
    }
}

const bool kVisualTreeAssetImporter = ImporterRegistry::DeclareBuiltin({.stableId = "visual-tree-asset",
                                                                        .compile = CompileUiSource<UI::UIDocument, UI::UIDocumentDiagnostic>,
                                                                        .revision = "10"});

const bool kUiStyleSheetImporter = ImporterRegistry::DeclareBuiltin({.stableId = "ui-style-sheet",
                                                                     .compile = CompileUiSource<UI::UIStyleSheet, UI::UIStyleDiagnostic>,
                                                                     .revision = "7"});

bool CompileLocalization(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    return UI::UILocalizationTable::Compile(ReadAllText(request.source), request.meta.id, result.payload, result.error);
}

const bool kLocalizationImporter = ImporterRegistry::DeclareBuiltin({.stableId = "localization",
                                                                     .compile = CompileLocalization,
                                                                     .revision = "6"});

bool AppendVfxLibraryReferences(const CookOptions& options, std::set<std::string> ids,
    CanonicalAssetResult& result)
{
    ids.erase(std::string{});
    if (ids.empty())
        return true;

    VFX::SourceLibrary library;
    const std::array roots{options.assetsRoot, options.engineAssetsRoot / "VFX"};
    if (!library.Refresh(roots, result.error))
        return false;

    for (const auto& id : ids)
    {
        const auto source = library.Dependency(id);
        if (!source || source->path.empty())
        {
            result.error = "Missing VFX library asset: " + id;
            return false;
        }
        if (VFX::IsPathWithin(source->path, roots[1]))
        {
            const auto relative = source->path.lexically_relative(options.engineAssetsRoot).generic_string();
            result.dependencies.push_back({AssetDependencyKind::SourceFileHash,
                "Assets/Engine/" + relative, HashFile(source->path)});
            continue;
        }
        const auto path = NormalizeCookInputPath(options.projectRoot, source->path).generic_string();
        result.dependencies.push_back({AssetDependencyKind::SourceFileHash, path, HashFile(source->path)});
        result.references.push_back({{}, {}, path});
    }
    return true;
}

bool CompileVfxScript(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    VFX::ScriptAsset script;
    if (!VFX::LoadScript(request.source, script, result.error))
        return false;

    std::set<std::string> libraryAssets;
    for (const auto& version : script.versions)
    {
        for (const auto& call : version.calls)
            libraryAssets.insert(call.script.asset);
    }
    if (!AppendVfxLibraryReferences(request.options, std::move(libraryAssets), result))
        return false;
    const auto text = VFX::SerializeScript(script, false);
    result.payload.assign(text.begin(), text.end());
    return true;
}

const bool kVfxScriptImporter = ImporterRegistry::DeclareBuiltin({.stableId = "vfx-script",
                                                                  .compile = CompileVfxScript,
                                                                  .revision = "7"});

bool CompileVfxEmitter(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    VFX::EmitterSource emitter;
    if (!VFX::LoadEmitterSource(request.source, emitter, result.error))
        return false;

    std::set<std::string> libraryAssets;
    for (const auto& version : emitter.versions)
    {
        const auto& definition = version.emitter;
        CollectVfxRendererReferences(definition.settings, result.references);
        libraryAssets.insert(definition.parent.asset);
        const auto appendInputs = [&](const std::map<std::string, VFX::Input>& inputs)
        {
            for (const auto& [name, input] : inputs)
            {
                if (input.mode == VFX::InputMode::Script)
                    libraryAssets.insert(input.scriptAsset.asset);
            }
        };
        for (const auto& stack : definition.stacks)
        {
            for (const auto& module : stack.modules)
            {
                libraryAssets.insert(module.scriptAsset.asset);
                appendInputs(module.inputs);
            }
        }
        for (const auto& override : definition.overrides)
            appendInputs(override.inputs);
    }
    if (!AppendVfxLibraryReferences(request.options, std::move(libraryAssets), result))
        return false;
    const auto text = VFX::SerializeEmitterSource(emitter, false);
    result.payload.assign(text.begin(), text.end());
    return true;
}

const bool kVfxEmitterImporter = ImporterRegistry::DeclareBuiltin({.stableId = "vfx-emitter",
                                                                   .compile = CompileVfxEmitter,
                                                                   .revision = "8"});

bool CompileVfxSystem(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    return CookVfxSystem(request.options, request.meta, request.source,
        result.payload, result.references, result.dependencies, result.error);
}

const bool kVfxSystemImporter = ImporterRegistry::DeclareBuiltin({.stableId = "vfx-system",
                                                                  .compile = CompileVfxSystem,
                                                                  .revision = "8",
                                                                  .usesShaderToolchain = true});

template<bool IsPrefab>
bool CompileObjectGraph(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    AppendPrimaryArtifact(request, result);
    return ReadObjectGraphSource(
        request.source, result.artifacts.back(), result.references, result.error, IsPrefab ? "Nullus.ObjectGraph.Prefab" : "Nullus.ObjectGraph.Scene");
}

const bool kPrefabImporter = ImporterRegistry::DeclareBuiltin({.stableId = "prefab",
                                                               .compile = CompileObjectGraph<true>,
                                                               .revision = "7"});

const bool kSceneImporter = ImporterRegistry::DeclareBuiltin({.stableId = "scene",
                                                              .selectionPriority = 8,
                                                              .compile = CompileObjectGraph<false>,
                                                              .importOrder = 8,
                                                              .revision = "7"});

bool CompileAnimation(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    AnimationCompiler::SourceCompileResult compiled;
    if (!AnimationCompiler::CompileSource(
            request.options.projectRoot, request.database,
            request.options.target.artifactPlatform, request.source,
            ReadAllText(request.source), compiled, result.error))
        return false;

    result.payload.assign(std::make_move_iterator(compiled.payload.payload.begin()), std::make_move_iterator(compiled.payload.payload.end()));
    result.dependencies.insert(result.dependencies.end(), compiled.dependencies.begin(), compiled.dependencies.end());
    result.references.insert(result.references.end(), compiled.references.begin(), compiled.references.end());
    return true;
}

const bool kAnimationClipImporter = ImporterRegistry::DeclareBuiltin({.stableId = "animation-clip",
                                                                      .selectionPriority = 4,
                                                                      .compile = CompileAnimation,
                                                                      .importOrder = 4,
                                                                      .revision = "8"});

const bool kBlendSpaceImporter = ImporterRegistry::DeclareBuiltin({.stableId = "blend-space",
                                                                   .selectionPriority = 5,
                                                                   .compile = CompileAnimation,
                                                                   .importOrder = 5,
                                                                   .revision = "8"});

const bool kBoneMaskImporter = ImporterRegistry::DeclareBuiltin({.stableId = "bone-mask",
                                                                 .selectionPriority = 5,
                                                                 .compile = CompileAnimation,
                                                                 .importOrder = 5,
                                                                 .revision = "8"});

const bool kAnimationGraphImporter = ImporterRegistry::DeclareBuiltin({.stableId = "animation-graph",
                                                                       .selectionPriority = 6,
                                                                       .compile = CompileAnimation,
                                                                       .importOrder = 6,
                                                                       .revision = "8"});

bool CompileMaterial(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    if (!request.descriptor.definition.has_value())
    {
        result.error = "Material has no Definition Schema binding.";
        return false;
    }

    const auto& binding = *request.descriptor.definition;
    auto definition = Render::LoadMaterialAsset(request.source, result.error);
    if (!definition)
        return false;
    meta::Variant value(*definition, meta::variant_policy::NoCopy {});

    Core::CollectAssetReferences(value, result.references);
    ArtifactPayload compiled;
    if (!Render::EncodeMaterialDefinitionArtifact(*definition, request.meta.id, request.descriptor.Id(),
            binding.schemaId, binding.schemaVersion, compiled, result.error))
        return false;

    result.payload.assign(std::make_move_iterator(compiled.payload.begin()), std::make_move_iterator(compiled.payload.end()));
    return true;
}

const bool kMaterialImporter = ImporterRegistry::DeclareBuiltin({.stableId = "material",
                                                                 .selectionPriority = 2,
                                                                 .compile = CompileMaterial,
                                                                 .importOrder = 2,
                                                                 .primaryArtifactType = ArtifactType::Material,
                                                                 .primarySuffix = "main",
                                                                 .revision = "7"});

template <bool IsGraph = false>
bool CompileShader(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    ShaderCookOutput output;
    const bool compiled = IsGraph
        ? CookShaderGraphAsset(request.options, request.source, output, result.error)
        : CookShaderAsset(request.options, request.source, request.meta, output, result.error);
    if (!compiled)
        return false;

    result.artifacts = std::move(output.payloads);
    result.dependencies.insert(result.dependencies.end(), output.dependencies.begin(), output.dependencies.end());
    result.diagnostics = std::move(output.diagnostics);
    if (!output.primarySubAssetKey.empty())
        result.primarySubAssetKey = std::move(output.primarySubAssetKey);
    return true;
}

const bool kShaderImporter = ImporterRegistry::DeclareBuiltin({.stableId = "shader",
                                                               .selectionPriority = 0,
                                                               .canImport = [](const auto&, const auto& source)
                                                               {
                                                                   return source.empty() || ToLower(source.extension().string()) == ".shader";
                                                               },
                                                               .compile = CompileShader<false>,
                                                               .importOrder = 0,
                                                               .revision = "5",
                                                               .usesShaderToolchain = true,
                                                               .usesShaderTarget = true});

const bool kShaderGraphImporter = ImporterRegistry::DeclareBuiltin({.stableId = "shader-graph",
                                                                    .selectionPriority = 0,
                                                                    .compile = CompileShader<true>,
                                                                    .importOrder = 0,
                                                                    .usesShaderToolchain = true,
                                                                    .usesShaderTarget = true});

bool ValidateShaderFunction(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    MaterialCompiler::MaterialGraphAsset function;
    if (!MaterialCompiler::DeserializeMaterialGraph(ReadAllText(request.source), function, result.error))
        return false;
    if (function.function)
        return true;

    result.error = "Asset is not a material function";
    return false;
}

const bool kShaderFunctionImporter = ImporterRegistry::DeclareBuiltin({.stableId = "shader-function",
                                                                       .compile = ValidateShaderFunction});

bool CompileModel(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    ModelCookOutput output;
    if (const auto* previous = request.incrementalBase)
    {
        if (!CookModelDistanceFields(request.options, request.meta, *previous, output, result.error))
            return false;

        result.incrementalModel = true;
        result.removedSubAssets = std::move(output.removedSubAssets);
        output.dependencies = previous->dependencies;
        std::erase_if(output.dependencies, [&](const auto& dependency)
        {
            return (dependency.kind == AssetDependencyKind::PostprocessorVersion &&
                    dependency.value == "nullus-cook-distance-field") ||
                std::any_of(result.dependencies.begin(), result.dependencies.end(), [&](const auto& current)
                {
                    return current.kind == dependency.kind && current.value == dependency.value;
                });
        });
    }
    else if (!CookModelAsset(request, output, result.error))
    {
        result.diagnostics = std::move(output.diagnostics);
        return false;
    }

    result.pending = std::move(output.pending);
    result.artifacts = std::move(output.payloads);
    result.objectIdentities = std::move(output.objectIdentities);
    result.dependencies.insert(result.dependencies.end(), output.dependencies.begin(), output.dependencies.end());
    result.diagnostics = std::move(output.diagnostics);
    if (!output.primarySubAssetKey.empty())
        result.primarySubAssetKey = std::move(output.primarySubAssetKey);
    return true;
}

const bool kModelSceneImporter = ImporterRegistry::DeclareBuiltin({.stableId = "model-scene",
                                                                   .selectionPriority = 3,
                                                                   .compile = CompileModel,
                                                                   .importOrder = 3,
                                                                   .primaryArtifactType = ArtifactType::Prefab,
                                                                   .revision = "16",
                                                                   .requiresWorkerIsolation = true});

template <auto Compile>
bool CompileInputAsset(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    if (!request.descriptor.definition.has_value())
    {
        result.error = "Input asset has no Definition Schema binding.";
        return false;
    }

    const auto& definition = *request.descriptor.definition;
    ArtifactPayload compiled;
    const auto bytes = request.sourceSnapshot;
    if (!Compile(
            std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()),
            request.meta.id,
            request.descriptor.Id(),
            definition.schemaId,
            definition.schemaVersion,
            compiled,
            result.error))
    {
        return false;
    }
    result.payload.assign(std::make_move_iterator(compiled.payload.begin()), std::make_move_iterator(compiled.payload.end()));
    return true;
}

const bool kInputActionsImporter = ImporterRegistry::DeclareBuiltin({.stableId = "input-actions",
                                                                     .compile = CompileInputAsset<Core::CompileInputActionsAsset>,
                                                                     .primaryArtifactType = ArtifactType::InputActions,
                                                                     .primarySuffix = "main",
                                                                     .revision = "5",
                                                                     .captureSource = true});

const bool kInputProfileImporter = ImporterRegistry::DeclareBuiltin({.stableId = "input-profile",
                                                                     .compile = CompileInputAsset<Core::CompileInputProfileAsset>,
                                                                     .primaryArtifactType = ArtifactType::InputProfile,
                                                                     .primarySuffix = "main",
                                                                     .revision = "5",
                                                                     .captureSource = true});

bool EncodeStructuredDefinition(
    const CookOptions& options,
    const std::filesystem::path& source,
    const AssetMeta& assetMeta,
    const Core::AssetTypeDescriptor& descriptor,
    CanonicalAssetResult& result)
{
    const auto& definition = *descriptor.definition;
    const auto reflectedType = meta::ResolveTypeByKey(definition.definitionTypeKey, false);
    if (!reflectedType.IsValid())
    {
        result.error = "Generic structured asset reflection type is unavailable.";
        return false;
    }

    auto instance = meta::TypeCreator::CreateInstance(reflectedType);
    auto& value = instance.Value();
    if (!value.IsValid())
    {
        result.error = "Generic structured asset cannot construct its definition type.";
        return false;
    }

    const auto assetTypeId = descriptor.Id();
    const Core::AssetDefinitionReadOptions readOptions {
        assetTypeId, {}, definition.schemaId, definition.schemaVersion};
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    if (!Core::AssetDefinitionSerializer::ReadFile(value, source, readOptions, diagnostics))
    {
        result.error = diagnostics.empty() ? "Generic structured asset definition is invalid."
                                           : diagnostics.front().message;
        return false;
    }

    Core::CollectAssetReferences(value, result.references);

    Core::StructuredArtifactCodecOptions codecOptions{
        assetTypeId, assetMeta.id, definition.schemaId, definition.schemaVersion};
    if (options.target.artifactPlatform != "editor")
        codecOptions.purpose = Core::TransferPurpose::GameRelease;
    if (!Core::GenericStructuredArtifactCodec::Encode(value, codecOptions, result.payload, diagnostics))
    {
        result.error = diagnostics.empty() ? "Generic structured asset encoding failed."
                                           : diagnostics.front().message;
        return false;
    }
    return true;
}

bool CompileStructured(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    return EncodeStructuredDefinition(request.options, request.source, request.meta, request.descriptor, result);
}

const bool kStructuredImporter = ImporterRegistry::DeclareBuiltin({.stableId = "",
                                                                   .compile = CompileStructured,
                                                                   .primaryArtifactType = ArtifactType::Unknown,
                                                                   .primarySuffix = "main",
                                                                   .revision = "7"});

int ResolveImportOrder(const Core::AssetTypeDescriptor* descriptor, const std::filesystem::path& source)
{
    const auto* entry = FindSharedImporter(descriptor, source);
    return entry ? entry->ImportOrder(*descriptor) : kDefaultCookPriority;
}

void AppendPrimaryArtifact(const AssetCompileRequest& request, CanonicalAssetResult& result)
{
    ArtifactPayload artifact;
    artifact.subAssetKey = result.primarySubAssetKey;
    artifact.artifactType = request.typeInfo.artifactType;
    artifact.loaderId = request.typeInfo.loaderId;
    artifact.codecId = request.typeInfo.codecId;
    artifact.displayName = StemOf(request.source);
    artifact.relativePath = std::filesystem::path(artifact.displayName);
    artifact.payload = std::move(result.payload);
    result.artifacts.push_back(std::move(artifact));
}

CookOptions ResolveCookRoots(const CookOptions& options)
{
    auto resolved = options;
    if (resolved.engineAssetsRoot.empty())
        resolved.engineAssetsRoot = NLS::Platform::ResolveInstallResourceRoots().engineAssetsRoot;
    if (resolved.artifactRoot.empty())
        resolved.artifactRoot = options.projectRoot / "Library" / "Artifacts";
    if (resolved.stagingRoot.empty())
        resolved.stagingRoot = options.projectRoot / "Library" / "ArtifactStaging" / "Cook";
    return resolved;
}

void CookSource(
    const CookOptions& options,
    const std::filesystem::path& source,
    const AssetMeta& meta,
    ImportedAssetDB& database,
    CookSummary& summary,
    const bool metaIsFile = true)
{
    const auto& artifactRoot = options.artifactRoot;
    const auto& stagingRoot = options.stagingRoot;
    const auto metaPath = Core::GetAssetMetaPath(source);
    CookAssetOutcome outcome;
    outcome.assetPath = NormalizeCookInputPath(options.projectRoot, source).generic_string();

    if (IsCancelled(options))
    {
        outcome.error = "Asset cooking was cancelled.";
        summary.AddDiagnostic(CookSeverity::Error, "cook-cancelled", outcome.error, source.string());
        ++summary.failed;
        summary.assets.push_back(std::move(outcome));
        return;
    }

    // NotFound is the ordinary "no .meta sidecar" answer; only an UNANSWERABLE query is an error, which is what
    // the old `metaError` meant.
    const NLS::Core::StatusResult metaStatus = NLS::Core::FilesystemQuery::Exists(metaPath);
    const bool metaQueryFailed = !metaStatus.Ok() && metaStatus.error != NLS::Core::kFileSystemErrorNotFound;
    if (metaQueryFailed || metaStatus.value != metaIsFile)
    {
        outcome.error = "Asset metadata changed before compilation.";
        summary.AddDiagnostic(CookSeverity::Error, "cook-source-unreadable", outcome.error, source.string());
        ++summary.failed;
        summary.assets.push_back(std::move(outcome));
        return;
    }

    if (auto plugin = TryCookPluginAsset(options, source, meta, database))
    {
        if (plugin->succeeded && plugin->metaIsFile != metaIsFile)
        {
            plugin->succeeded = false;
            plugin->error = "Asset metadata changed during plugin compilation.";
        }
        if (!plugin->succeeded)
        {
            ++summary.failed;
            summary.AddDiagnostic(CookSeverity::Error, "cook-plugin-importer", plugin->error, source.string());
        }
        else if (plugin->skipped)
            ++summary.skipped;
        else
            ++summary.cooked;
        summary.assets.push_back(std::move(*plugin));
        return;
    }

    const auto* descriptor = ResolveSourceType(source, &meta);
    const auto* binding = FindSharedImporter(descriptor, source);
    if (!binding)
    {
        summary.AddDiagnostic(
            CookSeverity::Warning,
            "cook-type-unsupported",
            "No shared compiler is registered for asset type '" +
                (descriptor ? descriptor->stableId : meta.assetTypeId.value) + "'.",
            source.string());
        outcome.unsupported = true;
        ++summary.unsupported;
        summary.assets.push_back(std::move(outcome));
        return;
    }

    const auto assetType = descriptor->type;
    const auto typeInfo = MakeTypeInfo(*descriptor, *binding, source);
    const auto importerVersion = (std::max)({meta.importerVersion, descriptor->importerVersion, binding->importerVersion});
    const bool buildOnly = descriptor->Has(Core::AssetTypeCapability::BuildOnly);
    if (!buildOnly && typeInfo.artifactType == ArtifactType::Unknown)
    {
        summary.AddDiagnostic(
            CookSeverity::Error, "cook-type-dispatch",
            "Asset type has no primary Artifact route.", source.string());
        outcome.error = "no artifact mapping";
        ++summary.failed;
        summary.assets.push_back(std::move(outcome));
        return;
    }

    const auto sourceRelative = NormalizeCookInputPath(options.projectRoot, source).generic_string();
    const auto metaRelative = NormalizeCookInputPath(options.projectRoot, metaPath).generic_string();
    if(assetType==AssetType::CollisionMesh && !Engine::IsPhysicsCookingTargetSupported(options.target.artifactPlatform,options.target.architecture))
    {
        const std::string message="Collision cooking requires the requested native platform and CPU architecture; cook on the matching host.";
        summary.AddDiagnostic(CookSeverity::Error,"cook-physics-target-unsupported",message,source.string());
        outcome.error=message; ++summary.failed; summary.assets.push_back(std::move(outcome)); return;
    }
    std::vector<uint8_t> sourceSnapshot;
    std::string sourceReadError;
    if(binding->captureSource && !CaptureBoundedSource(source,sourceSnapshot,sourceReadError))
    {
        summary.AddDiagnostic(CookSeverity::Error,"cook-source-unreadable",sourceReadError,source.string());
        outcome.error=sourceReadError; ++summary.failed; summary.assets.push_back(std::move(outcome)); return;
    }
    const auto sourceHash = binding->captureSource ? HashBytes(sourceSnapshot) : HashFile(source);
    const auto metaHash = HashMeta(metaPath, meta, metaIsFile);
    outcome.inputMeta = meta;
    outcome.sourceContentHash = sourceHash;
    outcome.metaContentHash = metaHash;
    outcome.metaIsFile = metaIsFile;
    const auto distanceFields = assetType == AssetType::ModelScene ? ReadDistanceFieldInputs(meta, options.projectRoot) : DistanceFieldInputs{};
    if (sourceHash.empty() || metaHash.empty())
    {
        summary.AddDiagnostic(
            CookSeverity::Error,
            "cook-source-unreadable",
            "The source file or meta file could not be hashed.",
            source.string());
        outcome.error = "source unreadable";
        summary.failed += 1u;
        summary.assets.push_back(std::move(outcome));
        return;
    }

    AssetCompileRequest compileRequest{
        options, database, meta, source, *descriptor, typeInfo, sourceRelative, metaRelative, sourceHash, metaHash, importerVersion, sourceSnapshot};
    CanonicalAssetResult compileResult;
    compileResult.primarySubAssetKey = typeInfo.subAssetKey;

    // The codec includes the reflected defaults and migrated fields in the payload.
    const bool isStructured = binding->compile == CompileStructured;
    const bool structuredCompiled = !isStructured || binding->compile(compileRequest, compileResult);
    const auto structuredDefinitionHash = isStructured && structuredCompiled
        ? HashBytes(compileResult.payload) : std::string{};

    const bool canReuse = binding->cacheable && structuredCompiled && !options.force && !buildOnly;
    const auto previous = buildOnly ? std::optional<ArtifactManifest>{} : database.BuildManifestForSource(meta.id, options.target.artifactPlatform);
    const auto* current = canReuse && previous ? FindCurrentCook(compileRequest, *binding, *previous, distanceFields, structuredDefinitionHash) : nullptr;
    if (current)
    {
        outcome.succeeded = true;
        outcome.skipped = true;
        outcome.artifactPath = current->artifactPath;
        outcome.subAssetKey = current->subAssetKey;
        summary.skipped += 1u;
        summary.assets.push_back(std::move(outcome));
        return;
    }

    if (options.assetProgress)
        options.assetProgress(source, CookAssetStage::InputsCaptured);
    if (IsCancelled(options))
    {
        outcome.error = "Asset cooking was cancelled.";
        summary.AddDiagnostic(CookSeverity::Error, "cook-cancelled", outcome.error, source.string());
        ++summary.failed;
        summary.assets.push_back(std::move(outcome));
        return;
    }

    AddCommonDependencies(
        compileResult.dependencies,
        sourceRelative,
        sourceHash,
        metaRelative,
        metaHash,
        metaIsFile,
        typeInfo,
        *binding,
        options.target,
        importerVersion,
        options.maxTextureSize);

    if (assetType == AssetType::ModelScene)
    {
        std::erase_if(compileResult.dependencies, [&](const auto& dependency)
        {
            return dependency.kind == AssetDependencyKind::SourceFileHash &&
                dependency.value == metaRelative;
        });
        compileResult.dependencies.push_back({
            AssetDependencyKind::PostprocessorVersion,
            "nullus-model-import-settings",
            NLS::Core::ComputeModelImportSettingsFingerprint(meta)});
    }

    if (!structuredDefinitionHash.empty())
        compileResult.dependencies.push_back({AssetDependencyKind::PostprocessorVersion,
            std::string(kStructuredDefinitionDependency), structuredDefinitionHash});

    const bool generated = isStructured ? structuredCompiled : binding->compile(compileRequest, compileResult);
    if (generated && !compileResult.pending.sources.empty())
    {
        summary.pending = std::move(compileResult.pending);
        summary.assets.push_back(std::move(outcome));
        return;
    }
    const bool compiled = generated && AppendAssetDependencies(options, database, meta.id, compileResult.references, compileResult.dependencies, compileResult.error) && binding->MergeDependencyHints(options, database, source, meta, compileResult.dependencies, compileResult.error);
    for (const auto& diagnostic : compileResult.diagnostics)
    {
        summary.AddDiagnostic(
            diagnostic.severity,
            diagnostic.code,
            diagnostic.message,
            diagnostic.path);
    }
    if (!compiled)
    {
        summary.AddDiagnostic(
            CookSeverity::Error,
            buildOnly ? "material-function-invalid" : "cook-failed",
            "Asset cooking failed: " + compileResult.error,
            source.string());
        outcome.error = compileResult.error;
        summary.failed += 1u;
        summary.assets.push_back(std::move(outcome));
        return;
    }

    if (buildOnly)
    {
        outcome.succeeded = true;
        ++summary.cooked;
        summary.assets.push_back(std::move(outcome));
        return;
    }

    if (compileResult.artifacts.empty() && !compileResult.incrementalModel)
        AppendPrimaryArtifact(compileRequest, compileResult);

    auto payloads = std::move(compileResult.artifacts);
    ArtifactWriteRequest spriteSiblings;
    spriteSiblings.artifacts = std::move(compileResult.siblingArtifacts);
    spriteSiblings.dependencies = std::move(compileResult.siblingDependencies);
    auto dependencies = std::move(compileResult.dependencies);
    auto primarySubAssetKey = std::move(compileResult.primarySubAssetKey);
    const bool incrementalModel = compileResult.incrementalModel;
    auto modelRemovals = std::move(compileResult.removedSubAssets);
    ArtifactWriteRequest request;
    request.sourceAssetId = meta.id;
    request.importerId = typeInfo.importerId;
    request.importerVersion = importerVersion;
    request.targetPlatform = options.target.artifactPlatform;
    request.primarySubAssetKey = primarySubAssetKey;
    request.dependencies = dependencies;
    request.artifacts = std::move(payloads);
    request.objectIdentities = std::move(compileResult.objectIdentities);
    request.artifacts.insert(request.artifacts.end(),std::make_move_iterator(spriteSiblings.artifacts.begin()),
        std::make_move_iterator(spriteSiblings.artifacts.end()));
    request.dependencies.insert(request.dependencies.end(),spriteSiblings.dependencies.begin(),spriteSiblings.dependencies.end());

    struct SourcePublicationGuard final : NLS::Core::IArtifactWriteCancellation
    {
        std::function<bool()> invalid;
        bool IsCancellationRequested() const override { return invalid(); }
    } sourceGuard;
    sourceGuard.invalid=[&]
    {
        if(IsCancelled(options)) return true;
        if(!binding->captureSource && !incrementalModel) return false;
        if(incrementalModel)
        {
            const auto current=metaIsFile ? AssetMeta::Load(metaPath) : std::optional<AssetMeta>(meta);
            return !current || HashFile(source) != sourceHash || HashMeta(metaPath, meta, metaIsFile) != metaHash || ReadDistanceFieldInputs(*current, options.projectRoot).version != distanceFields.version;
        }
        std::vector<uint8_t> current; std::string readError;
        return !CaptureBoundedSource(source,current,readError) || HashBytes(current)!=sourceHash || HashMeta(metaPath,meta,metaIsFile)!=metaHash;
    };
    // Compilers that read their own source still need to reject a result when
    // that source or its import settings change during the build. Check them
    // at the publication boundaries rather than hashing large model/texture
    // files on every ArtifactWriter cancellation poll.
    const auto uncapturedSourceChanged = [&]
    {
        if (binding->captureSource || incrementalModel)
            return false;
        if (HashFile(source) != sourceHash || HashMeta(metaPath, meta, metaIsFile) != metaHash)
            return true;
        if (assetType != AssetType::ModelScene)
            return false;
        return std::any_of(request.dependencies.begin(), request.dependencies.end(), [&](const auto& dependency)
                           { return dependency.kind == AssetDependencyKind::SourceFileHash && dependency.value != sourceRelative && dependency.value != metaRelative && !SourceDependencyMatches(options, dependency); });
    };
    if (options.assetProgress)
        options.assetProgress(source, CookAssetStage::BeforeArtifactWrite);
    if(sourceGuard.IsCancellationRequested() || uncapturedSourceChanged())
    {
        const std::string message="Asset source/meta revision changed or cooking was cancelled; previous artifacts are retained.";
        summary.AddDiagnostic(CookSeverity::Error,"cook-stale-result",message,source.string());
        outcome.error=message; ++summary.failed; summary.assets.push_back(std::move(outcome)); return;
    }
    ArtifactWriter writer(stagingRoot / meta.id.ToString(), artifactRoot);
    auto writeResult = incrementalModel && previous?
        writer.WriteIncrementalAndCommit(request,*previous,modelRemovals,&sourceGuard):
        writer.WriteAndCommit(request,previous.has_value()?&*previous:nullptr,&sourceGuard);

    if (writeResult.committed && writeResult.diagnostics.empty() && options.assetProgress)
        options.assetProgress(source, CookAssetStage::AfterArtifactWrite);
    if (!writeResult.committed || !writeResult.diagnostics.empty())
    {
        std::string message = "Artifact write failed.";
        for (const auto& diagnostic : writeResult.diagnostics)
        {
            if (!diagnostic.message.empty())
            {
                message = diagnostic.message;
                break;
            }
        }
        summary.AddDiagnostic(CookSeverity::Error, "cook-write-failed", message, source.string());
        outcome.error = message;
        summary.failed += 1u;
        summary.assets.push_back(std::move(outcome));
        return;
    }
    if (sourceGuard.IsCancellationRequested() || uncapturedSourceChanged())
    {
        const std::string message = "Asset source/meta revision changed or cooking was cancelled; previous artifacts are retained.";
        summary.AddDiagnostic(CookSeverity::Error, "cook-stale-result", message, source.string());
        outcome.error = message;
        ++summary.failed;
        summary.assets.push_back(std::move(outcome));
        return;
    }

    if(assetType==AssetType::ModelScene)
        writeResult.manifest.dependencies.push_back({AssetDependencyKind::PostprocessorVersion, "nullus-cook-distance-field", distanceFields.version});
    database.UpsertManifest(writeResult.manifest, sourceRelative, ArtifactRecordStatus::UpToDate);
    outcome.succeeded = true;
    outcome.subAssetKey = primarySubAssetKey;
    for (const auto& subAsset : writeResult.manifest.subAssets)
    {
        if (subAsset.subAssetKey == primarySubAssetKey)
        {
            outcome.artifactPath = subAsset.artifactPath;
            break;
        }
    }
    summary.cooked += 1u;
    summary.assets.push_back(std::move(outcome));
}

} // namespace
size_t CookSummary::ErrorCount() const
{
    return static_cast<size_t>(std::count_if(
        diagnostics.begin(),
        diagnostics.end(),
        [](const CookDiagnostic& diagnostic) { return diagnostic.severity == CookSeverity::Error; }));
}

size_t CookSummary::WarningCount() const
{
    return static_cast<size_t>(std::count_if(
        diagnostics.begin(),
        diagnostics.end(),
        [](const CookDiagnostic& diagnostic) { return diagnostic.severity == CookSeverity::Warning; }));
}

void CookSummary::AddDiagnostic(
    const CookSeverity severity,
    std::string code,
    std::string message,
    std::string path)
{
    diagnostics.push_back({
        severity,
        std::move(code),
        std::move(message),
        std::move(path)});
}

std::string CookSummary::FormatSummary() const
{
    std::ostringstream stream;
    stream << "Cook: total=" << total
           << " cooked=" << cooked
           << " skipped=" << skipped
           << " unsupported=" << unsupported
           << " failed=" << failed << "\n";
    for (const auto& diagnostic : diagnostics)
    {
        const char* severity = diagnostic.severity == CookSeverity::Error ? "error"
            : diagnostic.severity == CookSeverity::Warning ? "warning" : "info";
        stream << "  [" << severity << "] " << diagnostic.code << ": " << diagnostic.message;
        if (!diagnostic.path.empty())
            stream << " (" << diagnostic.path << ")";
        stream << "\n";
    }
    return stream.str();
}

bool AssetCompiler::IsSupportedAssetType(const Core::AssetTypeId& type, const std::filesystem::path& source)
{
    const auto* descriptor = Core::FindAssetTypeDescriptor(type.View());
    return FindSharedImporter(descriptor, source) != nullptr;
}

std::string AssetCompiler::CookRevisionKey(const std::filesystem::path& source)
{
    const auto* importer = FindSharedImporter(ResolveSourceType(source, nullptr), source);
    if (!importer)
        return {};
    return ";cook=" + importer->revision + ";reflection=" + std::to_string(Core::AssetDefinitionSerializer::EncodingRevision);
}

bool AssetCompiler::ArePublishedCookRevisionsCurrent(const Core::ArtifactManifest& manifest, const std::filesystem::path& source)
{
    const auto cooked = std::any_of(manifest.dependencies.begin(), manifest.dependencies.end(), [](const auto& dependency)
                                    { return dependency.kind == AssetDependencyKind::PostprocessorVersion && dependency.value == "nullus-cook"; });
    if (!cooked)
        return true;
    const auto* binding = FindSharedImporter(ResolveSourceType(source, nullptr), source);
    return binding && HasCurrentCookRevisions(manifest, *binding);
}

bool AssetCompiler::AreArtifactBuildInputsCurrent(const Core::ArtifactManifest& manifest, const Core::ImportedAssetDB& database)
{
    CookOptions options;
    options.target.artifactPlatform = manifest.targetPlatform;
    const auto current = [&](const auto& inputs)
    {
        return std::all_of(inputs.begin(), inputs.end(), [&](const auto& input)
                           { return input.kind != AssetDependencyKind::ArtifactBuildInput || ArtifactBuildDependencyMatches(options, &database, input, false); });
    };
    if (!current(manifest.dependencies))
        return false;
    return std::all_of(manifest.subAssets.begin(), manifest.subAssets.end(), [&](const auto& artifact)
                       { return artifact.dependencies && current(*artifact.dependencies); });
}

int AssetCompiler::GetCookPriority(const Core::AssetTypeId& type, const std::filesystem::path& source)
{
    const auto* descriptor = Core::FindAssetTypeDescriptor(type.View());
    return ResolveImportOrder(descriptor, source);
}

std::optional<bool> AssetCompiler::AreCookedInputsCurrent(
    const CookOptions& options,
    const std::filesystem::path& source,
    const AssetMeta& meta,
    const ArtifactManifest& manifest,
    const ImportedAssetDB* database,
    const bool ignoreDistanceFields,
    const bool requireArtifactFiles,
    const std::unordered_map<std::filesystem::path, std::string>* scannedHashes)
{
    if (!manifest.HasCompleteArtifactDependencies())
        return false;
    if (std::none_of(manifest.dependencies.begin(), manifest.dependencies.end(), [](const auto& dependency)
        {
            return dependency.kind == AssetDependencyKind::PostprocessorVersion &&
                dependency.value == "nullus-cook";
        }))
        return std::nullopt;

    const auto* descriptor = ResolveSourceType(source, &meta);
    const auto* binding = FindSharedImporter(descriptor, source);
    if (!binding || !HasCurrentCookRevisions(manifest, *binding))
        return false;

    std::string structuredDefinitionHash;
    if (binding->compile == CompileStructured)
    {
        CanonicalAssetResult result;
        if (!EncodeStructuredDefinition(options, source, meta, *descriptor, result))
            return false;
        structuredDefinitionHash = HashBytes(result.payload);
    }

    const auto metaPath = Core::GetAssetMetaPath(source);
    const bool metaIsFile = std::none_of(manifest.dependencies.begin(), manifest.dependencies.end(), [](const auto& dependency)
    {
        return dependency.kind == AssetDependencyKind::PostprocessorVersion && dependency.value == "nullus-virtual-meta";
    });
    const auto importerVersion = (std::max)({meta.importerVersion, descriptor->importerVersion, binding->importerVersion});
    const auto resolved = ResolveCookRoots(options);
    const auto distanceFields = descriptor->type == AssetType::ModelScene && !ignoreDistanceFields ?
                                    ReadDistanceFieldInputs(meta, resolved.projectRoot) :
                                    DistanceFieldInputs{};
    return CheckCookInputs(
               manifest,
               resolved,
               NormalizeCookInputPath(resolved.projectRoot, source).generic_string(),
               ValidationHash(source, scannedHashes),
               NormalizeCookInputPath(resolved.projectRoot, metaPath).generic_string(),
               HashMeta(metaPath, meta, metaIsFile),
               importerVersion,
               *descriptor,
               *binding,
               meta,
               distanceFields,
               structuredDefinitionHash,
               database,
               requireArtifactFiles,
               scannedHashes)
           == CookMatch::Current;
}

bool AssetCompiler::ValidatePublicationInputs(
    const CookOptions& options, const std::filesystem::path& source,
    const CookAssetOutcome& outcome, ImportedAssetDB& database, std::string& error)
{
    const auto metaPath = Core::GetAssetMetaPath(source);
    if (!outcome.succeeded || outcome.sourceContentHash.empty() ||
        HashFile(source) != outcome.sourceContentHash)
    {
        error = "Asset source changed before ArtifactDB commit: " + source.generic_string();
        return false;
    }
    std::optional<AssetMeta> currentMeta;
    if (outcome.metaIsFile)
    {
        if (outcome.metaContentHash.empty() || HashFile(metaPath) != outcome.metaContentHash)
        {
            error = "Asset metadata changed before ArtifactDB commit: " + metaPath.generic_string();
            return false;
        }
        currentMeta = AssetMeta::Load(metaPath);
    }
    else
    {
        std::error_code fileError;
        if (const auto metaFileExists = NLS::Core::FilesystemQuery::Exists(metaPath);
        metaFileExists.value ||
            (!metaFileExists.Ok() && metaFileExists.error != NLS::Core::kFileSystemErrorNotFound))
        {
            error = "Asset metadata appeared or became inaccessible before ArtifactDB commit: " + metaPath.generic_string();
            return false;
        }
        currentMeta = outcome.inputMeta;
    }
    if (!currentMeta || *currentMeta != outcome.inputMeta)
    {
        error = "Asset metadata changed before ArtifactDB commit: " + source.generic_string();
        return false;
    }
    if (outcome.subAssetKey.empty())
    {
        error.clear();
        return true;
    }
    const auto manifest = database.BuildManifestForSource(currentMeta->id, options.target.artifactPlatform);
    if (!manifest || !manifest->FindPrimaryArtifact())
    {
        error = "Compiled asset manifest is absent before ArtifactDB commit: " + source.generic_string();
        return false;
    }
    if (manifest->importerId.starts_with("plugin:"))
    {
        auto probe = options;
        probe.force = false;
        probe.cancel = nullptr;
        probe.progress = {};
        probe.assetProgress = {};
        // The cache-only probe verifies the plugin identity and all declared
        // source/build inputs against this same in-memory database.
        const auto current = TryCookPluginAsset(probe, source, *currentMeta, database, true);
        if (!current || !current->succeeded || !current->skipped)
        {
            error = current && !current->error.empty() ? current->error : "Plugin import inputs changed before ArtifactDB commit.";
            return false;
        }
    }
    else
    {
        const auto current = AreCookedInputsCurrent(options, source, *currentMeta, *manifest, &database);
        if (current && !*current)
        {
            error = "Asset build inputs changed before ArtifactDB commit: " + source.generic_string();
            return false;
        }
        if (!current)
        {
            // Native editor writes predate the shared compiler. They still
            // carry source and build dependencies in the same manifest.
            const auto resolved = ResolveCookRoots(options);
            const auto sourceRelative = NormalizeCookInputPath(resolved.projectRoot, source).lexically_normal().generic_string();
            const auto metaRelative = NormalizeCookInputPath(resolved.projectRoot, metaPath).lexically_normal().generic_string();
            for (const auto* record : CollectManifestDependencies(*manifest))
            {
                const auto& dependency = *record;
                const auto path = std::filesystem::path(dependency.value).lexically_normal().generic_string();
                if (dependency.kind == AssetDependencyKind::SourceFileHash && path != sourceRelative && path != metaRelative &&
                    !SourceDependencyMatches(resolved, dependency))
                {
                    error = "Asset source dependency changed before ArtifactDB commit: " + dependency.value;
                    return false;
                }
                if (dependency.kind == AssetDependencyKind::ArtifactBuildInput &&
                    !ArtifactBuildDependencyMatches(resolved, &database, dependency))
                {
                    error = "Asset build dependency changed before ArtifactDB commit: " + dependency.value;
                    return false;
                }
                if (dependency.kind == AssetDependencyKind::PathToGuidMapping && path != metaRelative)
                {
                    const auto expected = Guid::TryParse(dependency.hashOrVersion);
                    if (expected && ResolveReferencePath(resolved, dependency.value) != expected)
                    {
                        error = "Asset path mapping changed before ArtifactDB commit: " + dependency.value;
                        return false;
                    }
                }
            }
        }
    }
    error.clear();
    return true;
}

CookSummary AssetCompiler::CookAsset(
    const CookOptions& options,
    const std::filesystem::path& source,
    const AssetMeta& meta,
    ImportedAssetDB& database,
    const bool metaIsFile)
{
    EnsureBuiltinAssetModulesInitialized();
    CookSummary summary;
    summary.total = 1u;
    if (IsCancelled(options))
    {
        summary.AddDiagnostic(CookSeverity::Error, "cook-cancelled", "Cooking was cancelled.");
        summary.failed = 1u;
        return summary;
    }
    CookSource(ResolveCookRoots(options), source, meta, database, summary, metaIsFile);
    return summary;
}

std::optional<std::string> AssetCompiler::FindUpToDatePrimaryArtifact(
    const std::filesystem::path& artifactDatabasePath,
    const AssetId assetId,
    const std::string& targetPlatform)
{
    ImportedAssetDB database;
    if (!database.Load(artifactDatabasePath))
        return std::nullopt;
    if (const auto manifest=database.BuildManifestForSource(assetId,targetPlatform); manifest && !IsPluginImporterManifestCurrent(*manifest)) return std::nullopt;
    for (const auto* record : database.FindBySource(assetId))
    {
        if (record != nullptr &&
            record->targetPlatform == targetPlatform &&
            record->status == ArtifactRecordStatus::UpToDate &&
            record->primarySubAssetKey == record->subAssetKey &&
            !record->artifactPath.empty())
        {
            return record->artifactPath;
        }
    }
    return std::nullopt;
}

CookSummary AssetCompiler::CookProject(const CookOptions& options)
{
    std::vector<std::filesystem::path> assets;
    std::error_code error;
    const auto filter = ToLower(options.pathFilter);
    if (std::filesystem::is_directory(options.assetsRoot, error))
    {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(options.assetsRoot, error))
        {
            if (error)
                break;
            if (!entry.is_regular_file())
                continue;
            const auto extension = ToLower(entry.path().extension().string());
            if (extension == ".meta")
                continue;
            if (!filter.empty() &&
                ToLower(entry.path().generic_string()).find(filter) == std::string::npos)
            {
                continue;
            }
            assets.push_back(entry.path());
        }
    }
    std::sort(assets.begin(), assets.end());
    return CookAssets(options, assets);
}

CookSummary AssetCompiler::CookAssets(
    const CookOptions& options,
    const std::vector<std::filesystem::path>& assetPaths)
{
    EnsureBuiltinAssetModulesInitialized();
    CookSummary summary;
    summary.total = assetPaths.size();

    if (options.projectRoot.empty() || options.assetsRoot.empty())
    {
        summary.AddDiagnostic(CookSeverity::Error, "cook-invalid-options", "Cook requires a project and Assets root.");
        summary.failed = 1u;
        return summary;
    }
    if (options.artifactDatabasePath.empty())
    {
        summary.AddDiagnostic(CookSeverity::Error, "cook-invalid-options", "Cook requires an ArtifactDB path.");
        summary.failed = 1u;
        return summary;
    }

    const auto resolvedOptions = ResolveCookRoots(options);
    // Both results were overwritten before anything read them; the error_code was here only for the
    // non-throwing overload, so the outcome is dropped and reported where the cook actually fails.
    (void)NLS::Core::GetFileSystem().CreatePath(resolvedOptions.artifactRoot.string(), nullptr);
    (void)NLS::Core::GetFileSystem().CreatePath(resolvedOptions.stagingRoot.string(), nullptr);

    ImportedAssetDB database;
    if (!database.Load(options.artifactDatabasePath))
    {
        std::error_code existsError;
        if (const auto artifactDatabaseExists =
            NLS::Core::FilesystemQuery::Exists(options.artifactDatabasePath / "data.mdb");
        artifactDatabaseExists.value ||
            (!artifactDatabaseExists.Ok() &&
                artifactDatabaseExists.error != NLS::Core::kFileSystemErrorNotFound))
        {
            summary.AddDiagnostic(CookSeverity::Error, "cook-database-load",
                "ArtifactDB could not be loaded: " + database.GetLastError(), options.artifactDatabasePath.string());
            summary.failed = 1u;
            return summary;
        }
        // A fresh project has no database yet; the first bake creates it.
        summary.AddDiagnostic(
            CookSeverity::Info,
            "cook-database-created",
            "ArtifactDB did not exist and will be created.",
            options.artifactDatabasePath.string());
    }

    size_t completed = 0u;
    // Cache the priority once per source. The comparator does no file IO.
    std::vector<std::pair<int, std::filesystem::path>> ranked;
    ranked.reserve(assetPaths.size());
    for (const auto& path : assetPaths)
    {
        const auto meta = AssetMeta::Load(Core::GetAssetMetaPath(path));
        const auto* descriptor = ResolveSourceType(path, meta ? &*meta : nullptr);
        ranked.emplace_back(ResolveImportOrder(descriptor, path), path);
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& lhs, const auto& rhs)
    {
        return lhs.first < rhs.first;
    });
    std::vector<std::filesystem::path> ordered;
    ordered.reserve(ranked.size());
    for (auto& item : ranked)
        ordered.push_back(std::move(item.second));

    if (!OrderECSInputs(ordered, summary, resolvedOptions))
        return summary;

    for (const auto& source : ordered)
    {
        if (IsCancelled(options))
        {
            summary.AddDiagnostic(CookSeverity::Error, "cook-cancelled", "Cooking was cancelled.");
            summary.failed += 1u;
            break;
        }
        ++completed;
        if (options.progress)
        {
            options.progress(
                NormalizeCookInputPath(options.projectRoot, source).generic_string(),
                completed,
                summary.total);
        }

        CookAssetOutcome outcome;
        outcome.assetPath = NormalizeCookInputPath(options.projectRoot, source).generic_string();

        const auto metaPath = NLS::Core::GetAssetMetaPath(source);
        // The old code never examined this error_code: it only wanted the non-throwing form.
        if (!NLS::Core::FilesystemQuery::IsRegularFile(metaPath).value)
        {
            summary.AddDiagnostic(
                CookSeverity::Warning,
                "cook-meta-missing",
                "Source asset has no .meta sidecar and cannot be cooked.",
                source.string());
            outcome.unsupported = true;
            summary.unsupported += 1u;
            summary.assets.push_back(std::move(outcome));
            continue;
        }

        const auto meta = AssetMeta::Load(metaPath);
        if (!meta.has_value() || !meta->id.IsValid())
        {
            summary.AddDiagnostic(
                CookSeverity::Error,
                "cook-meta-invalid",
                "The .meta sidecar is invalid.",
                metaPath.string());
            outcome.error = "invalid meta";
            summary.failed += 1u;
            summary.assets.push_back(std::move(outcome));
            continue;
        }

        CookSource(resolvedOptions, source, *meta, database, summary);
    }

    // `diagnostics` keeps the platform message the old code reported; the enum decides which branch runs, and
    // absence (NotFound) is a normal answer rather than a failure.
    std::string databaseDiagnostics;
    const NLS::Core::StatusResult databaseExists =
        NLS::Core::FilesystemQuery::Exists(options.artifactDatabasePath / "data.mdb", &databaseDiagnostics);
    if (!databaseExists.Ok() && databaseExists.error != NLS::Core::kFileSystemErrorNotFound)
    {
        summary.AddDiagnostic(CookSeverity::Error, "cook-database-load",
            "ArtifactDB state could not be checked: " + databaseDiagnostics, options.artifactDatabasePath.string());
        ++summary.failed;
        return summary;
    }
    const auto validateInputs = [&](std::string& error)
    {
        if (IsCancelled(options))
        {
            error = "Cooking was cancelled before ArtifactDB commit.";
            return false;
        }
        for (const auto& outcome : summary.assets)
        {
            if (!outcome.succeeded)
                continue;
            const auto source = (resolvedOptions.projectRoot / outcome.assetPath).lexically_normal();
            if (!ValidatePublicationInputs(resolvedOptions, source, outcome, database, error))
                return false;
        }
        return true;
    };
    if (summary.cooked == 0u && databaseExists.value)
    {
        if (summary.skipped != 0u)
        {
            std::string validationError;
            if (!database.IsSnapshotCurrent(options.artifactDatabasePath))
                validationError = "ArtifactDB changed while cached cook results were being checked; retry the cook.";
            else if (!validateInputs(validationError))
            {
                summary.AddDiagnostic(CookSeverity::Error, IsCancelled(options) ? "cook-cancelled" : "cook-stale-result",
                    validationError, options.artifactDatabasePath.string());
                ++summary.failed;
                return summary;
            }
            else if (!database.IsSnapshotCurrent(options.artifactDatabasePath))
                validationError = "ArtifactDB changed while cached cook results were being checked; retry the cook.";
            if (!validationError.empty())
            {
                summary.AddDiagnostic(CookSeverity::Error, "cook-database-conflict",
                    validationError, options.artifactDatabasePath.string());
                ++summary.failed;
            }
        }
        return summary;
    }
    if (!database.SaveUpsertsIfUnchanged(options.artifactDatabasePath, validateInputs))
    {
        const auto status = database.GetLastSaveStatus();
        const auto code = IsCancelled(options) ? "cook-cancelled" :
            status == Core::ArtifactDatabaseSaveStatus::Conflict ? "cook-database-conflict" :
            status == Core::ArtifactDatabaseSaveStatus::ValidationFailed ? "cook-stale-result" : "cook-database-save";
        summary.AddDiagnostic(
            CookSeverity::Error,
            code,
            "ArtifactDB could not be saved after cooking: " + database.GetLastError(),
            options.artifactDatabasePath.string());
        summary.failed += 1u;
    }

    return summary;
}
} // namespace NLS::Cook
