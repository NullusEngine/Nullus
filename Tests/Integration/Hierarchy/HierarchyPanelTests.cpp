#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <string_view>
#include <thread>

#include "GameObject.h"
#include "Guid.h"
#include <Input/InputSystem.h>
#include "Components/CameraComponent.h"
#include "Inspector/EditorSelectionService.h"
#include "Core/EditorStyle.h"
#include "Core/SceneVisibilityState.h"
#include "Panels/Hierarchy.h"
#include "Settings/EditorPrefs.h"
#include "Panels/MenuBar.h"
#include "Assets/EditorAssetDragPayload.h"
#include "SceneSystem/Scene.h"
#include "Undo/EditorUndoService.h"
#include "Undo/SceneUndoScopeResolver.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <Windowing/Context/Device.h>
#include <Windowing/Inputs/InputManager.h>
#include <Windowing/Settings/WindowSettings.h>
#include <Windowing/Window.h>
#endif

#include <Core/ServiceLocator.h>
#include <UI/Controls/DisclosureArrow.h>
#include <UI/Controls/PanelTreeBuilders.h>
#include <UI/Controls/Label.h>
#include <UI/Panels/DockArea.h>
#include <UI/Panels/GUIView.h>
#include <UI/Panels/PanelView.h>
#include <UI/Rendering/UIRenderTreeManager.h>

namespace NLS::Tests
{
namespace
{
uint64_t Identity(const Object& object)
{
    const auto handle = object.GetHandle();
    return (static_cast<uint64_t>(handle.generation) << 32u) | static_cast<uint32_t>(handle.instanceID);
}

// Hierarchy restores preferences in its constructor and saves them in its destructor.
class ScopedHierarchyPreferences
{
public:
    ScopedHierarchyPreferences()
    {
        Editor::EditorPrefs::Instance().SetPath(path);
    }

    ~ScopedHierarchyPreferences()
    {
        Editor::EditorPrefs::Instance().SetPath(previous);
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }

private:
    std::filesystem::path previous = Editor::EditorPrefs::Instance().GetPath();
    std::filesystem::path path = std::filesystem::temp_directory_path() / ("hierarchy-" + Guid::New().ToString() + ".json");
};

class HierarchyPanelTests : public testing::Test
{
protected:
    void SetUp() override
    {
        Editor::EditorSelectionService::Get().Clear();
        Core::ServiceLocator::Provide(undo);
        Editor::SetSceneUndoScopeResolver(this, [](const Engine::Scene&) {
            return Editor::UndoScopeId{Editor::UndoScopeKind::Scene, "hierarchy-panel-test", 1u};
        });
        hierarchy.Focus();
        view.SetRect({0.0f, 0.0f, 400.0f, 260.0f});
    }

    void TearDown() override
    {
        view.CancelInput();
        Editor::EditorSelectionService::Get().Clear();
        Editor::ClearSceneUndoScopeResolver(this);
        Core::ServiceLocator::Remove<Editor::EditorUndoService>();
    }

    void Repaint()
    {
        UI::UIDrawSnapshot snapshot;
        ASSERT_TRUE(view.BuildFrame(snapshot, ++frame));
    }

    Maths::Vector2 Centre(UI::UIElement& element)
    {
        const auto& rect = element.GetLayoutRect();
        Maths::Vector2 centre{rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f};
        for (auto* parent = element.GetParent(); parent != nullptr; parent = parent->GetParent())
        {
            const auto& bounds = parent->GetLayoutRect();
            centre += Maths::Vector2{bounds.x, bounds.y};
        }
        return centre;
    }

    Maths::Vector2 Centre(uint64_t identity)
    {
        auto* panel = hierarchy.GetVisualPanel();
        EXPECT_NE(panel, nullptr);
        auto* element = panel ? panel->GetTree().FindByIdentity(identity) : nullptr;
        EXPECT_NE(element, nullptr);
        if (!element)
            return {};
        return Centre(*element);
    }

    bool Pointer(UI::UIEventType type, Maths::Vector2 position, uint32_t modifiers = 0u)
    {
        UI::UIInputEvent input;
        input.type = type;
        input.position = position;
        input.device = UI::UIInputDevice::Mouse;
        input.modifiers = modifiers;
        return view.Dispatch(input);
    }

    void Click(Maths::Vector2 position, uint32_t modifiers = 0u)
    {
        EXPECT_TRUE(Pointer(UI::UIEventType::PointerDown, position, modifiers));
        EXPECT_TRUE(Pointer(UI::UIEventType::PointerUp, position, modifiers));
    }

    bool Key(uint32_t keyCode)
    {
        UI::UIInputEvent input;
        input.type = UI::UIEventType::KeyDown;
        input.device = UI::UIInputDevice::Keyboard;
        input.keyCode = keyCode;
        return view.Dispatch(input);
    }

    bool Text(std::string text)
    {
        UI::UIInputEvent input;
        input.type = UI::UIEventType::TextInput;
        input.device = UI::UIInputDevice::Text;
        input.text = std::move(text);
        return view.Dispatch(input);
    }

    Engine::Scene scene;
    Editor::EditorUndoService undo;
    ScopedHierarchyPreferences preferences;
    Editor::Hierarchy hierarchy{"Hierarchy", true, [this] { return &scene; }};
    UI::PanelView view{hierarchy};
    uint64_t frame = 0u;
};
}

TEST(DockTextBatchAnchorTests, SelectedPaneTextIncludesTabStripBatchOffset)
{
    UI::DockArea dock("text-dock");
    dock.SetRect({0.0f, 0.0f, 320.0f, 200.0f});
    auto makeView = [](const std::string& identity, const std::string& title, const std::string& text)
    {
        auto view = std::make_unique<UI::GUIView>(identity, title);
        auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, identity + "/root");
        UI::UILayoutParams rootLayout;
        rootLayout.mode = UI::UILayoutMode::Absolute;
        rootLayout.size = {320.0f, 200.0f};
        root->SetLayout(rootLayout);
        auto label = std::make_unique<UI::Label>(identity + "/label");
        label->SetText(text);
        UI::UILayoutParams labelLayout;
        labelLayout.mode = UI::UILayoutMode::Absolute;
        labelLayout.offsetMin = {8.0f, 4.0f};
        labelLayout.size = {120.0f, 20.0f};
        label->SetLayout(labelLayout);
        root->AddChild(std::move(label));
        view->SetRoot(std::move(root));
        return view;
    };
    dock.AddPane(makeView("first", "First", "Panel text"));
    dock.AddPane(makeView("second", "Second", "Other text"));
    dock.SetTabStripVisible(true);
    dock.SetTabHeight(24.0f);

    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(dock.BuildComposite(snapshot, 1u));
    ASSERT_EQ(snapshot.textRuns.size(), 3u);
    // Tab labels are appended after the pane's text so their glyph batches are anchored above
    // the pane fills; the pane run is still the one with the content offset.
    const auto paneRun = std::find_if(snapshot.textRuns.begin(), snapshot.textRuns.end(),
        [](const UI::UIDrawTextRun& run) { return run.text == "Other text"; });
    ASSERT_NE(paneRun, snapshot.textRuns.end());
    EXPECT_GE(paneRun->batchAnchor, 4u);
    EXPECT_GE(paneRun->y, 28.0f);
}

