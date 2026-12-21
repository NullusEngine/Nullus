#include "Panels/CurveEditorWindow.h"
#include "Panels/Inspector.h"
#include "Panels/ProjectSettingsWindow.h"
#include "Panels/ProjectSettings.h"
#include "Serialization/ProjectSettingsSerializedBackend.h"
#include "Core/PanelsManager.h"
#include "Settings/EditorSettings.h"
#include "Core/EditorStyle.h"
#include "Icons/ComponentIcons.h"
#include "Icons/Generated/IconIds.generated.h"
#include "Icons/IconPainter.h"
#include "Inspector/EditorSelectionService.h"
#include "Serialization/AccessorSerializedBackend.h"
#include "Serialization/NativeReflectionSerializedBackend.h"
#include "Serialization/SerializedObject.h"
#include "Undo/EditorUndoService.h"

#include <Components/CameraComponent.h>
#include <Components/TransformComponent.h>
#include <Core/ServiceLocator.h>
#include <GameObject.h>
#include <Scripting/ScriptComponent.h>
#include <UI/Controls/CurveEditor.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/PropertyField.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/TextField.h>
#include <UI/Controls/Toggle.h>
#include <UI/Core/VisualPanel.h>
#include <UI/Events/UIInputRouter.h>
#include <UI/Rendering/UIDrawSnapshot.h>

#include <gtest/gtest.h>

namespace NLS::Tests
{
namespace
{
using namespace NLS::Editor;

class InspectorPanelTests : public testing::Test
{
protected:
    void SetUp() override
    {
        Core::ServiceLocator::Provide(undo);
        EditorSelectionService::Get().Select(InspectorTargetHandle::FromObject(first, InspectorTargetKind::GameObject));
    }

    void TearDown() override
    {
        EditorSelectionService::Get().Clear();
        Core::ServiceLocator::Remove<EditorUndoService>();
    }

    std::unique_ptr<UI::UIElement> Build(float width = 360, float height = 500)
    {
        (void)panel.SynchronizeContent();
        auto root = panel.BuildContent(width, height);
        root->LayoutWith({width, height});
        return root;
    }

    static UI::UIElement* Find(UI::UIElement& root, const std::string& prefix, const std::string& suffix = {})
    {
        for (const auto& child : root.GetChildren())
        {
            if (child->GetName().starts_with(prefix) && child->GetName().ends_with(suffix))
                return child.get();
            if (auto* nested = Find(*child, prefix, suffix))
                return nested;
        }
        return nullptr;
    }

    static void Send(UI::UIElement& target, UI::UIEventType type, float x = 10.0f, uint32_t key = 0u)
    {
        UI::UIEvent event;
        event.type = type;
        event.position = {x, 20.0f};
        event.target = event.currentTarget = &target;
        event.keyCode = key;
        target.InvokeEventListeners(event, false);
        if (!event.defaultPrevented)
            target.PerformDefaultAction(event);
    }

    static Maths::Vector2 Centre(UI::UIElement& target)
    {
        const auto& bounds = target.GetLayoutRect();
        Maths::Vector2 point{bounds.x + bounds.width / 2.0f, bounds.y + bounds.height / 2.0f};
        for (auto* parent = target.GetParent(); parent; parent = parent->GetParent())
        {
            point.x += parent->GetLayoutRect().x - parent->GetScrollOffset().x;
            point.y += parent->GetLayoutRect().y - parent->GetScrollOffset().y;
        }
        return point;
    }

    void Pointer(UI::UIEventType type, Maths::Vector2 point)
    {
        UI::UIInputEvent event;
        event.type = type;
        event.position = point;
        event.device = UI::UIInputDevice::Mouse;
        EXPECT_TRUE(panel.DispatchAt(event));
    }

    static void Click(UI::UIElement& root, UI::UIElement& target, const float width = 320.0f)
    {
        root.LayoutWith({width, 500.0f});
        const auto point = Centre(target);
        ASSERT_EQ(root.HitTest(point), &target) << target.GetName();
        UI::UIInputRouter input;
        input.SetRoot(&root);
        ASSERT_TRUE(input.DispatchPointer(UI::UIEventType::PointerDown, point));
        ASSERT_TRUE(input.DispatchPointer(UI::UIEventType::PointerUp, point));
    }

    EditorUndoService undo;
    Engine::GameObject first{"First"};
    Engine::GameObject second{"Second"};
    Inspector panel{"Inspector", true};
};

TEST_F(InspectorPanelTests, ObjectPickerScrollsToTheLastIconAndResetsAfterFiltering)
{
    auto registry = IconRegistry::CreateDefault();
    IconService service(registry, {});
    IconPainter painter(service);
    Inspector inspector("Inspector", true, &painter);
    (void)inspector.SynchronizeContent();
    auto root = inspector.BuildContent(320, 500);
    auto* open = root->FindByName("gameobject-icon");
    ASSERT_NE(open, nullptr);
    Click(*root, *open);

    std::vector<std::string> choices;
    for (const auto& definition : registry.GetDefinitions())
        if (definition.kind != IconKind::Generated && definition.kind != IconKind::Glyph)
            choices.push_back(definition.id);
    ASSERT_GT(choices.size(), 80u);
    const std::string prefix = "inspector-object-picker/GameObject.iconId/";
    root = inspector.BuildContent(320, 500);
    auto* list = dynamic_cast<UI::ScrollView*>(root->FindByName(prefix + "list"));
    ASSERT_NE(list, nullptr);
    EXPECT_LT(list->GetChildren().size(), choices.size());
    EXPECT_NE(root->FindByName(prefix + "icon/" + choices.front()), nullptr);
    EXPECT_EQ(root->FindByName(prefix + "icon/" + choices.back()), nullptr);

    list->SetOffset(list->GetMaxOffset());
    root = inspector.BuildContent(320, 500);
    EXPECT_EQ(root->FindByName(prefix + "icon/" + choices.front()), nullptr);
    EXPECT_NE(root->FindByName(prefix + "icon/" + choices.back()), nullptr);
    auto* search = dynamic_cast<UI::TextField*>(root->FindByName(prefix + "search"));
    ASSERT_NE(search, nullptr);
    search->SetText("prefab");
    Send(*search, UI::UIEventType::ValueChanged);
    root = inspector.BuildContent(320, 500);
    list = dynamic_cast<UI::ScrollView*>(root->FindByName(prefix + "list"));
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(list->GetScrollOffset().y, 0.0f);
    auto* item = root->FindByName(prefix + "icon/" + std::string(AssetPrefab.value));
    ASSERT_NE(item, nullptr);
    Click(*root, *item);
    EXPECT_EQ(ResolveGameObjectIcon(first), AssetPrefab);
}

TEST_F(InspectorPanelTests, IconSearchAssignsClearsAndUndoesMixedSelection)
{
    auto registry = IconRegistry::CreateDefault();
    IconService service(registry, {});
    IconPainter painter(service);
    Inspector inspector("Inspector", true, &painter);
    second.SetIconId(std::string(AssetShader.value));
    InspectorTargetSet selection;
    selection.targets = {InspectorTargetHandle::FromObject(first, InspectorTargetKind::GameObject),
                         InspectorTargetHandle::FromObject(second, InspectorTargetKind::GameObject)};
    EditorSelectionService::Get().SetSelection(selection);
    SerializedObject selected(selection, AccessorSerializedBackend::Create());
    ASSERT_TRUE(selected.IsValid()) << selected.GetLastError();
    const auto iconProperty = selected.FindProperty("GameObject.iconId");
    ASSERT_TRUE(iconProperty) << selected.GetLastError();
    EXPECT_TRUE(iconProperty.HasMultipleDifferentValues());
    (void)inspector.SynchronizeContent();
    auto root = inspector.BuildContent(320, 500);
    ASSERT_NE(root->FindByName("gameobject-active"), nullptr);
    EXPECT_EQ(root->FindByName("header-label/GameObject.iconId"), nullptr);
    auto* icon = root->FindByName("gameobject-icon");
    ASSERT_NE(icon, nullptr);
    Click(*root, *icon);
    root = inspector.BuildContent(320, 500);
    const std::string prefix = "inspector-object-picker/GameObject.iconId/";
    auto* search = dynamic_cast<UI::TextField*>(root->FindByName(prefix + "search"));
    ASSERT_NE(search, nullptr);
    search->SetText("prefab");
    Send(*search, UI::UIEventType::ValueChanged);
    root = inspector.BuildContent(320, 500);
    EXPECT_EQ(root->FindByName(prefix + "icon/" + std::string(AssetShader.value)), nullptr);
    auto* choice = root->FindByName(prefix + "icon/" + std::string(AssetPrefab.value));
    ASSERT_NE(choice, nullptr);
    Click(*root, *choice);
    EXPECT_EQ(ResolveGameObjectIcon(first), AssetPrefab);
    EXPECT_EQ(ResolveGameObjectIcon(second), AssetPrefab);
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_TRUE(first.GetIconId().empty());
    EXPECT_EQ(ResolveGameObjectIcon(second), AssetShader);
    (void)inspector.SynchronizeContent();
    root = inspector.BuildContent(320, 500);
    icon = root->FindByName("gameobject-icon");
    ASSERT_NE(icon, nullptr);
    Click(*root, *icon);
    root = inspector.BuildContent(320, 500);
    auto* clear = root->FindByName(prefix + "none");
    ASSERT_NE(clear, nullptr);
    Click(*root, *clear);
    EXPECT_TRUE(first.GetIconId().empty());
    EXPECT_TRUE(second.GetIconId().empty());
}

TEST_F(InspectorPanelTests, RetainedComponentPickerRefreshesSearchResultsAndCloses)
{
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrameAt(480, 600, 1u, snapshot));
    auto* add = panel.GetVisualPanel()->GetRoot()->FindByName("add-component");
    ASSERT_NE(add, nullptr);
    Send(*add, UI::UIEventType::Click);
    ASSERT_TRUE(panel.BuildFrameAt(480, 600, 2u, snapshot));
    auto* query = dynamic_cast<UI::TextField*>(panel.GetVisualPanel()->GetRoot()->FindByName("component-query"));
    ASSERT_NE(query, nullptr);
    const auto revision = panel.SynchronizeContent();
    ASSERT_TRUE(panel.BuildFrameAt(480, 600, 3u, snapshot));
    EXPECT_EQ(panel.SynchronizeContent(), revision);
    ASSERT_EQ(panel.GetVisualPanel()->GetRoot()->FindByName("component-query"), query);

