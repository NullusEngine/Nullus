#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "Guid.h"
#include "Core/ServiceLocator.h"
#include "Core/ResourceManagement/ShaderManager.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Resources/Loaders/ShaderLoader.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"
#include "Rendering/ShaderCompiler/ShaderIncludeDirective.h"
#include "Rendering/ShaderCompiler/ShaderCacheDatabase.h"

namespace
{
    std::filesystem::path NormalizeComparablePath(const std::filesystem::path& path)
    {
        std::error_code error;
        auto normalized = std::filesystem::weakly_canonical(path, error);
        if (error)
            normalized = path.lexically_normal();
        return normalized;
    }

    void WriteTinyVertexShaderFile(const std::filesystem::path& shaderPath)
    {
        std::filesystem::create_directories(shaderPath.parent_path());
        std::ofstream shaderFile(shaderPath, std::ios::binary);
        shaderFile
            << "struct VSOutput { float4 position : SV_Position; };\n"
            << "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
            << "    VSOutput output;\n"
            << "    output.position = float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
            << "    return output;\n"
            << "}\n";
    }

    bool IsDxcUnavailableDiagnostic(const std::string& diagnostics)
    {
        return diagnostics.find("Unable to locate dxc.exe.") != std::string::npos ||
            diagnostics.find("Unable to locate an executable native dxc.") != std::string::npos ||
            diagnostics.find("Failed to spawn shader compiler process (") != std::string::npos ||
            diagnostics.find("[dxc-exit-code] 126") != std::string::npos ||
            diagnostics.find("[dxc-exit-code] 127") != std::string::npos;
    }

    bool IsNativeDxcUnavailableForShader(const std::filesystem::path& shaderPath)
    {
        NLS::Render::ShaderCompilationInput input;
        input.assetPath = shaderPath.string();
        input.stage = NLS::Render::ShaderCompilationStage::Vertex;
        input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
        input.options.targetProfile = "vs_6_0";
        input.options.entryPoint = "VSMain";
        input.options.includeDirectories.push_back(shaderPath.parent_path().string());

        NLS::Render::ShaderCompiler compiler;
        const auto output = compiler.Compile(input);
        return output.status != NLS::Render::ShaderCompilationStatus::Succeeded &&
            IsDxcUnavailableDiagnostic(output.diagnostics);
    }

    class ScopedEnvironmentVariable final
    {
    public:
        ScopedEnvironmentVariable(std::string name, std::string value)
            : m_name(std::move(name))
        {
            if (const char* existing = std::getenv(m_name.c_str()); existing != nullptr)
                m_previousValue = existing;
            SetValue(value);
        }

        ~ScopedEnvironmentVariable()
        {
            if (m_previousValue.has_value())
                SetValue(*m_previousValue);
            else
                ClearValue();
        }

        ScopedEnvironmentVariable(const ScopedEnvironmentVariable&) = delete;
        ScopedEnvironmentVariable& operator=(const ScopedEnvironmentVariable&) = delete;

    private:
        void SetValue(const std::string& value) const
        {
#if defined(_WIN32)
            _putenv_s(m_name.c_str(), value.c_str());
#else
            setenv(m_name.c_str(), value.c_str(), 1);
#endif
        }

        void ClearValue() const
        {
#if defined(_WIN32)
            _putenv_s(m_name.c_str(), "");
#else
            unsetenv(m_name.c_str());
#endif
        }

        std::string m_name;
        std::optional<std::string> m_previousValue;
    };

    class ConcurrentShaderCompilerBackend final : public NLS::Render::IShaderCompilerBackend
    {
    public:
        explicit ConcurrentShaderCompilerBackend(std::atomic<int>& maxCompileConcurrency)
            : m_maxCompileConcurrency(maxCompileConcurrency)
        {
        }

        NLS::Render::ShaderCompilationOutput Compile(
            const NLS::Render::ShaderCompilationInput& input) override
        {
            const int active = ++m_activeCompiles;
            int observed = m_maxCompileConcurrency.load();
            while (active > observed &&
                !m_maxCompileConcurrency.compare_exchange_weak(observed, active))
            {
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(30));

            NLS::Render::ShaderCompilationOutput output;
            output.status = NLS::Render::ShaderCompilationStatus::Succeeded;
            output.diagnostics = input.options.entryPoint;
            output.bytecode.push_back(static_cast<uint8_t>(input.stage));
            --m_activeCompiles;
            return output;
        }

        NLS::Render::ShaderReflection Reflect(
            const NLS::Render::ShaderCompilationInput&) override
        {
            return {};
        }

        NLS::Render::ShaderReflection Reflect(
            const NLS::Render::ShaderCompilationInput& input,
            const NLS::Render::ShaderCompilationOutput&) override
        {
            NLS::Render::ShaderReflection reflection;
            NLS::Render::ShaderConstantBufferDesc buffer;
            buffer.name = input.options.entryPoint;
            buffer.stage = input.stage;
            reflection.constantBuffers.push_back(std::move(buffer));
            return reflection;
        }

        const char* GetBackendName() const override
        {
            return "ConcurrentShaderCompilerBackend";
        }

    private:
        std::atomic<int>& m_maxCompileConcurrency;
        std::atomic<int> m_activeCompiles{ 0 };
    };

    class PersistentShaderCompilerBackend final : public NLS::Render::IShaderCompilerBackend
    {
    public:
        NLS::Render::ShaderCompilationOutput Compile(
            const NLS::Render::ShaderCompilationInput& input) override
        {
            NLS::Render::ShaderCompilationOutput output;
            output.status = NLS::Render::ShaderCompilationStatus::Succeeded;
            output.cacheKey = "persistent-" + input.options.entryPoint;
            output.artifactPath = "Library/ShaderCache/" + output.cacheKey + ".dxil";
            output.bytecode = {7u, 8u, 9u};
            output.dependencyPaths = {input.assetPath, ":Shaders/Common.hlsl"};
            return output;
        }

        NLS::Render::ShaderReflection Reflect(
            const NLS::Render::ShaderCompilationInput&) override
        {
            return {};
        }

        NLS::Render::ShaderReflection Reflect(
            const NLS::Render::ShaderCompilationInput&,
            const NLS::Render::ShaderCompilationOutput&) override
        {
            return {};
        }

        const char* GetBackendName() const override
        {
            return "PersistentShaderCompilerBackend";
        }
    };

    class ArtifactDirectoryEchoBackend final : public NLS::Render::IShaderCompilerBackend
    {
    public:
        NLS::Render::ShaderCompilationOutput Compile(
            const NLS::Render::ShaderCompilationInput& input) override
        {
            NLS::Render::ShaderCompilationOutput output;
            output.status = NLS::Render::ShaderCompilationStatus::Succeeded;
            output.cacheKey = "artifact-directory-" + input.options.entryPoint;
            output.diagnostics = input.options.artifactDirectory;
            output.bytecode = {1u};
            if (!input.options.artifactDirectory.empty())
            {
                output.artifactPath = (
                    std::filesystem::path(input.options.artifactDirectory) /
                    (input.options.entryPoint + ".dxil")).string();
            }
            return output;
        }

        NLS::Render::ShaderReflection Reflect(
            const NLS::Render::ShaderCompilationInput& input) override
        {
            return MakeReflection(input);
        }

        NLS::Render::ShaderReflection Reflect(
            const NLS::Render::ShaderCompilationInput& input,
            const NLS::Render::ShaderCompilationOutput&) override
        {
            return MakeReflection(input);
        }

        const char* GetBackendName() const override
        {
            return "ArtifactDirectoryEchoBackend";
        }

    private:
        static NLS::Render::ShaderReflection MakeReflection(
            const NLS::Render::ShaderCompilationInput& input)
        {
            NLS::Render::ShaderReflection reflection;
            NLS::Render::ShaderConstantBufferDesc buffer;
            buffer.name = input.options.artifactDirectory;
            buffer.stage = input.stage;
            reflection.constantBuffers.push_back(std::move(buffer));
            return reflection;
        }
    };

    class ScopedShaderLoaderProjectAssetsRoot final
    {
    public:
        explicit ScopedShaderLoaderProjectAssetsRoot(const std::string& projectAssetsPath)
        {
            NLS::Render::ShaderLoader::SetDefaultProjectAssetsPath(projectAssetsPath);
        }

        ~ScopedShaderLoaderProjectAssetsRoot()
        {
            NLS::Render::ShaderLoader::SetDefaultProjectAssetsPath({});
        }
    };

    class ScopedTrustedBuiltInShaderAssetsRoot final
    {
    public:
        explicit ScopedTrustedBuiltInShaderAssetsRoot(const std::string& engineAssetsPath)
        {
            NLS::Render::ShaderLoader::SetTrustedBuiltInShaderEngineAssetsPath(
                engineAssetsPath);
        }

        ~ScopedTrustedBuiltInShaderAssetsRoot()
        {
            NLS::Render::ShaderLoader::SetTrustedBuiltInShaderEngineAssetsPath(
                (std::filesystem::path(NLS_ROOT_DIR) / "App" / "Assets" / "Engine").string());
        }
    };

    class ScopedShaderManagerAssetPaths final
    {
    public:
        ScopedShaderManagerAssetPaths(
            const std::string& projectAssetsPath,
            const std::string& engineAssetsPath)
        {
            NLS::Core::ShaderManager::ProvideAssetPaths(
                projectAssetsPath,
                engineAssetsPath);
        }

        ~ScopedShaderManagerAssetPaths()
        {
            NLS::Core::ShaderManager::ProvideAssetPaths({}, {});
            NLS::Render::ShaderLoader::SetDefaultProjectAssetsPath({});
        }
    };

    class ScopedCurrentPath final
    {
    public:
        explicit ScopedCurrentPath(const std::filesystem::path& path)
            : m_previous(std::filesystem::current_path())
        {
            std::filesystem::current_path(path);
        }

        ~ScopedCurrentPath()
        {
            std::filesystem::current_path(m_previous);
        }

    private:
        std::filesystem::path m_previous;
    };

    NLS::Render::ShaderCompilationInput MakeShaderInput(
        NLS::Render::ShaderCompilationStage stage,
        std::string entryPoint)
    {
        NLS::Render::ShaderCompilationInput input;
        input.assetPath = "App/Assets/Test/BatchShader.hlsl";
        input.stage = stage;
        input.options.entryPoint = std::move(entryPoint);
        input.options.targetProfile = "test_6_0";
        return input;
    }
}

TEST(ShaderCompilerTests, CompileBatchRunsIndependentStagesConcurrentlyAndPreservesOrder)
{
    std::atomic<int> maxCompileConcurrency{ 0 };
    NLS::Render::ShaderCompiler compiler(
        std::make_unique<ConcurrentShaderCompilerBackend>(maxCompileConcurrency));

    const std::vector<NLS::Render::ShaderCompilationInput> inputs = {
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain"),
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Pixel, "PSMain"),
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Compute, "CSMain")
    };

    const auto outputs = compiler.CompileBatch(inputs);

    ASSERT_EQ(outputs.size(), inputs.size());
    EXPECT_GT(maxCompileConcurrency.load(), 1);
    EXPECT_EQ(outputs[0].diagnostics, "VSMain");
    EXPECT_EQ(outputs[1].diagnostics, "PSMain");
    EXPECT_EQ(outputs[2].diagnostics, "CSMain");
}

