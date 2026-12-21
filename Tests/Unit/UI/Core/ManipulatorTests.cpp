#include "UI/Core/UIElement.h"
#include "UI/Events/Clickable.h"
#include "UI/Events/ContextualMenuManipulator.h"
#include "UI/Events/EventBase.h"
#include "UI/Events/EventGraphDispatcher.h"
#include "UI/Events/FocusManager.h"
#include "UI/Events/KeyboardManipulator.h"
#include "UI/Events/UIInputRouter.h"
#include "UI/Controls/TextField.h"
#include "UI/Text/UIFontAtlas.h"
#include "UI/Text/UITextHandle.h"
#include "UI/Text/UITextMeasure.h"
#include "UI/Events/UIEventBridge.h"
#include "UI/Events/InputEventQueue.h"

#include <gtest/gtest.h>

#include <memory>

namespace
{
using namespace NLS::UI;

TEST(FocusManagerTests, NextAndPreviousWrapAcrossFocusableElements)
{
    UIElement root(UIElementType::Panel, "root");
    auto first = std::make_unique<UIElement>(UIElementType::Button, "first");
    auto second = std::make_unique<UIElement>(UIElementType::Button, "second");
    auto third = std::make_unique<UIElement>(UIElementType::Button, "third");
    first->SetInteractive(true);
    second->SetInteractive(true);
    third->SetInteractive(true);
    auto* firstRaw = first.get();
    auto* secondRaw = second.get();
    auto* thirdRaw = third.get();
    root.AddChild(std::move(first));
    root.AddChild(std::move(second));
    root.AddChild(std::move(third));

    FocusManager focus;
    EXPECT_TRUE(focus.FocusNext(root));
    EXPECT_EQ(focus.GetFocused(), firstRaw);
    EXPECT_TRUE(firstRaw->IsFocused());
    EXPECT_TRUE(focus.FocusNext(root));
    EXPECT_EQ(focus.GetFocused(), secondRaw);
    EXPECT_FALSE(firstRaw->IsFocused());
    EXPECT_TRUE(focus.FocusPrevious(root));
    EXPECT_EQ(focus.GetFocused(), firstRaw);
    EXPECT_TRUE(focus.FocusPrevious(root));
    EXPECT_EQ(focus.GetFocused(), thirdRaw);
    focus.Validate(root);
    EXPECT_EQ(focus.GetFocused(), thirdRaw);
}

TEST(FocusManagerTests, ExplicitOptOutSurvivesInteractiveStyleAndDisabledParentsRejectFocus)
{
    UIElement root(UIElementType::Panel, "root");
    auto& optOut = root.AddChild(std::make_unique<UIElement>(UIElementType::Button, "opt-out"));
    optOut.SetFocusable(false);
    optOut.SetInteractive(true);
    auto& field = root.AddChild(std::make_unique<TextField>("field"));

    FocusManager focus;
    EXPECT_FALSE(focus.SetFocus(&optOut));
    ASSERT_TRUE(focus.FocusNext(root));
    EXPECT_EQ(focus.GetFocused(), &field);
    root.SetEnabled(false);
    focus.Validate(root);
    EXPECT_EQ(focus.GetFocused(), nullptr);
    EXPECT_FALSE(focus.SetFocus(&field));
}

TEST(ClickableTests, ClickAndDoubleClickAreRecognized)
{
    UIElement root(UIElementType::Panel, "root");
    auto button = std::make_unique<UIElement>(UIElementType::Button, "button");
    button->SetInteractive(true);
    auto* buttonRaw = button.get();
    UILayoutParams layout;
    layout.size = {80.0f, 24.0f};
    button->SetLayout(layout);
    root.AddChild(std::move(button));
    root.LayoutWith({160.0f, 24.0f});
    UIInputRouter router;
    router.SetRoot(&root);

    int clicks = 0;
    int doubleClicks = 0;
    Clickable clickable;
    clickable.SetOnClick([&clicks] { ++clicks; });
    clickable.SetOnDoubleClick([&doubleClicks] { ++doubleClicks; });
    clickable.Attach(*buttonRaw);

    UIInputEvent event;
    event.position = {10.0f, 10.0f};
    for (const uint32_t count : {1u, 1u, 2u})
    {
        event.type = UIEventType::PointerDown;
        event.clickCount = count;
        router.Dispatch(event);
        EXPECT_TRUE(router.HasPointerCapture(0u));
        event.type = UIEventType::PointerUp;
        event.clickCount = 1u;
        router.Dispatch(event);
        EXPECT_FALSE(router.HasPointerCapture(0u));
    }

    EXPECT_EQ(clicks, 3);
    EXPECT_EQ(doubleClicks, 1);
    EXPECT_EQ(clickable.GetClickCount(), 2u);
    event.type = UIEventType::PointerDown;
    router.Dispatch(event);
    event.position.x = 140.0f;
    event.type = UIEventType::PointerUp;
    router.Dispatch(event);
    EXPECT_EQ(clicks, 3);
    EXPECT_FALSE(clickable.IsPressed());
    EXPECT_FALSE(router.HasPointerCapture(0u));
    clickable.Detach();
}

TEST(ContextualMenuManipulatorTests, ContextClickCallsTheBuilder)
{
    UIElement root(UIElementType::Panel, "root");
    auto button = std::make_unique<UIElement>(UIElementType::Button, "button");
    button->SetInteractive(true);
    auto* buttonRaw = button.get();
    root.AddChild(std::move(button));

    bool opened = false;
    ContextualMenuManipulator menu([&opened](UIElement&) { opened = true; });
    menu.Attach(*buttonRaw);

    PointerEventBase event(UIEventClass::ContextClick);
    event.SetTarget(buttonRaw);
    EventGraphDispatcher::Dispatch(root, event, buttonRaw);
    EXPECT_TRUE(opened);
    menu.Detach();
}

namespace
{
class CountingKeyboardManipulator final : public KeyboardManipulator
{
public:
    void Attach(UIElement& element) override
    {
        Detach();
        m_downCount = 0;
        m_upCount = 0;
        AttachHandlers(element);
    }

