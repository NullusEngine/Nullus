#include "IMGUI/GUI.h"
#include <utility>
#include "IMGUI/GUILayout.h"

#include "IMGUI/GUIClip.h"
#include "IMGUI/GUIState.h"
#include "IMGUI/GUIUtility.h"

#include <UI/Text/UITextMeasure.h>
#include <UI/Text/UITextHandle.h>
#include <UI/Text/UIFontAtlas.h>
#include <UI/Text/UIFontTextShaper.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <unordered_map>
#include <vector>
#include <array>
#include <string>

namespace NLS::IMGUI
{
    namespace
    {
        GUIStyleDrawHook g_styleDrawHook;
        struct RepeatState
        {
            bool pressed = false;
            std::chrono::steady_clock::time_point next{};
        };
        thread_local std::unordered_map<int, RepeatState> g_repeatStates;

        thread_local std::string g_tooltip;
        thread_local uint64_t g_tooltipFrame = ~0ull;

        void NoteTooltip(const GUIContent& content, const bool inside)
        {
            if (!inside || content.tooltip.empty())
                return;
            g_tooltip = content.tooltip;
            g_tooltipFrame = GUIState::Current().GetFrameIndex();
        }

        std::string MaskedText(const std::string& source)
        {
            std::string masked;
            for (const unsigned char byte : source)
            {
                if ((byte & 0xC0u) != 0x80u)
                    masked += "\xE2\x80\xA2";
            }
            return masked;
        }

        uint32_t CodePointCount(const std::string& text, const uint32_t byteCount)
        {
            uint32_t count = 0u;
            const uint32_t limit = (std::min)(byteCount, static_cast<uint32_t>(text.size()));
            for (uint32_t index = 0; index < limit; ++index)
            {
                if ((static_cast<unsigned char>(text[index]) & 0xC0u) != 0x80u)
                    ++count;
            }
            return count;
        }
    }
namespace
{
    bool Contains(const NLS::Maths::Rect& rect, const NLS::Maths::Vector2 point)
    {
        return point.x >= rect.x && point.x <= rect.x + rect.width &&
            point.y >= rect.y && point.y <= rect.y + rect.height;
    }

    NLS::Maths::Rect AlignRect(const NLS::Maths::Rect& rect, const float pixelsPerPoint)
    {
        if (pixelsPerPoint <= 0.0f)
            return rect;
        const auto snap = [pixelsPerPoint](const float value)
        {
            return std::floor(value * pixelsPerPoint + 0.48f) / pixelsPerPoint;
        };
        const float left = snap(rect.x);
        const float top = snap(rect.y);
        const float right = snap(rect.x + rect.width);
        const float bottom = snap(rect.y + rect.height);
        return { left, top, (std::max)(0.0f, right - left), (std::max)(0.0f, bottom - top) };
    }

    bool IsRepaint()
    {
        const Event* event = Event::CurrentOrNull();
        return event == nullptr || event->type == EventType::Repaint;
    }

    float ApproximateTextWidth(const std::string& text, const float fontSize)
    {
        const float measured = NLS::UI::MeasureTextWidth(text, static_cast<uint16_t>(fontSize));
        if (measured > 0.0f)
            return measured;
        return static_cast<float>(text.size()) * fontSize * 0.6f;
    }

    void DrawRoundedRect(const NLS::Maths::Rect& rect, const float radius, const std::array<float, 4>& color,
        const uint32_t clipIndex, NLS::UI::UIDrawSnapshot& snapshot)
    {
        const float clamped = (std::min)(radius, (std::min)(rect.width, rect.height) * 0.5f);
        if (clamped <= 0.0f)
        {
            snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height, color, clipIndex, 0u, 0u);
            return;
        }

        constexpr int segments = 6;
        std::vector<std::array<float, 2>> points;
        points.reserve(static_cast<size_t>(segments + 1) * 4u);
        const float pi = 3.14159265358979323846f;
        const auto arc = [&](const float cx, const float cy, const float start, const float end)
        {
            for (int step = 0; step <= segments; ++step)
            {
                const float angle = start + (end - start) * static_cast<float>(step) / static_cast<float>(segments);
                points.push_back({ cx + clamped * std::cos(angle), cy + clamped * std::sin(angle) });
            }
        };
        arc(rect.x + clamped, rect.y + clamped, pi, pi * 1.5f);
        arc(rect.x + rect.width - clamped, rect.y + clamped, pi * 1.5f, pi * 2.0f);
        arc(rect.x + rect.width - clamped, rect.y + rect.height - clamped, 0.0f, pi * 0.5f);
        arc(rect.x + clamped, rect.y + rect.height - clamped, pi * 0.5f, pi);
        snapshot.AddTriangleFan(points, color, clipIndex, 0u);
    }

