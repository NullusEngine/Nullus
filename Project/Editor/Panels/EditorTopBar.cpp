#include "Panels/EditorTopBar.h"
#include "Core/Filesystem/FileSystem.h"

#include "Core/EditorActions.h"
#include "Core/EditorStyle.h"
#include "Core/Context.h"
#include "UI/EditorUiScale.h"
#include "Core/PlayModeController.h"
#include "Core/PanelsManager.h"
#include "Debug/TracyProfilerLauncher.h"
#include "Panels/AnalysisPanel.h"
#include "Icons/IconPainter.h"
#include "Panels/MainToolbarRegistry.h"
#include "Panels/Toolbar.h"
#include "Shortcuts/EditorCommandInvocation.h"
#include "Utils/GameObjectCreationMenu.h"

#include <Debug/Logger.h>
#include <Rendering/Context/DriverAccess.h>
#include <UI/Controls/Button.h>
#include <UI/Core/IdentityScope.h>
#include <Utils/SystemCalls.h>

#include <algorithm>
#include <array>
#include <utility>

namespace NLS::Editor
{
namespace
{
MenuBar::Entry MakeActionEntry(std::string id, std::string label, std::function<void()> action, bool selected = false)
{
    MenuBar::Entry entry;
    entry.id = std::move(id);
    entry.label = std::move(label);
    entry.execute = std::move(action);
    entry.selected = selected;
    entry.enabled = static_cast<bool>(entry.execute);
    return entry;
}

MenuBar::Entry MakeSeparatorEntry(std::string id)
{
    MenuBar::Entry entry;
    entry.id = std::move(id);
    entry.separator = true;
    entry.enabled = false;
    return entry;
}

MenuBar::Entry MakeSubmenuEntry(std::string id, std::string label, std::vector<MenuBar::Entry> children)
{
    MenuBar::Entry entry;
    entry.id = std::move(id);
    entry.label = std::move(label);
    entry.enabled = !children.empty();
    entry.submenu = std::move(children);
    return entry;
}

MenuBar::Entry MakeCommandEntry(std::string label, const char* id, bool enabled = true)
{
    const std::string key{id};
    std::string shortcut;
    if (NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
        shortcut = NLS_SERVICE(EditorShortcutService).GetBindingDisplayText(key);
    std::function<void()> action;
    if (enabled) action = [key] { InvokeEditorCommand(key, CommandSource::Menu); };
    MenuBar::Entry entry = MakeActionEntry(key, std::move(label), std::move(action));
    entry.shortcut = std::move(shortcut);
    return entry;
}
}

// Row shapes shared by every category. A builder only describes its commands; ids, separators,
// shortcut columns and submenu enablement stay in one place.
class EditorTopBar::EntryList
{
public:
    explicit EntryList(std::vector<MenuBar::Entry>& entries)
        : m_entries(entries)
    {
    }

    void Add(std::string label, std::function<void()> action = {}, bool selected = false)
    {
        std::string id = label;
        m_entries.push_back(MakeActionEntry(std::move(id), std::move(label), std::move(action), selected));
    }

    void Command(std::string label, const char* id, bool enabled = true)
    {
        m_entries.push_back(MakeCommandEntry(std::move(label), id, enabled));
    }

    void Separator()
    {
        m_entries.push_back(MakeSeparatorEntry("separator/" + std::to_string(m_entries.size())));
    }

    void Submenu(std::string id, std::string label, std::vector<MenuBar::Entry> children)
    {
        m_entries.push_back(MakeSubmenuEntry(std::move(id), std::move(label), std::move(children)));
    }

    void Push(MenuBar::Entry entry)
    {
        m_entries.push_back(std::move(entry));
    }

