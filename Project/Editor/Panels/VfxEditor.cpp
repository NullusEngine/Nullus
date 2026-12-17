#include "Panels/VfxEditor.h"
#include "Panels/EditorPanelPrimitives.h"

#include "Assets/AssetDatabase.h"
#include "Core/Context.h"
#include "Core/EditorActions.h"
#include "Inspector/InspectorValueField.h"
#include "Panels/AssetBrowser.h"
#include "UI/RetainedEditorForm.h"
#include "VFX/Editor/VfxClipboard.h"
#include "VFX/Editor/VfxPreviewCamera.h"
#include "VFX/Editor/VfxSession.h"
#include "VFX/Editor/VfxSystemPreview.h"

#include <Engine/Rendering/ParticleSpriteMaterial.h>
#include <Guid.h>
#include <ServiceLocator.h>
#include <UI/Controls/Image.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/NodeCanvas.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Rendering/UiDrawDataSnapshot.h>
#include <Windowing/Dialogs/OpenFileDialog.h>
#include <Windowing/Dialogs/SaveFileDialog.h>
#include <Rendering/Context/Driver.h>
#include <Rendering/Context/DriverAccess.h>
#include <Rendering/RHI/Core/RHIRenderSurfaceConvention.h>
#include <Settings/EditorSettings.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <map>
#include <utility>

namespace NLS::Editor
{
namespace author = NLS::VFX;

namespace
{
EditorUndoService* UndoService()
{
    return NLS::Core::ServiceLocator::Contains<EditorUndoService>() ? &NLS_SERVICE(EditorUndoService) : nullptr;
}

double Now()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

const author::Emitter* FindEmitter(const author::System& system, const std::string& id)
{
    for (const auto& emitter : system.emitters) if (emitter.settings.id == id) return &emitter;
    return nullptr;
}

author::Emitter* FindEmitter(author::System& system, const std::string& id)
{
    for (auto& emitter : system.emitters) if (emitter.settings.id == id) return &emitter;
    return nullptr;
}

const author::Stack* FindStack(const author::Emitter& emitter, const std::string& id)
{
    for (const auto& stack : emitter.stacks) if (stack.id == id) return &stack;
    return nullptr;
}

bool FindModule(const author::Emitter& emitter, const std::string& moduleId, std::string& emitterId, std::string& stackId)
{
    for (const auto& stack : emitter.stacks)
        for (const auto& module : stack.modules)
            if (module.id == moduleId)
            {
                emitterId = emitter.settings.id;
                stackId = stack.id;
                return true;
            }
    return false;
}

}

struct VfxEditor::Document
{
    EditorUndoService undo;
    VfxSession session{&undo};
    VfxSystemPreview preview;
    VfxPreviewCamera camera;
    UI::UiTextureId previewTexture{};
    std::shared_ptr<Render::RHITextureView> previewView;
    std::shared_ptr<const EditorGridShaders> gridShaders;
    std::shared_ptr<const EditorGridShaders> axesShaders;
    uint64_t previewedRevision = 0;
    uint32_t previewWidth = 0;
    uint32_t previewHeight = 0;
    double nextLibraryCheck = 0.0;
    float frameRate = 60.0f;
    bool perspective = true;
    bool isolate = false;
    bool showGrid = false;
    bool showOriginAxis = true;
    bool showBounds = false;
    bool showParticleCounts = true;
    bool loopRange = true;
    bool showPreview = true;
    bool showDetails = true;
    bool showParameters = true;
    bool showTimeline = true;
    bool showLog = true;
    bool showOverview = true;
    UI::NodeCanvas overviewCanvas;
    bool overviewCanvasInitialized = false;
    std::map<std::string, Maths::Vector2> overviewPositions;

    std::string Title() const
    {
        const auto& asset = session.document.Asset();
        return asset.name + (session.document.IsDirty() ? " *" : "") + "   Emitters: " + std::to_string(asset.emitters.size()) + "   Age: " + std::to_string(session.Instance().Age()).substr(0, 5) + " s";
    }

