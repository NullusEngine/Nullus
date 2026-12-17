#include "Core/SceneViewControlRegistry.h"

#include <cmath>

namespace NLS::Editor
{
namespace
{
constexpr float kDistanceEpsilon = 0.00001f;
}

void SceneViewControlRegistry::Begin(const uint64_t sequence)
{
    m_sequence = sequence;
    m_order = 0u;
    m_best.reset();
    m_hovered.reset();
}

bool SceneViewControlRegistry::IsBetter(const SceneViewControlCandidate& candidate,
    const SceneViewControlCandidate& current)
{
    if (candidate.distance < current.distance - kDistanceEpsilon) return true;
    if (std::abs(candidate.distance - current.distance) > kDistanceEpsilon) return false;
    if (candidate.priority != current.priority) return candidate.priority > current.priority;
    // Earlier registration wins exact ties, keeping overlapping controls stable across repaint.
    return false;
}

bool SceneViewControlRegistry::Register(const uint64_t id, const float distance, const uint8_t priority)
{
    if (id == 0u || !std::isfinite(distance) || distance < 0.0f) return false;
    const SceneViewControlCandidate candidate{id, distance, priority};
    ++m_order;
    if (!m_best || IsBetter(candidate, *m_best)) m_best = candidate;
    return true;
}

std::optional<uint64_t> SceneViewControlRegistry::CommitHover()
{
    m_hovered = m_best ? std::optional<uint64_t>(m_best->id) : std::nullopt;
    return m_hovered;
}

bool SceneViewControlRegistry::TryActivate(const uint64_t id, const SceneViewControlOwner owner)
{
    if (!m_hovered || *m_hovered != id || m_active.has_value()) return false;
    m_active = id;
    m_activeOwner = owner;
    return true;
}

bool SceneViewControlRegistry::Owns(const uint64_t id) const
{
    return m_active.has_value() && *m_active == id;
}

void SceneViewControlRegistry::Cancel()
{
    m_active.reset();
    m_activeOwner = SceneViewControlOwner::None;
    m_hovered.reset();
    m_best.reset();
}

void SceneViewControlRegistry::Release()
{
    m_active.reset();
    m_activeOwner = SceneViewControlOwner::None;
}

}
