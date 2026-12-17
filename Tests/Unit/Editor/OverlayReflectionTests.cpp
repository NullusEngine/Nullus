#include "Overlays/Overlay.h"
#include "Overlays/OverlayCanvas.h"
#include "Overlays/OverlayMenuOverlay.h"
#include "Overlays/SceneCameraPopup.h"
#include "Overlays/SceneGizmoPopup.h"
#include "Overlays/SceneToolbarButton.h"
#include "Settings/EditorSettings.h"
#include "Core/SceneViewCameraView.h"
#include "Core/EditorStyle.h"

#include <Components/CameraComponent.h>
#include <Components/TransformComponent.h>
#include <GameObject.h>
#include <Math/Transform.h>
#include <Reflection/ReflectionDatabase.h>
#include <Reflection/Type.h>
#include <SceneSystem/Scene.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/ControlGeometry.h>
#include <UI/Controls/DisclosureArrow.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/Slider.h>
#include <UI/Controls/TextField.h>
#include <UI/Controls/Toggle.h>
#include <UI/Controls/Foldout.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Core/VisualPanel.h>
#include <UI/Events/UIInputRouter.h>
#include <UI/Panels/Panel.h>
#include <UI/Rendering/UIDrawSnapshot.h>

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>

using namespace NLS;

namespace
{
// A canvas accepts manual overlays as well as reflected ones. This keeps the menu-list test
// independent from window construction and MetaParser output.
class MenuTestOverlay final : public NLS::Editor::Overlay
{
public:
    MenuTestOverlay(std::string id, std::string displayName, const std::string& label, const bool menuEntry,
                    const int priority, const bool transient = false,
                    const NLS::Editor::SceneViewOverlayDock dock = NLS::Editor::SceneViewOverlayDock::TopToolbar,
                    const NLS::Maths::Vector2 preferredSize = {160.0f, 32.0f}, std::string icon = {},
                    std::string menuGroup = {}, float headerHeight = 0.0f)
    {
        SetDescriptor({.id = std::move(id),
                       .displayName = std::move(displayName),
                       .collapsedLabel = label,
                       .defaultDock = dock,
                       .layout = dock == NLS::Editor::SceneViewOverlayDock::TopToolbar ? NLS::Editor::SceneViewOverlayLayoutMode::HorizontalToolbar : NLS::Editor::SceneViewOverlayLayoutMode::Panel,
                       .preferredSize = preferredSize,
                       .headerHeight = headerHeight,
                       .icon = std::move(icon),
                       .menuPriority = priority,
                       .menuGroup = std::move(menuGroup),
                       .menuEntry = menuEntry,
                       .transient = transient});
    }

    bool Initialize(NLS::UI::Panel&, const NLS::meta::OverlayAttribute&) override { return true; }
    std::unique_ptr<NLS::UI::UIElement> CreatePanelContent(const NLS::Editor::OverlayFrame&) override
    {
        auto content = std::make_unique<NLS::UI::UIElement>(NLS::UI::UIElementType::Panel, "content");
        content->SetInteractive(true);
        return content;
    }
};
class AdaptiveToolbar final : public Editor::Overlay
{
public:
    bool retain = false;
    bool available = true;
    int builds = 0;
    bool CanRetainContent() const override { return retain; }
    bool IsAvailable() const override { return available; }

    AdaptiveToolbar()
    {
        SetDescriptor({.id = "adaptive", .displayName = "Adaptive", .defaultDock = Editor::SceneViewOverlayDock::LeftToolbar, .layout = Editor::SceneViewOverlayLayoutMode::VerticalToolbar, .preferredSize = {34, 60}});
    }

    bool Initialize(UI::Panel&, const meta::OverlayAttribute&) override { return true; }
    Editor::OverlayToolbarAxis GetToolbarAxis() const override { return Editor::OverlayToolbarAxis::Vertical; }
    std::vector<std::unique_ptr<UI::UIElement>> CreateToolbarItems(const Editor::OverlayFrame&) override
    {
        ++builds;
        std::vector<std::unique_ptr<UI::UIElement>> items;
        for (const auto* name : {"first", "second"})
        {
            auto button = std::make_unique<UI::Button>(name);
            UI::UILayoutParams layout;
            layout.size = {26, 24};
            button->SetLayout(layout);
            items.push_back(std::move(button));
        }
        return items;
    }
};

void SendOverlayEvent(UI::UIElement& item, UI::UIEventType type, Maths::Vector2 position)
{
    UI::UIEvent event;
    event.target = &item;
    event.currentTarget = &item;
    event.position = position;
    event.type = type;
    item.InvokeEventListeners(event, false);
}

} // namespace

TEST(OverlayReflectionTests, RetainedMeasurementsFollowAvailabilityAndPopupLifetime)
{
    using namespace Editor;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    auto toolbar = std::make_unique<AdaptiveToolbar>();
    auto* item = toolbar.get();
    item->retain = true;
    ASSERT_TRUE(canvas.Add(std::move(toolbar)));
    const Maths::Rect viewport{0, 0, 640, 480};
    UI::UIElement first(UI::UIElementType::Panel, "first");
    const auto initial = canvas.ResolveContentRect(viewport);
    canvas.Build(first, viewport);
    ASSERT_NE(first.FindByName("second"), nullptr);
    const int builds = item->builds;
    const auto retained = canvas.ResolveContentRect(viewport, true);
    EXPECT_TRUE(canvas.CanRetainContent());
    EXPECT_FLOAT_EQ(retained.width, initial.width);
    EXPECT_EQ(item->builds, builds);

    canvas.SetToolbarScrollOffset(SceneViewOverlayDock::LeftToolbar, SceneViewOverlaySection::Before, 8.0f);
    EXPECT_FALSE(canvas.CanRetainContent());
    UI::UIElement scrolled(UI::UIElementType::Panel, "scrolled");
    canvas.Build(scrolled, viewport);
    (void)canvas.ResolveContentRect(viewport, true);
    ASSERT_TRUE(canvas.CanRetainContent());

    canvas.OpenCatalogMenu({50, 50});
    EXPECT_FALSE(canvas.CanRetainContent());
    ASSERT_TRUE(canvas.DismissTransient());
    EXPECT_FALSE(canvas.CanRetainContent());
    UI::UIElement next(UI::UIElementType::Panel, "next");
    canvas.Build(next, viewport);
    EXPECT_GT(item->builds, builds);
    item->available = false;
    (void)canvas.ResolveContentRect(viewport, true);
    EXPECT_FALSE(canvas.CanRetainContent());
    UI::UIElement hidden(UI::UIElementType::Panel, "hidden");
    canvas.Build(hidden, viewport);
    EXPECT_EQ(hidden.FindByName("second"), nullptr);
}

TEST(OverlayReflectionTests, FoldedHeaderReusesLayoutUntilLiveContentIsRequested)
{
    using namespace Editor;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>(
        "camera", "Camera", "C", true, 0, false, SceneViewOverlayDock::RightColumn, Maths::Vector2{250, 180}, std::string{}, std::string{}, 21.0f)));
    const Maths::Rect viewport{0, 0, 640, 480};
    canvas.ToggleFolded("camera");
    ASSERT_TRUE(layout.IsFolded("camera"));
    UI::UIElement folded(UI::UIElementType::Panel, "folded");
    canvas.Build(folded, viewport);
    EXPECT_EQ(folded.FindByName("content"), nullptr);
    (void)canvas.ResolveContentRect(viewport, true);
    EXPECT_TRUE(canvas.CanRetainContent());

    canvas.ToggleFolded("camera");
    EXPECT_FALSE(canvas.CanRetainContent());
    UI::UIElement expanded(UI::UIElementType::Panel, "expanded");
    canvas.Build(expanded, viewport);
    ASSERT_NE(expanded.FindByName("content"), nullptr);
    (void)canvas.ResolveContentRect(viewport, true);
    EXPECT_FALSE(canvas.CanRetainContent());
}

TEST(OverlayReflectionTests, CollapsedLauncherRetainsUntilTheOverlayOpens)
{
    using namespace Editor;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>(
        "panel", "Panel", "P", true, 0, false, SceneViewOverlayDock::LeftColumn)));
    const Maths::Rect viewport{0, 0, 640, 480};
    canvas.ToggleCollapsed("panel");
    UI::UIElement collapsed(UI::UIElementType::Panel, "collapsed");
    canvas.Build(collapsed, viewport);
    ASSERT_NE(collapsed.FindByName("editor-overlay/panel/launcher"), nullptr);
    (void)canvas.ResolveContentRect(viewport, true);
    EXPECT_TRUE(canvas.CanRetainContent());

    canvas.ToggleCollapsed("panel");
    EXPECT_FALSE(canvas.CanRetainContent());
    UI::UIElement expanded(UI::UIElementType::Panel, "expanded");
    canvas.Build(expanded, viewport);
    EXPECT_NE(expanded.FindByName("content"), nullptr);
}

TEST(OverlayReflectionTests, RetainedToolbarMenuStillOwnsInputAndDismissesAfterSelection)
{
    using namespace Editor;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    auto toolbar = std::make_unique<AdaptiveToolbar>();
    toolbar->retain = true;
    ASSERT_TRUE(canvas.Add(std::move(toolbar)));
    const Maths::Rect viewport{0, 0, 640, 480};
    UI::UIElement initial(UI::UIElementType::Panel, "root");
    canvas.Build(initial, viewport);
    auto* anchor = initial.FindByName("second");
    ASSERT_NE(anchor, nullptr);
    int chosen = 0;
    canvas.OpenToolbarMenu("adaptive", *anchor, {{"Choose", [&]
                                                  { ++chosen; }}});
    UI::UIElement opened(UI::UIElementType::Panel, "opened");
    canvas.Build(opened, viewport);
    (void)canvas.ResolveContentRect(viewport, true);
    ASSERT_TRUE(canvas.CanRetainContent());
    EXPECT_TRUE(canvas.HasActiveInteraction());
    auto* row = opened.FindByName("editor-overlay/adaptive/menu/row-0");
    ASSERT_NE(row, nullptr);
    SendOverlayEvent(*row, UI::UIEventType::Click, {});
    EXPECT_EQ(chosen, 1);
    EXPECT_FALSE(canvas.HasActiveInteraction());
    EXPECT_FALSE(canvas.CanRetainContent());
    UI::UIElement closed(UI::UIElementType::Panel, "closed");
    canvas.Build(closed, viewport);
    EXPECT_EQ(closed.FindByName("editor-overlay/adaptive/menu/row-0"), nullptr);
}

TEST(OverlayReflectionTests, OverlaysWithoutRetentionAlwaysRebuildTheirToolbar)
{
    using namespace Editor;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    auto toolbar = std::make_unique<AdaptiveToolbar>();
    auto* item = toolbar.get();
    ASSERT_TRUE(canvas.Add(std::move(toolbar)));
    const Maths::Rect viewport{0, 0, 640, 480};
    UI::UIElement root(UI::UIElementType::Panel, "root");
    canvas.Build(root, viewport);
    const int builds = item->builds;
    (void)canvas.ResolveContentRect(viewport, true);
    EXPECT_FALSE(canvas.CanRetainContent());
    EXPECT_GT(item->builds, builds);
}

TEST(OverlayReflectionTests, SceneToolbarIconAndArrowDispatchSeparateActions)
{
    using namespace Editor;
    for (const auto glyph : {SceneToolbarGlyph::DrawMode, SceneToolbarGlyph::Gizmos})
    {
        int toggles = 0;
        int menus = 0;
        const UI::UIElement* anchor = nullptr;
        UI::VisualPanel panel;
        panel.SetSettings({120, 60, 1.0f, 0u});
        panel.SetStyleSheet(GetEditorNSSTheme());
        auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene");
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.size = {120, 60};
        root->SetLayout(layout);
        auto item = MakeSceneToolbarButton(glyph, "mode", "Action", true, [&]
                                           { ++toggles; },
                                           [&](const UI::UIElement& target)
                                           {++menus;anchor=&target; });
        auto* group = item.get();
        root->AddChild(std::move(item));
        panel.SetRoot(std::move(root), true);
        UI::UIDrawSnapshot snapshot;
        (void)panel.BuildFrame(snapshot);
        UI::UIInputRouter router;
        router.SetRoot(panel.GetRoot());
        const auto click = [&](float x)
        {
            const auto point = UI::GetSurfaceOrigin(*group) + Maths::Vector2{x, 10};
            router.DispatchPointer(UI::UIEventType::PointerDown, point);
            router.DispatchPointer(UI::UIEventType::PointerUp, point);
        };
        click(11);
        EXPECT_EQ(toggles, 1);
        EXPECT_EQ(menus, 0);
        click(30);
        EXPECT_EQ(toggles, 1);
        EXPECT_EQ(menus, 1);
        EXPECT_EQ(anchor, group);
    }
}

