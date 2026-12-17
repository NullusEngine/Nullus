#pragma once

#include "UI/UIDef.h"
#include "IMGUI/Event.h"

#include <Math/Rect.h>

#include <cstdint>

namespace NLS::IMGUI
{
    // Per-thread GUI state: the frame event, control-ID allocation and the two controls keeps across frames.
    //
    // IMGUI has no control objects. A control is a function plus an ID, and `hotControl`/`keyboardControl` are how a
    // MouseDown in one frame is remembered by the MouseUp in the next. This type is the whole storage behind that.
    class NLS_UI_API GUIState final
    {
    public:
        [[nodiscard]] static GUIState& Current();

        // Starts a GUI pass for `eventType`. Control IDs restart here: a tree that draws in the same order every
        // frame then gets the same IDs, which is how hotControl can survive into the next frame.
        void BeginFrame(EventType eventType, float pixelsPerPoint);
        void EndFrame();

        [[nodiscard]] int GetControlID(int hint, FocusType focusType, const NLS::Maths::Rect& rect = {});

        [[nodiscard]] int GetHotControl() const { return m_hotControl; }
        [[nodiscard]] int& HotControlRef() { return m_hotControl; }
        void SetHotControl(int id) { m_hotControl = id; }
        [[nodiscard]] bool HasHotControl(int id) const { return m_hotControl == id; }

        [[nodiscard]] int GetKeyboardControl() const { return m_keyboardControl; }
        [[nodiscard]] int& KeyboardControlRef() { return m_keyboardControl; }
        void SetKeyboardControl(int id) { m_keyboardControl = id; }
        [[nodiscard]] bool HasKeyboardControl(int id) const { return m_keyboardControl == id; }

        [[nodiscard]] EventType GetEventType() const { return m_eventType; }
        [[nodiscard]] float GetPixelsPerPoint() const { return m_pixelsPerPoint; }
        void SetPixelsPerPoint(float pixelsPerPoint) { m_pixelsPerPoint = pixelsPerPoint > 0.0f ? pixelsPerPoint : 1.0f; }
        [[nodiscard]] uint64_t GetFrameIndex() const { return m_frameIndex; }

        //  turns hover feedback off while a control is being dragged, so a button under the cursor does not
        // light up during a drag it is not part of.
        [[nodiscard]] bool AllowsHover() const { return m_allowHover; }
        void SetAllowHover(bool allow) { m_allowHover = allow; }

    private:
        EventType m_eventType = EventType::Ignore;
        float m_pixelsPerPoint = 1.0f;
        uint64_t m_frameIndex = 0u;
        int m_nextControlId = 0;
        int m_hotControl = 0;
        int m_keyboardControl = 0;
        bool m_allowHover = true;
    };
}
