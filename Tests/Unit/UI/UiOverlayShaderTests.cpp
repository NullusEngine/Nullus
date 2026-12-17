#include <gtest/gtest.h>

#include <Rendering/ShaderCompiler/ShaderCompiler.h>

#include <filesystem>
#include <string>

namespace
{
    namespace R = NLS::Render;
}

TEST(UiOverlayShaderTests, CompilesForDxilAndSpirv)
{
    const auto shaderPath =
        std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine/Shaders/RHIUiOverlay.hlsl";
    if (!std::filesystem::is_regular_file(shaderPath))
        GTEST_SKIP() << "overlay shader source is unavailable";

    R::ShaderCompiler compiler;
    const auto root = std::filesystem::path(NLS_BUILD_DIR) / "ui-overlay-shader-artifacts";

    for (const bool pixel : { false, true })
    {
        for (const auto platform : { R::ShaderTargetPlatform::DXIL, R::ShaderTargetPlatform::SPIRV })
        {
            R::ShaderCompilationInput input;
            input.assetPath = shaderPath.string();
            input.stage = pixel ? R::ShaderCompilationStage::Pixel
                                : R::ShaderCompilationStage::Vertex;
            input.options.targetPlatform = platform;
            input.options.entryPoint = pixel ? "PSMain" : "VSMain";
            // dxc still requires a shader model for SPIR-V; it only controls
            // the source's shader-model feature set.
            input.options.targetProfile = pixel ? "ps_6_0" : "vs_6_0";
            // The overlay shader selects its uniform path on this define.
            if (platform == R::ShaderTargetPlatform::SPIRV)
                input.options.macros.push_back({ "NLS_SPIRV", "1" });
            input.options.artifactDirectory = root.string();
            const auto binary = compiler.Compile(input);
            EXPECT_EQ(binary.status, R::ShaderCompilationStatus::Succeeded)
                << (pixel ? "pixel" : "vertex") << " stage: " << binary.diagnostics;
        }
    }
}
