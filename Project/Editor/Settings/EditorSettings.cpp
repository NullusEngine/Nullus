#include "Settings/EditorSettings.h"

#include "Gen/MetaGenerated.h"
#include "Filesystem/IniFile.h"

#include <Reflection/ReflectionDatabase.h>

#include <algorithm>
#include <map>

namespace NLS::Editor
{
namespace
{
uint32_t ToUInt32(const int value)
{
    return static_cast<uint32_t>(std::max(value, 0));
}

size_t ToSize(const int value)
{
    return static_cast<size_t>(std::max(value, 0));
}

uint64_t ToUInt64(const int value)
{
    return static_cast<uint64_t>(std::max(value, 0));
}
}

EditorDebugDrawSettingsObject& EditorSettings::GetDebugDrawSettingsObject()
{
    return EditorDebugDrawSettingsObject::Instance();
}

EditorSceneToolSettingsObject& EditorSettings::GetSceneToolSettingsObject()
{
    return EditorSceneToolSettingsObject::Instance();
}

EditorSceneViewSettingsObject& EditorSettings::GetSceneViewSettingsObject()
{
    return EditorSceneViewSettingsObject::Instance();
}

EditorGameViewSettingsObject& EditorSettings::GetGameViewSettingsObject()
{
    return EditorGameViewSettingsObject::Instance();
}

EditorConsoleSettingsObject& EditorSettings::GetConsoleSettingsObject()
{
    return EditorConsoleSettingsObject::Instance();
}

EditorRenderingSettingsObject& EditorSettings::GetRenderingSettingsObject()
{
    return EditorRenderingSettingsObject::Instance();
}

EditorViewSettingsObject& EditorSettings::GetViewSettingsObject()
{
    return EditorViewSettingsObject::Instance();
}

EditorUIDesignerSettingsObject& EditorSettings::GetUIDesignerSettingsObject()
{
    return EditorUIDesignerSettingsObject::Instance();
}

EditorRuntimeSettingsObject& EditorSettings::GetRuntimeSettingsObject()
{
    return EditorRuntimeSettingsObject::Instance();
}

EditorLargeSceneSettingsObject& EditorSettings::GetLargeSceneSettingsObject()
{
    return EditorLargeSceneSettingsObject::Instance();
}

EditorGeneralSettingsObject& EditorSettings::GetGeneralSettingsObject()
{
    return EditorGeneralSettingsObject::Instance();
}

Render::RenderDocSettings EditorSettings::BuildRenderDocSettings()
{
    const auto& runtime = GetRuntimeSettingsObject();

    Render::RenderDocSettings settings;
    settings.enabled = runtime.renderDocEnabled;
    settings.autoOpenReplayUI = runtime.renderDocAutoOpenReplayUI;
    // The startup capture frame count is a launch option: it is read from the
    // project file by the editor startup path, not from the live settings.
    return settings;
}

Render::EngineDiagnosticsSettings EditorSettings::BuildDiagnosticsSettings()
{
    return {};
}

Engine::LargeSceneSettings EditorSettings::BuildLargeSceneSettings()
{
    const auto& editor = GetLargeSceneSettingsObject();

    auto settings = Engine::LargeSceneSettings::Defaults();
    settings.enableSpatialIndex = editor.enableSpatialIndex;
    settings.enableParallelVisibility = editor.enableParallelVisibility;
    settings.enableLOD = editor.enableLOD;
    settings.enableHLOD = editor.enableHLOD;
    settings.lodBias = (std::max)(0.01f, editor.lodBias);
    settings.lodHysteresis = (std::max)(0.0f, editor.lodHysteresis);
    settings.enableHZBOcclusion = editor.enableHZBOcclusion;
    settings.maxVisibilityJobs = ToUInt32(editor.maxVisibilityJobs);
    settings.parallelVisibilityPrimitiveThreshold = ToSize(editor.parallelVisibilityPrimitiveThreshold);
    settings.parallelVisibilityPrimitivesPerTask = ToSize(editor.parallelVisibilityPrimitivesPerTask);
    settings.staticRebuildDirtyRatio = editor.staticRebuildDirtyRatio;
    settings.staticRebuildBudgetUs = ToUInt64(editor.staticRebuildBudgetUs);
    settings.streamingCpuBudgetUs = ToUInt64(editor.streamingCpuBudgetUs);
    settings.streamingGpuUploadBudgetBytes = ToUInt64(editor.streamingGpuUploadBudgetBytes);
    settings.streamingIoBudgetBytes = ToUInt64(editor.streamingIoBudgetBytes);
    settings.streamingCpuMemoryBudgetBytes = ToUInt64(editor.streamingCpuMemoryBudgetBytes);
    settings.streamingGpuMemoryBudgetBytes = ToUInt64(editor.streamingGpuMemoryBudgetBytes);
    settings.maxOcclusionHistoryAge = ToUInt32(editor.maxOcclusionHistoryAge);
    return settings;
}

EditorPlayerSettingsObject& EditorSettings::GetPlayerSettingsObject()
{
    return EditorPlayerSettingsObject::Instance();
}

EditorGraphicsSettingsObject& EditorSettings::GetGraphicsSettingsObject()
{
    return EditorGraphicsSettingsObject::Instance();
}

EditorDebuggingSettingsObject& EditorSettings::GetDebuggingSettingsObject()
{
    return EditorDebuggingSettingsObject::Instance();
}

void EditorSettings::SyncProjectSettingsFromIni(Filesystem::IniFile& ini)
{
    auto& player = GetPlayerSettingsObject();
    auto& graphics = GetGraphicsSettingsObject();
    auto& debugging = GetDebuggingSettingsObject();
    const auto has = [&](const char* key) { return ini.IsKeyExisting(key); };
    if (has("gravity")) player.gravity = ini.GetOrDefault<float>("gravity", player.gravity);
    if (has("x_resolution")) player.xResolution = ini.GetOrDefault<int>("x_resolution", player.xResolution);
    if (has("y_resolution")) player.yResolution = ini.GetOrDefault<int>("y_resolution", player.yResolution);
    if (has("fullscreen")) player.fullscreen = ini.GetOrDefault<bool>("fullscreen", player.fullscreen);
    if (has("vsync")) player.vsync = ini.GetOrDefault<bool>("vsync", player.vsync);
    if (has("dev_build")) player.devBuild = ini.GetOrDefault<bool>("dev_build", player.devBuild);
    if (has("graphics_backend")) graphics.graphicsBackend = ini.GetOrDefault<std::string>("graphics_backend", graphics.graphicsBackend);
    if (has("enable_threaded_rendering")) graphics.threadedRendering = ini.GetOrDefault<bool>("enable_threaded_rendering", graphics.threadedRendering);
    if (has("multi_sampling")) graphics.multiSampling = ini.GetOrDefault<bool>("multi_sampling", graphics.multiSampling);
    if (has("enable_light_grid")) graphics.enableLightGrid = ini.GetOrDefault<bool>("enable_light_grid", graphics.enableLightGrid);
    if (has("enable_lod")) graphics.enableLOD = ini.GetOrDefault<bool>("enable_lod", graphics.enableLOD);
    if (has("enable_hlod")) graphics.enableHLOD = ini.GetOrDefault<bool>("enable_hlod", graphics.enableHLOD);
    if (has("enable_hzb_occlusion")) graphics.enableHZBOcclusion = ini.GetOrDefault<bool>("enable_hzb_occlusion", graphics.enableHZBOcclusion);
    if (has("samples")) graphics.samples = ini.GetOrDefault<int>("samples", graphics.samples);
    if (has("csharp_debugging")) debugging.csharpDebugging = ini.GetOrDefault<bool>("csharp_debugging", debugging.csharpDebugging);
    if (has("lua_panda_debugging")) debugging.luaPandaDebugging = ini.GetOrDefault<bool>("lua_panda_debugging", debugging.luaPandaDebugging);
    if (has("lua_panda_port")) debugging.luaPandaPort = ini.GetOrDefault<int>("lua_panda_port", debugging.luaPandaPort);
    if (has("stop_on_entry")) debugging.stopOnEntry = ini.GetOrDefault<bool>("stop_on_entry", debugging.stopOnEntry);
    if (has("vscode_path")) debugging.vscodePath = ini.GetOrDefault<std::string>("vscode_path", debugging.vscodePath);
}

bool EditorSettings::RemoveProjectSettingsKeysFromIni(Filesystem::IniFile& ini)
{
    static constexpr const char* keys[]{
        "gravity", "x_resolution", "y_resolution", "fullscreen", "vsync", "dev_build",
        "graphics_backend", "enable_threaded_rendering", "multi_sampling", "samples",
        "csharp_debugging", "lua_panda_debugging", "lua_panda_port", "stop_on_entry", "vscode_path",
        "enable_light_grid", "enable_lod", "enable_hlod", "enable_hzb_occlusion"};
    bool changed = false;
    for (const char* key : keys)
        changed = ini.Remove(key) || changed;
    return changed;
}

namespace
{

std::vector<std::string> SplitPipe(const std::string& value)
{
    std::vector<std::string> parts;
    size_t begin = 0;
    while (begin <= value.size())
    {
        const auto end = value.find('|', begin);
        parts.push_back(value.substr(begin, end == std::string::npos ? std::string::npos : end - begin));
        if (end == std::string::npos)
            break;
        begin = end + 1;
    }
    return parts;
}
}

void EditorSettings::RegisterSettingObjects(EditorSettingsRegistry& p_registry)
{
    NLS_META_GENERATED_LINK_FUNCTION();
    meta::ReflectionDatabase::Instance();
    for (const auto& type : meta::Type::GetTypes())
    {
        if (!type.IsValid())
            continue;
        const auto* tag = type.GetMeta().GetProperty<meta::Tag>();
        if (tag == nullptr || !tag->HasTag("SettingsProvider"))
            continue;
        const auto parts = SplitPipe(std::string(tag->GetTag("SettingsProvider")));
        if (parts.size() != 4)
            continue;
        EditorSettingObject object;
        object.id = parts[0];
        object.categoryPath = parts[1];
        object.displayName = parts[2];
        object.scope = parts[3] == "Project" ? EditorSettingPersistenceScope::Project
                                             : EditorSettingPersistenceScope::User;
        object.type = type;
        const auto singleton = type.GetStaticMethod("SingletonVariant");
        if (!singleton.IsValid())
            continue;
        // Declaration-driven discovery: the struct itself provides its shared
        // instance through a reflected static function; no central table.
        object.makeVariant = [singleton] {
            auto result = singleton.Invoke<>();
            // A Variant return value is boxed by the function invoker.
            if (result.GetType() == NLS_TYPEOF(meta::Variant))
                return result.GetValue<meta::Variant>();
            return result;
        };
        object.makeDefaultVariant = [type] {
            auto result = type.GetDynamicConstructor().Invoke();
            // Dynamic constructors hand back a raw T*; rewrap at the struct type.
            if (void* raw = result.GetRawPointer())
                return meta::Variant(raw, type, meta::raw_object);
            return result;
        };
        p_registry.Register(std::move(object));
    }
}
}
