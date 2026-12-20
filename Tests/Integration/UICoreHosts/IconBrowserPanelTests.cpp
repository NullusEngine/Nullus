#include "Core/EditorStyle.h"
#include "Core/EditorTaskProgressService.h"
#include "Core/PanelsManager.h"
#include "Panels/Console.h"
#include "Panels/EditorStatusBar.h"
#include "Panels/EditorTopBar.h"
#include "Panels/MenuBar.h"
#include "Icons/IconService.h"
#include "Inspector/InspectorValueField.h"
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/ProgressBar.h>
#include <UI/Controls/TabView.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Core/VisualPanel.h>
#include "Panels/IconBrowser.h"
#include "UI/EditorCanvasInput.h"
#include "UI/EditorViewHost.h"
#include "UI/EditorUiOverlayPresenter.h"
#include "UI/Events/InputEventQueue.h"
#include <Input/InputSystem.h>
#include <Windowing/Inputs/EKey.h>

#include <gtest/gtest.h>
#include <algorithm>

namespace NLS::Editor
{
namespace
{
constexpr float left = 76, top = 41, width = 480, height = 360;

TEST(TabViewTests, SelectedTabIsFilledAndCloseButtonSitsAtTheRightEdge)
{
    using namespace NLS::UI;
    const auto previousTheme = GetEditorThemeKind();
    SetEditorThemeKind(EditorThemeKind::Dark);
    VisualPanel panel;
    panel.SetStyleSheet(GetEditorNSSTheme());
    SetEditorThemeKind(previousTheme);
    PanelSettings settings{};
    settings.width = 300.0f;
    settings.height = 100.0f;
    panel.SetSettings(settings);

    auto view = std::make_unique<TabView>("tabs");
    view->SetTabsCloseable(true);
    view->AddTab("One", std::make_unique<UIElement>(UIElementType::Panel, "page-one"));
    view->AddTab("Two", std::make_unique<UIElement>(UIElementType::Panel, "page-two"));
    TabView* viewRaw = view.get();
    panel.SetRoot(std::move(view));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    auto* root = panel.GetRoot();
    auto* first = root->FindByName("One");
    auto* second = root->FindByName("Two");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_NEAR(first->GetLayoutRect().height, 22.0f, 0.1f);

    const auto colourAt = [&snapshot](const float x, const float y)
    {
        for (const auto& batch : snapshot.batches)
        {
            float minX = snapshot.vertices[batch.firstVertex].position[0];
            float maxX = minX;
            float minY = snapshot.vertices[batch.firstVertex].position[1];
            float maxY = minY;
            for (uint32_t index = 1u; index < batch.vertexCount; ++index)
            {
                const auto& vertex = snapshot.vertices[batch.firstVertex + index];
                minX = (std::min)(minX, vertex.position[0]);
                maxX = (std::max)(maxX, vertex.position[0]);
                minY = (std::min)(minY, vertex.position[1]);
                maxY = (std::max)(maxY, vertex.position[1]);
            }
            if (x >= minX && x <= maxX && y >= minY && y <= maxY)
                return snapshot.vertices[batch.firstVertex].color[0];
        }
        return -1.0f;
    };
    EXPECT_NEAR(colourAt(48.0f, 11.0f), 0.267f, 0.01f);
    EXPECT_NEAR(colourAt(144.0f, 11.0f), 0.165f, 0.01f);

    auto* close = first->FindByName("tab-close");
    ASSERT_NE(close, nullptr);
    EXPECT_NEAR(close->GetLayoutRect().x, 76.0f, 0.1f);
    EXPECT_NEAR(close->GetLayoutRect().width, 18.0f, 0.1f);
    EXPECT_EQ(viewRaw->GetSelectedTab(), 0u);
}

TEST(ProgressBarPaintTests, TheFillIsARoundedInsetOverTheTrack)
{
    using namespace NLS::UI;
    const auto previousTheme = GetEditorThemeKind();
    SetEditorThemeKind(EditorThemeKind::Dark);
    VisualPanel panel;
    panel.SetStyleSheet(GetEditorNSSTheme());
    SetEditorThemeKind(previousTheme);
    PanelSettings settings{};
    settings.width = 100.0f;
    settings.height = 18.0f;
    panel.SetSettings(settings);

    auto bar = std::make_unique<ProgressBar>("progress");
    bar->SetRange(0.0f, 100.0f);
    bar->SetProgressValue(50.0f);
    panel.SetRoot(std::move(bar));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    bool foundTrack = false;
    bool foundFill = false;
    for (const auto& batch : snapshot.batches)
    {
        float minX = snapshot.vertices[batch.firstVertex].position[0];
        float maxX = minX;
        float minY = snapshot.vertices[batch.firstVertex].position[1];
        float maxY = minY;
        for (uint32_t index = 1u; index < batch.vertexCount; ++index)
        {
            const auto& vertex = snapshot.vertices[batch.firstVertex + index];
            minX = (std::min)(minX, vertex.position[0]);
            maxX = (std::max)(maxX, vertex.position[0]);
            minY = (std::min)(minY, vertex.position[1]);
            maxY = (std::max)(maxY, vertex.position[1]);
        }
        const auto& colour = snapshot.vertices[batch.firstVertex].color;
        if (std::abs(minX) < 0.1f && std::abs(maxX - 100.0f) < 0.1f)
        {
            foundTrack = true;
            EXPECT_NEAR(colour[0], 0.141f, 0.01f);
        }
        if (std::abs(minX - 2.0f) < 0.1f && std::abs(maxX - 50.0f) < 0.1f)
        {
            foundFill = true;
            EXPECT_NEAR(minY, 2.0f, 0.1f);
            EXPECT_NEAR(maxY, 16.0f, 0.1f);
            EXPECT_NEAR(colour[0], 0.125f, 0.01f);
            EXPECT_NEAR(colour[1], 0.275f, 0.01f);
            EXPECT_NEAR(colour[2], 0.486f, 0.01f);
        }
    }
    EXPECT_TRUE(foundTrack);
    EXPECT_TRUE(foundFill);
}

class IconBrowserPanelTests : public ::testing::Test
{
protected:
    IconBrowserPanelTests()
        : icons(registry, {}), manager(), browser(manager.CreatePanel<IconBrowser>("Icon Browser", true, registry, icons))
    {
        manager.SetSurfaceSize({800, 600});
        manager.SetDockspace(false);
        browser.SetRect({left, top, width, height});
        for (const char* id : {"folder", "audio", "material"}) AddGlyph(id);
    }

    void AddGlyph(std::string name)
    {
        IconDefinition definition;
        definition.id = "editor.icon." + name;
        definition.kind = IconKind::Glyph;
        definition.glyph = U'A';
        if (name == "folder") definition.tags = {"directory"};
        ASSERT_TRUE(registry.Register(std::move(definition)));
    }