    void DrawNineSlice(const NLS::Maths::Rect& rect, const GUIStyle& style, const GUIStyleState& state,
        uint32_t clipIndex, NLS::UI::UIDrawSnapshot& snapshot)
    {
        const float left = (std::min)(style.border[0], rect.width * 0.5f);
        const float right = (std::min)(style.border[1], rect.width * 0.5f);
        const float top = (std::min)(style.border[2], rect.height * 0.5f);
        const float bottom = (std::min)(style.border[3], rect.height * 0.5f);
        const float xs[4] = { rect.x, rect.x + left, rect.x + rect.width - right, rect.x + rect.width };
        const float ys[4] = { rect.y, rect.y + top, rect.y + rect.height - bottom, rect.y + rect.height };
        const float us[4] = { 0.0f, style.border[0] > 0.0f ? left / rect.width : 0.0f,
            1.0f - (right / rect.width), 1.0f };
        const float vs[4] = { 0.0f, style.border[2] > 0.0f ? top / rect.height : 0.0f,
            1.0f - (bottom / rect.height), 1.0f };

        const std::array<float, 4> color{ state.background.r, state.background.g, state.background.b, state.background.a };
        for (int row = 0; row < 3; ++row)
        {
            for (int column = 0; column < 3; ++column)
            {
                if (xs[column + 1] <= xs[column] || ys[row + 1] <= ys[row])
                    continue;
                snapshot.AddTexturedQuad(xs[column], ys[row], xs[column + 1], ys[row + 1],
                    { us[column], vs[row] }, { us[column + 1], vs[row + 1] }, color,
                    clipIndex, state.backgroundTexture, 0u, state.backgroundGeneration);
            }
        }
    }

    void AppendText(const NLS::Maths::Rect& rect, const GUIContent& content, const GUIStyle& style,
        const GUIStyleState& state, const float opacity, uint32_t clipIndex, NLS::UI::UIDrawSnapshot& snapshot)
    {
        if (content.text.empty())
            return;

        const auto area = style.ContentRect(rect);
        const float fontSize = static_cast<float>(style.fontSize);
        NLS::UI::UITextHandle textHandle(content.text);
        textHandle.SetFont(0u, static_cast<uint16_t>(fontSize > 0.0f ? fontSize : 16.0f));
        NLS::UI::UITextGenerator::Generate(textHandle, NLS::UI::GetSharedUIFontAtlas(), GUIState::Current().GetFrameIndex());
        const float lineHeight = textHandle.GetLayout().height > 0.0f
            ? textHandle.GetLayout().height
            : (fontSize > 0.0f ? fontSize * 1.25f : 20.0f);
        const float textWidth = textHandle.GetLayout().width > 0.0f
            ? textHandle.GetLayout().width
            : ApproximateTextWidth(content.text, fontSize);
        float x = area.x;
        switch (style.alignment)
        {
        case TextAnchor::UpperCenter:
        case TextAnchor::MiddleCenter:
        case TextAnchor::LowerCenter:
            x = area.x + (area.width - textWidth) * 0.5f;
            break;
        case TextAnchor::UpperRight:
        case TextAnchor::MiddleRight:
        case TextAnchor::LowerRight:
            x = area.x + area.width - textWidth;
            break;
        default:
            break;
        }

        float y = area.y;
        switch (style.alignment)
        {
        case TextAnchor::MiddleLeft:
        case TextAnchor::MiddleCenter:
        case TextAnchor::MiddleRight:
            y = area.y + (area.height - lineHeight) * 0.5f;
            break;
        case TextAnchor::LowerLeft:
        case TextAnchor::LowerCenter:
        case TextAnchor::LowerRight:
            y = area.y + area.height - lineHeight;
            break;
        default:
            break;
        }

        NLS::UI::UIDrawTextRun run;
        run.text = content.text;
        run.x = x;
        run.y = y;
        run.width = area.width;
        run.height = lineHeight;
        run.fontSize = fontSize;
        run.fontPixelSize = style.fontSize;
        run.color = { state.textColor.r, state.textColor.g, state.textColor.b, state.textColor.a * opacity };
        run.clipIndex = clipIndex;
        run.sortKey = 0u;
        run.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());