    query->SetText("missing_component_for_retained_picker");
    Send(*query, UI::UIEventType::ValueChanged);
    ASSERT_TRUE(panel.BuildFrameAt(480, 600, 4u, snapshot));
    auto* root = panel.GetVisualPanel()->GetRoot();
    const auto* message = root->FindByName("component-message");
    ASSERT_NE(message, nullptr);
    EXPECT_EQ(message->GetText(), "No components match your search");

    auto* close = root->FindByName("component-picker-close");
    ASSERT_NE(close, nullptr);
    Send(*close, UI::UIEventType::Click);
    ASSERT_TRUE(panel.BuildFrameAt(480, 600, 5u, snapshot));
    EXPECT_EQ(panel.GetVisualPanel()->GetRoot()->FindByName("component-picker-window"), nullptr);
}

TEST_F(InspectorPanelTests, StaticToggleShowsPartialStateAndFitsBesideTheName)
{
    using Flags = Engine::StaticEditorFlags;
    first.SetStaticEditorFlags(Flags::BatchingStatic);
    auto root = Build(260);
    auto* toggle = dynamic_cast<UI::Toggle*>(root->FindByName("gameobject-static"));
    auto* dropdown = root->FindByName("gameobject-static-dropdown");
    auto* name = root->FindByName("gameobject-name");
    ASSERT_NE(toggle, nullptr);
    ASSERT_NE(dropdown, nullptr);
    ASSERT_NE(name, nullptr);
    EXPECT_TRUE(toggle->GetOptions().isMixed);
    EXPECT_LE(name->GetLayoutRect().x + name->GetLayoutRect().width, toggle->GetLayoutRect().x);
    EXPECT_LE(toggle->GetLayoutRect().x + toggle->GetLayoutRect().width, dropdown->GetLayoutRect().x);
    EXPECT_LE(dropdown->GetLayoutRect().x + dropdown->GetLayoutRect().width, 260);
    EXPECT_EQ(root->FindByName("header-label/GameObject.staticEditorFlags"), nullptr);
    Click(*root, *toggle, 260);
    EXPECT_EQ(first.GetStaticEditorFlags(), Flags::All);
    root = Build(260);
    toggle = dynamic_cast<UI::Toggle*>(root->FindByName("gameobject-static"));
    ASSERT_NE(toggle, nullptr);
    EXPECT_TRUE(toggle->IsOn());
    EXPECT_FALSE(toggle->GetOptions().isMixed);
    Click(*root, *toggle, 260);
    EXPECT_EQ(first.GetStaticEditorFlags(), 0);
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(first.GetStaticEditorFlags(), Flags::All);
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(first.GetStaticEditorFlags(), Flags::BatchingStatic);
}

TEST_F(InspectorPanelTests, StaticMenuPreservesDifferentBitsAndClosesOnUndo)
{
    using Flags = Engine::StaticEditorFlags;
    first.SetStaticEditorFlags(Flags::ContributeGI);
    constexpr int32_t legacyBits = 0x3a;
    second.SetStaticEditorFlags(Flags::BatchingStatic | legacyBits);
    InspectorTargetSet selection;
    selection.targets = {InspectorTargetHandle::FromObject(first, InspectorTargetKind::GameObject),
                         InspectorTargetHandle::FromObject(second, InspectorTargetKind::GameObject)};
    EditorSelectionService::Get().SetSelection(selection);
    auto root = Build(320);
    const auto click = [&](const char* id)
    {
        auto* target = root->FindByName(id);
        ASSERT_NE(target, nullptr) << id;
        Click(*root, *target);
        root = Build(320);
    };
    click("gameobject-static-dropdown");
    const auto* gi = dynamic_cast<UI::Toggle*>(root->FindByName("static-menu/Contribute GI"));
    ASSERT_NE(gi, nullptr);
    EXPECT_TRUE(gi->HasClass("editor-menu-row"));
    EXPECT_EQ(gi->GetAccessibilityLabel(), "Contribute GI");
    EXPECT_FLOAT_EQ(gi->GetLayoutRect().height, 22.0f);
    EXPECT_TRUE(gi->GetOptions().isMixed);
    const auto* menu = root->FindByName("static-menu");
    ASSERT_NE(menu, nullptr);
    ASSERT_EQ(menu->GetChildren().size(), 5u);
    for (const auto* item : {"Nothing", "Everything", "Contribute GI", "Batching Static", "Reflection Probe Static"})
        EXPECT_NE(root->FindByName(std::string("static-menu/") + item), nullptr);
    click("static-menu/Reflection Probe Static");
    EXPECT_EQ(first.GetStaticEditorFlags(), Flags::ContributeGI | Flags::ReflectionProbeStatic);
    EXPECT_EQ(second.GetStaticEditorFlags(), Flags::BatchingStatic | legacyBits | Flags::ReflectionProbeStatic);
    click("static-menu/Contribute GI");
    EXPECT_EQ(first.GetStaticEditorFlags(), Flags::ReflectionProbeStatic);
    EXPECT_EQ(second.GetStaticEditorFlags(), Flags::BatchingStatic | legacyBits | Flags::ReflectionProbeStatic);
    click("static-menu/Everything");
    EXPECT_EQ(first.GetStaticEditorFlags(), Flags::All);
    EXPECT_EQ(second.GetStaticEditorFlags(), Flags::All | legacyBits);
    const auto* full = dynamic_cast<UI::Toggle*>(root->FindByName("gameobject-static"));
    ASSERT_NE(full, nullptr);
    EXPECT_TRUE(full->IsOn());
    EXPECT_FALSE(full->GetOptions().isMixed);
    click("static-menu/Nothing");
    EXPECT_EQ(first.GetStaticEditorFlags(), 0);
    EXPECT_EQ(second.GetStaticEditorFlags(), legacyBits);
    const auto* empty = dynamic_cast<UI::Toggle*>(root->FindByName("gameobject-static"));
    ASSERT_NE(empty, nullptr);
    EXPECT_FALSE(empty->IsOn());
    EXPECT_FALSE(empty->GetOptions().isMixed);
    const auto* nothing = dynamic_cast<UI::Toggle*>(root->FindByName("static-menu/Nothing"));
    ASSERT_NE(nothing, nullptr);
    EXPECT_TRUE(nothing->IsOn());
    EXPECT_FALSE(nothing->GetOptions().isMixed);
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    root = Build(320);
    EXPECT_EQ(root->FindByName("static-menu"), nullptr);
    EXPECT_EQ(first.GetStaticEditorFlags(), Flags::All);
    EXPECT_EQ(second.GetStaticEditorFlags(), Flags::All | legacyBits);
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(first.GetStaticEditorFlags(), Flags::ContributeGI);
    EXPECT_EQ(second.GetStaticEditorFlags(), Flags::BatchingStatic | legacyBits);
}

TEST_F(InspectorPanelTests, StaticMenuScrollsInShortPanelsAndDismissesWithoutAnEdit)
{
    auto root = Build(260);
    auto* dropdown = root->FindByName("gameobject-static-dropdown");
    ASSERT_NE(dropdown, nullptr);
    Click(*root, *dropdown, 260);
    root = Build(260, 85);
    auto* menu = dynamic_cast<UI::ScrollView*>(root->FindByName("static-menu"));
    ASSERT_NE(menu, nullptr);
    auto* last = menu->FindByName("static-menu/Reflection Probe Static");
    ASSERT_NE(last, nullptr);
    ASSERT_GT(menu->GetMaxOffset().y, 0.0f);
    menu->SetOffset(menu->GetMaxOffset());
    const auto& bounds = last->GetLayoutRect();
    const float y = menu->GetLayoutRect().y + bounds.y - menu->GetScrollOffset().y;
    EXPECT_LE(y + bounds.height, 85.0f);
    EXPECT_EQ(root->HitTest({150, y + bounds.height / 2}), last);
    UI::UIInputRouter input;
    input.SetRoot(root.get());
    input.Focus(last);
    input.DispatchKey(UI::UIEventType::KeyDown, 27u);
    input.SetRoot(nullptr);
    root = Build(260);
    EXPECT_EQ(root->FindByName("static-menu"), nullptr);
    dropdown = root->FindByName("gameobject-static-dropdown");
    ASSERT_NE(dropdown, nullptr);
    Click(*root, *dropdown, 260);
    root = Build(260);
    auto* backdrop = root->FindByName("static-backdrop");
    ASSERT_NE(backdrop, nullptr);
    Click(*root, *backdrop, 260);
    root = Build(260);
    EXPECT_EQ(root->FindByName("static-menu"), nullptr);
    EXPECT_EQ(undo.GetHistoryState().transactionCount, 0u);
    EXPECT_FALSE(first.GetIsStatic());
}

TEST_F(InspectorPanelTests, StaticChildPromptCancelsOrAppliesToSelectionOnly)
{
    second.SetParent(first);
    auto root = Build(320);
    const auto click = [&](const char* id)
    {
        auto* target = root->FindByName(id);
        ASSERT_NE(target, nullptr) << id;
        Click(*root, *target);
        root = Build(320);
    };
    click("gameobject-static");
    EXPECT_FALSE(first.GetIsStatic());
    click("static-cancel");
    EXPECT_EQ(undo.GetHistoryState().transactionCount, 0u);
    click("gameobject-static");
    click("static-children-no");
    EXPECT_EQ(first.GetStaticEditorFlags(), Engine::StaticEditorFlags::All);
    EXPECT_FALSE(second.GetIsStatic());
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_FALSE(first.GetIsStatic());
    click("gameobject-static-dropdown");
    click("static-menu/Contribute GI");
    ASSERT_NE(root->FindByName("static-confirm"), nullptr);
    EditorSelectionService::Get().Select(InspectorTargetHandle::FromObject(second, InspectorTargetKind::GameObject));
    root = Build(320);
    EXPECT_EQ(root->FindByName("static-confirm"), nullptr);
    EXPECT_FALSE(second.GetIsStatic());
}

TEST_F(InspectorPanelTests, StaticChildEditDeduplicatesOverlappingRootsAndUndoesInOneStep)
{
    using Flags = Engine::StaticEditorFlags;
    Engine::GameObject grandchild("Grandchild");
    second.SetParent(first);
    grandchild.SetParent(second);
    first.SetStaticEditorFlags(Flags::ContributeGI);
    grandchild.SetStaticEditorFlags(Flags::ReflectionProbeStatic);
    InspectorTargetSet selection;
    selection.targets = {InspectorTargetHandle::FromObject(first, InspectorTargetKind::GameObject),
                         InspectorTargetHandle::FromObject(second, InspectorTargetKind::GameObject)};
    EditorSelectionService::Get().SetSelection(selection);
    for (const auto* id : {"gameobject-static-dropdown", "static-menu/Batching Static", "static-children-yes"})
    {
        auto root = Build(320);
        auto* target = root->FindByName(id);
        ASSERT_NE(target, nullptr) << id;
        Click(*root, *target);
    }
    EXPECT_EQ(undo.GetHistoryState().transactionCount, 1u);
    EXPECT_EQ(first.GetStaticEditorFlags(), Flags::ContributeGI | Flags::BatchingStatic);
    EXPECT_EQ(second.GetStaticEditorFlags(), Flags::BatchingStatic);
    EXPECT_EQ(grandchild.GetStaticEditorFlags(), Flags::ReflectionProbeStatic | Flags::BatchingStatic);
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(first.GetStaticEditorFlags(), Flags::ContributeGI);
    EXPECT_EQ(second.GetStaticEditorFlags(), 0);
    EXPECT_EQ(grandchild.GetStaticEditorFlags(), Flags::ReflectionProbeStatic);
    ASSERT_TRUE(undo.RequestRedo().Succeeded());
    EXPECT_EQ(grandchild.GetStaticEditorFlags(), Flags::ReflectionProbeStatic | Flags::BatchingStatic);
}

TEST_F(InspectorPanelTests, HeaderFieldsAndAddButtonShareTheComponentScrollView)
{
    auto root = Build();
    EXPECT_EQ(root->FindByName("lock"), nullptr);
    EXPECT_EQ(root->FindByName("inspector-menu"), nullptr);
    EXPECT_EQ(root->FindByName("search"), nullptr);
    auto* list = dynamic_cast<UI::ScrollView*>(root->FindByName("inspector-properties"));
    ASSERT_NE(list, nullptr);
    auto* name = list->FindByName("gameobject-name");
    auto* active = list->FindByName("gameobject-active");
    auto* title = Find(*list, "component-titlebar/");
    auto* position = Find(*list, "component-property-label/", ".localPosition");
    auto* scale = Find(*list, "component-property-label/", ".localScale");
    auto* add = list->FindByName("add-component");
    ASSERT_NE(name, nullptr);
    ASSERT_NE(active, nullptr);
    ASSERT_NE(title, nullptr);
    ASSERT_NE(position, nullptr);
    ASSERT_NE(scale, nullptr);
    ASSERT_NE(add, nullptr);
    EXPECT_GT(name->GetLayoutRect().x, active->GetLayoutRect().x);
    EXPECT_GT(title->GetLayoutRect().y, name->GetLayoutRect().y);
    EXPECT_FLOAT_EQ(title->GetLayoutRect().height, 24.0f);
    EXPECT_GE(position->GetLayoutRect().y, title->GetLayoutRect().y + title->GetLayoutRect().height + 4.0f);
    EXPECT_EQ(position->GetText(), "Position");
    EXPECT_EQ(scale->GetText(), "Scale");
    EXPECT_GT(add->GetLayoutRect().y, scale->GetLayoutRect().y);
    EXPECT_LT(add->GetLayoutRect().y, 200.0f);
    EXPECT_FLOAT_EQ(add->GetLayoutRect().x + add->GetLayoutRect().width / 2.0f, 180.0f);
    const float initialY = add->GetLayoutRect().y;
    auto* foldout = Find(*title, "component-foldout/");
    ASSERT_NE(foldout, nullptr);
    EXPECT_EQ(foldout->GetTooltip(), "Collapse Transform");
    auto* settings = Find(*title, "component-menu-button/");
    ASSERT_NE(settings, nullptr);
    EXPECT_EQ(settings->GetTooltip(), "Component settings");
    EXPECT_EQ(settings->GetLayoutRect().height, title->GetLayoutRect().height);
    Click(*root, *foldout, 360.0f);
    root = Build();
    EXPECT_EQ(Find(*root, "component-property-label/", ".localPosition"), nullptr);
    ASSERT_NE(root->FindByName("add-component"), nullptr);
    EXPECT_LT(root->FindByName("add-component")->GetLayoutRect().y, initialY);
}

TEST_F(InspectorPanelTests, HeaderAndAxisCaptionsStayAlignedAtNarrowAndWideSizes)
{
    auto registry = IconRegistry::CreateDefault();
    IconService service(registry, {});
    IconPainter painter(service);
    Inspector inspector("Inspector", true, &painter);
    (void)inspector.SynchronizeContent();
    for (const float width : {260.0f, 360.0f, 512.0f})
    {
        auto root = inspector.BuildContent(width, 500);
        root->LayoutWith({width, 500});
        auto* icon = root->FindByName("gameobject-icon");
        auto* name = root->FindByName("gameobject-name");
        auto* tag = root->FindByName("GameObject.tag");
        auto* layer = root->FindByName("GameObject.layer");
        auto* axis = Find(*root, "GameObject.Components.", ".localPosition/X");
        ASSERT_NE(icon, nullptr);
        ASSERT_NE(name, nullptr);
        ASSERT_NE(tag, nullptr);
        ASSERT_NE(layer, nullptr);
        ASSERT_NE(axis, nullptr);
        EXPECT_FLOAT_EQ(icon->GetLayoutRect().height, width < 320 ? 24 : 32);
        EXPECT_GT(name->GetLayoutRect().width, 60.0f);
        EXPECT_LE(std::abs(tag->GetLayoutRect().width - layer->GetLayoutRect().width), 1.0f);
        EXPECT_FLOAT_EQ(tag->GetLayoutRect().y, layer->GetLayoutRect().y);
        EXPECT_TRUE(axis->HasClass("inspector-axis-X"));
        EXPECT_TRUE(axis->GetTooltip().empty());
    }
}

TEST_F(InspectorPanelTests, AxisCaptionsPaintInTheirChannelColour)
{
    panel.SetStyleSheet(GetEditorNSSTheme());
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 1u, snapshot));
    auto* root = panel.GetVisualPanel()->GetRoot();

    // Each axis letter resolves to its own channel colour, and the three differ: a selector
    // that never matches (the wrong element type) would leave all three at the muted label
    // colour, which is the regression this covers.
    Maths::Color colours[3]{};
    const char* labels[3]{"X", "Y", "Z"};
    for (int index = 0; index < 3; ++index)
    {
        auto* axis = Find(*root, "", std::string(".localPosition/") + labels[index]);
        ASSERT_NE(axis, nullptr);
        auto* caption = axis->FindByName(axis->GetName() + "/axis");
        ASSERT_NE(caption, nullptr);
        colours[index] = caption->GetStyle().color;
        // The editor theme must not undo the caption's inset: a letter painted flush against the
        // field's border reads as if the box clipped it.
        EXPECT_FLOAT_EQ(caption->GetStyle().textIndent, UI::kTextPadding);
        UI::UIDrawSnapshot captionSnapshot;
        caption->BuildDrawSnapshot(captionSnapshot);
        ASSERT_EQ(captionSnapshot.textRuns.size(), 1u);
        EXPECT_NEAR(captionSnapshot.textRuns.front().x, caption->GetLayoutRect().x + UI::kTextPadding, 0.01f);
    }
    EXPECT_NE(colours[0], colours[1]);
    EXPECT_NE(colours[1], colours[2]);
    EXPECT_NE(colours[0], colours[2]);
    // X is the reddish channel, Z the bluest.
    EXPECT_GT(colours[0].r, colours[0].b);
    EXPECT_GT(colours[2].b, colours[2].r);
}