    const bool* PanelFlag(const std::string& label) const
    {
        return const_cast<Document*>(this)->PanelFlagMutable(label);
    }
    bool* PanelFlag(const std::string& label)
    {
        return PanelFlagMutable(label);
    }
    bool* PanelFlagMutable(const std::string& label)
    {
        static const std::map<std::string, bool Document::*> flags{
            {"Preview", &Document::showPreview}, {"Details", &Document::showDetails},
            {"Parameters", &Document::showParameters}, {"User Parameters", &Document::showParameters},
            {"Timeline", &Document::showTimeline}, {"Niagara Log", &Document::showLog},
            {"System Overview", &Document::showOverview}, {"Local Modules", &Document::showOverview},
        };
        const auto found = flags.find(label);
        return found == flags.end() ? nullptr : &(this->*found->second);
    }
};

struct VfxEditor::State
{
    std::filesystem::path cacheRoot;
    std::vector<std::unique_ptr<Document>> documents;
    size_t active = 0;
    author::SourceLibrary library;
    // The particle library is only needed when the editor is actually shown. Loading it in the
    // constructor made every editor startup scan the project and engine asset roots even though
    // this panel is closed by default.
    bool libraryLoaded = false;
    std::string libraryError;
    std::string error;
    std::unique_ptr<Dialogs::OpenFileDialog> open;
    std::unique_ptr<Dialogs::SaveFileDialog> save;
    Document* saving = nullptr;
    Document* closing = nullptr;
    std::string pendingClosePath;
    std::shared_ptr<const AssetDatabasePublishedState> assets;
    double nextLibraryRefresh = 0.0;
};

VfxEditor::VfxEditor(const std::string& title, bool opened, std::filesystem::path cacheRoot)
    : UI::Panel({.name = title, .identity = "vfx-editor", .dock = UI::EPanelDock::Center,
        .opened = opened, .minSize = {900.0f, 600.0f}}),
      m_state(std::make_unique<State>())
{
    m_state->cacheRoot = std::move(cacheRoot);
}

VfxEditor::~VfxEditor() = default;

size_t VfxEditor::DocumentCount() const { return m_state->documents.size(); }

VfxEditor::Document* VfxEditor::ActiveDocument()
{
    return m_state->documents.empty() ? nullptr : m_state->documents[std::min(m_state->active, m_state->documents.size() - 1)].get();
}

const VfxEditor::Document* VfxEditor::ActiveDocument() const
{
    return const_cast<VfxEditor*>(this)->ActiveDocument();
}

VfxEditor::Document* VfxEditor::ResolveDocument(const std::string& targetId)
{
    if (targetId.empty()) return ActiveDocument();
    for (const auto& document : m_state->documents)
        if (document->session.document.Asset().id == targetId) return document.get();
    return nullptr;
}

size_t VfxEditor::ActiveEmitterCount() const
{
    const auto* document = ActiveDocument();
    return document ? document->session.document.Asset().emitters.size() : 0;
}

void VfxEditor::RefreshLibrary()
{
    MarkContentDirty();
    if (!NLS::Core::ServiceLocator::Contains<Context>()) return;
    const auto& context = NLS_SERVICE(Context);
    const std::array roots{std::filesystem::path(context.projectAssetsPath), std::filesystem::path(context.engineAssetsPath)};
    author::SourceLibrary library;
    std::string error;
    if (!library.Refresh(roots, error))
    {
        m_state->libraryError = error;
        return;
    }
    m_state->libraryError.clear();
    m_state->library = std::move(library);
    for (auto& document : m_state->documents)
    {
        document->session.SetLibrary(m_state->library);
        if (!document->session.Rebuild()) m_state->error = document->session.document.Error();
    }
}

void VfxEditor::EnsureLibraryLoaded()
{
    if (m_state->libraryLoaded)
        return;
    m_state->libraryLoaded = true;
    RefreshLibrary();
}

void VfxEditor::NewDocument()
{
    EnsureLibraryLoaded();
    auto document = std::make_unique<Document>();
    document->session.SetLibrary(m_state->library);
    (void)document->session.Rebuild(true);
    m_state->documents.push_back(std::move(document));
    m_state->active = m_state->documents.size() - 1;
    Open();
    Focus();
}

bool VfxEditor::OpenDocument(const std::filesystem::path& path)
{
    if (path.empty()) return false;
    EnsureLibraryLoaded();
    for (size_t index = 0; index < m_state->documents.size(); ++index)
        if (m_state->documents[index]->session.document.Path().lexically_normal() == path.lexically_normal())
        {
            m_state->active = index;
            Open();
            Focus();
            return true;
        }
    auto document = std::make_unique<Document>();
    if (!document->session.document.Load(path))
    {
        m_state->error = document->session.document.Error();
        Open();
        Focus();
        return false;
    }
    document->session.SetLibrary(m_state->library);
    if (!document->session.Rebuild(true)) m_state->error = document->session.document.Error();
    m_state->documents.push_back(std::move(document));
    m_state->active = m_state->documents.size() - 1;
    Open();
    Focus();
    return true;
}

void VfxEditor::Save(Document& document)
{
    const auto path = document.session.document.Path();
    if (!path.empty())
    {
        if (!document.session.document.Save()) m_state->error = document.session.document.Error();
        else Publish(document);
        return;
    }
    if (!m_state->save)
    {
        m_state->saving = &document;
        m_state->save = std::make_unique<Dialogs::SaveFileDialog>("Save Particle System", "ParticleSystem.vfx",
            std::vector<std::string>{"Particle System", "*.vfx"}, true);
    }
}

void VfxEditor::Publish(Document& document)
{
    if (!NLS::Core::ServiceLocator::Contains<Context>()) return;
    const auto& context = NLS_SERVICE(Context);
    const auto path = std::filesystem::absolute(document.session.document.Path()).lexically_normal();
    const auto assets = std::filesystem::absolute(context.projectAssetsPath).lexically_normal();
    const auto relative = path.lexically_relative(assets);
    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") return;
    const auto roots = MakeProjectEditorAssetRoots(std::filesystem::path(context.projectPath));
    const auto databaseRoots = roots;
    if (!NLS::Editor::AssetDatabase::Refresh(databaseRoots) || !NLS::Editor::AssetDatabase::ImportAsset(ToEditorAssetPath(roots, path), databaseRoots))
    {
        m_state->error = "The source asset was saved, but its runtime program could not be imported.";
        if (!NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots).empty())
            m_state->error += "\n" + NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots).back().message;
    }
}

void VfxEditor::AddEmitter(Document& document)
{
    author::System candidate;
    candidate.CopyAuthoringStateFrom(document.session.document.Asset());
    author::Emitter emitter;
    emitter.settings.id = Guid::New().ToString();
    emitter.settings.name = "Emitter " + std::to_string(candidate.emitters.size() + 1);
    candidate.emitters.push_back(std::move(emitter));
    if (!document.session.document.Apply(candidate, "Add emitter")) m_state->error = document.session.document.Error();
}

void VfxEditor::AddModule(Document& document, const std::string& script)
{
    auto& session = document.session;
    if (!session.AddModule(session.selectedEmitter, session.selectedStack, script))
        m_state->error = session.ActionError();
}

bool VfxEditor::FocusPreview(Document& document, bool selectedOnly)
{
    MarkContentDirty();
    auto& session = document.session;
    std::array<float, 3> center{0, 0, 0};
    float radius = 0.0f;
    unsigned count = 0;
    const auto& system = session.document.Asset();
    for (const auto& emitter : system.emitters)
    {
        if (selectedOnly && emitter.settings.id != session.selectedEmitter) continue;
        ++count;
        for (size_t axis = 0; axis < 3; ++axis)
        {
            center[axis] += emitter.position[axis];
            radius = (std::max)(radius, std::abs(emitter.position[axis]));
        }
        radius = (std::max)(radius, static_cast<float>(emitter.settings.capacity) > 0.0f ? 2.0f : 1.0f);
    }
    if (!count) { document.camera.ResetFocus(); return false; }
    for (auto& axis : center) axis /= static_cast<float>(count);
    document.camera.Focus(center, (std::max)(radius + 3.0f, 5.0f));
    return true;
}

