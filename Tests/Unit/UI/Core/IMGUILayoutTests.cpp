#include "IMGUI/Event.h"
#include "IMGUI/GUI.h"
#include "IMGUI/GUILayout.h"
#include "IMGUI/GUIState.h"
#include "IMGUI/GUIUtility.h"

#include <gtest/gtest.h>
#include <array>

namespace
{
using namespace NLS::IMGUI;

TEST(IMGUIGUILayout, VerticalLayoutCachesRectsForRepaint)
{
    GUILayoutUtility::Reset();
    Event event;
    event.type = EventType::Layout;
    Event::SetCurrent(&event);
    GUILayoutUtility::Begin(7u, { 200.0f, 100.0f });
    GUILayout::BeginVertical();
    GUILayoutUtility::GetRect(0.0f, 20.0f);
    GUILayoutUtility::GetRect(0.0f, 30.0f);
    GUILayout::EndVertical();
    GUILayoutUtility::End(7u);
    EXPECT_TRUE(GUILayoutUtility::HasCachedLayout());
    ASSERT_EQ(GUILayoutUtility::GetLastLayoutEntryCount(), 2u);

    Event repaint;
    repaint.type = EventType::Repaint;
    Event::SetCurrent(&repaint);
    GUILayoutUtility::Begin(7u, { 200.0f, 100.0f });
    GUILayout::BeginVertical();
    const auto first = GUILayoutUtility::GetRect(0.0f, 20.0f);
    const auto second = GUILayoutUtility::GetRect(0.0f, 30.0f);
    GUILayout::EndVertical();
    GUILayoutUtility::End(7u);

    EXPECT_FLOAT_EQ(first.x, 0.0f);
    EXPECT_FLOAT_EQ(first.y, 0.0f);
    EXPECT_FLOAT_EQ(first.height, 20.0f);
    EXPECT_FLOAT_EQ(second.y, 22.0f);
    Event::SetCurrent(nullptr);
    GUILayoutUtility::Reset();
}

TEST(IMGUIGUILayout, LayoutButtonUsesExplicitWidthAndDrawsOnRepaint)
{
    GUILayoutUtility::Reset();
    GUIStyle style;
    style.normal.background = { 0.25f, 0.25f, 0.25f, 1.0f };
    style.normal.textColor = { 1.0f, 1.0f, 1.0f, 1.0f };
    GUIContent content;
    content.text = "Flow";

    Event layout;
    layout.type = EventType::Layout;
    Event::SetCurrent(&layout);
    GUILayoutUtility::Begin(8u, { 200.0f, 100.0f });
    GUILayout::BeginVertical();
    NLS::UI::UIDrawSnapshot layoutSnapshot;
    const std::array<GUILayoutOption, 1> options{ GUILayoutOption::Width(120.0f) };
    GUILayout::Button(content, style, false, layoutSnapshot, options);
    GUILayout::EndVertical();
    GUILayoutUtility::End(8u);
    EXPECT_TRUE(GUILayoutUtility::HasCachedLayout());
    EXPECT_EQ(GUILayoutUtility::GetLastLayoutEntryCount(), 1u);

    Event repaint;
    repaint.type = EventType::Repaint;
    repaint.mousePosition = { 500.0f, 500.0f };
    Event::SetCurrent(&repaint);
    GUIUtility::ReleaseMouseControl();
    GUILayoutUtility::Begin(8u, { 200.0f, 100.0f });
    GUILayout::BeginVertical();
    NLS::UI::UIDrawSnapshot snapshot;
    const auto cachedRect = GUILayoutUtility::GetRect(0.0f, 0.0f, options);
    EXPECT_GT(cachedRect.width, 0.0f);
    EXPECT_GT(cachedRect.height, 0.0f);
    GUI::Button(cachedRect, content, style, false, snapshot);
    GUILayout::EndVertical();
    GUILayoutUtility::End(8u);

    ASSERT_FALSE(snapshot.vertices.empty());
    ASSERT_EQ(snapshot.textRuns.size(), 1u);
    EXPECT_LE(snapshot.vertices.front().position[0], 200.0f);
    Event::SetCurrent(nullptr);
    GUILayoutUtility::Reset();
}
}
