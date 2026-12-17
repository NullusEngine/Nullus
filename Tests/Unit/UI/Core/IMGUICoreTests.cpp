#include "IMGUI/Event.h"
#include "IMGUI/GUI.h"
#include "IMGUI/GUILayout.h"
#include "IMGUI/OptimizedGUIBlock.h"
#include "IMGUI/GUIClip.h"
#include "IMGUI/GUIState.h"
#include "IMGUI/GUIStyle.h"
#include "IMGUI/GUIUtility.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::IMGUI;

TEST(IMGUIEvent, UseMarksTheEventAndChangesItsType)
{
    Event event;
    event.type = EventType::MouseDown;
    EXPECT_FALSE(event.used);
    event.Use();
    EXPECT_TRUE(event.used);
    EXPECT_EQ(event.type, EventType::Used);
}

TEST(IMGUIEvent, CurrentIsThreadLocalAndRestorable)
{
    Event outer;
    outer.type = EventType::Layout;
    Event::SetCurrent(&outer);
    EXPECT_EQ(Event::Current().type, EventType::Layout);

    {
        Event inner;
        inner.type = EventType::Repaint;
        Event::SetCurrent(&inner);
        EXPECT_EQ(Event::Current().type, EventType::Repaint);
    }

    Event::SetCurrent(&outer);
    EXPECT_EQ(Event::Current().type, EventType::Layout);
    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUIState, ControlIdsAreUniqueAndStableAcrossFramesWithTheSameOrder)
{
    GUIState::Current().BeginFrame(EventType::Layout, 1.0f);
    const int a = GUIState::Current().GetControlID(0, FocusType::Passive);
    const int b = GUIState::Current().GetControlID(0, FocusType::Passive);
    EXPECT_NE(a, b);
    EXPECT_EQ(GUIState::Current().GetControlID(42, FocusType::Passive), 42);

    GUIState::Current().BeginFrame(EventType::Repaint, 1.0f);
    EXPECT_EQ(GUIState::Current().GetControlID(0, FocusType::Passive), a);
    EXPECT_EQ(GUIState::Current().GetControlID(0, FocusType::Passive), b);
}

TEST(IMGUIGUIState, HotControlSurvivesBeginFrameButIdsRestart)
{
    GUIState::Current().BeginFrame(EventType::MouseDown, 1.0f);
    const int id = GUIState::Current().GetControlID(0, FocusType::Passive);
    GUIState::Current().SetHotControl(id);

    GUIState::Current().BeginFrame(EventType::MouseUp, 1.0f);
    EXPECT_TRUE(GUIState::Current().HasHotControl(id));
    EXPECT_EQ(GUIState::Current().GetControlID(0, FocusType::Passive), id);

    GUIState::Current().SetHotControl(0);
    EXPECT_FALSE(GUIState::Current().HasHotControl(id));
}

TEST(IMGUIGUIClip, NestedClipsIntersectAndPop)
{
    GUIClip::Current().Clear();
    GUIClip::Current().Push({ 0.0f, 0.0f, 100.0f, 100.0f });
    GUIClip::Current().Push({ 20.0f, 30.0f, 100.0f, 100.0f });

    const auto visible = GUIClip::Current().GetVisibleRect();
    EXPECT_FLOAT_EQ(visible.x, 20.0f);
    EXPECT_FLOAT_EQ(visible.y, 30.0f);
    EXPECT_FLOAT_EQ(visible.width, 80.0f);
    EXPECT_FLOAT_EQ(visible.height, 70.0f);

    GUIClip::Current().Pop();
    EXPECT_EQ(GUIClip::Current().GetDepth(), 1);
    EXPECT_FLOAT_EQ(GUIClip::Current().GetVisibleRect().width, 100.0f);
    GUIClip::Current().Clear();
    EXPECT_TRUE(GUIClip::Current().IsEmpty());
}

