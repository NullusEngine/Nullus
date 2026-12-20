#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>

#include <gtest/gtest.h>
#if defined(_MSC_VER)
#include <eh.h>
#include <windows.h>
#endif

#include "Debug/FileHandler.h"
#include "Jobs/JobDiagnostics.h"
#include "TaskGraph/TaskGraphSystem.h"
#include "Rendering/Resources/Loaders/ShaderLoader.h"
#include "Rendering/Context/RenderingThreadSystem.h"
#include "AssemblyEngine.h"
#include "Math/ExternalReflection.h"

namespace
{
#if defined(_MSC_VER)
    /**
     * Structured exception translated into a C++ exception.
     *
     * Modules that enable SEH translation can otherwise lose an access violation
     * in catch-all diagnostics. This type keeps the code and faulting address.
     * First-party C++ code uses /EHsc: access violations there remain native faults
     * for the debugger, while ordinary C++ failures unwind resource guards.
     */
    class StructuredException final : public std::runtime_error
    {
    public:
        StructuredException(const unsigned long code, void* const address)
            : std::runtime_error(BuildMessage(code, address))
            , m_code(code)
        {
        }

        [[nodiscard]] unsigned long Code() const noexcept { return m_code; }

    private:
        /**
         * Captures the call chain of the faulting thread.
         *
         * The translator runs at the fault point, before any unwind, so the stack
         * still holds the frames that led to the fault. Without this the only
         * evidence is a single address, which says where the CPU stopped but not
         * which operation reached it.
         */
        static std::string CaptureCallChain()
        {
            // Skip the capture and the exception-dispatch frames so the first
            // reported entry is inside the faulting operation.
            void* frames[64] {};
            constexpr USHORT kSkip = 4u;
            const USHORT captured =
                RtlCaptureStackBackTrace(kSkip, 64u, frames, nullptr);

            std::string chain;
            for (USHORT index = 0u; index < captured; ++index)
            {
                char entry[384] {};
                char location[320] {};
                DescribeAddress(frames[index], location, sizeof(location));
                std::snprintf(entry, sizeof(entry), "\n    #%u %s", index, location);
                chain += entry;
            }
            if (chain.empty())
                chain = "\n    <no frames captured>";
            return chain;
        }

        /** Names the faulting module and offset so the address can be symbolised. */
        static void DescribeAddress(void* const address, char* const buffer, const size_t size)
        {
            if (address == nullptr)
            {
                std::snprintf(buffer, size, "<no address>");
                return;
            }

            HMODULE module = nullptr;
            if (GetModuleHandleExA(
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    static_cast<LPCSTR>(address),
                    &module) &&
                module != nullptr)
            {
                char modulePath[MAX_PATH] {};
                GetModuleFileNameA(module, modulePath, MAX_PATH);
                const char* const name = std::strrchr(modulePath, '\\');
                const auto offset = reinterpret_cast<uintptr_t>(address) -
                    reinterpret_cast<uintptr_t>(module);
                std::snprintf(
                    buffer,
                    size,
                    "%s+0x%llX",
                    name != nullptr ? name + 1 : modulePath,
                    static_cast<unsigned long long>(offset));
                return;
            }

            std::snprintf(buffer, size, "%p", address);
        }

        static std::string BuildMessage(const unsigned long code, void* const address)
        {
            char location[512] {};
            DescribeAddress(address, location, sizeof(location));
            char buffer[256] {};
            std::snprintf(
                buffer,
                sizeof(buffer),
                "structured exception 0x%08lX at %s",
                code,
                location);
            return std::string { buffer } + CaptureCallChain();
        }

        unsigned long m_code = 0u;
    };

    void TranslateStructuredException(
        const unsigned int code,
        _EXCEPTION_POINTERS* const pointers)
    {
        void* address = nullptr;
        if (pointers != nullptr && pointers->ExceptionRecord != nullptr)
            address = pointers->ExceptionRecord->ExceptionAddress;
        throw StructuredException { code, address };
    }
#endif
}

namespace
{
class TestSchedulerListener final : public ::testing::EmptyTestEventListener
{
public:
    void OnTestSuiteEnd(const ::testing::TestSuite&) override
    {
        // A driver's global graph leases the worker pool even after the driver has gone.
        if (NLS::Base::IsGlobalTaskGraphStarted() && !NLS::Render::RenderingThreadSystem::HasActiveRenderThread())
            NLS::Base::ShutdownGlobalTaskGraph();
        NLS::Base::ResetJobDiagnosticsForTesting();
    }