    auto BuildNow()
    {
        host.Sync(manager, {800, 600}, ++snapshot.frameId);
        return host.BuildFrame(snapshot, snapshot.frameId);
    }

    void Draw()
    {
        ASSERT_TRUE(BuildNow());
        ASSERT_EQ(snapshot.viewportWidth, 800u);
        ASSERT_EQ(snapshot.viewportHeight, 600u);
    }

    const UI::UIDrawTextRun* Run(const std::string& text) const
    {
        const auto it = std::find_if(snapshot.textRuns.begin(), snapshot.textRuns.end(),
            [&](const auto& run) { return run.text == text; });
        return it == snapshot.textRuns.end() ? nullptr : &*it;
    }

    bool Pointer(UI::UIEventType type, Maths::Vector2 position, float wheel = 0)
    {
        UI::UIInputEvent event;
        event.type = type;
        event.device = UI::UIInputDevice::Mouse;
        event.position = position;
        event.wheel = wheel;
        return host.Dispatch(event);
    }

    void ClickText(const std::string& text)
    {
        const auto* run = Run(text);
        ASSERT_NE(run, nullptr) << text;
        const Maths::Vector2 position{run->x + 2, run->y + 2};
        ASSERT_TRUE(Pointer(UI::UIEventType::PointerDown, position));
        Draw();
        ASSERT_TRUE(Pointer(UI::UIEventType::PointerUp, position));
        Draw();
    }

    void Text(std::string text)
    {
        UI::UIInputEvent event;
        event.type = UI::UIEventType::TextInput;
        event.device = UI::UIInputDevice::Text;
        event.text = std::move(text);
        ASSERT_TRUE(host.Dispatch(event));
        Draw();
    }

    IconRegistry registry;
    IconService icons;
    PanelsManager manager;
    EditorViewHost host;
    IconBrowser& browser;
    UI::UIDrawSnapshot snapshot;
};

TEST_F(IconBrowserPanelTests, SearchSurvivesRebuildAndSelectsTheSameIconOnRelease)
{
    Draw();
    ClickText("Search icons");
    EXPECT_TRUE(browser.WantsTextInput());
    Text("DiR");
    Text("ec");
    EXPECT_NE(Run("DiRec"), nullptr);
    ASSERT_NE(Run("folder"), nullptr);
    EXPECT_EQ(Run("audio"), nullptr);
    ClickText("folder");
    EXPECT_FALSE(browser.WantsTextInput());
    EXPECT_NE(Run("ID: editor.icon.folder"), nullptr);
    EXPECT_NE(Run("Tags: directory"), nullptr);
    EXPECT_EQ(icons.GetUsageCount("editor.icon.folder"), 0u);
}

TEST_F(IconBrowserPanelTests, ClipsNestedPreviewsAndScrollsOnlyInsideTheArrangedPanel)
{
    for (int i = 0; i < 100; ++i) AddGlyph("extra" + std::to_string(i));
    Draw();
    const auto* first = Run("folder");
    ASSERT_NE(first, nullptr);
    EXPECT_GT(first->x, left);
    EXPECT_GT(first->y, top + 50);
    ASSERT_LT(first->clipIndex, snapshot.clips.size());
    const auto clip = snapshot.clips[first->clipIndex];
    EXPECT_GE(clip.top, top);
    EXPECT_LE(clip.bottom, top + height);
    const Maths::Vector2 inside{first->x + 2, first->y + 2};
    EXPECT_FALSE(Pointer(UI::UIEventType::Scroll, {left - 1, inside.y}, 3));
    Draw();
    EXPECT_NE(Run("folder"), nullptr);
    EXPECT_TRUE(Pointer(UI::UIEventType::Scroll, inside, 3));
    Draw();
    EXPECT_EQ(Run("folder"), nullptr);
    EXPECT_NE(Run("Search icons"), nullptr);
}

TEST_F(IconBrowserPanelTests, ClosingAndRemovingPanelDropsOutputAndInput)
{
    Draw();
    ClickText("Search icons");
    browser.Close();
    EXPECT_FALSE(BuildNow());
    EXPECT_TRUE(snapshot.vertices.empty());
    EXPECT_TRUE(snapshot.textRuns.empty());
    UI::UIInputEvent text;
    text.type = UI::UIEventType::TextInput;
    text.text = "closed";
    EXPECT_FALSE(host.Dispatch(text));
    EXPECT_TRUE(manager.RemovePanel("Icon Browser"));
    EXPECT_FALSE(host.Dispatch(text));
}

TEST_F(IconBrowserPanelTests, NativeDockCommitPrecedingFocusLossStaysWithTheSendingPane)
{
    Draw();
    ClickText("Search icons");
    auto* area = host.FindDockContaining("Icon Browser");
    ASSERT_NE(area, nullptr);

    Input::InputSystem input;
    const auto window = input.RegisterWindow(1, Input::IngressKind::Virtual, true);
    Windowing::TextInputService text;
    text.CommitText("中", window, input.AllocateActivitySequence(), 1.0);
    ASSERT_TRUE(input.SynchronizeWindowFocus(window, false, Input::InputEventSource::Win32));
    input.FinishEventPump();

    // Another native child can process its focus gain before this child's queue drains.
    auto& next = manager.CreatePanel<Console>("Console", true);
    next.SetRect({580.0f, top, 210.0f, height});
    manager.GetRegistry().SetFocused(next.GetIdentity());
    ASSERT_EQ(manager.GetRegistry().GetFocused(), &next);
    EditorCanvasInput adapter;
    adapter.Dispatch(host, input, text.GetOperations(), window, {}, 1.0f, area, false);
    EXPECT_EQ(manager.GetRegistry().GetFocused(), &next);
    Draw();
    EXPECT_NE(Run("中"), nullptr);
}

TEST_F(IconBrowserPanelTests, NativeDockCompositionPreviewsWithoutFilteringAndCommitsOnce)
{
    Draw();
    ClickText("Search icons");
    auto* area = host.FindDockContaining("Icon Browser");
    ASSERT_NE(area, nullptr);
    Input::InputSystem input;
    const auto window = input.RegisterWindow(1, Input::IngressKind::Virtual, true);
    const auto other = input.RegisterWindow(2, Input::IngressKind::Virtual, false);
    Windowing::TextInputService text;
    EditorCanvasInput adapter;
    const auto dispatch = [&]
    {
        adapter.Dispatch(host, input, text.GetOperations(), window, {}, 1.0f, area, false);
        Draw();
    };

    text.SetComposition("zhong", 5u, window, input.AllocateActivitySequence(), 1.0);
    input.FinishEventPump();
    text.CommitText("中", window, input.AllocateActivitySequence(), 2.0);
    dispatch();
    EXPECT_NE(Run("zhong"), nullptr);
    EXPECT_NE(Run("folder"), nullptr);
    text.EndFrame(input.GetEventPumpSequence());
    input.EndFrame();
    text.CommitText("X", other, input.AllocateActivitySequence(), 3.0);
    input.FinishEventPump();
    dispatch();
    EXPECT_EQ(Run("zhong"), nullptr);
    EXPECT_NE(Run("中"), nullptr);
    EXPECT_EQ(Run("folder"), nullptr);
    dispatch();
    EXPECT_NE(Run("中"), nullptr);
}

TEST_F(IconBrowserPanelTests, NativePumpOrdersTextWithKeysInTheCorrectWindowOnlyOnce)
{
    Draw();
    const auto* search = Run("Search icons");
    ASSERT_NE(search, nullptr);
    const Maths::Vector2 origin{240, 110};
    Input::InputSystem input([] { return 1.0; });
    const auto window = input.RegisterWindow(1, Input::IngressKind::Virtual, true);
    const auto other = input.RegisterWindow(2, Input::IngressKind::Virtual, false);
    Windowing::TextInputService text;
    EditorCanvasInput adapter;

    Input::InputEvent mouse;
    mouse.device = input.GetMouse();
    mouse.window = window;
    mouse.flags = Input::InputEventFlags::ScreenPosition;
    mouse.x = search->x + 2;
    mouse.y = search->y + 2;
    mouse.screenX = origin.x + search->x + 2;
    mouse.screenY = origin.y + search->y + 2;
    mouse.type = Input::InputEventType::ButtonDown;
    ASSERT_TRUE(input.SubmitEvent(mouse));
    mouse.type = Input::InputEventType::ButtonUp;
    ASSERT_TRUE(input.SubmitEvent(mouse));
    ASSERT_TRUE(text.Commit(U'B', window, input.AllocateActivitySequence(), 1));
    Input::InputEvent key;
    key.device = input.GetKeyboard();
    key.window = window;
    key.type = Input::InputEventType::ButtonDown;
    key.control = static_cast<uint16_t>(Windowing::EKey::KEY_LEFT);
    ASSERT_TRUE(input.SubmitEvent(key));
    ASSERT_TRUE(text.Commit(U'A', window, input.AllocateActivitySequence(), 1));
    ASSERT_TRUE(text.Commit(U'X', other, input.AllocateActivitySequence(), 1));
    input.FinishEventPump();
    adapter.Dispatch(host, input, text.GetOperations(), window);
    Draw();
    EXPECT_NE(Run("AB"), nullptr);
    adapter.Dispatch(host, input, text.GetOperations(), window);
    Draw();
    EXPECT_NE(Run("AB"), nullptr);
}

class WheelProbePanel final : public UI::Panel
{
public:
    explicit WheelProbePanel(UI::PanelSpec spec)
        : UI::Panel(std::move(spec))
    {
    }

    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override
    {
        auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "wheel-probe");
        root->SetInteractive(true);
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.size = {width, height};
        root->SetLayout(layout);
        root->AddEventListener(UI::UIEventType::Scroll, [this](UI::UIEvent& event) {
            ++scrollCount;
            event.StopPropagation();
        });
        return root;
    }

