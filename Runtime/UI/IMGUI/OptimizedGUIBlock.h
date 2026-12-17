#pragma once

#include "UI/UIDef.h"

#include <Math/Rect.h>
#include <UI/Rendering/UIDrawSnapshot.h>

#include <cstdint>

namespace NLS::IMGUI
{
    // OptimizedGUIBlock records the draw output of an unchanged IMGUI region and replays it instead of
    // running OnGUI again. The Nullus bridge produces a snapshot rather than an ImDrawList, so the recording unit is
    // the snapshot itself; a later optimization can shrink it to geometry-only ranges without changing this API.
    class NLS_UI_API OptimizedGUIBlock final
    {
    public:
        // True means the caller must run its GUI callback and then call End. False means the cached snapshot is
        // current and Replay should be used.
        bool Begin(bool changed, float width, float height);
        void End(NLS::UI::UIDrawSnapshot& snapshot);

        bool Replay(NLS::UI::UIDrawSnapshot& output) const;
        void Invalidate();

        [[nodiscard]] bool HasCache() const { return m_hasCache; }
        [[nodiscard]] bool IsRecording() const { return m_recording; }
        [[nodiscard]] uint32_t GetReplayCount() const { return m_replayCount; }

    private:
        bool m_hasCache = false;
        bool m_recording = false;
        float m_width = 0.0f;
        float m_height = 0.0f;
        mutable uint32_t m_replayCount = 0u;
        NLS::UI::UIDrawSnapshot m_cache;
    };
}