    [[nodiscard]] bool Empty() const { return m_entries.empty(); }

private:
    std::vector<MenuBar::Entry>& m_entries;
};

const std::array<std::pair<std::string_view, EditorTopBar::CategoryBuilder>, 7>& EditorTopBar::CategoryBuilders()
{
    static const std::array<std::pair<std::string_view, CategoryBuilder>, 7> builders{{
        {"File", &EditorTopBar::AppendFileEntries},
        {"Edit", &EditorTopBar::AppendEditEntries},
        {"Assets", &EditorTopBar::AppendAssetsEntries},
        {"GameObject", &EditorTopBar::AppendGameObjectEntries},
        {"Window", &EditorTopBar::AppendWindowEntries},
        {"Tools", &EditorTopBar::AppendToolsEntries},
        {"Help", &EditorTopBar::AppendHelpEntries},
    }};
    return builders;
}

EditorTopBar::EditorTopBar(PanelsManager& panels, IconPainter* icons, EditorWindowRoot* windowRoot)
    : UI::Panel({.name = "Editor Top Bar", .identity = "editor-top-bar", .dock = UI::EPanelDock::Top,
          .closable = false, .fixedHeight = GetEditorMetrics().menuHeight}),
      m_panels(panels), m_icons(icons), m_windowRoot(windowRoot),
      m_menu(static_cast<MenuBar&>(panels.AddPanel("Editor Menu", std::make_unique<MenuBar>(windowRoot))))
{
}

void EditorTopBar::PrepareContent()
{
    const auto* play = NLS::Core::ServiceLocator::Contains<EditorActions>() ? &EDITOR_EXEC(GetPlayModeController()) : nullptr;
    const auto& extensions = MainToolbarRegistry::Get().GetElements();
    if (play && std::any_of(extensions.begin(), extensions.end(), [](const auto& item)
                            { return item.visible && !item.overflow && item.build; }))
    {
        // Extension callbacks can depend on state that the host cannot observe.
        MarkContentDirty();
        return;
    }

    const auto& metrics = GetEditorMetrics();
    ObserveContent(m_menu.IsOpened() && !m_menu.IsContextMenu() ? m_menuName : std::string{},
                   metrics.menuHeight,
                   metrics.controlHeight,
                   metrics.toolbarGap);
    ObserveContent(play != nullptr);
    if (play)
        ObserveContent(play->GetState(), play->GetError());
    if (m_icons)
        ObserveContent(ComputeIconTargetPixels(16.0f, CurrentIconMetrics()), m_icons->GetService().GetRegistry().Generation(), m_icons->GetService().GetTextureRevision(), GetEditorIconThemeVariant());

    // The open menu owns the pointer through a native window's capture, so the bar never receives
    // the move events that would switch it. Poll the physical pointer instead and switch the open
    // menu when it travels onto another category, which is what a menu bar is expected to do.
    if (m_menu.IsOpened() && !m_menu.IsContextMenu() && NLS::Core::ServiceLocator::Contains<Context>())
    {
        const auto& context = NLS::Core::ServiceLocator::Get<Context>();
        if (context.inputManager != nullptr && context.window != nullptr)
        {
            const auto pointer = EditorUiScale::FromWindow(*context.window).ToPoints(
                context.inputManager->GetMousePosition());
            const auto& rect = GetRect();
            if (pointer.y >= rect.y && pointer.y < rect.y + rect.height)
            {
                const float localX = pointer.x - rect.x;
                for (const auto& band : BuildCategoryBands())
                {
                    if (localX < band.x || localX >= band.x + band.width)
                        continue;
                    HoverMenu(band.category, band.x);
                    break;
                }
            }
        }
    }
}

void EditorTopBar::RegisterWindowPanel(const std::string& name, UI::Panel& panel)
{
    m_windowPanels.insert_or_assign(name, panel.GetIdentity());
}

bool EditorTopBar::RegisterCommand(const std::string& path, std::function<void()> execute)
{
    const auto split = path.find_last_of('/');
    if (split == std::string::npos || !execute || split + 1 == path.size()) return false;
    const auto category = std::string_view(path).substr(0, split);
    if (category != "Window" && category != "Tools") return false;
    return m_commands.try_emplace(path, std::move(execute)).second;
}

void EditorTopBar::UnregisterCommand(const std::string& path)
{
    m_commands.erase(path);
}

bool EditorTopBar::HasOpenMenu() const { return m_menu.IsOpened(); }
void EditorTopBar::DrainMenuActions() { m_menu.DrainActions(); }

void EditorTopBar::OpenPanel(const std::string& label)
{
    if (auto* panel = m_panels.TryGetPanelAs<UI::Panel>(label))
    {
        panel->Open();
        panel->Focus();
    }
}

void EditorTopBar::ShowMenu(std::string_view category, float position)
{
    if (m_menu.IsOpened() && !m_menu.IsContextMenu() && m_menuName == category)
    {
        m_menu.SetOpened(false);
        return;
    }
    m_menuName = category;
    const auto rect = GetRect();
    m_menu.Show(EntriesFor(category), {rect.x + position, rect.y + rect.height}, m_panels.GetSurfaceSize());
}

void EditorTopBar::HoverMenu(std::string_view category, float position)
{
    // Only while one of this bar's own menus is open: hovering the bar with no menu open must not
    // pop a menu out, which is what a click is for.
    if (!m_menu.IsOpened() || m_menu.IsContextMenu() || m_menuName == category)
        return;
    m_menuName = category;
    const auto rect = GetRect();
    m_menu.Show(EntriesFor(category), {rect.x + position, rect.y + rect.height}, m_panels.GetSurfaceSize());
}

std::vector<MenuBar::Entry> EditorTopBar::EntriesFor(std::string_view category)
{
    std::vector<MenuBar::Entry> entries;
    EntryList menu(entries);
    AppendCategoryEntries(category, menu);
    AppendRegisteredCommands(category, menu);
    AppendCategoryTailEntries(category, menu);
    return entries;
}

void EditorTopBar::AppendCategoryTailEntries(std::string_view category, EntryList& menu)
{
    // Rows that must stay last: registered panel, plugin and script commands are appended before
    // this, so the layout switcher never ends up in the middle of the Window menu.
    if (category != "Window")
        return;
    if (!menu.Empty())
        menu.Separator();
    menu.Submenu("window/layout", "Layout", BuildLayoutEntries());
}

void EditorTopBar::AppendCategoryEntries(std::string_view category, EntryList& menu)
{
    for (const auto& [name, build] : CategoryBuilders())
    {
        if (name != category)
            continue;
        (this->*build)(menu);
        return;
    }
}

void EditorTopBar::AppendRegisteredCommands(std::string_view category, EntryList& menu)
{
    const auto inCategory = [category](const std::string& path)
    {
        return std::string_view(path).substr(0, path.find_last_of('/')) == category;
    };
    if (std::none_of(m_commands.begin(), m_commands.end(),
            [&inCategory](const auto& item) { return inCategory(item.first); }))
        return;
    if (!menu.Empty())
        menu.Separator();
    for (const auto& [path, callback] : m_commands)
    {
        if (!inCategory(path))
            continue;
        const auto split = path.find_last_of('/');
        menu.Push({path, path.substr(split + 1), [this, path] {
            const auto found = m_commands.find(path);
            if (found != m_commands.end())
            {
                auto callback = found->second;
                callback();
            }
        }});
    }
}

std::vector<MenuBar::Entry> EditorTopBar::BuildBuildEntries()
{
    std::vector<MenuBar::Entry> build;
    EntryList menu(build);
    menu.Add("Build game", [] { EDITOR_EXEC(Build(false, false)); });
    menu.Add("Build game and run", [] { EDITOR_EXEC(Build(true, false)); });
    menu.Add("Temporary build", [] { EDITOR_EXEC(Build(true, true)); });
    menu.Separator();
    menu.Add("Build Profiles...", [this] { OpenPanel("Build Profiles"); });
    return build;
}

std::vector<MenuBar::Entry> EditorTopBar::BuildLayoutEntries()
{
    std::vector<MenuBar::Entry> layout;
    EntryList menu(layout);
    menu.Add("Default", [] { EDITOR_EXEC(ResetLayout()); });
    menu.Add("Tall", [] { EDITOR_EXEC(ApplyLayoutPreset("tall")); });
    menu.Add("Wide", [] { EDITOR_EXEC(ApplyLayoutPreset("wide")); });
    menu.Add("2 by 3", [] { EDITOR_EXEC(ApplyLayoutPreset("2_by_3")); });
    menu.Add("4 Split", [] { EDITOR_EXEC(ApplyLayoutPreset("4_split")); });
    menu.Separator();
    menu.Add("Save Custom Layout", [] { EDITOR_EXEC(SaveCustomLayout()); });
    const auto customLayouts = m_panels.ListCustomLayouts();
    if (!customLayouts.empty())
    {
        std::vector<MenuBar::Entry> custom;
        for (const auto& name : customLayouts)
        {
            custom.push_back(MakeActionEntry("layout/load/" + name, "Load " + name,
                [name] { EDITOR_EXEC(LoadCustomLayout(name)); }));
            custom.push_back(MakeActionEntry("layout/delete/" + name, "Delete " + name,
                [name] { EDITOR_EXEC(DeleteCustomLayout(name)); }));
        }
        menu.Submenu("layout/custom", "Custom Layouts", std::move(custom));
    }
    return layout;
}

void EditorTopBar::AppendFileEntries(EntryList& menu)
{
    menu.Command("New Scene", "file.new-scene");
    menu.Command("Save Scene", "file.save-scene");
    menu.Command("Save Scene As...", "file.save-scene-as");
    menu.Separator();
    menu.Submenu("file/build", "Build", BuildBuildEntries());
    menu.Separator();
    menu.Add("Exit", [] { EDITOR_CONTEXT(window)->SetShouldClose(true); });
}

void EditorTopBar::AppendEditEntries(EntryList& menu)
{
    const auto history = NLS_SERVICE(EditorUndoService).GetHistoryState();
    menu.Command(history.undoLabel.empty() ? "Undo" : "Undo " + history.undoLabel, "edit.undo", history.canUndo);
    menu.Command(history.redoLabel.empty() ? "Redo" : "Redo " + history.redoLabel, "edit.redo", history.canRedo);
    menu.Separator();
    menu.Command("Duplicate", "edit.duplicate-selection-scene");
    menu.Command("Delete", "edit.delete-selected-gameobject");
    menu.Separator();
    menu.Command("Select All", "edit.select-all-scene");
    menu.Command("Frame Selected", "edit.frame-selection-scene");
    menu.Separator();
    menu.Add("Preferences...", [this] { OpenPanel("Preferences"); });
    menu.Add("Project Settings...", [this] { OpenPanel("Project Settings"); });
    if (m_panels.HasPanel("Shortcuts")) menu.Add("Shortcuts...", [this] { OpenPanel("Shortcuts"); });
}

void EditorTopBar::AppendAssetsEntries(EntryList& menu)
{
    menu.Add("Import New Asset...", [] { (void)EDITOR_EXEC(ImportAsset("")); });
    menu.Separator();
    menu.Add("Compile shaders", [] { EDITOR_EXEC(CompileShaders()); });
    menu.Add("Save materials", [] { EDITOR_EXEC(SaveMaterials()); });
}

void EditorTopBar::AppendGameObjectEntries(EntryList& menu)
{
    // Primitives are grouped under 3D Object / 2D Object instead of a flat list.
    MenuBar::Entry createEmpty;
    MenuBar::Entry createEmptyChild;
    if (NLS::Core::ServiceLocator::Contains<EditorActions>())
    {
        for (auto& item : GameObjectCreationMenu::Build(EDITOR_EXEC(GetActiveGameObject())))
        {
            if (item.label != "Create Empty")
                continue;
            createEmptyChild.id = "gameobject/create-empty-child";
            createEmptyChild.label = "Create Empty Child";
            createEmptyChild.execute = std::move(item.execute);
            createEmptyChild.enabled = static_cast<bool>(createEmptyChild.execute);
            break;
        }
    }
    MenuBar::Entry threeD;
    threeD.id = "gameobject/3d-object";
    threeD.label = "3D Object";
    MenuBar::Entry twoD;
    twoD.id = "gameobject/2d-object";
    twoD.label = "2D Object";
    std::vector<MenuBar::Entry> leaves;
    const auto isPrimitive = [](const std::string& label)
    {
        static const std::array<const char*, 10> primitives{
            "Cube", "Sphere", "Cone", "Cylinder", "Plane",
            "Gear", "Helix", "Pipe", "Pyramid", "Torus" };
        return std::any_of(primitives.begin(), primitives.end(),
            [&label](const char* name) { return label == name; });
    };
    for (auto& item : GameObjectCreationMenu::Build())
    {
        MenuBar::Entry child;
        child.id = "gameobject/" + item.label;
        child.label = item.label;
        child.execute = std::move(item.execute);
        child.enabled = static_cast<bool>(child.execute);
        if (item.label == "Create Empty")
            createEmpty = std::move(child);
        else if (item.label == "Sprite")
            twoD.submenu.push_back(std::move(child));
        else if (isPrimitive(item.label))
            threeD.submenu.push_back(std::move(child));
        else
            leaves.push_back(std::move(child));
    }
    std::vector<MenuBar::Entry> entries;
    if (!createEmpty.label.empty())
        entries.push_back(std::move(createEmpty));
    if (!createEmptyChild.label.empty())
        entries.push_back(std::move(createEmptyChild));
    if (!threeD.submenu.empty())
    {
        threeD.enabled = true;
        entries.push_back(std::move(threeD));
    }
    if (!twoD.submenu.empty())
    {
        twoD.enabled = true;
        entries.push_back(std::move(twoD));
    }
    for (auto& leaf : leaves)
        entries.push_back(std::move(leaf));
    for (auto& entry : entries)
        menu.Push(std::move(entry));
}

void EditorTopBar::AppendWindowEntries(EntryList& menu)
{
    MenuBar::Entry analysis;
    analysis.id = "window/analysis";
    analysis.label = "Analysis";
    for (const auto& candidate : m_panels.GetRegistry().GetPanels())
    {
        if (const auto* panel = dynamic_cast<const AnalysisPanel*>(candidate.get()))
        {
            const auto& name = panel->GetName();
            analysis.submenu.push_back({"window/analysis/" + panel->GetIdentity(), name, [this, name]
                                        { OpenPanel(name); },
                                        panel->IsOpened()});
        }
    }
    if (!analysis.submenu.empty())
        menu.Submenu(analysis.id, analysis.label, std::move(analysis.submenu));

    for (const auto& [label, identity] : m_windowPanels)
        if (const auto* panel = m_panels.GetRegistry().Find(identity))
            menu.Add(label, [this, identity] {
                if (auto* panel = m_panels.GetRegistry().Find(identity))
                {
                    panel->SetOpened(!panel->IsOpened());
                    if (panel->IsOpened()) panel->Focus();
                }
            }, panel->IsOpened());
}

void EditorTopBar::AppendToolsEntries(EntryList& menu)
{
    auto* driver = NLS::Core::ServiceLocator::Contains<EditorActions>() ? EDITOR_CONTEXT(driver).get() : nullptr;
    if (driver != nullptr && Render::DriverUIAccess::IsRenderDocAvailable(*driver))
    {
        std::vector<MenuBar::Entry> renderDoc;
        {
            EntryList submenu(renderDoc);
            const bool enabled = Render::DriverUIAccess::IsRenderDocEnabled(*driver);
            const bool autoOpen = Render::DriverUIAccess::GetRenderDocAutoOpenEnabled(*driver);
            submenu.Add("Enabled", [driver, enabled] { Render::DriverUIAccess::SetRenderDocEnabled(*driver, !enabled); }, enabled);
            submenu.Add("Auto Open Replay UI", [driver, autoOpen] { Render::DriverUIAccess::SetRenderDocAutoOpenEnabled(*driver, !autoOpen); }, autoOpen);
            submenu.Add("Open Capture Folder", [driver]
            {
                const auto directory = Render::DriverUIAccess::GetRenderDocCaptureDirectory(*driver);
                if (!directory.empty()) Platform::SystemCalls::ShowInExplorer(directory);
            });
            submenu.Separator();
            submenu.Command("Capture Next Frame", "debug.renderdoc.capture-next-frame");
            submenu.Command("Open Latest Capture", "debug.renderdoc.open-latest-capture");
        }
        menu.Submenu("tools/renderdoc", "RenderDoc", std::move(renderDoc));
    }
    else
    {
        menu.Add("RenderDoc is unavailable");
    }

    const auto tracy = ResolveTracyProfilerFromEditorProcess();
    if (tracy.IsValid())
    {
        std::vector<MenuBar::Entry> profiler;
        {
            EntryList submenu(profiler);
            submenu.Add("Open Tracy Profiler", [tracy]
            {
                std::string error;
                if (!LaunchTracyProfiler(tracy.executablePath, error)) NLS_LOG_WARNING(error);
            });
            const auto directory = ResolveTracyCaptureDirectory(tracy);
            if (!directory.empty())
            {
                submenu.Add("Open Capture Folder", [directory]
                {
                    if (NLS::Core::GetFileSystem().CreatePath(directory.string(), nullptr))
                        Platform::SystemCalls::ShowInExplorer(directory.string());
                });
            }
        }
        menu.Submenu("tools/tracy", "Tracy Profiler", std::move(profiler));
    }
    else
    {
        menu.Add("Tracy Profiler is unavailable");
    }
}

void EditorTopBar::AppendHelpEntries(EntryList& menu)
{
    menu.Add("GitHub", [] { Platform::SystemCalls::OpenURL("https://github.com/NullusEngine/Nullus"); });
    menu.Add("Bug Report", [] { Platform::SystemCalls::OpenURL("https://github.com/NullusEngine/Nullus/issues/new?labels=Bug&template=bug_report.md"); });
    menu.Add("Feature Request", [] { Platform::SystemCalls::OpenURL("https://github.com/NullusEngine/Nullus/issues/new?labels=Feature&template=feature_request.md"); });
    menu.Separator();
    menu.Add("Version: 1.0.0");
}

std::vector<EditorTopBar::CategoryBand> EditorTopBar::BuildCategoryBands()
{
    std::vector<CategoryBand> bands;
    float x = 4.0f;
    for (const auto& [category, build] : CategoryBuilders())
    {
        (void)build;
        const float width = static_cast<float>(category.size()) * 8.0f + 16.0f;
        bands.push_back({category, x, width});
        x += width + 2.0f;
    }
    return bands;
}

std::unique_ptr<UI::UIElement> EditorTopBar::BuildContent(float width, float height)
{
    UI::IdentityScopeGuard identity(GetContentIdentity());
    const auto& metrics = GetEditorMetrics();
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "editor-top-bar");
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = {width, height};
    layout.clipChildren = true;
    root->SetLayout(layout);
    root->AddClass("editor-surface");
    root->AddClass("editor-topbar");

    const auto& bands = BuildCategoryBands();
    for (const auto& band : bands)
    {
        auto button = std::make_unique<UI::Button>(std::string(band.category));
        button->SetText(std::string(band.category));
        button->AddClass("editor-control");
        button->AddClass("editor-menu-item");
        button->SetSelected(m_menu.IsOpened() && !m_menu.IsContextMenu() && m_menuName == band.category);
        layout.offsetMin = {band.x, (metrics.menuHeight - 24.0f) * 0.5f};
        layout.size = {band.width, metrics.controlHeight};
        button->SetLayout(layout);
        button->AddEventListener(UI::UIEventType::Click,
            [this, category = band.category, x = band.x](UI::UIEvent&) { ShowMenu(category, x); });
        root->AddChild(std::move(button));
    }
    if (NLS::Core::ServiceLocator::Contains<EditorActions>())
        AppendPlayToolbar(*root, EDITOR_EXEC(GetPlayModeController()), width, 3.0f, m_icons);
    return root;
}
}
