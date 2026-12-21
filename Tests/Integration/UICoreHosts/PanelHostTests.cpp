#include "Core/PanelsManager.h"
#include "UI/EditorViewHost.h"
#include "UI/Panels/Panel.h"
#include "UI/Panels/DockLayout.h"
#include "UI/Controls/TextField.h"
#include "UI/Controls/Button.h"
#include "UI/Controls/Button.h"
#include "UI/Events/InputEventQueue.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <gtest/gtest.h>

#include <memory>

namespace NLS::Editor
{
namespace
{
class QuietPanel final : public UI::Panel
{
public:
    explicit QuietPanel(const std::string& identity, const UI::EPanelDock dock = UI::EPanelDock::Center)
        : UI::Panel(MakeSpec(identity, dock))
    {
    }

private:
    static UI::PanelSpec MakeSpec(const std::string& identity, const UI::EPanelDock dock)
    {
        UI::PanelSpec spec;
        spec.name = identity;
        spec.identity = identity;
        spec.dock = dock;
        return spec;
    }
};
}

TEST(PanelHostTests, LayoutReceivesTheSurfaceSize)
{
    PanelsManager manager;
    manager.SetSurfaceSize({ 800.0f, 600.0f });
    EXPECT_FLOAT_EQ(manager.GetDockLayout().GetWidth(), 800.0f);
    EXPECT_FLOAT_EQ(manager.GetDockLayout().GetHeight(), 600.0f);
}

TEST(PanelHostTests, AnArrangedPanelIsGivenItsRectangle)
{
    PanelsManager manager;
    auto& panel = manager.CreatePanel<QuietPanel>("centre");
    manager.SetSurfaceSize({ 800.0f, 600.0f });
    manager.ArrangePanels();

    const auto rect = manager.GetArrangedRect(panel);
    EXPECT_GT(rect.width, 0.0f);
    EXPECT_GT(rect.height, 0.0f);
}

TEST(PanelHostTests, ADisabledDockspaceLeavesTheCallersRectangleAlone)
{
    PanelsManager manager;
    auto& panel = manager.CreatePanel<QuietPanel>("floating");
    panel.SetRect({ 10.0f, 20.0f, 100.0f, 50.0f });
    manager.SetSurfaceSize({ 800.0f, 600.0f });
    manager.SetDockspace(false);
    manager.ArrangePanels();

    const auto rect = manager.GetArrangedRect(panel);
    EXPECT_FLOAT_EQ(rect.x, 10.0f);
    EXPECT_FLOAT_EQ(rect.y, 20.0f);
    EXPECT_FLOAT_EQ(rect.width, 100.0f);
    EXPECT_FLOAT_EQ(rect.height, 50.0f);
}

TEST(PanelHostTests, AClosedPanelIsNotArranged)
{
    PanelsManager manager;
    auto& panel = manager.CreatePanel<QuietPanel>("closed");
    panel.SetOpened(false);
    manager.SetSurfaceSize({ 800.0f, 600.0f });
    manager.ArrangePanels();
    EXPECT_FLOAT_EQ(manager.GetArrangedRect(panel).width, 0.0f);
}

TEST(PanelHostTests, ANewInlineEditorReceivesTextWithoutAnExtraClick)
{
    class InlineEditorPanel final : public UI::Panel
    {
    public:
        InlineEditorPanel() : UI::Panel({.name = "Inline editor"}) {}

        void OpenEditor()
        {
            m_editing = true;
            MarkContentDirty();
            RequestContentFocus(42u);
        }

        std::string value;

    protected:
        std::unique_ptr<UI::UIElement> BuildContent(float, float) override
        {
            auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "content");
            if (m_editing)
            {
                auto field = std::make_unique<UI::TextField>("inline-editor");
                field->SetIdentity(42u);
                UI::TextFieldOptions options;
                options.commitMode = UI::ETextFieldCommitMode::Continuous;
                field->Synchronize(value, options);
                field->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
                    value = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
                });
                root->AddChild(std::move(field));
            }
            return root;
        }

    private:
        bool m_editing = false;
    };

    InlineEditorPanel panel;
    panel.Focus();
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrameAt(320.0f, 200.0f, 1u, snapshot));
    panel.OpenEditor();
    snapshot.ResetGeometry();
    ASSERT_TRUE(panel.BuildFrameAt(320.0f, 200.0f, 2u, snapshot));
    EXPECT_TRUE(panel.WantsTextInput());
    UI::UIInputEvent input;
    input.type = UI::UIEventType::TextInput;
    input.device = UI::UIInputDevice::Text;
    input.text = "Renamed";
    EXPECT_TRUE(panel.DispatchAt(input));
    EXPECT_EQ(panel.value, "Renamed");
}