TEST(DisclosureArrowSnapshotTests, TriangleBatchBuildsAValidRenderCommand)
{
    UI::UIDrawSnapshot snapshot;
    constexpr std::array<float, 4> color{0.78f, 0.80f, 0.83f, 1.0f};
    const auto clipIndex = snapshot.AddClip({0.0f, 0.0f, 64.0f, 64.0f});
    snapshot.AddQuad(0.0f, 0.0f, 8.0f, 8.0f, color, clipIndex);
    snapshot.AddQuad(8.0f, 0.0f, 16.0f, 8.0f, color, clipIndex);
    snapshot.AddQuad(16.0f, 0.0f, 24.0f, 8.0f, color, clipIndex);
    snapshot.AddTriangle({24.0f, 0.0f}, {24.0f, 8.0f}, {32.0f, 4.0f}, color, clipIndex);

    UI::UIRenderTreeManager renderTree;
    ASSERT_TRUE(renderTree.SetSnapshot(snapshot));
    ASSERT_TRUE(renderTree.ProcessChanges());
    EXPECT_EQ(renderTree.GetCommandCount(), 4u);
}

TEST(EditorWindowFocusSyncTests, SynchronizationRestoresInputAfterTheInitialFocusEventWasMissed)
{
    NLS::Input::InputSystem input;
    const auto window = input.RegisterWindow(0x7789u, NLS::Input::IngressKind::Win32, false);
    ASSERT_TRUE(window);
    ASSERT_FALSE(input.GetWindowState(window)->focused);

    ASSERT_TRUE(input.SynchronizeWindowFocus(window, true, NLS::Input::InputEventSource::Win32));
    ASSERT_TRUE(input.GetWindowState(window)->focused);
    const auto focusSequence = input.GetLastSequence();
    EXPECT_TRUE(input.SynchronizeWindowFocus(window, true, NLS::Input::InputEventSource::Win32));
    EXPECT_EQ(input.GetLastSequence(), focusSequence);

    EXPECT_TRUE(input.SynchronizeWindowFocus(window, false, NLS::Input::InputEventSource::Win32));
    EXPECT_FALSE(input.GetWindowState(window)->focused);
}

TEST(EditorMainWindowInputTests, MainHwndMouseMessagesReachInputSystem)
{
#ifdef _WIN32
    Windowing::DeviceSettings deviceSettings;
    Context::Device device(deviceSettings);

    Windowing::WindowSettings windowSettings;
    windowSettings.title = "EditorMainWindowInputTests";
    windowSettings.width = 64;
    windowSettings.height = 64;
    windowSettings.visible = false;
    windowSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;

    Windowing::Window window(device, windowSettings);
    Windowing::InputManager inputManager(window);
    const auto hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(hwnd, nullptr);

    SendMessageW(hwnd, WM_MOUSEMOVE, 0u, MAKELPARAM(12, 14));
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(12, 14));
    EXPECT_EQ(inputManager.GetMouseButtonState(Windowing::EMouseButton::MOUSE_BUTTON_LEFT),
        Windowing::EMouseButtonState::MOUSE_DOWN);
    EXPECT_TRUE(inputManager.IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT));

    SendMessageW(hwnd, WM_LBUTTONUP, 0u, MAKELPARAM(12, 14));
    EXPECT_EQ(inputManager.GetMouseButtonState(Windowing::EMouseButton::MOUSE_BUTTON_LEFT),
        Windowing::EMouseButtonState::MOUSE_UP);
    EXPECT_TRUE(inputManager.IsMouseButtonReleased(Windowing::EMouseButton::MOUSE_BUTTON_LEFT));
#else
    GTEST_SKIP() << "the native main-window mouse regression is Win32-only.";
#endif
}

TEST(EditorMainWindowInputTests, WheelSentToTheFocusWindowReachesTheHoveredChildWindow)
{
#ifdef _WIN32
    Windowing::DeviceSettings deviceSettings;
    Context::Device device(deviceSettings);

    Windowing::WindowSettings mainSettings;
    mainSettings.title = "EditorWheelRetargetMain";
    mainSettings.width = 64;
    mainSettings.height = 64;
    mainSettings.visible = false;
    mainSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;

    Windowing::Window window(device, mainSettings);
    Windowing::InputManager inputManager(window);
    auto& backend = inputManager.GetPlatformBackend();
    const auto mainHwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    ASSERT_NE(mainHwnd, nullptr);
    ASSERT_TRUE(backend.GetMainWindowId());

    Windowing::WindowSettings childSettings;
    childSettings.title = "EditorWheelRetargetChild";
    childSettings.width = 32;
    childSettings.height = 32;
    childSettings.visible = false;
    childSettings.focused = false;
    childSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;
    childSettings.child = true;
    childSettings.parentNativeHandle = window.GetNativeWindowHandle();
    Windowing::Window child(device, childSettings);
    const auto childHwnd = static_cast<HWND>(child.GetNativeWindowHandle());
    ASSERT_NE(childHwnd, nullptr);
    child.SetPosition(0, 0);
    ASSERT_TRUE(backend.RegisterWin32Window(child.GetNativeWindowHandle()));

    ShowWindow(mainHwnd, SW_SHOWNOACTIVATE);
    ShowWindow(childHwnd, SW_SHOWNOACTIVATE);
    RECT childRect{};
    ASSERT_TRUE(GetWindowRect(childHwnd, &childRect));

    const auto screen = MAKELPARAM((childRect.left + childRect.right) / 2, (childRect.top + childRect.bottom) / 2);
    const auto childId = backend.FindWindowId(reinterpret_cast<uintptr_t>(childHwnd));
    ASSERT_TRUE(childId);
    auto expectWheel = [&](UINT message, NLS::Input::WindowId expected)
    {
        const auto previous = inputManager.GetInputSystem().GetEvents().size();
        SendMessageW(mainHwnd, message, MAKELPARAM(0, WHEEL_DELTA), screen);
        const auto& events = inputManager.GetInputSystem().GetEvents();
        ASSERT_GT(events.size(), previous);
        const auto& wheel = events.back();
        ASSERT_EQ(wheel.type, NLS::Input::InputEventType::Wheel);
        EXPECT_EQ(wheel.window, expected);
        EXPECT_EQ(wheel.x, message == WM_MOUSEHWHEEL ? -1 : 0);
        EXPECT_EQ(wheel.y, message == WM_MOUSEWHEEL ? 1 : 0);
    };
    expectWheel(WM_MOUSEWHEEL, childId);
    expectWheel(WM_MOUSEHWHEEL, childId);
    ShowWindow(childHwnd, SW_HIDE);
    expectWheel(WM_MOUSEWHEEL, backend.GetMainWindowId());
#else
    GTEST_SKIP() << "the wheel retarget regression is Win32-only.";
#endif
}