bool VfxEditor::IsCommandEnabled(const std::string& id, const std::string& targetId) const
{
    if (id == "File.New" || id == "File.Open") return true;
    const auto* document = const_cast<VfxEditor*>(this)->ResolveDocument(targetId);
    if (!document) return false;
    const auto& session = document->session;
    static const std::map<std::string, bool (*)(const Document&)> checks{
        {"Edit.Undo", [](const Document& value) { return value.undo.CanUndo(); }},
        {"Edit.Redo", [](const Document& value) { return value.undo.CanRedo(); }},
        {"Edit.Copy", [](const Document& value) { return !value.session.SelectedModules().empty() || !value.session.SelectedEmitters().empty(); }},
        {"Edit.Cut", [](const Document& value) { return !value.session.SelectedModules().empty() || !value.session.SelectedEmitters().empty(); }},
        {"Edit.Paste", [](const Document&) { return !VfxClipboard::Get().Empty(); }},
        {"File.Save", [](const Document& value) { return value.session.document.IsDirty() || value.session.document.Path().empty(); }},
        {"Simulation.Reset", [](const Document& value) { return value.session.Program() != nullptr; }},
        {"Simulation.PlayPause", [](const Document& value) { return value.session.Program() != nullptr; }},
        {"Simulation.Step", [](const Document& value) { return value.session.Program() != nullptr; }},
        {"Simulation.StepBack", [](const Document& value) { return value.session.Program() != nullptr; }},
        {"Module.Delete", [](const Document& value) { return !value.session.SelectedModules().empty(); }},
        {"Emitter.Add", [](const Document&) { return true; }},
        {"Select.Isolate", [](const Document& value) { return !value.session.selectedEmitter.empty(); }},
        {"Select.DisableEmitters", [](const Document& value) { return !value.session.SelectedEmitters().empty(); }},
        {"Select.EnableEmitters", [](const Document& value) { return !value.session.SelectedEmitters().empty(); }},
        {"Preview.FocusSelection", [](const Document&) { return true; }},
        {"Preview.FocusAll", [](const Document&) { return true; }},
    };
    (void)session;
    const auto found = checks.find(id);
    return found != checks.end() && found->second(*document);
}

bool VfxEditor::IsCommandChecked(const std::string& id) const
{
    const auto* document = ActiveDocument();
    if (!document) return false;
    const auto& session = document->session;
    static const std::map<std::string, bool (*)(const Document&)> checks{
        {"Compile.AutoCompile", [](const Document& value) { return value.session.autoCompile; }},
        {"Preview.Grid", [](const Document& value) { return value.showGrid; }},
        {"Preview.Bounds", [](const Document& value) { return value.showBounds; }},
        {"Preview.OriginAxis", [](const Document& value) { return value.showOriginAxis; }},
        {"Preview.ParticleCounts", [](const Document& value) { return value.showParticleCounts; }},
        {"Preview.ToggleProjection", [](const Document& value) { return value.perspective; }},
        {"Select.Isolate", [](const Document& value) { return value.isolate; }},
        {"Simulation.PlayPause", [](const Document& value) { return value.session.playing; }},
        {"Select.Loop", [](const Document& value) { return value.loopRange; }},
    };
    (void)session;
    const auto found = checks.find(id);
    return found != checks.end() && found->second(*document);
}

bool VfxEditor::ExecuteCommand(const std::string& id, const std::string& targetId)
{
    if (id == "File.New") { NewDocument(); return true; }
    if (id == "File.Open") { OpenDocumentDialog(); return true; }
    auto* document = ResolveDocument(targetId);
    if (!document || !IsCommandEnabled(id, targetId)) return false;
    MarkContentDirty();
    auto& session = document->session;
    if (id == "File.Save") { Save(*document); return true; }
    if (id == "Edit.Undo") { session.document.EndEdit(); (void)document->undo.RequestUndo(); return true; }
    if (id == "Edit.Redo") { session.document.EndEdit(); (void)document->undo.RequestRedo(); return true; }
    if (id == "Edit.Copy" || id == "Edit.Cut")
    {
        const auto& system = session.document.Asset();
        if (!session.SelectedModules().empty()) VfxClipboard::Get().CopyModules(system, session.SelectedModules());
        else if (!session.SelectedEmitters().empty()) VfxClipboard::Get().CopyEmitters(system, session.SelectedEmitters());
        if (id == "Edit.Cut") (void)session.DeleteModules(session.SelectedModules());
        return true;
    }
    if (id == "Edit.Paste")
    {
        author::System candidate;
        candidate.CopyAuthoringStateFrom(session.document.Asset());
        std::vector<std::string> created;
        std::string error;
        const bool pasted = VfxClipboard::Get().HasModules()
            ? VfxClipboard::Get().PasteModules(candidate, session.selectedEmitter, session.selectedStack, created, error)
            : VfxClipboard::Get().PasteEmitters(candidate, created, error);
        if (!pasted) { m_state->error = error; return false; }
        if (!session.document.Apply(candidate, "Paste VFX selection")) { m_state->error = session.document.Error(); return false; }
        session.SelectModules(created);
        return true;
    }
    if (id == "Compile") { (void)session.Rebuild(true); return true; }
    if (id == "Compile.AutoCompile") { session.autoCompile = !session.autoCompile; return true; }
    if (id == "Simulation.Reset") { session.Reset(); return true; }
    if (id == "Simulation.PlayPause") { session.playing = !session.playing; return true; }
    if (id == "Simulation.Step") { session.Advance(1.0 / (std::max)(1.0f, document->frameRate)); return true; }
    if (id == "Simulation.StepBack") { session.Seek((std::max)(0.0, session.Instance().Age() - 1.0 / (std::max)(1.0f, document->frameRate))); return true; }
    if (id == "Preview.Grid") { document->showGrid = !document->showGrid; return true; }
    if (id == "Preview.Bounds") { document->showBounds = !document->showBounds; return true; }
    if (id == "Preview.OriginAxis") { document->showOriginAxis = !document->showOriginAxis; return true; }
    if (id == "Preview.ParticleCounts") { document->showParticleCounts = !document->showParticleCounts; return true; }
    if (id == "Preview.ToggleProjection")
    {
        document->perspective = !document->perspective;
        document->camera.Camera().SetProjectionMode(document->perspective ? Render::EProjectionMode::PERSPECTIVE : Render::EProjectionMode::ORTHOGRAPHIC);
        return true;
    }
    if (id == "Preview.FocusSelection") return FocusPreview(*document, true);
    if (id == "Preview.FocusAll") return FocusPreview(*document, false);
    if (id == "Select.Isolate") { document->isolate = !document->isolate; return true; }
    if (id == "Select.DisableEmitters" || id == "Select.EnableEmitters")
        return session.SetEmittersEnabled(session.SelectedEmitters(), id == "Select.EnableEmitters");
    if (id == "Emitter.Add") { AddEmitter(*document); return true; }
    if (id == "Module.Delete") return session.DeleteModules(session.SelectedModules());
    return false;
}