        if (const auto atlasTexture = NLS::UI::GetUiFontAtlasTextureId(); atlasTexture != 0u)
        {
            const auto emitted = textHandle.AppendGlyphs(snapshot, { run.x, run.y },
                { run.color[0], run.color[1], run.color[2], run.color[3] }, clipIndex, run.sortKey,
                atlasTexture, NLS::UI::GetUiFontAtlasTextureGeneration());
            run.geometryEmitted = emitted > 0u;
        }
        snapshot.AddTextRun(std::move(run));
    }
}

void GUI::SetStyleDrawHook(GUIStyleDrawHook hook)
{
    g_styleDrawHook = std::move(hook);
}

bool GUI::InvokeStyleDrawHook(const GUIStyle& style, const NLS::Maths::Rect& rect, const GUIContent& content,
    const bool isHover, const bool isActive, const bool on, const bool hasKeyboardFocus,
    NLS::UI::UIDrawSnapshot& snapshot)
{
    return g_styleDrawHook && g_styleDrawHook(style, rect, content, isHover, isActive, on, hasKeyboardFocus, snapshot);
}

void GUI::DrawStyle(const NLS::Maths::Rect& rect, const GUIContent& content, const GUIStyle& style,
    const bool on, const bool isHover, const bool isActive, const bool hasKeyboardFocus, const bool drawBackground,
    NLS::UI::UIDrawSnapshot& snapshot)
{
    if (!IsRepaint())
        return;

    uint32_t clipIndexValue = NLS::UI::UIClipIndexNone;
    const auto& clip = GUIClip::Current();
    if (!clip.IsEmpty())
    {
        const auto visible = clip.GetVisibleRect();
        clipIndexValue = snapshot.AddClip({ visible.x, visible.y, visible.x + visible.width, visible.y + visible.height });
    }

    const NLS::Maths::Rect aligned = AlignRect(rect, GUIState::Current().GetPixelsPerPoint());
    if (GUI::InvokeStyleDrawHook(style, aligned, content, isHover, isActive, on, hasKeyboardFocus, snapshot))
        return;

    const bool allowHover = GUIState::Current().AllowsHover();
    const GUIStyleState& state = style.GetState(isHover && allowHover, isActive, on, hasKeyboardFocus);

    if (drawBackground && state.background.a > 0.0f && aligned.width > 0.0f && aligned.height > 0.0f)
    {
        if (state.backgroundTexture != 0u)
            DrawNineSlice(aligned, style, state, clipIndexValue, snapshot);
        else if (style.cornerRadiuses[0] > 0.0f)
            DrawRoundedRect(aligned, style.cornerRadiuses[0],
                { state.background.r, state.background.g, state.background.b, state.background.a },
                clipIndexValue, snapshot);
        else
            snapshot.AddQuad(aligned.x, aligned.y, aligned.x + aligned.width, aligned.y + aligned.height,
                { state.background.r, state.background.g, state.background.b, state.background.a },
                clipIndexValue, 0u, 0u);
    }

    AppendText(aligned, content, style, state, 1.0f, clipIndexValue, snapshot);
}

void GUI::Box(const NLS::Maths::Rect& rect, const GUIContent& content, const GUIStyle& style,
    NLS::UI::UIDrawSnapshot& snapshot)
{
    DrawStyle(rect, content, style, false, false, false, false, true, snapshot);
}

void GUI::Label(const NLS::Maths::Rect& rect, const GUIContent& content, const GUIStyle& style,
    NLS::UI::UIDrawSnapshot& snapshot)
{
    DrawStyle(rect, content, style, false, false, false, false, false, snapshot);
}