TEST_F(HierarchyPanelTests, TypingSearchRevealsACollapsedMatchExactlyOnce)
{
    auto& parent = scene.CreateGameObject("Root");
    auto& child = scene.CreateGameObject("Hidden camera");
    child.SetParent(parent);
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(), (std::vector<uint64_t>{Identity(parent)}));
    Click(Centre(UI::kTreeSearchFieldIdentity));
    EXPECT_TRUE(hierarchy.WantsTextInput());
    EXPECT_TRUE(Text("CAMERA"));
    EXPECT_EQ(hierarchy.GetTreeState().searchString, "CAMERA");
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(), (std::vector<uint64_t>{Identity(child)}));
    EXPECT_FALSE(hierarchy.IsExpanded(Identity(parent)));
}

TEST_F(HierarchyPanelTests, VisibleRowsHaveDistinctVerticalLayoutRects)
{
    auto& first = scene.CreateGameObject("Alpha");
    auto& second = scene.CreateGameObject("Beta");
    Repaint();

    auto* panel = hierarchy.GetVisualPanel();
    ASSERT_NE(panel, nullptr);
    const auto* firstRow = panel->GetTree().FindByIdentity(Identity(first));
    const auto* secondRow = panel->GetTree().FindByIdentity(Identity(second));
    ASSERT_NE(firstRow, nullptr);
    ASSERT_NE(secondRow, nullptr);
    EXPECT_GT(firstRow->GetLayoutRect().height, 0.0f);
    EXPECT_GT(secondRow->GetLayoutRect().height, 0.0f);
    EXPECT_NE(firstRow->GetLayoutRect().y, secondRow->GetLayoutRect().y);
}

TEST_F(HierarchyPanelTests, RowTextRunsUseDistinctVerticalBaselines)
{
    scene.CreateGameObject("Alpha");
    scene.CreateGameObject("Beta");
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(view.BuildFrame(snapshot, ++frame));

    const auto findText = [&snapshot](const std::string_view text) -> const UI::UIDrawTextRun*
    {
        const auto found = std::find_if(snapshot.textRuns.begin(), snapshot.textRuns.end(),
            [text](const UI::UIDrawTextRun& run) { return run.text == text; });
        return found != snapshot.textRuns.end() ? &*found : nullptr;
    };
    const auto* alpha = findText("Alpha");
    const auto* beta = findText("Beta");
    ASSERT_NE(alpha, nullptr);
    ASSERT_NE(beta, nullptr);
    EXPECT_NE(alpha->y, beta->y);
}

TEST_F(HierarchyPanelTests, TypeSearchFiltersByAttachedComponent)
{
    auto& rig = scene.CreateGameObject("Cinematic Rig");
    ASSERT_NE(rig.AddComponent<Engine::CameraComponent>(), nullptr);
    auto& cameraNamedProp = scene.CreateGameObject("Camera Prop");
    Repaint();

    Click(Centre(UI::kTreeSearchFieldIdentity));
    ASSERT_TRUE(Text("t:Camera"));
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(), (std::vector<uint64_t>{Identity(rig)}));
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities().front(), Identity(rig));
    EXPECT_NE(hierarchy.GetVisibleRowIdentities().front(), Identity(cameraNamedProp));

    hierarchy.SetSearchMode(Editor::HierarchySearchMode::Type);
    hierarchy.SetSearchText("Camera");
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(), (std::vector<uint64_t>{Identity(rig)}));
}

TEST(HierarchyMultiScenePanelTests, LoadedScenesRenderAsIndependentFoldableGroups)
{
    Engine::Scene firstScene;
    Engine::Scene secondScene;
    auto& firstObject = firstScene.CreateGameObject("Camera 10");
    auto& secondObject = firstScene.CreateGameObject("Camera 2");
    auto& thirdObject = secondScene.CreateGameObject("Camera 1");
    ScopedHierarchyPreferences preferences;
    Editor::Hierarchy hierarchy{"Hierarchy", true, {}, nullptr, [&] {
        return std::vector<Engine::Scene*>{&firstScene, &secondScene};
    }};
    UI::PanelView view(hierarchy);
    view.SetRect({0.0f, 0.0f, 400.0f, 260.0f});
    hierarchy.Focus();
    uint64_t frame = 0u;
    const auto repaint = [&] {
        UI::UIDrawSnapshot snapshot;
        EXPECT_TRUE(view.BuildFrame(snapshot, ++frame));
    };
    const auto centre = [&](const uint64_t identity) {
        const auto* element = hierarchy.GetVisualPanel()->GetTree().FindByIdentity(identity);
        EXPECT_NE(element, nullptr);
        if (!element)
            return Maths::Vector2{};
        const auto& rect = element->GetLayoutRect();
        Maths::Vector2 result{rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f};
        for (auto* parent = element->GetParent(); parent; parent = parent->GetParent())
        {
            const auto& parentRect = parent->GetLayoutRect();
            result += Maths::Vector2{parentRect.x, parentRect.y};
        }
        return result;
    };
    const auto click = [&](const Maths::Vector2 position) {
        UI::UIInputEvent event;
        event.type = UI::UIEventType::PointerDown;
        event.position = position;
        event.device = UI::UIInputDevice::Mouse;
        EXPECT_TRUE(view.Dispatch(event));
        event.type = UI::UIEventType::PointerUp;
        EXPECT_TRUE(view.Dispatch(event));
    };
    repaint();

    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(),
        (std::vector<uint64_t>{Identity(firstObject), Identity(secondObject), Identity(thirdObject)}));
    const auto firstSceneHeader = Identity(firstScene);
    const auto secondSceneHeader = Identity(secondScene);
    ASSERT_NE(hierarchy.GetVisualPanel()->GetTree().FindByIdentity(firstSceneHeader), nullptr);
    ASSERT_NE(hierarchy.GetVisualPanel()->GetTree().FindByIdentity(secondSceneHeader), nullptr);
    click(centre(firstSceneHeader));
    repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(), (std::vector<uint64_t>{Identity(thirdObject)}));

    hierarchy.SetSearchText("camera");
    repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(),
        (std::vector<uint64_t>{Identity(secondObject), Identity(firstObject), Identity(thirdObject)}));
    const auto headerCentre = centre(firstSceneHeader);
    EXPECT_TRUE(hierarchy.OpenContextMenuAt(headerCentre.x, headerCentre.y));
    repaint();
    EXPECT_TRUE(hierarchy.IsContextMenuOpen());
    EXPECT_GT(hierarchy.GetContextMenuRowCount(), 0u);
}

