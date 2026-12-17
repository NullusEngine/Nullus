#include "PluginImporterAdapter.h"
#include "Core/Filesystem/FileSystem.h"

#include "Filesystem/FileSystemQuery.h"
#include "Assets/AssetReference.h"
#include "Core/Modules/ExtensionRequests.h"
#include "Core/ServiceLocator.h"
#include "Core/Assets/ContentHash.h"
#include "Core/Assets/ArtifactWriter.h"
#include "Core/Assets/SerializedFile.h"
#include "Core/Assets/PluginAssetPath.h"
#include "Guid.h"
#include <fstream>
#include <set>
#include <algorithm>
#include <tuple>

namespace NLS::Cook
{
namespace
{
using namespace Core;
using namespace Core;
using Json=nlohmann::json;
std::string Utf8(const std::filesystem::path& path)
{ const auto value=path.generic_u8string(); return {reinterpret_cast<const char*>(value.data()),value.size()}; }
std::string Digest(const std::string& text)
{ return ToHexString(ComputeSha256(reinterpret_cast<const uint8_t*>(text.data()),text.size())); }
std::filesystem::path ArtifactFile(const std::filesystem::path& root,const std::string& stored)
{
    constexpr std::string_view prefix="Library/Artifacts/";
    const auto relative=std::filesystem::u8path(stored.rfind(prefix,0)==0 ? stored.substr(prefix.size()) :
        stored.rfind("Artifacts/",0)==0 ? stored.substr(std::string_view("Artifacts/").size()) : stored);
    if (relative.is_absolute() || relative.has_root_name()) throw std::runtime_error("plugin artifact path is not portable");
    for (const auto& part : relative) if (part=="..") throw std::runtime_error("plugin artifact path escapes storage");
    return root/relative;
}
std::string ProducerSignature(const RequestExtensionDescription& producer)
{
#ifdef _MSC_FULL_VER
    const std::string compiler="msvc:"+std::to_string(_MSC_FULL_VER);
#else
    const std::string compiler=__VERSION__;
#endif
    return Digest(producer.implementationFingerprint+"\n"+producer.options.dump()+"\n"+compiler+"\nplugin-import-adapter-1");
}
std::filesystem::path ResolveOutput(const std::filesystem::path& root,const std::string& relative)
{
    const auto path=std::filesystem::u8path(relative);
    if (path.empty() || path.is_absolute() || path.has_root_name()) throw std::runtime_error("importer output must be a relative workspace file");
    const auto resolved=std::filesystem::weakly_canonical(root/path), canonical=std::filesystem::canonical(root);
    const auto inside=resolved.lexically_relative(canonical);
    if (inside.empty() || inside.is_absolute() || *inside.begin()==".." || std::filesystem::is_symlink(root/path))
        throw std::runtime_error("importer output escapes its workspace");
    return resolved;
}
}
bool IsPluginImporterManifestCurrent(const Core::ArtifactManifest& manifest)
{
    if (manifest.importerId.rfind("plugin:",0)!=0) return true;
    if (!Core::ServiceLocator::Contains<ExtensionRequests>()) return false;
    auto& requests=Core::ServiceLocator::Get<ExtensionRequests>();
    for (const auto& producer : requests.Descriptions("asset.importer")) if (manifest.importerId=="plugin:"+producer.id)
        return requests.IsCurrent(producer) && manifest.importerVersion==producer.options.at("version").get<uint32_t>() &&
            std::any_of(manifest.dependencies.begin(),manifest.dependencies.end(),[&](const auto& dependency) {
                return dependency.kind==AssetDependencyKind::PostprocessorVersion && dependency.value=="plugin-importer:"+producer.id && dependency.hashOrVersion==ProducerSignature(producer);
            });
    return false;
}
std::optional<CookAssetOutcome> TryCookPluginAsset(const CookOptions& options, const std::filesystem::path& source,
                                                   const Core::AssetMeta& meta, Core::ImportedAssetDB& database, bool cacheOnly)
{
    using namespace Core;
    const auto previous=database.BuildManifestForSource(meta.id,options.target.artifactPlatform);
    ExtensionRequests* requests=Core::ServiceLocator::Contains<ExtensionRequests>() ? &Core::ServiceLocator::Get<ExtensionRequests>() : nullptr;
    auto producer=requests ? requests->ImporterFor(source) : std::optional<RequestExtensionDescription>{};
    const auto selected=meta.importerId.rfind("plugin:",0)==0 ? meta.importerId :
        previous && previous->importerId.rfind("plugin:",0)==0 ? previous->importerId : std::string{};
    if (!producer && selected.empty()) return {};
    CookAssetOutcome outcome; outcome.assetPath=Utf8(source.lexically_relative(options.projectRoot));
    try
    {
        if (!producer || (!selected.empty() && selected!="plugin:"+producer->id)) throw std::runtime_error("required plugin importer is missing or disabled: "+selected);
        if (!requests->IsCurrent(*producer)) throw std::runtime_error("plugin importer metadata expired; retry after the lifecycle boundary");
        if (const auto bound=requests->ProjectRoot(); !bound.empty())
        {
            auto root=std::filesystem::weakly_canonical(options.projectRoot); bool matches=false;
            for (; !root.empty();root=root.parent_path())
            {
                if (std::filesystem::equivalent(root,bound)) { matches=true; break; }
                if (root==root.parent_path()) break;
            }
            if (!matches && Core::ServiceLocator::Contains<PluginContentRoots>())
                for (const auto& mount : Core::ServiceLocator::Get<PluginContentRoots>().roots)
                {
                    const auto relative=std::filesystem::weakly_canonical(source).lexically_relative(std::filesystem::weakly_canonical(mount.physicalPath));
                    const auto base=std::filesystem::weakly_canonical(mount.physicalPath).lexically_relative(std::filesystem::weakly_canonical(options.projectRoot));
                    if (!relative.empty() && !relative.is_absolute() && *relative.begin()!=".." &&
                        !base.empty() && !base.is_absolute() && *base.begin()!="..") { matches=true; break; }
                }
            if (!matches) throw std::runtime_error("plugin importer belongs to another project; use its own tool host");
        }
        if (AssetTypeFromString(producer->options.at("assetType").get<std::string>())==AssetType::Unknown)
            throw std::runtime_error("plugin importer declares an unknown runtime asset type");
        const auto metaFingerprint=[&] {
            const auto path=GetAssetMetaPath(source);
            return NLS::Core::FilesystemQuery::IsRegularFile(path).value ? HashContentFile(path) : Digest(Json{{"guid",meta.id.ToString()},
                {"importer",meta.importerId},{"version",meta.importerVersion},{"type",ToString(meta.assetType)},{"settings",meta.settings}}.dump());
        };
        const bool hasMeta=NLS::Core::FilesystemQuery::IsRegularFile(GetAssetMetaPath(source)).value;
        const auto sourceHash=HashContentFile(source), metaHash=metaFingerprint();
        outcome.inputMeta=meta; outcome.sourceContentHash=sourceHash; outcome.metaContentHash=metaHash; outcome.metaIsFile=hasMeta;
        Json target{{"platform",options.target.platform},{"architecture",options.target.architecture},{"graphicsBackend",options.target.graphicsBackend},
            {"artifactPlatform",options.target.artifactPlatform},{"shaderTarget",options.target.shaderTarget},
            {"textureFormatPolicy",options.target.textureFormatPolicy},{"maxTextureSize",options.maxTextureSize}};
        const auto signature=ProducerSignature(*producer);
        const auto key=Digest(Json{{"source",sourceHash},{"meta",metaHash},{"settings",meta.settings},{"target",target},{"producer",signature}}.dump());
        const auto dependenciesCurrent=[&](const ArtifactManifest& manifest) {
            std::set<std::tuple<AssetDependencyKind, std::string_view, std::string_view>> seen;
            const auto recordsCurrent = [&](const auto& records)
            {
                for (const auto& dependency : records)
                {
                    if (!seen.emplace(dependency.kind, dependency.value, dependency.hashOrVersion).second)
                        continue;
                    if (dependency.kind==AssetDependencyKind::SourceFileHash)
                    {
                        const auto file=ResolveOutput(options.projectRoot,dependency.value);
                        if (!NLS::Core::FilesystemQuery::IsRegularFile(file).value || HashContentFile(file)!=dependency.hashOrVersion) return false;
                    }
                    if (dependency.kind == AssetDependencyKind::ArtifactBuildInput)
                    {
                        const auto reference = AssetReference::Parse(dependency.value);
                        const auto guid = Guid::TryParse(reference.guid);
                        if (!guid)
                            return false;
                        const auto* artifact = database.Find(AssetId(*guid), reference.subAssetKey, options.target.artifactPlatform);
                        if (!artifact || artifact->status != ArtifactRecordStatus::UpToDate ||
                            artifact->contentHash != dependency.hashOrVersion)
                            return false;
                    }
                }
                return true;
            };
            if (!recordsCurrent(manifest.dependencies)) return false;
            for (const auto& artifact : manifest.subAssets)
                if (!artifact.dependencies || !recordsCurrent(*artifact.dependencies)) return false;
            return true;
        };
        const auto artifactRoot=options.artifactRoot.empty() ? options.projectRoot/"Library/Artifacts" : options.artifactRoot;
        std::string cacheError;
        if (options.force) cacheError="plugin import explicitly forced";
        else if (!previous || !previous->FindPrimaryArtifact()) cacheError="plugin import manifest is missing";
        else if (!previous->HasCompleteArtifactDependencies()) cacheError="plugin artifact dependencies require reimport";
        else if (!IsPluginImporterManifestCurrent(*previous)) cacheError="plugin importer implementation changed";
        else if (!dependenciesCurrent(*previous) || std::any_of(previous->dependencies.begin(), previous->dependencies.end(),
            [](const auto& dependency) { return dependency.kind == AssetDependencyKind::ImportedArtifact && dependency.hashOrVersion.starts_with("sha256:"); }))
            cacheError="plugin import dependency changed";
        else if (!std::any_of(previous->dependencies.begin(),previous->dependencies.end(),[&](const auto& dependency) {
                return dependency.kind==AssetDependencyKind::PostprocessorVersion && dependency.value=="plugin-import-inputs" && dependency.hashOrVersion==key;
            })) cacheError="plugin source, metadata, settings or target fingerprint changed";
        else if (!std::all_of(previous->subAssets.begin(),previous->subAssets.end(),[&](const auto& artifact) {
                const auto path=ArtifactFile(artifactRoot,artifact.artifactPath);
                return NLS::Core::FilesystemQuery::IsRegularFile(path).value && "sha256:"+BuildArtifactStorageFileNameFromFile(path)==artifact.contentHash;
            })) cacheError="plugin artifact file is missing or damaged";
        if (cacheError.empty())
        {
            const auto* primary=previous->FindPrimaryArtifact(); if (!primary) throw std::runtime_error("cached importer manifest has no primary artifact");
            outcome.succeeded=outcome.skipped=true; outcome.subAssetKey=primary->subAssetKey; outcome.artifactPath=primary->artifactPath; return outcome;
        }
        if (cacheOnly) { outcome.error=std::move(cacheError); return outcome; }
        if (options.assetProgress) options.assetProgress(source, CookAssetStage::InputsCaptured);
        if (options.cancel && options.cancel->load()) throw std::runtime_error("plugin import was cancelled");
        const auto project = requests->ProjectRoot();
        const auto stagingRoot = options.target.graphicsBackend == "editor" && !project.empty()
            ? project / "Library/ArtifactStaging/Plugins"
            : (options.stagingRoot.empty() ? options.projectRoot / "Library/ArtifactStaging/Cook" : options.stagingRoot);
        const auto workspace=stagingRoot/"PluginImports"/Guid::New().ToString(); std::filesystem::create_directories(workspace);
        struct Workspace { std::filesystem::path root; ~Workspace() { (void)NLS::Core::GetFileSystem().Delete(root.string(), /*recurse=*/true); } } cleanup{workspace};
        Json input{{"schemaVersion",1},{"operation","dependencies"},{"sourcePath",Utf8(source)},{"projectRoot",Utf8(options.projectRoot)},
            {"sourceGuid",meta.id.ToString()},{"outputDirectory",Utf8(workspace)},{"settings",meta.settings},{"target",target}};
        const auto scanned=requests->Invoke(*producer,12,input,options.cancel);
        std::vector<AssetDependencyRecord> declared;
        Json dependencyInputs=Json::array();
        for (const auto& relative : scanned.value("files",std::vector<std::string>{}))
        {
            if (declared.size()>=4096) throw std::runtime_error("plugin import dependency count limit exceeded");
            const auto file=ResolveOutput(options.projectRoot,relative);
            const auto hash=HashContentFile(file);
            declared.push_back({AssetDependencyKind::SourceFileHash,Utf8(file.lexically_relative(std::filesystem::canonical(options.projectRoot))),hash});
            dependencyInputs.push_back({{"path",Utf8(file)},{"hash",hash}});
        }
        for (const auto& guidText : scanned.value("assets",std::vector<std::string>{}))
        {
            const auto guid=Guid::TryParse(guidText); if (!guid || !guid->IsValid() || declared.size()>=4096) throw std::runtime_error("invalid plugin asset dependency");
            declared.push_back({AssetDependencyKind::SourceAssetGuid,guid->ToString(),{}});
        }
        for (const auto& guidText : scanned.value("artifacts",std::vector<std::string>{}))
        {
            const auto guid=Guid::TryParse(guidText); if (!guid || declared.size()>=4096) throw std::runtime_error("invalid plugin artifact dependency");
            const auto imported=database.BuildManifestForSource(AssetId(*guid),options.target.artifactPlatform);
            if (!imported || !imported->FindPrimaryArtifact()) throw std::runtime_error("plugin dependency artifact must be cooked first: "+guidText);
            const auto* artifact=imported->FindPrimaryArtifact();
            AddAssetReferenceDependency(declared, AssetId(*guid), artifact->subAssetKey, artifact->contentHash);
            dependencyInputs.push_back({{"guid",guid->ToString()},{"path",Utf8(ArtifactFile(artifactRoot,artifact->artifactPath))},{"hash",artifact->contentHash}});
        }
        input["operation"]="import"; input["dependencies"]=std::move(dependencyInputs);
        const auto response=requests->Invoke(*producer,12,input,options.cancel);
        const auto& artifacts=response.at("artifacts");
        if (!artifacts.is_array() || artifacts.empty() || artifacts.size()>1024) throw std::runtime_error("invalid plugin artifact set");
        ArtifactWriteRequest write; write.sourceAssetId=meta.id; write.importerId="plugin:"+producer->id;
        write.importerVersion=producer->options.at("version").get<uint32_t>(); write.targetPlatform=options.target.artifactPlatform;
        write.primarySubAssetKey=response.at("primarySubAssetKey").get<std::string>();
        write.dependencies={{AssetDependencyKind::SourceFileHash,outcome.assetPath,sourceHash},
            {hasMeta ? AssetDependencyKind::SourceFileHash : AssetDependencyKind::PostprocessorVersion,
                hasMeta ? Utf8(GetAssetMetaPath(source).lexically_relative(options.projectRoot)) : "plugin-virtual-meta",metaHash},
            {AssetDependencyKind::PostprocessorVersion,"plugin-importer:"+producer->id,signature},
            {AssetDependencyKind::PostprocessorVersion,"plugin-import-inputs",key}};
        write.dependencies.insert(write.dependencies.end(),declared.begin(),declared.end());
        if (const auto dot=producer->ownerModule.find_last_of('.'); dot!=std::string::npos && producer->implementationFingerprint.size()>=64)
            write.dependencies.push_back({AssetDependencyKind::PostprocessorVersion,"plugin-package:"+producer->ownerModule.substr(0,dot),producer->implementationFingerprint.substr(0,64)});
        uint64_t bytes=0; std::set<std::string> keys;
        for (const auto& item : artifacts)
        {
            ArtifactPayload payload; payload.subAssetKey=item.at("subAssetKey").get<std::string>();
            if (payload.subAssetKey.empty() || !keys.insert(payload.subAssetKey).second) throw std::runtime_error("invalid or duplicate plugin subasset key");
            payload.artifactType=ArtifactTypeFromName(item.at("artifactType").get<std::string>());
            if (payload.artifactType==ArtifactType::Unknown) throw std::runtime_error("unknown plugin artifact type");
            payload.loaderId=item.value("loaderId",std::string{}); payload.displayName=item.value("displayName",Utf8(source.stem()));
            payload.relativePath=source.stem();
            if (item.contains("text")) { const auto text=item.at("text").get<std::string>(); payload.payload.assign(text.begin(),text.end()); }
            else
            {
                const auto file=ResolveOutput(workspace,item.at("file").get<std::string>()); const auto size=std::filesystem::file_size(file);
                if (size>UINT64_C(1024)*1024*1024 || bytes>UINT64_C(2)*1024*1024*1024-size) throw std::runtime_error("plugin artifact output byte limit exceeded");
                payload.payload.resize(static_cast<size_t>(size)); std::ifstream input(file,std::ios::binary);
                if (size && !input.read(reinterpret_cast<char*>(payload.payload.data()),static_cast<std::streamsize>(size))) throw std::runtime_error("plugin artifact is unreadable");
            }
            bytes+=payload.payload.size(); write.artifacts.push_back(std::move(payload));
        }
        if (!keys.count(write.primarySubAssetKey)) throw std::runtime_error("plugin primary artifact is absent");
        struct Current final : IArtifactWriteCancellation
        {
            std::function<bool()> check; bool IsCancellationRequested() const override { return !check(); }
        } current;
        current.check=[&] {
            ArtifactManifest currentInputs;
            currentInputs.sourceAssetId=meta.id;
            currentInputs.importerId=write.importerId;
            currentInputs.importerVersion=write.importerVersion;
            currentInputs.targetPlatform=write.targetPlatform;
            currentInputs.primarySubAssetKey=write.primarySubAssetKey;
            currentInputs.dependencies.assign(write.dependencies.begin(), write.dependencies.end());
            return (!options.cancel || !options.cancel->load()) && requests->IsCurrent(*producer) &&
            HashContentFile(source)==sourceHash && metaFingerprint()==metaHash &&
            dependenciesCurrent(currentInputs);
        };
        if (options.assetProgress) options.assetProgress(source, CookAssetStage::BeforeArtifactWrite);
        if (current.IsCancellationRequested()) throw std::runtime_error("plugin import inputs changed or were cancelled");
        ArtifactWriter writer(stagingRoot/meta.id.ToString(),artifactRoot);
        auto result=writer.WriteAndCommit(write,previous ? &*previous : nullptr,&current);
        if (result.committed && options.assetProgress) options.assetProgress(source, CookAssetStage::AfterArtifactWrite);
        if (!result.committed || current.IsCancellationRequested()) throw std::runtime_error("plugin artifact publication failed or became stale"+
            (result.diagnostics.empty() ? std::string{} : ": "+result.diagnostics.front().message));
        for (auto& artifact : result.manifest.subAssets)
        {
            artifact.artifactPath=TryMakePortableContentArtifactPath(artifact.artifactPath);
            if (artifact.artifactPath.empty()) throw std::runtime_error("plugin writer returned a non-content-addressed artifact path");
        }
        database.UpsertManifest(result.manifest,outcome.assetPath,ArtifactRecordStatus::UpToDate);
        const auto* primary=result.manifest.FindPrimaryArtifact(); if (!primary) throw std::runtime_error("plugin artifact writer omitted primary output");
        outcome.succeeded=true; outcome.subAssetKey=primary->subAssetKey; outcome.artifactPath=primary->artifactPath;
    }
    catch (const std::exception& error) { outcome.error=error.what(); }
    return outcome;
}
}