TEST(IMGUIGUIClip, ScopeRestoresTheStack)
{
    GUIClip::Current().Clear();
    GUIClip::Current().Push({ 0.0f, 0.0f, 100.0f, 100.0f });
    {
        GUIClip::Scope scope(GUIClip::Current(), { 10.0f, 10.0f, 50.0f, 50.0f });
        EXPECT_EQ(GUIClip::Current().GetDepth(), 2);
    }
    EXPECT_EQ(GUIClip::Current().GetDepth(), 1);
    GUIClip::Current().Clear();
}

TEST(IMGUIGUIStyle, StatePriorityMatchesReference)
{
    GUIStyle style;
    style.normal.textColor = { 1.0f, 1.0f, 1.0f, 1.0f };
    style.hover.textColor = { 0.8f, 0.8f, 0.8f, 1.0f };
    style.active.textColor = { 0.6f, 0.6f, 0.6f, 1.0f };
    style.onNormal.textColor = { 0.2f, 0.4f, 0.8f, 1.0f };

    EXPECT_EQ(style.GetState(false, false, false, false).textColor.r, 1.0f);
    EXPECT_EQ(style.GetState(true, false, false, false).textColor.r, 0.8f);
    EXPECT_EQ(style.GetState(true, true, false, false).textColor.r, 0.6f);
    EXPECT_EQ(style.GetState(false, false, true, false).textColor.r, 0.2f);
}

TEST(IMGUIGUIStyle, ContentRectSubtractsPadding)
{
    GUIStyle style;
    style.padding[0] = 6.0f;
    style.padding[1] = 6.0f;
    style.padding[2] = 4.0f;
    style.padding[3] = 4.0f;

    const auto content = style.ContentRect({ 10.0f, 20.0f, 120.0f, 40.0f });
    EXPECT_FLOAT_EQ(content.x, 16.0f);
    EXPECT_FLOAT_EQ(content.y, 24.0f);
    EXPECT_FLOAT_EQ(content.width, 108.0f);
    EXPECT_FLOAT_EQ(content.height, 32.0f);
}

TEST(IMGUIGUIUtility, FacadeForwardsToStateAndEvent)
{
    Event event;
    event.type = EventType::Layout;
    GUIUtility::SetEvent(&event);
    GUIUtility::BeginGUI(EventType::Layout);
    const int id = GUIUtility::GetControlID(FocusType::Passive);
    GUIUtility::GrabMouseControl(id);
    EXPECT_TRUE(GUIUtility::HasMouseControl(id));
    GUIUtility::ReleaseMouseControl();
    EXPECT_FALSE(GUIUtility::HasMouseControl(id));
    EXPECT_EQ(GUIUtility::GetEvent().type, EventType::Layout);
    GUIUtility::EndGUI();
    GUIUtility::SetEvent(nullptr);
}
}

