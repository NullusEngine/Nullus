#pragma once

#include "UI/UIDef.h"
#include "IMGUI/GUIStyle.h"
#include "IMGUI/GUI.h"

#include <Math/Rect.h>
#include <Math/Vector2.h>
#include <UI/Rendering/UIDrawSnapshot.h>

#include <span>
#include <vector>

namespace NLS::IMGUI
{
    enum class GUILayoutOptionType : uint8_t
    {
        Width,
        Height,
        MinWidth,
        MaxWidth,
        MinHeight,
        MaxHeight,
        ExpandWidth,
        ExpandHeight
    };

    // The size constraints GUILayout carries, in the same vocabulary as GUILayout.Width/Height/ExpandWidth.
    struct GUILayoutOption
    {
        GUILayoutOptionType type = GUILayoutOptionType::Width;
        float value = 0.0f;

        static GUILayoutOption Width(float value) { return { GUILayoutOptionType::Width, value }; }
        static GUILayoutOption Height(float value) { return { GUILayoutOptionType::Height, value }; }
        static GUILayoutOption MinWidth(float value) { return { GUILayoutOptionType::MinWidth, value }; }
        static GUILayoutOption MaxWidth(float value) { return { GUILayoutOptionType::MaxWidth, value }; }
        static GUILayoutOption MinHeight(float value) { return { GUILayoutOptionType::MinHeight, value }; }
        static GUILayoutOption MaxHeight(float value) { return { GUILayoutOptionType::MaxHeight, value }; }
        static GUILayoutOption ExpandWidth(bool expand = true) { return { GUILayoutOptionType::ExpandWidth, expand ? 1.0f : 0.0f }; }
        static GUILayoutOption ExpandHeight(bool expand = true) { return { GUILayoutOptionType::ExpandHeight, expand ? 1.0f : 0.0f }; }
    };

    struct NLS_UI_API GUILayout final
    {
        static void BeginVertical(std::span<const GUILayoutOption> options = {});
        static void EndVertical();
        static void BeginHorizontal(std::span<const GUILayoutOption> options = {});
        static void EndHorizontal();
        static void Space(float pixels);
        static void Label(const GUIContent& content, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot,
            std::span<const GUILayoutOption> options = {});
        static bool Button(const GUIContent& content, const GUIStyle& style, bool on,
            NLS::UI::UIDrawSnapshot& snapshot, std::span<const GUILayoutOption> options = {});
        static bool TextField(TextEditor& editor, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot,
            std::span<const GUILayoutOption> options = {});
        static bool PasswordField(TextEditor& editor, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot,
            std::span<const GUILayoutOption> options = {});
        static bool TextArea(TextEditor& editor, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot,
            std::span<const GUILayoutOption> options = {});
        static bool Toggle(bool value, const GUIContent& content, const GUIStyle& style,
            NLS::UI::UIDrawSnapshot& snapshot, std::span<const GUILayoutOption> options = {});
        static float HorizontalSlider(float value, float leftValue, float rightValue, const GUIStyle& style,
            NLS::UI::UIDrawSnapshot& snapshot, std::span<const GUILayoutOption> options = {});
        static float VerticalSlider(float value, float bottomValue, float topValue, const GUIStyle& style,
            NLS::UI::UIDrawSnapshot& snapshot, std::span<const GUILayoutOption> options = {});
        static int SelectionGrid(int selected, const std::vector<GUIContent>& texts, int xCount,
            const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot,
            std::span<const GUILayoutOption> options = {});
        static int Toolbar(int selected, const std::vector<GUIContent>& texts, const GUIStyle& style,
            NLS::UI::UIDrawSnapshot& snapshot, std::span<const GUILayoutOption> options = {});
        static void ProgressBar(float value, const GUIContent& content, const GUIStyle& style,
            NLS::UI::UIDrawSnapshot& snapshot, std::span<const GUILayoutOption> options = {});
        static void FlexibleSpace();

        // Scroll view over an explicit window/content pair. Returns the corrected scroll
        // position (wheel-adjusted and clamped); controls placed until EndScrollView draw
        // shifted by it inside the clipped window.
        static NLS::Maths::Vector2 BeginScrollView(NLS::Maths::Vector2 scrollPosition,
            const NLS::Maths::Rect& position, const NLS::Maths::Rect& contentRect);
        static void EndScrollView();
    };

    // The layout cache and two-pass contract. On Layout, GetRect records an entry in the current group and returns a
    // placeholder; End lays the groups out and stores their rects. On Repaint (and every other event) GetRect walks the
    // previous pass's rects in call order, which is the IMGUI invariant GUILayoutUtility relies on.
    class NLS_UI_API GUILayoutUtility final
    {
    public:
        static void Begin(uint32_t instanceId, NLS::Maths::Vector2 surfaceSize);
        static void End(uint32_t instanceId);

        static void BeginGroup(bool vertical, std::span<const GUILayoutOption> options = {});
        static void EndGroup();

        static NLS::Maths::Rect GetRect(float width, float height,
            std::span<const GUILayoutOption> options = {});

        static void SetSurfaceSize(NLS::Maths::Vector2 surfaceSize);

        // Diagnostics for a host/test that needs to prove it ran a layout pass instead of reading stale rects.
        static uint32_t GetLastLayoutEntryCount();
        static bool HasCachedLayout();
        static void Reset();
    };
}
