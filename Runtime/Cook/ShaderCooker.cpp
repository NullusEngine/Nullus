#include "ShaderCooker.h"
#include "CookInputPath.h"

#include "MaterialCompiler/MaterialShaderCompiler.h"
#include "MaterialCompiler/MaterialGraph.h"

#include "Assets/ArtifactManifest.h"
#include "Assets/AssetMeta.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/ShaderCompiler/ShaderCompilationTypes.h"
#include "Rendering/ShaderLab/ShaderLabParser.h"
#include "Rendering/ShaderLab/ShaderLabVariant.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>

namespace NLS::Cook
{
ShaderCookTarget ResolveShaderCookTarget(std::string_view target)
{
    using Render::ShaderTargetPlatform;
#if defined(__APPLE__)
    if (target == "editor")
        target = "metal";
#endif
    // The Metal backend translates SPIR-V to MSL when creating a shader.
    if (target == "metal" || target == "spirv")
        return {ShaderTargetPlatform::SPIRV, "spirv"};
    if (target == "glsl")
        return {ShaderTargetPlatform::GLSL, "glsl"};
    return {ShaderTargetPlatform::DXIL, std::string(target)};
}

namespace
{
std::string SanitizePassKey(std::string value)
{
    if (value.empty())
        value = "Pass";
    for (auto& character : value)
    {
        if (!std::isalnum(static_cast<unsigned char>(character)) &&
            character != '_' && character != '-')
        {
            character = '_';
        }
    }
    return value;
}

void AddKeywordOption(
    std::vector<NLS::Render::ShaderLabKeywordSet>& variants,
    const NLS::Render::ShaderLabKeywordPragma& pragma,
    const bool includeOffOption)
{
    using NLS::Render::ShaderLabKeywordSet;

    std::vector<std::string> options;
    if (includeOffOption)
        options.emplace_back();
    for (const auto& keyword : pragma.keywords)
    {
        if (keyword == "_")
        {
            if (std::find(options.begin(), options.end(), std::string {}) == options.end())
                options.emplace_back();
            continue;
        }
        if (!keyword.empty() &&
            std::find(options.begin(), options.end(), keyword) == options.end())
        {
            options.push_back(keyword);
        }
    }
    if (options.empty())
        return;
    if (variants.size() > 4096u / options.size())
        throw std::runtime_error("ShaderLab variants exceed the hard allocation limit");

    std::vector<ShaderLabKeywordSet> expanded;
    expanded.reserve(variants.size() * options.size());
    for (const auto& base : variants)
    {
        for (const auto& keyword : options)
        {
            auto candidate = base;
            if (!keyword.empty())
                candidate.Enable(keyword);
            expanded.push_back(std::move(candidate));
        }
    }
    variants = std::move(expanded);
}

std::vector<NLS::Render::ShaderLabKeywordSet> BuildKeywordVariants(
    const NLS::Render::ShaderLabPassDesc& pass)
{
    using NLS::Render::ShaderLabKeywordSet;

    std::vector<ShaderLabKeywordSet> variants;
    variants.emplace_back();
    for (const auto& pragma : pass.multiCompiles)
        AddKeywordOption(variants, pragma, false);
    for (const auto& pragma : pass.shaderFeatures)
        AddKeywordOption(variants, pragma, true);

    std::sort(
        variants.begin(),
        variants.end(),
        [](const ShaderLabKeywordSet& lhs, const ShaderLabKeywordSet& rhs)
        {
            return lhs.ToVector() < rhs.ToVector();
        });
    variants.erase(
        std::unique(
            variants.begin(),
            variants.end(),
            [](const ShaderLabKeywordSet& lhs, const ShaderLabKeywordSet& rhs)
            {
                return lhs.ToVector() == rhs.ToVector();
            }),
        variants.end());
    return variants;
}

bool HasFailedStage(const NLS::Render::ShaderArtifact& artifact)
{
    return std::any_of(
        artifact.stages.begin(),
        artifact.stages.end(),
        [](const NLS::Render::ShaderArtifactStage& stage)
        {
            return stage.output.status !=
                    NLS::Render::ShaderCompilationStatus::Succeeded ||
                stage.output.bytecode.empty();
        });
}

std::string CollectStageDiagnostics(const NLS::Render::ShaderArtifact& artifact)
{
    std::ostringstream stream;
    for (const auto& stage : artifact.stages)
    {
        if (!stage.output.diagnostics.empty())
            stream << stage.output.diagnostics << "\n";
    }
    return stream.str();
}
} // namespace

namespace
{
bool CookShaderPasses(
    const CookOptions& options,
    const std::filesystem::path& source,
    const Render::ShaderLabAssetDesc& shader,
    const Render::MaterialParameterSchema& parameterSchema,
    ShaderCookOutput& output,
    std::string& error)
{
    using namespace NLS::Render;

    std::vector<const ShaderLabPassDesc*> passes;
    const ShaderLabPassDesc* primaryPass = nullptr;
    for (const auto& subShader : shader.subShaders)
    {
        for (const auto& pass : subShader.passes)
        {
            const auto lightMode = pass.tags.values.find("LightMode");
            if (lightMode == pass.tags.values.end() || lightMode->second.empty())
                continue;
            passes.push_back(&pass);
            if (primaryPass == nullptr ||
                (lightMode->second == "Forward" &&
                    primaryPass->tags.values.find("LightMode")->second != "Forward"))
            {
                primaryPass = &pass;
            }
        }
    }
    if (primaryPass == nullptr)
    {
        error = "ShaderLab asset has no LightMode pass";
        return false;
    }

    const auto sourceRelative = NormalizeCookInputPath(options.projectRoot, source, options.engineAssetsRoot).generic_string();
    const auto stem = source.stem().generic_string();
    const auto baseSubAssetKey = "shader:" + stem;


    const auto cacheRoot = options.projectRoot / "Library" / "ShaderCache" / "Cook";
    std::vector<std::string> includeDirectories;
    const auto appendIncludeDirectory = [&includeDirectories](const std::filesystem::path& directory)
    {
        if (directory.empty())
            return;
        const auto normalized = directory.lexically_normal().string();
        if (std::find(includeDirectories.begin(), includeDirectories.end(), normalized) ==
            includeDirectories.end())
        {
            includeDirectories.push_back(normalized);
        }
    };
    appendIncludeDirectory(source.parent_path());
    appendIncludeDirectory(source.parent_path().parent_path());
    appendIncludeDirectory(options.assetsRoot / "Engine" / "Shaders");
    appendIncludeDirectory(options.engineAssetsRoot / "Shaders");

    const auto targetPlatform = ResolveShaderCookTarget(options.target.shaderTarget).format;

    size_t passOrdinal = 0u;
    for (const auto* pass : passes)
    {
        const auto lightMode = pass->tags.values.find("LightMode");
        const auto displayName = lightMode != pass->tags.values.end() && !lightMode->second.empty()
            ? lightMode->second
            : (!pass->name.empty() ? pass->name : "Pass");
        const auto subAssetKey = pass == primaryPass
            ? baseSubAssetKey
            : baseSubAssetKey + "/" + SanitizePassKey(
                pass->name.empty() ? displayName : pass->name) +
                "#" + std::to_string(passOrdinal);

        const auto passKey = SanitizePassKey(
            pass->name.empty() ? displayName : pass->name) +
            "_" + std::to_string(passOrdinal);
        const auto generatedPath = cacheRoot / (stem + "_" + passKey) / (passKey + ".hlsl");

        MaterialCompiler::MaterialShaderCompileOptions compileOptions;
        compileOptions.sourcePath = source;
        compileOptions.generatedPath = generatedPath;
        compileOptions.sourceIdentity = sourceRelative;
        compileOptions.subAssetKey = subAssetKey;
        compileOptions.cacheDatabasePath =
            (options.projectRoot / "Library" / "ShaderCache" / "ShaderCache.tsv").string();
        compileOptions.includeDirectories = includeDirectories;
        compileOptions.targets = {targetPlatform};
        compileOptions.variants = BuildKeywordVariants(*pass);
        compileOptions.variantBudget = 512u;
        compileOptions.generateGlsl = targetPlatform == ShaderTargetPlatform::GLSL;

        std::shared_ptr<const MaterialCompiler::MaterialDependencySnapshot> dependencies;
        compileOptions.capturedDependencies = &dependencies;
        auto artifact = MaterialCompiler::CompileMaterialPass(
            *pass,
            compileOptions,
            parameterSchema);
        artifact.sourcePath = sourceRelative;
        artifact.subAssetKey = subAssetKey;
        artifact.targetPlatform = options.target.artifactPlatform;
        artifact.parameterSchema = parameterSchema;

        if (!HasUsableShaderArtifactStage(artifact) || HasFailedStage(artifact))
        {
            error = sourceRelative + ": ShaderLab pass \"" + displayName +
                "\" produced no usable " + options.target.shaderTarget + " stage";
            const auto stageDiagnostics = CollectStageDiagnostics(artifact);
            if (!stageDiagnostics.empty())
                error += "\n" + stageDiagnostics;
            return false;
        }

        if (dependencies)
        {
            for (const auto& [key, dependency] : dependencies->sources)
            {
                (void)key;
                if (dependency.path.empty() || dependency.path == std::filesystem::absolute(generatedPath).lexically_normal())
                    continue;
                const auto relative = NormalizeCookInputPath(options.projectRoot, dependency.path, options.engineAssetsRoot).generic_string();
                const auto hash = NLS::Core::ComputeSha256(
                    reinterpret_cast<const uint8_t*>(dependency.content.data()), dependency.content.size());
                output.dependencies.push_back({NLS::Core::AssetDependencyKind::SourceFileHash,
                    std::move(relative), NLS::Core::ToHexString(hash)});
            }
        }

        auto payload = SerializeShaderArtifactPayload(artifact);
        if (payload.empty())
        {
            error = sourceRelative + ": shader artifact serialization failed";
            return false;
        }

        NLS::Core::ArtifactPayload artifactPayload;
        artifactPayload.subAssetKey = subAssetKey;
        artifactPayload.artifactType = NLS::Core::ArtifactType::Shader;
        artifactPayload.loaderId = "shader";
        artifactPayload.displayName = stem + " " + displayName;
        artifactPayload.relativePath =
            std::filesystem::path("shaders") / (stem + "_" + passKey + ".shader");
        artifactPayload.payload = std::move(payload);
        output.payloads.push_back(std::move(artifactPayload));

        if (pass == primaryPass)
            output.primarySubAssetKey = subAssetKey;
        ++passOrdinal;
    }

    if (output.payloads.empty())
    {
        error = "shader asset produced no artifacts";
        return false;
    }
    return true;
}
} // namespace

bool CookShaderAsset(
    const CookOptions& options,
    const std::filesystem::path& source,
    const NLS::Core::AssetMeta& meta,
    ShaderCookOutput& output,
    std::string& error)
{
    using namespace NLS::Render;

    std::ifstream input(source, std::ios::binary);
    const std::string sourceText{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    if (input.bad() || sourceText.empty())
    {
        error = "shader source is empty or unreadable";
        return false;
    }
    const auto parsed = ParseShaderLabSource(
        sourceText,
        source.generic_string());
    if (!parsed.Succeeded())
    {
        error = parsed.DiagnosticsToString();
        return false;
    }

    const auto schema = MaterialCompiler::BuildMaterialParameterSchema(parsed.asset, meta.id.ToString());
    return CookShaderPasses(options, source, parsed.asset, schema, output, error);
}

bool CookShaderGraphAsset(
    const CookOptions& options,
    const std::filesystem::path& source,
    ShaderCookOutput& output,
    std::string& error)
{
    const auto read = [](const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), {});
    };