bool VfxEditor::SetWorkspacePanel(const std::string& label, bool visible)
{
    auto* document = ActiveDocument();
    bool* flag = document ? document->PanelFlag(label) : nullptr;
    if (!flag) return false;
    if (*flag != visible)
        MarkContentDirty();
    *flag = visible;
    return true;
}

bool VfxEditor::IsWorkspacePanelVisible(const std::string& label) const
{
    const auto* document = ActiveDocument();
    const bool* flag = document ? document->PanelFlag(label) : nullptr;
    return flag && *flag;
}

void VfxEditor::OpenDocumentDialog()
{
    if (!m_state->open)
        m_state->open = std::make_unique<Dialogs::OpenFileDialog>("Open Particle System", "",
            std::vector<std::string>{"Particle System", "*.vfx"});
}

void VfxEditor::TickPreview(Document& document, uint32_t width, uint32_t height)
{
    width = std::clamp(width, 1u, 4096u);
    height = std::clamp(height, 1u, 4096u);
    document.previewWidth = width;
    document.previewHeight = height;
    document.session.SetCameraContext(document.camera.MakeContext(width, height));
    if (!NLS::Core::ServiceLocator::Contains<Render::Driver>())
    {
        (void)document.session.TakeFrames();
        document.previewTexture = {};
        return;
    }
    auto& driver = NLS_SERVICE(Render::Driver);
    if (!document.session.Program() || !document.session.Program()->asset.emitters.size())
    {
        document.previewTexture = {};
        return;
    }
    if (NLS::Core::ServiceLocator::Contains<EditorActions>())
    {
        auto& panels = NLS_SERVICE(EditorActions).GetPanelsManager();
        if (panels.HasPanel("Asset Browser"))
            m_state->assets = panels.GetPanelAs<AssetBrowser>("Asset Browser").GetAssetDatabaseSnapshot();
    }
    const Engine::SpriteAssetResolver resolve = [this](const author::AssetReference& reference, NLS::Core::ArtifactType type,
        std::string& path, std::string& error)
    {
        if (m_state->assets)
            for (const auto& item : NLS::Editor::AssetDatabase::LoadAllAssetsAtPath(*m_state->assets, NLS::Editor::AssetDatabase::GUIDToAssetPath(*m_state->assets, reference.guid)))
                if (item.artifactType == type && Engine::MakeLocalIdentifierInFile(item.assetId.GetGuid(), item.subAssetKey) == reference.localId)
                {
                    path = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(*m_state->assets, item.assetPath, item.subAssetKey).string();
                    if (!path.empty()) return true;
                }
        error = m_state->assets ? "Particle asset reference is missing or has the wrong type" : "Waiting for the project asset index...";
        return false;
    };
    VfxSystemPreviewInput input;
    input.width = width;
    input.height = height;
    input.isolatedEmitter = document.isolate ? document.session.selectedEmitter : std::string{};
    input.camera = document.camera.MakeView(width, height);
    input.gridEye = document.camera.Camera().GetPosition();
    const auto& gridColor = EditorSettings::GetViewSettingsObject().sceneViewGrid;
    input.gridColor = {gridColor.r, gridColor.g, gridColor.b};
    input.showGrid = document.showGrid;
    input.showOriginAxis = document.showOriginAxis;
    const auto device = Render::DriverRendererAccess::GetExplicitDevice(driver);
    const auto backend = device->GetAdapter()->GetBackendType();
    if (input.showGrid && NLS::Core::ServiceLocator::Contains<Context>())
        if (const auto* grid = NLS_SERVICE(Context).editorResources->GetShader("Grid"))
        {
            if (!document.gridShaders || document.gridShaders->generation != grid->GetGeneration() || document.gridShaders->vertex.targetBackend != backend)
                document.gridShaders = CaptureEditorGridShaders(*grid, backend);
            input.gridShaders = document.gridShaders;
        }
    if (input.showOriginAxis && NLS::Core::ServiceLocator::Contains<Context>())
        if (const auto* shader = NLS_SERVICE(Context).shaderManager[":Shaders/DebugPrimitive.hlsl"])
        {
            if (!document.axesShaders || document.axesShaders->generation != shader->GetGeneration() || document.axesShaders->vertex.targetBackend != backend)
                document.axesShaders = CaptureEditorGridShaders(*shader, backend);
            input.axesShaders = document.axesShaders;
        }
    bool valid = true;
    std::string error;
    for (const auto& emitter : document.session.Program()->asset.emitters)
    {
        std::vector<author::SpriteMaterial> materials;
        std::vector<std::shared_ptr<const author::MeshRenderGeometry>> meshes;
        if (emitter.renderer == author::RendererType::Mesh && !Engine::CaptureParticleMesh(emitter.mesh, meshes, error, resolve))
        {
            valid = false;
            break;
        }
        for (size_t slot = 0; slot < (std::max)(size_t{1}, meshes.size()); ++slot)
        {
            author::SpriteMaterial material;
            const auto settings = meshes.empty() ? emitter.sprite : author::ResolveMeshSlotMaterialSettings(emitter.sprite, emitter.mesh, slot);
            if (!Engine::CaptureParticleSpriteMaterial(settings, material, error, resolve, document.session.Parameters()))
            {
                valid = false;
                break;
            }
            materials.push_back(std::move(material));
        }
        input.materials.push_back(std::move(materials));
        input.meshes.push_back(std::move(meshes));
    }
    if (!valid)
    {
        m_state->error = error;
        document.previewTexture = {};
        return;
    }
    document.preview.Update(device, document.session.Program(), document.session.TakeFrames(),
        m_state->cacheRoot / "Shaders", std::move(input));
    const auto view = document.preview.View();
    document.previewView = view;
    document.previewTexture = Render::DriverUIAccess::RegisterUiTextureView(driver, view,
        UI::UiTextureSynchronizationScope::PreviousFrameOrStatic);
    document.previewedRevision = document.session.document.Revision();
}

