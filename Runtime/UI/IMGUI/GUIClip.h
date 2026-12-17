#pragma once

#include "UI/UIDef.h"

#include <Math/Rect.h>

#include <vector>

namespace NLS::IMGUI
{
    // The nested clip stack IMGUI controls push before drawing scroll views and menu clips.
    //
    // GUIClip also maintains the render/mouse transforms; this first slice owns the visible-rect stack and
    // exposes it through the same Push/Unclip shape, so a later transform implementation changes the internals rather
    // than every control.
    class NLS_UI_API GUIClip final
    {
    public:
        [[nodiscard]] static GUIClip& Current();

        void Push(const NLS::Maths::Rect& rect);
        void Pop();
        void Clear();

        [[nodiscard]] const NLS::Maths::Rect& GetTopRect() const;
        // The intersection of every pushed rect. This is the rect a clipping renderer should use when the backend has
        // only one scissor rectangle, which is how the current Nullus renderer consumes it.
        [[nodiscard]] NLS::Maths::Rect GetVisibleRect() const;
        [[nodiscard]] int GetDepth() const { return static_cast<int>(m_stack.size()); }
        [[nodiscard]] bool IsEmpty() const { return m_stack.empty(); }

        // RAII form used by controls that must pop even when a user callback throws.
        class Scope final
        {
        public:
            Scope(GUIClip& clip, const NLS::Maths::Rect& rect) : m_clip(clip)
            {
                m_clip.Push(rect);
            }

            ~Scope() { m_clip.Pop(); }

            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;

        private:
            GUIClip& m_clip;
        };

    private:
        std::vector<NLS::Maths::Rect> m_stack;
    };
}