TEST_F(InspectorPanelTests, CameraDisplaySliderLeavesItsNumericEditorVisibleAndClickable)
{
    auto* camera = first.AddComponent<Engine::CameraComponent>();
    ASSERT_NE(camera, nullptr);
    panel.SetStyleSheet(GetEditorNSSTheme());
    UI::UIDrawSnapshot snapshot;
    uint64_t frame = 0;
    for (const auto width : {260.0f, 360.0f, 512.0f})
    {
        ASSERT_TRUE(panel.BuildFrameAt(width, 650, ++frame, snapshot));
        auto* root = panel.GetVisualPanel()->GetRoot();
        auto* slider = Find(*root, "", ".targetDisplay/slider");
        auto* number = Find(*root, "", ".targetDisplay/numeric/editor");
        ASSERT_NE(slider, nullptr);
        ASSERT_NE(number, nullptr);
        EXPECT_GE(number->GetLayoutRect().width, 45.0f);
        EXPECT_GT(Centre(*number).x - number->GetLayoutRect().width * 0.5f,
                  Centre(*slider).x + slider->GetLayoutRect().width * 0.5f);
        EXPECT_LE(Centre(*number).x + number->GetLayoutRect().width * 0.5f, width);
        EXPECT_EQ(root->HitTest(Centre(*number)), number);
        EXPECT_EQ(root->HitTest(Centre(*slider)), slider);
    }
    auto* slider = Find(*panel.GetVisualPanel()->GetRoot(), "", ".targetDisplay/slider");
    const auto point = Centre(*slider);
    Pointer(UI::UIEventType::PointerDown, point);
    Pointer(UI::UIEventType::PointerUp, point);
    EXPECT_NE(camera->GetTargetDisplay(), 0);
    undo.RequestUndo();
    EXPECT_EQ(camera->GetTargetDisplay(), 0);
}