    int m_downCount = 0;
    int m_upCount = 0;
    uint32_t m_lastKey = 0u;

protected:
    void OnKeyDown(KeyboardEventBase& event) override
    {
        if (!ShouldProcessKey(event))
            return;
        ++m_downCount;
        m_lastKey = event.keyCode;
        event.PreventDefault();
    }

    void OnKeyUp(KeyboardEventBase& event) override
    {
        if (!ShouldProcessKey(event))
            return;
        ++m_upCount;
    }
};
}

TEST(KeyboardManipulatorTests, KeyDownAndKeyUpReachTheTargetOnly)
{
    UIElement root(UIElementType::Panel, "root");
    auto target = std::make_unique<UIElement>(UIElementType::Button, "keyboard-target");
    target->SetInteractive(true);
    auto sibling = std::make_unique<UIElement>(UIElementType::Button, "keyboard-sibling");
    auto* targetRaw = target.get();
    root.AddChild(std::move(target));
    root.AddChild(std::move(sibling));

    CountingKeyboardManipulator manipulator;
    manipulator.Attach(*targetRaw);

    KeyboardEventBase down(UIEventClass::KeyDown);
    down.keyCode = 65u;
    down.SetTarget(targetRaw);
    EventGraphDispatcher::Dispatch(root, down, targetRaw);
    EXPECT_EQ(manipulator.m_downCount, 1);
    EXPECT_EQ(manipulator.m_lastKey, 65u);
    EXPECT_TRUE(down.IsDefaultPrevented());

    KeyboardEventBase up(UIEventClass::KeyUp);
    up.SetTarget(targetRaw);
    EventGraphDispatcher::Dispatch(root, up, targetRaw);
    EXPECT_EQ(manipulator.m_upCount, 1);
}

TEST(UIEventBridgeTests, LegacyKeyDispatchReachesSemanticListeners)
{
    UIElement root(UIElementType::Panel, "root");
    auto target = std::make_unique<UIElement>(UIElementType::Button, "legacy-target");
    target->SetInteractive(true);
    auto* targetRaw = target.get();
    root.AddChild(std::move(target));

    int semanticKeys = 0;
    targetRaw->AddEventCallback(UIEventClass::KeyDown,
        [&semanticKeys](EventBase&) { ++semanticKeys; }, false);

    UIInputRouter router;
    router.SetRoot(&root);
    router.Focus(targetRaw);
    EXPECT_TRUE(router.DispatchKey(UIEventType::KeyDown, 65u));
    EXPECT_EQ(semanticKeys, 1);
}

TEST(UIEventBridgeTests, LegacyImeDispatchCarriesCompositionText)
{
    UIElement root(UIElementType::Panel, "root");
    auto target = std::make_unique<UIElement>(UIElementType::Button, "ime-target");
    target->SetInteractive(true);
    auto* targetRaw = target.get();
    root.AddChild(std::move(target));

    std::string receivedText;
    uint32_t receivedBefore = 0u;
    uint32_t receivedAfter = 0u;
    targetRaw->AddEventCallback(UIEventClass::ImeCompositionUpdate,
        [&receivedText, &receivedBefore, &receivedAfter](EventBase& event)
        {
            auto& ime = static_cast<ImeCompositionEvent&>(event);
            receivedText = ime.text;
            receivedBefore = ime.replaceBeforeBytes;
            receivedAfter = ime.replaceAfterBytes;
        }, false);

    UIEvent legacy;
    legacy.type = UIEventType::ImeCompositionUpdate;
    legacy.text = "ni";
    legacy.replaceBeforeBytes = 1u;
    legacy.replaceAfterBytes = 2u;
    EXPECT_FALSE(DispatchUIEventThroughGraph(root, legacy, targetRaw));
    EXPECT_EQ(receivedText, "ni");
    EXPECT_EQ(receivedBefore, 1u);
    EXPECT_EQ(receivedAfter, 2u);
}

TEST(UIEventBridgeTests, LegacyWindowMetricsDispatchCarriesDpi)
{
    UIElement root(UIElementType::Panel, "root");
    auto target = std::make_unique<UIElement>(UIElementType::Panel, "window-target");
    auto* targetRaw = target.get();
    root.AddChild(std::move(target));

    float dpi = 0.0f;
    targetRaw->AddEventCallback(UIEventClass::WindowDpiChanged,
        [&dpi](EventBase& event) {
            dpi = static_cast<WindowMetricsEvent&>(event).dpiScale;
        }, false);

    UIEvent legacy;
    legacy.type = UIEventType::WindowDpiChanged;
    legacy.dpiScale = 1.75f;
    EXPECT_FALSE(DispatchUIEventThroughGraph(root, legacy, targetRaw));
    EXPECT_FLOAT_EQ(dpi, 1.75f);
}

TEST(UIEventBridgeTests, LegacyControlEventsReachSemanticListeners)
{
    UIElement root(UIElementType::Panel, "root");
    auto target = std::make_unique<UIElement>(UIElementType::Button, "control-target");
    target->SetInteractive(true);
    auto* targetRaw = target.get();
    root.AddChild(std::move(target));

    int changes = 0;
    int submits = 0;
    int cancels = 0;
    targetRaw->AddEventCallback(UIEventClass::Change,
        [&changes](EventBase&) { ++changes; }, false);
    targetRaw->AddEventCallback(UIEventClass::Submit,
        [&submits](EventBase&) { ++submits; }, false);
    targetRaw->AddEventCallback(UIEventClass::Cancel,
        [&cancels](EventBase&) { ++cancels; }, false);

    UIEvent legacy;
    legacy.type = UIEventType::ValueChanged;
    DispatchUIEventThroughGraph(root, legacy, targetRaw);
    legacy.type = UIEventType::Submit;
    DispatchUIEventThroughGraph(root, legacy, targetRaw);
    legacy.type = UIEventType::Cancel;
    DispatchUIEventThroughGraph(root, legacy, targetRaw);

    EXPECT_EQ(changes, 1);
    EXPECT_EQ(submits, 1);
    EXPECT_EQ(cancels, 1);
}

TEST(UIEventBridgeTests, LegacyHoverEventsReachPointerEnterAndLeave)
{
    UIElement root(UIElementType::Panel, "root");
    auto target = std::make_unique<UIElement>(UIElementType::Button, "hover-target");
    auto* targetRaw = target.get();
    root.AddChild(std::move(target));

    int enters = 0;
    int leaves = 0;
    targetRaw->AddEventCallback(UIEventClass::PointerEnter,
        [&enters](EventBase&) { ++enters; }, false);
    targetRaw->AddEventCallback(UIEventClass::PointerLeave,
        [&leaves](EventBase&) { ++leaves; }, false);

    UIEvent legacy;
    legacy.type = UIEventType::HoverEnter;
    DispatchUIEventThroughGraph(root, legacy, targetRaw);
    legacy.type = UIEventType::HoverLeave;
    DispatchUIEventThroughGraph(root, legacy, targetRaw);

    EXPECT_EQ(enters, 1);
    EXPECT_EQ(leaves, 1);
}

TEST(UIEventBridgeTests, RouterRoutesImeCompositionAndWindowMetrics)
{
    UIElement root(UIElementType::Panel, "root");
    auto target = std::make_unique<UIElement>(UIElementType::Button, "router-ime-target");
    target->SetInteractive(true);
    auto* targetRaw = target.get();
    root.AddChild(std::move(target));

    std::string imeText;
    targetRaw->AddEventCallback(UIEventClass::ImeCompositionUpdate,
        [&imeText](EventBase& event) {
            imeText = static_cast<ImeCompositionEvent&>(event).text;
        }, false);

    UIInputRouter router;
    router.SetRoot(&root);
    router.Focus(targetRaw);

    UIInputEvent imeInput;
    imeInput.type = UIEventType::ImeCompositionUpdate;
    imeInput.text = "ka";
    EXPECT_TRUE(router.Dispatch(imeInput));
    EXPECT_EQ(imeText, "ka");

    float dpi = 0.0f;
    root.AddEventCallback(UIEventClass::WindowDpiChanged,
        [&dpi](EventBase& event) {
            dpi = static_cast<WindowMetricsEvent&>(event).dpiScale;
        }, false);
    UIInputEvent windowInput;
    windowInput.type = UIEventType::WindowDpiChanged;
    windowInput.dpiScale = 2.0f;
    EXPECT_TRUE(router.Dispatch(windowInput));
    EXPECT_FLOAT_EQ(dpi, 2.0f);
}

TEST(UIInputRouterTests, HoveredStyleCursorReachesCallback)
{
    UIElement root(UIElementType::Panel, "cursor-root");
    UILayoutParams layout;
    layout.size = { 100.0f, 100.0f };
    root.SetLayout(layout);
    root.SetInteractive(true);
    root.LayoutWith({ 100.0f, 100.0f }, 1.0f);
    UIStyle style = root.GetStyle();
    style.cursor = UICursor::Text;
    root.SetStyle(style);

    UICursor reported = UICursor::Default;
    UIInputRouter router;
    router.SetRoot(&root);
    router.SetCursorChangedCallback([&reported](UICursor cursor) { reported = cursor; });
    EXPECT_TRUE(router.DispatchPointer(UIEventType::PointerMove, { 20.0f, 20.0f }));
    EXPECT_EQ(reported, UICursor::Text);
}

TEST(TextFieldKeyboardTests, TextAndBackspaceReachTheField)
{
    TextField field("search");
    NLS::UI::TextFieldOptions options;
    options.commitMode = NLS::UI::ETextFieldCommitMode::Continuous;
    field.Synchronize("", options);
    UILayoutParams layout;
    layout.size = { 200.0f, 24.0f };
    field.SetLayout(layout);
    field.LayoutWith({ 200.0f, 24.0f }, 1.0f);

    UIInputRouter router;
    router.SetRoot(&field);
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, { 10.0f, 10.0f }));
    ASSERT_EQ(router.GetFocusedElement(), &field);
    ASSERT_TRUE(field.HasFocus());
    ASSERT_TRUE(router.DispatchTextInput("a"));
    EXPECT_EQ(field.GetText(), "a");
    ASSERT_TRUE(router.DispatchKey(UIEventType::KeyDown, 8u));
    EXPECT_EQ(field.GetText(), "");
}

