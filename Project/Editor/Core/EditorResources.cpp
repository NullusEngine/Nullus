#include <algorithm>
#include "Core/Filesystem/FileSystem.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <unordered_set>

#include <Core/ServiceLocator.h>
#include <Debug/Logger.h>
#include <Guid.h>
#include <Rendering/Assets/MeshArtifact.h>
#include <Rendering/Resources/Loaders/ShaderLoader.h>
#include <Rendering/Resources/Loaders/TextureLoader.h>
#include <Rendering/Resources/Mesh.h>
#include <Rendering/Resources/Parsers/AssimpParser.h>
#include <Rendering/Resources/Parsers/FbxSdkParser.h>
#include <Rendering/Resources/Texture2D.h>
#include <Rendering/Settings/ETextureFilteringMode.h>
#include <Utils/PathParser.h>
#include <Rendering/Context/Driver.h>
#include <Rendering/Context/DriverAccess.h>
#include <UI/Rendering/UiDrawDataSnapshot.h>

#include "Assets/AssetIconResolver.h"
#include "Core/EditorResources.h"
#include "Icons/EditorIconCatalog.h"
#include "Icons/Generated/IconAtlas.generated.h"
#include "Icons/IconPainter.h"
#include "Icons/IconService.h"
#include "Resources/RawTextures.h"
#include "Core/Filesystem/FileSystemQuery.h"

using namespace NLS;
using namespace NLS::Editor;

#ifndef NLS_HAS_ASSIMP_FBX_IMPORTER
#define NLS_HAS_ASSIMP_FBX_IMPORTER 0
#endif

#ifndef NLS_HAS_AUTODESK_FBX_SDK
#define NLS_HAS_AUTODESK_FBX_SDK 0
#endif

namespace
{
    using Clock = std::chrono::steady_clock;

    double MillisecondsSince(const Clock::time_point& start)
    {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }

    void LogEditorResourceLoad(const std::string& category, const std::string& id, const Clock::time_point& start)
    {
        NLS_LOG_INFO(
            "[EditorResources] Loaded " + category + " \"" + id + "\" in " +
            std::to_string(MillisecondsSince(start)) + " ms");
    }

    std::optional<std::filesystem::path> ResolveProjectLibraryRoot(const std::string& projectAssetsPath)
    {
        if (projectAssetsPath.empty())
            return std::nullopt;

        auto assetsPath = std::filesystem::path(projectAssetsPath).lexically_normal();
        while (!assetsPath.empty() && assetsPath.filename().empty())
        {
            const auto parent = assetsPath.parent_path();
            if (parent == assetsPath)
                break;
            assetsPath = parent;
        }

        const auto projectRoot = assetsPath.filename() == "Assets" ? assetsPath.parent_path() : assetsPath;
        if (projectRoot.empty())
            return std::nullopt;

        return projectRoot / "Library";
    }

    std::filesystem::path StripTrailingEmptyFilename(std::filesystem::path path)
    {
        path = path.lexically_normal();
        while (!path.empty() && !path.has_filename())
            path = path.parent_path();
        return path;
    }

    template<typename Parser>
    bool LoadEditorHelperMeshData(
        Parser& parser,
        const std::filesystem::path& sourcePath,
        std::vector<NLS::Render::ParsedMeshData>& meshes,
        std::vector<std::string>& materials)
    {
        return parser.LoadModelData(
            sourcePath.string(),
            meshes,
            materials,
            NLS::Render::EModelParserFlags::TRIANGULATE |
                NLS::Render::EModelParserFlags::GLOBAL_SCALE,
            nullptr,
            true);
    }

