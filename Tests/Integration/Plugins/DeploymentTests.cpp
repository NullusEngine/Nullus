#include <gtest/gtest.h>
#include "Plugins/RuntimeDeployment.h"
#include "Plugins/PluginManager.h"
#include "Plugins/ApplicationPlugins.h"
#include "Packages/PackageManager.h"
#include "Filesystem/FileSystemQuery.h"
#include "Guid.h"
#include <Json/json.hpp>
#include <fstream>
#ifdef _WIN32
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif
using namespace NLS::Plugins;
namespace
{
struct DeploymentFixture
{
    std::filesystem::path root = std::filesystem::temp_directory_path() / ("NullusPlugin-" + NLS::Guid::New().ToString());
    std::filesystem::path project = root / "Project", output = root / "Player";
    DeploymentFixture()
    {
        std::filesystem::create_directories(project / "Plugins/RuntimeSample/Binaries");
        const auto example = std::filesystem::path(NLS_PLUGIN_EXAMPLES) / "RuntimeSample";
        std::filesystem::copy_file(example / "plugin.json",project / "Plugins/RuntimeSample/plugin.json");
        std::filesystem::copy(example / "Content",project / "Plugins/RuntimeSample/Content",std::filesystem::copy_options::recursive);
        std::filesystem::copy_file(NLS_TEST_PLUGIN_PATH,project / "Plugins/RuntimeSample/Binaries" / std::filesystem::path(NLS_TEST_PLUGIN_PATH).filename());
        std::filesystem::create_directories(project / "Packages");
        std::ofstream(project / "Packages/plugins.json") << R"({"schemaVersion":1,"enabled":{"org.nullus.sample.runtime":true}})";
    }
    ~DeploymentFixture() { std::error_code error; std::filesystem::remove_all(root,error); }
};
int RunProbe(const std::filesystem::path& exe, const std::filesystem::path& root)
{
#ifdef _WIN32
    const wchar_t* args[]{exe.c_str(), root.c_str(), nullptr};
    return static_cast<int>(_wspawnv(_P_WAIT,exe.c_str(),args));
#else
    const auto child = fork();
    if (child == 0) { execl(exe.c_str(),exe.c_str(),root.c_str(),nullptr); _exit(127); }
    if (child < 0) return -1;
    int status = 0; if (waitpid(child,&status,0) < 0) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}
}
TEST(RuntimeDeployment, SeparateProcessLoadsActualDllAfterProjectIsRemoved)
{
    DeploymentFixture f; std::string error;
    ASSERT_TRUE(StageRuntimePlugins(f.project,f.output,HostPlatform(),HostArchitecture(),&error)) << error;
    const auto probe = f.output / std::filesystem::path(NLS_TEST_PLUGIN_PROBE).filename();
    std::filesystem::copy_file(NLS_TEST_PLUGIN_PROBE,probe);
    std::ifstream manifest(NLS_TEST_PROBE_MANIFEST);
    ASSERT_TRUE(manifest.is_open()) << NLS_TEST_PROBE_MANIFEST;
    for (std::string library; std::getline(manifest, library);)
    {
        const std::filesystem::path source(library);
        std::filesystem::copy_file(source, f.output / source.filename());
    }
    ASSERT_TRUE(manifest.eof()) << NLS_TEST_PROBE_MANIFEST;
    std::filesystem::remove_all(f.project);
    EXPECT_EQ(RunProbe(probe,f.output),0);
}
TEST(RuntimeDeployment, TamperedBinaryIsRejectedBeforeStartup)
{
    DeploymentFixture f; std::string error;
    ASSERT_TRUE(StageRuntimePlugins(f.project,f.output,HostPlatform(),HostArchitecture(),&error)) << error;
    const auto binary = f.output / "Plugins/org.nullus.sample.runtime/Binaries" / std::filesystem::path(NLS_TEST_PLUGIN_PATH).filename();
    std::ofstream(binary,std::ios::binary|std::ios::app) << "tampered";
    NLS::Plugins::PluginHost host(NLS::Core::HostKind::Game);
    PluginManager manager(host,NLS::Core::HostKind::Game);
    EXPECT_FALSE(manager.OpenPlayer(f.output)); EXPECT_NE(manager.LastError().find("integrity"),std::string::npos);
    EXPECT_EQ(host.Extensions().Count(),0u);
}
TEST(ProjectPlugins, DifferentNativeVersionRequiresRestart)
{
    DeploymentFixture f;
    PluginHost host(NLS::Core::HostKind::Editor); PluginManager manager(host,NLS::Core::HostKind::Editor);
    ASSERT_TRUE(manager.OpenProject(f.project)) << manager.LastError();
    auto other = manager.Active(); ASSERT_EQ(other.size(),1u); other[0].version = SemVersion::Parse("2.0.0");
    EXPECT_EQ(manager.CompareProject(other),ProjectSwitchResult::RestartRequired);
    other = manager.Active(); other[0].source = "different-source";
    EXPECT_EQ(manager.CompareProject(other),ProjectSwitchResult::RestartRequired);
}
TEST(ProjectPlugins, ChangedModuleInCurrentProjectRequiresANewProcessSession)
{
    DeploymentFixture fixture;
    PluginHost host(NLS::Core::HostKind::Editor);
    PluginManager manager(host, NLS::Core::HostKind::Editor);
    ASSERT_TRUE(manager.OpenProject(fixture.project)) << manager.LastError();
    ASSERT_TRUE(manager.Advance(NLS::Core::LoadingPhase::PostEngine));
    ASSERT_EQ(manager.Active().size(), 1u);
    EXPECT_EQ(manager.RequestProjectSwitch(fixture.project), ProjectSwitchResult::Reuse);
    const auto generation = manager.Session().Generation();
    std::ofstream(manager.Active().front().root / "changed-definition.txt") << "new revision";
    EXPECT_EQ(manager.RequestProjectSwitch(fixture.project), ProjectSwitchResult::RestartRequired);
    EXPECT_FALSE(manager.HasPendingProjectSwitch());
    EXPECT_EQ(manager.RequestProjectSwitch(fixture.project, true), ProjectSwitchResult::Pending);
    EXPECT_TRUE(manager.ProjectSwitchNeedsRestart());
    EXPECT_FALSE(manager.CompleteProjectSwitch());
    EXPECT_EQ(manager.Session().Generation(), generation);
    manager.CancelProjectSwitch();
}