void VfxEditor::Update(float deltaTime)
{
    if (m_state->open && m_state->open->Ready(0))
    {
        const auto paths = m_state->open->Result();
        m_state->open.reset();
        if (!paths.empty()) OpenDocument(paths.front());
    }
    if (m_state->save && m_state->save->Ready(0))
    {
        auto path = std::filesystem::path(m_state->save->Result());
        m_state->save.reset();
        if (!path.empty() && m_state->saving)
        {
            if (path.extension().empty()) path += ".vfx";
            if (!m_state->saving->session.document.Save(path)) m_state->error = m_state->saving->session.document.Error();
            else Publish(*m_state->saving);
        }
        m_state->saving = nullptr;
    }
    if (Now() >= m_state->nextLibraryRefresh)
    {
        m_state->nextLibraryRefresh = Now() + 5.0;
        if (!m_state->libraryError.empty()) RefreshLibrary();
    }
    for (const auto& owned : m_state->documents)
    {
        auto& document = *owned;
        auto& session = document.session;
        if (session.autoCompile && session.IsOutOfDate()) (void)session.Rebuild();
        const bool advancing = NLS::Core::ServiceLocator::Contains<Render::Driver>() && document.preview.CanAdvance();
        if (!advancing) session.Tick(deltaTime);
        if (document.loopRange && session.playing && session.Program() && session.Instance().Age() >= session.rangeEnd) session.Reset();
        if (!NLS::Core::ServiceLocator::Contains<Render::Driver>()) (void)session.TakeFrames();
        if (document.showPreview && document.previewWidth > 0 && document.previewHeight > 0 &&
            (document.previewedRevision != session.document.Revision() || session.IsOutOfDate() || document.preview.CanAdvance()))
            TickPreview(document, document.previewWidth, document.previewHeight);
    }
}
}