    void OnTestEnd(const ::testing::TestInfo& testInfo) override
    {
        const uint32_t count = NLS::Render::RenderingThreadSystem::GetActiveRenderThreadCountForTesting();
        if (count == m_lastCount)
            return;
        m_lastCount = count;
        std::fprintf(stderr, "[render-thread-count] %u after %s.%s\n", count, testInfo.test_suite_name(), testInfo.name());
        std::fflush(stderr);
    }

private:
    uint32_t m_lastCount = 0u;
};
}

int main(int argc, char** argv)
{
    // Pin the working directory to the repository root.
    //
    // Many fixtures resolve engine assets through relative paths
    // ("App/Assets/Engine/Shaders/..."), and ShaderLoader whitelists them by
    // weakly-canonical path. Launching the binary from build/bin/Release made
    // every such lookup miss, which surfaced as ~88 unrelated failures in
    // suites that never touch the filesystem directly, instead of a single
    // "wrong working directory" error. ctest already sets WORKING_DIRECTORY, but
    // that does not apply when the executable is run by hand or by a script.
    std::error_code chdirError;
    std::filesystem::current_path(std::filesystem::path(NLS_ROOT_DIR), chdirError);
    if (chdirError)
    {
        std::fprintf(stderr,
            "[test-main] failed to enter %s (%s); relative asset lookups will fail\n",
            NLS_ROOT_DIR, chdirError.message().c_str());
    }

    // Redirect the temporary root into the build tree.
    //
    // Fixtures stage artifacts under temp_directory_path() and several call
    // create_directories without an error_code, so a bad temp root throws
    // "create_directories: Access is denied" from deep inside a test that has
    // nothing to do with the filesystem. Two real causes were observed on this
    // platform: a sandboxed run can deny %LocalAppData%\Temp for the test
    // process even when the launching shell can write there, and a long-lived
    // temp directory accumulates tens of thousands of leftover fixture
    // directories whose pending deletes make creation fail intermittently.
    //
    // The build-tree default is per-checkout and discarded with the build output.
    // NLS_TEST_TEMP_DIR permits a shorter writable path when an isolated build
    // directory would otherwise push artifact staging past Windows path limits.
    // GetTempPath reads the environment on every call, so setting TMP/TEMP here
    // takes effect for every later temp_directory_path() lookup.
    {
        const auto* configuredTempRoot = std::getenv("NLS_TEST_TEMP_DIR");
        const auto testTempRoot = configuredTempRoot && *configuredTempRoot
            ? std::filesystem::path(configuredTempRoot)
            : std::filesystem::path(NLS_BUILD_DIR) / "tmp" / "test-temp";
        std::error_code tempError;
        std::filesystem::create_directories(testTempRoot, tempError);
        if (!tempError)
        {
#if defined(_WIN32)
            _putenv_s("TMP", testTempRoot.string().c_str());
            _putenv_s("TEMP", testTempRoot.string().c_str());
#else
            setenv("TMPDIR", testTempRoot.c_str(), 1);
#endif
        }
        else
        {
            std::fprintf(stderr,
                "[test-main] could not prepare %s (%s); fixtures may fail to stage artifacts\n",
                testTempRoot.string().c_str(), tempError.message().c_str());
        }
    }

    const auto logsDirectory = std::getenv("GTEST_SHARD_INDEX") ? std::filesystem::temp_directory_path() / "Logs" : std::filesystem::path(NLS_BUILD_DIR) / "Logs";
    std::error_code errorCode;
    std::filesystem::create_directories(logsDirectory, errorCode);
    NLS::Debug::FileHandler::SetLogFilePath(logsDirectory.generic_string());
    NLS::Render::ShaderLoader::SetTrustedBuiltInShaderEngineAssetsPath(
        (std::filesystem::path(NLS_ROOT_DIR) / "App" / "Assets" / "Engine").string());
    // Keep generated and external Engine/Math reflection modules reachable in
    // the focused static-library test target before object graph loading.
    NLS::Engine::AssemblyEngine::Initialize();

#if defined(_MSC_VER)
    // Applies only to this thread and to modules compiled for SEH translation.
    _set_se_translator(TranslateStructuredException);
#endif

    ::testing::InitGoogleTest(&argc, argv);
    ::testing::UnitTest::GetInstance()->listeners().Append(new TestSchedulerListener());
    const int testResult = RUN_ALL_TESTS();

    // Worker threads must not outlive main: static destruction runs afterwards, and a pool thread
    // that wakes up then locks a mutex that has already been destroyed, which libc++ reports as
    // "mutex lock failed: Invalid argument". Shutting the shared graph down here is idempotent.
    if (NLS::Base::IsGlobalTaskGraphStarted())
        NLS::Base::ShutdownGlobalTaskGraph();
    return testResult;
}