TEST(TextFieldKeyboardTests, SelectAllAndReplacementReachTheField)
{
    TextField field("select");
    NLS::UI::TextFieldOptions options;
    options.commitMode = NLS::UI::ETextFieldCommitMode::Continuous;
    field.Synchronize("abcdef", options);
    UILayoutParams layout;
    layout.size = { 200.0f, 24.0f };
    field.SetLayout(layout);
    field.LayoutWith({ 200.0f, 24.0f }, 1.0f);

    UIInputRouter router;
    router.SetRoot(&field);
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, { 10.0f, 10.0f }));
    ASSERT_TRUE(router.DispatchKey(UIEventType::KeyDown, 65u, UIInputModifierControl));
    const auto caret = field.GetCaretInfo();
    EXPECT_TRUE(caret.HasSelection());
    EXPECT_EQ(caret.selectionStartByte, 0u);
    EXPECT_EQ(caret.selectionEndByte, 6u);
    ASSERT_TRUE(router.DispatchTextInput("x"));
    EXPECT_EQ(field.GetText(), "x");
}

TEST(TextFieldKeyboardTests, PointerDragSelectsText)
{
    TextField field("select-debug");
    NLS::UI::TextFieldOptions options;
    options.commitMode = NLS::UI::ETextFieldCommitMode::Continuous;
    field.Synchronize("abcdef", options);
    UILayoutParams layout;
    layout.size = { 200.0f, 24.0f };
    field.SetLayout(layout);
    field.LayoutWith({ 200.0f, 24.0f }, 1.0f);

    UIInputRouter router;
    router.SetRoot(&field);
    EXPECT_TRUE(router.DispatchPointer(UIEventType::PointerDown, { 20.0f, 10.0f }));
    EXPECT_TRUE(router.DispatchPointer(UIEventType::PointerMove, { 70.0f, 10.0f }));
    EXPECT_TRUE(router.DispatchPointer(UIEventType::PointerUp, { 70.0f, 10.0f }));
    const auto caret = field.GetCaretInfo();
    EXPECT_TRUE(caret.HasSelection());
}