namespace NLS::Editor
{
std::unique_ptr<UI::UIElement> VfxEditor::BuildToolbar(Document& document, float width)
{
    const auto& session = document.session;
    const auto& asset = session.document.Asset();
    RetainedEditorForm form("vfx-toolbar/" + asset.id, width, 118);
    form.Button("File.New", "New", [this] { NewDocument(); });
    form.Button("File.Open", "Open", [this] { OpenDocumentDialog(); });
    form.Button("File.Save", "Save", [this, &document] { Save(document); });
    form.Button("Edit.Undo", "Undo", document.undo.CanUndo() ? std::function<void()>{[this, &document] { (void)ExecuteCommand("Edit.Undo"); }} : nullptr);
    form.Button("Edit.Redo", "Redo", document.undo.CanRedo() ? std::function<void()>{[this, &document] { (void)ExecuteCommand("Edit.Redo"); }} : nullptr);
    form.Button("Compile", "Compile", [this, &document] { (void)ExecuteCommand("Compile"); });
    form.Button("Simulation.PlayPause", session.playing ? "Pause" : "Play", [this, &document] { (void)ExecuteCommand("Simulation.PlayPause"); }, session.playing);
    form.Button("Simulation.Step", "Step", [this, &document] { (void)ExecuteCommand("Simulation.Step"); });
    form.Button("Simulation.Reset", "Restart", [this, &document] { (void)ExecuteCommand("Simulation.Reset"); });
    form.Button("Preview.FocusAll", "Focus", [this, &document] { (void)ExecuteCommand("Preview.FocusAll"); });
    form.Button("Preview.Grid", "Grid", [this] { (void)ExecuteCommand("Preview.Grid"); }, document.showGrid);
    form.Button("Preview.ToggleProjection", document.perspective ? "Perspective" : "Orthographic",
        [this] { (void)ExecuteCommand("Preview.ToggleProjection"); }, document.perspective);
    form.Button("Select.Isolate", "Isolate", [this] { (void)ExecuteCommand("Select.Isolate"); }, document.isolate);
    form.Label("document-title", document.Title());
    form.Label("compile-state", session.IsOutOfDate() ? "Out of date"
        : session.Issues().empty() ? "Compiled" : "Compile issues");
    if (!m_state->libraryError.empty()) form.Label("library-error", m_state->libraryError);
    if (!m_state->error.empty()) form.Label("error", m_state->error);
    return form.Finish();
}

std::unique_ptr<UI::UIElement> VfxEditor::BuildOverview(Document& document, float width, float height)
{
    auto& session = document.session;
    RetainedEditorForm form("vfx-overview/" + session.document.Asset().id, width, height);
    const auto& system = session.document.Asset();
    std::vector<UI::NodeCanvasNode> overviewNodes;
    std::vector<UI::NodeCanvasLink> overviewLinks;
    UI::NodeCanvasNode systemNode;
    systemNode.id = "system";
    systemNode.title = system.name.empty() ? std::string("Particle System") : system.name;
    systemNode.position = { 0.0f, 0.0f };
    systemNode.size = { 200.0f, 80.0f };
    systemNode.accent = { 0.85f, 0.65f, 0.30f, 1.0f };
    overviewNodes.push_back(systemNode);
    for (size_t emitterIndex = 0u; emitterIndex < system.emitters.size(); ++emitterIndex)
    {
        const auto& emitter = system.emitters[emitterIndex];
        const auto emitterId = "emitter:" + emitter.settings.id;
        UI::NodeCanvasNode emitterNode;
        emitterNode.id = emitterId;
        emitterNode.title = emitter.settings.name + (emitter.enabled ? "" : " (disabled)");
        const auto stored = document.overviewPositions.find(emitterId);
        emitterNode.position = stored != document.overviewPositions.end() ? stored->second :
            Maths::Vector2{ 300.0f, 40.0f + static_cast<float>(emitterIndex) * 160.0f };
        emitterNode.size = { 190.0f, 70.0f };
        emitterNode.inputs.push_back({ "in", "System" });
        emitterNode.outputs.push_back({ "out", "Stacks" });
        emitterNode.accent = { 0.35f, 0.55f, 0.85f, 1.0f };
        overviewNodes[0].outputs.push_back({ emitterId, emitter.settings.name });
        overviewNodes.push_back(std::move(emitterNode));
        overviewLinks.push_back({ "system", emitterId, emitterId, "in" });
        for (size_t stackIndex = 0u; stackIndex < emitter.stacks.size(); ++stackIndex)
        {
            const auto& stack = emitter.stacks[stackIndex];
            const auto stackId = "stack:" + emitter.settings.id + ":" + stack.id;
            UI::NodeCanvasNode stackNode;
            stackNode.id = stackId;
            stackNode.title = stack.name + " (" + std::to_string(stack.modules.size()) + ")";
            const auto storedStack = document.overviewPositions.find(stackId);
            stackNode.position = storedStack != document.overviewPositions.end() ? storedStack->second :
                Maths::Vector2{ 620.0f, 20.0f + static_cast<float>(emitterIndex) * 160.0f +
                    static_cast<float>(stackIndex) * 100.0f };
            stackNode.size = { 190.0f, 64.0f };
            stackNode.inputs.push_back({ "in", "Emitter" });
            stackNode.accent = { 0.45f, 0.75f, 0.55f, 1.0f };
            overviewNodes.push_back(std::move(stackNode));
            overviewLinks.push_back({ emitterId, "out", stackId, "in" });
        }
    }
    UI::NodeCanvasCallbacks overviewCallbacks;
    overviewCallbacks.onNodeSelected = [this, &session, &document](const std::string& id) {
        if (id == "system") { session.SelectSystem(); return; }
        if (id.rfind("emitter:", 0) == 0) { session.SelectEmitter(id.substr(8)); return; }
        if (id.rfind("stack:", 0) == 0)
        {
            const auto rest = id.substr(6);
            const auto split = rest.find(':');
            if (split != std::string::npos)
                session.SelectStack(rest.substr(0, split), rest.substr(split + 1));
        }
    };
    overviewCallbacks.onNodeMoved = [&document](const std::string& id, const Maths::Vector2 position) {
        document.overviewPositions[id] = position;
    };
    document.overviewCanvas.SetGraph(std::move(overviewNodes), std::move(overviewLinks));
    const float overviewHeight = (std::min)(300.0f, (std::max)(180.0f, height * 0.45f));
    if (!document.overviewCanvasInitialized)
    {
        document.overviewCanvas.FitToContent({ (std::max)(width - 8.0f, 1.0f), overviewHeight });
        document.overviewCanvasInitialized = true;
    }
    auto overviewElement = document.overviewCanvas.Build({(std::max)(width - 8.0f, 1.0f), overviewHeight}, overviewCallbacks);
    form.Add(std::move(overviewElement), overviewHeight);

    form.Button("system", system.name, [this, &session] { session.SelectSystem(); }, session.selection == VfxSelection::System);
    form.Button("Emitter.Add", "Add Emitter", [this, &document] { AddEmitter(document); });
    for (const auto& emitter : system.emitters)
    {
        const auto id = emitter.settings.id;
        form.Button("emitter/" + id, emitter.settings.name + (emitter.enabled ? "" : " (disabled)"),
            [this, &session, id] { session.SelectEmitter(id); }, session.IsEmitterSelected(id));
        for (const auto& stack : emitter.stacks)
        {
            form.Label("stack/" + stack.id, "  " + stack.name + " (" + std::to_string(stack.modules.size()) + ")");
            for (const auto& module : stack.modules)
            {
                const auto moduleId = module.id;
                const bool enabled = module.enabled;
                form.Button("module/" + moduleId, "    " + module.script + (enabled ? "" : " [off]"), [this, &session, id, stackId = stack.id, moduleId] {
                    session.SelectModule(id, stackId, moduleId);
                }, session.IsModuleSelected(moduleId));
                form.Button("module-enabled/" + moduleId, enabled ? "Disable" : "Enable", [this, &session, moduleId, enabled] {
                    (void)session.SetModulesEnabled({moduleId}, !enabled);
                }, !enabled);
            }
        }
    }
    auto addModule = FormProperty("add-module", "Add module", InspectorPropertyKind::Choice);
    for (const auto& [scriptId, script] : m_state->library.Scripts())
    {
        if (script->kind == author::AssetKind::Emitter) continue;
        addModule.choices.push_back({scriptId, script->name});
    }
    form.Field(std::move(addModule), meta::Variant(std::string{}), [this, &document](meta::Variant value, uint64_t) {
        const auto script = value.GetValue<std::string>();
        if (!script.empty()) AddModule(document, script);
    });
    form.Button("Module.Delete", "Delete Selected Modules", session.SelectedModules().empty() ? nullptr
        : std::function<void()>{[this, &document] { (void)ExecuteCommand("Module.Delete"); }});
    return form.Finish();
}

std::unique_ptr<UI::UIElement> VfxEditor::BuildDetails(Document& document, float width, float height)
{
    auto& session = document.session;
    RetainedEditorForm form("vfx-details/" + session.document.Asset().id + "/" + session.selectedEmitter, width, height);
    const auto& system = session.document.Asset();
    form.Field(FormProperty("system-name", "System name", InspectorPropertyKind::String), meta::Variant(system.name),
        [this, &document](meta::Variant value, uint64_t) {
            author::System edited;
            edited.CopyAuthoringStateFrom(document.session.document.Asset());
            edited.name = value.GetValue<std::string>();
            if (!document.session.document.Apply(edited, "Rename particle system")) m_state->error = document.session.document.Error();
        });
    const auto* emitter = FindEmitter(system, session.selectedEmitter);
    if (!emitter) return form.Finish();
    const auto id = emitter->settings.id;
    const auto mutate = [this, &document, id](std::string label, auto change) -> PropertyValueCommit {
        return [this, &document, id, label = std::move(label), change](meta::Variant value, uint64_t) {
            author::System edited;
            edited.CopyAuthoringStateFrom(document.session.document.Asset());
            for (auto& emitter : edited.emitters)
                if (emitter.settings.id == id) change(emitter, value);
            if (!document.session.document.Apply(edited, label)) m_state->error = document.session.document.Error();
        };
    };
    auto& settings = emitter->settings;
    const auto clickCommit = [](PropertyValueCommit commit)
    {
        return [commit = std::move(commit)] { commit(meta::Variant{}, 0u); };
    };
    form.Field(FormProperty("emitter-name", "Emitter name", InspectorPropertyKind::String), meta::Variant(settings.name),
        mutate("Rename emitter", [](auto& emitter, const meta::Variant& value) { emitter.settings.name = value.GetValue<std::string>(); }));
    form.Button("emitter-enabled", "Enabled", clickCommit(mutate("Toggle emitter", [](auto& emitter, const meta::Variant&) {
        emitter.enabled = !emitter.enabled;
    })), emitter->enabled);
    form.Field(FormChoice("emitter-target", "Simulation target", {"CPU", "GPU"}), meta::Variant(int32_t(settings.target)),
        mutate("Change simulation target", [](auto& emitter, const meta::Variant& value) {
            emitter.settings.target = author::SimulationTarget(value.GetValue<int32_t>());
        }));
    form.Field(FormChoice("emitter-renderer", "Renderer", {"Sprite", "Mesh", "Ribbon"}), meta::Variant(int32_t(settings.renderer)),
        mutate("Change emitter renderer", [](auto& emitter, const meta::Variant& value) {
            emitter.settings.renderer = author::RendererType(value.GetValue<int32_t>());
        }));
    auto rate = FormProperty("emitter-spawn-rate", "Spawn rate", InspectorPropertyKind::Double);
    rate.metadata.min = 0;
    form.Field(std::move(rate), meta::Variant(settings.spawnRate),
        mutate("Change spawn rate", [](auto& emitter, const meta::Variant& value) { emitter.settings.spawnRate = value.GetValue<double>(); }));
    auto duration = FormProperty("emitter-duration", "Duration", InspectorPropertyKind::Double);
    duration.metadata.min = 0;
    form.Field(std::move(duration), meta::Variant(settings.duration),
        mutate("Change emitter duration", [](auto& emitter, const meta::Variant& value) { emitter.settings.duration = value.GetValue<double>(); }));
    auto capacity = FormProperty("emitter-capacity", "Capacity", InspectorPropertyKind::UnsignedInteger32);
    capacity.metadata.min = 1;
    form.Field(std::move(capacity), meta::Variant(settings.capacity),
        mutate("Change emitter capacity", [](auto& emitter, const meta::Variant& value) { emitter.settings.capacity = value.GetValue<uint32_t>(); }));
    form.Button("emitter-looping", "Loop", clickCommit(mutate("Toggle emitter loop", [](auto& emitter, const meta::Variant&) {
        emitter.settings.looping = !emitter.settings.looping;
    })), settings.looping);
    form.Button("emitter-culling", "Frustum culling", clickCommit(mutate("Toggle frustum culling", [](auto& emitter, const meta::Variant&) {
        emitter.settings.frustumCulling = !emitter.settings.frustumCulling;
    })), settings.frustumCulling);
    form.Button("emitter-sort", "Sort by view depth", clickCommit(mutate("Toggle depth sorting", [](auto& emitter, const meta::Variant&) {
        emitter.settings.sortByViewDepth = !emitter.settings.sortByViewDepth;
    })), settings.sortByViewDepth);
    form.Button("emitter-collision", "Collision", clickCommit(mutate("Toggle emitter collision", [](auto& emitter, const meta::Variant&) {
        emitter.settings.collisionEnabled = !emitter.settings.collisionEnabled;
    })), settings.collisionEnabled);
    form.Label("selection", session.selectedEmitter.empty() ? "No emitter selected." : "Emitter: " + session.selectedEmitter);
    for (size_t index = 0; index < system.parameters.size(); ++index)
    {
        const auto parameter = system.parameters[index];
        form.Label("parameter/" + parameter.name, parameter.name);
    }
    return form.Finish();
}

std::unique_ptr<UI::UIElement> VfxEditor::BuildPreview(Document& document, float width, float height)
{
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "vfx-preview");
    RetainedEditorForm::Place(*root, {0, 0, width, height});
    root->SetBackgroundColor({0.05f, 0.05f, 0.06f, 1.0f});
    root->SetInteractive(true);
    if (document.previewTexture.IsValid())
    {
        auto image = std::make_unique<UI::Image>("vfx-preview-texture");
        UI::ImageOptions options;
        options.textureId = document.previewTexture.value;
        options.textureGeneration = document.previewTexture.generation;
        options.textureWidth = document.previewWidth;
        options.textureHeight = document.previewHeight;
        options.hasTextureUv = true;
        const auto flip = Render::GetRenderSurfaceConvention(
            NLS_SERVICE(Render::Driver).GetNativeDeviceInfo().backend).RequiresPresentedTextureVerticalFlip();
        options.uvTopLeft = flip ? Maths::Vector2{0, 1} : Maths::Vector2{0, 0};
        options.uvBottomRight = flip ? Maths::Vector2{1, 0} : Maths::Vector2{1, 1};
        (void)image->Synchronize(options);
        RetainedEditorForm::Place(*image, {0, 0, width, height});
        root->AddChild(std::move(image));
    }
    if (document.showParticleCounts || document.showBounds)
    {
        const auto view = document.camera.ViewProjection(document.previewWidth ? document.previewWidth : 1u,
            document.previewHeight ? document.previewHeight : 1u);
        auto overlay = std::make_unique<UI::Shape>("vfx-preview-overlay");
        RetainedEditorForm::Place(*overlay, {0, 0, width, height});
        for (const auto& emitter : document.session.document.Asset().emitters)
        {
            const float x = emitter.position[0];
            const float y = emitter.position[1];
            const float z = emitter.position[2];
            const float clipX = view[0] * x + view[1] * y + view[2] * z + view[3];
            const float clipY = view[4] * x + view[5] * y + view[6] * z + view[7];
            const float clipW = view[12] * x + view[13] * y + view[14] * z + view[15];
            if (clipW <= 1e-6f) continue;
            const Maths::Vector2 point{(clipX / clipW * 0.5f + 0.5f) * width, (0.5f - clipY / clipW * 0.5f) * height};
            if (document.showParticleCounts) overlay->AddShapeCircle(point, 4.0f, {1.0f, 0.8f, 0.2f, 0.9f});
            if (document.showBounds) overlay->AddShapeRing(point, 10.0f, 12.0f, 0, 6.2831853f, {0.4f, 0.9f, 0.5f, 0.8f});
        }
        if (overlay->HasShapes()) root->AddChild(std::move(overlay));
    }
    root->AddEventListener(UI::UIEventType::Scroll, [&document](UI::UIEvent& event) {
        auto& camera = document.camera.Camera();
        camera.SetFov(std::clamp(camera.GetFov() - event.wheel * 2.0f, 10.0f, 140.0f));
        event.StopPropagation();
    });
    root->AddEventListener(UI::UIEventType::KeyDown, [this, &document](UI::UIEvent& event) {
        if (event.keyCode == 70u) { (void)FocusPreview(document, true); event.StopPropagation(); }
    });
    return root;
}