TEST(IMGUIGUI, BoxWritesBackgroundAndTextOnRepaint)
{
    Event event;
    event.type = EventType::Repaint;
    Event::SetCurrent(&event);
    GUIUtility::BeginGUI(EventType::Repaint);

    GUIStyle style;
    style.normal.background = { 0.2f, 0.2f, 0.2f, 1.0f };
    style.normal.textColor = { 1.0f, 1.0f, 1.0f, 1.0f };
    style.fontSize = 16u;
    GUIContent content;
    content.text = "Box";

    NLS::UI::UIDrawSnapshot snapshot;
    GUI::Box({ 10.0f, 10.0f, 200.0f, 40.0f }, content, style, snapshot);

    ASSERT_FALSE(snapshot.vertices.empty());
    EXPECT_FLOAT_EQ(snapshot.vertices.front().color[0], 0.2f);
    ASSERT_EQ(snapshot.textRuns.size(), 1u);
    EXPECT_EQ(snapshot.textRuns.front().text, "Box");

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUI, LabelDoesNotPaintAStyleBackground)
{
    Event event;
    event.type = EventType::Repaint;
    Event::SetCurrent(&event);
    GUIUtility::BeginGUI(EventType::Repaint);

    GUIStyle style;
    style.normal.background = { 0.2f, 0.2f, 0.2f, 1.0f };
    GUIContent content;
    content.text = "Label";

    NLS::UI::UIDrawSnapshot snapshot;
    GUI::Label({ 0.0f, 0.0f, 100.0f, 30.0f }, content, style, snapshot);
    EXPECT_TRUE(snapshot.vertices.empty());
    ASSERT_EQ(snapshot.textRuns.size(), 1u);

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUI, ButtonGrabsHotControlAndClicksInside)
{
    Event event;
    event.type = EventType::MouseDown;
    event.mousePosition = { 20.0f, 20.0f };
    event.button = 0u;
    Event::SetCurrent(&event);
    GUIUtility::BeginGUI(EventType::MouseDown);

    GUIStyle style;
    GUIContent content;
    content.text = "Click";
    NLS::UI::UIDrawSnapshot snapshot;
    EXPECT_FALSE(GUI::Button({ 0.0f, 0.0f, 100.0f, 40.0f }, content, style, false, snapshot));
    EXPECT_TRUE(event.used);
    EXPECT_NE(GUIUtility::GetHotControl(), 0);

    Event up;
    up.type = EventType::MouseUp;
    up.mousePosition = { 20.0f, 20.0f };
    up.button = 0u;
    Event::SetCurrent(&up);
    GUIUtility::BeginGUI(EventType::MouseUp);
    EXPECT_TRUE(GUI::Button({ 0.0f, 0.0f, 100.0f, 40.0f }, content, style, false, snapshot));
    EXPECT_EQ(GUIUtility::GetHotControl(), 0);
    EXPECT_TRUE(up.used);

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUI, ButtonReleasedOutsideDoesNotClick)
{
    Event down;
    down.type = EventType::MouseDown;
    down.mousePosition = { 20.0f, 20.0f };
    Event::SetCurrent(&down);
    GUIUtility::BeginGUI(EventType::MouseDown);
    GUIStyle style;
    GUIContent content;
    NLS::UI::UIDrawSnapshot snapshot;
    GUI::Button({ 0.0f, 0.0f, 100.0f, 40.0f }, content, style, false, snapshot);
    ASSERT_NE(GUIUtility::GetHotControl(), 0);

    Event up;
    up.type = EventType::MouseUp;
    up.mousePosition = { 200.0f, 200.0f };
    Event::SetCurrent(&up);
    GUIUtility::BeginGUI(EventType::MouseUp);
    EXPECT_FALSE(GUI::Button({ 0.0f, 0.0f, 100.0f, 40.0f }, content, style, false, snapshot));
    EXPECT_EQ(GUIUtility::GetHotControl(), 0);

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUI, BoxSlicesATexturedStyleIntoNineQuads)
{
    Event event;
    event.type = EventType::Repaint;
    Event::SetCurrent(&event);
    GUIUtility::BeginGUI(EventType::Repaint);

    GUIStyle style;
    style.normal.background = { 1.0f, 1.0f, 1.0f, 1.0f };
    style.normal.backgroundTexture = 0x1234u;
    style.normal.backgroundGeneration = 2u;
    style.border[0] = 10.0f;
    style.border[1] = 20.0f;
    style.border[2] = 8.0f;
    style.border[3] = 8.0f;
    GUIContent content;

    NLS::UI::UIDrawSnapshot snapshot;
    GUI::Box({ 0.0f, 0.0f, 160.0f, 80.0f }, content, style, snapshot);

    EXPECT_EQ(snapshot.vertices.size(), 36u);
    ASSERT_EQ(snapshot.batches.size(), 9u);
    for (const auto& batch : snapshot.batches)
    {
        EXPECT_EQ(batch.textureId, 0x1234u);
        EXPECT_EQ(batch.textureGeneration, 2u);
    }

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUI, BoxUsesTheGUIClipStack)
{
    GUIClip::Current().Clear();
    GUIClip::Current().Push({ 0.0f, 0.0f, 50.0f, 40.0f });

    Event event;
    event.type = EventType::Repaint;
    Event::SetCurrent(&event);
    GUIUtility::BeginGUI(EventType::Repaint);

    GUIStyle style;
    style.normal.background = { 0.2f, 0.2f, 0.2f, 1.0f };
    GUIContent content;
    NLS::UI::UIDrawSnapshot snapshot;
    GUI::Box({ 0.0f, 0.0f, 100.0f, 40.0f }, content, style, snapshot);

    ASSERT_EQ(snapshot.clips.size(), 1u);
    EXPECT_FLOAT_EQ(snapshot.clips[0].right, 50.0f);
    ASSERT_FALSE(snapshot.batches.empty());
    EXPECT_EQ(snapshot.batches.front().clipIndex, 0u);

    Event::SetCurrent(nullptr);
    GUIClip::Current().Clear();
}