TEST(PanelHostTests, CapturedPointerReturnsToItsPanelAcrossDocks)
{
    class CapturePanel final : public UI::Panel
    {
    public:
        explicit CapturePanel(const std::string& name)
            : UI::Panel({.name = name, .identity = name, .showTitleStrip = false}) {}

        int moves = 0;
        int releases = 0;
        Maths::Vector2 releasePosition{};

    protected:
        std::unique_ptr<UI::UIElement> BuildContent(float, float) override
        {
            auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "content");
            root->SetIdentity(42u);
            root->SetInteractive(true);
            root->AddEventListener(UI::UIEventType::PointerDown, [](UI::UIEvent& event) {
                event.requestPointerCapture = true;
            });
            root->AddEventListener(UI::UIEventType::PointerMove, [this](UI::UIEvent&) { ++moves; });
            root->AddEventListener(UI::UIEventType::PointerUp, [this](UI::UIEvent& event) {
                ++releases;
                releasePosition = event.position;
            });
            return root;
        }
    };

    PanelsManager manager;
    manager.SetDockspace(false);
    auto& source = manager.CreatePanel<CapturePanel>("Source");
    auto& neighbour = manager.CreatePanel<CapturePanel>("Neighbour");
    source.SetRect({20.0f, 30.0f, 120.0f, 80.0f});
    neighbour.SetRect({150.0f, 30.0f, 120.0f, 80.0f});
    EditorViewHost host;
    UI::UIDrawSnapshot snapshot;
    host.Sync(manager, {300.0f, 160.0f}, 1u);
    ASSERT_TRUE(host.BuildFrame(snapshot, 1u));

    UI::UIInputEvent event;
    event.type = UI::UIEventType::PointerDown;
    event.position = {50.0f, 60.0f};
    event.pointerId = 4u;
    ASSERT_TRUE(host.Dispatch(event));
    ASSERT_TRUE(source.HasPointerCapture(4u));

    host.Sync(manager, {300.0f, 160.0f}, 2u);
    ASSERT_TRUE(host.BuildFrame(snapshot, 2u));
    event.type = UI::UIEventType::PointerMove;
    event.position = {160.0f, 60.0f};
    ASSERT_TRUE(host.Dispatch(event));
    EXPECT_EQ(source.moves, 1);
    EXPECT_EQ(neighbour.moves, 0);
    EXPECT_EQ(manager.GetRegistry().GetFocused(), &source);

    event.pointerId = 7u;
    ASSERT_TRUE(host.Dispatch(event));
    EXPECT_EQ(neighbour.moves, 1);
    EXPECT_EQ(manager.GetRegistry().GetFocused(), &source);

    event.pointerId = 4u;
    event.type = UI::UIEventType::PointerUp;
    event.position = {310.0f, 100.0f};
    ASSERT_TRUE(host.Dispatch(event));
    EXPECT_EQ(source.releases, 1);
    EXPECT_FLOAT_EQ(source.releasePosition.x, 290.0f);
    EXPECT_FLOAT_EQ(source.releasePosition.y, 70.0f);
    EXPECT_EQ(neighbour.releases, 0);
    EXPECT_FALSE(source.HasPointerCapture(4u));
}

TEST(PanelHostTests, ARegisteredPanelKeepsItsDock)
{
    PanelsManager manager;
    auto& panel = manager.CreatePanel<QuietPanel>("left", UI::EPanelDock::Left);
    manager.SetSurfaceSize({ 800.0f, 600.0f });
    manager.ArrangePanels();
    EXPECT_EQ(panel.GetDock(), UI::EPanelDock::Left);
}