bool GUI::Button(const NLS::Maths::Rect& rect, const GUIContent& content, const GUIStyle& style,
    const bool on, NLS::UI::UIDrawSnapshot& snapshot)
{
    const int id = GUIUtility::GetControlID(FocusType::Passive, 0, rect);
    Event* event = Event::CurrentOrNull();
    if (event == nullptr)
    {
        DrawStyle(rect, content, style, on, false, false, false, true, snapshot);
        return false;
    }

    const bool inside = Contains(rect, event->mousePosition);
    NoteTooltip(content, inside);
    const bool hot = GUIUtility::HasMouseControl(id);
    const bool focused = GUIUtility::HasKeyboardControl(id);
    const bool hover = inside && !hot;
    const bool active = hot && inside;

    switch (event->type)
    {
    case EventType::Repaint:
        DrawStyle(rect, content, style, on, hover, active, focused, true, snapshot);
        return false;
    case EventType::Layout:
        return false;
    case EventType::MouseDown:
        if (event->button == 0u && inside)
        {
            GUIUtility::GrabMouseControl(id);
            event->Use();
        }
        return false;
    case EventType::MouseUp:
        if (hot)
        {
            GUIUtility::ReleaseMouseControl();
            const bool clicked = inside;
            event->Use();
            return clicked;
        }
        return false;
    case EventType::MouseDrag:
        if (hot)
            event->Use();
        return false;
    case EventType::KeyDown:
        if (event->keyCode == 32u && focused)
        {
            event->Use();
            return !on;
        }
        return false;
    default:
        return false;
    }
}

bool GUI::RepeatButton(const NLS::Maths::Rect& rect, const GUIContent& content, const GUIStyle& style,
    const double repeatDelay, const double repeatInterval, NLS::UI::UIDrawSnapshot& snapshot)
{
    const int id = GUIUtility::GetControlID(FocusType::Passive, 0, rect);
    Event* event = Event::CurrentOrNull();
    auto& state = g_repeatStates[id];
    const auto now = std::chrono::steady_clock::now();
    if (event == nullptr)
    {
        DrawStyle(rect, content, style, false, false, false, false, true, snapshot);
        return false;
    }

    const bool inside = Contains(rect, event->mousePosition);
    const bool hot = GUIUtility::HasMouseControl(id);
    switch (event->type)
    {
    case EventType::Repaint:
        DrawStyle(rect, content, style, false, inside && !hot, hot && inside,
            GUIUtility::HasKeyboardControl(id), true, snapshot);
    {
        if (state.pressed && now >= state.next)
        {
            const double interval = repeatInterval > 0.0 ? repeatInterval : (std::max)(0.01, repeatDelay);
            state.next = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>(interval));
            return true;
        }
        return false;
    }
    case EventType::Layout:
        return false;
    case EventType::MouseDown:
        if (event->button == 0u && inside)
        {
            GUIUtility::GrabMouseControl(id);
            state.pressed = true;
            state.next = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>((std::max)(0.0, repeatDelay)));
            event->Use();
        }
        return false;
    case EventType::MouseUp:
        if (state.pressed)
        {
            state.pressed = false;
            state.next = {};
            GUIUtility::ReleaseMouseControl();
            event->Use();
        }
        return false;
    case EventType::MouseDrag:
        if (hot)
            event->Use();
        return false;
    default:
        return false;
    }
}

bool GUI::Toggle(const NLS::Maths::Rect& rect, const bool value, const GUIContent& content,
    const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot)
{
    const bool clicked = Button(rect, content, style, value, snapshot);
    return clicked ? !value : value;
}