TEST(TextFieldKeyboardTests, CjkTextInputLeavesCaretAfterTheGlyph)
{
    TextField field("cjk");
    NLS::UI::TextFieldOptions options;
    options.commitMode = NLS::UI::ETextFieldCommitMode::Continuous;
    field.Synchronize("", options);
    UILayoutParams layout;
    layout.size = { 200.0f, 24.0f };
    field.SetLayout(layout);
    field.LayoutWith({ 200.0f, 24.0f }, 1.0f);

    UIInputRouter router;
    router.SetRoot(&field);
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, { 10.0f, 10.0f }));
    ASSERT_TRUE(router.DispatchTextInput("你好"));
    EXPECT_EQ(field.GetText(), "你好");
    EXPECT_EQ(field.GetCaretByte(), field.GetText().size());
    ASSERT_TRUE(router.DispatchTextInput("中"));
    EXPECT_EQ(field.GetText(), "你好中");
    EXPECT_EQ(field.GetCaretByte(), field.GetText().size());
}

TEST(TextFieldKeyboardTests, DefaultFontHandleProducesCjkAdvances)
{
    auto& atlas = NLS::UI::GetSharedUIFontAtlas();
    atlas.EnsureText(1u, "\u79ef\u6781", 16u, 1u);
    NLS::UI::UITextHandle handle("\u79ef\u6781");
    handle.SetFont(0u, 16u);
    ASSERT_TRUE(NLS::UI::UITextGenerator::Generate(handle, atlas, 2u));
    EXPECT_GT(handle.GetLayout().width, 0.0f);
    for (const auto& placement : handle.GetLayout().glyphs)
        EXPECT_GT(placement.glyph.advance, 0.0f);
}