TEST(ShaderCompilerTests, ReflectBatchPreservesInputOrderForCompiledOutputs)
{
    std::atomic<int> maxCompileConcurrency{ 0 };
    NLS::Render::ShaderCompiler compiler(
        std::make_unique<ConcurrentShaderCompilerBackend>(maxCompileConcurrency));

    std::vector<NLS::Render::ShaderReflectionInput> inputs;
    for (const auto& input : {
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain"),
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Pixel, "PSMain") })
    {
        NLS::Render::ShaderCompilationOutput output;
        output.status = NLS::Render::ShaderCompilationStatus::Succeeded;
        output.artifactPath = input.options.entryPoint + ".dxil";
        inputs.push_back({ input, output });
    }

    const auto reflections = compiler.ReflectBatch(inputs);

    ASSERT_EQ(reflections.size(), inputs.size());
    ASSERT_EQ(reflections[0].constantBuffers.size(), 1u);
    ASSERT_EQ(reflections[1].constantBuffers.size(), 1u);
    EXPECT_EQ(reflections[0].constantBuffers[0].name, "VSMain");
    EXPECT_EQ(reflections[1].constantBuffers[0].name, "PSMain");
}

TEST(ShaderCompilerTests, ShaderCompilationCacheKeyIncludesDxcIdentityAndArgumentSchema)
{
    auto input = MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain");
    input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
    input.options.enableDebugInfo = true;

    NLS::Render::ShaderCompilerToolchainIdentity toolchain;
    toolchain.compilerPath = "C:/Tools/DXC/1.9.2602/bin/x64/dxc.exe";
    toolchain.compilerVersion = "dxcompiler 1.9.2602";
    toolchain.argumentSchemaVersion = "dxc-args-v1";

    const auto baseKey = NLS::Render::BuildShaderCompilationCacheKey(
        input,
        "source-and-include-fingerprint",
        toolchain);

    auto changedPath = toolchain;
    changedPath.compilerPath = "D:/SDK/bin/x64/dxc.exe";
    const auto pathKey = NLS::Render::BuildShaderCompilationCacheKey(
        input,
        "source-and-include-fingerprint",
        changedPath);

    auto changedVersion = toolchain;
    changedVersion.compilerVersion = "dxcompiler 1.10.0";
    const auto versionKey = NLS::Render::BuildShaderCompilationCacheKey(
        input,
        "source-and-include-fingerprint",
        changedVersion);

    auto changedArguments = toolchain;
    changedArguments.argumentSchemaVersion = "dxc-args-v2";
    const auto argumentsKey = NLS::Render::BuildShaderCompilationCacheKey(
        input,
        "source-and-include-fingerprint",
        changedArguments);

    auto changedArtifactDirectory = input;
    changedArtifactDirectory.options.artifactDirectory = "D:/Project/Library/ShaderCache";
    const auto artifactDirectoryKey = NLS::Render::BuildShaderCompilationCacheKey(
        changedArtifactDirectory,
        "source-and-include-fingerprint",
        toolchain);

    EXPECT_NE(baseKey, pathKey);
    EXPECT_NE(baseKey, versionKey);
    EXPECT_NE(baseKey, argumentsKey);

    EXPECT_EQ(baseKey, artifactDirectoryKey);
}

TEST(ShaderCompilerTests, ReflectDxcStructuredBuffersAsStructuredBuffersWithElementStride)
{
    const auto directory = std::filesystem::temp_directory_path() /
        ("NullusShaderCompilerTests-" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(directory);
    const auto sourcePath = directory / "structured-buffer-reflection.hlsl";
    {
        std::ofstream source(sourcePath, std::ios::binary | std::ios::trunc);
        source <<
            "StructuredBuffer<float4x4> ObjectData : register(t0, space3);\n"
            "RWStructuredBuffer<uint> OutputData : register(u1, space2);\n"
            "[numthreads(1, 1, 1)]\n"
            "void Main(uint3 id : SV_DispatchThreadID) {\n"
            "    OutputData[id.x] = asuint(ObjectData[id.x][0][0]);\n"
            "}\n";
    }

    NLS::Render::ShaderCompilationInput input;
    input.assetPath = sourcePath.string();
    input.stage = NLS::Render::ShaderCompilationStage::Compute;
    input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
    input.options.targetProfile = "cs_6_0";
    input.options.entryPoint = "Main";
    input.options.artifactDirectory = (directory / "ShaderCache").string();

    NLS::Render::ShaderCompiler compiler;
    const auto output = compiler.Compile(input);
    if (output.status != NLS::Render::ShaderCompilationStatus::Succeeded)
    {
        std::filesystem::remove_all(directory);
        GTEST_SKIP() << "DXC is unavailable for shader reflection regression test: " << output.diagnostics;
    }

    const auto reflection = compiler.Reflect(input, output);
    const auto objectData = std::find_if(
        reflection.properties.begin(),
        reflection.properties.end(),
        [](const NLS::Render::ShaderPropertyDesc& property)
        {
            return property.name == "ObjectData";
        });
    ASSERT_NE(objectData, reflection.properties.end());
    EXPECT_EQ(objectData->kind, NLS::Render::ShaderResourceKind::StructuredBuffer);
    EXPECT_EQ(objectData->bindingIndex, 0u);
    EXPECT_EQ(objectData->bindingSpace, 3u);
    EXPECT_EQ(objectData->byteSize, 64u);

    const auto outputData = std::find_if(
        reflection.properties.begin(),
        reflection.properties.end(),
        [](const NLS::Render::ShaderPropertyDesc& property)
        {
            return property.name == "OutputData";
        });
    ASSERT_NE(outputData, reflection.properties.end());
    EXPECT_EQ(outputData->kind, NLS::Render::ShaderResourceKind::StorageBuffer);
    EXPECT_EQ(outputData->bindingIndex, 1u);
    EXPECT_EQ(outputData->bindingSpace, 2u);
    EXPECT_EQ(outputData->byteSize, 4u);

    std::filesystem::remove_all(directory);
}

TEST(ShaderCompilerTests, DxcReflectionPreservesUniformTypesWithQualifiers)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_uniform_types_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};

    using NLS::Render::UniformType;
    struct ExpectedMember
    {
        const char* type;
        const char* name;
        UniformType uniformType;
        uint32_t offset;
        uint32_t size;
    };
    const ExpectedMember expected[] = {
        { "const static row_major float4x4", "RowMatrix", UniformType::UNIFORM_FLOAT_MAT4, 0u, 64u },
        { "column_major float4x4", "ColumnMatrix", UniformType::UNIFORM_FLOAT_MAT4, 64u, 64u },
        { "float4 const", "Tint", UniformType::UNIFORM_FLOAT_VEC4, 128u, 16u },
        { "static float3", "Direction", UniformType::UNIFORM_FLOAT_VEC3, 144u, 12u },
        { "const float2", "Offset", UniformType::UNIFORM_FLOAT_VEC2, 160u, 8u },
        { "uint", "Flags", UniformType::UNIFORM_INT, 168u, 4u },
        { "bool", "Enabled", UniformType::UNIFORM_BOOL, 172u, 4u },
        { "float4_column_major", "Unknown", UniformType::UNIFORM_FLOAT, 176u, 4u }
    };
    {
        std::ofstream dump(root / "shader.dxil.reflect.txt", std::ios::binary);
        dump << "; Buffer Definitions:\n; cbuffer TestConstants\n; {\n";
        for (const auto& member : expected)
            dump << "; " << member.type << ' ' << member.name << "; ; Offset: " << member.offset << '\n';
        dump << "; }\n";
    }

    NLS::Render::ShaderCompilationOutput output;
    output.status = NLS::Render::ShaderCompilationStatus::Succeeded;
    output.artifactPath = (root / "shader.dxil").string();
    NLS::Render::ShaderCompiler compiler;
    const auto reflection = compiler.Reflect(
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Compute, "Main"), output);

    ASSERT_EQ(reflection.constantBuffers.size(), 1u);
    const auto& members = reflection.constantBuffers.front().members;
    ASSERT_EQ(members.size(), std::size(expected));
    for (size_t index = 0; index < std::size(expected); ++index)
    {
        SCOPED_TRACE(expected[index].name);
        EXPECT_EQ(members[index].name, expected[index].name);
        EXPECT_EQ(members[index].type, expected[index].uniformType);
        EXPECT_EQ(members[index].byteOffset, expected[index].offset);
        EXPECT_EQ(members[index].byteSize, expected[index].size);
    }
}

TEST(ShaderCompilerTests, ReflectDxcConstantBufferUniformTypes)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_dxc_uniform_types_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};
    const auto sourcePath = root / "uniform-types.hlsl";
    {
        std::ofstream source(sourcePath, std::ios::binary);
        source <<
            "cbuffer TestConstants : register(b2, space1) {\n"
            "    row_major float4x4 RowMatrix;\n"
            "    column_major float4x4 ColumnMatrix;\n"
            "    float4 Tint; float3 Direction; float Scale;\n"
            "    int Index; uint Flags; float2 Offset;\n"
            "};\n"
            "RWStructuredBuffer<float4> OutputData : register(u0);\n"
            "[numthreads(1, 1, 1)]\n"
            "void Main(uint3 id : SV_DispatchThreadID) {\n"
            "    OutputData[id.x] = RowMatrix[0] + ColumnMatrix[0] + Tint +\n"
            "        float4(Direction, Scale) + float4(Offset, float(Index), float(Flags));\n"
            "}\n";
    }

    NLS::Render::ShaderCompilationInput input;
    input.assetPath = sourcePath.string();
    input.stage = NLS::Render::ShaderCompilationStage::Compute;
    input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
    input.options.targetProfile = "cs_6_0";
    input.options.entryPoint = "Main";
    input.options.artifactDirectory = (root / "ShaderCache").string();

    NLS::Render::ShaderCompiler compiler;
    const auto output = compiler.Compile(input);
    if (output.status != NLS::Render::ShaderCompilationStatus::Succeeded &&
        IsDxcUnavailableDiagnostic(output.diagnostics))
        GTEST_SKIP() << "DXC is unavailable: " << output.diagnostics;
    ASSERT_EQ(output.status, NLS::Render::ShaderCompilationStatus::Succeeded) << output.diagnostics;

    using NLS::Render::UniformType;
    const std::pair<const char*, UniformType> expected[] = {
        { "RowMatrix", UniformType::UNIFORM_FLOAT_MAT4 },
        { "ColumnMatrix", UniformType::UNIFORM_FLOAT_MAT4 },
        { "Tint", UniformType::UNIFORM_FLOAT_VEC4 },
        { "Direction", UniformType::UNIFORM_FLOAT_VEC3 },
        { "Scale", UniformType::UNIFORM_FLOAT },
        { "Index", UniformType::UNIFORM_INT },
        { "Flags", UniformType::UNIFORM_INT },
        { "Offset", UniformType::UNIFORM_FLOAT_VEC2 }
    };
    const auto reflection = compiler.Reflect(input, output);
    ASSERT_EQ(reflection.constantBuffers.size(), 1u);
    const auto& buffer = reflection.constantBuffers.front();
    EXPECT_EQ(buffer.bindingIndex, 2u);
    EXPECT_EQ(buffer.bindingSpace, 1u);
    ASSERT_EQ(buffer.members.size(), std::size(expected));
    for (size_t index = 0; index < std::size(expected); ++index)
    {
        SCOPED_TRACE(expected[index].first);
        EXPECT_EQ(buffer.members[index].name, expected[index].first);
        EXPECT_EQ(buffer.members[index].type, expected[index].second);
    }
}