TEST(OverlayReflectionTests, GizmoFadeSliderControlsTheRenderThreshold)
{
    Editor::EditorSceneViewSettingsObject settings{};
    settings.fadeGizmos = true;
    Editor::SceneGizmoPopup popup;
    UI::UIElement body(UI::UIElementType::Panel, "body");
    int commits = 0;
    popup.Build(body, {0, 0, 264, 212}, settings, [&](bool commit)
                { if(commit)++commits; });
    auto* slider = dynamic_cast<UI::Slider*>(body.FindByName("gizmos/fade-size"));
    ASSERT_NE(slider, nullptr);
    slider->SetValue(8.0f);
    SendOverlayEvent(*slider, UI::UIEventType::ValueChanged, {});
    EXPECT_FLOAT_EQ(Editor::BuildSceneViewDebugDrawSettings(settings).gizmoFadeSize, 8.0f);
    EXPECT_EQ(commits, 0);
    SendOverlayEvent(*slider, UI::UIEventType::PointerUp, {});
    EXPECT_EQ(commits, 1);
}

TEST(OverlayReflectionTests, GizmoSearchFiltersRowsWithoutChangingVisibilityOrClosingTheMenu)
{
    Editor::EditorSceneViewSettingsObject settings{};
    Editor::SceneGizmoPopup popup;
    int commits = 0;
    const auto build = [&]
    {
        auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "gizmos");
        popup.Build(*root, {0, 0, 252, 192}, settings, [&](bool commit)
                    { if (commit) ++commits; });
        return root;
    };
    auto root = build();
    auto* search = root->FindByName("gizmos/search");
    ASSERT_NE(search, nullptr);
    search->SetText("cAM");
    SendOverlayEvent(*search, UI::UIEventType::ValueChanged, {});
    root = build();
    EXPECT_EQ(root->FindByName("gizmos/Light/toggle"), nullptr);
    EXPECT_EQ(root->FindByName("gizmos/Bounds/toggle"), nullptr);
    EXPECT_EQ(commits, 0);
    auto* icon = root->FindByName("gizmos/Camera/icon");
    ASSERT_NE(icon, nullptr);
    const auto oldIcon = settings.showCameraIcons;
    const auto visible = settings.showCameras;
    SendOverlayEvent(*icon, UI::UIEventType::Click, {});
    EXPECT_NE(settings.showCameraIcons, oldIcon);
    EXPECT_EQ(settings.showCameras, visible);
    EXPECT_EQ(commits, 1);
    auto* group = dynamic_cast<UI::Toggle*>(root->FindByName("gizmos/group"));
    ASSERT_NE(group, nullptr);
    const auto lights = settings.showLights;
    const auto bounds = settings.showBounds;
    (void)group->SetOn(!visible);
    SendOverlayEvent(*group, UI::UIEventType::ValueChanged, {});
    EXPECT_NE(settings.showCameras, visible);
    EXPECT_EQ(settings.showLights, lights);
    EXPECT_EQ(settings.showBounds, bounds);
    EXPECT_NE(settings.showCameraIcons, oldIcon);
    EXPECT_EQ(commits, 2);
}

TEST(OverlayReflectionTests, AnchoredMenusEscapeTheStripWithoutChangingTheCameraRect)
{
    using namespace Editor;
    using Event = UI::UIEventType;
    constexpr Maths::Rect viewport{40, 20, 500, 200};
    for (const auto dock : {SceneViewOverlayDock::TopToolbar, SceneViewOverlayDock::BottomToolbar})
    {
        SceneViewOverlayLayout layout;
        UI::Panel window;
        OverlayCanvas canvas(layout);
        canvas.Attach(window);
        ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("mode", "Draw Modes", "", true, 0)));
        layout.SetDock("mode", dock, SceneViewOverlaySection::After, 0);
        const auto before = canvas.ResolveContentRect(viewport);
        UI::VisualPanel panel;
        UI::UIInputRouter router;
        panel.SetSettings({600, 260, 1.0f, 0u});
        panel.SetStyleSheet(GetEditorNSSTheme());
        const auto rebuild = [&]
        {
            auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene");
            UI::UILayoutParams bounds;
            bounds.mode = UI::UILayoutMode::Absolute;
            bounds.size = {600, 260};
            root->SetLayout(bounds);
            canvas.Build(*root, viewport);
            panel.SetRoot(std::move(root), true);
            UI::UIDrawSnapshot snapshot;
            (void)panel.BuildFrame(snapshot);
            router.SetRoot(panel.GetRoot());
        };
        rebuild();
        auto* anchor = panel.GetRoot()->FindByName("editor-overlay/mode/frame");
        ASSERT_NE(anchor, nullptr);
        const auto origin = UI::GetSurfaceOrigin(*anchor);
        int choice = 0;
        canvas.OpenToolbarMenu("mode", *anchor, {{"Shaded", [&]
                                                  { choice = 1; },
                                                  true,
                                                  "Shading Mode"},
                                                 {"Wireframe", [&]
                                                  { choice = 2; },
                                                  false,
                                                  "Shading Mode"},
                                                 {"Overdraw", [&]
                                                  { choice = 3; },
                                                  false,
                                                  "Miscellaneous"}});
        const auto after = canvas.ResolveContentRect(viewport);
        EXPECT_FLOAT_EQ(after.height, before.height);
        EXPECT_FLOAT_EQ(after.y, before.y);
        rebuild();
        auto* menu = panel.GetRoot()->FindByName("editor-overlay/mode/menu");
        ASSERT_NE(menu, nullptr);
        const auto rect = menu->GetLayoutRect();
        EXPECT_NE(menu->FindByName("editor-overlay/mode/menu/row-0/check"), nullptr);
        EXPECT_EQ(menu->FindByName("editor-overlay/mode/menu/row-1/check"), nullptr);
        EXPECT_EQ(menu->FindByName("editor-overlay/mode/menu/row-1/group"), nullptr);
        EXPECT_NE(menu->FindByName("editor-overlay/mode/menu/row-2/divider"), nullptr);
        EXPECT_LE(rect.x + rect.width, viewport.x + viewport.width);
        if (dock == SceneViewOverlayDock::TopToolbar)
            EXPECT_GE(rect.y, origin.y + 32);
        else
            EXPECT_LE(rect.y + rect.height, origin.y);
        auto* row = menu->FindByName("editor-overlay/mode/menu/row-1");
        ASSERT_NE(row, nullptr);
        const auto point = UI::GetSurfaceOrigin(*row) + Maths::Vector2{8, 8};
        EXPECT_EQ(router.HitTest(point), row);
        router.DispatchPointer(Event::PointerDown, point);
        router.DispatchPointer(Event::PointerUp, point);
        EXPECT_EQ(choice, 2);
        EXPECT_FALSE(canvas.HasActiveInteraction());
        rebuild();
        EXPECT_EQ(panel.GetRoot()->FindByName("editor-overlay/mode/menu"), nullptr);
    }
}

TEST(OverlayReflectionTests, LongToolbarMenusScrollAndDismissWithoutExecutingAnAction)
{
    using namespace Editor;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("options", "Options", "", true, 0)));
    constexpr Maths::Rect view{0, 0, 320, 144};
    UI::UIElement root(UI::UIElementType::Panel, "root");
    canvas.Build(root, view);
    auto* anchor = root.FindByName("editor-overlay/options/frame");
    ASSERT_NE(anchor, nullptr);
    bool invoked = false;
    std::vector<OverlayCanvas::MenuAction> actions(18, {"Post Processing", [&]
                                                        { invoked = true; }});
    canvas.OpenToolbarMenu("options", *anchor, actions);
    UI::UIElement opened(UI::UIElementType::Panel, "opened");
    canvas.Build(opened, view);
    auto* list = dynamic_cast<UI::ScrollView*>(opened.FindByName("editor-overlay/options/menu/list"));
    ASSERT_NE(list, nullptr);
    EXPECT_GT(list->GetContentExtent().y, list->GetLayout().size.y);
    list->SetOffset({0, 72});
    UI::UIElement rebuilt(UI::UIElementType::Panel, "rebuilt");
    canvas.Build(rebuilt, view);
    auto* scrolled = rebuilt.FindByName("editor-overlay/options/menu/list");
    ASSERT_NE(scrolled, nullptr);
    EXPECT_FLOAT_EQ(scrolled->GetScrollOffset().y, 72);
    auto* backdrop = rebuilt.FindByName("editor-overlay/options/menu-backdrop");
    ASSERT_NE(backdrop, nullptr);
    SendOverlayEvent(*backdrop, UI::UIEventType::PointerDown, {300, 100});
    EXPECT_FALSE(canvas.HasActiveInteraction());
    canvas.OpenToolbarMenu("options", *anchor, actions);
    EXPECT_TRUE(canvas.DismissTransient());
    EXPECT_FALSE(invoked);
    EXPECT_FALSE(canvas.HasActiveInteraction());
}

TEST(OverlayReflectionTests, CameraNumericEditsSurvivePopupRebuildsAndCommitOnEnterOrBlur)
{
    using namespace Editor;
    using Event = UI::UIEventType;
    EditorSceneViewSettingsObject scene{};
    EditorViewSettingsObject view{};
    int commits = 0;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("camera", "Scene Camera", "", true, 0)));
    UI::VisualPanel panel;
    UI::UIInputRouter router;
    panel.SetStyleSheet(GetEditorNSSTheme());
    uint64_t frame = 0;
    const auto rebuild = [&]
    {
        panel.SetSettings({640, 480, 1.0f, ++frame});
        auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene");
        UI::UILayoutParams bounds;
        bounds.mode = UI::UILayoutMode::Absolute;
        bounds.size = {640, 480};
        root->SetLayout(bounds);
        const Maths::Rect viewport{0, 0, 640, 480};
        (void)canvas.ResolveContentRect(viewport);
        canvas.Build(*root, viewport);
        panel.SetRoot(std::move(root), true);
        router.SetRoot(panel.GetRoot());
        UI::UIDrawSnapshot snapshot;
        (void)panel.BuildFrame(snapshot);
    };
    rebuild();
    auto* anchor = panel.GetRoot()->FindByName("editor-overlay/camera/frame");
    ASSERT_NE(anchor, nullptr);
    canvas.OpenToolbarPanel("camera", *anchor, SceneCameraPopup::Size, [&](UI::UIElement& body, Maths::Rect bounds)
                            { SceneCameraPopup::Build(body, bounds, scene, view, true, [&](bool commit)
                                                      { if(commit)++commits; }); });
    rebuild();
    const auto click = [&](const char* name)
    {
        auto* input = panel.GetRoot()->FindByName(name);
        ASSERT_NE(input, nullptr);
        const auto point = UI::GetSurfaceOrigin(*input) + Maths::Vector2{8, 8};
        ASSERT_EQ(router.HitTest(point), input);
        router.DispatchPointer(Event::PointerDown, point);
        rebuild();
        router.DispatchPointer(Event::PointerUp, point);
        rebuild();
        ASSERT_EQ(router.GetFocusedElement(), panel.GetRoot()->FindByName(name));
        router.DispatchKey(Event::KeyDown, 65u, UI::UIInputModifierControl);
        rebuild();
    };
    const auto type = [&](const char* part, const char* expected)
    {
        ASSERT_TRUE(router.DispatchTextInput(part));
        rebuild();
        auto* field = dynamic_cast<UI::TextField*>(router.GetFocusedElement());
        ASSERT_NE(field, nullptr);
        EXPECT_EQ(field->GetDisplayText(), expected);
    };
    click("scene-camera/fov");
    type("7", "7");
    type("5", "75");
    EXPECT_FLOAT_EQ(scene.cameraFov, 60);
    router.DispatchKey(Event::KeyDown, 13u);
    rebuild();
    EXPECT_FLOAT_EQ(scene.cameraFov, 75);
    click("scene-camera/speed");
    type("1", "1");
    type(".", "1.");
    type("5", "1.5");
    click("scene-camera/min");
    EXPECT_FLOAT_EQ(view.sceneViewCameraSpeed, 1.5f);
    EXPECT_EQ(commits, 2);
}