TEST(IMGUIGUI, RoundedStyleDrawsATriangleFan)
{
    Event event;
    event.type = EventType::Repaint;
    Event::SetCurrent(&event);
    GUIUtility::BeginGUI(EventType::Repaint);

    GUIStyle style;
    style.normal.background = { 0.2f, 0.2f, 0.2f, 1.0f };
    style.cornerRadiuses[0] = 8.0f;
    GUIContent content;
    NLS::UI::UIDrawSnapshot snapshot;
    GUI::Box({ 0.0f, 0.0f, 100.0f, 40.0f }, content, style, snapshot);

    EXPECT_GT(snapshot.vertices.size(), 4u);
    ASSERT_EQ(snapshot.batches.size(), 1u);
    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUI, BackgroundAlignsToTheDevicePixelGrid)
{
    Event event;
    event.type = EventType::Repaint;
    Event::SetCurrent(&event);
    GUIUtility::BeginGUI(EventType::Repaint, 1.5f);

    GUIStyle style;
    style.normal.background = { 0.2f, 0.2f, 0.2f, 1.0f };
    GUIContent content;
    NLS::UI::UIDrawSnapshot snapshot;
    GUI::Box({ 10.3f, 10.3f, 21.4f, 21.4f }, content, style, snapshot);

    ASSERT_FALSE(snapshot.vertices.empty());
    EXPECT_FLOAT_EQ(snapshot.vertices.front().position[0], 10.0f);
    EXPECT_FLOAT_EQ(snapshot.vertices.front().position[1], 10.0f);
    EXPECT_FLOAT_EQ(snapshot.vertices[2].position[0], 32.0f);
    EXPECT_FLOAT_EQ(snapshot.vertices[2].position[1], 32.0f);

    GUIUtility::BeginGUI(EventType::Repaint, 1.0f);
    Event::SetCurrent(nullptr);
}

TEST(IMGUIOptimizedBlock, ReplaysAnUnchangedRegionAndInvalidatesOnExtentChange)
{
    NLS::IMGUI::OptimizedGUIBlock block;
    NLS::UI::UIDrawSnapshot recorded;
    recorded.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, { 1.0f, 1.0f, 1.0f, 1.0f });

    EXPECT_TRUE(block.Begin(true, 100.0f, 40.0f));
    block.End(recorded);
    EXPECT_TRUE(block.HasCache());

    EXPECT_FALSE(block.Begin(false, 100.0f, 40.0f));
    NLS::UI::UIDrawSnapshot replayed;
    EXPECT_TRUE(block.Replay(replayed));
    EXPECT_EQ(replayed.vertices.size(), recorded.vertices.size());
    EXPECT_EQ(block.GetReplayCount(), 1u);

    EXPECT_TRUE(block.Begin(false, 120.0f, 40.0f));
    block.Invalidate();
    EXPECT_FALSE(block.HasCache());
}