    int scrollCount = 0;
};

class EditorHoverInputTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        auto pane = std::make_unique<WheelProbePanel>(UI::PanelSpec{.name = "Probe", .identity = "probe"});
        auto* probe = pane.get();
        manager.AddPanel("Probe", std::move(pane));
        host.SetNativeDockAreasEnabled(true);
        host.Sync(manager, {800, 600}, 1u);
        manager.SetWorkspaceLayout("L\t0\tprobe\n");
        host.Sync(manager, {800, 600}, 2u);
        area = host.FindDockContaining("Probe");
        ASSERT_NE(area, nullptr);
        UI::UIDrawSnapshot snapshot;
        ASSERT_TRUE(area->BuildFrame(snapshot, 3u));
        ASSERT_NE(probe->GetVisualPanel(), nullptr);
        auto* root = probe->GetVisualPanel()->GetRoot();
        ASSERT_NE(root, nullptr);
        root->AddEventListener(UI::UIEventType::PointerMove, [this](UI::UIEvent& event)
                               {
                                   moves.push_back(event.position.x);
                                   timestamp = event.timestamp;
                               });
        root->AddEventListener(UI::UIEventType::Scroll, [this](UI::UIEvent& event)
                               { scrollX = event.position.x; }, true);
    }

    void Send(Input::InputEventType type, double x, Input::InputEventFlags flags = Input::InputEventFlags::None, Input::WindowId source = {})
    {
        Input::InputEvent event;
        event.window = source ? source : window;
        event.device = input.GetMouse();
        event.type = type;
        event.flags = flags;
        event.x = x;
        event.y = type == Input::InputEventType::Wheel ? -1.0 : 120.0;
        ASSERT_TRUE(input.SubmitEvent(event));
    }

    void Dispatch()
    {
        input.FinishEventPump();
        adapter.Dispatch(host, input, {}, window, {}, 1.0f, area, false);
    }

    PanelsManager manager;
    EditorViewHost host;
    Input::InputSystem input{[] { return 1.0; }};
    Input::WindowId window = input.RegisterWindow(1, Input::IngressKind::Virtual, true);
    UI::DockArea* area = nullptr;
    EditorCanvasInput adapter;
    std::vector<float> moves;
    uint64_t timestamp = 0;
    float scrollX = -1.0f;
};

TEST_F(EditorHoverInputTests, BurstReachesOnlyFinalPositionWithOriginalSequenceAndRawDelta)
{
    for (int x = 101; x <= 132; ++x)
        Send(Input::InputEventType::PointerMove, x);
    const auto last = input.GetLastSequence();
    Dispatch();
    ASSERT_EQ(moves, (std::vector<float>{132.0f}));
    EXPECT_EQ(timestamp, last);
    EXPECT_FLOAT_EQ(input.GetMouseDelta().x, 31.0f);
    EXPECT_EQ(std::count_if(input.GetEvents().begin(), input.GetEvents().end(), [](const auto& event)
                            { return event.type == Input::InputEventType::PointerMove; }),
              32);
    adapter.Dispatch(host, input, {}, window, {}, 1.0f, area, false);
    EXPECT_EQ(moves.size(), 1u);
}