TEST_F(HierarchyPanelTests, ShiftSelectionSkipsCollapsedChildren)
{
    auto& a = scene.CreateGameObject("A");
    auto& child = scene.CreateGameObject("Child");
    child.SetParent(a);
    auto& b = scene.CreateGameObject("B");
    auto& c = scene.CreateGameObject("C");
    Repaint();
    EXPECT_NE(hierarchy.GetVisualPanel()->GetRoot()->FindByName("hierarchy-foldout-arrow"), nullptr);
    Click(Centre(Identity(a)));
    Click(Centre(Identity(c)), UI::UIInputModifierShift);
    EXPECT_EQ(hierarchy.GetTreeState().selectedIds, (std::vector<uint64_t>{Identity(a), Identity(b), Identity(c)}));
    EXPECT_EQ(hierarchy.GetTreeState().lastClickedId, Identity(c));
}

TEST_F(HierarchyPanelTests, RenameRoutesThroughTheInlineFieldAndUndo)
{
    auto& object = scene.CreateGameObject("Original");
    Repaint();
    Click(Centre(Identity(object)));
    EXPECT_TRUE(Key(113u)); // F2
    Repaint();
    ASSERT_TRUE(hierarchy.WantsTextInput());
    EXPECT_TRUE(Text("Renamed"));
    EXPECT_TRUE(Key(27u)); // Escape
    EXPECT_EQ(object.GetName(), "Original");
    EXPECT_EQ(undo.GetTransactionCount(), 0u);

    Repaint();
    EXPECT_TRUE(Key(113u));
    Repaint();
    EXPECT_TRUE(Text("Renamed"));
    EXPECT_TRUE(Key(13u)); // Enter
    EXPECT_EQ(object.GetName(), "Renamed");
    ASSERT_EQ(undo.RequestUndo().state, Editor::UndoRequestState::Completed);
    EXPECT_EQ(object.GetName(), "Original");
}

TEST_F(HierarchyPanelTests, SceneHeaderCollapsesAndRestoresTheCurrentScene)
{
    auto& item = scene.CreateGameObject("Object");
    Repaint();
    EXPECT_NE(hierarchy.GetVisualPanel()->GetRoot()->FindByName("hierarchy-scene-foldout-arrow"), nullptr);
    const auto header = Centre(Identity(scene));
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(), (std::vector<uint64_t>{Identity(item)}));
    Click(header);
    Repaint();
    EXPECT_TRUE(hierarchy.GetVisibleRowIdentities().empty());
    EXPECT_TRUE(Editor::EditorSelectionService::Get().GetSelection().Empty());
    Click(header);
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(), (std::vector<uint64_t>{Identity(item)}));
}

TEST_F(HierarchyPanelTests, PinnedSceneHeaderFoldoutStillCollapsesTheScene)
{
    for (int i = 0; i < 40; ++i)
        scene.CreateGameObject("Overflow " + std::to_string(i));
    Repaint();
    // Scroll past the scene header so the panel pins it to the top of the viewport.
    hierarchy.SetScrollOffset(10.0f * 18.0f);
    Repaint();
    auto* header = hierarchy.GetVisualPanel()->GetTree().FindByIdentity(Identity(scene));
    ASSERT_NE(header, nullptr);
    auto* fold = header->FindByName("hierarchy-scene-foldout");
    ASSERT_NE(fold, nullptr);
    auto* arrow = dynamic_cast<UI::DisclosureArrow*>(fold->FindByName("hierarchy-scene-foldout-arrow"));
    ASSERT_NE(arrow, nullptr);
    EXPECT_EQ(arrow->GetDirection(), UI::DisclosureArrowDirection::Down);

    Click(Centre(*fold));
    Repaint();
    EXPECT_TRUE(hierarchy.GetVisibleRowIdentities().empty());
    header = hierarchy.GetVisualPanel()->GetTree().FindByIdentity(Identity(scene));
    ASSERT_NE(header, nullptr);
    fold = header->FindByName("hierarchy-scene-foldout");
    ASSERT_NE(fold, nullptr);
    arrow = dynamic_cast<UI::DisclosureArrow*>(fold->FindByName("hierarchy-scene-foldout-arrow"));
    ASSERT_NE(arrow, nullptr);
    EXPECT_EQ(arrow->GetDirection(), UI::DisclosureArrowDirection::Right);
}

TEST(HierarchyMultiScenePanelTests, DraggingAnObjectToAnotherSceneMovesAndUndoesAcrossScenes)
{
    Engine::Scene source;
    Engine::Scene destination;
    auto& moving = source.CreateGameObject("Moving Root");
    auto& existing = destination.CreateGameObject("Existing Root");
    Editor::EditorUndoService undo;
    Core::ServiceLocator::Provide(undo);
    ScopedHierarchyPreferences preferences;
    Editor::Hierarchy hierarchy{"Hierarchy", true, {}, nullptr, [&] {
        return std::vector<Engine::Scene*>{&source, &destination};
    }};
    Editor::SetSceneUndoScopeResolver(&hierarchy, [&](const Engine::Scene& scene) {
        return Editor::UndoScopeId{Editor::UndoScopeKind::Scene,
            &scene == &source ? "hierarchy-source" : "hierarchy-destination", 1u};
    });
    UI::PanelView view(hierarchy);
    view.SetRect({0.0f, 0.0f, 420.0f, 260.0f});
    hierarchy.Focus();
    uint64_t frame = 0u;
    const auto repaint = [&] {
        UI::UIDrawSnapshot snapshot;
        EXPECT_TRUE(view.BuildFrame(snapshot, ++frame));
    };
    const auto centre = [&](const uint64_t identity) {
        const auto* element = hierarchy.GetVisualPanel()->GetTree().FindByIdentity(identity);
        EXPECT_NE(element, nullptr);
        if (!element)
            return Maths::Vector2{};
        const auto& rect = element->GetLayoutRect();
        Maths::Vector2 result{rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f};
        for (auto* parent = element->GetParent(); parent; parent = parent->GetParent())
        {
            const auto& parentRect = parent->GetLayoutRect();
            result += Maths::Vector2{parentRect.x, parentRect.y};
        }
        return result;
    };
    const auto pointer = [&](const UI::UIEventType type, const Maths::Vector2 position) {
        UI::UIInputEvent event;
        event.type = type;
        event.position = position;
        event.device = UI::UIInputDevice::Mouse;
        return view.Dispatch(event);
    };
    repaint();
    const auto movingIdentity = Identity(moving);
    const auto targetHeader = Identity(destination);
    const auto start = centre(movingIdentity);
    const auto drop = centre(targetHeader);
    ASSERT_TRUE(pointer(UI::UIEventType::PointerDown, start));
    ASSERT_TRUE(pointer(UI::UIEventType::PointerMove, drop));
    ASSERT_TRUE(pointer(UI::UIEventType::PointerUp, drop));
    EXPECT_EQ(moving.GetScene(), &destination);
    EXPECT_EQ(undo.GetTransactionCount(), 1u);

    ASSERT_EQ(undo.RequestUndo().state, Editor::UndoRequestState::Completed);
    EXPECT_EQ(moving.GetScene(), &source);
    ASSERT_EQ(undo.RequestRedo().state, Editor::UndoRequestState::Completed);
    EXPECT_EQ(moving.GetScene(), &destination);
    EXPECT_NE(existing.GetScene(), nullptr);

    view.CancelInput();
    Editor::EditorSelectionService::Get().Clear();
    Editor::ClearSceneUndoScopeResolver(&hierarchy);
    Core::ServiceLocator::Remove<Editor::EditorUndoService>();
}