    bool GenerateEditorHelperMeshArtifact(
        const std::filesystem::path& sourcePath,
        const std::filesystem::path& artifactPath)
    {
        std::vector<NLS::Render::ParsedMeshData> meshes;
        std::vector<std::string> materials;
        bool loaded = false;
#if NLS_HAS_ASSIMP_FBX_IMPORTER
        {
            NLS::Render::AssimpParser parser;
            loaded = LoadEditorHelperMeshData(parser, sourcePath, meshes, materials);
        }
#endif
#if NLS_HAS_AUTODESK_FBX_SDK
        if (!loaded)
        {
            NLS::Render::FbxSdkParser parser;
            loaded = LoadEditorHelperMeshData(parser, sourcePath, meshes, materials);
        }
#endif
        if (!loaded || meshes.size() != 1u)
        {
            NLS_LOG_WARNING(
                "[EditorResources] Failed to generate editor helper mesh artifact from " +
                sourcePath.string());
            return false;
        }

        std::error_code error;
std::string directoryDiagnostics;
    if (!artifactPath.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(artifactPath.parent_path().string(), &directoryDiagnostics))

            return false;

        NLS::Render::MeshArtifactData artifact;
        artifact.vertices = meshes.front().vertices;
        artifact.indices = meshes.front().indices;
        artifact.materialIndex = meshes.front().materialIndex;
        const auto bytes = NLS::Render::SerializeMeshArtifact(artifact);
        if (bytes.empty())
            return false;

        std::ofstream output(artifactPath, std::ios::binary | std::ios::trunc);
        if (!output)
            return false;

        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return output.good();
    }

    std::optional<std::filesystem::path> EnsureEditorHelperMeshArtifact(
        const std::string& projectAssetsPath,
        const std::string& meshId,
        const std::string& sourcePath)
    {
        const auto libraryRoot = ResolveProjectLibraryRoot(projectAssetsPath);
        if (!libraryRoot.has_value())
            return std::nullopt;

        const auto resourcePath =
            *libraryRoot /
            "EditorHelperArtifacts" /
            "Models" /
            NLS::Guid::NewDeterministic("EditorHelperMeshArtifact:" + meshId).ToString();
        std::error_code error;
        if (NLS::Core::FilesystemQuery::IsRegularFile(resourcePath).value)
            return resourcePath;

        if (GenerateEditorHelperMeshArtifact(sourcePath, resourcePath))
            return resourcePath;

        return std::nullopt;
    }

}