TEST_F(EditorHoverInputTests, WheelUsesPositionBeforeNextMotionAndWarpStaysDistinct)
{
    Send(Input::InputEventType::PointerMove, 100);
    Send(Input::InputEventType::PointerMove, 110);
    Send(Input::InputEventType::Wheel, 0);
    Send(Input::InputEventType::PointerMove, 120);
    Send(Input::InputEventType::PointerMove, 130, Input::InputEventFlags::PointerWarp);
    Send(Input::InputEventType::PointerMove, 140);
    Send(Input::InputEventType::PointerMove, 150);
    Dispatch();
    EXPECT_EQ(moves, (std::vector<float>{110, 120, 130, 150}));
    EXPECT_FLOAT_EQ(scrollX, 110.0f);
}

TEST_F(EditorHoverInputTests, DragOutAndBackIsDeliveredEvenWhenReleasedInSamePump)
{
    Send(Input::InputEventType::ButtonDown, 110, Input::InputEventFlags::ScreenPosition);
    Send(Input::InputEventType::PointerMove, 260);
    Send(Input::InputEventType::PointerMove, 110);
    Send(Input::InputEventType::ButtonUp, 110, Input::InputEventFlags::ScreenPosition);
    Dispatch();
    EXPECT_EQ(moves, (std::vector<float>{260, 110}));
    EXPECT_FALSE(area->HasActivePointerInteraction(0u));
}

TEST_F(EditorHoverInputTests, WindowBoundaryAndDeferredPumpPreservePositions)
{
    const auto other = input.RegisterWindow(2, Input::IngressKind::Virtual, false);
    Send(Input::InputEventType::PointerMove, 100);
    Send(Input::InputEventType::PointerMove, 110);
    Send(Input::InputEventType::PointerMove, 210, Input::InputEventFlags::None, other);
    Send(Input::InputEventType::PointerMove, 120);
    input.FinishEventPump();
    Send(Input::InputEventType::PointerMove, 130);
    adapter.Dispatch(host, input, {}, window, {}, 1.0f, area, false);
    EXPECT_EQ(moves, (std::vector<float>{110, 120}));
    input.EndFrame();
    Dispatch();
    EXPECT_EQ(moves, (std::vector<float>{110, 120, 130}));
}

TEST(EditorCanvasInputTests, ChildClickSurvivesFocusTransferAndUsesTheScaledButtonPosition)
{
    PanelsManager manager;
    manager.AddPanel("First", std::make_unique<UI::Panel>(UI::PanelSpec{.name = "First", .identity = "first"}));
    manager.AddPanel("Second", std::make_unique<UI::Panel>(UI::PanelSpec{.name = "Second", .identity = "second"}));
    EditorViewHost host;
    host.SetNativeDockAreasEnabled(true);
    host.Sync(manager, {800.0f, 600.0f}, 1u);
    manager.SetWorkspaceLayout("L\t0\tfirst\tsecond\n");
    host.Sync(manager, {800.0f, 600.0f}, 2u);
    auto* area = host.FindDockContaining("First");
    ASSERT_NE(area, nullptr);
    ASSERT_EQ(area->GetPaneCount(), 2u);
    ASSERT_EQ(area->GetSelectedIndex(), 0u);
    const auto tab = area->GetTabRect(1u);
    const auto rect = area->GetRect();
    Input::InputSystem input([]
                             { return 1.0; });
    const auto window = input.RegisterWindow(1, Input::IngressKind::Virtual, false);
    ASSERT_TRUE(input.SynchronizeWindowFocus(window, true, Input::InputEventSource::Win32));
    Input::InputEvent button;
    button.window = window;
    button.device = input.GetMouse();
    button.type = Input::InputEventType::ButtonDown;
    button.flags = Input::InputEventFlags::ScreenPosition;
    button.x = (tab.x - rect.x + 8.0f) * 2.0f;
    button.y = (tab.y - rect.y + 8.0f) * 2.0f;
    ASSERT_TRUE(input.SubmitEvent(button));
    button.type = Input::InputEventType::ButtonUp;
    ASSERT_TRUE(input.SubmitEvent(button));
    ASSERT_TRUE(input.SynchronizeWindowFocus(window, false, Input::InputEventSource::Win32));
    input.FinishEventPump();
    EditorCanvasInput adapter;
    adapter.SetPointerPosition({-1.0f, -1.0f});
    adapter.Dispatch(host, input, {}, window, {rect.x, rect.y}, 0.5f, area, false);
    EXPECT_TRUE(adapter.ConsumedPointerInput());
    EXPECT_EQ(area->GetSelectedIndex(), 1u);
    EXPECT_FALSE(host.IsTabDragActive());
    adapter.Dispatch(host, input, {}, window, {rect.x, rect.y}, 0.5f, area, false);
    EXPECT_FALSE(adapter.ConsumedPointerInput());
}

TEST(EditorCanvasInputTests, WheelReachesTheUnfocusedNativeChildPanelUnderThePointer)
{
    PanelsManager manager;
    auto probePanel = std::make_unique<WheelProbePanel>(UI::PanelSpec{.name = "Probe", .identity = "probe"});
    auto* probe = probePanel.get();
    manager.AddPanel("Probe", std::move(probePanel));
    manager.AddPanel("Other", std::make_unique<UI::Panel>(UI::PanelSpec{.name = "Other", .identity = "other"}));
    EditorViewHost host;
    host.SetNativeDockAreasEnabled(true);
    host.Sync(manager, {800.0f, 600.0f}, 1u);
    manager.SetWorkspaceLayout("L\t0\tprobe\tother\n");
    host.Sync(manager, {800.0f, 600.0f}, 2u);
    auto* area = host.FindDockContaining("Probe");
    ASSERT_NE(area, nullptr);
    // Native surfaces are built by their own host, not by the main window frame.
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(area->BuildFrame(snapshot, 3u));
    const auto rect = area->GetRect();

    Input::InputSystem input([] { return 1.0; });
    const auto window = input.RegisterWindow(1, Input::IngressKind::Virtual, false);
    ASSERT_FALSE(input.GetWindowState(window)->focused);
    Input::InputEvent wheel;
    wheel.window = window;
    wheel.device = input.GetMouse();
    wheel.type = Input::InputEventType::Wheel;
    wheel.y = -1.0;
    ASSERT_TRUE(input.SubmitEvent(wheel));
    input.FinishEventPump();

    EditorCanvasInput adapter;
    adapter.SetPointerPosition({rect.x + 120.0f, rect.y + 120.0f});
    adapter.Dispatch(host, input, {}, window, {rect.x, rect.y}, 1.0f, area, false);
    EXPECT_TRUE(adapter.ConsumedPointerInput());
    EXPECT_EQ(probe->scrollCount, 1);
    EXPECT_EQ(manager.GetRegistry().GetFocused(), nullptr);
}