TEST_F(HierarchyPanelTests, DraggingASelectionInsertsItAsOneOrderedGroup)
{
    auto& a = scene.CreateGameObject("A");
    auto& b = scene.CreateGameObject("B");
    auto& c = scene.CreateGameObject("C");
    auto& d = scene.CreateGameObject("D");
    Repaint();
    // Reverse click order to check that the moved rows follow hierarchy order.
    Click(Centre(Identity(c)));
    Click(Centre(Identity(a)), UI::UIInputModifierControl);
    auto destination = Centre(Identity(d));
    destination.y += 7.0f;
    EXPECT_TRUE(Pointer(UI::UIEventType::PointerDown, Centre(Identity(a))));
    EXPECT_TRUE(Pointer(UI::UIEventType::PointerMove, destination));
    Repaint();
    EXPECT_TRUE(Pointer(UI::UIEventType::PointerUp, destination));
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(),
        (std::vector<uint64_t>{Identity(b), Identity(d), Identity(a), Identity(c)}));
    EXPECT_EQ(undo.GetTransactionCount(), 1u);

    ASSERT_EQ(undo.RequestUndo().state, Editor::UndoRequestState::Completed);
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(),
        (std::vector<uint64_t>{Identity(a), Identity(b), Identity(c), Identity(d)}));
    ASSERT_EQ(undo.RequestRedo().state, Editor::UndoRequestState::Completed);
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(),
        (std::vector<uint64_t>{Identity(b), Identity(d), Identity(a), Identity(c)}));
}

TEST_F(HierarchyPanelTests, DroppingOnTheSceneHeaderAppendsToTheRoot)
{
    auto& parent = scene.CreateGameObject("Parent");
    auto& child = scene.CreateGameObject("Child");
    child.SetParent(parent);
    auto& last = scene.CreateGameObject("Last");
    hierarchy.SetExpanded(Identity(parent), true);
    Repaint();
    const auto destination = Centre(Identity(scene));
    EXPECT_TRUE(Pointer(UI::UIEventType::PointerDown, Centre(Identity(child))));
    EXPECT_TRUE(Pointer(UI::UIEventType::PointerMove, destination));
    EXPECT_TRUE(Pointer(UI::UIEventType::PointerUp, destination));
    EXPECT_EQ(child.GetParent(), nullptr);
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(),
        (std::vector<uint64_t>{Identity(parent), Identity(last), Identity(child)}));
    ASSERT_EQ(undo.RequestUndo().state, Editor::UndoRequestState::Completed);
    EXPECT_EQ(child.GetParent(), &parent);
}

TEST_F(HierarchyPanelTests, ContextMenuCrossesTheDockEdgeAndOpensThreeLevels)
{
    auto& object = scene.CreateGameObject("Source");
    Editor::MenuBar popup;
    const Maths::Vector2 surface{1200.0f, 340.0f};
    const Maths::Rect pane{42.0f, 64.0f, 400.0f, 260.0f};
    hierarchy.SetRect(pane);
    Repaint();
    ASSERT_TRUE(Pointer(UI::UIEventType::ContextMenu, {336.0f, 210.0f}));
    hierarchy.SyncContextMenu(popup, surface, &hierarchy);
    ASSERT_TRUE(popup.IsContextMenu());
    hierarchy.SetFocused(false);
    Repaint();
    ASSERT_TRUE(hierarchy.IsContextMenuOpen());
    EXPECT_EQ(hierarchy.GetVisualPanel()->GetRoot()->FindByName("hierarchy-context-menu"), nullptr);
    const auto root = popup.GetRect();
    EXPECT_FLOAT_EQ(root.x, pane.x + 336.0f);
    EXPECT_GT(root.x + root.width, pane.x + pane.width);
    EXPECT_LE(root.y + root.height, surface.y);
    EXPECT_GT(root.height, surface.y - (pane.y + 210.0f));

    const auto clickMenuItem = [&](const std::string_view label)
    {
        UI::UIDrawSnapshot snapshot;
        const auto bounds = popup.GetRect();
        ASSERT_TRUE(popup.RepaintAt(bounds.width, bounds.height, ++frame, snapshot));
        const auto row = std::find_if(snapshot.textRuns.begin(), snapshot.textRuns.end(), [label](const auto& run)
                                      { return run.text == label; });
        ASSERT_NE(row, snapshot.textRuns.end());
        UI::UIInputEvent event;
        event.device = UI::UIInputDevice::Mouse;
        event.type = UI::UIEventType::PointerDown;
        event.position = {row->x + 3.0f, row->y + 5.0f};
        EXPECT_TRUE(popup.DispatchAt(event));
        popup.DrainActions();
        hierarchy.SyncContextMenu(popup, surface, popup.IsOpened() ? &popup : nullptr);
    };
    clickMenuItem("Create...");
    ASSERT_EQ(popup.GetPopupRects().size(), 2u);
    EXPECT_FLOAT_EQ(popup.GetPopupRects()[1].x, popup.GetPopupRects()[0].x + popup.GetPopupRects()[0].width);
    EXPECT_LE(popup.GetPopupRects()[1].y + popup.GetPopupRects()[1].height, surface.y);
    clickMenuItem("3D Objects");
    ASSERT_EQ(popup.GetPopupRects().size(), 3u);
    EXPECT_FLOAT_EQ(popup.GetPopupRects()[2].x, popup.GetPopupRects()[1].x + popup.GetPopupRects()[1].width);
    EXPECT_LE(popup.GetPopupRects()[2].y + popup.GetPopupRects()[2].height, surface.y);
    clickMenuItem("Select All");
    EXPECT_EQ(hierarchy.GetTreeState().selectedIds, (std::vector<uint64_t>{Identity(object)}));
    EXPECT_TRUE(hierarchy.IsFocused());
    EXPECT_FALSE(popup.IsOpened());
    EXPECT_FALSE(hierarchy.IsContextMenuOpen());
    EXPECT_EQ(hierarchy.GetContextMenuRowCount(), 0u);
}