TEST_F(InspectorPanelTests, CameraChoiceLabelsKeepTheirSerializedValues)
{
    using Mode = Engine::CameraComponent::ECameraClearMode;
    auto* camera = first.AddComponent<Engine::CameraComponent>();
    ASSERT_NE(camera, nullptr);
    camera->SetClearMode(Mode::SKYBOX);
    panel.SetStyleSheet(GetEditorNSSTheme());
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrameAt(480, 720, 1, snapshot));
    const auto getChoice = [&]() -> UI::Dropdown*
    {
        auto* field = Find(*panel.GetVisualPanel()->GetRoot(), "GameObject.Components.", ".clearMode");
        return field != nullptr
            ? dynamic_cast<UI::Dropdown*>(field->FindByName(field->GetName() + "/dropdown"))
            : nullptr;
    };
    auto* choice = getChoice();
    ASSERT_NE(choice, nullptr);
    EXPECT_EQ(choice->GetSelectedText(), "Skybox");
    auto arrow = Centre(*choice);
    arrow.x += choice->GetLayoutRect().width * 0.5f - 6.0f;
    Pointer(UI::UIEventType::PointerDown, arrow);
    ASSERT_TRUE(panel.BuildFrameAt(480, 720, 2, snapshot));
    Pointer(UI::UIEventType::PointerUp, arrow);
    ASSERT_TRUE(panel.BuildFrameAt(480, 720, 3, snapshot));
    ASSERT_NE(getChoice(), nullptr);
    ASSERT_TRUE(getChoice()->IsOpen());
    EXPECT_GT(getChoice()->GetStyle().zIndex, 0);
    const auto option = std::ranges::find(snapshot.textRuns, "Solid Color", &UI::UIDrawTextRun::text);
    ASSERT_NE(option, snapshot.textRuns.end());
    const Maths::Vector2 point{option->x + 5.0f, option->y + 6.0f};
    ASSERT_LT(option->clipIndex, snapshot.clips.size());
    const auto& clip = snapshot.clips[option->clipIndex];
    EXPECT_LE(clip.top, point.y);
    EXPECT_GT(clip.bottom, point.y);
    EXPECT_LE(clip.left, point.x);
    EXPECT_GT(clip.right, point.x);
    Pointer(UI::UIEventType::PointerDown, point);
    ASSERT_TRUE(panel.BuildFrameAt(480, 720, 4, snapshot));
    Pointer(UI::UIEventType::PointerUp, point);
    ASSERT_TRUE(panel.BuildFrameAt(480, 720, 5, snapshot));
    ASSERT_NE(getChoice(), nullptr);
    EXPECT_FALSE(getChoice()->IsOpen());
    EXPECT_EQ(getChoice()->GetSelectedText(), "Solid Color");
    EXPECT_EQ(camera->GetClearMode(), Mode::SOLID_COLOR);
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(camera->GetClearMode(), Mode::SKYBOX);
}

TEST_F(InspectorPanelTests, ScrolledCameraDropdownOpensAboveAndUsesThePaintedRow)
{
    using Mode = Engine::CameraComponent::ECameraClearMode;
    auto* camera = first.AddComponent<Engine::CameraComponent>();
    ASSERT_NE(camera, nullptr);
    camera->SetClearMode(Mode::SKYBOX);
    panel.SetStyleSheet(GetEditorNSSTheme());
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrameAt(380, 210, 1, snapshot));
    auto* list = dynamic_cast<UI::ScrollView*>(panel.GetVisualPanel()->GetRoot()->FindByName("inspector-properties"));
    ASSERT_NE(list, nullptr);
    list->SetOffset({0, 105});
    ASSERT_TRUE(panel.BuildFrameAt(380, 210, 2, snapshot));
    auto* field = Find(*panel.GetVisualPanel()->GetRoot(), "GameObject.Components.", ".clearMode");
    ASSERT_NE(field, nullptr);
    const auto point = Centre(*field);
    ASSERT_LT(point.y, 210.0f);
    Pointer(UI::UIEventType::PointerDown, point);
    Pointer(UI::UIEventType::PointerUp, point);
    ASSERT_TRUE(panel.BuildFrameAt(380, 210, 3, snapshot));
    const auto row = std::ranges::find(snapshot.textRuns, "Solid Color", &UI::UIDrawTextRun::text);
    ASSERT_NE(row, snapshot.textRuns.end());
    const Maths::Vector2 option{row->x + 4.0f, row->y + 6.0f};
    ASSERT_LT(row->clipIndex, snapshot.clips.size());
    const auto clip = snapshot.clips[row->clipIndex];
    EXPECT_LT(clip.bottom, point.y);
    EXPECT_GE(option.y, clip.top);
    EXPECT_LT(option.y, clip.bottom);
    Pointer(UI::UIEventType::PointerDown, option);
    Pointer(UI::UIEventType::PointerUp, option);
    EXPECT_EQ(camera->GetClearMode(), Mode::SOLID_COLOR);
}

TEST_F(InspectorPanelTests, PinnedInspectorTracksPropertyUndoWhileAnotherInspectorChangesSelection)
{
    Inspector pinned("Pinned", true, nullptr, "test-pinned-inspector");
    const auto displayedName = [](Inspector& inspector, uint64_t frame)
    {
        UI::UIDrawSnapshot snapshot;
        if (!inspector.BuildFrameAt(480, 500, frame, snapshot))
            return std::string{};
        const auto* name = dynamic_cast<UI::TextField*>(inspector.GetVisualPanel()->GetRoot()->FindByName("gameobject-name"));
        return name ? name->GetEditBuffer() : std::string{};
    };
    ASSERT_EQ(displayedName(panel, 1u), "First");
    ASSERT_EQ(displayedName(pinned, 1u), "First");
    pinned.SetLocked(true);
    SerializedObject writer(EditorSelectionService::Get().GetSelection(), AccessorSerializedBackend::Create());
    ASSERT_TRUE(writer.FindProperty("GameObject.name").SetStringValue("Edited"));
    ASSERT_TRUE(writer.ApplyModifiedProperties());
    EXPECT_EQ(displayedName(panel, 2u), "Edited");
    EXPECT_EQ(displayedName(pinned, 2u), "Edited");

    EditorSelectionService::Get().Select(InspectorTargetHandle::FromObject(second, InspectorTargetKind::GameObject));
    ASSERT_EQ(displayedName(panel, 3u), "Second");
    ASSERT_EQ(displayedName(pinned, 3u), "Edited");
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(displayedName(pinned, 4u), "First");
    EXPECT_EQ(displayedName(panel, 4u), "Second");
    ASSERT_TRUE(undo.RequestRedo().Succeeded());
    EXPECT_EQ(displayedName(pinned, 5u), "Edited");
    EXPECT_EQ(displayedName(panel, 5u), "Second");
}