namespace
{
    bool TextFieldImpl(const NLS::Maths::Rect& rect, TextEditor& editor, const GUIStyle& style,
        NLS::UI::UIDrawSnapshot& snapshot, const bool password, const bool multiline)
    {
        const int id = GUIUtility::GetControlID(FocusType::Keyboard, 0, rect);
        Event* event = Event::CurrentOrNull();
        const std::string displayText = password ? MaskedText(editor.GetText()) : editor.GetText();
        if (event == nullptr)
        {
            GUI::DrawStyle(rect, GUIContent{ displayText }, style, false, false, false, true, true, snapshot);
            return false;
        }

        const bool inside = Contains(rect, event->mousePosition);
        const bool hot = GUIUtility::HasMouseControl(id);
        const bool focused = GUIUtility::HasKeyboardControl(id);
        const bool hover = inside && !hot;

        switch (event->type)
        {
        case EventType::Repaint:
        {
            const auto area = style.ContentRect(rect);
            const float fontSize = static_cast<float>(style.fontSize);
            const float lineHeight = fontSize > 0.0f ? fontSize * 1.25f : 20.0f;

            // Caret position in pixels: single-line measures the prefix (masked when password);
            // multiline resolves the caret's line and column prefix within that line.
            float caretX = area.x;
            float caretTop = area.y;
            if (multiline)
            {
                const std::string prefix = editor.GetText().substr(0u, editor.GetCaret());
                const size_t lineStart = prefix.rfind('\n');
                const std::string linePrefix = lineStart == std::string::npos ? prefix : prefix.substr(lineStart + 1u);
                uint32_t caretLine = 0;
                for (const char ch : prefix)
                {
                    if (ch == '\n')
                        ++caretLine;
                }
                NLS::UI::UITextHandle prefixHandle(linePrefix);
                prefixHandle.SetFont(0u, static_cast<uint16_t>(style.fontSize > 0 ? style.fontSize : 16));
                NLS::UI::UITextGenerator::Generate(prefixHandle, NLS::UI::GetSharedUIFontAtlas(),
                    GUIState::Current().GetFrameIndex());
                const float measured = prefixHandle.GetLayout().width > 0.0f
                    ? prefixHandle.GetLayout().width
                    : NLS::UI::MeasureTextWidth(linePrefix, style.fontSize);
                caretX = area.x + measured;
                caretTop = area.y + static_cast<float>(caretLine) * lineHeight;
            }
            else
            {
                const std::string prefixSource = editor.GetText().substr(0u, editor.GetCaret());
                const std::string prefix = password ? MaskedText(prefixSource) : prefixSource;
                NLS::UI::UITextHandle prefixHandle(prefix);
                prefixHandle.SetFont(0u, static_cast<uint16_t>(style.fontSize > 0 ? style.fontSize : 16));
                NLS::UI::UITextGenerator::Generate(prefixHandle, NLS::UI::GetSharedUIFontAtlas(),
                    GUIState::Current().GetFrameIndex());
                const float measured = prefixHandle.GetLayout().width > 0.0f
                    ? prefixHandle.GetLayout().width
                    : NLS::UI::MeasureTextWidth(prefix, style.fontSize);
                caretX = area.x + (measured > 0.0f ? measured : static_cast<float>(prefix.size()) * fontSize * 0.6f);
                caretTop = area.y + (area.height - lineHeight) * 0.5f;
            }

            if (multiline)
            {
                GUI::DrawStyle(rect, GUIContent{}, style, false, hover, hot && inside, focused, true, snapshot);
                size_t lineStart = 0u;
                float lineY = area.y;
                const std::string& fullText = editor.GetText();
                while (true)
                {
                    const size_t lineEnd = fullText.find('\n', lineStart);
                    const std::string line = fullText.substr(lineStart,
                        lineEnd == std::string::npos ? std::string::npos : lineEnd - lineStart);
                    GUI::DrawStyle({ area.x, lineY, area.width, lineHeight }, GUIContent{ line }, style,
                        false, false, false, false, false, snapshot);
                    if (lineEnd == std::string::npos)
                        break;
                    lineStart = lineEnd + 1u;
                    lineY += lineHeight;
                }
            }
            else
            {
                GUI::DrawStyle(rect, GUIContent{ displayText }, style, false, hover, hot && inside, focused, true, snapshot);
            }

            if (!focused)
                return false;

            static thread_local std::unordered_map<int, std::chrono::steady_clock::time_point> blinkEpochs;
            auto& epoch = blinkEpochs[id];
            if (epoch.time_since_epoch().count() == 0)
                epoch = std::chrono::steady_clock::now();
            const auto elapsed = std::chrono::steady_clock::now() - epoch;
            if (std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() % 1000 < 500)
            {
                snapshot.AddQuad(caretX, caretTop, caretX + 1.5f, caretTop + lineHeight,
                    { style.focused.textColor.r, style.focused.textColor.g, style.focused.textColor.b,
                        style.focused.textColor.a }, NLS::UI::UIClipIndexNone, 0u, 0u);
            }
            return false;
        }
        case EventType::Layout:
            return false;
        case EventType::MouseDown:
            if (event->button == 0u && inside)
            {
                GUIUtility::GrabMouseControl(id);
                GUIUtility::SetKeyboardControl(id);
                event->Use();
            }
            return false;
        case EventType::MouseUp:
            if (hot)
            {
                GUIUtility::ReleaseMouseControl();
                event->Use();
            }
            return false;
        case EventType::MouseDrag:
            if (hot)
                event->Use();
            return false;
        case EventType::KeyDown:
            if (focused)
            {
                if (multiline)
                {
                    if (event->keyCode == 13u)
                    {
                        const bool changed = editor.InsertText("\n");
                        event->Use();
                        return changed;
                    }
                    if (event->keyCode == 38u)
                    {
                        editor.GetEngine().MoveCaretUp(event->shift());
                        event->Use();
                        return false;
                    }
                    if (event->keyCode == 40u)
                    {
                        editor.GetEngine().MoveCaretDown(event->shift());
                        event->Use();
                        return false;
                    }
                }
                const bool changed = editor.ProcessEvent(*event);
                event->Use();
                return changed;
            }
            return false;
        case EventType::TextInput:
            if (focused)
            {
                const bool changed = editor.ProcessEvent(*event);
                event->Use();
                return changed;
            }
            return false;
        default:
            return false;
        }
    }