TEST(UIInputRouterTests, DeliveredKeysReportConsumptionSeparatelyFromDelivery)
{
    // A host has to know whether the focused control actually used a key before it also runs its
    // own shortcut for that key. Delivery alone says nothing: a focusable row receives keys and
    // lets them pass, which is exactly the case that used to swallow every panel shortcut.
    UIElement root(UIElementType::Panel, "root");
    auto row = std::make_unique<UIElement>(UIElementType::Panel, "row");
    row->SetInteractive(true);
    row->SetFocusable(true);
    auto* rowRaw = row.get();
    root.AddChild(std::move(row));
    root.LayoutWith({ 100.0f, 40.0f });

    UIInputRouter router;
    router.SetRoot(&root);
    router.Focus(rowRaw);
    EXPECT_TRUE(router.DispatchKey(UIEventType::KeyDown, 261u));
    EXPECT_TRUE(router.DispatchKey(UIEventType::KeyDown, 261u));
    EXPECT_FALSE(router.WasLastKeyConsumed())
        << "a focused row that has no default action must not report the key as consumed";

    int handled = 0;
    rowRaw->AddEventListener(UIEventType::KeyDown, [&handled](UIEvent& event)
    {
        ++handled;
        event.StopPropagation();
    });
    EXPECT_TRUE(router.DispatchKey(UIEventType::KeyDown, 261u));
    EXPECT_EQ(handled, 1);
    EXPECT_TRUE(router.WasLastKeyConsumed())
        << "a listener that stops propagation consumed the key and must be reported as such";
}

TEST(UIInputRouterTests, TextFieldConsumesTheKeysItHandles)
{
    TextField field("search");
    NLS::UI::TextFieldOptions options;
    options.commitMode = NLS::UI::ETextFieldCommitMode::Continuous;
    field.Synchronize("abc", options);
    UILayoutParams layout;
    layout.size = { 200.0f, 24.0f };
    field.SetLayout(layout);
    field.LayoutWith({ 200.0f, 24.0f }, 1.0f);
    field.BeginEdit(false);

    UIInputRouter router;
    router.SetRoot(&field);
    router.Focus(&field);
    ASSERT_TRUE(router.DispatchKey(UIEventType::KeyDown, 8u));
    EXPECT_EQ(field.GetText(), "ab");
    EXPECT_TRUE(router.WasLastKeyConsumed())
        << "a text field that edited its buffer owns the key and must report it as consumed";
}
}
