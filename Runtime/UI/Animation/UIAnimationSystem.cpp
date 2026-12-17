#include "UI/Animation/UIAnimationSystem.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
    UIAnimationSystem::TrackHandle UIAnimationSystem::AddOpacityTrack(
        UIElement& element,
        const float from,
        const float to,
        const float durationSeconds)
    {
        const TrackHandle handle { m_nextHandle++ };
        m_tracks.push_back({ handle, &element, from, to, std::max(0.0f, durationSeconds) });
        return handle;
    }

    bool UIAnimationSystem::RemoveTrack(const TrackHandle handle)
    {
        const auto iterator = std::find_if(
            m_tracks.begin(), m_tracks.end(),
            [handle](const OpacityTrack& track) { return track.handle.value == handle.value; });
        if (iterator == m_tracks.end())
            return false;
        m_tracks.erase(iterator);
        return true;
    }

    void UIAnimationSystem::Play(const bool loop, const bool unscaledTime)
    {
        m_loop = loop;
        m_unscaledTime = unscaledTime;
        m_playing = true;
    }

    void UIAnimationSystem::Stop()
    {
        m_playing = false;
    }

    void UIAnimationSystem::Tick(const float deltaSeconds)
    {
        if (!m_playing)
            return;
        m_time += std::max(0.0f, deltaSeconds);
        float longestDuration = 0.0f;
        for (const auto& track : m_tracks)
            longestDuration = std::max(longestDuration, track.duration);
        if (longestDuration <= 0.0f)
            m_time = 0.0f;

        for (auto& track : m_tracks)
        {
            if (!track.element)
                continue;
            const float normalized = track.duration <= 0.0f
                ? 1.0f
                : std::clamp(m_time / track.duration, 0.0f, 1.0f);
            // Author only the animated property. Copying the resolved style wholesale into SetStyle would also
            // author every value a sheet had resolved, which would keep those values after the rule stopped
            // matching.
            track.element->SetOpacity(track.from + (track.to - track.from) * normalized);
        }

        if (m_time >= longestDuration)
        {
            if (m_loop && longestDuration > 0.0f)
                m_time = std::fmod(m_time, longestDuration);
            else
                m_playing = false;
        }
    }

    void UIAnimationSystem::Clear()
    {
        m_tracks.clear();
        m_time = 0.0f;
        m_playing = false;
    }
}