    float SliderImpl(const NLS::Maths::Rect& rect, const float value, const float minimum, const float maximum,
        const float thumbFraction, const bool horizontal, const GUIStyle& style,
        NLS::UI::UIDrawSnapshot& snapshot, bool& changedOut)
    {
        const int id = GUIUtility::GetControlID(FocusType::Keyboard, 0, rect);
        Event* event = Event::CurrentOrNull();
        const float range = maximum - minimum;
        float current = value;
        if (range <= 0.0f)
            current = minimum;

        const auto fractionFromPosition = [&](const NLS::Maths::Vector2 point)
        {
            if (horizontal)
                return rect.width > 0.0f ? (std::clamp)((point.x - rect.x) / rect.width, 0.0f, 1.0f) : 0.0f;
            return rect.height > 0.0f ? (std::clamp)(1.0f - (point.y - rect.y) / rect.height, 0.0f, 1.0f) : 0.0f;
        };

        changedOut = false;
        const float fraction = range > 0.0f ? (std::clamp)((current - minimum) / range, 0.0f, 1.0f) : 0.0f;
        const float trackLength = horizontal ? rect.width : rect.height;
        const float thumbLength = thumbFraction > 0.0f
            ? (std::max)(8.0f, trackLength * thumbFraction)
            : (std::min)(12.0f, trackLength);
        const float travel = (std::max)(0.0f, trackLength - thumbLength);
        const float thumbOffset = fraction * travel;

        NLS::Maths::Rect trackRect = rect;
        NLS::Maths::Rect thumbRect = rect;
        if (horizontal)
        {
            const float trackHeight = (std::min)(6.0f, rect.height);
            trackRect = { rect.x, rect.y + (rect.height - trackHeight) * 0.5f, rect.width, trackHeight };
            thumbRect = { rect.x + thumbOffset, rect.y, thumbLength, rect.height };
        }
        else
        {
            const float trackWidth = (std::min)(6.0f, rect.width);
            trackRect = { rect.x + (rect.width - trackWidth) * 0.5f, rect.y, trackWidth, rect.height };
            thumbRect = { rect.x, rect.y + travel - thumbOffset, rect.width, thumbLength };
        }

        if (event == nullptr)
        {
            GUI::DrawStyle(trackRect, GUIContent{}, style, false, false, false, false, true, snapshot);
            GUI::DrawStyle(thumbRect, GUIContent{}, style, true, false, false,
                GUIUtility::HasKeyboardControl(id), true, snapshot);
            return current;
        }

        const bool inside = Contains(rect, event->mousePosition);
        const bool hot = GUIUtility::HasMouseControl(id);
        const bool focused = GUIUtility::HasKeyboardControl(id);
        switch (event->type)
        {
        case EventType::Repaint:
            GUI::DrawStyle(trackRect, GUIContent{}, style, false, inside && !hot, false, false, true, snapshot);
            GUI::DrawStyle(thumbRect, GUIContent{}, style, true, inside && !hot, hot, focused, true, snapshot);
            break;
        case EventType::MouseDown:
            if (event->button == 0u && inside)
            {
                GUIUtility::GrabMouseControl(id);
                GUIUtility::SetKeyboardControl(id);
                const float updated = minimum + fractionFromPosition(event->mousePosition) * range;
                changedOut = updated != current;
                current = updated;
                event->Use();
            }
            break;
        case EventType::MouseDrag:
            if (hot)
            {
                const float updated = minimum + fractionFromPosition(event->mousePosition) * range;
                changedOut = updated != current;
                current = updated;
                event->Use();
            }
            break;
        case EventType::MouseUp:
            if (hot)
            {
                GUIUtility::ReleaseMouseControl();
                event->Use();
            }
            break;
        default:
            break;
        }
        return current;
    }