TEST_F(InspectorPanelTests, ClosingPreferencesPreservesTheProjectSettingsBinding)
{
    PanelsManager manager;
    manager.SetSurfaceSize({1000, 700});
    const auto player = InspectorTargetHandle::FromAsset(InspectorTargetKind::ProjectSettings, "editor.project.player");
    ProjectSettingsWindow settings("Project Settings", true, manager);
    (void)settings.SynchronizeContent();
    const auto* registered = ProjectSettingsSerializedBackend::ResolveSetting(player);
    ASSERT_NE(registered, nullptr);
    const auto revision = ProjectSettingsSerializedBackend::GetRegistryRevision();
    {
        ProjectSettings preferences("Preferences", false, manager);
        EXPECT_EQ(ProjectSettingsSerializedBackend::GetRegistryRevision(), revision);
    }
    EXPECT_EQ(ProjectSettingsSerializedBackend::ResolveSetting(player), registered);
    EXPECT_EQ(ProjectSettingsSerializedBackend::GetRegistryRevision(), revision);
}

TEST_F(InspectorPanelTests, ProjectSettingsRetainsItsPropertiesAndRebindsOnPageChange)
{
    PanelsManager manager;
    manager.SetSurfaceSize({1000, 700});
    ProjectSettingsWindow settings("Project Settings", true, manager);
    UI::UIDrawSnapshot snapshot;
    for (uint64_t frame = 1u; frame <= 3u; ++frame)
        ASSERT_TRUE(settings.BuildFrameAt(860, 560, frame, snapshot));
    auto* root = settings.GetVisualPanel()->GetRoot();
    ASSERT_NE(root->FindByName("inspector-root"), nullptr);
    EXPECT_EQ(root->FindByName("empty-selection"), nullptr);
    const auto revision = settings.SynchronizeContent();
    ASSERT_TRUE(settings.BuildFrameAt(860, 560, 4u, snapshot));
    EXPECT_EQ(settings.GetVisualPanel()->GetRoot(), root);
    EXPECT_EQ(settings.SynchronizeContent(), revision);

    auto& player = EditorSettings::GetPlayerSettingsObject();
    const auto original = player.xResolution;
    player.xResolution = original + 1;
    const bool updated = settings.BuildFrameAt(860, 560, 5u, snapshot);
    player.xResolution = original;
    ASSERT_TRUE(updated);
    EXPECT_NE(settings.SynchronizeContent(), revision);
    ASSERT_TRUE(settings.BuildFrameAt(860, 560, 6u, snapshot));
    auto* graphics = settings.GetVisualPanel()->GetRoot()->FindByName("page/editor.project.graphics");
    ASSERT_NE(graphics, nullptr);
    Send(*graphics, UI::UIEventType::Click);
    ASSERT_TRUE(settings.BuildFrameAt(860, 560, 7u, snapshot));
    auto* header = settings.GetVisualPanel()->GetRoot()->FindByName("page-header");
    ASSERT_NE(header, nullptr);
    EXPECT_EQ(header->GetText(), "Graphics");
    EXPECT_EQ(settings.GetVisualPanel()->GetRoot()->FindByName("empty-selection"), nullptr);
}

TEST_F(InspectorPanelTests, GameObjectPropertiesAndComponentOrderCarryIndependentRevisions)
{
    const auto properties = first.GetPropertyRevision();
    const auto components = first.GetComponentRevision();
    first.GetTransform()->SetLocalPosition({1, 2, 3});
    EXPECT_EQ(first.GetPropertyRevision(), properties);
    EXPECT_EQ(first.GetComponentRevision(), components);
    first.SetName("Renamed");
    EXPECT_NE(first.GetPropertyRevision(), properties);
    const auto renamed = first.GetPropertyRevision();
    first.SetName("Renamed");
    EXPECT_EQ(first.GetPropertyRevision(), renamed);
    auto* camera = first.AddComponent<Engine::CameraComponent>();
    ASSERT_NE(camera, nullptr);
    const auto added = first.GetComponentRevision();
    EXPECT_NE(added, components);
    ASSERT_TRUE(first.MoveComponent(camera, 0u));
    const auto moved = first.GetComponentRevision();
    EXPECT_NE(moved, added);
    EXPECT_EQ(first.GetPropertyRevision(), renamed);
    ASSERT_TRUE(first.RemoveComponent(camera));
    EXPECT_NE(first.GetComponentRevision(), moved);
}

TEST_F(InspectorPanelTests, TransformAndCameraRefreshOnlyAfterTheirOwnValuesChange)
{
    auto* camera = first.AddComponent<Engine::CameraComponent>();
    ASSERT_NE(camera, nullptr);
    InspectorTargetSet transformTargets;
    transformTargets.targets = {InspectorTargetHandle::FromObject(*first.GetTransform(), InspectorTargetKind::NativeObject)};
    InspectorTargetSet cameraTargets;
    cameraTargets.targets = {InspectorTargetHandle::FromObject(*camera, InspectorTargetKind::NativeObject)};
    SerializedObject transform(transformTargets, AccessorSerializedBackend::Create());
    SerializedObject lens(cameraTargets, NativeReflectionSerializedBackend::Create());
    ASSERT_TRUE(transform.IsValid());
    ASSERT_TRUE(lens.IsValid());
    EXPECT_FALSE(transform.UpdateIfRequiredOrScript());
    EXPECT_FALSE(lens.UpdateIfRequiredOrScript());

    first.GetTransform()->SetLocalPosition({7, 1, 2});
    EXPECT_TRUE(transform.UpdateIfRequiredOrScript());
    EXPECT_FALSE(lens.UpdateIfRequiredOrScript());
    EXPECT_FALSE(transform.UpdateIfRequiredOrScript());
    first.GetTransform()->GetTransform().SetLocalPosition({8, 1, 2});
    EXPECT_TRUE(transform.UpdateIfRequiredOrScript());
    camera->SetFov(64.5f);
    EXPECT_TRUE(lens.UpdateIfRequiredOrScript());
    EXPECT_FALSE(lens.UpdateIfRequiredOrScript());
    EXPECT_FALSE(transform.UpdateIfRequiredOrScript());
}

TEST_F(InspectorPanelTests, RetainedInspectorRebindsAddedAndRemovedCamera)
{
    UI::UIDrawSnapshot snapshot;
    const auto cameraField = [&]
    { return Find(*panel.GetVisualPanel()->GetRoot(), "", ".clearMode"); };
    ASSERT_TRUE(panel.BuildFrameAt(480, 900, 1u, snapshot));
    EXPECT_EQ(cameraField(), nullptr);
    auto* camera = first.AddComponent<Engine::CameraComponent>();
    ASSERT_NE(camera, nullptr);
    ASSERT_TRUE(panel.BuildFrameAt(480, 900, 2u, snapshot));
    EXPECT_NE(cameraField(), nullptr);
    ASSERT_TRUE(first.RemoveComponent(camera));
    ASSERT_TRUE(panel.BuildFrameAt(480, 900, 3u, snapshot));
    EXPECT_EQ(cameraField(), nullptr);
    auto* replacement = first.AddComponent<Engine::CameraComponent>();
    ASSERT_NE(replacement, nullptr);
    ASSERT_TRUE(panel.BuildFrameAt(480, 900, 4u, snapshot));
    EXPECT_NE(cameraField(), nullptr);
}