TEST(OverlayReflectionTests, SceneCameraEditsRespectLensAndNavigationDependencies)
{
    using namespace Editor;
    using Event = UI::UIEventType;
    EditorSceneViewSettingsObject scene{};
    EditorViewSettingsObject view{};
    int commits = 0;
    const auto build = [&](bool perspective)
    {
        auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "camera");
        SceneCameraPopup::Build(*root, {0, 0, SceneCameraPopup::Size.x, SceneCameraPopup::Size.y}, scene, view, perspective, [&](bool commit)
                                { if (commit) ++commits; });
        return root;
    };
    auto panel = build(false);
    EXPECT_FALSE(panel->FindByName("scene-camera/fov/slider")->GetStyle().enabled);
    EXPECT_FALSE(panel->FindByName("scene-camera/near")->GetStyle().enabled);
    EXPECT_FALSE(panel->FindByName("scene-camera/far")->GetStyle().enabled);
    for (const auto* id : {"scene-camera/dynamic", "scene-camera/easing", "scene-camera/acceleration"})
    {
        auto* toggle = dynamic_cast<UI::Toggle*>(panel->FindByName(id));
        ASSERT_NE(toggle, nullptr);
        UI::UIEvent click;
        click.type = Event::Click;
        click.target = toggle;
        click.currentTarget = toggle;
        toggle->PerformDefaultAction(click);
    }
    EXPECT_FALSE(scene.cameraDynamicClipping);
    EXPECT_FALSE(scene.cameraEasing);
    EXPECT_FALSE(scene.cameraAcceleration);
    panel = build(true);
    EXPECT_TRUE(panel->FindByName("scene-camera/near")->GetStyle().enabled);
    EXPECT_FALSE(panel->FindByName("scene-camera/duration")->GetStyle().enabled);
    EXPECT_FALSE(panel->FindByName("scene-camera/acceleration-speed/slider")->GetStyle().enabled);
    const auto enter = [&](const char* id, const char* value)
    {
        auto* input = dynamic_cast<UI::TextField*>(panel->FindByName(id));
        ASSERT_NE(input, nullptr);
        input->SetText(value);
        SendOverlayEvent(*input, Event::Submit, {});
    };
    enter("scene-camera/fov", "180");
    EXPECT_FLOAT_EQ(scene.cameraFov, 120);
    enter("scene-camera/fov", "bad");
    EXPECT_FLOAT_EQ(scene.cameraFov, 120);
    enter("scene-camera/max", "0.5");
    EXPECT_FLOAT_EQ(view.sceneViewCameraSpeed, 0.5f);
    EXPECT_EQ(commits, 5);
    scene.showGrid = false;
    SendOverlayEvent(*panel->FindByName("scene-camera/reset"), Event::Click, {});
    EXPECT_FLOAT_EQ(scene.cameraFov, 60);
    EXPECT_TRUE(scene.cameraDynamicClipping);
    EXPECT_FALSE(scene.showGrid);
    EXPECT_FLOAT_EQ(view.sceneViewCameraSpeed, EditorViewSettingsObject{}.sceneViewCameraSpeed);
}

TEST(OverlayReflectionTests, ToolbarBackgroundIsVisibleOnFirstFrame)
{
    using namespace Editor;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("tools", "Tools", "T", true, 0)));
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("side", "Side", "S", true, 1, false, SceneViewOverlayDock::LeftDynamicPanel, Maths::Vector2{120, 200})));
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene");
    UI::UILayoutParams bounds;
    bounds.mode = UI::UILayoutMode::Absolute;
    bounds.size = {900, 600};
    root->SetLayout(bounds);
    root->SetInteractive(true);
    canvas.Build(*root, {0, 0, 900, 600});
    UI::VisualPanel panel;
    panel.SetSettings({900, 600, 1.0f, 0u});
    panel.SetStyleSheet(GetEditorNSSTheme());
    panel.SetRoot(std::move(root), true);
    UI::UIDrawSnapshot snapshot;
    (void)panel.BuildFrame(snapshot);
    auto* scene = panel.GetRoot();
    ASSERT_NE(scene, nullptr);
    const auto* strip = scene->FindByName("editor-overlay/container/zone-0");
    const auto* actions = scene->FindByName("editor-overlay/dynamic-left/actions");
    ASSERT_NE(strip, nullptr);
    ASSERT_NE(actions, nullptr);
    EXPECT_FLOAT_EQ(strip->GetStyle().backgroundColor.a, 1.0f);
    EXPECT_FLOAT_EQ(strip->GetStyle().borderWidth, 0.0f);
    EXPECT_FLOAT_EQ(strip->GetCornerRadius(), 0.0f);
    for (const char* section : {"editor-overlay/container/0:0", "editor-overlay/container/0:1"})
    {
        const auto* scroll = scene->FindByName(section);
        ASSERT_NE(scroll, nullptr);
        EXPECT_FLOAT_EQ(scroll->GetStyle().backgroundColor.a, 0.0f);
        EXPECT_FLOAT_EQ(scroll->GetStyle().borderWidth, 0.0f);
    }
    EXPECT_FLOAT_EQ(actions->GetStyle().backgroundColor.a, 1.0f);
    EXPECT_EQ(scene->HitTest({460, 20}), scene);
}

TEST(OverlayCameraViewTests, FollowsLiveCameraAndRestoresTheEditorPoseAndLens)
{
    Engine::Scene scene;
    auto& owner = scene.CreateGameObject("Preview");
    auto* lens = owner.AddComponent<Engine::CameraComponent>();
    ASSERT_NE(lens, nullptr);
    lens->SetFov(70);
    lens->SetSize(8);
    lens->SetNear(0.2f);
    lens->SetFar(725);
    lens->SetProjectionMode(Render::EProjectionMode::ORTHOGRAPHIC);
    owner.GetTransform()->SetWorldPosition({2, 3, 4});
    Maths::Transform transform;
    Render::Camera camera(&transform);
    camera.SetPosition({7, 8, 9});
    camera.SetFov(44);
    camera.SetSize(3);
    camera.SetNear(0.3f);
    camera.SetFar(2200);
    camera.SetProjectionMode(Render::EProjectionMode::PERSPECTIVE);
    Editor::SceneCameraFocusState focus{{1, 2, 3}, 15.0f, true};
    Editor::SceneViewCameraView view;
    ASSERT_TRUE(view.Enter(owner, camera, focus));
    EXPECT_TRUE(view.Active());
    EXPECT_FALSE(view.Enter(owner, camera, focus));
    EXPECT_FLOAT_EQ(camera.GetPosition().x, 2);
    EXPECT_FLOAT_EQ(camera.GetFov(), 70);
    EXPECT_FLOAT_EQ(camera.GetNear(), 0.2f);
    EXPECT_FLOAT_EQ(camera.GetFar(), 725);
    EXPECT_EQ(camera.GetProjectionMode(), Render::EProjectionMode::ORTHOGRAPHIC);
    owner.GetTransform()->SetWorldPosition({11, 12, 13});
    lens->SetSize(16);
    view.Update(&scene, camera, focus);
    EXPECT_TRUE(view.Active());
    EXPECT_FLOAT_EQ(camera.GetPosition().y, 12);
    EXPECT_FLOAT_EQ(camera.GetSize(), 16);
    focus.focusDistance = 40;
    view.Exit(camera, focus);
    EXPECT_FALSE(view.Active());
    EXPECT_FLOAT_EQ(camera.GetPosition().z, 9);
    EXPECT_FLOAT_EQ(camera.GetFov(), 44);
    EXPECT_FLOAT_EQ(camera.GetSize(), 3);
    EXPECT_FLOAT_EQ(camera.GetNear(), 0.3f);
    EXPECT_FLOAT_EQ(camera.GetFar(), 2200);
    EXPECT_EQ(camera.GetProjectionMode(), Render::EProjectionMode::PERSPECTIVE);
    EXPECT_FLOAT_EQ(focus.focusDistance, 15);
}

TEST(OverlayCameraViewTests, MissingOrDeletedTargetNeverReplacesTheEditorCamera)
{
    Engine::Scene scene;
    auto& owner = scene.CreateGameObject("Preview");
    Maths::Transform transform;
    Render::Camera camera(&transform);
    camera.SetPosition({9, 2, 3});
    Editor::SceneCameraFocusState focus{};
    Editor::SceneViewCameraView view;
    EXPECT_FALSE(view.Enter(owner, camera, focus));
    ASSERT_NE(owner.AddComponent<Engine::CameraComponent>(), nullptr);
    ASSERT_TRUE(view.Enter(owner, camera, focus));
    view.Update(nullptr, camera, focus);
    EXPECT_FALSE(view.Active());
    EXPECT_FLOAT_EQ(camera.GetPosition().x, 9);
    ASSERT_TRUE(view.Enter(owner, camera, focus));
    ASSERT_TRUE(scene.DestroyGameObject(owner));
    view.Update(&scene, camera, focus);
    EXPECT_FALSE(view.Active());
    EXPECT_FLOAT_EQ(camera.GetPosition().x, 9);
}

TEST(OverlayReflectionTests, DragFromSideToTopRearrangesItemsAndKeepsTheChosenFloatingDirection)
{
    using namespace Editor;
    using Dock = SceneViewOverlayDock;
    using Mode = SceneViewOverlayLayoutMode;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<AdaptiveToolbar>()));
    constexpr Maths::Rect viewport{90, 50, 1000, 700};
    UI::UIElement root(UI::UIElementType::Panel, "root");
    canvas.Build(root, viewport);
    auto* grip = root.FindByName("editor-overlay/adaptive/grip");
    auto* second = root.FindByName("second");
    ASSERT_NE(grip, nullptr);
    ASSERT_NE(second, nullptr);
    const auto* vertical = root.FindByName("editor-overlay/adaptive/toolbar");
    const auto* verticalGrip = root.FindByName("editor-overlay/adaptive/grip-line-a");
    ASSERT_NE(vertical, nullptr);
    ASSERT_NE(verticalGrip, nullptr);
    EXPECT_FLOAT_EQ(vertical->GetLayout().offsetMin.y, 12);
    EXPECT_LT(verticalGrip->GetLayout().offsetMin.y, vertical->GetLayout().offsetMin.y);
    EXPECT_GT(verticalGrip->GetLayout().size.x, verticalGrip->GetLayout().size.y);
    EXPECT_FLOAT_EQ(second->GetLayout().offsetMin.y, 26);
    const auto original = layout.ResolveRects(viewport, {{"adaptive", {34, 72}}}).at("adaptive");
    SendOverlayEvent(*grip, UI::UIEventType::PointerDown, {original.x + 2, original.y + 3});
    SendOverlayEvent(*grip, UI::UIEventType::PointerMove, {600, 400});
    ASSERT_TRUE(layout.IsDragging());
    EXPECT_FLOAT_EQ(layout.Find("adaptive")->floatingRect.x, 598);
    EXPECT_FLOAT_EQ(layout.Find("adaptive")->floatingRect.y, 397);
    SendOverlayEvent(*grip, UI::UIEventType::PointerMove, {590, 52});
    EXPECT_EQ(layout.ActiveLayout(*layout.Find("adaptive")), Mode::HorizontalToolbar);
    EXPECT_EQ(layout.Find("adaptive")->layout, Mode::VerticalToolbar);
    SendOverlayEvent(*grip, UI::UIEventType::PointerUp, {590, 52});
    ASSERT_FALSE(layout.IsDragging());
    ASSERT_EQ(layout.Find("adaptive")->dock, Dock::TopToolbar);
    UI::UIElement docked(UI::UIElementType::Panel, "docked");
    canvas.Build(docked, viewport);
    second = docked.FindByName("second");
    ASSERT_NE(second, nullptr);
    EXPECT_FLOAT_EQ(second->GetLayout().offsetMin.x, 28);
    EXPECT_FLOAT_EQ(second->GetLayout().offsetMin.y, 1);
    EXPECT_EQ(layout.Find("adaptive")->layout, Mode::VerticalToolbar);
    auto* frame = docked.FindByName("editor-overlay/adaptive/frame");
    ASSERT_NE(frame, nullptr);
    const auto* horizontal = docked.FindByName("editor-overlay/adaptive/toolbar");
    const auto* horizontalGrip = docked.FindByName("editor-overlay/adaptive/grip-line-a");
    ASSERT_NE(horizontal, nullptr);
    ASSERT_NE(horizontalGrip, nullptr);
    EXPECT_TRUE(frame->HasClass("editor-overlay-tools"));
    EXPECT_FLOAT_EQ(horizontal->GetLayout().offsetMin.x, 12);
    EXPECT_LT(horizontalGrip->GetLayout().offsetMin.x, horizontal->GetLayout().offsetMin.x);
    EXPECT_LT(horizontalGrip->GetLayout().size.x, horizontalGrip->GetLayout().size.y);
    EXPECT_FLOAT_EQ(frame->GetLayout().size.x, 67);
    EXPECT_FLOAT_EQ(frame->GetLayout().size.y, 26);
}