TEST_F(IconBrowserPanelTests, ProjectLayoutPersistsVisibilityAndFloatingGeometryAcrossWindowSizes)
{
    const auto path = std::filesystem::current_path() /
        ("nullus-layout-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".docklayout");
    struct LayoutCleanup
    {
        const std::filesystem::path& path;
        ~LayoutCleanup() { std::error_code ec; std::filesystem::remove(path, ec); }
    } cleanup{path};

    browser.SetDock(UI::EPanelDock::Floating);
    manager.InitializeLayout(path);
    browser.SetRect({80, 60, 400, 240});
    browser.Close();
    ASSERT_TRUE(manager.SaveLayout());

    PanelsManager reloaded;
    reloaded.SetSurfaceSize({1600, 1200});
    auto& panel = reloaded.CreatePanel<IconBrowser>("Icon Browser", true, registry, icons);
    reloaded.InitializeLayout(path);
    EXPECT_FALSE(panel.IsOpened());
    EXPECT_EQ(panel.GetDock(), UI::EPanelDock::Floating);
    EXPECT_FLOAT_EQ(panel.GetRect().x, 160);
    EXPECT_FLOAT_EQ(panel.GetRect().y, 120);
    EXPECT_FLOAT_EQ(panel.GetRect().width, 800);
    EXPECT_FLOAT_EQ(panel.GetRect().height, 480);
    reloaded.ResetLayout();
    EXPECT_TRUE(panel.IsOpened());
    EXPECT_EQ(panel.GetDock(), UI::EPanelDock::Right);
}

TEST_F(IconBrowserPanelTests, PresenterPublishesLogicalClipsAndIndependentFramebufferScales)
{
    host.Sync(manager, {800, 600}, 39u);
    auto frame = EditorUiOverlayPresenter::BuildFrame(host, {800, 600}, {1600, 900}, 39);
    ASSERT_NE(frame, nullptr);
    EXPECT_EQ(frame->frameId, 39u);
    EXPECT_FLOAT_EQ(frame->displaySize[0], 800);
    EXPECT_FLOAT_EQ(frame->displaySize[1], 600);
    EXPECT_FLOAT_EQ(frame->framebufferScale[0], 2);
    EXPECT_FLOAT_EQ(frame->framebufferScale[1], 1.5f);
    EXPECT_EQ(frame->contentSignature, UI::ComputeUiDrawDataContentSignature(*frame));
    ASSERT_TRUE(frame->hasVisibleDraws);
    bool hasPanelClip = false;
    for (const auto& list : frame->drawLists)
        for (const auto& command : list.commands)
        {
            // The window border and tab strip draw without a scissor. Check their geometry directly.
            if (command.clipRect[0] == 0 && command.clipRect[1] == 0 && command.clipRect[2] == 800 && command.clipRect[3] == 600)
            {
                for (uint32_t i = 0; i < command.elementCount; ++i)
                {
                    const auto index = list.indices.at(command.indexOffset + i);
                    const auto& vertex = list.vertices.at(command.vertexOffset + index);
                    EXPECT_GE(vertex.position[0], left);
                    EXPECT_GE(vertex.position[1], top);
                    EXPECT_LE(vertex.position[0], left + width);
                    EXPECT_LE(vertex.position[1], top + height);
                }
                continue;
            }
            hasPanelClip = true;
            EXPECT_GE(command.clipRect[0], left);
            EXPECT_GE(command.clipRect[1], top);
            EXPECT_LE(command.clipRect[2], left + width);
            EXPECT_LE(command.clipRect[3], top + height);
        }
    EXPECT_TRUE(hasPanelClip);
    browser.Close();
    host.Sync(manager, {800, 600}, 40u);
    auto closed = EditorUiOverlayPresenter::BuildFrame(host, {800, 600}, {1600, 900}, 40);
    ASSERT_NE(closed, nullptr);
    EXPECT_FALSE(closed->hasVisibleDraws);
    EXPECT_TRUE(closed->textRuns.empty());
}

TEST(EditorPropertyFieldTests, ChoiceOverlayCommitsTypedValueThroughPointerRouting)
{
    struct ChoicePanel final : UI::Panel
    {
        explicit ChoicePanel(const std::string& name) : UI::Panel({.name = name}) {}
        std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override
        {
            UI::IdentityScopeGuard identity(GetContentIdentity());
            auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "root");
            UI::UILayoutParams layout;
            layout.size = {width, height};
            layout.clipChildren = true;
            root->SetLayout(layout);
            PropertyNode choice;
            choice.path = PropertyPath("value");
            choice.kind = InspectorPropertyKind::Choice;
            choice.choices = {{"10", "Ten", {}, true, meta::Variant(int32_t(10))},
                {"20", "Unavailable", {}, false, meta::Variant(int32_t(20))},
                {std::to_string(latest), "Latest", {}, true, meta::Variant(latest)}};
            auto field = BuildInspectorValueField(choice, meta::Variant(current), false,
                [this, generation = modelGeneration](meta::Variant selected, uint64_t) {
                    appliedGeneration = generation;
                    current = selected.GetValue<int32_t>();
                });
            layout.offsetMin = {12, 10};
            layout.size = {150, 24};
            field->SetLayout(layout);
            root->AddChild(std::move(field));
            return root;
        }
        int32_t current = 10;
        int32_t latest = 30;
        int modelGeneration = 1;
        int appliedGeneration = 0;
    };
    PanelsManager panels;
    EditorViewHost host;
    panels.SetSurfaceSize({320, 240});
    auto& panel = panels.CreatePanel<ChoicePanel>("Properties");
    UI::UIDrawSnapshot snapshot;
    host.Sync(panels, {320, 240}, 1u);
    ASSERT_TRUE(host.BuildFrame(snapshot, 1u));
    auto click = [&](const std::string& label)
    {
        const auto item = std::find_if(snapshot.textRuns.begin(), snapshot.textRuns.end(), [&](const auto& run)
                                       { return run.text == label; });
        ASSERT_NE(item, snapshot.textRuns.end()) << label;
        UI::UIInputEvent input;
        input.device = UI::UIInputDevice::Mouse;
        input.position = {item->x + 2, item->y + 2};
        input.type = UI::UIEventType::PointerDown;
        ASSERT_TRUE(host.Dispatch(input));
        input.type = UI::UIEventType::PointerUp;
        ASSERT_TRUE(host.Dispatch(input));
    };
    click("Ten");
    panel.latest = 42;
    panel.modelGeneration = 2;
    host.Sync(panels, {320, 240}, 2u);
    ASSERT_TRUE(host.BuildFrame(snapshot, 2u));
    click("Latest");
    EXPECT_EQ(panel.current, 42);
    EXPECT_EQ(panel.appliedGeneration, 2);
}

