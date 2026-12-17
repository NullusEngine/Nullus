#include <gtest/gtest.h>
#include <UI/Events/UIInputRouter.h>
#include <UI/Controls/TextField.h>
#include <UI/Events/GamepadUIInput.h>
#include <Platform/Windowing/Inputs/ControllerInput.h>
#include <Panels/InputAssetEditor.h>
#include <Core/Inputs/InputReplaySerialization.h>
#include <Scripting/RuntimePlaySession.h>
#include <Scripting/ScriptEngineApi.h>

using namespace NLS;
using namespace NLS::UI;

TEST(InputCapabilityIntegrationTests, GamepadActionsNavigateAndSubmitThroughTheRealUiRouter)
{
    double now = 0; Input::InputSystem system([&] { return now; });
    Windowing::ControllerInput controllers(system);
    std::array<unsigned char,15> buttons{}; std::array<float,6> axes{0,0,0,0,-1,-1};
    ASSERT_TRUE(controllers.Update(0,"Pad","pad",true,buttons,axes));
    GamepadUIInput gamepad(system);
    UIElement root(UIElementType::Panel,"root");
    auto& first = root.AddChild(std::make_unique<UIElement>(UIElementType::Button,"first")); { UILayoutParams layout; layout.size = {100.0f, 20.0f}; layout.offsetMin = {0.0f, 0.0f}; first.SetLayout(layout); }
    auto& second = root.AddChild(std::make_unique<UIElement>(UIElementType::Toggle,"second")); { UILayoutParams layout; layout.size = {100.0f, 20.0f}; layout.offsetMin = {0.0f, 40.0f}; second.SetLayout(layout); }
    UIInputRouter router; router.SetRoot(&root);
    const auto pump = [&] { gamepad.Update(now,true,router.GetFocusedElement()!=nullptr,[&](const auto& event){return router.Dispatch(event);}); };
    pump(); buttons[13] = 1; ASSERT_TRUE(controllers.Update(0,"Pad","pad",true,buttons,axes)); pump();
    EXPECT_EQ(router.GetFocusedElement(),&first);
    system.EndFrame(); buttons[13] = 0; ASSERT_TRUE(controllers.Update(0,"Pad","pad",true,buttons,axes)); pump();
    buttons[13] = 1; ASSERT_TRUE(controllers.Update(0,"Pad","pad",true,buttons,axes)); pump(); EXPECT_EQ(router.GetFocusedElement(),&second);
    int clicks = 0;
    second.AddEventListener(UIEventType::Click,[&](auto& event){++clicks;EXPECT_EQ(event.device,UIInputDevice::Gamepad);EXPECT_EQ(event.phase,UIEventPhase::Target);});
    buttons[0] = 1; ASSERT_TRUE(controllers.Update(0,"Pad","pad",true,buttons,axes)); pump();
    EXPECT_EQ(clicks,1); EXPECT_TRUE(second.IsChecked());
    system.EndFrame(); now = .1; pump(); EXPECT_EQ(clicks,1);
}

TEST(InputCapabilityIntegrationTests, NavigationExcludesHiddenOrDisabledSubtrees)
{
    UIElement root(UIElementType::Panel,"root");
    auto& hidden = root.AddChild(std::make_unique<UIElement>(UIElementType::Panel,"hidden")); hidden.SetVisible(false);
    hidden.AddChild(std::make_unique<UIElement>(UIElementType::Button,"hidden button"));
    auto& visible = root.AddChild(std::make_unique<UIElement>(UIElementType::Button,"visible"));
    UIInputRouter router; router.SetRoot(&root);
    EXPECT_TRUE(router.Navigate(UIFocusDirection::Next)); EXPECT_EQ(router.GetFocusedElement(),&visible);
}

TEST(InputCapabilityIntegrationTests, NativeImeByteEditsPreserveUtf8AndTheExistingUndoHistory)
{
    TextField field("field"); field.SetText("中文"); (void)field.SetSelection(6,6);
    UIInputRouter router; router.SetRoot(&field); router.Focus(&field);
    UIInputEvent edit; edit.type = UIEventType::TextInput; edit.device = UIInputDevice::Ime; edit.replaceBeforeBytes = 3;
    EXPECT_TRUE(router.Dispatch(edit)); EXPECT_EQ(field.GetText(),"中");
    edit.replaceBeforeBytes = 0; edit.text = "文"; EXPECT_TRUE(router.Dispatch(edit)); EXPECT_EQ(field.GetText(),"中文");
    EXPECT_TRUE(router.DispatchKey(UIEventType::KeyDown,90,UIInputModifierControl)); EXPECT_EQ(field.GetText(),"中");
}

TEST(InputCapabilityIntegrationTests, NativeTextKeysPreserveUtf8CharactersAndSelections)
{
    TextField field("field"); field.SetText("a中文b"); (void)field.SetSelection(7,7);
    UIInputRouter router; router.SetRoot(&field); router.Focus(&field);
    EXPECT_TRUE(router.DispatchKey(UIEventType::KeyDown,37));
    EXPECT_TRUE(router.DispatchKey(UIEventType::KeyDown,8)); EXPECT_EQ(field.GetText(),"a文b");
    EXPECT_TRUE(router.DispatchKey(UIEventType::KeyDown,39));
    EXPECT_TRUE(router.DispatchKey(UIEventType::KeyDown,127)); EXPECT_EQ(field.GetText(),"a文");
    (void)field.SetSelection(4,1);
    EXPECT_TRUE(router.DispatchKey(UIEventType::KeyDown,8)); EXPECT_EQ(field.GetText(),"a");
    field.SetText("中文"); (void)field.SetSelection(6,0);
    EXPECT_TRUE(router.DispatchKey(UIEventType::KeyDown,127)); EXPECT_TRUE(field.GetText().empty());
}