TEST_F(InspectorPanelTests, RetainsUnchangedFieldsAndReflectsExternalTransformEdits)
{
    UI::UIDrawSnapshot snapshot;
    for (uint64_t frame = 1; frame <= 2; ++frame)
        ASSERT_TRUE(panel.BuildFrameAt(480, 500, frame, snapshot));
    const auto* original = panel.GetVisualPanel()->GetRoot();
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 3, snapshot));
    EXPECT_EQ(original, panel.GetVisualPanel()->GetRoot());

    first.GetTransform()->SetLocalPosition({12.5f, 2, 3});
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 4, snapshot));
    const auto* input = dynamic_cast<UI::TextField*>(Find(*panel.GetVisualPanel()->GetRoot(), "", ".localPosition/X/editor"));
    ASSERT_NE(input, nullptr);
    EXPECT_EQ(input->GetEditBuffer(), "12.5");
}
TEST_F(InspectorPanelTests, SwitchingTransformFieldsLeavesOnlyTheCurrentNumberSelected)
{
    panel.SetStyleSheet(GetEditorNSSTheme());
    panel.SetFocused(true);
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 1u, snapshot));
    uint64_t frame = 1u;
    for (const auto* axis : {"X", "Y", "Z", "X"})
    {
        const auto suffix = std::string(".localPosition/") + axis + "/editor";
        auto* input = Find(*panel.GetVisualPanel()->GetRoot(), "", suffix);
        ASSERT_NE(input, nullptr);
        const auto point = Centre(*input);
        Pointer(UI::UIEventType::PointerDown, point);
        Pointer(UI::UIEventType::PointerUp, point);
        ASSERT_TRUE(panel.BuildFrameAt(480, 500, ++frame, snapshot));
        for (const auto* other : {"X", "Y", "Z"})
        {
            const auto name = std::string(".localPosition/") + other + "/editor";
            const auto* field = dynamic_cast<UI::TextField*>(Find(*panel.GetVisualPanel()->GetRoot(), "", name));
            ASSERT_NE(field, nullptr);
            EXPECT_EQ(field->IsFocused(), name == suffix) << name;
            EXPECT_EQ(field->HasSelection(), name == suffix) << name;
            EXPECT_EQ(field->IsEditing(), name == suffix) << name;
        }
    }
    panel.SetFocused(false);
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, ++frame, snapshot));
    const auto* field = dynamic_cast<UI::TextField*>(Find(*panel.GetVisualPanel()->GetRoot(), "", ".localPosition/X/editor"));
    ASSERT_NE(field, nullptr);
    EXPECT_FALSE(field->HasSelection());
    EXPECT_FALSE(field->IsEditing());
}

TEST_F(InspectorPanelTests, FixedLabelsStayUnfocusedWhileAxisDragAndTextEditingRemainAvailable)
{
    panel.SetStyleSheet(GetEditorNSSTheme());
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 1, snapshot));
    auto* root = panel.GetVisualPanel()->GetRoot();
    auto* input = Find(*root, "", ".localPosition/X/editor");
    ASSERT_NE(input, nullptr);
    const auto inputPoint = Centre(*input);
    Pointer(UI::UIEventType::PointerDown, inputPoint);
    Pointer(UI::UIEventType::PointerUp, inputPoint);
    EXPECT_TRUE(input->IsFocused());
    auto* position = Find(*root, "component-property-label/", ".localPosition");
    ASSERT_NE(position, nullptr);
    const auto labelPoint = Centre(*position);
    Pointer(UI::UIEventType::PointerDown, labelPoint);
    Pointer(UI::UIEventType::PointerUp, labelPoint);
    EXPECT_FALSE(input->IsFocused());
    EXPECT_FALSE(position->IsFocusable());
    EXPECT_FALSE(position->IsFocused());
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 2, snapshot));
    root = panel.GetVisualPanel()->GetRoot();
    position = Find(*root, "component-property-label/", ".localPosition");
    ASSERT_NE(position, nullptr);
    EXPECT_FALSE(position->IsFocused());
    // The axis caption is the scrub handle, so the drag starts on the letter itself rather
    // than on the whole row.
    auto* axis = Find(*root, "", ".localPosition/X");
    ASSERT_NE(axis, nullptr);
    auto* caption = axis->FindByName(axis->GetName() + "/axis");
    ASSERT_NE(caption, nullptr);
    auto point = Centre(*caption);
    EXPECT_EQ(panel.GetCursorAt(point), UI::UICursor::NumericDrag);
    Pointer(UI::UIEventType::PointerDown, point);
    EXPECT_FALSE(caption->IsFocusable());
    EXPECT_FALSE(caption->IsFocused());
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 3, snapshot));
    point.x += 30.0f;
    EXPECT_EQ(panel.GetCursorAt(point), UI::UICursor::NumericDrag);
    Pointer(UI::UIEventType::PointerMove, point);
    Pointer(UI::UIEventType::PointerUp, point);
    EXPECT_GT(first.GetTransform()->GetLocalPosition().x, 0.0f);
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 4, snapshot));
    EXPECT_EQ(panel.GetCursorAt(point), UI::UICursor::Text);
    EXPECT_EQ(panel.GetCursorAt(labelPoint), UI::UICursor::Default);
}

TEST_F(InspectorPanelTests, AxisCaptionsOnlyChangeThePointerOnHover)
{
    panel.SetStyleSheet(GetEditorNSSTheme());
    UI::UIDrawSnapshot snapshot;
    uint64_t frame = 0;
    for (const auto* label : {"X", "Y", "Z"})
    {
        ASSERT_TRUE(panel.BuildFrameAt(480, 500, ++frame, snapshot));
        auto* axis = Find(*panel.GetVisualPanel()->GetRoot(), "GameObject.Components.", std::string(".localPosition/") + label);
        ASSERT_NE(axis, nullptr);
        auto* caption = axis->FindByName(axis->GetName() + "/axis");
        ASSERT_NE(caption, nullptr);
        auto point = Centre(*caption);
        const auto color = caption->GetStyle().color;
        EXPECT_EQ(panel.GetCursorAt(point), UI::UICursor::NumericDrag);
        Pointer(UI::UIEventType::PointerMove, point);
        EXPECT_EQ(panel.GetHoveredElement(), caption);
        EXPECT_EQ(panel.GetHoveredCursor(), UI::UICursor::NumericDrag);
        ASSERT_TRUE(panel.BuildFrameAt(480, 500, ++frame, snapshot));
        auto* hovered = panel.GetHoveredElement();
        ASSERT_NE(hovered, nullptr);
        EXPECT_TRUE(hovered->GetTooltip().empty());
        EXPECT_FLOAT_EQ(hovered->GetStyle().backgroundColor.a, 0.0f);
        EXPECT_EQ(hovered->GetStyle().color, color);
        point.x += 24.0f;
        Pointer(UI::UIEventType::PointerMove, point);
        EXPECT_EQ(panel.GetHoveredCursor(), UI::UICursor::Text);
    }
}

TEST_F(InspectorPanelTests, AShortViewportKeepsItsScrollOffsetAndShowsTheFinalButton)
{
    auto root = Build(260, 85);
    auto* list = dynamic_cast<UI::ScrollView*>(root->FindByName("inspector-properties"));
    ASSERT_NE(list, nullptr);
    const float bottom = list->GetMaxOffset().y;
    ASSERT_GT(bottom, 0.0f);
    list->SetOffset({0, bottom});
    root = Build(260, 85);
    list = dynamic_cast<UI::ScrollView*>(root->FindByName("inspector-properties"));
    ASSERT_NE(list, nullptr);
    EXPECT_FLOAT_EQ(list->GetScrollOffset().y, bottom);
    auto* add = list->FindByName("add-component");
    ASSERT_NE(add, nullptr);
    const auto& button = add->GetLayoutRect();
    const float top = list->GetLayoutRect().y + button.y - list->GetScrollOffset().y;
    EXPECT_LE(top + button.height, 85.0f);
    EXPECT_EQ(root->HitTest({130.0f, top + button.height / 2.0f}), add);
}

TEST_F(InspectorPanelTests, ReadOnlyScriptAssetRowIsVisuallyDistinctFromEditableFields)
{
    auto* script = first.AddComponent<NLS::Scripting::ScriptComponent>();
    ASSERT_NE(script, nullptr);
    NLS::Scripting::ScriptAsset asset;
    asset.assetId = NLS::Core::AssetId::New();
    asset.language = NLS::Scripting::ScriptLanguage::CSharp;
    asset.sourcePath = "Assets/RotatingCube.cs";
    asset.sourceText = "public class RotatingCube : Behaviour { public float angle; }";
    script->SetScriptAsset(asset);
    EditorSelectionService::Get().Select(
        InspectorTargetHandle::FromObject(first, InspectorTargetKind::GameObject));
    panel.SetStyleSheet(GetEditorNSSTheme());

    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrameAt(480, 720, 1u, snapshot));
    auto* root = panel.GetVisualPanel()->GetRoot();

    auto* scriptAsset = Find(*root, "GameObject.Components.", ".scriptAsset");
    ASSERT_NE(scriptAsset, nullptr);

    // The label carries the read-only marker, and the value is not offered a hit.
    auto* caption = Find(*root, "component-property-label/", ".scriptAsset");
    ASSERT_NE(caption, nullptr);
    EXPECT_TRUE(caption->HasClass("editor-property-label--read-only"));
    EXPECT_FALSE(scriptAsset->GetStyle().enabled);

    // The marker is what a style sheet keys on: an editable label must not carry it.
    auto* editableCaption = Find(*root, "component-property-label/", ".localPosition");
    ASSERT_NE(editableCaption, nullptr);
    EXPECT_FALSE(editableCaption->HasClass("editor-property-label--read-only"));

    // The disabled fill differs from the editable one, which is the visual distinction the
    // screenshot lacked: both used to resolve to the same toolbar colour.
    auto* readOnlyEditor = dynamic_cast<UI::TextField*>(Find(*root, "", ".scriptAsset/editor"));
    ASSERT_NE(readOnlyEditor, nullptr);
    auto* editableEditor = dynamic_cast<UI::TextField*>(root->FindByName("gameobject-name"));
    ASSERT_NE(editableEditor, nullptr);
    EXPECT_FALSE(readOnlyEditor->GetStyle().enabled);
    EXPECT_TRUE(editableEditor->GetStyle().enabled);
    EXPECT_NE(readOnlyEditor->GetStyle().backgroundColor, editableEditor->GetStyle().backgroundColor);
    EXPECT_NE(readOnlyEditor->GetStyle().color, editableEditor->GetStyle().color);
}