TEST_F(HierarchyPanelTests, DismissingSharedPopupClearsTheSourceRowWithoutReopening)
{
    auto& object = scene.CreateGameObject("Source");
    Editor::MenuBar popup;
    std::function<void()> dismiss;
    popup.SetPopupPresenter([&](Editor::MenuBar&, Maths::Rect, std::function<void()> close)
                            {
        dismiss = std::move(close);
        return true; });
    Repaint();
    const auto point = Centre(Identity(object));
    ASSERT_TRUE(Pointer(UI::UIEventType::ContextMenu, point));
    hierarchy.SyncContextMenu(popup, {960.0f, 600.0f}, &hierarchy);
    ASSERT_TRUE(dismiss);
    hierarchy.SetFocused(false);
    ASSERT_TRUE(hierarchy.IsContextMenuOpen());
    dismiss();
    hierarchy.SyncContextMenu(popup, {960.0f, 600.0f}, nullptr);
    Repaint();
    EXPECT_TRUE(hierarchy.IsFocused());
    EXPECT_FALSE(popup.IsOpened());
    EXPECT_FALSE(hierarchy.IsContextMenuOpen());
    EXPECT_EQ(hierarchy.GetContextMenuRowCount(), 0u);
    EXPECT_EQ(object.GetName(), "Source");
}

TEST_F(HierarchyPanelTests, ContextMenuAndDraggingReachTheRealPanel)
{
    auto& parent = scene.CreateGameObject("Parent");
    auto& child = scene.CreateGameObject("Child");
    Repaint();
    const auto parentCentre = Centre(Identity(parent));
    EXPECT_TRUE(Pointer(UI::UIEventType::ContextMenu, parentCentre));
    Repaint();
    EXPECT_TRUE(hierarchy.IsContextMenuOpen());
    EXPECT_GT(hierarchy.GetContextMenuRowCount(), 0u);
    EXPECT_NE(hierarchy.GetVisualPanel()->GetRoot()->FindByName("hierarchy-context-menu"), nullptr);
    Click(Centre(UI::kTreeSearchFieldIdentity));
    Repaint();
    EXPECT_FALSE(hierarchy.IsContextMenuOpen());

    EXPECT_TRUE(Pointer(UI::UIEventType::PointerDown, Centre(Identity(child))));
    EXPECT_TRUE(Pointer(UI::UIEventType::PointerMove, parentCentre));
    EXPECT_TRUE(Pointer(UI::UIEventType::PointerUp, parentCentre));
    EXPECT_EQ(child.GetParent(), &parent);
    ASSERT_EQ(undo.RequestUndo().state, Editor::UndoRequestState::Completed);
    EXPECT_EQ(child.GetParent(), nullptr);
}

TEST_F(HierarchyPanelTests, EmptySpaceAcceptsPrefabAndClearsPreviewForUnsupportedAssets)
{
    Repaint();
    const Maths::Vector2 point{80.0f, 200.0f};
    const auto prefab = Editor::MakeEditorAssetDragPayload(
        "Assets/Cube.prefab", Core::AssetId::New(), "prefab:Cube", Core::ArtifactType::Prefab, false, true);
    const auto material = Editor::MakeEditorAssetDragPayload(
        "Assets/Red.mat", Core::AssetId::New(), "material:Red", Core::ArtifactType::Material, false, true);
    EXPECT_EQ(hierarchy.HandleExternalAssetDrag(&prefab, point, false), Editor::DragVisualMode::Copy);
    EXPECT_TRUE(hierarchy.HasExternalAssetDropTarget());
    EXPECT_EQ(hierarchy.HandleExternalAssetDrag(&material, point, false), Editor::DragVisualMode::Rejected);
    EXPECT_FALSE(hierarchy.HasExternalAssetDropTarget());
}

TEST_F(HierarchyPanelTests, ExternalAssetHoverUsesTheSameRowDropTarget)
{
    auto& target = scene.CreateGameObject("Target");
    Repaint();
    const auto payload = Editor::MakeEditorAssetDragPayload(
        "Assets/Prefab.prefab", Core::AssetId::New(), "prefab:Prefab", Core::ArtifactType::Prefab, false, true);
    const auto point = Centre(Identity(target));
    EXPECT_EQ(hierarchy.HandleExternalAssetDrag(&payload, point, false), Editor::DragVisualMode::Copy);
    EXPECT_TRUE(hierarchy.HasExternalAssetDropTarget());
    EXPECT_EQ(hierarchy.HandleExternalAssetDrag(nullptr, point, false), Editor::DragVisualMode::None);
    EXPECT_FALSE(hierarchy.HasExternalAssetDropTarget());
}

TEST_F(HierarchyPanelTests, ExternalAssetHoverAutoExpandsParentAfterDelayAndRevertsOnLeave)
{
    auto& parent = scene.CreateGameObject("AutoParent");
    auto& child = scene.CreateGameObject("AutoChild");
    child.SetParent(parent);
    hierarchy.SetExpanded(Identity(parent), false);
    Repaint();

    const auto payload = Editor::MakeEditorAssetDragPayload(
        "Assets/Prefab.prefab", Core::AssetId::New(), "prefab:Prefab", Core::ArtifactType::Prefab, false, true);
    const auto point = Centre(Identity(parent));

    EXPECT_EQ(hierarchy.HandleExternalAssetDrag(&payload, point, false), Editor::DragVisualMode::Copy);
    EXPECT_FALSE(hierarchy.IsExpanded(Identity(parent)));

    Repaint();
    std::this_thread::sleep_for(std::chrono::milliseconds(750));
    Repaint();
    EXPECT_EQ(hierarchy.HandleExternalAssetDrag(&payload, point, false), Editor::DragVisualMode::Copy);
    EXPECT_TRUE(hierarchy.IsExpanded(Identity(parent)));

    EXPECT_EQ(hierarchy.HandleExternalAssetDrag(nullptr, point, false), Editor::DragVisualMode::None);
    EXPECT_FALSE(hierarchy.IsExpanded(Identity(parent)));
}