TEST(OverlayReflectionTests, DockedFramesFollowResolvedEdgesAndLeaveSceneGapsPickable)
{
    using namespace Editor;
    using Dock = SceneViewOverlayDock;
    using Section = SceneViewOverlaySection;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    const std::unordered_map<std::string, Maths::Vector2> sizes{
        {"tools", {34, 228}}, {"menu", {204, 24}}, {"Orientation", {85, 109}}, {"preview", {250, 180}}, {"grid", {209, 32}}, {"modes", {228, 32}}};
    const auto add = [&](const std::string& id, Dock dock, Section section)
    {
        EXPECT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>(id, id, "", true, 0, false, dock, sizes.at(id))));
        layout.Ensure(id, dock, {}).section = section;
    };
    add("tools", Dock::LeftColumn, Section::Before);
    add("menu", Dock::LeftColumn, Section::After);
    add("Orientation", Dock::RightColumn, Section::Before);
    add("preview", Dock::RightColumn, Section::After);
    add("grid", Dock::TopToolbar, Section::Before);
    add("modes", Dock::TopToolbar, Section::After);
    constexpr Maths::Rect viewport{30, 24, 1200, 700};
    const auto expected = layout.ResolveRects(viewport, sizes);
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene");
    UI::UILayoutParams bounds;
    bounds.mode = UI::UILayoutMode::Absolute;
    bounds.size = {1280, 760};
    root->SetLayout(bounds);
    root->SetInteractive(true);
    canvas.Build(*root, viewport);
    UI::VisualPanel panel;
    panel.SetSettings({1280, 760, 1.0f, 0u});
    panel.SetRoot(std::move(root), true);
    UI::UIDrawSnapshot snapshot;
    (void)panel.BuildFrame(snapshot);
    auto* scene = panel.GetRoot();
    ASSERT_NE(scene, nullptr);
    for (const auto& [id, rect] : expected)
    {
        SCOPED_TRACE(id);
        auto* frame = scene->FindByName("editor-overlay/" + id + "/frame");
        ASSERT_NE(frame, nullptr);
        EXPECT_FLOAT_EQ(frame->GetLayoutRect().width, rect.width);
        EXPECT_FLOAT_EQ(frame->GetLayoutRect().height, rect.height);
        for (const auto point : {Maths::Vector2{rect.x + 0.5f, rect.y + 0.5f},
                                 Maths::Vector2{rect.x + rect.width - 0.5f, rect.y + rect.height - 0.5f}})
        {
            auto* hit = scene->HitTest(point);
            while (hit && hit != frame)
                hit = hit->GetParent();
            EXPECT_EQ(hit, frame);
        }
    }
    EXPECT_EQ(scene->HitTest({100, 420}), scene);
    EXPECT_EQ(scene->HitTest({1150, 420}), scene);
    EXPECT_EQ(scene->HitTest({600, 42}), scene);
}

TEST(OverlayReflectionTests, OverlayMenuLaysOutEveryToggleOnBothAxesAndKeepsTheCatalog)
{
    using namespace Editor;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    for (int i = 0; i < 8; ++i)
        ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("item" + std::to_string(i), "Item", "I", true, i)));
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("popup", "Popup", "P", true, 9, true)));
    OverlayMenuOverlay menu;
    menu.SetCanvas(&canvas);
    for (const auto axis : {OverlayToolbarAxis::Vertical, OverlayToolbarAxis::Horizontal})
    {
        const bool vertical = axis == OverlayToolbarAxis::Vertical;
        auto bar = menu.BuildToolbar({{0, 0, 160, 100}, {}, {0, 0, 32, 100}}, axis);
        ASSERT_NE(bar, nullptr);
        ASSERT_EQ(bar->GetChildren().size(), 9u);
        EXPECT_EQ(bar->FindByName("overlay-menu/toggle-popup"), nullptr);
        float end = 0;
        for (int i = 0; i < 9; ++i)
        {
            const auto name = i < 8 ? "overlay-menu/toggle-item" + std::to_string(i) : "overlay-menu/catalog";
            auto* control = bar->FindByName(name);
            ASSERT_NE(control, nullptr);
            const auto& item = control->GetLayout();
            const float start = vertical ? item.offsetMin.y : item.offsetMin.x;
            EXPECT_GE(start, end);
            end = start + (vertical ? item.size.y : item.size.x);
        }
        if (vertical)
        {
            const auto& last = bar->FindByName("overlay-menu/catalog")->GetLayout();
            EXPECT_FLOAT_EQ(last.offsetMin.x * 2 + last.size.x, bar->GetLayout().size.x);
        }
        EXPECT_LE(end, vertical ? bar->GetLayout().size.y : bar->GetLayout().size.x);
        EXPECT_GT(end, 100);
    }
    auto bar = menu.BuildToolbar({{0, 0, 160, 100}, {}, {0, 0, 32, 100}}, OverlayToolbarAxis::Vertical);
    auto* toggle = bar->FindByName("overlay-menu/toggle-item7");
    ASSERT_NE(toggle, nullptr);
    SendOverlayEvent(*toggle, UI::UIEventType::Click, {});
    EXPECT_FALSE(canvas.IsOverlayVisible("item7"));
    auto* catalog = bar->FindByName("overlay-menu/catalog");
    ASSERT_NE(catalog, nullptr);
    SendOverlayEvent(*catalog, UI::UIEventType::Click, {20, 80});
    EXPECT_TRUE(canvas.HasActiveInteraction());
}

TEST(OverlayReflectionTests, SideDragUsesVerticalItemsAndPreservesOversizedScrollContent)
{
    using namespace Editor;
    using Dock = SceneViewOverlayDock;
    using Section = SceneViewOverlaySection;
    using Event = UI::UIEventType;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<AdaptiveToolbar>()));
    layout.SetDock("adaptive", Dock::LeftColumn, Section::Before, 0);
    layout.SetLayout("adaptive", SceneViewOverlayLayoutMode::HorizontalToolbar);
    constexpr Maths::Rect view{0, 0, 900, 600};
    UI::UIElement root(UI::UIElementType::Panel, "scene");
    canvas.Build(root, view);
    auto* grip = root.FindByName("editor-overlay/adaptive/grip");
    ASSERT_NE(grip, nullptr);
    SendOverlayEvent(*grip, Event::PointerDown, {8, 12});
    SendOverlayEvent(*grip, Event::PointerMove, {882, 300});
    EXPECT_EQ(layout.ActiveLayout(*layout.Find("adaptive")), SceneViewOverlayLayoutMode::VerticalToolbar);
    SendOverlayEvent(*grip, Event::PointerUp, {882, 300});
    EXPECT_TRUE(layout.IsDynamicPanelToolbar(Dock::RightDynamicPanel));
    UI::UIElement inner(UI::UIElementType::Panel, "inner");
    canvas.Build(inner, view);
    const auto* tools = inner.FindByName("editor-overlay/adaptive/toolbar");
    ASSERT_NE(tools, nullptr);
    EXPECT_FLOAT_EQ(tools->GetLayout().offsetMin.x * 2 + tools->GetLayout().size.x, SceneViewOverlayLayout::ToolbarPanelWidth);
    auto* second = inner.FindByName("second");
    ASSERT_NE(second, nullptr);
    EXPECT_GT(second->GetLayout().offsetMin.y, second->GetLayout().offsetMin.x);
    layout.SetDock("adaptive", Dock::LeftToolbar, Section::After, 0);
    UI::UIElement outer(UI::UIElementType::Panel, "outer");
    canvas.Build(outer, {0, 0, 400, 44});
    auto* scroll = dynamic_cast<UI::ScrollView*>(outer.FindByName("editor-overlay/container/2:1"));
    ASSERT_NE(scroll, nullptr);
    EXPECT_FLOAT_EQ(scroll->GetContentExtent().y, 63);
    EXPECT_FLOAT_EQ(scroll->GetLayout().size.y, 42);
    EXPECT_FLOAT_EQ(scroll->GetScrollOffset().y, 21);
    EXPECT_NE(outer.FindByName("second"), nullptr);
    scroll->SetOffset({0, 0});
    EXPECT_FLOAT_EQ(layout.GetToolbarScrollOffset(Dock::LeftToolbar, Section::After), 21);
}

TEST(OverlayReflectionTests, ToolbarScrollViewsShareTheStripAndRestoreBothEnds)
{
    using namespace Editor;
    constexpr auto dock = SceneViewOverlayDock::TopToolbar;
    constexpr auto after = SceneViewOverlaySection::After;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("a", "A", "A", true, 0)));
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("b", "B", "B", true, 1)));
    layout.Ensure("b", dock, {}).section = after;
    UI::UIElement root(UI::UIElementType::Panel, "root");
    constexpr Maths::Rect viewport{90, 50, 256, 240};
    canvas.Build(root, viewport);
    auto* left = dynamic_cast<UI::ScrollView*>(root.FindByName("editor-overlay/container/0:0"));
    auto* right = dynamic_cast<UI::ScrollView*>(root.FindByName("editor-overlay/container/0:1"));
    ASSERT_NE(left, nullptr);
    ASSERT_NE(right, nullptr);
    EXPECT_FLOAT_EQ(left->GetLayout().size.x, 128);
    EXPECT_FLOAT_EQ(right->GetLayout().size.x, 128);
    EXPECT_FLOAT_EQ(right->GetContentExtent().x, 160);
    EXPECT_FLOAT_EQ(left->GetScrollOffset().x, 0);
    EXPECT_FLOAT_EQ(right->GetScrollOffset().x, 32);
    right->SetOffset({10, 0});
    EXPECT_FLOAT_EQ(layout.GetToolbarScrollOffset(dock, after), 22);
    UI::UIElement rebuilt(UI::UIElementType::Panel, "rebuilt");
    canvas.Build(rebuilt, viewport);
    auto* restored = rebuilt.FindByName("editor-overlay/container/0:1");
    ASSERT_NE(restored, nullptr);
    EXPECT_FLOAT_EQ(restored->GetScrollOffset().x, 10);
}

