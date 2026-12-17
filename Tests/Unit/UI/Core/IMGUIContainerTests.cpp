#include "IMGUI/GUI.h"
#include "IMGUI/GUIStyle.h"
#include "IMGUI/IMGUIContainer.h"
#include "UI/Core/UIElement.h"
#include "UI/Layout/UICommon.h"
#include "UI/Panels/GUIView.h"

#include <gtest/gtest.h>

#include <memory>

namespace
{
using namespace NLS::IMGUI;
using namespace NLS::UI;

TEST(IMGUIContainerTests, DrawsItsImmediateContentAndClicksThrough)
{
    int clicks = 0;
    GUIStyle buttonStyle;
    buttonStyle.normal.background = { 0.2f, 0.2f, 0.2f, 1.0f };
    buttonStyle.hover.background = { 0.3f, 0.3f, 0.3f, 1.0f };
    buttonStyle.active.background = { 0.15f, 0.15f, 0.15f, 1.0f };
    buttonStyle.normal.textColor = { 1.0f, 1.0f, 1.0f, 1.0f };

    auto container = std::make_unique<IMGUIContainer>("imgui");
    UILayoutParams layout;
    layout.size = { 100.0f, 40.0f };
    container->SetLayout(layout);
    container->SetOnGUI([&clicks, buttonStyle](UIDrawSnapshot& snapshot)
    {
        GUIContent content;
        content.text = "OK";
        if (GUI::Button({ 0.0f, 0.0f, 100.0f, 40.0f }, content, buttonStyle, false, snapshot))
            ++clicks;
    });

    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Vertical;
    root->SetLayout(rootLayout);
    root->AddChild(std::move(container));

    GUIView view("view");
    view.SetRect({ 0.0f, 0.0f, 100.0f, 40.0f });
    view.SetRoot(std::move(root));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(view.BuildFrame(snapshot, 1u));
    ASSERT_EQ(snapshot.textRuns.size(), 1u);

    UIInputEvent down;
    down.type = UIEventType::PointerDown;
    down.position = { 50.0f, 20.0f };
    down.pointerId = 1u;
    ASSERT_TRUE(view.Dispatch(down));
    UIInputEvent up = down;
    up.type = UIEventType::PointerUp;
    ASSERT_TRUE(view.Dispatch(up));
    EXPECT_EQ(clicks, 1);
}
}

TEST(IMGUIContainerTests, ForwardsKeyAndTextEventsToTheOnGUICallback)
{
    uint32_t seenKey = 0u;
    uint32_t seenModifiers = 0u;
    std::string seenText;

    auto container = std::make_unique<IMGUIContainer>("imgui");
    UILayoutParams layout;
    layout.size = { 100.0f, 40.0f };
    container->SetLayout(layout);
    container->SetOnGUI([&seenKey, &seenModifiers, &seenText](UIDrawSnapshot&)
    {
        const auto& event = Event::Current();
        if (event.type == EventType::KeyDown)
        {
            seenKey = event.keyCode;
            seenModifiers = event.modifiers;
            seenText = event.text;
            Event::Current().Use();
        }
    });

    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Vertical;
    root->SetLayout(rootLayout);
    root->AddChild(std::move(container));

    GUIView view("view");
    view.SetRect({ 0.0f, 0.0f, 100.0f, 40.0f });
    view.SetRoot(std::move(root));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(view.BuildFrame(snapshot, 1u));

    UIInputEvent down;
    down.type = UIEventType::PointerDown;
    down.position = { 50.0f, 20.0f };
    down.pointerId = 1u;
    ASSERT_TRUE(view.Dispatch(down));

    UIInputEvent key;
    key.type = UIEventType::KeyDown;
    key.keyCode = 65u;
    key.modifiers = UIInputModifierControl;
    ASSERT_TRUE(view.Dispatch(key));
    EXPECT_EQ(seenKey, 65u);
    EXPECT_EQ(seenModifiers, kModifierControl);

    UIInputEvent text;
    text.type = UIEventType::TextInput;
    text.text = "\xE4\xB8\xAD";
    ASSERT_TRUE(view.Dispatch(text));
    EXPECT_EQ(seenText, "\xE4\xB8\xAD");
}

TEST(TextEditorTests, InsertsDeletesAndHandlesUtf8Boundaries)
{
    TextEditor editor;
    editor.SetText("abc");
    EXPECT_EQ(editor.GetCaret(), 3u);
    EXPECT_TRUE(editor.InsertText("d"));
    EXPECT_EQ(editor.GetText(), "abcd");
    EXPECT_TRUE(editor.Backspace());
    EXPECT_EQ(editor.GetText(), "abc");

    EXPECT_TRUE(editor.InsertText("\xE4\xB8\xAD"));
    EXPECT_EQ(editor.GetText(), "abc\xE4\xB8\xAD");
    EXPECT_TRUE(editor.Backspace());
    EXPECT_EQ(editor.GetText(), "abc");
    EXPECT_EQ(editor.GetCaret(), 3u);

    editor.SelectAll();
    EXPECT_TRUE(editor.InsertText("x"));
    EXPECT_EQ(editor.GetText(), "x");
    EXPECT_EQ(editor.GetCaret(), 1u);
}

TEST(IMGUIContainerTests, GuiTextFieldReceivesUtf8TextThroughTheBridge)
{
    TextEditor editor;
    GUIStyle style;
    style.normal.background = { 0.1f, 0.1f, 0.1f, 1.0f };
    style.focused.background = { 0.12f, 0.12f, 0.12f, 1.0f };
    style.normal.textColor = { 1.0f, 1.0f, 1.0f, 1.0f };

    auto container = std::make_unique<IMGUIContainer>("imgui");
    UILayoutParams layout;
    layout.size = { 100.0f, 40.0f };
    container->SetLayout(layout);
    container->SetOnGUI([&editor, style](UIDrawSnapshot& snapshot)
    {
        GUI::TextField({ 0.0f, 0.0f, 100.0f, 40.0f }, editor, style, snapshot);
    });

    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Vertical;
    root->SetLayout(rootLayout);
    root->AddChild(std::move(container));

    GUIView view("view");
    view.SetRect({ 0.0f, 0.0f, 100.0f, 40.0f });
    view.SetRoot(std::move(root));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(view.BuildFrame(snapshot, 1u));

    UIInputEvent down;
    down.type = UIEventType::PointerDown;
    down.position = { 50.0f, 20.0f };
    down.pointerId = 1u;
    ASSERT_TRUE(view.Dispatch(down));

    UIInputEvent text;
    text.type = UIEventType::TextInput;
    text.text = "\xE4\xB8\xAD";
    ASSERT_TRUE(view.Dispatch(text));
    EXPECT_EQ(editor.GetText(), "\xE4\xB8\xAD");
}
