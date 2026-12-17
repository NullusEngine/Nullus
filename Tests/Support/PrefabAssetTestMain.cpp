#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include <gtest/gtest.h>

#include "AssemblyEngine.h"
#include "Rendering/Resources/Loaders/ShaderLoader.h"

int main(int argc, char** argv)
{
    std::error_code error;
    std::filesystem::current_path(std::filesystem::path(NLS_ROOT_DIR), error);
    const auto* configuredTempRoot = std::getenv("NLS_TEST_TEMP_DIR");
    const auto testTempRoot = configuredTempRoot && *configuredTempRoot
        ? std::filesystem::path(configuredTempRoot)
        : std::filesystem::path(NLS_BUILD_DIR) / "tmp" / "test-temp";
    std::filesystem::create_directories(testTempRoot, error);
    if (error)
    {
        std::fprintf(stderr, "[prefab-tests] cannot prepare temporary directory %s: %s\n",
            testTempRoot.string().c_str(), error.message().c_str());
        return 1;
    }
#if defined(_WIN32)
    _putenv_s("TMP", testTempRoot.string().c_str());
    _putenv_s("TEMP", testTempRoot.string().c_str());
#else
    setenv("TMPDIR", testTempRoot.c_str(), 1);
#endif
    std::fprintf(stderr, "[prefab-tests] initializing reflection\n");
    std::fflush(stderr);
    NLS::Render::ShaderLoader::SetTrustedBuiltInShaderEngineAssetsPath(
        (std::filesystem::path(NLS_ROOT_DIR) / "App" / "Assets" / "Engine").string());
    NLS::Engine::AssemblyEngine::Initialize();
    std::fprintf(stderr, "[prefab-tests] reflection initialized\n");
    std::fflush(stderr);

    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