TEST(OverlayReflectionTests, FloatingContextMenuChangesLayoutAndEscapeCancelsDrag)
{
    using namespace Editor;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<AdaptiveToolbar>()));
    layout.SetDock("adaptive", SceneViewOverlayDock::Floating, SceneViewOverlaySection::Before, 0);
    constexpr Maths::Rect viewport{0, 0, 800, 600};
    UI::UIElement root(UI::UIElementType::Panel, "root");
    canvas.Build(root, viewport);
    auto* grip = root.FindByName("editor-overlay/adaptive/grip");
    ASSERT_NE(grip, nullptr);
    SendOverlayEvent(*grip, UI::UIEventType::PointerDown, {10, 10});
    SendOverlayEvent(*grip, UI::UIEventType::PointerMove, {450, 350});
    ASSERT_TRUE(canvas.DismissTransient());
    EXPECT_FALSE(layout.IsDragging());
    EXPECT_FLOAT_EQ(layout.Find("adaptive")->floatingRect.x, 8);
    SendOverlayEvent(*grip, UI::UIEventType::ContextMenu, {21, 21});
    UI::UIElement menuRoot(UI::UIElementType::Panel, "menu-root");
    canvas.Build(menuRoot, viewport);
    auto* menu = menuRoot.FindByName("editor-overlay/adaptive/menu");
    ASSERT_NE(menu, nullptr);
    UI::Button* horizontal = nullptr;
    for (const auto& child : menu->GetChildren())
    {
        auto* row = dynamic_cast<UI::Button*>(child.get());
        if (row && row->GetText() == "Horizontal")
            horizontal = row;
    }
    ASSERT_NE(horizontal, nullptr);
    SendOverlayEvent(*horizontal, UI::UIEventType::Click, {});
    EXPECT_EQ(layout.Find("adaptive")->layout, SceneViewOverlayLayoutMode::HorizontalToolbar);
    EXPECT_FALSE(canvas.HasActiveInteraction());
}

TEST(OverlayReflectionTests, LauncherOpensPanelAndCanBeDraggedOutWithoutReopening)
{
    using namespace Editor;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("camera", "Camera", "C", true, 0, false, SceneViewOverlayDock::LeftToolbar, Maths::Vector2{240, 180})));
    constexpr Maths::Rect viewport{0, 0, 800, 600};
    UI::UIElement root(UI::UIElementType::Panel, "root");
    canvas.Build(root, viewport);
    auto* launcher = root.FindByName("editor-overlay/camera/launcher");
    ASSERT_NE(launcher, nullptr);
    SendOverlayEvent(*launcher, UI::UIEventType::Click, {10, 10});
    ASSERT_TRUE(canvas.IsPopupOpen("camera"));
    UI::UIElement popup(UI::UIElementType::Panel, "popup");
    canvas.Build(popup, viewport);
    ASSERT_NE(popup.FindByName("editor-overlay/camera/modal"), nullptr);
    ASSERT_TRUE(canvas.DismissTransient());
    SendOverlayEvent(*launcher, UI::UIEventType::PointerDown, {10, 10});
    SendOverlayEvent(*launcher, UI::UIEventType::PointerMove, {400, 300});
    ASSERT_TRUE(layout.IsDragging());
    UI::UIElement during(UI::UIElementType::Panel, "drag");
    canvas.Build(during, viewport);
    auto* captured = during.FindByName("editor-overlay/camera/launcher");
    ASSERT_NE(captured, nullptr);
    SendOverlayEvent(*captured, UI::UIEventType::PointerUp, {400, 300});
    SendOverlayEvent(*captured, UI::UIEventType::Click, {400, 300});
    EXPECT_FALSE(canvas.IsPopupOpen("camera"));
    EXPECT_EQ(layout.Find("camera")->dock, SceneViewOverlayDock::Floating);
    EXPECT_TRUE(canvas.IsExpanded("camera"));
    EXPECT_FLOAT_EQ(layout.ResolveSize("camera", {240, 180}).x, 240);
}

TEST(OverlayReflectionTests, DeclaredOverlayTypesExposeAttributeAndDefaultConstructor)
{
    const auto overlay = NLS::meta::Type::GetFromName("NLS::Editor::Overlay");
    ASSERT_TRUE(overlay.IsValid());

    const auto orientation = NLS::meta::Type::GetFromName("NLS::Editor::OrientationGizmoOverlay");
    ASSERT_TRUE(orientation.IsValid());
    const auto* attribute = orientation.GetMeta().GetProperty<NLS::meta::OverlayAttribute>();
    ASSERT_NE(attribute, nullptr);
    EXPECT_EQ(attribute->Id(), "Orientation");
    EXPECT_EQ(attribute->DisplayName(), "Orientation");
    EXPECT_EQ(attribute->DefaultDockZone(), 5);     // DockZone.RightColumn
    EXPECT_EQ(attribute->DefaultDockPosition(), 0); // DockPosition.Top
    EXPECT_EQ(attribute->DefaultLayout(), 4);       // Layout.Panel
    EXPECT_EQ(attribute->Priority(), 12);           // OverlayPriority.Orientation
    EXPECT_EQ(attribute->Group(), "--builtin-group");

    // The reflection-driven canvas constructs through these two generic facilities.
    ASSERT_TRUE(orientation.GetDynamicConstructor().IsValid());
    EXPECT_TRUE(orientation.GetReflectedBaseType() == overlay);

    const auto camera = NLS::meta::Type::GetFromName("NLS::Editor::CameraPreviewOverlay");
    ASSERT_TRUE(camera.IsValid());
    const auto* cameraAttribute = camera.GetMeta().GetProperty<NLS::meta::OverlayAttribute>();
    ASSERT_NE(cameraAttribute, nullptr);
    EXPECT_EQ(cameraAttribute->Id(), "camera-preview");
    EXPECT_EQ(cameraAttribute->DisplayName(), "Cameras");
    EXPECT_FLOAT_EQ(cameraAttribute->DefaultWidth(), 250.0f);
    EXPECT_FLOAT_EQ(cameraAttribute->DefaultHeight(), 180.0f);
    EXPECT_EQ(cameraAttribute->DefaultDockZone(), 5);     // DockZone.RightColumn
    EXPECT_EQ(cameraAttribute->DefaultDockPosition(), 1); // DockPosition.Bottom
    EXPECT_EQ(cameraAttribute->Priority(), 13);           // OverlayPriority.Cameras
    ASSERT_TRUE(camera.GetDynamicConstructor().IsValid());
    EXPECT_TRUE(camera.GetReflectedBaseType() == overlay);

    const auto toolbar = NLS::meta::Type::GetFromName("NLS::Editor::SceneViewToolBarOverlay");
    ASSERT_TRUE(toolbar.IsValid());
    const auto* toolbarAttribute = toolbar.GetMeta().GetProperty<NLS::meta::OverlayAttribute>();
    ASSERT_NE(toolbarAttribute, nullptr);
    EXPECT_EQ(toolbarAttribute->Id(), "scene-view-toolbar");
    EXPECT_EQ(toolbarAttribute->DefaultDockZone(), 2);     // DockZone.TopToolbar
    EXPECT_EQ(toolbarAttribute->DefaultDockPosition(), 1); // DockPosition.Bottom
    EXPECT_EQ(toolbarAttribute->Priority(), 6);            // OverlayPriority.ViewOptions
    ASSERT_TRUE(toolbar.GetDynamicConstructor().IsValid());
    EXPECT_TRUE(toolbar.GetReflectedBaseType() == overlay);

    const auto transform = NLS::meta::Type::GetFromName("NLS::Editor::TransformToolsOverlay");
    ASSERT_TRUE(transform.IsValid());
    const auto* transformAttribute = transform.GetMeta().GetProperty<NLS::meta::OverlayAttribute>();
    ASSERT_NE(transformAttribute, nullptr);
    EXPECT_EQ(transformAttribute->Id(), "scene-transform-toolbar");
    EXPECT_EQ(transformAttribute->DefaultDockZone(), 4);
    EXPECT_EQ(transformAttribute->DefaultLayout(), 4);
    EXPECT_EQ(transformAttribute->Priority(), 0);        // OverlayPriority.Tools
    ASSERT_TRUE(transform.GetDynamicConstructor().IsValid());
    EXPECT_TRUE(transform.GetReflectedBaseType() == overlay);

    const auto settings = NLS::meta::Type::GetFromName("NLS::Editor::ToolSettingsOverlay");
    ASSERT_TRUE(settings.IsValid());
    const auto* settingsAttribute = settings.GetMeta().GetProperty<NLS::meta::OverlayAttribute>();
    ASSERT_NE(settingsAttribute, nullptr);
    EXPECT_EQ(settingsAttribute->Id(), "Tool Settings");
    EXPECT_FLOAT_EQ(settingsAttribute->DefaultWidth(), 59);
    EXPECT_FLOAT_EQ(settingsAttribute->DefaultHeight(), 22);
    EXPECT_EQ(settingsAttribute->DefaultDockZone(), 2);
    EXPECT_EQ(settingsAttribute->DefaultDockPosition(), 0);
    EXPECT_EQ(settingsAttribute->DefaultDockIndex(), 0);
    EXPECT_EQ(settingsAttribute->DefaultLayout(), 1);
    EXPECT_EQ(settingsAttribute->Priority(), 2);
    EXPECT_TRUE(settings.GetDynamicConstructor().IsValid());
    EXPECT_TRUE(settings.GetReflectedBaseType() == overlay);

    const auto drawModes = NLS::meta::Type::GetFromName("NLS::Editor::DrawModesOverlay");
    ASSERT_TRUE(drawModes.IsValid());
    const auto* drawModesAttribute = drawModes.GetMeta().GetProperty<NLS::meta::OverlayAttribute>();
    ASSERT_NE(drawModesAttribute, nullptr);
    EXPECT_EQ(drawModesAttribute->Id(), "scene-view-camera-mode-toolbar");
    EXPECT_EQ(drawModesAttribute->DefaultDockZone(), 2);     // DockZone.TopToolbar
    EXPECT_EQ(drawModesAttribute->DefaultDockPosition(), 1); // DockPosition.Bottom
    EXPECT_EQ(drawModesAttribute->DefaultDockIndex(), 1);
    EXPECT_EQ(drawModesAttribute->Priority(), 5); // OverlayPriority.DrawModes
    EXPECT_TRUE(drawModesAttribute->DefaultDisplay());
    ASSERT_TRUE(drawModes.GetDynamicConstructor().IsValid());
    EXPECT_TRUE(drawModes.GetReflectedBaseType() == overlay);

    const auto gridSnap = NLS::meta::Type::GetFromName("NLS::Editor::GridAndSnapOverlay");
    ASSERT_TRUE(gridSnap.IsValid());
    const auto* gridSnapAttribute = gridSnap.GetMeta().GetProperty<NLS::meta::OverlayAttribute>();
    ASSERT_NE(gridSnapAttribute, nullptr);
    EXPECT_EQ(gridSnapAttribute->Id(), "scene-grid-and-snap-toolbar");
    EXPECT_EQ(gridSnapAttribute->DefaultDockZone(), 2);     // DockZone.TopToolbar
    EXPECT_EQ(gridSnapAttribute->DefaultDockPosition(), 0); // DockPosition.Top
    EXPECT_EQ(gridSnapAttribute->DefaultDockIndex(), 1);
    EXPECT_EQ(gridSnapAttribute->Priority(), 3); // OverlayPriority.GridAndSnap
    ASSERT_TRUE(gridSnap.GetDynamicConstructor().IsValid());
    EXPECT_TRUE(gridSnap.GetReflectedBaseType() == overlay);

    const auto search = NLS::meta::Type::GetFromName("NLS::Editor::SearchOverlay");
    ASSERT_TRUE(search.IsValid());
    const auto* searchAttribute = search.GetMeta().GetProperty<NLS::meta::OverlayAttribute>();
    ASSERT_NE(searchAttribute, nullptr);
    EXPECT_EQ(searchAttribute->Id(), "scene-view-search-toolbar");
    EXPECT_EQ(searchAttribute->DefaultDockZone(), 2);     // DockZone.TopToolbar
    EXPECT_EQ(searchAttribute->DefaultDockPosition(), 1); // DockPosition.Bottom
    EXPECT_EQ(searchAttribute->DefaultDockIndex(), 2);
    EXPECT_EQ(searchAttribute->Priority(), 11); // OverlayPriority.Search
    EXPECT_FALSE(searchAttribute->DefaultDisplay());
    ASSERT_TRUE(search.GetDynamicConstructor().IsValid());
    EXPECT_TRUE(search.GetReflectedBaseType() == overlay);

    const auto menu = NLS::meta::Type::GetFromName("NLS::Editor::OverlayMenuOverlay");
    ASSERT_TRUE(menu.IsValid());
    const auto* menuAttribute = menu.GetMeta().GetProperty<NLS::meta::OverlayAttribute>();
    ASSERT_NE(menuAttribute, nullptr);
    EXPECT_EQ(menuAttribute->Id(), "Overlays/OverlayMenu");
    EXPECT_EQ(menuAttribute->UssName(), "overlay-menu");
    EXPECT_EQ(menuAttribute->DefaultDockZone(), 4);     // DockZone.LeftColumn
    EXPECT_EQ(menuAttribute->DefaultDockPosition(), 1); // DockPosition.Bottom
    EXPECT_EQ(menuAttribute->DefaultLayout(), 1);       // Layout.HorizontalToolbar
    EXPECT_EQ(menuAttribute->Priority(), -100000);      // OverlayPriority.Default
    ASSERT_TRUE(menu.GetDynamicConstructor().IsValid());
    EXPECT_TRUE(menu.GetReflectedBaseType() == overlay);
}