TEST(ShaderCompilerTests, IncludeDirectiveDistinguishesLiteralAndMacroIncludes)
{
    using NLS::Render::ParseShaderIncludeDirective;
    const auto quoted = ParseShaderIncludeDirective("  # include \"nested/file.hlsl\" // comment");
    ASSERT_TRUE(quoted.has_value());
    EXPECT_EQ(*quoted, "nested/file.hlsl");
    const auto angled = ParseShaderIncludeDirective("#include <Shared.hlsl>");
    ASSERT_TRUE(angled.has_value());
    EXPECT_EQ(*angled, "Shared.hlsl");
    const auto macro = ParseShaderIncludeDirective("#include HEADER_NAME");
    ASSERT_TRUE(macro.has_value());
    EXPECT_TRUE(macro->empty());
    const auto malformed = ParseShaderIncludeDirective("#include \"unterminated");
    ASSERT_TRUE(malformed.has_value());
    EXPECT_TRUE(malformed->empty());
    EXPECT_FALSE(ParseShaderIncludeDirective("#included VALUE").has_value());
    EXPECT_FALSE(ParseShaderIncludeDirective("// #include \"ignored\"").has_value());
}

TEST(ShaderCompilerTests, DxcCompileTracksNestedIncludesAndInvalidatesTheCache)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_includes_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};

    const auto sourcePath = root / "Main.hlsl";
    const auto outerPath = root / "Outer.hlsl";
    const auto innerPath = root / "Inner.hlsl";
    { std::ofstream outer(outerPath); outer << "# include \"Inner.hlsl\"\n"; }
    { std::ofstream inner(innerPath); inner << "float Position() { return 1.0; }\n"; }
    {
        std::ofstream source(sourcePath);
        source << "#include \"Outer.hlsl\"\n// " << std::string(16000, 'x') << '\n'
               << "float4 VSMain() : SV_Position { return float4(Position(), 0, 0, 1); }\n";
    }

    auto input = MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain");
    input.assetPath = sourcePath.string();
    input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
    input.options.targetProfile = "vs_6_0";
    input.options.artifactDirectory = (root / "cache").string();
    NLS::Render::ShaderCompiler compiler;
    const auto first = compiler.Compile(input);
    if (first.status != NLS::Render::ShaderCompilationStatus::Succeeded &&
        IsDxcUnavailableDiagnostic(first.diagnostics))
        GTEST_SKIP() << first.diagnostics;
    ASSERT_EQ(first.status, NLS::Render::ShaderCompilationStatus::Succeeded) << first.diagnostics;
    const auto hasDependency = [&](const std::filesystem::path& path)
    {
        return std::any_of(first.dependencyPaths.begin(), first.dependencyPaths.end(),
            [&](const auto& dependency) { return NormalizeComparablePath(dependency) == NormalizeComparablePath(path); });
    };
    EXPECT_TRUE(hasDependency(outerPath));
    EXPECT_TRUE(hasDependency(innerPath));

    { std::ofstream inner(innerPath); inner << "float Position() { return 2.0; }\n"; }
    const auto second = compiler.Compile(input);
    ASSERT_EQ(second.status, NLS::Render::ShaderCompilationStatus::Succeeded) << second.diagnostics;
    EXPECT_NE(first.cacheKey, second.cacheKey);
}

TEST(ShaderCompilerTests, DxcCompilesAndReusesArtifactWithLongStagingPath)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_long_cache_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};

    const auto sourcePath = root / "shader.hlsl";
    {
        std::ofstream source(sourcePath, std::ios::binary);
        source << "cbuffer SceneConstants : register(b0) { float4 Tint; };\n"
                  "float4 VSMain(uint id : SV_VertexID) : SV_Position { return Tint; }\n";
    }
    NLS::Render::ShaderCompilationInput input;
    input.assetPath = sourcePath.string();
    input.stage = NLS::Render::ShaderCompilationStage::Vertex;
    input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
    input.options.targetProfile = "vs_6_0";
    input.options.entryPoint = "VSMain";
    input.options.artifactDirectory = (root / "short").string();

    NLS::Render::ShaderCompiler compiler;
    const auto first = compiler.Compile(input);
    if (first.status != NLS::Render::ShaderCompilationStatus::Succeeded &&
        IsDxcUnavailableDiagnostic(first.diagnostics))
        GTEST_SKIP() << "DXC is unavailable: " << first.diagnostics;
    ASSERT_EQ(first.status, NLS::Render::ShaderCompilationStatus::Succeeded) << first.diagnostics;

    const auto filename = std::filesystem::path(first.artifactPath).filename();
    const auto minimumPath = root / "c" / filename;
    constexpr size_t targetPathLength = 252u;
    ASSERT_LT(minimumPath.native().size(), targetPathLength);
    const std::string directoryPrefix = "cache path ";
    const auto directoryLength = 1u + targetPathLength - minimumPath.native().size();
    ASSERT_GT(directoryLength, directoryPrefix.size());
    const auto longDirectory = root /
        (directoryPrefix + std::string(directoryLength - directoryPrefix.size(), 'c'));
    const auto cachedPath = longDirectory / filename;
    const auto staging = NLS::Render::BuildShaderArtifactStagingPlan(cachedPath.string(), "dxc");
    ASSERT_LE(cachedPath.native().size(), 259u);
    ASSERT_GT(staging.temporaryPath.size(), 259u);
    std::filesystem::create_directories(longDirectory);
    input.options.artifactDirectory = longDirectory.string();

    const auto cold = compiler.Compile(input);
    ASSERT_EQ(cold.status, NLS::Render::ShaderCompilationStatus::Succeeded) << cold.diagnostics;
    EXPECT_EQ(cold.bytecode, first.bytecode);

    std::error_code error;
    const auto reflection = compiler.Reflect(input, cold);
    ASSERT_EQ(reflection.constantBuffers.size(), 1u);
    ASSERT_EQ(reflection.constantBuffers.front().members.size(), 1u);
    EXPECT_EQ(reflection.constantBuffers.front().members.front().name, "Tint");
    ASSERT_TRUE(std::filesystem::remove(cachedPath, error)) << error.message();
    const auto cachedReflection = compiler.Reflect(input, cold);
    ASSERT_EQ(cachedReflection.constantBuffers.size(), 1u);
    ASSERT_EQ(cachedReflection.constantBuffers.front().members.size(), 1u);
    EXPECT_EQ(cachedReflection.constantBuffers.front().members.front().name, "Tint");

    std::filesystem::copy_file(first.artifactPath, cachedPath,
        std::filesystem::copy_options::overwrite_existing, error);
    ASSERT_FALSE(error) << error.message();
    const auto cached = compiler.Compile(input);
    EXPECT_EQ(cached.status, NLS::Render::ShaderCompilationStatus::Succeeded) << cached.diagnostics;
    EXPECT_EQ(cached.bytecode, first.bytecode);
}

TEST(ShaderCompilerTests, ShaderArtifactStagingPlanUsesSameDirectoryTempFileAndLock)
{
    const auto finalPath = (std::filesystem::temp_directory_path() / "NullusShaderCompilerTests" / "shader.dxil").string();

    const auto plan = NLS::Render::BuildShaderArtifactStagingPlan(finalPath, "unit-test");

    EXPECT_EQ(std::filesystem::path(plan.finalPath), std::filesystem::path(finalPath));
    EXPECT_EQ(std::filesystem::path(plan.temporaryPath).parent_path(), std::filesystem::path(finalPath).parent_path());
    EXPECT_EQ(std::filesystem::path(plan.lockPath).parent_path(), std::filesystem::path(finalPath).parent_path());
    EXPECT_NE(plan.temporaryPath, plan.finalPath);
    EXPECT_NE(plan.lockPath, plan.finalPath);
    EXPECT_NE(plan.temporaryPath.find(".tmp"), std::string::npos);
    EXPECT_NE(plan.lockPath.find(".lock"), std::string::npos);
}