TEST(SceneVisibilityPickingTests, PickingStateTracksMixedAllEnabledAllDisabled)
{
    Editor::SceneVisibilityState visibility;
    const std::array ids{1, 2, 3};
    EXPECT_EQ(visibility.GetPickingState(ids), Editor::ScenePickingState::AllEnabled);

    const std::array pickingOne{1};
    visibility.SetPickingDisabled(pickingOne, true);
    EXPECT_TRUE(visibility.IsPickingDisabled(1));
    EXPECT_FALSE(visibility.IsPickingDisabled(2));
    EXPECT_EQ(visibility.GetPickingState(ids), Editor::ScenePickingState::Mixed);

    visibility.DisablePicking(ids);
    EXPECT_EQ(visibility.GetPickingState(ids), Editor::ScenePickingState::AllDisabled);

    visibility.EnablePicking(ids);
    EXPECT_EQ(visibility.GetPickingState(ids), Editor::ScenePickingState::AllEnabled);

    const std::array pickingTwo{2};
    visibility.DisablePicking(pickingTwo);
    visibility.ShowAll();
    EXPECT_FALSE(visibility.HasPickingDisabledObjects());
    EXPECT_FALSE(visibility.IsPickingDisabled(2));
}

TEST_F(HierarchyPanelTests, SearchExcludeTermsFilterByNameAndType)
{
    auto& rig = scene.CreateGameObject("Cinematic Rig");
    ASSERT_NE(rig.AddComponent<Engine::CameraComponent>(), nullptr);
    auto& prop = scene.CreateGameObject("Camera Prop");
    Repaint();

    hierarchy.SetSearchText("-t:Camera");
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(), (std::vector<uint64_t>{Identity(prop)}));

    hierarchy.SetSearchText("-prop");
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(), (std::vector<uint64_t>{Identity(rig)}));
}

TEST_F(HierarchyPanelTests, AlphabeticalSortModeOrdersSiblingsByName)
{
    auto& beta = scene.CreateGameObject("Beta");
    auto& alpha = scene.CreateGameObject("Alpha");
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(),
        (std::vector<uint64_t>{Identity(beta), Identity(alpha)}));

    hierarchy.SetSortMode(Editor::HierarchySortMode::Alphabetical);
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(),
        (std::vector<uint64_t>{Identity(alpha), Identity(beta)}));
}

TEST_F(HierarchyPanelTests, ColumnVisibilityDefaultsAndOverrides)
{
    EXPECT_TRUE(hierarchy.IsColumnVisible("Visibility"));
    EXPECT_TRUE(hierarchy.IsColumnVisible("Picking"));
    EXPECT_FALSE(hierarchy.IsColumnVisible("Tag"));
    EXPECT_FALSE(hierarchy.IsColumnVisible("Static"));

    hierarchy.SetColumnVisible("Tag", true);
    EXPECT_TRUE(hierarchy.IsColumnVisible("Tag"));

    hierarchy.ResetColumns();
    EXPECT_FALSE(hierarchy.IsColumnVisible("Tag"));
    EXPECT_TRUE(hierarchy.IsColumnVisible("Visibility"));
}

TEST_F(HierarchyPanelTests, LockedHierarchyDoesNotFollowExternalSelection)
{
    auto& object = scene.CreateGameObject("Locked Probe");
    Repaint();

    hierarchy.SetLocked(true);
    Editor::InspectorTargetSet targets;
    targets.targets.push_back(Editor::InspectorTargetHandle::FromObject(object, Editor::InspectorTargetKind::GameObject));
    Editor::EditorSelectionService::Get().SetSelection(std::move(targets));
    Repaint();
    EXPECT_TRUE(hierarchy.GetTreeState().selectedIds.empty());

    hierarchy.SetLocked(false);
    Repaint();
    EXPECT_EQ(hierarchy.GetTreeState().selectedIds, (std::vector<uint64_t>{Identity(object)}));
}

TEST_F(HierarchyPanelTests, ColumnReorderMovesAndPersistsOrderInState)
{
    EXPECT_EQ(hierarchy.GetColumnOrder().front(), "Visibility");

    hierarchy.MoveColumn("Tag", 0u);
    EXPECT_EQ(hierarchy.GetColumnOrder().front(), "Tag");
    EXPECT_EQ(hierarchy.GetColumnOrder().at(1), "Visibility");

    hierarchy.MoveColumn("Tag", 99u);
    EXPECT_EQ(hierarchy.GetColumnOrder().back(), "Tag");

    hierarchy.ResetColumns();
    EXPECT_EQ(hierarchy.GetColumnOrder().front(), "Visibility");
    EXPECT_EQ(hierarchy.GetColumnOrder().size(), 7u);
}

TEST(HierarchyQueryBuilderTests, BuildQueryStringReconstructsFilterSyntax)
{
    using Block = Editor::Hierarchy::QueryBlock;
    EXPECT_EQ(Editor::Hierarchy::BuildQueryString({Block{1, "Camera"}, Block{0, "Main Cam"},
                      Block{2, "Light"}, Block{3, "Enemy"}, Block{0, ""}}),
        "t:Camera \"Main Cam\" -t:Light -Enemy");
    EXPECT_EQ(Editor::Hierarchy::BuildQueryString({}), "");
    EXPECT_EQ(Editor::Hierarchy::BuildQueryString({Block{0, "Rig"}}), "Rig");
}

TEST_F(HierarchyPanelTests, BuildContentDirectProducesRowsAndSearchField)
{
    // Bypasses PanelView: the panel logic itself must produce a tree with the
    // row identities and the search field, whatever the host backend does.
    auto& parent = scene.CreateGameObject("Direct Parent");
    auto& child = scene.CreateGameObject("Direct Child");
    child.SetParent(parent);
    hierarchy.SetExpanded(Identity(parent), true);

    auto root = hierarchy.BuildContent(400.0f, 260.0f);
    ASSERT_NE(root, nullptr);
    const std::function<UI::UIElement*(UI::UIElement*, uint64_t)> findByIdentity =
        [&findByIdentity](UI::UIElement* element, const uint64_t identity) -> UI::UIElement* {
        if (element == nullptr)
            return nullptr;
        if (element->GetIdentity() == identity)
            return element;
        for (auto& childElement : element->GetChildren())
        {
            if (auto* found = findByIdentity(childElement.get(), identity))
                return found;
        }
        return nullptr;
    };
    EXPECT_NE(findByIdentity(root.get(), Identity(parent)), nullptr);
    EXPECT_NE(findByIdentity(root.get(), Identity(child)), nullptr);
    EXPECT_NE(findByIdentity(root.get(), UI::kTreeSearchFieldIdentity), nullptr);
    EXPECT_NE(root->FindByName("hierarchy-picking"), nullptr);
}