TEST(OverlayReflectionTests, MenuEntriesExcludeTheMenuAndSortByPriority)
{
    NLS::Editor::SceneViewOverlayLayout layout;
    NLS::UI::Panel window;
    NLS::Editor::OverlayCanvas canvas(layout);
    canvas.Attach(window);

    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("view-tools", "View Options", "View", true, 6, false, NLS::Editor::SceneViewOverlayDock::TopToolbar, NLS::Maths::Vector2{160.0f, 32.0f}, "editor.icon.toolbar.view")));
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("menu", "Overlay Menu", "Overlays", false, -100000)));
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("transform-tools", "Transform Tools", "Tools", true, 0)));

    const auto entries = canvas.GetMenuEntries();
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0].id, "transform-tools");
    EXPECT_EQ(entries[0].label, "Tools");
    EXPECT_EQ(entries[1].id, "view-tools");
    EXPECT_EQ(entries[1].icon, "editor.icon.toolbar.view");
    EXPECT_TRUE(entries[0].visible);

    canvas.SetVisible("view-tools", false);
    const auto hidden = canvas.GetMenuEntries();
    ASSERT_EQ(hidden.size(), 2u);
    EXPECT_FALSE(hidden[1].visible);
}

TEST(OverlayReflectionTests, CatalogHoverHighlightsOnlyTheMatchingOverlay)
{
    NLS::Editor::SceneViewOverlayLayout layout;
    NLS::UI::Panel window;
    NLS::Editor::OverlayCanvas canvas(layout);
    canvas.Attach(window);

    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>(
        "hover-target", "Hover Target", "Hover", true, 0, false, NLS::Editor::SceneViewOverlayDock::TopToolbar, NLS::Maths::Vector2{160.0f, 32.0f}, std::string{}, "--builtin-group")));
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>(
        "hover-target-2", "Hover Target 2", "Hover 2", true, 1, false, NLS::Editor::SceneViewOverlayDock::TopToolbar, NLS::Maths::Vector2{160.0f, 32.0f}, std::string{}, "--builtin-group")));
    canvas.OpenCatalogMenu({4.0f, 4.0f});

    NLS::UI::UIElement root(NLS::UI::UIElementType::Panel, "root");
    NLS::UI::UILayoutParams rootLayout;
    rootLayout.mode = NLS::UI::UILayoutMode::Absolute;
    rootLayout.size = {800.0f, 600.0f};
    root.SetLayout(rootLayout);
    canvas.Build(root, {0.0f, 0.0f, 800.0f, 600.0f});

    auto* frame = root.FindByName("editor-overlay/hover-target/frame");
    auto* secondFrame = root.FindByName("editor-overlay/hover-target-2/frame");
    ASSERT_NE(frame, nullptr);
    ASSERT_NE(secondFrame, nullptr);
    EXPECT_FALSE(frame->HasClass("editor-overlay-highlight"));
    EXPECT_FALSE(secondFrame->HasClass("editor-overlay-highlight"));

    auto* row = root.FindByName("editor-overlay/overlay-catalog/menu/group-0/row-0");
    ASSERT_NE(row, nullptr);

    NLS::UI::UIEvent enter;
    enter.type = NLS::UI::UIEventType::HoverEnter;
    enter.target = row;
    enter.currentTarget = row;
    row->InvokeEventListeners(enter, false);
    EXPECT_TRUE(frame->HasClass("editor-overlay-highlight"));
    EXPECT_FALSE(secondFrame->HasClass("editor-overlay-highlight"));

    NLS::UI::UIEvent leave;
    leave.type = NLS::UI::UIEventType::HoverLeave;
    leave.target = row;
    leave.currentTarget = row;
    row->InvokeEventListeners(leave, false);
    EXPECT_FALSE(frame->HasClass("editor-overlay-highlight"));

    auto* header = root.FindByName("editor-overlay/overlay-catalog/menu/group-0/header");
    ASSERT_NE(header, nullptr);
    auto* foldout = dynamic_cast<NLS::UI::Foldout*>(header);
    ASSERT_NE(foldout, nullptr);
    ASSERT_TRUE(foldout->IsExpanded());

    NLS::UI::UIEvent groupEnter;
    groupEnter.type = NLS::UI::UIEventType::HoverEnter;
    groupEnter.target = header;
    groupEnter.currentTarget = header;
    header->InvokeEventListeners(groupEnter, false);
    EXPECT_TRUE(frame->HasClass("editor-overlay-highlight"));
    EXPECT_TRUE(secondFrame->HasClass("editor-overlay-highlight"));

    NLS::UI::UIEvent groupLeave;
    groupLeave.type = NLS::UI::UIEventType::HoverLeave;
    groupLeave.target = header;
    groupLeave.currentTarget = header;
    header->InvokeEventListeners(groupLeave, false);
    EXPECT_FALSE(frame->HasClass("editor-overlay-highlight"));
    EXPECT_FALSE(secondFrame->HasClass("editor-overlay-highlight"));

    // The group header is a native Foldout: collapsing it must update the catalog state and
    // stop the group's rows from being built on the next pass.
    NLS::UI::UIEvent collapse;
    collapse.type = NLS::UI::UIEventType::Click;
    collapse.phase = NLS::UI::UIEventPhase::Target;
    collapse.target = header;
    collapse.currentTarget = header;
    header->PerformDefaultAction(collapse);
    EXPECT_FALSE(foldout->IsExpanded());

    NLS::UI::UIElement collapsedRoot(NLS::UI::UIElementType::Panel, "collapsed-root");
    collapsedRoot.SetLayout(rootLayout);
    canvas.Build(collapsedRoot, {0.0f, 0.0f, 800.0f, 600.0f});
    EXPECT_EQ(collapsedRoot.FindByName("editor-overlay/overlay-catalog/menu/group-0/row-0"), nullptr);
}

TEST(OverlayReflectionTests, CatalogGroupStateHooksLoadAndSave)
{
    NLS::Editor::SceneViewOverlayLayout layout;
    NLS::UI::Panel window;
    NLS::Editor::OverlayCanvas canvas(layout);
    canvas.Attach(window);

    NLS::Editor::OverlayCatalogGroupState loaded;
    // The legacy title is what older layout files stored for the built-in group.
    const std::string legacyBuiltInTitle = std::string("Uni") + "ty";
    loaded[legacyBuiltInTitle] = false;
    loaded["Animation"] = true;
    std::optional<NLS::Editor::OverlayCatalogGroupState> saved;
    canvas.SetMenuStateHooks({.load = [&loaded]
                              { return loaded; },
                              .save = [&saved](const NLS::Editor::OverlayCatalogGroupState& state)
                              { saved = state; }});

    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>(
        "state-target", "State Target", "State", true, 0, false, NLS::Editor::SceneViewOverlayDock::TopToolbar, NLS::Maths::Vector2{160.0f, 32.0f}, std::string{}, "--builtin-group")));
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>(
        "animation", "Animation Tools", "", true, 1, false, NLS::Editor::SceneViewOverlayDock::TopToolbar, NLS::Maths::Vector2{120.0f, 32.0f}, std::string{}, "Animation")));
    canvas.OpenCatalogMenu({4.0f, 4.0f});

    NLS::UI::UIElement root(NLS::UI::UIElementType::Panel, "root");
    NLS::UI::UILayoutParams rootLayout;
    rootLayout.mode = NLS::UI::UILayoutMode::Absolute;
    rootLayout.size = {800.0f, 600.0f};
    root.SetLayout(rootLayout);
    canvas.Build(root, {0.0f, 0.0f, 800.0f, 600.0f});

    auto* header = root.FindByName("editor-overlay/overlay-catalog/menu/group-0/header");
    ASSERT_NE(header, nullptr);
    auto* foldout = dynamic_cast<NLS::UI::Foldout*>(header);
    ASSERT_NE(foldout, nullptr);
    EXPECT_EQ(foldout->GetText(), "Built-in");
    EXPECT_FALSE(foldout->IsExpanded());
    const auto* custom = dynamic_cast<NLS::UI::Foldout*>(root.FindByName("editor-overlay/overlay-catalog/menu/group-1/header"));
    ASSERT_NE(custom, nullptr);
    EXPECT_EQ(custom->GetText(), "Animation");
    EXPECT_TRUE(custom->IsExpanded());
    EXPECT_EQ(root.FindByName("editor-overlay/overlay-catalog/menu/group-0/row-0"), nullptr);

    NLS::UI::UIEvent expand;
    expand.type = NLS::UI::UIEventType::Click;
    expand.phase = NLS::UI::UIEventPhase::Target;
    expand.target = header;
    expand.currentTarget = header;
    header->PerformDefaultAction(expand);
    ASSERT_TRUE(saved.has_value());
    EXPECT_FALSE(saved->contains(legacyBuiltInTitle));
    ASSERT_TRUE(saved->contains("--builtin-group"));
    EXPECT_TRUE(saved->at("--builtin-group"));
    EXPECT_TRUE(saved->at("Animation"));

    NLS::UI::UIElement expandedRoot(NLS::UI::UIElementType::Panel, "expanded-root");
    expandedRoot.SetLayout(rootLayout);
    canvas.Build(expandedRoot, {0.0f, 0.0f, 800.0f, 600.0f});
    EXPECT_NE(expandedRoot.FindByName("editor-overlay/overlay-catalog/menu/group-0/row-0"), nullptr);
}

TEST(OverlayReflectionTests, EnableOverlaysSwitchIsCanvasOwned)
{
    NLS::Editor::SceneViewOverlayLayout layout;
    NLS::UI::Panel window;
    NLS::Editor::OverlayCanvas canvas(layout);
    canvas.Attach(window);

    EXPECT_TRUE(canvas.AreOverlaysEnabled());
    canvas.SetOverlaysEnabled(false);
    EXPECT_FALSE(canvas.AreOverlaysEnabled());
    EXPECT_FALSE(layout.OverlaysEnabled());
    canvas.SetOverlaysEnabled(true);
    EXPECT_TRUE(layout.OverlaysEnabled());
}

TEST(OverlayReflectionTests, TransientOverlaysPopupInsteadOfDocking)
{
    NLS::Editor::SceneViewOverlayLayout layout;
    NLS::UI::Panel window;
    NLS::Editor::OverlayCanvas canvas(layout);
    canvas.Attach(window);

    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>(
        "help-popup", "Help", "Help", true, 0, true)));
    const auto entries = canvas.GetMenuEntries();
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_TRUE(entries[0].transient);

    EXPECT_TRUE(canvas.ShowPopup("help-popup", {10.0f, 10.0f}));
    EXPECT_TRUE(canvas.IsPopupOpen("help-popup"));
    UI::UIElement popupRoot(UI::UIElementType::Panel, "popup-root");
    canvas.Build(popupRoot, {0, 0, 800, 600});
    EXPECT_NE(popupRoot.FindByName("editor-overlay/help-popup/modal"), nullptr);
    EXPECT_TRUE(canvas.IsPopupOpen("help-popup"));
    canvas.ClosePopup();
    EXPECT_FALSE(canvas.IsPopupOpen("help-popup"));
}