TEST_F(InspectorPanelTests, VectorEditorsFitOneRowAndAcceptInputAtWideAndNarrowWidths)
{
    for (const float width : {360.0f, 260.0f})
    {
        auto root = Build(width);
        auto* row = Find(*root, "GameObject.Components.", ".localPosition");
        ASSERT_NE(row, nullptr);
        ASSERT_EQ(row->GetChildren().size(), 3u);
        float previousEnd = 0;
        for (const auto& axis : row->GetChildren())
        {
            const auto& cell = axis->GetLayoutRect();
            EXPECT_GE(cell.x, previousEnd);
            EXPECT_FLOAT_EQ(cell.y, 0.0f);
            previousEnd = cell.x + cell.width;
            EXPECT_LE(previousEnd, row->GetLayoutRect().width);
            auto* input = dynamic_cast<UI::TextField*>(axis->FindByName(axis->GetName() + "/editor"));
            ASSERT_NE(input, nullptr);
            const auto& rect = input->GetLayoutRect();
            // The editor draws the whole field box; the axis caption is painted on top of its
            // leading cell.
            EXPECT_FLOAT_EQ(rect.x, 0.0f);
            EXPECT_GT(rect.width, 0.0f);
            EXPECT_FLOAT_EQ(rect.height, cell.height);
            EXPECT_NEAR(rect.x + rect.width, cell.width, 1.0f);
            const auto& group = row->GetLayoutRect();
            // A press past the caption cell reaches the editor.
            EXPECT_EQ(row->HitTest({group.x + cell.x + rect.x + UI::kAxisCaptionWidth + 5.0f,
                           group.y + cell.height / 2.0f}), input);
            // A press on the caption cell reaches the caption instead.
            auto* caption = axis->FindByName(axis->GetName() + "/axis");
            ASSERT_NE(caption, nullptr);
            EXPECT_EQ(row->HitTest({group.x + cell.x + 2.0f, group.y + cell.height / 2.0f}), caption);
        }
    }
}

TEST_F(InspectorPanelTests, RetainedFieldsNoticeEditsToTheSecondSelectedObject)
{
    InspectorTargetSet selection;
    selection.targets = {InspectorTargetHandle::FromObject(first, InspectorTargetKind::GameObject),
                         InspectorTargetHandle::FromObject(second, InspectorTargetKind::GameObject)};
    EditorSelectionService::Get().SetSelection(selection);

    UI::UIDrawSnapshot snapshot;
    for (uint64_t frame = 1; frame <= 3; ++frame)
        ASSERT_TRUE(panel.BuildFrameAt(480, 500, frame, snapshot));
    const auto positionX = [&]
    {
        return dynamic_cast<UI::PropertyField*>(Find(*panel.GetVisualPanel()->GetRoot(), "", ".localPosition/X"));
    };
    ASSERT_NE(positionX(), nullptr);
    EXPECT_FALSE(positionX()->IsMixed());
    second.GetTransform()->SetLocalPosition({4, 0, 0});
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 4, snapshot));
    ASSERT_NE(positionX(), nullptr);
    EXPECT_TRUE(positionX()->IsMixed());
    second.GetTransform()->SetLocalPosition({0, 0, 0});
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 5, snapshot));
    ASSERT_NE(positionX(), nullptr);
    EXPECT_FALSE(positionX()->IsMixed());
}
TEST_F(InspectorPanelTests, MixedAxesShowSharedNumbersAndScrubbingPreservesOtherCoordinates)
{
    first.GetTransform()->SetLocalPosition({1, 2, 3});
    second.GetTransform()->SetLocalPosition({1, 8, 3});
    first.SetActive(false);
    InspectorTargetSet selection;
    selection.targets = {InspectorTargetHandle::FromObject(first, InspectorTargetKind::GameObject),
                         InspectorTargetHandle::FromObject(second, InspectorTargetKind::GameObject)};
    EditorSelectionService::Get().SetSelection(selection);
    auto root = Build();
    auto* active = dynamic_cast<UI::Toggle*>(root->FindByName("gameobject-active"));
    ASSERT_NE(active, nullptr);
    EXPECT_TRUE(active->GetOptions().isMixed);
    auto* x = dynamic_cast<UI::PropertyField*>(Find(*root, "", ".localPosition/X"));
    auto* y = dynamic_cast<UI::PropertyField*>(Find(*root, "", ".localPosition/Y"));
    ASSERT_NE(x, nullptr);
    ASSERT_NE(y, nullptr);
    EXPECT_FALSE(x->IsMixed());
    EXPECT_EQ(x->GetValueText(), "1");
    EXPECT_TRUE(y->IsMixed());
    auto* xCaption = x->FindByName(x->GetName() + "/axis");
    ASSERT_NE(xCaption, nullptr);
    UI::UIInputRouter router;
    router.SetRoot(root.get());
    auto point = Centre(*xCaption);
    ASSERT_TRUE(router.DispatchPointer(UI::UIEventType::PointerDown, point));
    ASSERT_TRUE(router.WantsPointerWrap());
    root = Build();
    router.SetRoot(root.get());
    point.x += 100.0f;
    ASSERT_TRUE(router.DispatchPointer(UI::UIEventType::PointerMove, point));
    ASSERT_TRUE(router.DispatchPointer(UI::UIEventType::PointerUp, point));
    EXPECT_FALSE(router.WantsPointerWrap());
    const auto a = first.GetTransform()->GetLocalPosition();
    const auto b = second.GetTransform()->GetLocalPosition();
    EXPECT_GT(a.x, 1.0f);
    EXPECT_FLOAT_EQ(a.x, b.x);
    EXPECT_FLOAT_EQ(a.y, 2.0f);
    EXPECT_FLOAT_EQ(b.y, 8.0f);
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_FLOAT_EQ(first.GetTransform()->GetLocalPosition().x, 1.0f);
    EXPECT_FLOAT_EQ(second.GetTransform()->GetLocalPosition().x, 1.0f);
}

TEST_F(InspectorPanelTests, NumericScrubKeepsFollowingThePointerOutsideThePanel)
{
    panel.SetStyleSheet(GetEditorNSSTheme());
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 1u, snapshot));
    auto* root = panel.GetVisualPanel()->GetRoot();
    auto* axis = Find(*root, "", ".localPosition/X");
    ASSERT_NE(axis, nullptr);
    auto* caption = axis->FindByName(axis->GetName() + "/axis");
    ASSERT_NE(caption, nullptr);

    const auto start = Centre(*caption);
    Pointer(UI::UIEventType::PointerDown, start);
    EXPECT_TRUE(panel.HasPointerCapture());
    EXPECT_TRUE(panel.WantsPointerWrap());
    // The pointer keeps the scrub shape while the capture owns it, wherever the pointer goes.
    EXPECT_EQ(panel.GetCursorAt(start), UI::UICursor::NumericDrag);

    // A move well outside the panel's rect still reaches the captured caption. Moving left lowers
    // the value, which is the point: the delta is applied rather than dropped at the panel's edge.
    const Maths::Vector2 outside{-400.0f, -300.0f};
    Pointer(UI::UIEventType::PointerMove, outside);
    EXPECT_LT(first.GetTransform()->GetLocalPosition().x, 0.0f);
    EXPECT_EQ(panel.GetCursorAt(outside), UI::UICursor::NumericDrag);
    const float afterOutsideMove = first.GetTransform()->GetLocalPosition().x;

    // Coming back is a normal continuation rather than a fresh gesture.
    Pointer(UI::UIEventType::PointerMove, {outside.x + 20.0f, outside.y});
    EXPECT_GT(first.GetTransform()->GetLocalPosition().x, afterOutsideMove);

    Pointer(UI::UIEventType::PointerUp, outside);
    EXPECT_FALSE(panel.HasPointerCapture());
    EXPECT_FALSE(panel.WantsPointerWrap());
}