TEST(IMGUIGUISurface, HorizontalSliderDragsByPosition)
{
    GUIStyle style;
    NLS::UI::UIDrawSnapshot snapshot;

    Event down;
    down.type = EventType::MouseDown;
    down.mousePosition = { 75.0f, 10.0f };
    down.button = 0u;
    Event::SetCurrent(&down);
    GUIUtility::BeginGUI(EventType::MouseDown);
    float value = GUI::HorizontalSlider({ 0.0f, 0.0f, 100.0f, 20.0f }, 0.0f, 0.0f, 10.0f, style, snapshot);
    EXPECT_NEAR(value, 7.5f, 0.01f);

    Event drag;
    drag.type = EventType::MouseDrag;
    drag.mousePosition = { 25.0f, 10.0f };
    Event::SetCurrent(&drag);
    GUIUtility::BeginGUI(EventType::MouseDrag);
    value = GUI::HorizontalSlider({ 0.0f, 0.0f, 100.0f, 20.0f }, value, 0.0f, 10.0f, style, snapshot);
    EXPECT_NEAR(value, 2.5f, 0.01f);

    Event up;
    up.type = EventType::MouseUp;
    up.mousePosition = { 25.0f, 10.0f };
    Event::SetCurrent(&up);
    GUIUtility::BeginGUI(EventType::MouseUp);
    (void)GUI::HorizontalSlider({ 0.0f, 0.0f, 100.0f, 20.0f }, value, 0.0f, 10.0f, style, snapshot);
    EXPECT_EQ(GUIUtility::GetHotControl(), 0);

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUISurface, VerticalSliderAndScrollbarClamp)
{
    GUIStyle style;
    NLS::UI::UIDrawSnapshot snapshot;

    Event down;
    down.type = EventType::MouseDown;
    down.mousePosition = { 10.0f, 10.0f };
    down.button = 0u;
    Event::SetCurrent(&down);
    GUIUtility::BeginGUI(EventType::MouseDown);
    // Near the top of a 100px tall slider is near the maximum.
    const float value = GUI::VerticalSlider({ 0.0f, 0.0f, 20.0f, 100.0f }, 0.0f, 0.0f, 10.0f, style, snapshot);
    EXPECT_GT(value, 8.0f);

    Event up;
    up.type = EventType::MouseUp;
    up.mousePosition = { 10.0f, 10.0f };
    Event::SetCurrent(&up);
    GUIUtility::BeginGUI(EventType::MouseUp);
    (void)GUI::VerticalSlider({ 0.0f, 0.0f, 20.0f, 100.0f }, value, 0.0f, 10.0f, style, snapshot);

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUISurface, PasswordFieldMasksTheBuffer)
{
    TextEditor editor;
    editor.SetText("secret");
    GUIStyle style;

    Event repaint;
    repaint.type = EventType::Repaint;
    repaint.mousePosition = { 0.0f, 0.0f };
    Event::SetCurrent(&repaint);
    GUIUtility::BeginGUI(EventType::Repaint);

    NLS::UI::UIDrawSnapshot snapshot;
    (void)GUI::PasswordField({ 0.0f, 0.0f, 120.0f, 24.0f }, editor, style, snapshot);
    ASSERT_FALSE(snapshot.textRuns.empty());
    EXPECT_EQ(snapshot.textRuns.front().text, "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2");
    EXPECT_EQ(editor.GetText(), "secret");

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUISurface, TextAreaInsertsNewlineOnReturn)
{
    TextEditor editor;
    editor.SetText("ab");
    editor.MoveCaretToEnd();
    GUIStyle style;
    NLS::UI::UIDrawSnapshot snapshot;

    Event down;
    down.type = EventType::MouseDown;
    down.mousePosition = { 5.0f, 5.0f };
    down.button = 0u;
    Event::SetCurrent(&down);
    GUIUtility::BeginGUI(EventType::MouseDown);
    (void)GUI::TextArea({ 0.0f, 0.0f, 120.0f, 60.0f }, editor, style, snapshot);

    Event enter;
    enter.type = EventType::KeyDown;
    enter.keyCode = 13u;
    Event::SetCurrent(&enter);
    GUIUtility::BeginGUI(EventType::KeyDown);
    EXPECT_TRUE(GUI::TextArea({ 0.0f, 0.0f, 120.0f, 60.0f }, editor, style, snapshot));
    EXPECT_EQ(editor.GetText(), "ab\n");

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUISurface, SelectionGridAndToolbarReturnClickedIndex)
{
    GUIStyle style;
    const std::vector<GUIContent> texts{ GUIContent{ "One" }, GUIContent{ "Two" }, GUIContent{ "Three" } };
    NLS::UI::UIDrawSnapshot snapshot;

    Event down;
    down.type = EventType::MouseDown;
    down.mousePosition = { 75.0f, 10.0f };
    down.button = 0u;
    Event::SetCurrent(&down);
    GUIUtility::BeginGUI(EventType::MouseDown);
    EXPECT_EQ(GUI::SelectionGrid({ 0.0f, 0.0f, 150.0f, 20.0f }, 0, texts, 3, style, snapshot), 0);
    EXPECT_NE(GUIUtility::GetHotControl(), 0);

    Event up;
    up.type = EventType::MouseUp;
    up.mousePosition = { 75.0f, 10.0f };
    Event::SetCurrent(&up);
    GUIUtility::BeginGUI(EventType::MouseUp);
    EXPECT_EQ(GUI::SelectionGrid({ 0.0f, 0.0f, 150.0f, 20.0f }, 0, texts, 3, style, snapshot), 1);

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUISurface, TooltipComesFromTheHoveredControl)
{
    GUIStyle style;
    GUIContent content;
    content.text = "Click";
    content.tooltip = "Helpful hint";

    Event repaint;
    repaint.type = EventType::Repaint;
    repaint.mousePosition = { 10.0f, 10.0f };
    Event::SetCurrent(&repaint);
    GUIUtility::BeginGUI(EventType::Repaint);

    NLS::UI::UIDrawSnapshot snapshot;
    (void)GUI::Button({ 0.0f, 0.0f, 100.0f, 40.0f }, content, style, false, snapshot);
    EXPECT_EQ(GUI::Tooltip(), "Helpful hint");

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUISurface, WindowDragsByItsTitleBar)
{
    GUIStyle style;
    GUIContent title;
    title.text = "Panel";
    NLS::UI::UIDrawSnapshot snapshot;

    Event down;
    down.type = EventType::MouseDown;
    down.mousePosition = { 10.0f, 10.0f };
    down.button = 0u;
    Event::SetCurrent(&down);
    GUIUtility::BeginGUI(EventType::MouseDown);
    auto rect = GUI::Window(777001, { 0.0f, 0.0f, 200.0f, 100.0f }, title, style, [] {}, snapshot);
    EXPECT_FLOAT_EQ(rect.x, 0.0f);

    Event drag;
    drag.type = EventType::MouseDrag;
    drag.mousePosition = { 40.0f, 25.0f };
    drag.delta = { 30.0f, 15.0f };
    Event::SetCurrent(&drag);
    GUIUtility::BeginGUI(EventType::MouseDrag);
    rect = GUI::Window(777001, { 0.0f, 0.0f, 200.0f, 100.0f }, title, style, [] {}, snapshot);
    EXPECT_FLOAT_EQ(rect.x, 30.0f);
    EXPECT_FLOAT_EQ(rect.y, 15.0f);

    Event up;
    up.type = EventType::MouseUp;
    up.mousePosition = { 40.0f, 25.0f };
    Event::SetCurrent(&up);
    GUIUtility::BeginGUI(EventType::MouseUp);
    (void)GUI::Window(777001, { 0.0f, 0.0f, 200.0f, 100.0f }, title, style, [] {}, snapshot);

    Event::SetCurrent(nullptr);
}

TEST(IMGUIGUISurface, ScrollViewClampsWheelScroll)
{
    GUIClip::Current().Clear();
    Event wheel;
    wheel.type = EventType::ScrollWheel;
    wheel.mousePosition = { 50.0f, 50.0f };
    wheel.scrollDelta = -3.0f;
    Event::SetCurrent(&wheel);
    GUIUtility::BeginGUI(EventType::ScrollWheel);

    const auto scroll = GUILayout::BeginScrollView({ 0.0f, 0.0f }, { 0.0f, 0.0f, 100.0f, 100.0f }, { 0.0f, 0.0f, 100.0f, 300.0f });
    EXPECT_FLOAT_EQ(scroll.y, 120.0f);
    EXPECT_EQ(GUIClip::Current().GetDepth(), 1);
    GUILayout::EndScrollView();
    EXPECT_EQ(GUIClip::Current().GetDepth(), 0);

    Event::SetCurrent(nullptr);
}