TEST(ShaderCompilerTests, ShaderArtifactTextWritesCommitThroughTemporaryFile)
{
    const auto directory = std::filesystem::temp_directory_path() / "NullusShaderCompilerTests";
    std::filesystem::create_directories(directory);
    const auto finalPath = directory / "atomic-shader-artifact.txt";
    std::filesystem::remove(finalPath);

    std::string diagnostics;
    ASSERT_TRUE(NLS::Render::WriteShaderArtifactTextAtomic(
        finalPath.string(),
        "first artifact",
        &diagnostics)) << diagnostics;
    ASSERT_TRUE(NLS::Render::WriteShaderArtifactTextAtomic(
        finalPath.string(),
        "second artifact",
        &diagnostics)) << diagnostics;

    std::ifstream stream(finalPath, std::ios::binary);
    ASSERT_TRUE(stream);
    const std::string content((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    EXPECT_EQ(content, "second artifact");

    for (const auto& entry : std::filesystem::directory_iterator(directory))
    {
        const auto filename = entry.path().filename().string();
        EXPECT_EQ(filename.find(".tmp"), std::string::npos) << entry.path().string();
    }
}

TEST(ShaderCompilerTests, ShaderArtifactLockReportsOwnerAndRecoversStaleLocks)
{
    const auto directory = std::filesystem::temp_directory_path() / "NullusShaderCompilerTests";
    std::filesystem::create_directories(directory);
    const auto finalPath = directory / "artifact-lock-metadata.txt";
    const auto plan = NLS::Render::BuildShaderArtifactStagingPlan(finalPath.string(), "text");

    std::filesystem::remove(finalPath);
    std::filesystem::remove_all(plan.lockPath);
    ASSERT_TRUE(std::filesystem::create_directory(plan.lockPath));
    {
        std::ofstream metadata(std::filesystem::path(plan.lockPath) / "owner.txt", std::ios::binary);
        metadata << "owner=stale-unit-test\ncreatedUnixMs=1\n";
    }

    NLS::Render::ShaderArtifactLockOptions recoverOptions;
    recoverOptions.owner = "recovering-unit-test";
    recoverOptions.timeoutMilliseconds = 100u;
    recoverOptions.retryIntervalMilliseconds = 1u;
    recoverOptions.staleAfterMilliseconds = 1u;

    std::string diagnostics;
    ASSERT_TRUE(NLS::Render::WriteShaderArtifactTextAtomic(
        finalPath.string(),
        "recovered",
        recoverOptions,
        &diagnostics)) << diagnostics;
    EXPECT_NE(diagnostics.find("stale-unit-test"), std::string::npos);
    EXPECT_NE(diagnostics.find("stale shader artifact lock"), std::string::npos);

    ASSERT_FALSE(std::filesystem::exists(plan.lockPath));
    ASSERT_TRUE(std::filesystem::create_directory(plan.lockPath));
    {
        std::ofstream metadata(std::filesystem::path(plan.lockPath) / "owner.txt", std::ios::binary);
        metadata << "owner=active-unit-test\ncreatedUnixMs=9999999999999\n";
    }

    NLS::Render::ShaderArtifactLockOptions timeoutOptions;
    timeoutOptions.owner = "waiting-unit-test";
    timeoutOptions.timeoutMilliseconds = 2u;
    timeoutOptions.retryIntervalMilliseconds = 1u;
    timeoutOptions.staleAfterMilliseconds = 60000u;

    diagnostics.clear();
    EXPECT_FALSE(NLS::Render::WriteShaderArtifactTextAtomic(
        finalPath.string(),
        "blocked",
        timeoutOptions,
        &diagnostics));
    EXPECT_NE(diagnostics.find("active-unit-test"), std::string::npos);
    EXPECT_NE(diagnostics.find("timed out"), std::string::npos);

    std::filesystem::remove_all(plan.lockPath);
}

TEST(ShaderCompilerTests, ShaderCompilerProcessReportsCommandLineAndOutputForSucceededProcess)
{
    NLS::Render::ShaderProcessOptions options;
    options.timeoutMilliseconds = 2000u;

#if defined(_WIN32)
    const auto result = NLS::Render::ExecuteShaderCompilerProcess(
        "cmd.exe",
        {"/D", "/C", "echo", "shader-process-ready"},
        options);
#else
    const auto result = NLS::Render::ExecuteShaderCompilerProcess(
        "/bin/sh",
        { "-c", "printf shader-process-ready" },
        options);
#endif

    EXPECT_EQ(result.status, NLS::Render::ShaderProcessStatus::Succeeded)
        << "exit=" << result.exitCode << "\noutput=" << result.output << "\ndiagnostics=" << result.diagnostics
        << "\ncommand=" << result.commandLine;
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_NE(result.commandLine.find("shader-process-ready"), std::string::npos);
    EXPECT_NE(result.output.find("shader-process-ready"), std::string::npos);
}

TEST(ShaderCompilerTests, ShaderCompilerProcessTimeoutReturnsDiagnostics)
{
    NLS::Render::ShaderProcessOptions options;
    options.timeoutMilliseconds = 100u;

#if defined(_WIN32)
    const auto result = NLS::Render::ExecuteShaderCompilerProcess(
        "powershell.exe",
        { "-NoProfile", "-NonInteractive", "-Command", "Start-Sleep -Seconds 3" },
        options);
#else
    const auto result = NLS::Render::ExecuteShaderCompilerProcess(
        "/bin/sh",
        { "-c", "sleep 3" },
        options);
#endif

    EXPECT_EQ(result.status, NLS::Render::ShaderProcessStatus::TimedOut);
    EXPECT_NE(result.diagnostics.find("timed out"), std::string::npos);
}

TEST(ShaderCompilerTests, ShaderCompilerProcessTimeoutTerminatesChildProcessTree)
{
    const auto markerPath = std::filesystem::temp_directory_path() / "NullusShaderCompilerTests" / "shader-child-survived.txt";
    std::filesystem::create_directories(markerPath.parent_path());
    std::filesystem::remove(markerPath);

    NLS::Render::ShaderProcessOptions options;
    options.timeoutMilliseconds = 150u;

#if defined(_WIN32)
    const std::string childCommand =
        "Start-Process powershell.exe -ArgumentList '-NoProfile','-NonInteractive','-Command','Start-Sleep -Milliseconds 700; Set-Content -LiteralPath \"" +
        markerPath.string() +
        "\" -Value child-survived'; Start-Sleep -Seconds 5";

    const auto result = NLS::Render::ExecuteShaderCompilerProcess(
        "powershell.exe",
        { "-NoProfile", "-NonInteractive", "-Command", childCommand },
        options);
#else
    const std::string childCommand =
        "(sleep 1; printf child-survived > \"$1\") & sleep 5";

    const auto result = NLS::Render::ExecuteShaderCompilerProcess(
        "/bin/sh",
        { "-c", childCommand, "shader-child-timeout-test", markerPath.string() },
        options);
#endif

    EXPECT_EQ(result.status, NLS::Render::ShaderProcessStatus::TimedOut)
        << result.diagnostics << "\n" << result.output;

    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    EXPECT_FALSE(std::filesystem::exists(markerPath));
}

TEST(ShaderCompilerTests, ShaderCacheDatabasePersistsCompiledArtifactsAndFailureDiagnostics)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_cache_db_" + NLS::Guid::New().ToString());
    const auto databasePath = root / "Library" / "ShaderCache" / "ShaderCache.tsv";

    auto vertexInput = MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain");
    vertexInput.assetPath = ":Shaders/Deferred.hlsl";
    vertexInput.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;

    NLS::Render::ShaderCompilationOutput vertexOutput;
    vertexOutput.status = NLS::Render::ShaderCompilationStatus::Succeeded;
    vertexOutput.cacheKey = "cache-key-vs";
    vertexOutput.artifactPath = "Library/ShaderCache/cache-key-vs.dxil";
    vertexOutput.bytecode = {1u, 2u, 3u};
    vertexOutput.dependencyPaths = {":Shaders/Common.hlsl"};

    auto pixelInput = MakeShaderInput(NLS::Render::ShaderCompilationStage::Pixel, "PSMain");
    pixelInput.assetPath = ":Shaders/Deferred.hlsl";
    pixelInput.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;

    NLS::Render::ShaderCompilationOutput pixelOutput;
    pixelOutput.status = NLS::Render::ShaderCompilationStatus::Failed;
    pixelOutput.cacheKey = "cache-key-ps";
    pixelOutput.diagnostics = "missing texture binding";

    NLS::Render::ShaderCacheDatabase cache;
    cache.Upsert(vertexInput, vertexOutput, "sha256:shader-source", "dxc-1.9");
    cache.Upsert(pixelInput, pixelOutput, "sha256:shader-source", "dxc-1.9");
    ASSERT_TRUE(cache.Save(databasePath));

    NLS::Render::ShaderCacheDatabase loaded;
    ASSERT_TRUE(loaded.Load(databasePath));

    const auto* vertex = loaded.Find(
        "cache-key-vs",
        NLS::Render::ShaderCompilationStage::Vertex,
        NLS::Render::ShaderTargetPlatform::DXIL);
    ASSERT_NE(vertex, nullptr);
    EXPECT_EQ(vertex->assetPath, ":Shaders/Deferred.hlsl");
    EXPECT_EQ(vertex->entryPoint, "VSMain");
    EXPECT_EQ(vertex->artifactPath, "Library/ShaderCache/cache-key-vs.dxil");
    EXPECT_EQ(vertex->status, NLS::Render::ShaderCompilationStatus::Succeeded);
    EXPECT_EQ(vertex->dependencyCount, 1u);

    const auto* failed = loaded.Find(
        "cache-key-ps",
        NLS::Render::ShaderCompilationStage::Pixel,
        NLS::Render::ShaderTargetPlatform::DXIL);
    ASSERT_NE(failed, nullptr);
    EXPECT_EQ(failed->status, NLS::Render::ShaderCompilationStatus::Failed);
    EXPECT_EQ(failed->diagnostics, "missing texture binding");
    EXPECT_TRUE(failed->artifactPath.empty());
    EXPECT_EQ(loaded.GetStats().failedRecords, 1u);
    EXPECT_EQ(loaded.GetStats().succeededRecords, 1u);

    loaded.RemoveByAssetPath(":Shaders/Deferred.hlsl");
    EXPECT_EQ(loaded.GetStats().totalRecords, 0u);

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderCompilerPersistsConfiguredShaderCacheDatabase)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_compiler_cache_" + NLS::Guid::New().ToString());
    const auto databasePath = root / "Library" / "ShaderCache" / "ShaderCache.tsv";

    NLS::Render::ShaderCompiler compiler(
        std::make_unique<PersistentShaderCompilerBackend>());
    compiler.SetCacheDatabasePath(databasePath.string());

    auto input = MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain");
    input.assetPath = ":Shaders/Deferred.hlsl";
    input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;

    const auto output = compiler.Compile(input);
    ASSERT_EQ(output.status, NLS::Render::ShaderCompilationStatus::Succeeded);

    NLS::Render::ShaderCacheDatabase loaded;
    ASSERT_TRUE(loaded.Load(databasePath));
    const auto* record = loaded.Find(
        output.cacheKey,
        NLS::Render::ShaderCompilationStage::Vertex,
        NLS::Render::ShaderTargetPlatform::DXIL);
    ASSERT_NE(record, nullptr);
    EXPECT_EQ(record->assetPath, ":Shaders/Deferred.hlsl");
    EXPECT_EQ(record->artifactPath, "Library/ShaderCache/persistent-VSMain.dxil");
    EXPECT_EQ(record->toolchainIdentity, "PersistentShaderCompilerBackend");
    EXPECT_EQ(record->dependencyCount, 2u);

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderCompilerConfiguredCacheDatabasePassesArtifactDirectoryToBackend)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_compiler_artifact_option_" + NLS::Guid::New().ToString());
    const auto databasePath = root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv";
    const auto expectedArtifactDirectory = databasePath.parent_path();

    NLS::Render::ShaderCompiler compiler(
        std::make_unique<ArtifactDirectoryEchoBackend>());
    compiler.SetCacheDatabasePath(databasePath.string());

    const auto output = compiler.Compile(
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain"));

    ASSERT_EQ(output.status, NLS::Render::ShaderCompilationStatus::Succeeded);
    EXPECT_EQ(
        NormalizeComparablePath(std::filesystem::path(output.diagnostics)),
        NormalizeComparablePath(expectedArtifactDirectory));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderCompilerBareCacheDatabasePathUsesCurrentDirectoryForArtifacts)
{
    const auto root = std::filesystem::current_path() / "tmp" / ("nullus_shader_compiler_bare_cache_path_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    {
        const ScopedCurrentPath scopedCurrentPath(root);

        NLS::Render::ShaderCompiler compiler(
            std::make_unique<ArtifactDirectoryEchoBackend>());
        compiler.SetCacheDatabasePath("ShaderCache.tsv");

        const auto output = compiler.Compile(
            MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain"));

        ASSERT_EQ(output.status, NLS::Render::ShaderCompilationStatus::Succeeded);
        EXPECT_EQ(std::filesystem::path(output.diagnostics), std::filesystem::path("."));
        EXPECT_TRUE(std::filesystem::exists(root / "ShaderCache.tsv"));
    }
    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderCompilerWithoutCacheDatabaseLeavesBackendArtifactDirectoryUnset)
{
    NLS::Render::ShaderCompiler compiler(
        std::make_unique<ArtifactDirectoryEchoBackend>());

    const auto output = compiler.Compile(
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain"));

    ASSERT_EQ(output.status, NLS::Render::ShaderCompilationStatus::Succeeded);
    EXPECT_TRUE(output.diagnostics.empty());
}

TEST(ShaderCompilerTests, ShaderCompilerCompileBatchPassesConfiguredArtifactDirectoryToBackend)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_compiler_batch_artifact_option_" + NLS::Guid::New().ToString());
    const auto databasePath = root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv";
    const auto expectedArtifactDirectory = databasePath.parent_path();

    NLS::Render::ShaderCompiler compiler(
        std::make_unique<ArtifactDirectoryEchoBackend>());
    compiler.SetCacheDatabasePath(databasePath.string());

    const std::vector<NLS::Render::ShaderCompilationInput> inputs = {
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain"),
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Pixel, "PSMain")
    };

    const auto outputs = compiler.CompileBatch(inputs);

    ASSERT_EQ(outputs.size(), inputs.size());
    for (const auto& output : outputs)
    {
        ASSERT_EQ(output.status, NLS::Render::ShaderCompilationStatus::Succeeded);
        EXPECT_EQ(
            NormalizeComparablePath(std::filesystem::path(output.diagnostics)),
            NormalizeComparablePath(expectedArtifactDirectory));
    }

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderCompilerReflectPassesConfiguredArtifactDirectoryToBackend)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_compiler_reflect_artifact_option_" + NLS::Guid::New().ToString());
    const auto databasePath = root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv";
    const auto expectedArtifactDirectory = databasePath.parent_path();

    NLS::Render::ShaderCompiler compiler(
        std::make_unique<ArtifactDirectoryEchoBackend>());
    compiler.SetCacheDatabasePath(databasePath.string());

    const auto reflection = compiler.Reflect(
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain"));

    ASSERT_EQ(reflection.constantBuffers.size(), 1u);
    EXPECT_EQ(
        NormalizeComparablePath(std::filesystem::path(reflection.constantBuffers[0].name)),
        NormalizeComparablePath(expectedArtifactDirectory));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderCompilerReflectWithCompiledOutputPassesConfiguredArtifactDirectoryToBackend)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_compiler_reflect_output_artifact_option_" + NLS::Guid::New().ToString());
    const auto databasePath = root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv";
    const auto expectedArtifactDirectory = databasePath.parent_path();

    NLS::Render::ShaderCompiler compiler(
        std::make_unique<ArtifactDirectoryEchoBackend>());
    compiler.SetCacheDatabasePath(databasePath.string());

    NLS::Render::ShaderCompilationOutput compiledOutput;
    compiledOutput.status = NLS::Render::ShaderCompilationStatus::Succeeded;
    compiledOutput.artifactPath = (expectedArtifactDirectory / "VSMain.dxil").string();

    const auto reflection = compiler.Reflect(
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain"),
        compiledOutput);

    ASSERT_EQ(reflection.constantBuffers.size(), 1u);
    EXPECT_EQ(
        NormalizeComparablePath(std::filesystem::path(reflection.constantBuffers[0].name)),
        NormalizeComparablePath(expectedArtifactDirectory));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, DxcReflectionParsesBindingsAroundLongNonTableLines)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_reflection_long_line_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};

    const auto artifactPath = root / "shader.dxil";
    {
        std::ofstream dump(root / "shader.dxil.reflect.txt", std::ios::binary);
        dump << "; Resource Bindings:\n"
                "; Name          Type      Format  Dim  ID  HLSL Bind  Count\n"
                "; Albedo        texture   f32     2d   T0  t3,space1  2\n";
        dump << "%long = call";
        for (int index = 0; index < 4096; ++index)
            dump << "  value";
        dump << '\n' << "; LinearSampler sampler NA  NA  S0  s4  1\n";
    }

    NLS::Render::ShaderCompilationOutput output;
    output.status = NLS::Render::ShaderCompilationStatus::Succeeded;
    output.artifactPath = artifactPath.string();
    NLS::Render::ShaderCompiler compiler;
    const auto reflection = compiler.Reflect(
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Pixel, "PSMain"), output);
    ASSERT_EQ(reflection.properties.size(), 2u);
    EXPECT_EQ(reflection.properties[0].name, "Albedo");
    EXPECT_EQ(reflection.properties[0].bindingIndex, 3u);
    EXPECT_EQ(reflection.properties[0].bindingSpace, 1u);
    EXPECT_EQ(reflection.properties[0].arraySize, 2);
    EXPECT_EQ(reflection.properties[1].name, "LinearSampler");
    EXPECT_EQ(reflection.properties[1].bindingIndex, 4u);
}