TEST(EditorMenuBarTests, WindowKeepsItsSurfaceAndRestoresPanelHoverAfterOpeningLayout)
{
    PanelsManager manager;
    manager.SetSurfaceSize({1280.0f, 720.0f});
    EditorTopBar bar(manager);
    auto& panel = manager.AddPanel("Document", std::make_unique<UI::Panel>(UI::PanelSpec{.name = "Document", .opened = false}));
    bar.RegisterWindowPanel("Document", panel);
    auto& menu = manager.GetPanelAs<MenuBar>("Editor Menu");
    Maths::Rect presented;
    bar.SetPopupPresenter([&](MenuBar&, Maths::Rect rect, std::function<void()>)
                          {
        presented = rect;
        return true; });
    const auto click = [](UI::Panel& target, Maths::Vector2 point)
    {
        UI::UIInputEvent event;
        event.device = UI::UIInputDevice::Mouse;
        event.position = point;
        event.type = UI::UIEventType::PointerDown;
        target.DispatchAt(event);
        event.type = UI::UIEventType::PointerUp;
        target.DispatchAt(event);
    };
    UI::UIDrawSnapshot toolbar;
    bar.SetRect({0.0f, 0.0f, 1280.0f, 30.0f});
    ASSERT_TRUE(bar.RepaintAt(1280.0f, 30.0f, 1u, toolbar));
    const auto* button = bar.GetVisualPanel()->GetRoot()->FindByName("Window");
    ASSERT_NE(button, nullptr);
    const auto rect = button->GetLayoutRect();
    click(bar, {rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f});
    ASSERT_TRUE(menu.IsOpened());
    ASSERT_EQ(menu.GetPopupRects().size(), 1u);
    const auto root = menu.GetPopupRects().front();
    EXPECT_GT(presented.width, root.width);
    const auto paint = [&](uint64_t frameId)
    {
        UI::UIDrawSnapshot snapshot;
        const auto bounds = menu.GetRect();
        EXPECT_FLOAT_EQ(bounds.x, presented.x);
        EXPECT_FLOAT_EQ(bounds.y, presented.y);
        EXPECT_FLOAT_EQ(bounds.width, presented.width);
        EXPECT_FLOAT_EQ(bounds.height, presented.height);
        EXPECT_TRUE(menu.RepaintAt(bounds.width, bounds.height, frameId, snapshot));
        return snapshot;
    };
    const auto initial = paint(2u);
    const auto item = [&](const std::string_view label)
    {
        const auto row = std::find_if(initial.textRuns.begin(), initial.textRuns.end(), [label](const auto& run)
                                      { return run.text == label; });
        EXPECT_NE(row, initial.textRuns.end());
        return row == initial.textRuns.end() ? Maths::Vector2{} : Maths::Vector2{row->x + 3.0f, row->y + 5.0f};
    };
    const auto document = item("Document");
    click(menu, item("Layout"));
    bar.DrainMenuActions();
    ASSERT_EQ(menu.GetPopupRects().size(), 2u);
    const auto expanded = paint(3u);
    EXPECT_FLOAT_EQ(menu.GetPopupRects().front().width, root.width);
    EXPECT_FLOAT_EQ(menu.GetPopupRects()[1].x, root.x + root.width);
    EXPECT_TRUE(std::any_of(expanded.textRuns.begin(), expanded.textRuns.end(), [](const auto& run)
                            { return run.text == "Default"; }));
    UI::UIInputEvent hover;
    hover.device = UI::UIInputDevice::Mouse;
    hover.type = UI::UIEventType::PointerMove;
    hover.position = document;
    menu.DispatchAt(hover);
    bar.DrainMenuActions();
    ASSERT_EQ(menu.GetPopupRects().size(), 1u);
    const auto collapsed = paint(4u);
    EXPECT_EQ(collapsed.textRuns.size(), initial.textRuns.size());
    // Enter activates the hovered item without another pointer event changing the selection.
    UI::UIInputEvent activate;
    activate.device = UI::UIInputDevice::Keyboard;
    activate.type = UI::UIEventType::KeyDown;
    activate.keyCode = 13u;
    menu.DispatchAt(activate);
    bar.DrainMenuActions();
    EXPECT_TRUE(panel.IsOpened());
    EXPECT_FALSE(menu.IsOpened());
}

TEST(EditorMenuBarTests, TopBarTracksMenuSelectionAcrossCachedFrames)
{
    PanelsManager panels;
    panels.SetSurfaceSize({1280, 720});
    EditorTopBar bar(panels);
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(bar.RepaintAt(1280, 28, 1, snapshot));
    ASSERT_TRUE(bar.RepaintAt(1280, 28, 2, snapshot));
    auto* visual = bar.GetVisualPanel();
    EXPECT_EQ(visual->GetLastFrameStats().paintPassCount, 0u);
    auto* help = visual->GetRoot()->FindByName("Help");
    ASSERT_NE(help, nullptr);
    UI::UIEvent event;
    event.type = UI::UIEventType::Click;
    event.target = help;
    event.currentTarget = help;
    help->InvokeEventListeners(event, false);
    ASSERT_TRUE(bar.HasOpenMenu());
    ASSERT_TRUE(bar.RepaintAt(1280, 28, 3, snapshot));
    EXPECT_TRUE(visual->GetRoot()->FindByName("Help")->IsSelected());
    panels.GetPanelAs<MenuBar>("Editor Menu").SetOpened(false);
    ASSERT_TRUE(bar.RepaintAt(1280, 28, 4, snapshot));
    EXPECT_FALSE(visual->GetRoot()->FindByName("Help")->IsSelected());
}

TEST(EditorMenuBarTests, TopBarExposesTheSevenEditorCategories)
{
    PanelsManager manager;
    manager.SetSurfaceSize({1280.0f, 720.0f});
    EditorTopBar bar(manager);
    bar.SetRect({0.0f, 0.0f, 1280.0f, 30.0f});
    UI::UIDrawSnapshot toolbar;
    ASSERT_TRUE(bar.RepaintAt(1280.0f, 30.0f, 1u, toolbar));

    std::vector<std::string> categories;
    for (const auto& child : bar.GetVisualPanel()->GetRoot()->GetChildren())
    {
        if (child->GetElementType() == UI::UIElementType::Button)
            categories.push_back(child->GetName());
    }
    const std::vector<std::string> expected{"File", "Edit", "Assets", "GameObject", "Window", "Tools", "Help"};
    EXPECT_EQ(categories, expected);
    for (const auto* removed : {"Component", "Layout", "Build", "Debug"})
        EXPECT_EQ(std::find(categories.begin(), categories.end(), removed), categories.end()) << removed;
}