TEST(ProjectPlugins, ActualProjectChangeRetainsOldNativeSessionAndRejectsConflict)
{
    DeploymentFixture fixture;
    PluginHost host(NLS::Core::HostKind::Editor); PluginManager manager(host,NLS::Core::HostKind::Editor);
    ASSERT_TRUE(manager.OpenProject(fixture.project)) << manager.LastError();
    ASSERT_TRUE(manager.Advance(NLS::Core::LoadingPhase::PostEngine));
    const auto other=fixture.root / "OtherProject";
    std::filesystem::copy(fixture.project,other,std::filesystem::copy_options::recursive);
    auto json=nlohmann::json::parse(std::ifstream(other / "Plugins/RuntimeSample/plugin.json")); json["version"]="2.0.0";
    std::ofstream(other / "Plugins/RuntimeSample/plugin.json") << json.dump(2);
    const auto generation=manager.Session().Generation();
    EXPECT_FALSE(manager.OpenProject(other)); EXPECT_NE(manager.LastError().find("restart"),std::string::npos);
    EXPECT_EQ(manager.RequestProjectSwitch(other),ProjectSwitchResult::RestartRequired);
    EXPECT_FALSE(manager.HasPendingProjectSwitch());
    EXPECT_EQ(manager.ProjectRoot(),std::filesystem::weakly_canonical(fixture.project)); EXPECT_EQ(manager.Session().Generation(),generation);
    auto lease=host.Extensions().Find("org.nullus.sample.runtime.counter"); ASSERT_TRUE(lease);
    NLS::Core::ExtensionCall call{2}; EXPECT_TRUE(lease.Invoke(call)); EXPECT_EQ(call.value,1u);
}
TEST(ProjectPlugins, SameNativeCodeReinitializesAtApplicationBoundaryAndRebindsMounts)
{
    DeploymentFixture fixture;
    const auto makeProject=[&](const char* name) {
        const auto root=fixture.root/name; std::filesystem::create_directories(root/"Packages");
        std::ofstream(root/"Packages/plugins.json") << R"({"schemaVersion":1,"enabled":{"org.nullus.sample.runtime":true}})";
        return root;
    };
    const auto first=makeProject("First"), second=makeProject("Second");
    NLS::Plugins::ApplicationPlugins application(NLS::Core::HostKind::Editor,first,fixture.project/"Plugins");
    auto& manager=application.Manager(); auto& host=application.Host(); const auto authority=host.AuthorityId();
    auto* registry=&host.Extensions(); const auto generation=manager.SessionGeneration();
    ASSERT_TRUE(manager.Advance(NLS::Core::LoadingPhase::PostEngine));
    const auto tick=[&] { auto lease=host.Extensions().Find("org.nullus.sample.runtime.counter");
        NLS::Core::ExtensionCall call{2}; EXPECT_TRUE(lease.Invoke(call)); return call.value; };
    EXPECT_EQ(tick(),1u);
    const auto oldPath=manager.ContentRoots().roots[0].logicalPath/"RuntimeMessage.txt";
    EXPECT_EQ(manager.RequestProjectSwitch(second),ProjectSwitchResult::Pending);
    EXPECT_FALSE(application.CompleteProjectSwitch()); // Still inside the old application's lifetime.
    EXPECT_EQ(manager.ProjectRoot(),std::filesystem::canonical(first)); EXPECT_EQ(tick(),2u);
    manager.Close(); // The old Application's close hook, after panels/scenes release their leases.
    ASSERT_TRUE(application.CompleteProjectSwitch()) << manager.LastError();
    EXPECT_EQ(host.AuthorityId(),authority); EXPECT_EQ(&host.Extensions(),registry);
    EXPECT_GT(manager.SessionGeneration(),generation); EXPECT_FALSE(manager.HasPendingProjectSwitch());
    EXPECT_EQ(manager.ProjectRoot(),std::filesystem::canonical(second));
    EXPECT_FALSE(NLS::Core::ContentSourceTable::Get().GetSize(oldPath));
    const auto newPath=manager.ContentRoots().roots[0].logicalPath/"RuntimeMessage.txt";
    std::vector<uint8_t> content; EXPECT_TRUE(NLS::Core::ContentSourceTable::Get().ReadAll(newPath,content)); EXPECT_FALSE(content.empty());
    ASSERT_TRUE(manager.Advance(NLS::Core::LoadingPhase::PostEngine)) << manager.LastError();
    EXPECT_EQ(tick(),1u); // A fresh private DLL instance, with the original process authority.
}
TEST(ProjectPlugins, TargetMutationAbortsTransitionAndNeverStartsTheNewSession)
{
    DeploymentFixture fixture; const auto first=fixture.root/"A", second=fixture.root/"B";
    for (const auto& root : {first,second})
    {
        std::filesystem::create_directories(root/"Packages");
        std::ofstream(root/"Packages/plugins.json") << R"({"schemaVersion":1,"enabled":{"org.nullus.sample.runtime":true}})";
    }
    ApplicationPlugins application(NLS::Core::HostKind::Editor,first,fixture.project/"Plugins");
    auto& manager=application.Manager(); ASSERT_TRUE(manager.Advance(NLS::Core::LoadingPhase::PostEngine));
    ASSERT_EQ(manager.RequestProjectSwitch(second),ProjectSwitchResult::Pending);
    std::ofstream(second/"Packages/plugins.json") << R"({"schemaVersion":1,"enabled":{"org.nullus.sample.runtime":false}})";
    manager.Close(); EXPECT_FALSE(application.CompleteProjectSwitch());
    EXPECT_NE(manager.LastError().find("changed"),std::string::npos);
    EXPECT_EQ(manager.ProjectRoot(),std::filesystem::canonical(first)); EXPECT_EQ(application.Host().Extensions().Count(),0u);
}
TEST(ProjectPlugins, ReusedScriptFactoryRetainsTheOriginalImmutablePackage)
{
    DeploymentFixture fixture;
    const auto source=fixture.root/"ScriptSource", first=fixture.root/"ScriptA", second=fixture.root/"ScriptB";
    std::filesystem::create_directories(source);
    std::ofstream(source/"plugin.json") << R"({"schemaVersion":1,"id":"org.nullus.sample.scriptlease","name":"Script lease","version":"1.0.0","engineVersion":"^1.0.0","pluginApiVersion":1,"modules":[{"name":"Lua","type":"Editor","loadingPhase":"PrePlay","hosts":["Editor"],"scriptBackend":"Lua","script":"Module.lua","safeUnload":true,"projectReinitialization":true}],"dependencies":[],"content":[]})";
    std::ofstream(source/"Module.lua") << "return {}";
    std::string hash;
    for (const auto& project : {first,second})
    {
        NLS::Packages::PackageManager packages(project);
        const auto installed=packages.Install({NLS::Packages::PackageSourceKind::Directory,source.generic_string()});
        ASSERT_TRUE(installed.succeeded) << installed.error;
        hash=installed.contentHash; ASSERT_TRUE(packages.SetEnabled(installed.id,true).succeeded);
    }
    const auto oldCacheLock=first/"Library/PackageCache/.locks"/(hash+".lock");
    {
        ApplicationPlugins application(NLS::Core::HostKind::Editor,first);
        auto& manager=application.Manager();
        ASSERT_EQ(manager.RequestProjectSwitch(second),ProjectSwitchResult::Pending);
        manager.Close(); ASSERT_TRUE(application.CompleteProjectSwitch()) << manager.LastError();
        // The future script instance will read the original factory path, even
        // though the active session now reads the second project's lockfile.
        EXPECT_THROW((NLS::Platform::InterprocessFileLock(oldCacheLock,true,std::chrono::milliseconds(10))),std::runtime_error);
    }
    EXPECT_NO_THROW((NLS::Platform::InterprocessFileLock(oldCacheLock,true,std::chrono::milliseconds(10))));
}
TEST(PluginContent, DecomposedFilenameIsReadThroughCanonicalMountAndRetainedAfterUnmount)
{
    DeploymentFixture fixture;
    const auto plugin = fixture.project / "Plugins/RuntimeSample";
    const std::string canonical = "Caf\xc3\xa9.txt", physical = "Cafe\xcc\x81.txt";
    const std::string payload = "normalized payload";
    std::ofstream(plugin / "Content" / NLS::Core::FilesystemQuery::FromUtf8Path(physical)) << payload;
    std::ifstream input(plugin / "plugin.json");
    auto manifest = nlohmann::json::parse(input);
    input.close();
    manifest["content"][0]["runtimeKeep"].push_back(canonical);
    std::ofstream(plugin / "plugin.json") << manifest.dump(2);
    auto& table = NLS::Core::ContentSourceTable::Get();
    std::optional<NLS::Core::ContentSourceTable::Resolution> held;
    std::filesystem::path logical;
    {
        ApplicationPlugins application(NLS::Core::HostKind::Editor, fixture.project);
        ASSERT_EQ(application.Manager().ContentRoots().roots.size(), 1u);
        logical = application.Manager().ContentRoots().roots[0].logicalPath / NLS::Core::FilesystemQuery::FromUtf8Path(canonical);
        const auto resolution = table.Resolve(logical);
        ASSERT_TRUE(resolution) << NLS::Core::FilesystemQuery::ToUtf8Path(logical);
        EXPECT_EQ(resolution->relativePath, canonical);
        ASSERT_TRUE(table.Exists(logical));
        const auto size = table.GetSize(logical);
        ASSERT_TRUE(size.has_value());
        EXPECT_EQ(*size, payload.size());
        std::vector<uint8_t> prefix(10u);
        ASSERT_TRUE(table.ReadAt(logical, 0u, prefix.data(), prefix.size()));
        EXPECT_EQ(std::string(prefix.begin(), prefix.end()), "normalized");
        std::vector<uint8_t> bytes;
        std::string diagnostics;
        ASSERT_TRUE(table.ReadAll(logical, bytes, &diagnostics)) << diagnostics;
        EXPECT_EQ(std::string(bytes.begin(), bytes.end()), payload);
        held = table.Resolve(logical);
        ASSERT_TRUE(held);
    }
    EXPECT_FALSE(table.Resolve(logical));
    std::vector<uint8_t> bytes;
    ASSERT_TRUE(held->source->ReadAll(held->relativePath, bytes));
    EXPECT_EQ(std::string(bytes.begin(), bytes.end()), payload);
    held.reset();
    std::string error;
    ASSERT_TRUE(StageRuntimePlugins(fixture.project, fixture.output, HostPlatform(), HostArchitecture(), &error)) << error;
    EXPECT_TRUE(std::filesystem::is_regular_file(fixture.output / "Plugins/org.nullus.sample.runtime/Content" / NLS::Core::FilesystemQuery::FromUtf8Path(canonical)));
}
#if defined(_WIN32) && defined(_DEBUG)
TEST(RuntimeDeployment, ShippingRejectsActualDebugRuntimeImports)
{
    DeploymentFixture fixture; std::string error;
    EXPECT_FALSE(StageRuntimePlugins(fixture.project,fixture.output,HostPlatform(),HostArchitecture(),&error,"Release"));
    EXPECT_NE(error.find("debug C/C++ runtime"),std::string::npos) << error;
    EXPECT_FALSE(std::filesystem::exists(fixture.output / "Plugins/runtime-plugins.json"));
}
#endif