TEST(ShaderCompilerTests, ShaderCompilerReflectBatchPassesConfiguredArtifactDirectoryToBackend)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_compiler_reflect_batch_artifact_option_" + NLS::Guid::New().ToString());
    const auto databasePath = root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv";
    const auto expectedArtifactDirectory = databasePath.parent_path();

    NLS::Render::ShaderCompiler compiler(
        std::make_unique<ArtifactDirectoryEchoBackend>());
    compiler.SetCacheDatabasePath(databasePath.string());

    std::vector<NLS::Render::ShaderReflectionInput> inputs;
    for (const auto& input : {
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain"),
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Pixel, "PSMain") })
    {
        NLS::Render::ShaderCompilationOutput output;
        output.status = NLS::Render::ShaderCompilationStatus::Succeeded;
        output.artifactPath = (expectedArtifactDirectory / (input.options.entryPoint + ".dxil")).string();
        inputs.push_back({ input, output });
    }

    const auto reflections = compiler.ReflectBatch(inputs);

    ASSERT_EQ(reflections.size(), inputs.size());
    for (const auto& reflection : reflections)
    {
        ASSERT_EQ(reflection.constantBuffers.size(), 1u);
        EXPECT_EQ(
            NormalizeComparablePath(std::filesystem::path(reflection.constantBuffers[0].name)),
            NormalizeComparablePath(expectedArtifactDirectory));
    }

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderCompilerConfiguredCacheDatabasePlacesDxilArtifactInProjectLibrary)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_compiler_artifact_library_" + NLS::Guid::New().ToString());
    const auto shaderPath = root / "App" / "Assets" / "Engine" / "Shaders" / "LibraryCacheTest.hlsl";
    const auto databasePath = root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv";
    const auto expectedArtifactDirectory = databasePath.parent_path();
    WriteTinyVertexShaderFile(shaderPath);

    NLS::Render::ShaderCompiler compiler;
    compiler.SetCacheDatabasePath(databasePath.string());

    auto input = MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain");
    input.assetPath = shaderPath.string();
    input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
    input.options.targetProfile = "vs_6_0";

    const auto output = compiler.Compile(input);
    if (output.status != NLS::Render::ShaderCompilationStatus::Succeeded &&
        IsDxcUnavailableDiagnostic(output.diagnostics))
    {
        std::filesystem::remove_all(root);
        GTEST_SKIP() << "DXC is unavailable for configured shader artifact path coverage.";
    }

    ASSERT_EQ(output.status, NLS::Render::ShaderCompilationStatus::Succeeded)
        << output.diagnostics;
    ASSERT_FALSE(output.artifactPath.empty());
    EXPECT_EQ(
        NormalizeComparablePath(std::filesystem::path(output.artifactPath).parent_path()),
        NormalizeComparablePath(expectedArtifactDirectory));
    EXPECT_TRUE(std::filesystem::exists(output.artifactPath));
    EXPECT_TRUE(std::filesystem::exists(databasePath));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderCompilerConfiguredCacheDatabasePlacesSpirvArtifactInProjectLibrary)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_compiler_spirv_artifact_library_" + NLS::Guid::New().ToString());
    const auto shaderPath = root / "App" / "Assets" / "Engine" / "Shaders" / "LibraryCacheSpirvTest.hlsl";
    const auto databasePath = root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv";
    const auto expectedArtifactDirectory = databasePath.parent_path();
    WriteTinyVertexShaderFile(shaderPath);

    NLS::Render::ShaderCompiler compiler;
    compiler.SetCacheDatabasePath(databasePath.string());

    auto input = MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain");
    input.assetPath = shaderPath.string();
    input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::SPIRV;
    input.options.targetProfile = "vs_6_0";

    const auto output = compiler.Compile(input);
    if (output.status != NLS::Render::ShaderCompilationStatus::Succeeded &&
        IsDxcUnavailableDiagnostic(output.diagnostics))
    {
        std::filesystem::remove_all(root);
        GTEST_SKIP() << "DXC is unavailable for configured SPIR-V artifact path coverage.";
    }

    ASSERT_EQ(output.status, NLS::Render::ShaderCompilationStatus::Succeeded)
        << output.diagnostics;
    ASSERT_FALSE(output.artifactPath.empty());
    EXPECT_EQ(
        NormalizeComparablePath(std::filesystem::path(output.artifactPath).parent_path()),
        NormalizeComparablePath(expectedArtifactDirectory));
    EXPECT_EQ(std::filesystem::path(output.artifactPath).extension(), ".spv");
    EXPECT_TRUE(std::filesystem::exists(output.artifactPath));
    EXPECT_TRUE(std::filesystem::exists(databasePath));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ParallelNativeCompilesShareANewArtifactDirectory)
{
    using namespace NLS::Render;
    const auto root = std::filesystem::temp_directory_path() / ("NullusShaderParallel-" + NLS::Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup()
        {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } cleanup{root};
    const auto source = root / "Shared.hlsl";
    WriteTinyVertexShaderFile(source);
    if (IsNativeDxcUnavailableForShader(source))
        GTEST_SKIP() << "Native DXC is unavailable.";

    const auto cache = root / "Library" / "ShaderCache";
    std::vector<ShaderCompilationInput> inputs;
    for (size_t i = 0; i < 6u; ++i)
    {
        auto input = MakeShaderInput(ShaderCompilationStage::Vertex, "VSMain");
        const auto path = root / ("Stage" + std::to_string(i) + ".hlsl");
        WriteTinyVertexShaderFile(path);
        input.assetPath = path.string();
        input.options.targetPlatform = ShaderTargetPlatform::DXIL;
        input.options.targetProfile = "vs_6_0";
        input.options.artifactDirectory = cache.string();
        inputs.push_back(std::move(input));
    }
    ASSERT_FALSE(std::filesystem::exists(cache));
    ShaderCompiler compiler;
    const auto outputs = compiler.CompileBatch(inputs);
    ASSERT_EQ(outputs.size(), inputs.size());
    for (const auto& output : outputs)
    {
        ASSERT_EQ(output.status, ShaderCompilationStatus::Succeeded) << output.diagnostics;
        EXPECT_FALSE(output.bytecode.empty());
        EXPECT_TRUE(std::filesystem::is_regular_file(output.artifactPath));
        EXPECT_EQ(NormalizeComparablePath(std::filesystem::path(output.artifactPath).parent_path()),
                  NormalizeComparablePath(cache));
    }
}

TEST(ShaderCompilerTests, ShaderCompilerConfiguredArtifactDirectoryConflictReturnsFailureDiagnostic)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_compiler_artifact_dir_conflict_" + NLS::Guid::New().ToString());
    const auto shaderPath = root / "App" / "Assets" / "Engine" / "Shaders" / "LibraryCacheConflictTest.hlsl";
    const auto artifactDirectory = root / "Project" / "Library" / "ShaderCache";
    const auto databasePath = artifactDirectory / "ShaderCache.tsv";
#if defined(_WIN32)
    const auto fakeDxcPath = root / "Tools" / "FakeDXC" / "dxc.exe";
#else
    const auto fakeDxcPath = root / "Tools" / "FakeDXC" / "dxc";
#endif
    WriteTinyVertexShaderFile(shaderPath);
    std::filesystem::create_directories(fakeDxcPath.parent_path());
    {
        std::ofstream fakeDxc(fakeDxcPath, std::ios::binary);
        fakeDxc << "fake dxc";
    }
#if !defined(_WIN32)
    std::error_code permissionError;
    std::filesystem::permissions(
        fakeDxcPath,
        std::filesystem::perms::owner_exec | std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::add,
        permissionError);
    ASSERT_FALSE(permissionError) << permissionError.message();
#endif
    std::filesystem::create_directories(artifactDirectory.parent_path());
    {
        std::ofstream conflict(artifactDirectory, std::ios::binary);
        conflict << "not a directory";
    }
    const ScopedEnvironmentVariable scopedDxcPath("DXC_PATH", fakeDxcPath.string());

    NLS::Render::ShaderCompiler compiler;
    compiler.SetCacheDatabasePath(databasePath.string());

    auto input = MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain");
    input.assetPath = shaderPath.string();
    input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
    input.options.targetProfile = "vs_6_0";

#if !defined(_WIN32)
    // The explicit test executable is intentionally a stub. Native Unix DXC
    // probing rejects it, so keep this contract test focused on artifact path
    // validation by skipping when the platform cannot execute the stub.
    if (IsNativeDxcUnavailableForShader(shaderPath))
    {
        std::filesystem::remove_all(root);
        GTEST_SKIP() << "Native dxc is unavailable for artifact directory conflict coverage.";
    }
#endif

    NLS::Render::ShaderCompilationOutput output;
    EXPECT_NO_THROW(output = compiler.Compile(input));

    EXPECT_EQ(output.status, NLS::Render::ShaderCompilationStatus::Failed);
    EXPECT_NE(output.diagnostics.find("Failed to create shader artifact directory"), std::string::npos)
        << output.diagnostics;
    EXPECT_TRUE(output.artifactPath.empty());

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderCompilerCacheDatabaseKeepsConcurrentStageRecords)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_compiler_cache_concurrent_" + NLS::Guid::New().ToString());
    const auto databasePath = root / "Library" / "ShaderCache" / "ShaderCache.tsv";

    NLS::Render::ShaderCompiler compiler(
        std::make_unique<PersistentShaderCompilerBackend>());
    compiler.SetCacheDatabasePath(databasePath.string());

    std::vector<NLS::Render::ShaderCompilationInput> inputs = {
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain"),
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Pixel, "PSMain"),
        MakeShaderInput(NLS::Render::ShaderCompilationStage::Compute, "CSMain")
    };
    for (auto& input : inputs)
    {
        input.assetPath = ":Shaders/Deferred.hlsl";
        input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
    }

    const auto outputs = compiler.CompileBatch(inputs);
    ASSERT_EQ(outputs.size(), inputs.size());

    NLS::Render::ShaderCacheDatabase loaded;
    ASSERT_TRUE(loaded.Load(databasePath));
    EXPECT_EQ(loaded.GetStats().succeededRecords, 3u);
    EXPECT_NE(loaded.Find(
        "persistent-VSMain",
        NLS::Render::ShaderCompilationStage::Vertex,
        NLS::Render::ShaderTargetPlatform::DXIL), nullptr);
    EXPECT_NE(loaded.Find(
        "persistent-PSMain",
        NLS::Render::ShaderCompilationStage::Pixel,
        NLS::Render::ShaderTargetPlatform::DXIL), nullptr);
    EXPECT_NE(loaded.Find(
        "persistent-CSMain",
        NLS::Render::ShaderCompilationStage::Compute,
        NLS::Render::ShaderTargetPlatform::DXIL), nullptr);

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderCacheDatabasePathPrefersConfiguredProjectLibrary)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_cache_root_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto engineShader = root / "App" / "Assets" / "Engine" / "Shaders" / "Standard.hlsl";

    const auto databasePath = NLS::Render::ShaderLoader::GetCacheDatabasePath(
        engineShader.string(),
        projectAssets);

    EXPECT_EQ(
        NormalizeComparablePath(databasePath),
        NormalizeComparablePath(root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv"));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderCacheDatabasePathDoesNotInferAppLibraryForDirectEngineShader)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_app_cache_root_" + NLS::Guid::New().ToString());
    const auto engineShader = root / "App" / "Assets" / "Engine" / "Shaders" / "Standard.hlsl";

    const auto databasePath = NLS::Render::ShaderLoader::GetCacheDatabasePath(
        engineShader.string());

    EXPECT_TRUE(databasePath.empty());

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderCacheDatabasePathDoesNotInferAppLibraryCaseInsensitively)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_app_cache_case_root_" + NLS::Guid::New().ToString());
    const auto engineShader = root / "app" / "Assets" / "Engine" / "Shaders" / "Standard.hlsl";

    const auto databasePath = NLS::Render::ShaderLoader::GetCacheDatabasePath(
        engineShader.string());

    EXPECT_TRUE(databasePath.empty());

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderCacheDatabasePathKeepsDirectNonAppAssetFallback)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_non_app_cache_root_" + NLS::Guid::New().ToString());
    const auto projectShader = root / "StandaloneProject" / "Assets" / "Shaders" / "Standard.hlsl";

    const auto databasePath = NLS::Render::ShaderLoader::GetCacheDatabasePath(
        projectShader.string());

    EXPECT_EQ(
        NormalizeComparablePath(databasePath),
        NormalizeComparablePath(root / "StandaloneProject" / "Library" / "ShaderCache" / "ShaderCache.tsv"));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderCacheDatabasePathKeepsProjectNamedAppFallback)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_project_named_app_cache_root_" + NLS::Guid::New().ToString());
    const auto projectShader = root / "App" / "Assets" / "Shaders" / "Standard.hlsl";

    const auto databasePath = NLS::Render::ShaderLoader::GetCacheDatabasePath(
        projectShader.string());

    EXPECT_EQ(
        NormalizeComparablePath(databasePath),
        NormalizeComparablePath(root / "App" / "Library" / "ShaderCache" / "ShaderCache.tsv"));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderDefaultProjectAssetsRootRoutesDirectEngineShaderToProjectLibrary)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_default_project_root_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto engineShader = root / "App" / "Assets" / "Engine" / "Shaders" / "DebugPrimitive.hlsl";
    const ScopedShaderLoaderProjectAssetsRoot scopedRoot(projectAssets);

    const auto databasePath = NLS::Render::ShaderLoader::GetCacheDatabasePath(
        engineShader.string());

    EXPECT_EQ(
        NormalizeComparablePath(databasePath),
        NormalizeComparablePath(root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv"));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderManagerProvideAssetPathsConfiguresShaderLoaderDefaultProjectLibrary)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_manager_default_project_root_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto engineAssets = (root / "App" / "Assets" / "Engine").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto engineShader = root / "App" / "Assets" / "Engine" / "Shaders" / "DebugPrimitive.hlsl";
    const ScopedShaderManagerAssetPaths scopedPaths(projectAssets, engineAssets);

    const auto databasePath = NLS::Render::ShaderLoader::GetCacheDatabasePath(
        engineShader.string());

    EXPECT_EQ(
        NormalizeComparablePath(databasePath),
        NormalizeComparablePath(root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv"));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderCreateRoutesConfiguredEngineShaderCacheToProjectLibrary)
{
    NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();

    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_create_no_app_library_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto engineShader = root / "App" / "Assets" / "Engine" / "Shaders" / "DebugPrimitive.hlsl";
    const ScopedTrustedBuiltInShaderAssetsRoot scopedTrustedRoot(
        (root / "App" / "Assets" / "Engine").string());
    std::filesystem::create_directories(engineShader.parent_path());
    std::filesystem::create_directories(root / "Project" / "Assets");
    std::ofstream shaderFile(engineShader, std::ios::binary);
    shaderFile
        << "struct VSOutput { float4 position : SV_Position; };\n"
        << "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
        << "    VSOutput output;\n"
        << "    output.position = float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
        << "    return output;\n"
        << "}\n"
        << "float4 PSMain(VSOutput input) : SV_Target0 {\n"
        << "    return float4(1.0f, 1.0f, 1.0f, 1.0f);\n"
        << "}\n";
    shaderFile.close();

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(
        engineShader.string(),
        projectAssets);

    ASSERT_NE(shader, nullptr);
    const auto projectCachePath = root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv";
    EXPECT_EQ(
        NormalizeComparablePath(NLS::Render::ShaderLoader::GetCacheDatabasePath(
            engineShader.string(),
            projectAssets)),
        NormalizeComparablePath(projectCachePath));
    if (!std::filesystem::exists(projectCachePath))
    {
        if (IsNativeDxcUnavailableForShader(engineShader))
        {
            NLS::Render::ShaderLoader::Destroy(shader);
            std::filesystem::remove_all(root);
            GTEST_SKIP() << "DXC is unavailable for shader loader cache routing coverage.";
        }
    }

    EXPECT_TRUE(std::filesystem::exists(projectCachePath));
    EXPECT_FALSE(std::filesystem::exists(root / "App" / "Library" / "ShaderCache" / "ShaderCache.tsv"));
    EXPECT_FALSE(std::filesystem::exists(root / "App" / "Library"));

    NLS::Render::ShaderLoader::Destroy(shader);
    std::filesystem::remove_all(root);
}

namespace
{
class BuiltInShaderReuseTests : public testing::Test
{
protected:
    using Loader = NLS::Render::ShaderLoader;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("nullus_shader_reuse_" + NLS::Guid::New().ToString());
    const std::filesystem::path engine = root / "App" / "Assets" / "Engine";
    const std::filesystem::path source = engine / "Shaders" / "Shared.hlsl";
    const std::filesystem::path nested = source.parent_path() / "Value.hlsli";
    const std::string assets = (root / "Project" / "Assets").string();
    const ScopedTrustedBuiltInShaderAssetsRoot trustedRoot{engine.string()};
    std::shared_ptr<NLS::Render::Shader> first;

    void SetUp() override
    {
        NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();
        std::filesystem::create_directories(source.parent_path());
        std::filesystem::create_directories(assets);
        std::ofstream(source) << "#include \"Position.hlsli\"\n"
                                 "float4 VSMain() : SV_Position { return Position(); }\n";
        std::ofstream(source.parent_path() / "Position.hlsli")
            << "#include \"Value.hlsli\"\n"
               "float4 Position() { return float4(VALUE, 0, 0, 1); }\n";
        std::ofstream(nested) << "#define VALUE 1\n";
        first = Load(assets);
        ASSERT_TRUE(first);
        if (first->GetCompiledArtifacts().empty() && IsNativeDxcUnavailableForShader(source))
            GTEST_SKIP() << "DXC is unavailable for built-in shader reuse coverage.";
        ASSERT_EQ(first->GetCompiledArtifacts().size(), 2u);
    }

    void TearDown() override
    {
        first.reset();
        std::filesystem::remove_all(root);
    }

    std::shared_ptr<NLS::Render::Shader> Load(const std::string& project) const
    {
        return {Loader::CreateBuiltInHlsl(source.string(), project), [](NLS::Render::Shader* shader)
                {
                    Loader::Destroy(shader);
                }};
    }
};

TEST_F(BuiltInShaderReuseTests, SharesLiveDataWithoutRetainingTheLastInstance)
{
    auto second = Load(assets);
    ASSERT_TRUE(second);
    EXPECT_NE(first->GetInstanceId(), second->GetInstanceId());
    EXPECT_EQ(first->GetReflectionSnapshot(), second->GetReflectionSnapshot());
    std::weak_ptr<const NLS::Render::ShaderReflection> data = first->GetReflectionSnapshot();
    first.reset();
    EXPECT_EQ(data.lock(), second->GetReflectionSnapshot());
    second.reset();
    EXPECT_TRUE(data.expired());
}

TEST_F(BuiltInShaderReuseTests, ReloadChecksNestedIncludeContentsAndLeavesOtherInstancesIntact)
{
    auto second = Load(assets);
    ASSERT_TRUE(second);
    ASSERT_EQ(first->GetReflectionSnapshot(), second->GetReflectionSnapshot());
    const auto generation = first->GetGeneration();
    const auto original = first->GetCompiledArtifacts();
    ASSERT_EQ(original.size(), 2u);

    const auto timestamp = std::filesystem::last_write_time(nested);
    std::ofstream(nested) << "#define VALUE 2\n";
    std::filesystem::last_write_time(nested, timestamp);
    Loader::RecompileBuiltInHlsl(*second, source.string(), assets);

    EXPECT_EQ(first->GetGeneration(), generation);
    EXPECT_EQ(second->GetGeneration(), generation + 1u);
    const auto refreshed = second->GetCompiledArtifacts();
    ASSERT_EQ(refreshed.size(), original.size());
    const auto retained = first->GetCompiledArtifacts();
    ASSERT_EQ(retained.size(), original.size());
    for (size_t i = 0; i < original.size(); ++i)
    {
        EXPECT_NE(refreshed[i].output.cacheKey, original[i].output.cacheKey);
        EXPECT_NE(refreshed[i].output.bytecode, original[i].output.bytecode);
        EXPECT_EQ(retained[i].output.bytecode, original[i].output.bytecode);
    }
}

TEST_F(BuiltInShaderReuseTests, RestoresMissingProjectIndexBeforeSharingAgain)
{
    const auto database = root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv";
    ASSERT_TRUE(std::filesystem::remove(database));
    auto recovered = Load(assets);
    ASSERT_TRUE(recovered);
    EXPECT_TRUE(std::filesystem::exists(database));
    EXPECT_NE(first->GetReflectionSnapshot(), recovered->GetReflectionSnapshot());
    auto next = Load(assets);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->GetReflectionSnapshot(), recovered->GetReflectionSnapshot());
}

TEST_F(BuiltInShaderReuseTests, RestoresMissingArtifactsAndUsesEachProjectCache)
{
    const auto original = first->GetCompiledArtifacts();
    ASSERT_EQ(original.size(), 2u);
    const auto& file = original.front().output.artifactPath;
    ASSERT_EQ(NormalizeComparablePath(std::filesystem::path(file).parent_path()),
              NormalizeComparablePath(root / "Project" / "Library" / "ShaderCache"));
    ASSERT_TRUE(std::filesystem::remove(file));
    auto recovered = Load(assets);
    ASSERT_TRUE(recovered);
    EXPECT_TRUE(std::filesystem::exists(file));
    EXPECT_NE(recovered->GetReflectionSnapshot(), first->GetReflectionSnapshot());

    const auto otherAssets = (root / "Other" / "Assets").string();
    std::filesystem::create_directories(otherAssets);
    auto other = Load(otherAssets);
    ASSERT_TRUE(other);
    EXPECT_NE(other->GetReflectionSnapshot(), recovered->GetReflectionSnapshot());
    const auto artifacts = other->GetCompiledArtifacts();
    ASSERT_EQ(artifacts.size(), original.size());
    EXPECT_NE(artifacts.front().output.artifactPath, file);
    EXPECT_TRUE(std::filesystem::exists(Loader::GetCacheDatabasePath(source.string(), otherAssets)));
}
} // namespace

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslWithoutActiveDriverDoesNotGenerateOpenGLFallback)
{
    NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();

    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_no_driver_no_glsl_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto engineShader = root / "App" / "Assets" / "Engine" / "Shaders" / "NoDriver.hlsl";
    const ScopedTrustedBuiltInShaderAssetsRoot scopedTrustedRoot(
        (root / "App" / "Assets" / "Engine").string());
    std::filesystem::create_directories(engineShader.parent_path());
    std::filesystem::create_directories(root / "Project" / "Assets");
    std::ofstream shaderFile(engineShader, std::ios::binary);
    shaderFile
        << "struct VSOutput { float4 position : SV_Position; };\n"
        << "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
        << "    VSOutput output;\n"
        << "    output.position = float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
        << "    return output;\n"
        << "}\n"
        << "float4 PSMain(VSOutput input) : SV_Target0 {\n"
        << "    return float4(1.0f, 1.0f, 1.0f, 1.0f);\n"
        << "}\n";
    shaderFile.close();

    if (IsNativeDxcUnavailableForShader(engineShader))
    {
        std::filesystem::remove_all(root);
        GTEST_SKIP() << "DXC is unavailable for no-driver built-in HLSL shader loading coverage.";
    }

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(
        engineShader.string(),
        projectAssets);

    ASSERT_NE(shader, nullptr);
    const auto artifacts = shader->GetCompiledArtifacts();
    EXPECT_TRUE(std::any_of(
        artifacts.begin(),
        artifacts.end(),
        [](const NLS::Render::ShaderCompiledArtifact& artifact)
        {
            return artifact.targetPlatform == NLS::Render::ShaderTargetPlatform::DXIL;
        })) << "Headless/no-driver shader loading must compile DXIL artifacts for D3D12 coverage.";
    EXPECT_TRUE(std::any_of(
        artifacts.begin(),
        artifacts.end(),
        [](const NLS::Render::ShaderCompiledArtifact& artifact)
        {
            return artifact.targetPlatform == NLS::Render::ShaderTargetPlatform::SPIRV;
        })) << "Headless/no-driver shader loading must compile SPIR-V artifacts for non-D3D backends.";
    EXPECT_FALSE(std::any_of(
        artifacts.begin(),
        artifacts.end(),
        [](const NLS::Render::ShaderCompiledArtifact& artifact)
        {
            return artifact.targetPlatform == NLS::Render::ShaderTargetPlatform::GLSL;
        })) << "Headless/no-driver tests must not compile OpenGL GLSL fallback artifacts.";

    NLS::Render::ShaderLoader::Destroy(shader);
    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslAllowsPackagedRuntimeSharedEditorShader)
{
    NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();

    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_packaged_runtime_shared_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto shaderPath = root / "App" / "Win64_Release_Runtime_Shared" / "Assets" / "Editor" / "Shaders" / "Grid.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::filesystem::create_directories(root / "Project" / "Assets");
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile
        << "struct VSOutput { float4 position : SV_Position; };\n"
        << "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
        << "    VSOutput output;\n"
        << "    output.position = float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
        << "    return output;\n"
        << "}\n"
        << "float4 PSMain(VSOutput input) : SV_Target0 {\n"
        << "    return float4(1.0f, 1.0f, 1.0f, 1.0f);\n"
        << "}\n";
    shaderFile.close();

    const ScopedTrustedBuiltInShaderAssetsRoot scopedTrustedRoot(
        (root / "App" / "Win64_Release_Runtime_Shared" / "Assets" / "Engine").string());

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(
        shaderPath.string(),
        projectAssets);

    EXPECT_NE(shader, nullptr);
    NLS::Render::ShaderLoader::Destroy(shader);
    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslRejectsBuildOutputEditorShaderWithoutConfiguredRoot)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_build_output_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "TestProject" / "Assets").string() +
        std::string(1, std::filesystem::path::preferred_separator);
    const auto shaderPath = root / "Build" / "bin" / "Release" /
        "Assets" / "Editor" / "Shaders" / "Grid.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::filesystem::create_directories(root / "TestProject" / "Assets");
    std::ofstream(root / "Build" / "bin" / "Release" / "Editor.exe", std::ios::binary).close();
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile << "float4 PSMain() : SV_Target0 { return float4(1, 1, 1, 1); }\n";
    shaderFile.close();

    {
        const ScopedCurrentPath scopedCurrentPath(root / "Build" / "bin" / "Release");
        EXPECT_FALSE(NLS::Render::ShaderLoader::IsBuiltInHlslSourcePath(
            shaderPath.string(),
            projectAssets));
    }
    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslRejectsBuildOutputEditorShaderWithoutConfiguredRootOrExeExtension)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_build_output_no_ext_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "TestProject" / "Assets").string() +
        std::string(1, std::filesystem::path::preferred_separator);
    const auto outputRoot = root / "Build" / "bin" / "Release";
    const auto shaderPath = outputRoot / "Assets" / "Editor" / "Shaders" / "Grid.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::filesystem::create_directories(root / "TestProject" / "Assets");
    std::ofstream(outputRoot / "Editor", std::ios::binary).close();
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile << "float4 PSMain() : SV_Target0 { return float4(1, 1, 1, 1); }\n";
    shaderFile.close();

    {
        const ScopedCurrentPath scopedCurrentPath(outputRoot);
        EXPECT_FALSE(NLS::Render::ShaderLoader::IsBuiltInHlslSourcePath(
            shaderPath.string(),
            projectAssets));
    }
    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslRejectsForgedSourceWorkspaceRoot)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_repo_root_project_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Assets").string() +
        std::string(1, std::filesystem::path::preferred_separator);
    const auto shaderPath = root / "App" / "Assets" / "Engine" / "Shaders" / "DeferredGBuffer.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::filesystem::create_directories(root / "Assets");
    std::filesystem::create_directories(root / "Runtime" / "Rendering" / "Resources" / "Loaders");
    std::filesystem::create_directories(root / "Project" / "Editor");
    std::filesystem::create_directories(root / "Project" / "Game");
    std::ofstream(root / "CMakeLists.txt") << "project(Nullus VERSION 1.0.0 LANGUAGES C CXX)\n";
    std::ofstream(root / "Runtime" / "Rendering" / "Resources" / "Loaders" / "ShaderLoader.cpp").close();
    std::ofstream(root / "Project" / "Editor" / "CMakeLists.txt").close();
    std::ofstream(root / "Project" / "Game" / "CMakeLists.txt").close();
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile << "float4 PSMain() : SV_Target0 { return float4(1, 1, 1, 1); }\n";
    shaderFile.close();

    const ScopedTrustedBuiltInShaderAssetsRoot scopedTrustedRoot({});

    EXPECT_FALSE(NLS::Render::ShaderLoader::IsBuiltInHlslSourcePath(
        shaderPath.string(),
        projectAssets));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslAllowsVerifiedWorkspaceShaderForPreparedExternalProject)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_prepared_external_project_" + NLS::Guid::New().ToString());
    const auto workspaceRoot = root / "Workspace";
    const auto preparedProjectRoot = root / "Benchmarks" / "PreparedProject";
    const auto projectAssets = (preparedProjectRoot / "Assets").string() +
        std::string(1, std::filesystem::path::preferred_separator);
    const auto shaderPath = workspaceRoot / "App" / "Assets" / "Engine" / "Shaders" /
        "DeferredGBuffer.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::filesystem::create_directories(preparedProjectRoot / "Assets");
    std::filesystem::create_directories(workspaceRoot / "Runtime" / "Rendering" / "Resources" / "Loaders");
    std::filesystem::create_directories(workspaceRoot / "Project" / "Editor");
    std::filesystem::create_directories(workspaceRoot / "Project" / "Game");
    std::ofstream(workspaceRoot / "CMakeLists.txt") << "project(Nullus VERSION 1.0.0 LANGUAGES C CXX)\n";
    std::ofstream(workspaceRoot / "Runtime" / "Rendering" / "Resources" / "Loaders" / "ShaderLoader.cpp").close();
    std::ofstream(workspaceRoot / "Project" / "Editor" / "CMakeLists.txt").close();
    std::ofstream(workspaceRoot / "Project" / "Game" / "CMakeLists.txt").close();
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile << "float4 PSMain() : SV_Target0 { return float4(1, 1, 1, 1); }\n";
    shaderFile.close();

    const ScopedTrustedBuiltInShaderAssetsRoot scopedTrustedRoot(
        (workspaceRoot / "App" / "Assets" / "Engine").string());

    {
        const ScopedCurrentPath scopedCurrentPath(preparedProjectRoot);
        EXPECT_TRUE(NLS::Render::ShaderLoader::IsBuiltInHlslSourcePath(
            shaderPath.string(),
            projectAssets));
    }

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, TrustedBuiltInEngineShaderResolverRejectsParentTraversal)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_traversal_" + NLS::Guid::New().ToString());
    const auto engineAssetsRoot = root / "Assets" / "Engine";
    const auto escapedShader = engineAssetsRoot / "Outside.hlsl";
    std::filesystem::create_directories(engineAssetsRoot / "Shaders");
    std::ofstream(escapedShader, std::ios::binary) <<
        "float4 PSMain() : SV_Target0 { return float4(1, 1, 1, 1); }\n";

    const ScopedTrustedBuiltInShaderAssetsRoot scopedTrustedRoot(engineAssetsRoot.string());

    EXPECT_TRUE(NLS::Render::ShaderLoader::ResolveTrustedBuiltInEngineShaderPath(
        "../Outside.hlsl").empty());

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslRejectsProjectLocalAppShaderDirectory)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_rejects_project_local_app_" + NLS::Guid::New().ToString());
    const auto projectRoot = root / "Project";
    const auto projectAssets = (projectRoot / "Assets").string() +
        std::string(1, std::filesystem::path::preferred_separator);
    const auto shaderPath = projectRoot / "App" / "Assets" / "Engine" / "Shaders" / "DeferredGBuffer.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::filesystem::create_directories(projectRoot / "Assets");
    std::filesystem::create_directories(projectRoot / "Runtime");
    std::filesystem::create_directories(projectRoot / "Project");
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile << "float4 PSMain() : SV_Target0 { return float4(1, 1, 1, 1); }\n";
    shaderFile.close();

    EXPECT_FALSE(NLS::Render::ShaderLoader::IsBuiltInHlslSourcePath(
        shaderPath.string(),
        projectAssets));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslRejectsBuildShapedDirectoryWithoutExecutable)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_build_shape_without_exe_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "TestProject" / "Assets").string() +
        std::string(1, std::filesystem::path::preferred_separator);
    const auto fakeOutputRoot = root / "Build" / "bin" / "Release";
    const auto shaderPath = fakeOutputRoot / "Assets" / "Editor" / "Shaders" / "Grid.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::filesystem::create_directories(root / "TestProject" / "Assets");
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile << "float4 PSMain() : SV_Target0 { return float4(1, 1, 1, 1); }\n";
    shaderFile.close();

    {
        const ScopedCurrentPath scopedCurrentPath(fakeOutputRoot);
        EXPECT_FALSE(NLS::Render::ShaderLoader::IsBuiltInHlslSourcePath(
            shaderPath.string(),
            projectAssets));
    }
    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderManagerLoadsPackagedRuntimeSharedEditorShaderAsBuiltInHlsl)
{
    NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();

    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_manager_packaged_runtime_shared_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto engineAssets = (root / "App" / "Win64_Release_Runtime_Shared" / "Assets" / "Engine").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto shaderPath = root / "App" / "Win64_Release_Runtime_Shared" / "Assets" / "Editor" / "Shaders" / "Grid.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::filesystem::create_directories(root / "Project" / "Assets");
    std::filesystem::create_directories(root / "App" / "Win64_Release_Runtime_Shared" / "Assets" / "Engine");
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile
        << "struct VSOutput { float4 position : SV_Position; };\n"
        << "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
        << "    VSOutput output;\n"
        << "    output.position = float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
        << "    return output;\n"
        << "}\n"
        << "float4 PSMain(VSOutput input) : SV_Target0 {\n"
        << "    return float4(1.0f, 1.0f, 1.0f, 1.0f);\n"
        << "}\n";
    shaderFile.close();

    {
        const ScopedShaderManagerAssetPaths scopedPaths(projectAssets, engineAssets);
        NLS::Core::ShaderManager manager;
        auto* shader = manager.LoadResource(shaderPath.string());
        EXPECT_NE(shader, nullptr);
        manager.UnloadResources();
    }

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderCreateWithoutActiveDriverRejectsProjectHlslSource)
{
    NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();

    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_no_driver_artifacts_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto shaderPath = root / "Project" / "Assets" / "Shaders" / "NoDriverPortable.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile
        << "struct VSOutput { float4 position : SV_Position; };\n"
        << "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
        << "    VSOutput output;\n"
        << "    output.position = float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
        << "    return output;\n"
        << "}\n"
        << "float4 PSMain(VSOutput input) : SV_Target0 {\n"
        << "    return float4(1.0f, 1.0f, 1.0f, 1.0f);\n"
        << "}\n";
    shaderFile.close();

    auto* shader = NLS::Render::ShaderLoader::Create(
        shaderPath.string(),
        projectAssets);
    EXPECT_EQ(shader, nullptr);
    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslRejectsProjectSourcePath)
{
    NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();

    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_builtin_rejects_project_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto shaderPath = root / "Project" / "Assets" / "Shaders" / "ProjectSource.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile
        << "struct VSOutput { float4 position : SV_Position; };\n"
        << "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
        << "    VSOutput output;\n"
        << "    output.position = float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
        << "    return output;\n"
        << "}\n"
        << "float4 PSMain(VSOutput input) : SV_Target0 {\n"
        << "    return float4(1.0f, 1.0f, 1.0f, 1.0f);\n"
        << "}\n";
    shaderFile.close();

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(
        shaderPath.string(),
        projectAssets);

    EXPECT_EQ(shader, nullptr);
    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslRejectsProjectEditorShaderWhenCurrentPathIsProjectRoot)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_builtin_rejects_project_cwd_" + NLS::Guid::New().ToString());
    const auto projectRoot = root / "Project";
    const auto projectAssets = (projectRoot / "Assets").string() +
        std::string(1, std::filesystem::path::preferred_separator);
    const auto shaderPath = projectRoot / "Assets" / "Editor" / "Shaders" / "ProjectGrid.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile << "float4 PSMain() : SV_Target0 { return float4(1, 1, 1, 1); }\n";
    shaderFile.close();

    {
        const ScopedCurrentPath scopedCurrentPath(projectRoot);
        EXPECT_FALSE(NLS::Render::ShaderLoader::IsBuiltInHlslSourcePath(
            shaderPath.string(),
            projectAssets));
    }
    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslRejectsBareRelativeShaderAliasPath)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_builtin_alias_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto shaderPath = root / "Shaders" / "Skybox.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::filesystem::create_directories(root / "Project" / "Assets");
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile
        << "struct VSOutput { float4 position : SV_Position; };\n"
        << "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
        << "    VSOutput output;\n"
        << "    output.position = float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
        << "    return output;\n"
        << "}\n"
        << "float4 PSMain(VSOutput input) : SV_Target0 {\n"
        << "    return float4(1.0f, 1.0f, 1.0f, 1.0f);\n"
        << "}\n";
    shaderFile.close();

    NLS::Render::Shader* shader = nullptr;
    {
        const ScopedCurrentPath scopedPath(root);
        shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(
            "Shaders/Skybox.hlsl",
            projectAssets);
    }

    EXPECT_EQ(shader, nullptr);
    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderLoaderBuiltInHlslRejectsPathContainingEngineShaderSubstring)
{
    NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();

    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_loader_builtin_substring_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto shaderPath = root / "Project" / "Assets" / "Foo" / "App" / "Assets" / "Engine" / "Shaders" / "Evil.hlsl";
    std::filesystem::create_directories(shaderPath.parent_path());
    std::ofstream shaderFile(shaderPath, std::ios::binary);
    shaderFile
        << "struct VSOutput { float4 position : SV_Position; };\n"
        << "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
        << "    VSOutput output;\n"
        << "    output.position = float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
        << "    return output;\n"
        << "}\n"
        << "float4 PSMain(VSOutput input) : SV_Target0 {\n"
        << "    return float4(1.0f, 1.0f, 1.0f, 1.0f);\n"
        << "}\n";
    shaderFile.close();

    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(
        shaderPath.string(),
        projectAssets);

    EXPECT_EQ(shader, nullptr);
    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderManagerConfiguredCachePathDoesNotCreateAppLibraryDatabase)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_shader_manager_no_app_library_" + NLS::Guid::New().ToString());
    const auto projectAssets = (root / "Project" / "Assets").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto engineAssets = (root / "App" / "Assets" / "Engine").string() + std::string(1, std::filesystem::path::preferred_separator);
    const auto engineShader = root / "App" / "Assets" / "Engine" / "Shaders" / "DebugPrimitive.hlsl";
    const ScopedShaderManagerAssetPaths scopedPaths(projectAssets, engineAssets);

    NLS::Render::ShaderCompiler compiler(
        std::make_unique<PersistentShaderCompilerBackend>());
    compiler.SetCacheDatabasePath(
        NLS::Render::ShaderLoader::GetCacheDatabasePath(engineShader.string()));

    auto input = MakeShaderInput(NLS::Render::ShaderCompilationStage::Vertex, "VSMain");
    input.assetPath = engineShader.string();
    input.options.targetPlatform = NLS::Render::ShaderTargetPlatform::DXIL;
    const auto output = compiler.Compile(input);

    ASSERT_EQ(output.status, NLS::Render::ShaderCompilationStatus::Succeeded);
    EXPECT_TRUE(std::filesystem::exists(root / "Project" / "Library" / "ShaderCache" / "ShaderCache.tsv"));
    EXPECT_FALSE(std::filesystem::exists(root / "App" / "Library" / "ShaderCache" / "ShaderCache.tsv"));
    EXPECT_FALSE(std::filesystem::exists(root / "App" / "Library"));

    std::filesystem::remove_all(root);
}

TEST(ShaderCompilerTests, ShaderCompilerProcessCancellationReturnsDiagnostics)
{
    std::atomic_bool cancelled{ true };
    NLS::Render::ShaderProcessOptions options;
    options.timeoutMilliseconds = 2000u;
    options.cancellationFlag = &cancelled;

#if defined(_WIN32)
    const auto result = NLS::Render::ExecuteShaderCompilerProcess(
        "cmd.exe",
        { "/C", "echo should-not-run" },
        options);
#else
    const auto result = NLS::Render::ExecuteShaderCompilerProcess(
        "/bin/sh",
        { "-c", "printf should-not-run" },
        options);
#endif

    EXPECT_EQ(result.status, NLS::Render::ShaderProcessStatus::Cancelled);
    EXPECT_NE(result.diagnostics.find("cancelled"), std::string::npos);
    EXPECT_TRUE(result.output.empty());
}