TEST_F(InspectorPanelTests, AxisDragIgnoresCursorWarpsAndContinuesInBothDirections)
{
    panel.SetStyleSheet(GetEditorNSSTheme());
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 1u, snapshot));
    auto* caption = Find(*panel.GetVisualPanel()->GetRoot(), "", ".localPosition/Z/axis");
    ASSERT_NE(caption, nullptr);
    auto point = Centre(*caption);
    Pointer(UI::UIEventType::PointerDown, point);
    ASSERT_TRUE(panel.WantsPointerWrap());
    point.x += 20.0f;
    Pointer(UI::UIEventType::PointerMove, point);
    const auto position = [&]
    { return first.GetTransform()->GetLocalPosition().z; };
    const float step = position();
    ASSERT_GT(step, 0.0f);
    ASSERT_TRUE(panel.BuildFrameAt(480, 500, 2u, snapshot));

    UI::UIInputEvent warp;
    warp.type = UI::UIEventType::PointerMove;
    warp.device = UI::UIInputDevice::Mouse;
    warp.pointerWarp = true;
    warp.position = {4.0f, point.y};
    ASSERT_TRUE(panel.DispatchAt(warp));
    EXPECT_FLOAT_EQ(position(), step);
    Pointer(UI::UIEventType::PointerMove, {24.0f, point.y});
    EXPECT_FLOAT_EQ(position(), 2.0f * step);

    warp.position.x = 476.0f;
    ASSERT_TRUE(panel.DispatchAt(warp));
    EXPECT_FLOAT_EQ(position(), 2.0f * step);
    Pointer(UI::UIEventType::PointerMove, {456.0f, point.y});
    EXPECT_FLOAT_EQ(position(), step);
    panel.CancelInputAt();
    EXPECT_FALSE(panel.WantsPointerWrap());
    EXPECT_FALSE(panel.HasPointerCapture());
}

TEST_F(InspectorPanelTests, TypedCoordinateCommitsAnExpressionAndPreservesTheOtherAxes)
{
    first.GetTransform()->SetLocalPosition({2.5f, 3, 4});
    auto root = Build();
    auto* input = dynamic_cast<UI::TextField*>(Find(*root, "", ".localPosition/X/editor"));
    ASSERT_NE(input, nullptr);
    EXPECT_EQ(input->GetEditBuffer(), "2.5");
    input->SetText("2 * 4");
    Send(*input, UI::UIEventType::ValueChanged);
    EXPECT_EQ(first.GetTransform()->GetLocalPosition(), (Maths::Vector3{8, 3, 4}));
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(first.GetTransform()->GetLocalPosition(), (Maths::Vector3{2.5f, 3, 4}));
}

TEST_F(InspectorPanelTests, PropertyMenuResetsScaleThroughTheComponentAndUndo)
{
    first.GetTransform()->SetLocalScale({2, 3, 4});
    auto root = Build();
    auto* caption = Find(*root, "component-property-label/", ".localScale");
    ASSERT_NE(caption, nullptr);
    Send(*caption, UI::UIEventType::ContextMenu);
    root = Build();
    auto* menu = Find(*root, "property-menu/", ".localScale");
    ASSERT_NE(menu, nullptr);
    Send(*menu, UI::UIEventType::KeyDown, 10, 40);
    Send(*menu, UI::UIEventType::KeyDown, 10, 13);
    EXPECT_EQ(first.GetTransform()->GetLocalScale(), Maths::Vector3::One);
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(first.GetTransform()->GetLocalScale(), (Maths::Vector3{2, 3, 4}));
}

TEST_F(InspectorPanelTests, ScaleChainToggleConstrainsTheOtherAxesAndUndoesInOneStep)
{
    first.GetTransform()->SetLocalScale({2, 4, 6});
    auto root = Build();
    auto* toggle = root->FindByName("component-constrain-scale/GameObject.Components.TransformComponent.0.localScale");
    if (toggle == nullptr)
        toggle = Find(*root, "component-constrain-scale/", ".localScale");
    ASSERT_NE(toggle, nullptr);
    EXPECT_FALSE(toggle->IsSelected());
    Click(*root, *toggle, 360.0f);
    EXPECT_TRUE(first.GetTransform()->GetConstrainProportionsScale());
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_FALSE(first.GetTransform()->GetConstrainProportionsScale());
    ASSERT_TRUE(undo.RequestRedo().Succeeded());
    ASSERT_TRUE(first.GetTransform()->GetConstrainProportionsScale());

    // Editing X under the constraint scales Y and Z by the same ratio.
    root = Build();
    auto* xEditor = dynamic_cast<UI::TextField*>(Find(*root, "", ".localScale/X/editor"));
    ASSERT_NE(xEditor, nullptr);
    xEditor->SetText("4");
    Send(*xEditor, UI::UIEventType::ValueChanged);
    EXPECT_EQ(first.GetTransform()->GetLocalScale(), (Maths::Vector3{4, 8, 12}));
    ASSERT_TRUE(undo.RequestUndo().Succeeded());
    EXPECT_EQ(first.GetTransform()->GetLocalScale(), (Maths::Vector3{2, 4, 6}));
}

TEST_F(InspectorPanelTests, UnconstrainedScaleEditLeavesTheOtherAxesAlone)
{
    first.GetTransform()->SetLocalScale({2, 4, 6});
    auto root = Build();
    auto* xEditor = dynamic_cast<UI::TextField*>(Find(*root, "", ".localScale/X/editor"));
    ASSERT_NE(xEditor, nullptr);
    xEditor->SetText("9");
    Send(*xEditor, UI::UIEventType::ValueChanged);
    EXPECT_EQ(first.GetTransform()->GetLocalScale(), (Maths::Vector3{9, 4, 6}));
}

TEST_F(InspectorPanelTests, PasteUsesTheClickedPropertyAndTheCopiedSnapshot)
{
    first.GetTransform()->SetLocalPosition({4, 5, 6});
    auto root = Build();
    const auto choose = [&](const std::string& path, int index)
    {
        auto* caption = Find(*root, "component-property-label/", path);
        ASSERT_NE(caption, nullptr);
        Send(*caption, UI::UIEventType::ContextMenu);
        root = Build();
        auto* menu = Find(*root, "property-menu/", path);
        ASSERT_NE(menu, nullptr);
        for (int i = 0; i <= index; ++i)
            Send(*menu, UI::UIEventType::KeyDown, 10, 40);
        Send(*menu, UI::UIEventType::KeyDown, 10, 13);
    };
    choose(".localPosition", 1);
    first.GetTransform()->SetLocalPosition({8, 9, 10});
    root = Build();
    choose(".localScale", 2);
    EXPECT_EQ(first.GetTransform()->GetLocalScale(), (Maths::Vector3{4, 5, 6}));
    EXPECT_EQ(first.GetTransform()->GetLocalPosition(), (Maths::Vector3{8, 9, 10}));
}

TEST_F(InspectorPanelTests, SelectionChangeClosesTheOldPropertyMenu)
{
    auto root = Build();
    auto* caption = Find(*root, "component-property-label/", ".localScale");
    ASSERT_NE(caption, nullptr);
    Send(*caption, UI::UIEventType::ContextMenu);
    EditorSelectionService::Get().Select(InspectorTargetHandle::FromObject(second, InspectorTargetKind::GameObject));
    root = Build();
    EXPECT_EQ(Find(*root, "property-menu/"), nullptr);
    auto* name = dynamic_cast<UI::TextField*>(root->FindByName("gameobject-name"));
    ASSERT_NE(name, nullptr);
    EXPECT_EQ(name->GetEditBuffer(), "Second");
    name->SetText("");
    Send(*name, UI::UIEventType::ValueChanged);
    EXPECT_EQ(second.GetName(), "Second");
    EXPECT_EQ(name->GetEditBuffer(), "Second");
}

TEST_F(InspectorPanelTests, TabMenuControlsSearchWithoutDuplicatingTheDockButtons)
{
    UI::GenericMenu menu;
    panel.OnDisplayWindowMenu(menu);
    for (size_t i = 0; i < menu.GetItemCount(); ++i)
    {
        const auto* item = menu.GetItem(i);
        if (item && item->label == "Search Properties")
        {
            item->action();
            auto root = Build();
            EXPECT_NE(root->FindByName("search"), nullptr);
            auto* close = root->FindByName("close-search");
            ASSERT_NE(close, nullptr);
            Click(*root, *close, 360.0f);
            EXPECT_EQ(Build()->FindByName("search"), nullptr);
            return;
        }
    }
    FAIL() << "Search Properties is missing from the Inspector tab menu";
}

TEST(CurveEditorWindowTests, OpensACurveAndBuildsCanvasToolbarAndKeyInspector)
{
    CurveEditorWindow window("Curve Editor", true);
    UI::CurveData curve;
    UI::CurveKey first;
    first.time = 0.0;
    first.value[0] = 0.0f;
    UI::CurveKey second;
    second.time = 1.0;
    second.value[0] = 1.0f;
    curve.keys = { first, second };

    UI::CurveData reported;
    int changes = 0;
    window.OpenCurve("field", curve,
        [&reported, &changes](const UI::CurveData& next)
        {
            reported = next;
            ++changes;
        });

    auto content = window.BuildContent(800.0f, 600.0f);
    ASSERT_NE(content, nullptr);
    EXPECT_NE(dynamic_cast<UI::CurveEditor*>(content->FindByName("curve-editor/canvas")), nullptr);
    EXPECT_NE(content->FindByName("curve-editor/preset"), nullptr);
    EXPECT_NE(content->FindByName("curve-editor/pre-wrap"), nullptr);
    EXPECT_NE(content->FindByName("curve-editor/key/value"), nullptr);
    EXPECT_EQ(window.GetCurve().keys.size(), 2u);
    EXPECT_EQ(changes, 0);
}
} // namespace
} // namespace NLS::Tests
