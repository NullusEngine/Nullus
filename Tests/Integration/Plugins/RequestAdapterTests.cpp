#include <gtest/gtest.h>
#include "Plugins/PluginHost.h"
#include "Plugins/SDK/NullusPlugin.h"
#include "Core/Modules/ExtensionRequests.h"
#include "Core/Assets/ContentHash.h"
#include "Guid.h"
#include <fstream>

using namespace NLS::Core;
TEST(PluginRequestAdapters, RealSdkDllDescribesTransformsAndProducesActualLocalizationFile)
{
    NLS::Plugins::PluginHost host(HostKind::Editor);
    ModuleDescriptor module{"org.nullus.sample.assettools.AssetTools",ModuleType::Developer,LoadingPhase::PreEngine,5,{},true};
    module.implementationFingerprint=NLS::Core::HashContentFile(NLS_TEST_ASSET_TOOLS_PATH);
    ASSERT_TRUE(host.RegisterBinary(module,NLS_TEST_ASSET_TOOLS_PATH)) << host.LastError();
    ASSERT_TRUE(host.Modules().Start(module.id)) << host.Modules().LastError();
    ExtensionRequests requests(host.Extensions()); requests.Refresh(); EXPECT_TRUE(requests.Diagnostics().empty());
    const auto inspectors=requests.Descriptions("editor.inspector"), processors=requests.Descriptions("build.processor");
    ASSERT_EQ(inspectors.size(),1u); ASSERT_EQ(processors.size(),1u);
    const auto changed=requests.Invoke(inspectors[0],NLS_PLUGIN_EVENT_INSPECT,{{"schemaVersion",1},{"operation","edit"},{"value",17.26}});
    EXPECT_DOUBLE_EQ(changed.at("value").get<double>(),17.5);
    const auto root=std::filesystem::temp_directory_path()/("NullusRequest-"+NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(path,ignored); } } cleanup{root};
    const auto source=root/"hello.nullusloc";
    std::ofstream(source) << "greeting=Hello\n";
    const auto importer=requests.ImporterFor(source); ASSERT_TRUE(importer);
    nlohmann::json input{{"operation","dependencies"},{"sourcePath",source.generic_string()},{"projectRoot",root.generic_string()},
        {"outputDirectory",root.generic_string()},{"settings",nlohmann::json::object()}};
    auto result=requests.Invoke(*importer,NLS_PLUGIN_EVENT_IMPORT,input); EXPECT_TRUE(result.at("files").is_array());
    input["operation"]="import"; result=requests.Invoke(*importer,NLS_PLUGIN_EVENT_IMPORT,input);
    ASSERT_EQ(result.at("primarySubAssetKey"),"table");
    ASSERT_TRUE(std::filesystem::is_regular_file(root/"table.json"));
    const auto table=nlohmann::json::parse(std::ifstream(root/"table.json")); EXPECT_EQ(table["entries"]["greeting"],"Hello");
    ASSERT_TRUE(host.Modules().RequestUnload(module.id)); host.Modules().Pump();
    EXPECT_EQ(host.Modules().State(module.id),ModuleState::SafeToUnload);
    EXPECT_THROW(requests.Invoke(inspectors[0],NLS_PLUGIN_EVENT_INSPECT,{{"value",2}}),std::runtime_error);
}
TEST(PluginRequestAdapters, MalformedImporterMetadataIsDiagnosedBeforeAssetScanning)
{
    ExtensionRegistry registry; auto owner=std::make_shared<ModuleScope>("bad");
    auto token=registry.Register(owner,{"bad.importer","asset.importer",0},[](ExtensionCall& call) { call.output=R"({"extensions":[".bad"],"assetType":7,"version":1})"; });
    owner->Commit(); ExtensionRequests requests(registry); requests.Refresh();
    EXPECT_TRUE(requests.Descriptions("asset.importer").empty()); EXPECT_FALSE(requests.Diagnostics().empty());
    token.Reset(); owner->Quiesce(); owner->Revoke(); EXPECT_TRUE(owner->Cleanup());
}
TEST(PluginRequestAdapters, RejectedActualDllRetainsContentLeaseWithItsPinnedCode)
{
    NLS::Plugins::PluginHost host(HostKind::Game);
    auto content=std::make_shared<int>(17); std::weak_ptr<int> lifetime=content;
    ModuleDescriptor module{"rejected.abi",ModuleType::Runtime,LoadingPhase::PreEngine,1,{},true};
    EXPECT_FALSE(host.RegisterBinary(module,NLS_TEST_ABI_FIXTURE_1,{}, {},content));
    EXPECT_EQ(host.Extensions().Count(),0u);
    content.reset();
    EXPECT_FALSE(lifetime.expired()); // Mapping and contents share process lifetime on failed negotiation.
}