EditorResources::EditorResources(
    const std::string& p_editorAssetsPath,
    const std::string& p_projectAssetsPath)
{
    using namespace NLS::Render;
    const auto constructorStart = Clock::now();
    m_projectAssetsPath = p_projectAssetsPath;

    m_catalog = EditorResourceCatalog::CreateDefault();
    const auto editorAssetsPath = StripTrailingEmptyFilename(std::filesystem::path(p_editorAssetsPath));
    m_catalog.SetDevelopmentAssetsRoot(editorAssetsPath.parent_path());

    const auto firstFilterEditor = NLS::Render::ETextureFilteringMode::LINEAR;
    const auto secondFilterEditor = NLS::Render::ETextureFilteringMode::LINEAR;
    const auto firstFilterBillboard = NLS::Render::ETextureFilteringMode::NEAREST;
    const auto secondFilterBillboard = NLS::Render::ETextureFilteringMode::NEAREST;

    // Icon textures are owned by IconService: lazy loading, per-file dedup,
    // DPI tier selection and deferred GPU retirement. editor.icon.* lookups in
    // GetTexture below delegate here for legacy callers (Asset Browser, etc.).
    m_iconRegistry = std::make_unique<IconRegistry>(IconRegistry::CreateDefault());

    IconServiceBindings iconBindings;
    iconBindings.resolvePath = [this](const std::string_view id)
    {
        return m_catalog.ResolvePath(id, EditorResourceBackendMode::Development);
    };
    iconBindings.fileExists = [](const std::string& path)
    {
        return NLS::Core::FilesystemQuery::IsRegularFile(path).value;
    };
    iconBindings.loadTexture = [firstFilterEditor, secondFilterEditor](const std::string& path)
        -> std::optional<IconTexture>
    {
        auto* texture = NLS::Render::TextureLoader::CreateFromImageFile(
            path, firstFilterEditor, secondFilterEditor, false);
        if (texture == nullptr)
            return std::nullopt;

        auto view = texture->GetOrCreateExplicitTextureView("IconService:" + path);
        if (view == nullptr)
        {
            NLS::Render::TextureLoader::Destroy(texture);
            return std::nullopt;
        }

        return IconTexture{ texture, std::move(view) };
    };
    iconBindings.destroyTexture = [](NLS::Render::Texture2D* texture)
    {
        NLS::Render::TextureLoader::Destroy(texture);
    };
    iconBindings.registerTextureView = [](const std::shared_ptr<NLS::Render::RHITextureView>& view)
    {
        if (!NLS::Core::ServiceLocator::Contains<NLS::Render::Driver>())
            return NLS::UI::UiTextureId{};
        return NLS::Render::DriverUIAccess::RegisterUiTextureView(
            NLS::Core::ServiceLocator::Get<NLS::Render::Driver>(), view,
            NLS::UI::UiTextureSynchronizationScope::PreviousFrameOrStatic);
    };
    iconBindings.releaseTextureView = [](const std::shared_ptr<NLS::Render::RHITextureView>& view)
    {
        if (NLS::Core::ServiceLocator::Contains<NLS::Render::Driver>())
            NLS::Render::DriverUIAccess::ReleaseUiTextureView(NLS::Core::ServiceLocator::Get<NLS::Render::Driver>(), view);
    };

    iconBindings.logWarning = [](const std::string_view message)
    {
        NLS_LOG_WARNING(std::string(message));
    };
    iconBindings.findAtlasFrame = [](const std::string_view id, const std::uint32_t pixels)
        -> const IconAtlasFrame*
    {
        static const auto frames = []
        {
            std::unordered_map<std::string, IconAtlasFrame> map;
            for (const auto& entry : GeneratedIconAtlasEntries())
            {
                map.emplace(
                    std::string(entry.iconId) + '\x1f' + std::to_string(entry.pixels),
                    entry.frame);
            }
            return map;
        }();

        const std::string key = std::string(id) + '\x1f' + std::to_string(pixels);
        const auto found = frames.find(key);
        return found != frames.end() ? &found->second : nullptr;
    };
    iconBindings.resolveAtlasPagePath = [this](const std::string_view pageId)
    {
        return m_catalog.ResolvePath(pageId, EditorResourceBackendMode::Development);
    };

    m_iconService = std::make_unique<IconService>(*m_iconRegistry, std::move(iconBindings));
    m_iconPainter = std::make_unique<IconPainter>(*m_iconService);

    // Scene billboards stay standalone textures owned by EditorResources; the
    // renderer samples them through GetTexture and never goes through IconPainter.
    for (const auto& record : m_catalog.GetRecords())
    {
        if (record.type != EditorResourceType::SceneTexture)
            continue;

        const auto sourcePath = m_catalog.ResolvePath(record.id, EditorResourceBackendMode::Development);
        if (!sourcePath.has_value())
        {
            NLS_LOG_WARNING("[EditorResources] Missing catalog path for scene texture \"" + record.id + "\"");
            continue;
        }

        auto* texture = NLS::Render::TextureLoader::CreateFromImageFile(
            sourcePath->string(), firstFilterBillboard, secondFilterBillboard, false);
        if (texture == nullptr)
        {
            NLS_LOG_WARNING("[EditorResources] Failed to load scene texture \"" + record.id + "\" from " +
                sourcePath->string());
            continue;
        }
        m_textures[record.id] = texture;
    }

    m_meshPaths["Cylinder"] = "editor.model.helper.cylinder";
    m_meshPaths["Plane"] = "editor.model.helper.plane";
    m_meshPaths["Vertical_Plane"] = "editor.model.helper.vertical-plane";
    m_meshPaths["Roll"] = "editor.model.helper.roll";
    m_meshPaths["Sphere"] = "editor.model.helper.sphere";
    m_meshPaths["Camera"] = "editor.model.helper.camera";

    m_shaderPaths["Grid"] = "editor.shader.grid";
    m_shaderPaths["Billboard"] = "editor.shader.billboard";
    m_shaderPaths["DebugLitColor"] = "editor.shader.debug-lit-color";
    m_shaderPaths["SelectionOutlineMask"] = "editor.shader.selection-outline-mask";
    m_shaderPaths["SelectionOutlineComposite"] = "editor.shader.selection-outline-composite";

    {
        std::vector<uint64_t> raw = EMPTY_TEXTURE;
        // The placeholder texture is kept for panels that need a neutral image
        // when no resource is assigned. It used to be published through the
        // legacy GUIDrawer static; that path is gone, so the texture now lives
        // only here where it is created.
        m_textures["Empty_Texture"] = NLS::Render::TextureLoader::CreateFromMemory(reinterpret_cast<uint8_t*>(raw.data()), 64, 64, firstFilterEditor, secondFilterEditor, false);
    }

    NLS_LOG_INFO(
        "[EditorResources] Startup preload finished in " +
        std::to_string(MillisecondsSince(constructorStart)) + " ms");
}