TEST(EditorMenuBarTests, FileCarriesBuildAndWindowCarriesLayout)
{
    PanelsManager manager;
    manager.SetSurfaceSize({1280.0f, 720.0f});
    EditorTopBar bar(manager);
    auto& menu = manager.GetPanelAs<MenuBar>("Editor Menu");
    bar.SetPopupPresenter([](MenuBar&, Maths::Rect, std::function<void()>)
                          { return true; });
    bar.SetRect({0.0f, 0.0f, 1280.0f, 30.0f});
    UI::UIDrawSnapshot toolbar;
    ASSERT_TRUE(bar.RepaintAt(1280.0f, 30.0f, 1u, toolbar));

    const auto click = [](UI::Panel& target, Maths::Vector2 point)
    {
        UI::UIInputEvent event;
        event.device = UI::UIInputDevice::Mouse;
        event.position = point;
        event.type = UI::UIEventType::PointerDown;
        target.DispatchAt(event);
        event.type = UI::UIEventType::PointerUp;
        target.DispatchAt(event);
    };
    const auto paintMenu = [&](uint64_t frameId)
    {
        UI::UIDrawSnapshot snapshot;
        const auto bounds = menu.GetRect();
        EXPECT_TRUE(menu.RepaintAt(bounds.width, bounds.height, frameId, snapshot));
        return snapshot;
    };
    const auto textAt = [](const UI::UIDrawSnapshot& snapshot, std::string_view label)
    {
        const auto row = std::find_if(snapshot.textRuns.begin(), snapshot.textRuns.end(),
            [label](const auto& run) { return run.text == label; });
        return row == snapshot.textRuns.end() ? Maths::Vector2{-1.0f, -1.0f}
                                              : Maths::Vector2{row->x + 3.0f, row->y + 5.0f};
    };

    const auto* file = bar.GetVisualPanel()->GetRoot()->FindByName("File");
    ASSERT_NE(file, nullptr);
    const auto fileRect = file->GetLayoutRect();
    click(bar, {fileRect.x + fileRect.width * 0.5f, fileRect.y + fileRect.height * 0.5f});
    bar.DrainMenuActions();
    ASSERT_TRUE(menu.IsOpened());
    const auto fileMenu = paintMenu(2u);
    EXPECT_GE(textAt(fileMenu, "Build").x, 0.0f);
    EXPECT_GE(textAt(fileMenu, "Exit").x, 0.0f);

    click(menu, textAt(fileMenu, "Build"));
    bar.DrainMenuActions();
    const auto buildMenu = paintMenu(3u);
    EXPECT_GE(textAt(buildMenu, "Build game").x, 0.0f);
    EXPECT_GE(textAt(buildMenu, "Build Profiles...").x, 0.0f);
    click(bar, {fileRect.x + fileRect.width * 0.5f, fileRect.y + fileRect.height * 0.5f});
    bar.DrainMenuActions();
    ASSERT_FALSE(menu.IsOpened());

    const auto* window = bar.GetVisualPanel()->GetRoot()->FindByName("Window");
    ASSERT_NE(window, nullptr);
    const auto windowRect = window->GetLayoutRect();
    click(bar, {windowRect.x + windowRect.width * 0.5f, windowRect.y + windowRect.height * 0.5f});
    bar.DrainMenuActions();
    ASSERT_TRUE(menu.IsOpened());
    const auto windowMenu = paintMenu(4u);
    const auto layoutRow = textAt(windowMenu, "Layout");
    ASSERT_GE(layoutRow.x, 0.0f);
    click(menu, layoutRow);
    bar.DrainMenuActions();
    const auto layoutMenu = paintMenu(5u);
    EXPECT_GE(textAt(layoutMenu, "Default").x, 0.0f);
}

TEST(EditorMenuBarTests, FloatingMenuReceivesClickBeforeDockedPanelAndDefersAction)
{
    PanelsManager manager;
    EditorViewHost host;
    manager.SetSurfaceSize({800, 600});
    auto popup = std::make_unique<MenuBar>();
    auto* menu = popup.get();
    manager.AddPanel("Editor Menu", std::move(popup));
    auto& below = manager.AddPanel("Document", std::make_unique<UI::Panel>(UI::PanelSpec{.name = "Document"}));
    bool executed = false;
    menu->Show({{"save", "Save Scene", [&] { executed = true; }}}, {10, 40}, manager.GetSurfaceSize());
    EXPECT_EQ(manager.GetRegistry().GetFocused(), menu);
    EXPECT_EQ(manager.CaptureLayout().size(), 1u);
    UI::UIDrawSnapshot snapshot;
    host.Sync(manager, {800, 600}, 1u);
    ASSERT_TRUE(host.BuildFrame(snapshot, 1u));
    UI::UIInputEvent event;
    event.position = {20, 50};
    event.type = UI::UIEventType::PointerDown;
    host.Dispatch(event);
    event.type = UI::UIEventType::PointerUp;
    host.Dispatch(event);
    EXPECT_FALSE(executed);
    menu->DrainActions();
    EXPECT_TRUE(executed);
    EXPECT_FALSE(menu->IsOpened());

    menu->Show({{"save", "Save Scene", [] {}}}, {10, 40}, manager.GetSurfaceSize());
    below.Focus();
    EXPECT_EQ(manager.GetRegistry().GetFocused(), &below);
    EXPECT_FALSE(menu->IsOpened());
}

TEST(EditorConsoleTests, NativeContextMenuCopiesTheSelectedLogAcrossFrames)
{
    PanelsManager manager;
    EditorViewHost host;
    manager.SetDockspace(false);
    manager.SetSurfaceSize({800, 500});
    auto& console = manager.CreatePanel<Console>("Console", true);
    console.SetRect({12, 14, 760, 460});
    std::string clipboard;
    console.SetClipboardWriter([&](std::string_view text) { clipboard = text; return true; });
    Debug::LogData log{};
    log.message = "Ready to copy";
    log.logLevel = Debug::ELogLevel::LOG_INFO;
    console.OnLogIntercepted(log);
    console.UpdateLogState();
    UI::UIDrawSnapshot snapshot;
    host.Sync(manager, {800, 500}, 1u);
    ASSERT_TRUE(host.BuildFrame(snapshot, 1u));
    const auto message = std::find_if(snapshot.textRuns.begin(), snapshot.textRuns.end(), [&](const auto& run)
                                      { return run.text.find(log.message) != std::string::npos; });
    ASSERT_NE(message, snapshot.textRuns.end());
    const Maths::Vector2 row{message->x + 2, message->y + 2};

    Input::InputSystem input([] { return 1.0; });
    const auto window = input.RegisterWindow(1, Input::IngressKind::Virtual, true);
    EditorCanvasInput adapter;
    Input::InputEvent button;
    button.device = input.GetMouse();
    button.window = window;
    button.type = Input::InputEventType::ButtonDown;
    button.control = 1;
    button.flags = Input::InputEventFlags::ScreenPosition;
    button.x = row.x;
    button.y = row.y;
    button.screenX = row.x;
    button.screenY = row.y;
    ASSERT_TRUE(input.SubmitEvent(button));
    input.FinishEventPump();
    adapter.Dispatch(host, input, {}, window);
    ASSERT_TRUE(console.IsRowMenuOpen());
    EXPECT_TRUE(adapter.ConsumedPointerInput());
    host.Sync(manager, {800, 500}, 2u);
    ASSERT_TRUE(host.BuildFrame(snapshot, 2u));
    EXPECT_EQ(console.GetRowMenuDrawnEntryCount(), 3u);
    auto item = std::find_if(snapshot.textRuns.begin(), snapshot.textRuns.end(), [](const auto& run) {
        return run.text == "Copy Message";
    });
    ASSERT_NE(item, snapshot.textRuns.end());
    UI::UIInputEvent click;
    click.device = UI::UIInputDevice::Mouse;
    click.position = {item->x + 1, item->y + 3};
    click.type = UI::UIEventType::PointerDown;
    host.Dispatch(click);
    click.type = UI::UIEventType::PointerUp;
    host.Dispatch(click);
    EXPECT_EQ(clipboard, "Ready to copy");
    EXPECT_FALSE(console.IsRowMenuOpen());
}