    thread_local std::unordered_map<int, NLS::Maths::Vector2> g_windowPositions;
    thread_local std::unordered_map<int, std::vector<NLS::Maths::Rect>> g_windowDragRects;
    thread_local std::vector<int> g_windowStack;

    int WindowHotId(const int id)
    {
        return -1000000 - id;
    }
}

bool GUI::TextField(const NLS::Maths::Rect& rect, TextEditor& editor, const GUIStyle& style,
    NLS::UI::UIDrawSnapshot& snapshot)
{
    return TextFieldImpl(rect, editor, style, snapshot, false, false);
}

bool GUI::PasswordField(const NLS::Maths::Rect& rect, TextEditor& editor, const GUIStyle& style,
    NLS::UI::UIDrawSnapshot& snapshot)
{
    return TextFieldImpl(rect, editor, style, snapshot, true, false);
}

bool GUI::TextArea(const NLS::Maths::Rect& rect, TextEditor& editor, const GUIStyle& style,
    NLS::UI::UIDrawSnapshot& snapshot)
{
    return TextFieldImpl(rect, editor, style, snapshot, false, true);
}

float GUI::HorizontalSlider(const NLS::Maths::Rect& rect, const float value, const float leftValue,
    const float rightValue, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot)
{
    bool changed = false;
    return SliderImpl(rect, value, leftValue, rightValue, 0.0f, true, style, snapshot, changed);
}

float GUI::VerticalSlider(const NLS::Maths::Rect& rect, const float value, const float bottomValue,
    const float topValue, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot)
{
    bool changed = false;
    return SliderImpl(rect, value, bottomValue, topValue, 0.0f, false, style, snapshot, changed);
}

float GUI::HorizontalScrollbar(const NLS::Maths::Rect& rect, const float value, const float size,
    const float leftValue, const float rightValue, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot)
{
    const float range = rightValue - leftValue;
    const float fraction = range > 0.0f ? (std::clamp)(size / range, 0.0f, 1.0f) : 1.0f;
    bool changed = false;
    return SliderImpl(rect, value, leftValue, rightValue, fraction, true, style, snapshot, changed);
}

float GUI::VerticalScrollbar(const NLS::Maths::Rect& rect, const float value, const float size,
    const float bottomValue, const float topValue, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot)
{
    const float range = topValue - bottomValue;
    const float fraction = range > 0.0f ? (std::clamp)(size / range, 0.0f, 1.0f) : 1.0f;
    bool changed = false;
    return SliderImpl(rect, value, bottomValue, topValue, fraction, false, style, snapshot, changed);
}

int GUI::SelectionGrid(const NLS::Maths::Rect& rect, const int selected, const std::vector<GUIContent>& texts,
    const int xCount, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot)
{
    if (texts.empty() || rect.width <= 0.0f || rect.height <= 0.0f)
        return selected;
    const int columns = xCount > 0 ? xCount : static_cast<int>(texts.size());
    const int rows = (static_cast<int>(texts.size()) + columns - 1) / columns;
    const float cellWidth = rect.width / static_cast<float>(columns);
    const float cellHeight = rect.height / static_cast<float>(rows);
    for (size_t index = 0; index < texts.size(); ++index)
    {
        const int column = static_cast<int>(index) % columns;
        const int row = static_cast<int>(index) / columns;
        const NLS::Maths::Rect cell{
            rect.x + static_cast<float>(column) * cellWidth,
            rect.y + static_cast<float>(row) * cellHeight,
            cellWidth, cellHeight };
        if (Button(cell, texts[index], style, static_cast<int>(index) == selected, snapshot))
            return static_cast<int>(index);
    }
    return selected;
}

int GUI::Toolbar(const NLS::Maths::Rect& rect, const int selected, const std::vector<GUIContent>& texts,
    const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot)
{
    return SelectionGrid(rect, selected, texts, static_cast<int>(texts.size()), style, snapshot);
}