EditorResources::~EditorResources()
{
    std::unordered_set<NLS::Render::Texture2D*> destroyedTextures;
    for (auto [id, texture] : m_textures)
    {
        if (destroyedTextures.insert(texture).second)
            NLS::Render::TextureLoader::Destroy(texture);
    }

    for (auto [id, shader] : m_shaders)
        NLS::Render::ShaderLoader::Destroy(shader);
}

const char* EditorResources::GetFileIconId(const std::string& p_filename)
{
    return NLS::Editor::AssetIconResolver::IconIdCString(
        NLS::Editor::AssetIconResolver::Default().ResolvePath(p_filename));
}

NLS::Render::Texture2D* EditorResources::GetTexture(const std::string& p_id)
{
    if (const auto found = m_textures.find(p_id); found != m_textures.end())
        return found->second;

    return nullptr;
}

NLS::Editor::IconRegistry& EditorResources::GetIconRegistry()
{
    return *m_iconRegistry;
}

NLS::Editor::IconService& EditorResources::GetIconService()
{
    return *m_iconService;
}

NLS::Editor::IconPainter& EditorResources::GetIconPainter()
{
    return *m_iconPainter;
}

NLS::Render::Mesh* EditorResources::GetMesh(const std::string& p_id)
{
    if (const auto found = m_meshes.find(p_id); found != m_meshes.end())
        return found->second;

    return LoadMesh(p_id);
}

NLS::Render::Shader* EditorResources::GetShader(const std::string& p_id)
{
    if (const auto found = m_shaders.find(p_id); found != m_shaders.end())
        return found->second;

    return LoadShader(p_id);
}

NLS::Render::Shader* EditorResources::GetLoadedShader(const std::string& p_id) const
{
    const auto found = m_shaders.find(p_id);
    return found != m_shaders.end() ? found->second : nullptr;
}

std::optional<std::filesystem::path> EditorResources::ResolveDevelopmentPath(const std::string& p_id) const
{
    return m_catalog.ResolvePath(p_id, EditorResourceBackendMode::Development);
}

void EditorResources::PreloadStartupResources()
{
    GetShader("Grid");
    GetShader("Billboard");
    GetShader("DebugLitColor");
    // The selection outline is created on the first selection. Compiling these
    // variants lazily put roughly 0.8s on that first click for large objects,
    // so pay for them during startup with the rest of the editor resources.
    GetShader("SelectionOutlineMask");
    GetShader("SelectionOutlineComposite");

    GetMesh("Plane");
    GetMesh("Vertical_Plane");
    GetMesh("Camera");
}

NLS::Render::Mesh* EditorResources::LoadMesh(const std::string& p_id)
{
    const auto found = m_meshPaths.find(p_id);
    if (found == m_meshPaths.end())
        return nullptr;

    const auto sourcePath = ResolveDevelopmentPath(found->second);
    if (!sourcePath.has_value())
    {
        NLS_LOG_WARNING("[EditorResources] Missing catalog path for mesh resource \"" + found->second + "\"");
        return nullptr;
    }

    const auto loadStart = Clock::now();
    auto& meshManager = NLS::Core::ServiceLocator::Get<NLS::Core::MeshManager>();
    const auto resourcePath = EnsureEditorHelperMeshArtifact(m_projectAssetsPath, p_id, sourcePath->string());
    auto* mesh = resourcePath.has_value()
        ? meshManager.GetResource(resourcePath->string(), true)
        : nullptr;
    if (mesh != nullptr)
    {
        m_meshes[p_id] = mesh;
        LogEditorResourceLoad("mesh", p_id, loadStart);
    }

    return mesh;
}

NLS::Render::Shader* EditorResources::LoadShader(const std::string& p_id)
{
    const auto found = m_shaderPaths.find(p_id);
    if (found == m_shaderPaths.end())
        return nullptr;

    const auto shaderPath = ResolveDevelopmentPath(found->second);
    if (!shaderPath.has_value())
    {
        NLS_LOG_WARNING("[EditorResources] Missing catalog path for shader resource \"" + found->second + "\"");
        return nullptr;
    }

    const auto loadStart = Clock::now();
    auto* shader = NLS::Render::ShaderLoader::CreateBuiltInHlsl(shaderPath->string(), m_projectAssetsPath);
    if (shader != nullptr)
    {
        m_shaders[p_id] = shader;
        LogEditorResourceLoad("shader", p_id, loadStart);
    }

    return shader;
}