TEST(EditorStatusBarTests, UpdatesTextProgressAndActionsAcrossCachedFrames)
{
    EditorTaskProgressService tasks;
    EditorStatusBar bar;
    ConsoleStatusSnapshot log;
    float fps = 30.0f;
    int clicks = 0;
    bar.SetSources([&]
                   { return log; },
                   tasks,
                   [&]
                   { ++clicks; },
                   {},
                   [&]
                   { return fps; });
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(bar.RepaintAt(1024, 22, 1, snapshot));
    auto* panel = bar.GetVisualPanel();
    ASSERT_TRUE(bar.RepaintAt(1024, 22, 2, snapshot));
    EXPECT_EQ(panel->GetLastFrameStats().paintPassCount, 0u);
    auto* root = panel->GetRoot();
    ASSERT_NE(root->FindByName("fps"), nullptr);
    EXPECT_EQ(root->FindByName("fps")->GetText(), "FPS: 30.0");
    auto task = tasks.BeginTask("Import", {}, 0.25f);
    log.hasMessage = true;
    log.message = "Asset loaded";
    fps = 45.0f;
    ASSERT_TRUE(bar.RepaintAt(1024, 22, 3, snapshot));
    EXPECT_EQ(root->FindByName("fps")->GetText(), "FPS: 45.0");
    ASSERT_NE(root->FindByName("message"), nullptr);
    EXPECT_EQ(root->FindByName("message")->GetText(), "Asset loaded");
    ASSERT_NE(root->FindByName("task-progress"), nullptr);
    EXPECT_FLOAT_EQ(root->FindByName("task-progress")->GetLayoutRect().width, 55.0f);
    const auto progressColour = root->FindByName("task-progress")->GetStyle().backgroundColor;
    EXPECT_NEAR(progressColour.r, 0.29f, 0.01f);
    EXPECT_NEAR(progressColour.g, 0.62f, 0.01f);
    EXPECT_NEAR(progressColour.b, 0.97f, 0.01f);
    ASSERT_TRUE(task.Finish(EditorTaskState::Succeeded));
    ASSERT_TRUE(bar.RepaintAt(1024, 22, 4, snapshot));
    EXPECT_EQ(root->FindByName("task-progress"), nullptr);
    ASSERT_TRUE(bar.RepaintAt(1024, 22, 5, snapshot));
    UI::UIInputEvent event;
    event.position = {14, 10};
    event.type = UI::UIEventType::PointerDown;
    bar.DispatchAt(event);
    event.type = UI::UIEventType::PointerUp;
    bar.DispatchAt(event);
    EXPECT_EQ(clicks, 1);
}

TEST(EditorStatusBarTests, ReservesFixedHeightAndRoutesTaskClick)
{
    PanelsManager manager;
    EditorViewHost host;
    EditorTaskProgressService tasks;
    auto task = tasks.BeginTask("Import assets", {}, 0.25f);
    bool openedTasks = false;
    auto strip = std::make_unique<EditorStatusBar>();
    strip->SetSources([] { return ConsoleStatusSnapshot{true, Debug::ELogLevel::LOG_INFO, "Ready", 1}; }, tasks,
        [] {}, [&] { openedTasks = true; }, [] { return 60.0f; });
    auto& bar = manager.AddPanel("Editor Status Bar", std::move(strip));
    auto& document = manager.AddPanel("Document", std::make_unique<UI::Panel>(UI::PanelSpec{.name = "Document"}));
    manager.SetSurfaceSize({800, 620});
    host.Sync(manager, {800, 620}, 1u);
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(host.BuildFrame(snapshot, 1u));
    const auto& metrics = GetEditorMetrics();
    EXPECT_FLOAT_EQ(bar.GetRect().height, metrics.statusHeight);
    EXPECT_FLOAT_EQ(bar.GetRect().y, 620 - metrics.statusHeight);
    EXPECT_FLOAT_EQ(document.GetRect().y, metrics.tabHeight);
    EXPECT_FLOAT_EQ(document.GetRect().y + document.GetRect().height, bar.GetRect().y);
    const auto* tasksButton = bar.GetVisualPanel()->GetRoot()->FindByName("tasks");
    ASSERT_NE(tasksButton, nullptr);
    ASSERT_NE(tasksButton->GetText().find("Import"), std::string::npos);
    const auto run = std::find_if(snapshot.textRuns.begin(), snapshot.textRuns.end(), [tasksButton](const auto& text)
                                  { return text.text == tasksButton->GetText(); });
    ASSERT_NE(run, snapshot.textRuns.end());
    UI::UIInputEvent input;
    input.device = UI::UIInputDevice::Mouse;
    input.position = {run->x + 1.0f, run->y + 2.0f};
    input.type = UI::UIEventType::PointerDown;
    host.Dispatch(input);
    input.type = UI::UIEventType::PointerUp;
    host.Dispatch(input);
    EXPECT_TRUE(openedTasks);
}

TEST_F(IconBrowserPanelTests, MissingDefaultIconProducesBadgeWithoutRecursing)
{
    IconDefinition definition;
    definition.id = "editor.icon.asset.default";
    definition.kind = IconKind::Color;
    ASSERT_TRUE(registry.Register(std::move(definition)));
    Draw();
    EXPECT_NE(Run("Missing"), nullptr);
    ClickText("Missing only: off");
    EXPECT_EQ(Run("folder"), nullptr);
    EXPECT_NE(Run("default"), nullptr);
}
}
}