void GUI::ProgressBar(const NLS::Maths::Rect& rect, const float value, const GUIContent& content,
    const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot)
{
    if (!IsRepaint())
        return;
    DrawStyle(rect, GUIContent{}, style, false, false, false, false, true, snapshot);
    const float fraction = (std::clamp)(value, 0.0f, 1.0f);
    if (fraction > 0.0f && rect.width > 0.0f)
    {
        const NLS::Maths::Rect fill{ rect.x, rect.y, rect.width * fraction, rect.height };
        DrawStyle(fill, GUIContent{}, style, true, false, false, false, true, snapshot);
    }
    DrawStyle(rect, content, style, false, false, false, false, false, snapshot);
}

std::string GUI::Tooltip()
{
    return g_tooltipFrame == GUIState::Current().GetFrameIndex() ? g_tooltip : std::string{};
}

NLS::Maths::Rect GUI::Window(const int id, NLS::Maths::Rect rect, const GUIContent& title,
    const GUIStyle& style, const std::function<void()>& onDraw, NLS::UI::UIDrawSnapshot& snapshot)
{
    auto foundPosition = g_windowPositions.find(id);
    if (foundPosition == g_windowPositions.end())
        foundPosition = g_windowPositions.emplace(id, NLS::Maths::Vector2{ rect.x, rect.y }).first;
    auto& stored = foundPosition->second;
    rect.x = stored.x;
    rect.y = stored.y;

    const int hotId = WindowHotId(id);
    Event* event = Event::CurrentOrNull();
    if (event != nullptr)
    {
        const bool hot = GUIUtility::HasMouseControl(hotId);
        constexpr float kTitleBarHeight = 20.0f;
        const NLS::Maths::Rect titleBar{ rect.x, rect.y, rect.width, kTitleBarHeight };
        bool inDragRegion = Contains(titleBar, event->mousePosition);
        if (!inDragRegion)
        {
            for (const auto& dragRect : g_windowDragRects[id])
            {
                const NLS::Maths::Rect absolute{ rect.x + dragRect.x, rect.y + dragRect.y, dragRect.width, dragRect.height };
                if (Contains(absolute, event->mousePosition))
                {
                    inDragRegion = true;
                    break;
                }
            }
        }
        switch (event->type)
        {
        case EventType::MouseDown:
            if (event->button == 0u && inDragRegion)
            {
                GUIUtility::GrabMouseControl(hotId);
                event->Use();
            }
            break;
        case EventType::MouseDrag:
            if (hot)
            {
                stored.x += event->delta.x;
                stored.y += event->delta.y;
                rect.x = stored.x;
                rect.y = stored.y;
                event->Use();
            }
            break;
        case EventType::MouseUp:
            if (hot)
            {
                GUIUtility::ReleaseMouseControl();
                event->Use();
            }
            break;
        default:
            break;
        }
    }

    if (IsRepaint())
    {
        GUIStyle titleStyle = style;
        titleStyle.alignment = TextAnchor::UpperLeft;
        DrawStyle(rect, title, titleStyle, false, false, false, false, true, snapshot);
    }

    g_windowDragRects[id].clear();
    g_windowStack.push_back(id);
    {
        GUIClip::Scope clipScope(GUIClip::Current(), rect);
        if (onDraw)
            onDraw();
    }
    g_windowStack.pop_back();
    rect.x = stored.x;
    rect.y = stored.y;
    return rect;
}

void GUI::DragWindow(const NLS::Maths::Rect& rect)
{
    if (g_windowStack.empty())
        return;
    g_windowDragRects[g_windowStack.back()].push_back(rect);
    Event* event = Event::CurrentOrNull();
    if (event == nullptr || event->type != EventType::MouseDown || event->button != 0u)
        return;
    const auto& stored = g_windowPositions[g_windowStack.back()];
    const NLS::Maths::Rect absolute{ stored.x + rect.x, stored.y + rect.y, rect.width, rect.height };
    if (Contains(absolute, event->mousePosition))
    {
        GUIUtility::GrabMouseControl(WindowHotId(g_windowStack.back()));
        event->Use();
    }
}

bool GUILayout::TextField(TextEditor& editor, const GUIStyle& style, NLS::UI::UIDrawSnapshot& snapshot,
    const std::span<const GUILayoutOption> options)
{
    const float height = static_cast<float>(style.fontSize) * 1.25f + style.padding[2] + style.padding[3];
    const auto rect = GUILayoutUtility::GetRect(0.0f, height, options);
    return GUI::TextField(rect, editor, style, snapshot);
}
}
