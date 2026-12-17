#pragma once

#include "UI/UIDef.h"
#include "IMGUI/Event.h"
#include "IMGUI/GUIStyle.h"
#include "IMGUI/TextEditor.h"

#include <Math/Rect.h>
#include <UI/Rendering/UIDrawSnapshot.h>

#include <functional>
#include <string>
#include <vector>

namespace NLS::IMGUI
{
    // The first IMGUI controls. The signatures mirror GUI.Button/Box/Label as closely as a C++ API allows;
    // the snapshot is explicit because the current Nullus host owns the draw stream and GUIStyle.Draw owns it
    // internally. When GUIView lands, a paint scope replaces the parameter.
    struct NLS_UI_API GUI final
    {
        // Draws the style's background/foreground for `on`, hover and active states. Public because a ported control
        // such as Toggle/Toolbar needs exactly the same two draws without going through this draft Button.
        static void SetStyleDrawHook(GUIStyleDrawHook hook);
        static bool InvokeStyleDrawHook(const GUIStyle& style, const NLS::Maths::Rect& rect,
            const GUIContent& content, bool isHover, bool isActive, bool on, bool hasKeyboardFocus,
            NLS::UI::UIDrawSnapshot& snapshot);

        static void DrawStyle(const NLS::Maths::Rect& rect, const GUIContent& content, const GUIStyle& style,
            bool on, bool isHover, bool isActive, bool hasKeyboardFocus, bool drawBackground,
            NLS::UI::UIDrawSnapshot& snapshot);

        static void Box(const NLS::Maths::Rect& rect, const GUIContent& content, const GUIStyle& style,
            NLS::UI::UIDrawSnapshot& snapshot);

        static void Label(const NLS::Maths::Rect& rect, const GUIContent& content, const GUIStyle& style,
            NLS::UI::UIDrawSnapshot& snapshot);

        // GUI.Button. Returns true on the MouseUp that completes a click, and consumes the events it owns.
        // `on` is the toggled state a button-style control can pass (plain Button passes false).
        static bool Button(const NLS::Maths::Rect& rect, const GUIContent& content, const GUIStyle& style,
            bool on, NLS::UI::UIDrawSnapshot& snapshot);

        // Calls the action after an initial delay, then at the repeat interval while the pointer stays pressed.
        static bool RepeatButton(const NLS::Maths::Rect& rect, const GUIContent& content, const GUIStyle& style,
            double repeatDelay, double repeatInterval, NLS::UI::UIDrawSnapshot& snapshot);

        static bool Toggle(const NLS::Maths::Rect& rect, bool value, const GUIContent& content,
            const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot);

        // GUI.TextField. The TextEditor owns the buffer/caret/selection; this function owns hit testing,
        // control IDs and painting.
        static bool TextField(const NLS::Maths::Rect& rect, TextEditor& editor, const GUIStyle& style,
            NLS::UI::UIDrawSnapshot& snapshot);

        // TextField with the buffer masked to bullets; the editor still holds the real text.
        static bool PasswordField(const NLS::Maths::Rect& rect, TextEditor& editor, const GUIStyle& style,
            NLS::UI::UIDrawSnapshot& snapshot);

        // A multiline text field: Return inserts a newline, arrows move by line, text paints per line.
        static bool TextArea(const NLS::Maths::Rect& rect, TextEditor& editor, const GUIStyle& style,
            NLS::UI::UIDrawSnapshot& snapshot);

        // sliders and scrollbars. Each returns the (possibly changed) value.
        static float HorizontalSlider(const NLS::Maths::Rect& rect, float value, float leftValue, float rightValue,
            const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot);
        static float VerticalSlider(const NLS::Maths::Rect& rect, float value, float bottomValue, float topValue,
            const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot);
        static float HorizontalScrollbar(const NLS::Maths::Rect& rect, float value, float size, float leftValue,
            float rightValue, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot);
        static float VerticalScrollbar(const NLS::Maths::Rect& rect, float value, float size, float bottomValue,
            float topValue, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot);

        // Grid/row toggle buttons returning the clicked index (or the incoming selection).
        static int SelectionGrid(const NLS::Maths::Rect& rect, int selected, const std::vector<GUIContent>& texts,
            int xCount, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot);
        static int Toolbar(const NLS::Maths::Rect& rect, int selected, const std::vector<GUIContent>& texts,
            const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot);

        // A filled bar: background style full rect, `on` style over the filled fraction, text over both.
        static void ProgressBar(const NLS::Maths::Rect& rect, float value, const GUIContent& content,
            const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot);

        // The tooltip of the hovered control this pass, or empty. Controls note theirs when the
        // pointer is inside them; the host reads it after drawing (usually to show a tooltip).
        [[nodiscard]] static std::string Tooltip();

        // A draggable titled window. `onDraw` runs on every event pass between clip push/pop;
        // the returned rect is where the window now sits (after any drag this pass).
        static NLS::Maths::Rect Window(int id, NLS::Maths::Rect rect, const GUIContent& title,
            const GUIStyle& style, const std::function<void()>& onDraw, NLS::UI::UIDrawSnapshot& snapshot);

        // Marks `rect` (window-local, inside the running Window's onDraw) as a drag handle for
        // that window, GUI.DragWindow.
        static void DragWindow(const NLS::Maths::Rect& rect);
    };
}