TEST(OverlayReflectionTests, DynamicPanelOriginCancelsAndTheReleasePointResizesTheScene)
{
    using namespace Editor;
    using Dock = SceneViewOverlayDock;
    using Event = UI::UIEventType;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("panel", "Panel", "P", true, 0, false, Dock::LeftDynamicPanel, Maths::Vector2{200, 150}, std::string{}, std::string{}, 24.0f)));
    constexpr Maths::Rect viewport{100, 60, 1000, 600};
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).width, 1000);
    layout.SetDynamicPanelsDisplace(true);
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).x, 300);
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).width, 800);
    UI::UIElement root(UI::UIElementType::Panel, "scene");
    canvas.Build(root, viewport);
    auto* grip = root.FindByName("editor-overlay/panel/grip");
    ASSERT_NE(grip, nullptr);
    SendOverlayEvent(*grip, Event::PointerDown, {118, 102});
    ASSERT_TRUE(layout.IsDragging());
    SendOverlayEvent(*grip, Event::PointerMove, {150, 115});
    SendOverlayEvent(*grip, Event::PointerUp, {150, 115});
    EXPECT_EQ(layout.Find("panel")->dock, Dock::LeftDynamicPanel);
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).width, 800);
    SendOverlayEvent(*grip, Event::PointerDown, {118, 102});
    SendOverlayEvent(*grip, Event::PointerMove, {390, 200});
    ASSERT_TRUE(layout.IsDragging());
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).width, 1000);
    UI::UIElement moving(UI::UIElementType::Panel, "moving");
    canvas.Build(moving, viewport);
    EXPECT_EQ(moving.FindByName("editor-overlay/drop-preview/indicator"), nullptr);
    EXPECT_EQ(moving.FindByName("editor-overlay/drop-preview/active"), nullptr);
    EXPECT_NE(moving.FindByName("editor-overlay/drop-preview/origin"), nullptr);
    for (int i = 0; i < 9; ++i)
    {
        auto* hint = moving.FindByName("editor-overlay/drop-preview/region-" + std::to_string(i));
        ASSERT_NE(hint, nullptr);
        EXPECT_EQ(hint->GetPickingMode(), UI::UIPickingMode::Ignore);
        EXPECT_FALSE(hint->IsFocusable());
    }
    auto* captured = moving.FindByName("editor-overlay/panel/grip");
    ASSERT_NE(captured, nullptr);
    SendOverlayEvent(*captured, Event::PointerUp, {390, 200});
    ASSERT_EQ(layout.Find("panel")->dock, Dock::Floating);
    const float grabOffset = 118.0f - viewport.x;
    EXPECT_FLOAT_EQ(layout.Find("panel")->floatingRect.x + grabOffset, 390.0f);

    UI::UIElement floating(UI::UIElementType::Panel, "floating");
    canvas.Build(floating, viewport);
    grip = floating.FindByName("editor-overlay/panel/grip");
    ASSERT_NE(grip, nullptr);
    SendOverlayEvent(*grip, Event::PointerDown, {390, 200});
    SendOverlayEvent(*grip, Event::PointerMove, {115, 360});
    UI::UIElement preview(UI::UIElementType::Panel, "preview");
    canvas.Build(preview, viewport);
    EXPECT_EQ(preview.FindByName("editor-overlay/drop-preview/indicator"), nullptr);
    auto* active = preview.FindByName("editor-overlay/drop-preview/active");
    ASSERT_NE(active, nullptr);
    EXPECT_FLOAT_EQ(active->GetLayout().offsetMin.x, viewport.x + 10);
    EXPECT_FLOAT_EQ(active->GetLayout().size.x, 20);
    EXPECT_EQ(active->GetPickingMode(), UI::UIPickingMode::Ignore);
    captured = preview.FindByName("editor-overlay/panel/grip");
    ASSERT_NE(captured, nullptr);
    SendOverlayEvent(*captured, Event::PointerUp, {1082, 360});
    EXPECT_EQ(layout.Find("panel")->dock, Dock::RightDynamicPanel);
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).x, 100);
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).width, 800);
    UI::UIElement docked(UI::UIElementType::Panel, "docked");
    canvas.Build(docked, viewport);
    EXPECT_EQ(docked.FindByName("editor-overlay/drop-preview/active"), nullptr);
    EXPECT_EQ(docked.FindByName("editor-overlay/drop-preview/region-0"), nullptr);
    auto* handle = docked.FindByName("editor-overlay/dynamic-panel-right/width-dragger");
    ASSERT_NE(handle, nullptr);
    SendOverlayEvent(*handle, Event::PointerDown, {900, 260});
    SendOverlayEvent(*handle, Event::PointerMove, {800, 260});
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).width, 700);
    SendOverlayEvent(*handle, Event::PointerCancel, {800, 260});
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).width, 800);
    SendOverlayEvent(*handle, Event::PointerDown, {900, 260});
    SendOverlayEvent(*handle, Event::PointerUp, {800, 260});
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).width, 700);
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect({100, 60, 500, 600}).width, 300);
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).width, 700);
    canvas.SetVisible("panel", false);
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(viewport).width, 1000);
}
TEST(OverlayReflectionTests, DragPreviewTracksViewportChangesAndClearsOnCancel)
{
    using namespace Editor;
    using Event = UI::UIEventType;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("panel", "Panel", "P", true, 0, false, SceneViewOverlayDock::LeftColumn, Maths::Vector2{150, 120}, std::string{}, std::string{}, 24.0f)));
    UI::UIElement initial(UI::UIElementType::Panel, "initial");
    canvas.Build(initial, {100, 60, 1000, 600});
    auto* grip = initial.FindByName("editor-overlay/panel/grip");
    ASSERT_NE(grip, nullptr);
    SendOverlayEvent(*grip, Event::PointerDown, {112, 80});
    SendOverlayEvent(*grip, Event::PointerMove, {595, 360});
    UI::UIElement moving(UI::UIElementType::Panel, "moving");
    canvas.Build(moving, {100, 60, 500, 600});
    auto* active = moving.FindByName("editor-overlay/drop-preview/active");
    ASSERT_NE(active, nullptr);
    EXPECT_FLOAT_EQ(active->GetLayout().offsetMin.x, 594);
    grip = moving.FindByName("editor-overlay/panel/grip");
    ASSERT_NE(grip, nullptr);
    SendOverlayEvent(*grip, Event::PointerCancel, {595, 360});
    UI::UIElement cancelled(UI::UIElementType::Panel, "cancelled");
    canvas.Build(cancelled, {100, 60, 500, 600});
    EXPECT_FALSE(layout.IsDragging());
    EXPECT_EQ(layout.Find("panel")->dock, SceneViewOverlayDock::LeftColumn);
    EXPECT_EQ(cancelled.FindByName("editor-overlay/drop-preview/region-0"), nullptr);
    EXPECT_EQ(cancelled.FindByName("editor-overlay/drop-preview/active"), nullptr);
    EXPECT_EQ(cancelled.FindByName("editor-overlay/drop-preview/indicator"), nullptr);
}

TEST(OverlayReflectionTests, ColumnOriginReleasesOnExitAndTheToolbarTemporarilyCollapsesAPanel)
{
    using namespace Editor;
    using Dock = SceneViewOverlayDock;
    using Event = UI::UIEventType;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("panel", "Panel", "P", true, 0, false, Dock::RightColumn, Maths::Vector2{150, 120}, std::string{}, std::string{}, 24.0f)));
    constexpr Maths::Rect view{100, 60, 1000, 600};
    UI::UIElement initial(UI::UIElementType::Panel, "initial");
    canvas.Build(initial, view);
    auto* grip = initial.FindByName("editor-overlay/panel/grip");
    ASSERT_NE(grip, nullptr);
    SendOverlayEvent(*grip, Event::PointerDown, {960, 80});
    EXPECT_TRUE(layout.IsDragging());
    UI::UIElement pressed(UI::UIElementType::Panel, "pressed");
    canvas.Build(pressed, view);
    ASSERT_NE(pressed.FindByName("editor-overlay/drop-preview/origin"), nullptr);
    SendOverlayEvent(*grip, Event::PointerMove, {560, 200});
    UI::UIElement moving(UI::UIElementType::Panel, "moving");
    canvas.Build(moving, view);
    EXPECT_EQ(moving.FindByName("editor-overlay/drop-preview/origin"), nullptr);
    grip = moving.FindByName("editor-overlay/panel/grip");
    ASSERT_NE(grip, nullptr);
    SendOverlayEvent(*grip, Event::PointerMove, {600, 62});
    EXPECT_TRUE(layout.IsCollapsed("panel"));
    EXPECT_FALSE(layout.Find("panel")->collapsed);
    UI::UIElement collapsed(UI::UIElementType::Panel, "collapsed");
    canvas.Build(collapsed, view);
    auto* captured = collapsed.FindByName("editor-overlay/panel/grip");
    ASSERT_NE(captured, nullptr);
    EXPECT_NE(collapsed.FindByName("editor-overlay/panel/launcher"), nullptr);
    SendOverlayEvent(*captured, Event::PointerMove, {600, 360});
    EXPECT_FALSE(layout.IsCollapsed("panel"));
    SendOverlayEvent(*captured, Event::PointerUp, {600, 10});
    EXPECT_EQ(layout.Find("panel")->dock, Dock::TopToolbar);
    EXPECT_TRUE(layout.IsCollapsed("panel"));
}

TEST(OverlayReflectionTests, RouterKeepsCaptureAcrossPanelAndLauncherRebuilds)
{
    using namespace Editor;
    using Dock = SceneViewOverlayDock;
    using Event = UI::UIEventType;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("panel", "Panel", "P", true, 0, false, Dock::LeftColumn, Maths::Vector2{150, 120}, std::string{}, std::string{}, 24.0f)));
    UI::VisualPanel panel;
    panel.SetSettings({900, 600, 1.0f, 0u});
    panel.SetStyleSheet(GetEditorNSSTheme());
    UI::UIInputRouter router;
    const auto rebuild = [&]
    {
        auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene");
        UI::UILayoutParams bounds;
        bounds.mode = UI::UILayoutMode::Absolute;
        bounds.size = {900, 600};
        root->SetLayout(bounds);
        root->SetInteractive(true);
        canvas.Build(*root, {0, 0, 900, 600});
        panel.SetRoot(std::move(root), true);
        UI::UIDrawSnapshot snapshot;
        (void)panel.BuildFrame(snapshot);
        router.SetRoot(panel.GetRoot());
    };
    rebuild();
    ASSERT_EQ(router.HitTest({12, 18}), panel.GetRoot()->FindByName("editor-overlay/panel/grip"));
    router.DispatchPointer(Event::PointerDown, {12, 18});
    ASSERT_TRUE(router.HasPointerCapture());
    rebuild();
    ASSERT_TRUE(router.HasPointerCapture());
    router.DispatchPointer(Event::PointerMove, {420, 2});
    rebuild();
    ASSERT_TRUE(layout.IsCollapsed("panel"));
    ASSERT_TRUE(router.HasPointerCapture());
    ASSERT_NE(panel.GetRoot()->FindByName("editor-overlay/drop-preview/active"), nullptr);
    router.DispatchPointer(Event::PointerUp, {420, 2});
    EXPECT_FALSE(router.HasPointerCapture());
    EXPECT_EQ(layout.Find("panel")->dock, Dock::TopToolbar);
    rebuild();
    ASSERT_EQ(router.HitTest({18, 18}), panel.GetRoot()->FindByName("editor-overlay/panel/launcher"));
    router.DispatchPointer(Event::PointerDown, {18, 18});
    ASSERT_TRUE(router.HasPointerCapture());
    router.DispatchPointer(Event::PointerMove, {420, 280});
    rebuild();
    EXPECT_FALSE(layout.IsCollapsed("panel"));
    ASSERT_TRUE(router.HasPointerCapture());
    router.DispatchPointer(Event::PointerUp, {420, 280});
    EXPECT_FALSE(layout.IsDragging());
    EXPECT_FALSE(router.HasPointerCapture());
    EXPECT_EQ(layout.Find("panel")->dock, Dock::Floating);
    EXPECT_FALSE(canvas.IsPopupOpen("panel"));
}