    MaterialCompiler::MaterialGraphAsset graph;
    if (!MaterialCompiler::DeserializeMaterialGraph(read(source), graph, error))
        return false;

    std::map<std::string, MaterialCompiler::MaterialGraphAsset> functions;
    const auto generated = MaterialCompiler::GenerateMaterialGraphShader(graph,
        [&](const Render::MaterialAssetReference& reference) -> std::optional<MaterialCompiler::MaterialGraphAsset>
        {
            if (const auto cached = functions.find(reference.Key()); cached != functions.end())
                return cached->second;

            const auto load = [&](const std::filesystem::path& path)
                -> std::optional<MaterialCompiler::MaterialGraphAsset>
            {
                if (path.extension() != ".shaderfunc")
                    return std::nullopt;
                const auto text = read(path);
                if (text.empty())
                    return std::nullopt;
                MaterialCompiler::MaterialGraphAsset function;
                std::string diagnostic;
                if (!MaterialCompiler::DeserializeMaterialGraph(text, function, diagnostic) || !function.function)
                    return std::nullopt;
                const auto meta = Core::AssetMeta::Load(Core::GetAssetMetaPath(path));
                if (!reference.guid.empty() && function.id != reference.guid &&
                    (!meta || meta->id.ToString() != reference.guid))
                    return std::nullopt;

                const auto hash = Core::ToHexString(Core::ComputeSha256(
                    reinterpret_cast<const uint8_t*>(text.data()), text.size()));
                const auto dependencyPath = NormalizeCookInputPath(options.projectRoot, path, options.engineAssetsRoot).generic_string();
                output.dependencies.push_back({Core::AssetDependencyKind::SourceFileHash, dependencyPath, hash});
                if (meta && meta->id.IsValid())
                    output.dependencies.push_back({Core::AssetDependencyKind::SourceAssetGuid, meta->id.ToString(), {}});
                return functions.emplace(reference.Key(), std::move(function)).first->second;
            };

            const auto path = std::filesystem::path(reference.path).lexically_normal();
            if (!path.empty() && !path.has_root_path() && *path.begin() != "..")
            {
                for (const auto& root : {options.projectRoot, options.assetsRoot})
                    if (auto function = load(root / path))
                        return function;
            }

            if (reference.guid.empty())
                return std::nullopt;
            std::error_code scanError;
            for (std::filesystem::recursive_directory_iterator it(options.assetsRoot,
                    std::filesystem::directory_options::skip_permission_denied, scanError), end;
                    !scanError && it != end; it.increment(scanError))
            {
                if (auto function = load(it->path()))
                    return function;
            }
            return std::nullopt;
        });
    if (!generated.Succeeded())
    {
        error = generated.diagnostics.front().message;
        return false;
    }
    return CookShaderPasses(options, source, generated.shader, generated.schema, output, error);
}
} // namespace NLS::Cook