// Dropping onto a panel must move the keyboard there. Without it, dropping a prefab into the Scene
// View left the Asset Browser focused, so Delete removed the source asset instead of the new object.
TEST(PanelHostTests, ThePanelUnderThePointerIsTheOneADropCanFocus)
{
    PanelsManager manager;
    manager.SetDockspace(false);
    auto& left = manager.CreatePanel<QuietPanel>("Left");
    auto& right = manager.CreatePanel<QuietPanel>("Right");
    left.SetRect({0.0f, 0.0f, 200.0f, 200.0f});
    right.SetRect({200.0f, 0.0f, 200.0f, 200.0f});
    EditorViewHost host;
    UI::UIDrawSnapshot snapshot;
    host.Sync(manager, {400.0f, 200.0f}, 1u);
    ASSERT_TRUE(host.BuildFrame(snapshot, 1u));

    left.Focus();
    ASSERT_EQ(manager.GetRegistry().GetFocused(), &left);

    Maths::Vector2 local{};
    auto* hit = host.FindPanelContentAt({300.0f, 100.0f}, local);
    ASSERT_EQ(hit, &right) << "the pointer resolves to the panel it is over";
    // The local point is inside that panel's content rect; the exact offset includes the pane's
    // tab strip and border, which this test does not pin.
    EXPECT_GE(local.x, 0.0f);
    EXPECT_LT(local.x, right.GetRect().width);
    EXPECT_GE(local.y, 0.0f);
    EXPECT_LT(local.y, right.GetRect().height);

    hit->Focus();
    EXPECT_EQ(manager.GetRegistry().GetFocused(), &right)
        << "focusing the drop target moves the keyboard to where the drop happened";
}

TEST(PanelHostTests, UncapturedUiPressOwnsPointerAndReceivesReleaseOutside)
{
    class PressPanel final : public UI::Panel
    {
    public:
        explicit PressPanel(const std::string& name)
            : UI::Panel({.name = name, .identity = name, .showTitleStrip = false}) {}
    protected:
        std::unique_ptr<UI::UIElement> BuildContent(float, float) override
        {
            auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "root");
            auto button = std::make_unique<UI::Button>("button");
            UI::UILayoutParams layout;
            layout.mode = UI::UILayoutMode::Absolute;
            layout.offsetMin = {10.0f, 10.0f};
            layout.size = {50.0f, 30.0f};
            button->SetLayout(layout);
            root->AddChild(std::move(button));
            return root;
        }
    };

    PanelsManager manager;
    manager.SetDockspace(false);
    auto& panel = manager.CreatePanel<PressPanel>("press");
    panel.SetRect({10.0f, 10.0f, 100.0f, 60.0f});
    EditorViewHost host;
    UI::UIDrawSnapshot snapshot;
    host.Sync(manager, {400.0f, 200.0f}, 1u);
    ASSERT_TRUE(host.BuildFrame(snapshot, 1u));

    UI::UIInputEvent event;
    event.type = UI::UIEventType::PointerDown;
    event.position = {25.0f, 25.0f};
    host.Dispatch(event);
    EXPECT_FALSE(panel.HasPointerCapture());
    EXPECT_TRUE(panel.HasActivePointerInteraction());
    event.type = UI::UIEventType::PointerMove;
    event.position = {350.0f, 150.0f};
    host.Dispatch(event);
    EXPECT_TRUE(panel.HasActivePointerInteraction());
    event.type = UI::UIEventType::PointerUp;
    host.Dispatch(event);
    EXPECT_FALSE(panel.HasActivePointerInteraction());
}

// The dock drag is driven through the host, not the dock in isolation: this is the path the editor
// uses for real input, and the release outside the workspace is what turns a tab into a window.
TEST(PanelHostTests, DragReleaseOutsideWorkspaceFloatsThePanel)
{
    PanelsManager manager;
    auto& first = manager.CreatePanel<QuietPanel>("First");
    auto& second = manager.CreatePanel<QuietPanel>("Second");
    manager.SetSurfaceSize({ 800.0f, 600.0f });
    EditorViewHost host;
    host.Sync(manager, { 800.0f, 600.0f }, 1u);
    auto* workspace = host.GetWorkspaceDock();
    ASSERT_NE(workspace, nullptr);
    const auto rect = workspace->GetRect();

    UI::UIInputEvent event;
    event.pointerId = 1u;
    event.type = UI::UIEventType::PointerDown;
    event.position = { rect.x + 10.0f, rect.y + 8.0f };
    ASSERT_TRUE(host.Dispatch(event));
    EXPECT_FALSE(host.IsDraggingTab());

    // Moving past the drag threshold must start the drag and produce a drop preview before release.
    // The centre of a pane is not a split target; an edge is.
    event.type = UI::UIEventType::PointerMove;
    event.position = { rect.x + 8.0f, rect.y + rect.height * 0.5f };
    ASSERT_TRUE(host.Dispatch(event));
    EXPECT_TRUE(host.IsDraggingTab());
    EXPECT_EQ(workspace->GetDragPreviewZone(), UI::DockDropZone::Left);
    EXPECT_GT(workspace->GetDragPreviewRect().width, 0.0f);

    // Move beyond the workspace's external docking band.
    event.position = {rect.x + 2.0f * rect.width, rect.y + 100.0f};
    ASSERT_TRUE(host.Dispatch(event));
    event.type = UI::UIEventType::PointerUp;
    ASSERT_TRUE(host.Dispatch(event));
    EXPECT_FALSE(host.IsDraggingTab());
    EXPECT_EQ(first.GetDock(), UI::EPanelDock::Floating);
    // The tab that was not dragged stays docked in the workspace.
    EXPECT_NE(second.GetDock(), UI::EPanelDock::Floating);
}