std::unique_ptr<UI::UIElement> VfxEditor::BuildDiagnostics(Document& document, float width, float height)
{
    auto& session = document.session;
    RetainedEditorForm form("vfx-diagnostics/" + session.document.Asset().id, width, height);
    if (!session.ActionError().empty()) form.Label("action", session.ActionError());
    for (size_t index = 0; index < session.Issues().size(); ++index)
    {
        const auto& issue = session.Issues()[index];
        form.Label("issue/" + std::to_string(index), issue.message);
    }
    if (session.Issues().empty()) form.Label("clean", "Compile produced no diagnostics.");
    for (const auto& [name, value] : session.Parameters())
        form.Label("parameter/" + name, name + " = " + std::to_string(value[0]));
    return form.Finish();
}

void VfxEditor::PrepareContent()
{
    ObserveContent(m_state->active, m_state->closing, m_state->error, m_state->libraryError);
    auto* document = ActiveDocument();
    ObserveContent(document);
    if (!document)
        return;
    const auto& session = document->session;
    ObserveContent(session.document.Revision(), session.document.IsDirty(), session.ProgramGeneration(), session.IsOutOfDate());
    ObserveContent(document->undo.CanUndo(), document->undo.CanRedo(), session.ActionError(), session.playing);
    ObserveContent(session.selection, session.selectedEmitter, session.selectedStack, session.selectedModule);
    ObserveContent(session.SelectedEmitters(), session.SelectedModules());
    for (const auto& issue : session.Issues())
        ObserveContent(issue.message);
    for (const auto& [name, value] : session.Parameters())
        ObserveContent(name, value[0]);
    ObserveContent(document->previewTexture.value, document->previewTexture.generation, document->camera.Camera().GetFov());
}