TEST(InputCapabilityIntegrationTests, PlayInterleavesNativeTextAndCursorKeysByHostSequence)
{
#if defined(NLS_ENABLE_GAME_UI)
    Scripting::ScriptRuntime scripts; ASSERT_TRUE(scripts.Initialize({}).Succeeded());
    Engine::SceneManager scenes("");
    auto* canvas = scenes.GetCurrentScene()->CreateGameObject("UI").AddComponent<Engine::UICanvasComponent>();
    ASSERT_TRUE(canvas->LoadDocumentMarkup(R"xml(<TextField name="Text" layout-size="100,30" />)xml"));
    auto* field = canvas->GetInstance()->GetElementByName("Text"); ASSERT_NE(field,nullptr);
    field->SetText("ab"); auto* textField = dynamic_cast<TextField*>(field); ASSERT_NE(textField, nullptr); (void)textField->SetSelection(2,2); canvas->GetInputRouter().Focus(field);
    Input::InputSystem system; Scripting::RuntimePlaySession session;
    session.ConfigureInput(system); session.ConfigureUI(100,100);
    ASSERT_TRUE(session.Begin(scripts,scenes,910).Succeeded()); scenes.GetCurrentScene()->Play();
    // The first text precedes Left; the second text is inserted before it.
    Windowing::TextInputService text;
    ASSERT_TRUE(text.Commit(U'文',{},system.AllocateActivitySequence(),system.Now()));
    Input::InputEvent left; left.device = system.GetKeyboard(); left.control = 263; left.type = Input::InputEventType::ButtonDown;
    ASSERT_TRUE(system.SubmitEvent(left));
    ASSERT_TRUE(text.Commit(U'中',{},system.AllocateActivitySequence(),system.Now()));
    Scripting::GameInputFrame frame; frame.focused = true; frame.width = frame.height = 100;
    frame.sessionId = session.GetSessionId(); frame.hasOrderedEvents = true; frame.sourceInputFrame = system.GetFrameIndex();
    frame.orderedEvents = system.GetEvents(); frame.textOperations = text.GetOperations();
    Scripting::ScriptEngineApi::SetGameInputFrame(frame); session.NotifyFocus(true); session.Tick(.001f);
    EXPECT_EQ(field->GetText(),"ab中文");
    // A physical apostrophe must not be mistaken for legacy UI Right (39).
    system.EndFrame(); text.EndFrame();
    Input::InputEvent apostrophe; apostrophe.device = system.GetKeyboard(); apostrophe.control = 39; apostrophe.type = Input::InputEventType::ButtonDown;
    ASSERT_TRUE(system.SubmitEvent(apostrophe)); ASSERT_TRUE(text.Commit(U'\'',{},system.AllocateActivitySequence(),system.Now()));
    frame.sourceInputFrame = system.GetFrameIndex(); frame.orderedEvents = system.GetEvents(); frame.textOperations = text.GetOperations();
    Scripting::ScriptEngineApi::SetGameInputFrame(frame); session.Tick(.001f); EXPECT_EQ(field->GetText(),"ab中'文");
    ASSERT_TRUE(session.End().Succeeded());
#else
    GTEST_SKIP() << "Game UI is disabled.";
#endif
}

TEST(InputCapabilityIntegrationTests, InputEditorRecordsSavesLoadsAndReplaysWithoutALiveDevice)
{
    double now = 0; Input::InputSystem system([&]{return now;}); Input::InputDomain domain(system,"Input editor");
    auto user = domain.CreateUser();
    Input::InputDefinition data; data.id = Guid::New(); Input::ActionDefinition action; action.id = Guid::New(); action.name = "Click";
    Input::ContextDefinition context; context.id = Guid::New(); Input::BindingDefinition binding; binding.id = Guid::New(); binding.action = action.id;
    binding.parts = {{{Input::DeviceKind::Keyboard,Input::ControlKind::Button,65},{1}}}; context.bindings.push_back(binding);
    data.actions.push_back(action); data.contexts.push_back(context); std::vector<std::string> diagnostics;
    auto compiled = Input::CompiledInput::Compile(data,diagnostics); ASSERT_TRUE(compiled); user->SetDefinition(compiled); user->PushContext(context.id);
    Editor::InputAssetEditor editor("Input editor",false); ASSERT_TRUE(editor.StartRecording(domain)); domain.Update(now);
    Input::InputEvent event; event.device = system.GetKeyboard(); event.control = 65; event.type = Input::InputEventType::ButtonDown;
    now = .1; ASSERT_TRUE(system.SubmitEvent(event)); event.type = Input::InputEventType::ButtonUp; ASSERT_TRUE(system.SubmitEvent(event));
    domain.Update(now); domain.BeginFixedTick(1,.02); editor.StopRecording();
    const auto path = std::filesystem::path(NLS_BUILD_DIR)/"input-test-artifacts"/(Guid::New().ToString()+".inputreplay");
    struct Cleanup{std::filesystem::path path;~Cleanup(){std::error_code error;std::filesystem::remove(path,error);}} cleanup{path};
    ASSERT_TRUE(editor.SaveRecording(path)); ASSERT_TRUE(editor.LoadRecording(path)); ASSERT_TRUE(editor.ReplayRecording());
    EXPECT_TRUE(editor.GetReplayDiagnostics().empty());
}