// A focusable row receives every key the panel is given, but it does not act on any of them. The
// host must keep reporting such a key as unconsumed, or a shortcut such as Delete never runs while
// the hierarchy or asset grid holds focus.
TEST(PanelHostTests, AFocusedRowDoesNotReportItsKeysAsConsumed)
{
    // Mirrors the Hierarchy shape: rows are focusable, and the panel root listens for keys to run
    // its own navigation but deliberately leaves Delete to the shortcut. That combination used to
    // report the key as consumed and silently block the command.
    class RowPanel final : public UI::Panel
    {
    public:
        explicit RowPanel(const std::string& name)
            : UI::Panel({.name = name, .identity = name, .showTitleStrip = false}) {}

        std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override
        {
            auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "content");
            UI::UILayoutParams rootLayout;
            rootLayout.mode = UI::UILayoutMode::Absolute;
            rootLayout.size = {width, height};
            root->SetLayout(rootLayout);
            root->AddEventListener(UI::UIEventType::KeyDown, [this](UI::UIEvent& event)
            {
                // Same contract as Hierarchy::HandleKey: act on the keys this panel owns and let
                // everything else continue to the editor's shortcuts.
                if (event.keyCode == 38u || event.keyCode == 40u)
                    event.StopPropagation();
            });
            auto row = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "row");
            UI::UILayoutParams rowLayout;
            rowLayout.mode = UI::UILayoutMode::Absolute;
            rowLayout.offsetMin = {0.0f, 0.0f};
            rowLayout.size = {width, 20.0f};
            row->SetLayout(rowLayout);
            row->SetInteractive(true);
            row->SetFocusable(true);
            root->AddChild(std::move(row));
            return root;
        }
    };

    PanelsManager manager;
    manager.SetDockspace(false);
    auto& panel = manager.CreatePanel<RowPanel>("Rows");
    panel.Focus();
    panel.SetRect({0.0f, 0.0f, 200.0f, 120.0f});
    EditorViewHost host;
    UI::UIDrawSnapshot snapshot;
    host.Sync(manager, {200.0f, 120.0f}, 1u);
    ASSERT_TRUE(host.BuildFrame(snapshot, 1u));

    UI::UIInputEvent down;
    down.type = UI::UIEventType::PointerDown;
    down.device = UI::UIInputDevice::Mouse;
    down.position = {20.0f, 8.0f};
    ASSERT_TRUE(host.Dispatch(down));
    down.type = UI::UIEventType::PointerUp;
    ASSERT_TRUE(host.Dispatch(down));

    UI::UIInputEvent key;
    key.type = UI::UIEventType::KeyDown;
    key.device = UI::UIInputDevice::Keyboard;
    key.keyCode = 127u;
    EXPECT_TRUE(host.Dispatch(key)) << "the key still reaches the panel";
    EXPECT_FALSE(host.WasLastKeyConsumed()) << "a row that did nothing with the key did not consume it";

    auto* focused = panel.GetVisualPanel() ? panel.GetVisualPanel()->GetRoot()->FindByName("row") : nullptr;
    ASSERT_NE(focused, nullptr);
    focused->AddEventListener(UI::UIEventType::KeyDown, [](UI::UIEvent& event) { event.StopPropagation(); });
    EXPECT_TRUE(host.Dispatch(key));
    EXPECT_TRUE(host.WasLastKeyConsumed()) << "a control that handled the key must report it as consumed";
}
} // namespace NLS::Editor