TEST(OverlayReflectionTests, EmptyCornerStartsBesideTheDynamicPanelAndShowsNoInsertionLine)
{
    using namespace Editor;
    using Dock = SceneViewOverlayDock;
    using Event = UI::UIEventType;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("side", "Side", "S", true, 0, false, Dock::LeftDynamicPanel, Maths::Vector2{200, 150})));
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("panel", "Panel", "P", true, 0, false, Dock::RightColumn, Maths::Vector2{150, 120}, std::string{}, std::string{}, 24.0f)));
    constexpr Maths::Rect view{100, 60, 1000, 600};
    UI::UIElement initial(UI::UIElementType::Panel, "initial");
    canvas.Build(initial, view);
    auto* grip = initial.FindByName("editor-overlay/panel/grip");
    ASSERT_NE(grip, nullptr);
    SendOverlayEvent(*grip, Event::PointerDown, {960, 80});
    SendOverlayEvent(*grip, Event::PointerMove, {320, 90});
    UI::UIElement moving(UI::UIElementType::Panel, "moving");
    canvas.Build(moving, view);
    auto* active = moving.FindByName("editor-overlay/drop-preview/active");
    ASSERT_NE(active, nullptr);
    EXPECT_GT(active->GetLayout().offsetMin.x, 308);
    EXPECT_EQ(moving.FindByName("editor-overlay/drop-preview/indicator"), nullptr);
    grip = moving.FindByName("editor-overlay/panel/grip");
    ASSERT_NE(grip, nullptr);
    SendOverlayEvent(*grip, Event::PointerUp, {320, 90});
    ASSERT_EQ(layout.Find("panel")->dock, Dock::LeftColumn);
    const auto actual = layout.ResolveRects(view, {{"panel", {150, 120}}, {"side", {200, 150}}}).at("panel");
    EXPECT_GT(actual.x, 308);
}
TEST(OverlayReflectionTests, SceneImageFollowsMeasuredToolbarAndPanelBeforeTheFirstBuild)
{
    using namespace Editor;
    using Dock = SceneViewOverlayDock;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<AdaptiveToolbar>()));
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>("dynamic", "Panel", "P", true, 0, false, Dock::LeftDynamicPanel, Maths::Vector2{120, 200})));
    constexpr Maths::Rect view{100, 60, 1000, 600};
    const auto overlay = canvas.ResolveContentRect(view);
    UI::UIElement initial(UI::UIElementType::Panel, "initial");
    canvas.Build(initial, view);
    const auto* tools = initial.FindByName("editor-overlay/adaptive/frame");
    ASSERT_NE(tools, nullptr);
    const float strip = tools->GetLayout().size.x + 1;
    EXPECT_FLOAT_EQ(overlay.x, view.x + strip);
    EXPECT_FLOAT_EQ(overlay.width, view.width - strip);
    layout.SetDynamicPanelsDisplace(true);
    const auto displaced = canvas.ResolveContentRect(view);
    EXPECT_FLOAT_EQ(displaced.x, overlay.x + 120);
    EXPECT_FLOAT_EQ(displaced.width, overlay.width - 120);
    UI::UIElement docked(UI::UIElementType::Panel, "docked");
    canvas.Build(docked, view);
    const auto* handle = docked.FindByName("editor-overlay/dynamic-panel-left/width-dragger");
    ASSERT_NE(handle, nullptr);
    EXPECT_FLOAT_EQ(handle->GetLayout().offsetMin.x + handle->GetLayout().size.x / 2, displaced.x);
    layout.SetDynamicPanelToolbar(Dock::LeftDynamicPanel, true);
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(view).width, overlay.width - SceneViewOverlayLayout::ToolbarPanelWidth);
    canvas.SetOverlaysEnabled(false);
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(view).width, view.width);
    canvas.SetOverlaysEnabled(true);
    canvas.SetVisible("dynamic", false);
    layout.SetDock("adaptive", Dock::TopToolbar, SceneViewOverlaySection::Before, 0);
    const auto top = canvas.ResolveContentRect(view);
    EXPECT_FLOAT_EQ(top.width, view.width);
    EXPECT_FLOAT_EQ(top.y, view.y + 27);
    EXPECT_FLOAT_EQ(top.height, view.height - 28);
    layout.SetDock("adaptive", Dock::Floating, SceneViewOverlaySection::Before, 0);
    EXPECT_FLOAT_EQ(canvas.ResolveContentRect(view).height, view.height - 2);
}
TEST(OverlayReflectionTests, PanelHeaderUsesAnArrowAndTheButtonOwnsItsHitTarget)
{
    using namespace Editor;
    using Direction = UI::DisclosureArrowDirection;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>(
        "camera", "Cameras", "C", true, 0, false, SceneViewOverlayDock::RightColumn, Maths::Vector2{200, 130}, std::string{}, std::string{}, 26.0f)));
    for (const bool folded : {false, true})
    {
        ASSERT_EQ(layout.IsFolded("camera"), folded);
        auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene");
        UI::UILayoutParams bounds;
        bounds.mode = UI::UILayoutMode::Absolute;
        bounds.size = {800, 600};
        root->SetLayout(bounds);
        canvas.Build(*root, {0, 0, 800, 600});
        UI::VisualPanel panel;
        panel.SetSettings({800, 600, 1.0f, 0u});
        panel.SetRoot(std::move(root), true);
        UI::UIDrawSnapshot snapshot;
        (void)panel.BuildFrame(snapshot);
        auto* button = panel.GetRoot()->FindByName("editor-overlay/camera/fold");
        ASSERT_NE(button, nullptr);
        EXPECT_TRUE(button->GetText().empty());
        EXPECT_EQ(button->GetAccessibilityLabel(), folded ? "Expand overlay" : "Minimize overlay");
        auto* arrow = dynamic_cast<UI::DisclosureArrow*>(button->FindByName("editor-overlay/camera/fold/arrow"));
        ASSERT_NE(arrow, nullptr);
        EXPECT_EQ(arrow->GetDirection(), folded ? Direction::Right : Direction::Down);
        const Maths::Vector2 center{630, 16};
        EXPECT_LT(button->GetLayout().offsetMin.x, 40);
        EXPECT_EQ(panel.GetRoot()->HitTest(center), button);
        SendOverlayEvent(*button, UI::UIEventType::Click, center);
    }
    EXPECT_FALSE(layout.IsFolded("camera"));
}

TEST(OverlayReflectionTests, SidePanelArrowsMirrorAndReverseWithThePanelState)
{
    using namespace Editor;
    using Dock = SceneViewOverlayDock;
    using Direction = UI::DisclosureArrowDirection;
    using State = SceneViewOverlayLayout::DynamicPanelState;
    SceneViewOverlayLayout layout;
    UI::Panel window;
    OverlayCanvas canvas(layout);
    canvas.Attach(window);
    for (auto dock : {Dock::LeftDynamicPanel, Dock::RightDynamicPanel})
    {
        const bool left = dock == Dock::LeftDynamicPanel;
        const std::string id = left ? "left" : "right";
        ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>(id, id, id, true, 0, false, dock, Maths::Vector2{180, 160})));
        for (auto state : {State::Panel, State::Toolbar, State::Minimized})
        {
            layout.SetDynamicPanelState(dock, state);
            UI::UIElement root(UI::UIElementType::Panel, "root");
            canvas.Build(root, {0, 0, 800, 600});
            const auto checkAction = [&](const char* part, bool right, size_t count)
            {
                const auto name = "editor-overlay/dynamic-" + id + "/actions/" + part;
                auto* button = root.FindByName(name);
                ASSERT_NE(button, nullptr);
                EXPECT_TRUE(button->GetText().empty());
                EXPECT_FALSE(button->GetTooltip().empty());
                EXPECT_EQ(button->GetAccessibilityLabel(), button->GetTooltip());
                ASSERT_EQ(button->GetChildren().size(), count);
                for (const auto& child : button->GetChildren())
                {
                    auto* arrow = dynamic_cast<UI::DisclosureArrow*>(child.get());
                    ASSERT_NE(arrow, nullptr);
                    EXPECT_EQ(arrow->GetDirection(), right ? Direction::Right : Direction::Left);
                }
            };
            checkAction("toolbar", left == (state != State::Panel), 1);
            checkAction("minimize", left == (state == State::Minimized), 2);
        }
    }
}

TEST(OverlayReflectionTests, DynamicPanelActionTogglesFollowOverlayActions)
{
    using NLS::Editor::SceneViewOverlayDock;
    using NLS::Editor::SceneViewOverlayLayout;
    SceneViewOverlayLayout layout;
    NLS::UI::Panel window;
    NLS::Editor::OverlayCanvas canvas(layout);
    canvas.Attach(window);
    ASSERT_TRUE(canvas.Add(std::make_unique<MenuTestOverlay>(
        "dynamic-target", "Dynamic Target", "Dyn", true, 0, false, SceneViewOverlayDock::LeftDynamicPanel, NLS::Maths::Vector2{200.0f, 180.0f})));
    const auto dock = SceneViewOverlayDock::LeftDynamicPanel;

    NLS::UI::UILayoutParams rootLayout;
    rootLayout.mode = NLS::UI::UILayoutMode::Absolute;
    rootLayout.size = {800.0f, 600.0f};
    const auto buildRoot = [&rootLayout]()
    {
        auto root = std::make_unique<NLS::UI::UIElement>(NLS::UI::UIElementType::Panel, "root");
        root->SetLayout(rootLayout);
        return root;
    };
    const auto findAction = [](NLS::UI::UIElement& root, const char* part)
    {
        return root.FindByName(std::string("editor-overlay/dynamic-left/actions/") + part);
    };
    // The router delivers Click to listeners and then runs the control's default action; a
    // test that called only the default action would skip the action strip's own handler.
    const auto click = [](NLS::UI::UIElement& element)
    {
        NLS::UI::UIEvent event;
        event.type = NLS::UI::UIEventType::Click;
        event.phase = NLS::UI::UIEventPhase::Target;
        event.target = &element;
        event.currentTarget = &element;
        element.InvokeEventListeners(event, false);
        element.PerformDefaultAction(event);
    };

    auto root = buildRoot();
    canvas.Build(*root, {0.0f, 0.0f, 800.0f, 600.0f});
    auto* toolbar = findAction(*root, "toolbar");
    ASSERT_NE(toolbar, nullptr);
    EXPECT_FALSE(toolbar->IsSelected());
    click(*toolbar);
    EXPECT_EQ(layout.GetDynamicPanelState(dock), SceneViewOverlayLayout::DynamicPanelState::Toolbar);

    root = buildRoot();
    canvas.Build(*root, {0.0f, 0.0f, 800.0f, 600.0f});
    auto* minimize = findAction(*root, "minimize");
    ASSERT_NE(minimize, nullptr);
    EXPECT_FALSE(minimize->IsSelected());
    click(*minimize);
    EXPECT_EQ(layout.GetDynamicPanelState(dock), SceneViewOverlayLayout::DynamicPanelState::Minimized);

    root = buildRoot();
    canvas.Build(*root, {0.0f, 0.0f, 800.0f, 600.0f});
    toolbar = findAction(*root, "toolbar");
    ASSERT_NE(toolbar, nullptr);
    // The toolbar toggle reads as checked while minimized; unchecking it returns to Toolbar.
    EXPECT_TRUE(toolbar->IsSelected());
    click(*toolbar);
    EXPECT_EQ(layout.GetDynamicPanelState(dock), SceneViewOverlayLayout::DynamicPanelState::Toolbar);

    root = buildRoot();
    canvas.Build(*root, {0.0f, 0.0f, 800.0f, 600.0f});
    minimize = findAction(*root, "minimize");
    ASSERT_NE(minimize, nullptr);
    click(*minimize);
    EXPECT_EQ(layout.GetDynamicPanelState(dock), SceneViewOverlayLayout::DynamicPanelState::Minimized);

    root = buildRoot();
    canvas.Build(*root, {0.0f, 0.0f, 800.0f, 600.0f});
    minimize = findAction(*root, "minimize");
    ASSERT_NE(minimize, nullptr);
    EXPECT_TRUE(minimize->IsSelected());
    click(*minimize);
    EXPECT_EQ(layout.GetDynamicPanelState(dock), SceneViewOverlayLayout::DynamicPanelState::Panel);
}