TEST_F(HierarchyPanelTests, UnfocusedPanelFoldoutRespondsToASingleClick)
{
    // Two parents so the rows carry more than one foldout: a rebuild then cannot match a pressed
    // control back by name alone, which is what a row control without its own identity relied on.
    auto& first = scene.CreateGameObject("First Parent");
    auto& firstChild = scene.CreateGameObject("First Child");
    firstChild.SetParent(first);
    auto& second = scene.CreateGameObject("Second Parent");
    auto& secondChild = scene.CreateGameObject("Second Child");
    secondChild.SetParent(second);
    Repaint();
    ASSERT_EQ(hierarchy.GetVisibleRowIdentities(),
        (std::vector<uint64_t>{Identity(first), Identity(second)}));

    auto* row = hierarchy.GetVisualPanel()->GetTree().FindByIdentity(Identity(first));
    ASSERT_NE(row, nullptr);
    auto* fold = row->FindByName("hierarchy-foldout");
    ASSERT_NE(fold, nullptr);
    const auto foldCentre = Centre(*fold);

    // The editor focuses a panel after delivering the pointer-down, and focus marks the content
    // dirty, so the press has to survive the rebuild that follows.
    hierarchy.SetFocused(false);
    ASSERT_TRUE(Pointer(UI::UIEventType::PointerDown, foldCentre));
    hierarchy.SetFocused(true);
    Repaint();
    ASSERT_TRUE(Pointer(UI::UIEventType::PointerUp, foldCentre));

    Repaint();
    EXPECT_NE(std::find(hierarchy.GetVisibleRowIdentities().begin(),
                  hierarchy.GetVisibleRowIdentities().end(), Identity(firstChild)),
        hierarchy.GetVisibleRowIdentities().end());
}

TEST_F(HierarchyPanelTests, FoldoutButtonStyleLeavesTheArrowWithoutABox)
{
    auto& parent = scene.CreateGameObject("Fold Parent");
    auto& child = scene.CreateGameObject("Fold Child");
    child.SetParent(parent);

    auto root = hierarchy.BuildContent(400.0f, 260.0f);

    auto* fold = root->FindByName("hierarchy-foldout");
    ASSERT_NE(fold, nullptr);
    EXPECT_TRUE(fold->HasClass("editor-foldout-button"));
    Editor::GetEditorNSSTheme()->Apply(*fold, 0u);
    EXPECT_FLOAT_EQ(fold->GetStyle().backgroundColor.a, 0.0f);
    EXPECT_FLOAT_EQ(fold->GetStyle().borderWidth, 0.0f);
}

TEST_F(HierarchyPanelTests, OverflowingRowsShowTheScrollbar)
{
    for (int i = 0; i < 40; ++i)
        scene.CreateGameObject("Overflow " + std::to_string(i));

    auto root = hierarchy.BuildContent(400.0f, 260.0f);

    const auto* scrollbar = root->FindByName("hierarchy-scrollbar");
    ASSERT_NE(scrollbar, nullptr);
    EXPECT_TRUE(scrollbar->IsVisible());
}

TEST_F(HierarchyPanelTests, WheelOverRowsScrollsWithoutClick)
{
    for (int i = 0; i < 40; ++i)
        scene.CreateGameObject("Overflow " + std::to_string(i));
    Repaint();
    hierarchy.SetScrollOffset(0.0f);
    ASSERT_FLOAT_EQ(hierarchy.GetScrollOffset(), 0.0f);

    UI::UIInputEvent scroll;
    scroll.type = UI::UIEventType::Scroll;
    scroll.device = UI::UIInputDevice::Mouse;
    scroll.position = {100.0f, 80.0f};
    scroll.wheel = 1.0f;
    ASSERT_TRUE(view.Dispatch(scroll));
    EXPECT_GT(hierarchy.GetScrollOffset(), 0.0f);
}

TEST_F(HierarchyPanelTests, ScrollKeepsOverlappingRowsAndHitTestsTheirNewPositions)
{
    std::vector<uint64_t> ids;
    for (int i = 0; i < 40; ++i)
        ids.push_back(Identity(scene.CreateGameObject("Row " + std::to_string(i))));
    Repaint();
    hierarchy.SetScrollOffset(0.0f);
    Repaint();
    auto& tree = hierarchy.GetVisualPanel()->GetTree();
    auto* retained = tree.FindByIdentity(ids[5]);
    ASSERT_NE(retained, nullptr);
    const auto generation = retained->GetGeneration();
    const auto before = Centre(ids[5]);
    EXPECT_EQ(tree.FindByIdentity(ids[20]), nullptr);

    UI::UIInputEvent scroll;
    scroll.type = UI::UIEventType::Scroll;
    scroll.device = UI::UIInputDevice::Mouse;
    scroll.position = before;
    scroll.wheel = 1.0f;
    ASSERT_TRUE(view.Dispatch(scroll));
    Repaint();
    EXPECT_EQ(tree.FindByIdentity(ids[0]), nullptr);
    ASSERT_EQ(tree.FindByIdentity(ids[5]), retained);
    EXPECT_EQ(retained->GetGeneration(), generation);
    const auto after = Centre(ids[5]);
    EXPECT_LT(after.y, before.y);
    Click(after);
    EXPECT_EQ(hierarchy.GetTreeState().selectedIds, (std::vector<uint64_t>{ids[5]}));

    Repaint();
    hierarchy.SetScrollOffset(340.0f);
    Repaint();
    ASSERT_NE(tree.FindByIdentity(ids[20]), nullptr);
    Click(Centre(ids[20]));
    EXPECT_EQ(hierarchy.GetTreeState().selectedIds, (std::vector<uint64_t>{ids[20]}));
}

TEST_F(HierarchyPanelTests, SearchTracksOffscreenRenamesAcrossScrollAndClear)
{
    for (int i = 0; i < 40; ++i)
        scene.CreateGameObject("Item " + std::to_string(i));
    auto& last = scene.CreateGameObject("Original");
    Repaint();
    hierarchy.SetScrollOffset(100.0f);
    Repaint();
    hierarchy.SetSearchText("Updated");
    Repaint();
    EXPECT_TRUE(hierarchy.GetVisibleRowIdentities().empty());
    last.SetName("Updated");
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(), (std::vector<uint64_t>{Identity(last)}));
    hierarchy.SetSearchText("");
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities().size(), 41u);
    EXPECT_FLOAT_EQ(hierarchy.GetScrollOffset(), 0.0f);
}

TEST_F(HierarchyPanelTests, PingIdentityExpandsAncestorsAndRevealsTheRow)
{
    auto& parent = scene.CreateGameObject("Ping Parent");
    auto& child = scene.CreateGameObject("Ping Child");
    child.SetParent(parent);
    Repaint();
    EXPECT_EQ(hierarchy.GetVisibleRowIdentities(), (std::vector<uint64_t>{Identity(parent)}));

    hierarchy.PingIdentity(Identity(child));
    Repaint();
    EXPECT_NE(std::find(hierarchy.GetVisibleRowIdentities().begin(),
                      hierarchy.GetVisibleRowIdentities().end(), Identity(child)),
        hierarchy.GetVisibleRowIdentities().end());
}
}