void VfxEditor::UpdateContent(UI::UIElement& root, float, float)
{
    if (const auto* document = ActiveDocument())
        if (auto* title = root.FindByName("document-title"))
            title->SetText(document->Title());
}

std::unique_ptr<UI::UIElement> VfxEditor::BuildContent(float width, float height)
{
    EnsureLibraryLoaded();
    UI::IdentityScopeGuard identity(GetContentIdentity());
    if (!m_state->documents.empty() && m_state->active >= m_state->documents.size()) m_state->active = m_state->documents.size() - 1;
    const float toolbarHeight = 118.0f;
    if (m_state->documents.empty())
    {
        RetainedEditorForm form("vfx-empty", width, height);
        form.Button("File.New", "New Particle System", [this] { NewDocument(); });
        form.Button("File.Open", "Open Particle System", [this] { OpenDocumentDialog(); });
        form.Label("hint", "A document is needed before the editor can show a system.");
        return form.Finish();
    }
    if (m_state->closing)
    {
        auto* closing = m_state->closing;
        RetainedEditorForm form("vfx-close", width, 120);
        form.Label("close", "Save changes to " + closing->session.document.Asset().name + "?");
        form.Button("close-save", "Save", [this, closing] {
            Save(*closing);
            if (!closing->session.document.IsDirty())
            {
                std::erase_if(m_state->documents, [closing](const auto& entry) { return entry.get() == closing; });
                m_state->closing = nullptr;
            }
        });
        form.Button("close-discard", "Discard", [this, closing] {
            std::erase_if(m_state->documents, [closing](const auto& entry) { return entry.get() == closing; });
            m_state->closing = nullptr;
            m_state->active = m_state->documents.empty() ? 0 : std::min(m_state->active, m_state->documents.size() - 1);
        });
        form.Button("close-cancel", "Cancel", [this] { m_state->closing = nullptr; });
        return form.Finish();
    }

    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "vfx-editor");
    RetainedEditorForm::Place(*root, {0, 0, width, height});
    ApplyPanelSurface(*root);
    auto& document = *m_state->documents[m_state->active];
    root->AddChild(BuildToolbar(document, width));
    const float bodyHeight = (std::max)(80.0f, height - toolbarHeight);
    const float left = (std::min)(260.0f, width * 0.25f);
    const float right = (std::min)(320.0f, width * 0.30f);
    const float centre = (std::max)(120.0f, width - left - right);
    if (document.showOverview && document.showPreview)
    {
        auto overview = BuildOverview(document, left, bodyHeight);
        RetainedEditorForm::Place(*overview, {0, toolbarHeight, left, bodyHeight});
        root->AddChild(std::move(overview));
    }
    if (document.showPreview)
    {
        auto preview = BuildPreview(document, centre, bodyHeight);
        RetainedEditorForm::Place(*preview, {left, toolbarHeight, centre, bodyHeight});
        root->AddChild(std::move(preview));
    }
    if (document.showDetails || document.showParameters || document.showLog)
    {
        const float detailsHeight = (std::max)(120.0f, bodyHeight * 0.55f);
        auto details = BuildDetails(document, right, detailsHeight);
        RetainedEditorForm::Place(*details, {width - right, toolbarHeight, right, detailsHeight});
        root->AddChild(std::move(details));
        auto diagnostics = BuildDiagnostics(document, right, (std::max)(80.0f, bodyHeight - detailsHeight - 4.0f));
        RetainedEditorForm::Place(*diagnostics, {width - right, toolbarHeight + detailsHeight, right, bodyHeight - detailsHeight - 4.0f});
        root->AddChild(std::move(diagnostics));
    }
    return root;
}
}
