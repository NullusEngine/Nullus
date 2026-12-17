#include "IMGUI/Event.h"
#include "IMGUI/GUI.h"
#include "IMGUI/GUIStyle.h"
#include "IMGUI/GUIUtility.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::IMGUI;

TEST(RepeatButtonTests, RepeatsWhilePressedAfterTheInitialDelay)
{
    GUIStyle style;
    style.normal.background = { 0.2f, 0.2f, 0.2f, 1.0f };
    GUIContent content;
    content.text = "repeat";
    const NLS::Maths::Rect rect{ 0.0f, 0.0f, 80.0f, 20.0f };

    Event event;
    event.type = EventType::Repaint;
    Event::SetCurrent(&event);
    GUIUtility::BeginGUI(EventType::Repaint);
    NLS::UI::UIDrawSnapshot snapshot;
    EXPECT_FALSE(GUI::RepeatButton(rect, content, style, 0.0, 0.01, snapshot));

    event.type = EventType::MouseDown;
    event.mousePosition = { 10.0f, 10.0f };
    event.button = 0u;
    GUIUtility::BeginGUI(EventType::MouseDown);
    EXPECT_FALSE(GUI::RepeatButton(rect, content, style, 0.0, 0.01, snapshot));

    event.type = EventType::Repaint;
    GUIUtility::BeginGUI(EventType::Repaint);
    EXPECT_TRUE(GUI::RepeatButton(rect, content, style, 0.0, 0.01, snapshot));

    event.type = EventType::MouseUp;
    GUIUtility::BeginGUI(EventType::MouseUp);
    EXPECT_FALSE(GUI::RepeatButton(rect, content, style, 0.0, 0.01, snapshot));
    Event::SetCurrent(nullptr);
}
}
